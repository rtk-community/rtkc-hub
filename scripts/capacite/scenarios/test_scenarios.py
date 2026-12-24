# SPDX-License-Identifier: AGPL-3.0-or-later
"""Essais de préparation avec des verdicts inventés. Aucun service lancé."""
import unittest
from preparer import plan, preuve, B, COURTE, ACTIVITES, PROFILS


def ok(n):
    return {"n": n, "code": 0, "critere_ecrit": True, "complet": True}


def exemple():
    return {"repos": [ok(0)], "b2_b3": True, "avant": list(map(ok, COURTE)),
            "apres": list(map(ok, COURTE)), "progression": list(map(ok, B))}


class Scenarios(unittest.TestCase):
    def test_plans(self):
        for profil in PROFILS:
            p = plan({"profil": profil})
            self.assertEqual(p["repos"]["usagers"], 0)
            self.assertEqual(p["repos"]["sources"], 0)
            self.assertEqual(p["repos"]["rovers"], 0)
            self.assertEqual(p["courtes"]["avant"], p["courtes"]["apres"])
            self.assertEqual(p["ordre_paires"], [["avant", "après"], ["après", "avant"], ["avant", "après"]])
            self.assertTrue(all(v["etat"] == "non jouée" for v in p["series"].values()))
            self.assertFalse(p["series"]["A"]["campagnes_courtes_terminees"])
            self.assertIsNone(p["series"]["E"]["stations"])

    def test_ordre(self):
        p = plan(exemple())["series"]
        self.assertEqual([x["stations"] for x in p["A"]["points"]], [100, 500, 1000, 5000, 10000])
        self.assertEqual([x["rovers"] for x in p["B"]["points"]],
                         [1, 10, 50, 100, 200, 300, 400, 500, 1000, 2000, 5000, 10000])
        self.assertEqual(p["B"]["points"][-1]["usagers"], 100)
        for args in ({"paires": 2}, {"avant": [ok(100)]}, {"apres": [ok(100)]},
                     {"progression": [ok(1)]}, {**exemple(), "b2_b3": False}, {"cle_inattendue": "x"}):
            with self.assertRaises(ValueError):
                plan(args)

    def test_arret(self):
        for e in [{"code": i} for i in (1, 2, 3, 4)] + [{"complet": False}, {"critere_ecrit": False},
                                                         {"critere_ecrit": None}]:
            l = [ok(1), {**ok(10), **e}]
            self.assertEqual(preuve(l, B)["dernier_valide"], 1)
            with self.assertRaises(ValueError):
                preuve(l + [ok(50)], B)
            self.assertEqual(plan({**exemple(), "progression": l})["series"]["C"]["lecteurs_lents"], 1)
        for mauvais in ([ok(10)], [ok(1), ok(1)], [{**ok(1), "code": False}], [{"n": 1}]):
            with self.assertRaises(ValueError):
                preuve(mauvais, B)

    def test_distribution(self):
        opts = exemple()
        self.assertIsNone(plan({**opts, "progression": [ok(1)]})["series"]["C"]["reference"])
        with self.assertRaises(ValueError):
            plan({**opts, "lecteur_ms": 1000})
        c = plan({**opts, "lecteur_ms": 2000})["series"]["C"]
        self.assertEqual(c["lecteurs_lents"], 500)
        self.assertEqual(c["reference"]["stations"], 10000)
        self.assertEqual(c["variantes"], ["uniforme", "montage_unique", "uniforme_lecteurs_lents"])

    def test_mixte(self):
        d = plan({**exemple(), "volumes": dict.fromkeys(ACTIVITES, 2)})["series"]["D"]
        self.assertEqual(len(d["variantes_separees"]), 9)
        self.assertIn({"activite": "decipede", "unite": "appareils_simules", "volume": 2},
                      d["variantes_separees"])
        with self.assertRaises(ValueError):
            plan({"volumes": {"decipede": 0}})

    def test_endurance(self):
        opts = exemple()
        self.assertIsNone(plan(opts)["series"]["E"]["stations"])
        e = plan({**opts, "courts_valides": True, "purge_min_utc": 0, "sauvegarde_min_utc": 1439})["series"]["E"]
        self.assertEqual((e["stations"], e["mesure_s"], e["repos_s"]), (10000, 86400, 1800))
        with self.assertRaises(ValueError):
            plan({"purge_min_utc": 1440})


if __name__ == "__main__":
    unittest.main(verbosity=2)
