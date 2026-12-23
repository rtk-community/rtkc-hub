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
        provisoire = tempfile.TemporaryDirectory(dir=Path(__file__).parent)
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
        self.assertEqual(direct["erreurs_fix_m"]["h"], {"n": 2, "p50": 2.5, "p95": 4.75})
        self.assertEqual(direct["erreurs_fix_m"]["v"], {"n": 2, "p50": 2, "p95": 2.9})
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
