# SPDX-License-Identifier: AGPL-3.0-or-later
"""Cas arithmétiques artificiels. Aucun enregistrement de terrain."""

import csv
import io
import json
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from unittest.mock import patch

import analyse_gnss as gnss


PAS = 900_000  # Quatre cases pour les tests uniquement.
ORIGINE = (129805.1875, 203119.25, 40859.125)
REF = "trace,temoin,t_ms,e_m,n_m,u_m".split(",")
SOL = "trace,mode,t_ms,etat,e_m,n_m,u_m".split(",")


class CasGNSS(unittest.TestCase):
    def setUp(self):
        provisoire = tempfile.TemporaryDirectory(prefix="qualite-gnss-")
        self.addCleanup(provisoire.cleanup)
        self.dossier = Path(provisoire.name)
        self.plan = {"traces": [], "rejeux": []}
        self.ref = [REF]
        self.sol = [SOL]

    def ajouter(self, distance=1000, modes=gnss.MODES):
        i = len(self.plan["traces"])
        cle, temoin = f"trace_privee_{i}", f"point_prive_{i}"
        commun = dict(trace=cle, observations_sha256=f"{i:064x}", reglages_sha256="b" * 64)
        self.plan["traces"].append(dict(
            **commun, temoin=temoin, reservee=True, temoin_independant=True,
            duree_s=3600, pas_ms=PAS, distance_m=distance, materiel="mobile",
            bandes=["L1", "L5"], geometrie="ouverte"))
        for mode in modes:
            self.plan["rejeux"].append(dict(**commun, mode=mode, entrees_moteur=["source_privee"]))
        for k in range(4):
            self.ref.append([cle, temoin, k * PAS, *ORIGINE])
            for mode in modes:
                self.sol.append([cle, mode, k * PAS, "FIX", *ORIGINE])
        return cle

    def sauver(self):
        (self.dossier / "plan.json").write_text(json.dumps(self.plan), encoding="utf-8")
        for nom, lignes in (("temoins", self.ref), ("solutions", self.sol)):
            with (self.dossier / (nom + ".csv")).open("w", newline="", encoding="utf-8") as f:
                csv.writer(f).writerows(lignes)

    def analyser(self):
        self.sauver()
        return gnss.analyser(self.dossier)

    def premier(self):
        return self.analyser()["par_distance"][gnss.DISTANCES[0]]

    def test_erreurs_trous_et_appariement(self):
        self.ajouter()
        self.ref.pop()
        self.sol[1][-3:] = [a + b for a, b in zip(ORIGINE, (3, 4, -3))]
        self.sol[2][3:] = ["FLOAT", "", "", ""]
        self.sol[7][-1] += 1
        self.sol.pop(4)
        strate = self.premier()
        self.assertEqual(strate["traces_completes"], 0)
        self.assertEqual(strate["epoques_appariees_avec_temoin"], 2)
        self.assertEqual(strate["epoques_sans_temoin"], 1)
        direct = strate["modes"]["direct"]
        self.assertEqual(direct["epoques_manquantes"], 1)
        self.assertEqual(direct["pertes_fix"], 1)
        self.assertEqual(direct["taux_fix"], 3 / 4)
        self.assertEqual(direct["fix_sans_temoin"], 1)
        self.assertEqual(direct["temps_premier_fix_s"]["p50"], 0)
        self.assertEqual(strate["modes"]["NEAR"]["temps_premier_fix_s"]["p50"], PAS / 1000)
        self.assertEqual(direct["erreurs_fix_m"]["h"], {"n": 2, "p50": 2.5, "p95": 4.75, "max": 5, "au_dela_du_seuil": 1,
                          "episodes_au_dela_du_seuil": 1})
        self.assertEqual(direct["erreurs_fix_m"]["v"], {"n": 2, "p50": 2, "p95": 2.9, "max": 3, "au_dela_du_seuil": 2,
                          "episodes_au_dela_du_seuil": 2})
        self.assertEqual(direct["erreurs_fix_communs_m"]["h"]["p95"], 0)
        for mode in strate["modes"].values():
            self.assertEqual(mode["erreurs_fix_communs_m"]["v"]["n"], 1)

    def test_absence_d_un_mode_et_aucun_fix(self):
        self.ajouter(modes=("direct", "NEAR"))
        for ligne in self.sol[1:]:
            if ligne[1] == "NEAR":
                ligne[3:] = ["AUCUNE", "", "", ""]
        s = self.premier()
        self.assertEqual(s["traces_avec_trois_rejeux"], 0)
        self.assertEqual(s["modes"]["direct"]["erreurs_fix_communs_m"]["h"]["n"], 0)
        for mode, trous in (("NEAR", 0), ("VBS", 4)):
            m = s["modes"][mode]
            self.assertEqual(m["echecs_sans_fix"], 1)
            self.assertEqual(m["taux_fix"], 0)
            self.assertEqual(m["epoques_manquantes"], trous)
            self.assertEqual(m["traces_sans_fix_final"], 1)
            self.assertIsNone(m["temps_premier_fix_s"]["p95"])
            self.assertIsNone(m["erreurs_fix_m"]["v"]["p50"])
        self.assertEqual(s["modes"]["VBS"]["rejeux_absents"], 1)

    def test_une_seule_perte_par_interruption_et_echec_final(self):
        self.ajouter()
        for ligne in self.sol[4:]:
            ligne[3:] = ["AUTRE", "", "", ""]
        s = self.premier()
        self.assertEqual(s["traces_completes"], 1)
        m = s["modes"]["NEAR"]
        self.assertEqual(m["pertes_fix"], 1)
        self.assertEqual(m["traces_sans_fix_final"], 1)
        self.assertEqual(m["echecs_sans_fix"], 0)

    def test_seuil_par_distance_et_configuration(self):
        for km in (9.999, 10, 30, 30.001):
            for _ in range(6 if km not in (10, 30) else 3):
                self.ajouter(round(km * 1000))
        self.plan["traces"][0]["bandes"].reverse()
        self.plan["traces"][1]["geometrie"] = "masquee"
        self.plan["traces"][2]["materiel"] = "embarque"
        self.plan["traces"][3]["bandes"] = ["L1"]
        rapport = self.analyser()
        self.assertTrue(rapport["minimum_atteint_partout"])
        self.assertTrue(rapport["toutes_traces_completes"])
        self.assertEqual(len(rapport["par_configuration"]), 6)
        self.assertTrue(all(b["traces_completes"] == 6 for b in rapport["par_distance"].values()))
        self.sol.pop()
        rapport = self.analyser()
        self.assertFalse(rapport["minimum_atteint_partout"])
        self.assertFalse(rapport["toutes_traces_completes"])
        self.assertEqual(rapport["par_distance"][gnss.DISTANCES[2]]["traces_completes_manquantes"], 1)

    def test_strates_vides_et_csv_vides(self):
        self.ajouter()
        self.ref, self.sol = [REF], [SOL]
        rapport = self.analyser()
        vide = rapport["par_distance"][gnss.DISTANCES[1]]
        self.assertFalse(vide["minimum_atteint"])
        self.assertIsNone(vide["modes"]["direct"]["taux_fix"])
        self.assertEqual(rapport["par_configuration"][0]["modes"]["direct"]["taux_fix"], 0)

    def test_transgression_independance_meme_entre_traces(self):
        self.ajouter()
        self.ajouter()
        self.plan["rejeux"][0]["entrees_moteur"].append(self.plan["traces"][1]["temoin"])
        with self.assertRaisesRegex(gnss.ErreurDonnees, "Témoin utilisé"):
            self.analyser()

    def test_plan_refuse(self):
        self.ajouter()
        self.ajouter()
        t, r = self.plan["traces"][0], self.plan["rejeux"][0]
        for objet, cle, invalide in (
            (t, "temoin_independant", False), (t, "reservee", 1), (t, "pas_ms", 7),
            (t, "duree_s", 3599), (t, "materiel", "source_privee"), (t, "distance_m", -1),
            (t, "observations_sha256", self.plan["traces"][1]["observations_sha256"]),
            (r, "entrees_moteur", []), (r, "reglages_sha256", "9" * 64),
            (r, "observations_sha256", "c" * 64), (r, "mode", "inconnu"),
        ):
            with self.subTest(cle=cle):
                avant = objet[cle]
                objet[cle] = invalide
                with self.assertRaises(gnss.ErreurDonnees):
                    self.analyser()
                objet[cle] = avant

    def test_grille_positions_et_doublons(self):
        self.ajouter()
        for ligne, indice, invalide in (
            (self.ref[1], 1, "inconnu"), (self.ref[1], 2, 1), (self.sol[1], 2, 3600000),
            (self.sol[1], 3, "paquet"), (self.sol[1], 4, "nan"), (self.ref[1], 5, "inf"),
            (self.sol[1], 6, ""), (self.sol[1], 1, "autre"),
        ):
            with self.subTest(indice=indice, invalide=invalide):
                avant = ligne[indice]
                ligne[indice] = invalide
                with self.assertRaises(gnss.ErreurDonnees):
                    self.analyser()
                ligne[indice] = avant
        for lignes in (self.ref, self.sol):
            lignes.append(lignes[-1])
            with self.assertRaisesRegex(gnss.ErreurDonnees, "dupliquée"):
                self.analyser()
            lignes.pop()

    def test_aucun_fichier_dans_les_sources(self):
        sources = Path(__file__).resolve().parent
        avant = sorted(p.name for p in sources.iterdir() if p.name != "__pycache__")
        self.ajouter()
        self.analyser()
        self.assertNotIn(sources, (self.dossier.resolve(), *self.dossier.resolve().parents))
        self.assertEqual(sorted(p.name for p in sources.iterdir() if p.name != "__pycache__"), avant)

    def test_positions_ecrites_autrement_qu_en_decimales(self):
        self.ajouter()
        for invalide in ("1_5", "1e3", "1E3", " 1.5", "1.5 ", "1,5", ".5", "5.", "0x10", "1.5.2",
                         "--1", "+-1", "+", "-", "１.５", "1\u00a05", "Infinity", "NaN"):
            for ligne, indice in ((self.ref[1], 3), (self.ref[1], 5), (self.sol[1], 4), (self.sol[1], 6)):
                with self.subTest(invalide=invalide, indice=indice):
                    avant = ligne[indice]
                    ligne[indice] = invalide
                    with self.assertRaisesRegex(gnss.ErreurDonnees, "Position invalide"):
                        self.analyser()
                    ligne[indice] = avant
        for valide, valeur in (("+12.5", 12.5), ("-12.50", -12.5), ("0012", 12.0), ("-0", 0.0)):
            with self.subTest(valide=valide):
                self.assertEqual(gnss.position([valide] * 3), (valeur,) * 3)
        self.ref[1][3:] = ["+129805.1875", "203119.2500", "0040859.125"]
        self.assertEqual(self.premier()["modes"]["direct"]["erreurs_fix_m"]["h"]["max"], 0)

    def test_un_mauvais_cas_rare_reste_visible(self):
        """Quelques FIX faux d'un seul tenant, invisibles au p95, apparaissent quand même."""
        pas = 36_000  # Cent cases.
        cle = self.ajouter()
        self.plan["traces"][0]["pas_ms"] = pas
        temoin = self.plan["traces"][0]["temoin"]
        self.ref = [REF] + [[cle, temoin, k * pas, *ORIGINE] for k in range(100)]
        self.sol = [SOL]
        faux = {"direct": (), "NEAR": (), "VBS": (10, 11, 12, 40)}
        for mode in gnss.MODES:
            for k in range(100):
                e, n, u = ORIGINE
                if k in faux[mode]:
                    e, u = e + 1.5, u - 0.75
                self.sol.append([cle, mode, k * pas, "FIX", e, n, u])
        s = self.premier()
        self.assertEqual(self.analyser()["seuil_fix_m"], gnss.SEUIL_FIX_M)
        for mode in ("direct", "NEAR"):
            for bloc in ("erreurs_fix_m", "erreurs_fix_communs_m"):
                self.assertEqual(s["modes"][mode][bloc]["h"],
                                 {"n": 100, "p50": 0, "p95": 0, "max": 0, "au_dela_du_seuil": 0,
                                  "episodes_au_dela_du_seuil": 0})
        for bloc in ("erreurs_fix_m", "erreurs_fix_communs_m"):
            vbs = s["modes"]["VBS"][bloc]
            self.assertEqual(vbs["h"], {"n": 100, "p50": 0, "p95": 0, "max": 1.5,
                                        "au_dela_du_seuil": 4, "episodes_au_dela_du_seuil": 2})
            self.assertEqual(vbs["v"], {"n": 100, "p50": 0, "p95": 0, "max": 0.75,
                                        "au_dela_du_seuil": 4, "episodes_au_dela_du_seuil": 2})
        # Une époque sans FIX, sans témoin ou hors des époques communes termine l'épisode.
        self.sol[1 + 200 + 11][3:] = ["FLOAT", "", "", ""]
        vbs = self.premier()["modes"]["VBS"]
        self.assertEqual((vbs["erreurs_fix_m"]["h"]["au_dela_du_seuil"],
                          vbs["erreurs_fix_m"]["h"]["episodes_au_dela_du_seuil"]), (3, 3))
        self.sol[1 + 200 + 11][3:] = ["FIX", ORIGINE[0] + 1.5, ORIGINE[1], ORIGINE[2]]
        retire = self.ref.pop(1 + 11)
        vbs = self.premier()["modes"]["VBS"]
        self.assertEqual((vbs["fix_sans_temoin"], vbs["erreurs_fix_m"]["h"]["au_dela_du_seuil"],
                          vbs["erreurs_fix_m"]["h"]["episodes_au_dela_du_seuil"]), (1, 3, 3))
        self.ref.insert(1 + 11, retire)
        self.sol[1 + 11][3:] = ["AUTRE", "", "", ""]  # Mode direct : l'époque 11 n'est plus commune.
        vbs = self.premier()["modes"]["VBS"]
        self.assertEqual(vbs["erreurs_fix_m"]["h"]["episodes_au_dela_du_seuil"], 2)
        self.assertEqual((vbs["erreurs_fix_communs_m"]["h"]["n"],
                          vbs["erreurs_fix_communs_m"]["h"]["au_dela_du_seuil"],
                          vbs["erreurs_fix_communs_m"]["h"]["episodes_au_dela_du_seuil"]), (99, 3, 3))

    def test_seuil_strict_reglable_et_refuse_s_il_est_invalide(self):
        self.ajouter()
        self.sol[1][-3:] = [ORIGINE[0] + 0.5, ORIGINE[1], ORIGINE[2] + 0.25]
        self.sauver()
        for seuil, attendu_h, attendu_v in ((0.5, 0, 0), (0.25, 1, 0), (0.2, 1, 1), (0, 1, 1), (1, 0, 0)):
            with self.subTest(seuil=seuil):
                rapport = gnss.analyser(self.dossier, seuil)
                erreurs = rapport["par_distance"][gnss.DISTANCES[0]]["modes"]["direct"]["erreurs_fix_m"]
                self.assertEqual(rapport["seuil_fix_m"], seuil)
                self.assertEqual((erreurs["h"]["au_dela_du_seuil"], erreurs["v"]["au_dela_du_seuil"]),
                                 (attendu_h, attendu_v))
                self.assertEqual((erreurs["h"]["max"], erreurs["v"]["max"]), (0.5, 0.25))
        for invalide in (-0.01, float("nan"), float("inf"), "0.1", None, True):
            with self.subTest(invalide=invalide):
                with self.assertRaisesRegex(gnss.ErreurDonnees, "Seuil invalide"):
                    gnss.analyser(self.dossier, invalide)
        for arguments, code, seuil in ((["--seuil-fix-m", "0.25"], 0, 0.25), ([], 0, gnss.SEUIL_FIX_M),
                                       (["--seuil-fix-m", "-1"], 2, None),
                                       (["--seuil-fix-m", "nan"], 2, None)):
            with self.subTest(arguments=arguments):
                sortie, erreurs = io.StringIO(), io.StringIO()
                with patch.object(sys, "argv", ["analyse_gnss.py", *arguments, str(self.dossier)]), \
                        redirect_stdout(sortie), redirect_stderr(erreurs):
                    self.assertEqual(gnss.main(), code)
                if code == 0:
                    self.assertEqual(json.loads(sortie.getvalue())["seuil_fix_m"], seuil)
                else:
                    self.assertEqual(sortie.getvalue(), "")
                    self.assertIn("Seuil invalide", erreurs.getvalue())

    def test_sortie_sans_identifiants_ni_coordonnees(self):
        self.ajouter()
        for code in (0, 2):
            self.sauver()
            sortie, erreurs = io.StringIO(), io.StringIO()
            with patch.object(sys, "argv", ["analyse_gnss.py", str(self.dossier)]), \
                    redirect_stdout(sortie), redirect_stderr(erreurs):
                self.assertEqual(gnss.main(), code)
            for sensible in ("prive", "b" * 64, str(self.dossier), *map(str, ORIGINE)):
                self.assertNotIn(sensible, sortie.getvalue() + erreurs.getvalue())
            if code == 0:
                json.loads(sortie.getvalue())
            else:
                self.assertEqual(sortie.getvalue(), "")
            self.sol[1][4] = "source_privee"


if __name__ == "__main__":
    unittest.main()
