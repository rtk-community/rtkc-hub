# SPDX-License-Identifier: AGPL-3.0-or-later
"""Essais de préparation avec des verdicts inventés. Aucun service lancé."""
import unittest
import json
from preparer import sans_doublons
from preparer import plan, preuve, B, COURTE, ACTIVITES, PROFILS


def ok(n):
    return {"machine": "petit", "revision": "de5d30a", "n": n, "code": 0, "critere_ecrit": True, "complet": True}


def exemple():
    return {"repos": [ok(0)], "corrections_presentes": True,
            "avant": [[ok(n) for n in COURTE] for _ in range(3)],
            "apres": [[dict(ok(n), revision="abcdef0") for n in COURTE] for _ in range(3)],
            "progression": list(map(ok, B))}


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
                     {"progression": [ok(1)]}, {**exemple(), "corrections_presentes": False}, {"cle_inattendue": "x"}):
            with self.assertRaises(ValueError):
                plan(args)

    def test_arret(self):
        for e in [{"code": i, "complet": i != 4} for i in (1, 2, 3, 4)] + [{"complet": False}, {"critere_ecrit": False},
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

    def test_parametres(self):
        p = plan(exemple())
        self.assertEqual(p["courtes"]["profil"], "petit")
        self.assertEqual([x["stations"] for x in p["courtes"]["avant"]], [100, 200, 300, 400, 500])
        for x in p["courtes"]["avant"] + p["series"]["B"]["points"]:
            self.assertEqual((x["chauffe_s"], x["mesure_s"], x["pas_ressources_s"]), (120, 300, 5))
            self.assertEqual(x["usagers"], max(5, x["stations"] // 100))
        with self.assertRaises(ValueError):
            json.loads('{"profil":"petit","profil":"grand"}', object_pairs_hook=sans_doublons)
        with self.assertRaises(ValueError):
            plan({"lecteur_ms": 5001})
        self.assertEqual(plan({"lecteur_ms": 5000})["series"]["C"]["intervalle_lecture_ms"], 5000)
        self.assertEqual(p["series"]["E"]["validations_manquantes"], ["C", "D"])

    def test_trois_paires(self):
        for k in ("avant", "apres"):
            for count in (0, 1, 2):
                opts = exemple()
                opts[k] = opts[k][:count]
                with self.assertRaises(ValueError):
                    plan(opts)
            opts = exemple()
            opts[k][0][0]["machine"] = "grand"
            with self.assertRaises(ValueError):
                plan(opts)
        opts = exemple()
        opts["apres"][2] = opts["apres"][2][:2]
        opts["apres"][2][1]["code"] = 1
        self.assertEqual(plan(opts)["courtes"]["paliers_communs_par_paire"][-1], [100, 200])

    def arret_court(self, code, complet):
        for k in ("avant", "apres"):
            opts = exemple()
            opts[k][-1] = [dict(opts[k][-1][0], code=code, complet=complet)]
            if code == 1 and complet:
                self.assertTrue(plan(opts)["series"]["B"]["campagnes_courtes_terminees"])
            else:
                with self.assertRaises(ValueError):
                    plan(opts)

    def test_code_1(self):
        self.arret_court(1, True)
        self.arret_court(1, False)

    def test_code_2(self):
        self.arret_court(2, True)

    def test_code_3(self):
        self.arret_court(3, True)

    def test_code_4(self):
        self.arret_court(4, False)
        with self.assertRaises(ValueError):
            preuve([dict(ok(1), code=4)], B)

    def test_endurance(self):
        opts = exemple()
        self.assertIsNone(plan(opts)["series"]["E"]["stations"])
        e = plan({**opts, "courts_valides": True, "c_valide": True, "d_valide": True, "purge_min_utc": 0, "sauvegarde_min_utc": 1439})["series"]["E"]
        self.assertEqual((e["stations"], e["mesure_s"], e["repos_s"]), (10000, 86400, 1800))
        with self.assertRaises(ValueError):
            plan({"purge_min_utc": 1440})


if __name__ == "__main__":
    unittest.main(verbosity=2)
