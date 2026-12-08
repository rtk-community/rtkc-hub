#!/usr/bin/env python3
"""Essais du résumé de tendance et du choix des constellations. Pas de moteur, pas de réseau."""
import json
import tempfile
import unittest
from pathlib import Path

from historique import ajouter, ligne_de
from systemes import appliquer


class Systemes(unittest.TestCase):
    def test_gps_seul_change_la_liste_et_le_masque(self):
        src = 'satellite_ephemeris = "precise"\nsystems = ["GPS", "Galileo"]\n\nsystems = 9         # GPS(1) + Galileo(8)\n'
        out = appliquer(src, '["GPS"]', 1)
        self.assertIn('systems = ["GPS"]\n', out)
        self.assertIn("systems = 1  # GPS(1) + Galileo(8)\n", out)
        self.assertNotIn("Galileo\"]", out)


class Historique(unittest.TestCase):
    def test_une_ligne_par_station_et_remplacement(self):
        resultat = {
            "pass": False,
            "engine_diff_3d_m": 0.0134,
            "gnss_engine": {
                "fix_rate": 0.18,
                "first_fix_s": 23 * 60,
                "false_fixes": 0,
                "tail_vs_ref_h_m": 0.012,
                "tail_vs_ref_v_m": 0.066,
            },
            "mrtklib": {"fix_rate": 0.32, "false_fixes": 5},
        }
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "historique.csv"
            ligne = ligne_de(resultat, "2026-W04", "2026-01-21", "GEONET3034", "G,E", "essai")
            ajouter(path, ligne)
            ajoutee = dict(ligne)
            ajoutee["fixation_gnss"] = "0.690"
            lignes = ajouter(path, ajoutee)
        self.assertEqual(len(lignes), 1)
        self.assertEqual(lignes[0]["fixation_gnss"], "0.690")
        self.assertEqual(lignes[0]["tenu"], "non")
        self.assertEqual(lignes[0]["premiere_fixation_min_gnss"], "23")
        self.assertEqual(lignes[0]["ecart_moteurs_mm"], "13.4")

    def test_le_json_du_banc_se_lit(self):
        resultat = {
            "pass": True,
            "engine_diff_3d_m": 0.004,
            "gnss_engine": {
                "fix_rate": 0.8,
                "first_fix_s": None,
                "false_fixes": 0,
                "tail_vs_ref_h_m": 0.01,
                "tail_vs_ref_v_m": 0.02,
            },
            "mrtklib": {"fix_rate": 0.75, "false_fixes": 0},
        }
        with tempfile.TemporaryDirectory() as d:
            js = Path(d) / "resultat.json"
            js.write_text(json.dumps(resultat), encoding="utf-8")
            from historique import ajouter_json

            lignes = ajouter_json(Path(d) / "h.csv", js, "2026-W45", "2026-11-09", "ZIM2", "G", "ci")
        self.assertEqual(lignes[0]["tenu"], "oui")
        self.assertEqual(lignes[0]["premiere_fixation_min_gnss"], "")


class SolutionVide(unittest.TestCase):
    def test_mrtklib_sans_position_laisse_un_resultat_md(self):
        # Cas réel : BRUX00BEL, 2026-299, Galileo seul ; le .pos de MRTKLIB n'a que son en-tête.
        import subprocess
        import sys

        ref = "4027881.0,306998.0,4919499.0"
        with tempfile.TemporaryDirectory() as d:
            d = Path(d)
            (d / "gnss.csv").write_text(
                "t_gps,x,y,z,fixed\n1477008000,4027881.01,306998.01,4919499.01,0\n"
                "1477008030,4027881.0,306998.0,4919499.0,1\n", encoding="utf-8")
            (d / "mrtk.pos").write_text("% program : mrtk\n%  GPST  x-ecef(m)\n", encoding="utf-8")
            r = subprocess.run(
                [sys.executable, str(Path(__file__).with_name("compare.py")), "--gnss", str(d / "gnss.csv"),
                 "--mrtk", str(d / "mrtk.pos"), "--ref", ref, "--label", "vide",
                 "--json", str(d / "r.json"), "--md", str(d / "r.md")],
                capture_output=True, text=True)
            self.assertEqual(r.returncode, 2)
            md = (d / "r.md").read_text(encoding="utf-8")
            self.assertFalse((d / "r.json").exists())
        self.assertIn("| Époques | 2 | aucune solution |", md)
        self.assertIn("MRTKLIB n'a produit aucune position", md)


def trame(payload):
    """Trame RTCM 3 complète (préambule, longueur, CRC-24Q) autour d'une charge utile."""
    from rtcm1005 import crc24q

    tete = bytes([0xD3, (len(payload) >> 8) & 3, len(payload) & 0xFF]) + payload
    return tete + crc24q(tete).to_bytes(3, "big")


def entete(num, longueur=8):
    """Numéro de message sur 12 bits, station 0, complété de zéros."""
    return bytes([num >> 4, (num & 0xF) << 4, 0]) + bytes(longueur - 3)


class Rtcm(unittest.TestCase):
    def test_tri_des_constellations(self):
        from rtcm_systemes import filtrer

        flux = b"".join(trame(entete(n)) for n in (1005, 1077, 1087, 1097, 1127, 1019, 1045, 1033, 1230))
        out, gardees, retirees = filtrer(flux, ["G"])
        from rtcm_systemes import trames

        self.assertEqual([n for n, _ in trames(out)], [1005, 1077, 1019, 1033])
        self.assertEqual((gardees, retirees), (4, 5))
        out, _, _ = filtrer(flux, ["G", "E"])
        self.assertEqual([n for n, _ in trames(out)], [1005, 1077, 1097, 1019, 1045, 1033])

    def test_lecture_du_1033(self):
        from rtcm1033 import descripteurs

        def s(t):
            return bytes([len(t)]) + t.encode()

        charge = bytes([1033 >> 4, (1033 & 0xF) << 4, 0]) + s("ADVNULLANTENNA") + b"\x00" + s("") \
            + s("UNICORE UM980") + s("R4.10Build17548") + s("1234")
        d = descripteurs(b"\x00\x01" + trame(charge) + trame(charge))
        self.assertEqual(d, [{"antenne": "ADVNULLANTENNA", "antenne_serie": "", "recepteur": "UNICORE UM980",
                              "micrologiciel": "R4.10Build17548", "recepteur_serie": "1234"}])


if __name__ == "__main__":
    unittest.main()
