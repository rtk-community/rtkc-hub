# SPDX-License-Identifier: AGPL-3.0-or-later
import unittest

from scenario_caster import selection, simuler


class Capacite(unittest.TestCase):
    def test_instantane(self):
        r = simuler(10, 100, budget=10, dispersion=0)
        self.assertEqual((r["pic_demandes"], r["pic_file_restante"], r["pic_admis"]), (100, 90, 10))
        self.assertEqual(r["secondes_rover"]["deconnecte"], sum(range(10)) * 10)
        self.assertEqual(r["pire_trou_s"], 9)

    def test_rejeu_general(self):
        r = simuler(10, 10, 10, 0)
        self.assertEqual(r["secondes_rover"]["rejeu"], 30)
        self.assertEqual(r["pire_trou_s"], 3)
        self.assertNotIn("silence", r["secondes_rover"])

    def test_stabilite(self):
        self.assertEqual(selection(0, 1, 1, ["frais", "frais"], [1, 4]), 1)
        self.assertEqual(selection(0, 1, 1, ["frais", "frais"], [3, 5]), 0)
        self.assertEqual(selection(0, 1, 1, ["silence", "rejeu"], [0, 0]), 1)
        self.assertEqual(selection(0, 1, 1, ["frais", "silence"], [1, 0]), 0)

    def test_reproductible(self):
        r = simuler(20, 200, 15, 5)
        self.assertEqual(r, simuler(20, 200, 15, 5))
        self.assertEqual(r["reprises"], 200)
        self.assertLessEqual(r["pic_admis"], 15)
        self.assertLess(r["pic_demandes"], 200)
        self.assertEqual(sum(r["secondes_rover"].values()), 200 * r["secondes"])

    def test_bornes(self):
        for param in (dict(bases=1), dict(rovers=10001), dict(budget=0), dict(dispersion=-1)):
            with self.assertRaises(ValueError):
                simuler(**param)


if __name__ == "__main__":
    unittest.main()
