#!/usr/bin/env python3
"""Essais de verite.py sur une vérité fabriquée à la main. Pas de simulateur, pas de moteur.

  python3 -m unittest discover -s bench/reseau -p "test_*.py"
"""
import contextlib
import io
import json
import math
import tempfile
import unittest
from pathlib import Path

import verite

LAT0, LON0, RAYON = 43.6, 1.4, 6371.0
SATS = {"G01": 60.0, "G02": 35.0, "G03": 20.0, "E01": 70.0, "E02": 15.0}


def ecef(est_km, nord_km, h=150.0):
    """Point de coordonnées planes données (l'inverse de verite.plan_km), en ECEF."""
    lat = math.radians(LAT0) + nord_km / RAYON
    lon = math.radians(LON0) + est_km / (RAYON * math.cos(math.radians(LAT0)))
    n = verite.A_WGS84 / math.sqrt(1 - verite.E2_WGS84 * math.sin(lat) ** 2)
    return [(n + h) * math.cos(lat) * math.cos(lon), (n + h) * math.cos(lat) * math.sin(lon),
            (n * (1 - verite.E2_WGS84) + h) * math.sin(lat)]


def stec_plan(sat, est, nord, courbure=0.0):
    """Contenu oblique plan en fonction de la position du récepteur, propre à chaque satellite."""
    k = sorted(SATS).index(sat)
    return 20.0 + 3.0 * k + (0.01 + 0.002 * k) * est - (0.02 - 0.001 * k) * nord + courbure * est * est


def recepteur(nom, role, est, nord, trajet=None, courbure=0.0, epoques=4, zwd=0.12):
    """Un récepteur de la vérité ; `trajet` : (est, nord) par époque pour un rover mobile."""
    eps = []
    for k in range(epoques):
        e, n = trajet[k] if trajet else (est, nord)
        eps.append({
            "t_s": 30.0 * k, "ecef": ecef(e, n), "clock_s": 1e-5, "zhd_m": 2.28 + 1e-5 * e, "zwd_m": zwd,
            "sats": [{"sat": s, "az_deg": 10.0, "el_deg": el, "stec_tecu": stec_plan(s, e, n, courbure),
                      "vtec_tecu": 15.0, "tropo_m": 2.4 / math.sin(math.radians(el)), "range_m": 2.2e7,
                      "sat_clock_m": 0.0, "orbit_m": 1.0 + 1e-4 * e * (1 + sorted(SATS).index(s)),
                      "windup_cycles": 0.0, "amb": {"1C": 5}} for s, el in SATS.items()],
        })
    return {"name": nom, "role": role, "obs": nom + ".obs", "lat_deg": 0.0, "lon_deg": 0.0, "h_m": 150.0,
            "ecef": ecef(est, nord), "east_km": est, "north_km": nord, "arp_h_m": 0.0, "receiver_seed": 1,
            "moving": trajet is not None, "epochs": eps}


def reseau(recepteurs):
    return {
        "format": "gnss-sim-network/1", "start_utc": "2026-10-31T10:00:00.000Z", "start_gps_week": 2442,
        "start_gps_tow": 554418.0, "duration_s": 90.0, "interval_s": 30.0, "seed": 5, "orbit_errors": True,
        "noise_code_m": 0.0, "noise_phase_m": 0.0, "center": {"lat_deg": LAT0, "lon_deg": LON0, "h_m": 150.0},
        "plane_radius_km": RAYON,
        "atmosphere": {"iono": {"vtec_tecu": 15.0, "grad_east": 0.5, "grad_north": -1.0, "drift_tecu_h": 1.0,
                                "bump": None, "wave": None, "rays": "parallel"}},
        "nav": "brdc.nav", "receivers": recepteurs,
    }


def triangle():
    return [recepteur("B001", "base", 0.0, 30.0), recepteur("B002", "base", 26.0, -15.0, zwd=0.125),
            recepteur("B003", "base", -26.0, -15.0)]


