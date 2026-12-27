# SPDX-License-Identifier: AGPL-3.0-or-later
import unittest

from bilan import exemple, page, statut, synthese


class Rapport(unittest.TestCase):
    def test_exemple(self):
        etats, rovers, ressources, n = synthese(exemple(), 60)
        self.assertEqual([etats.count(i) for i in range(3)], [54, 3, 3])
        self.assertEqual(rovers["NEAR"]["degradations"], 3)
        self.assertEqual(n, 0)
        self.assertEqual(max(ressources["cpu"]), 0.4)
        self.assertEqual(len(ressources["cpu"]), 56)

    def test_absence_et_age(self):
        self.assertEqual(synthese([], 3)[0], [1, 1, 1])
        self.assertEqual(statut(dict(crc=0, epoques=60, trou_s=1, p99_ms=None)), 1)
        self.assertEqual(statut(dict(crc=0, epoques=60, trou_s=1, p99_ms=float("nan"))), 1)
        self.assertEqual(statut(dict(crc=1, epoques=60, trou_s=1, p99_ms=None)), 2)

    def test_limites(self):
        self.assertEqual(statut(dict(crc=0, epoques=55, trou_s=5, p99_ms=2000)), 0)
        self.assertEqual(statut(dict(crc=0, epoques=40), True), 0)
        self.assertEqual(statut(dict(crc=0, epoques=39), True), 2)

    def test_pid(self):
        a, b = list(exemple())[:2]
        b["services"]["caster"].update(pid=234, cpu_s=1)
        etats, _, stats, n = synthese([a, b], 2)
        self.assertEqual((etats, n), ([0, 2], 1))
        self.assertNotIn("cpu", stats)

    def test_profil_minute(self):
        a = next(exemple())
        a["sante"] = False
        self.assertEqual(synthese([a], 1)[0], [2])
        a["sante"] = True
        a["duree_s"] = 63
        self.assertEqual(synthese([a], 1)[0], [2])

    def test_doublon(self):
        a = next(exemple())
        with self.assertRaises(ValueError):
            synthese([a, a], 2)

    def test_ne_pas_restituer_les_champs_libres(self):
        a = next(exemple())
        a["libelle"] = "information non publique"
        rendu = page([a], 1)
        self.assertNotIn(a["libelle"], rendu)
        self.assertNotIn("<script", rendu)
        self.assertIn("—", rendu)

    def test_semaine(self):
        def semaine():
            a = next(exemple())
            for minute in range(1, 10081):
                a.update(minute=minute, duree_s=minute * 60)
                yield a
        etats, _, _, _ = synthese(semaine(), 10080)
        self.assertEqual(etats.count(0), 10080)


if __name__ == "__main__":
    unittest.main()