class Geometrie(unittest.TestCase):
    def test_coordonnees_planes_retrouvees(self):
        v = reseau(triangle())
        for r in v["receivers"]:
            e, n = verite.plan_km(v, r["ecef"])
            self.assertAlmostEqual(e, r["east_km"], places=6)
            self.assertAlmostEqual(n, r["north_km"], places=6)

    def test_poids_du_plan(self):
        a, b, c = (-20.0, -10.0), (30.0, -5.0), (0.0, 40.0)
        f = lambda p: 3.0 + 0.2 * p[0] - 0.7 * p[1]
        for p in (a, b, c, (5.0, 12.0), (80.0, -60.0)):
            w = verite.poids_du_plan(a, b, c, p)
            self.assertAlmostEqual(sum(w), 1.0)
            self.assertAlmostEqual(w[0] * f(a) + w[1] * f(b) + w[2] * f(c), f(p))
        self.assertIsNone(verite.poids_du_plan((0, 0), (10, 10), (20, 20), (1, 2)))
        self.assertIsNone(verite.poids_du_plan(a, a, c, (1, 2)))

    def test_trois_plus_proches_non_alignees(self):
        bases = [recepteur("B%03d" % (k + 1), "base", e, n) for k, (e, n) in
                 enumerate([(0, 0), (10, 0), (20, 0), (0, 40), (300, 300)])]
        rover = recepteur("ROV1", "rover", 5.0, 1.0)
        trio = verite.trois_plus_proches(reseau(bases), bases, rover)
        # Les trois plus proches sont alignées : la quatrième remplace la plus lointaine des trois.
        self.assertEqual([b["name"] for b in trio], ["B001", "B002", "B004"])
        self.assertIsNone(verite.trois_plus_proches(reseau(bases[:3]), bases[:3], rover))


class Mesures(unittest.TestCase):
    def test_doubles_differences(self):
        a, b = recepteur("B001", "base", 0.0, 0.0), recepteur("B002", "base", 40.0, 0.0)
        dd = verite.doubles_differences(a, b, "stec_tecu")
        # 4 époques × (2 GPS + 1 Galileo) : référence G01 (60°) et E01 (70°), les plus hauts.
        self.assertEqual(len(dd), 12)
        attendu = (stec_plan("G02", 40, 0) - stec_plan("G01", 40, 0)) - (stec_plan("G02", 0, 0) - stec_plan("G01", 0, 0))
        self.assertAlmostEqual(dd[0], attendu)
        self.assertAlmostEqual(attendu, 0.002 * 40)
        eqm, pire = verite.eqm_max(verite.doubles_differences(a, b, "orbit_m"))
        self.assertAlmostEqual(pire, 1e-4 * 40 * 2)
        self.assertLess(eqm, pire)
        self.assertEqual(verite.eqm_max([]), (None, None))
        self.assertAlmostEqual(verite.ecart_zenith(a, b, "zhd_m"), 4e-4)

    def test_champ_plan_retrouve_et_champ_courbe(self):
        bases = triangle()
        fixe = recepteur("RFIX", "rover", 4.0, -7.0)
        mobile = recepteur("RMOB", "rover", -10.0, -8.0, trajet=[(-10 + 3 * k, -8 + 2 * k) for k in range(4)])
        dehors = recepteur("REXT", "rover", 60.0, 40.0)
        v = reseau(bases + [fixe, mobile, dehors])
        for r in (fixe, mobile, dehors):
            ecarts = verite.ecart_au_plan(v, bases, r)
            self.assertEqual(len(ecarts), 4 * len(SATS))
            self.assertLess(max(abs(x) for x in ecarts), 1e-9, r["name"])
        # Champ courbe (terme en est²) : le plan des trois bases ne le retrouve pas. Au centre du
        # réseau, l'écart vaut la courbure fois la moyenne pondérée des est² des bases (≈ 451 km²).
        c = 1e-4
        courbes = [recepteur(b["name"], "base", b["east_km"], b["north_km"], courbure=c) for b in bases]
        centre = recepteur("RCTR", "rover", 0.0, 0.0, courbure=c)
        ecarts = verite.ecart_au_plan(reseau(courbes + [centre]), courbes, centre)
        w = verite.poids_du_plan((0.0, 30.0), (26.0, -15.0), (-26.0, -15.0), (0.0, 0.0))
        attendu = -verite.K_L1 * c * (w[1] * 26.0 ** 2 + w[2] * 26.0 ** 2)
        for x in ecarts:
            self.assertAlmostEqual(x, attendu, places=7)
        self.assertGreater(abs(attendu), 0.005)
        # Un satellite absent d'une base n'est pas comparé.
        del courbes[0]["epochs"][0]["sats"][0]
        self.assertEqual(len(verite.ecart_au_plan(reseau(courbes + [centre]), courbes, centre)), 4 * len(SATS) - 1)


class Commande(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.d = Path(self._tmp.name)

    def tearDown(self):
        self._tmp.cleanup()

    def lancer(self, v, *args):
        (self.d / "truth.json").write_text(json.dumps(v), encoding="utf-8")
        sortie, erreurs = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(sortie), contextlib.redirect_stderr(erreurs):
            code = verite.main([str(self.d)] + list(args))
        return code, sortie.getvalue(), erreurs.getvalue()

    def test_resume_et_verdict(self):
        plan = reseau(triangle() + [recepteur("ROV1", "rover", 4.0, -7.0)])
        code, sortie, _ = self.lancer(plan, "--max-plan-mm", "0.001")
        self.assertEqual(code, 0, sortie)
        self.assertIn("3 bases, 1 rovers", sortie)
        self.assertIn("rayons « parallel »", sortie)
        self.assertIn("| B001 | base | 0.000 | 30.000 | 150.0 | 4 |", sortie)
        # Paire B001-B002 : 52 km, humidité +5 mm à la seconde base.
        self.assertRegex(sortie, r"\| B001-B002 \| 52\.\d \| .* \| 5\.0 \| 0\.3 \|")
        self.assertIn("| ROV1 | B002 B003 B001 | 20 | 0.000 | 0.000 |", sortie)
        self.assertIn("champ plan : retrouvé", sortie)
        # Sans seuil : le résumé seul.
        code, sortie, _ = self.lancer(plan)
        self.assertEqual(code, 0)
        self.assertNotIn("champ plan", sortie)

        courbe = reseau([recepteur(b["name"], "base", b["east_km"], b["north_km"], courbure=1e-4) for b in triangle()]
                        + [recepteur("ROV1", "rover", 0.0, 0.0, courbure=1e-4)])
        code, sortie, erreurs = self.lancer(courbe, "--max-plan-mm", "1", "--triangle", "B001,B002,B003")
        self.assertEqual(code, 1)
        self.assertIn("ÉCHEC : ROV1 s'écarte du plan de", erreurs)
        self.assertIn("champ plan : échec", sortie)
        self.assertIn("| ROV1 | B001 B002 B003 | 20 |", sortie)

    def test_entrees_refusees(self):
        plan = reseau(triangle() + [recepteur("ROV1", "rover", 4.0, -7.0)])
        code, _, erreurs = self.lancer(plan, "--triangle", "B001,B002,ZZZZ")
        self.assertEqual(code, 2)
        self.assertIn("trois bases du réseau", erreurs)
        # Pas de rover : rien à comparer, le verdict échoue.
        code, _, erreurs = self.lancer(reseau(triangle()), "--max-plan-mm", "1")
        self.assertEqual(code, 1)
        self.assertIn("aucun rover", erreurs)
        (self.d / "truth.json").write_text(json.dumps({"format": "autre"}), encoding="utf-8")
        with self.assertRaises(ValueError):
            verite.charger(str(self.d))


if __name__ == "__main__":
    unittest.main()
