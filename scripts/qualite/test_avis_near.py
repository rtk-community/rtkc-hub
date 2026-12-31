# SPDX-License-Identifier: AGPL-3.0-or-later
import unittest

from avis_near import avis


def exemple():
    return dict(admissibles=["A", "B", "C"], actuelle="A",
                minutes=[dict(debut_s=t * 60,
                              qc=[dict(mountpoint=n, window_s=60, pos_dev_m=0.01,
                                       latency_ms_avg=300, epochs=2, crc_errors=0,
                                       bands={"G": ["L1", "L2"], "E": ["E1"]})
                                  for n in ("A", "B", "C", "hors_profil")]) for t in range(12)])


class Avis(unittest.TestCase):
    def setUp(self):
        self.d = exemple()
        self.fin = [m["qc"] for m in self.d["minutes"][-3:]]

    def test_base_lente_et_pointe(self):
        self.fin[-1][0].update(latency_ms_avg=5000, pos_dev_m=1.0, epochs=0)
        self.assertEqual(avis(self.d)["bases"]["A"]["motifs"], [])
        self.assertEqual(avis(self.d)["suggestion"], "A")

    def test_bande_et_conservation(self):
        for g in self.fin:
            g[0]["bands"]["G"].remove("L2")
            g[1]["bands"]["G"].remove("L2")
        a = avis(self.d)
        self.assertEqual(a["suggestion"], "C")
        self.assertEqual(a["bases"]["A"]["bandes_perdues"], ["G/L2"])
        self.assertEqual(a["bases"]["A"]["presence"], {"E/E1": 12, "G/L1": 12, "G/L2": 9})
        self.assertNotIn("hors_profil", a["bases"])

    def test_confirmation(self):
        for g in self.fin:
            g[0].update(pos_dev_m=0.2, latency_ms_avg=5000, epochs=0)
        a = avis(self.d)
        self.assertEqual(len(a["bases"]["A"]["motifs"]), 3)
        self.assertEqual(a["suggestion"], "B")

    def test_inconnu(self):
        for g in self.fin:
            g[0].update(pos_dev_m=0.2)
        self.fin[-1][1]["latency_ms_avg"] = None
        self.assertEqual(avis(self.d)["suggestion"], "A")

    def test_bande_intermittente(self):
        for g in self.fin:
            g[0]["pos_dev_m"] = 0.2
            g[1]["bands"]["G"].remove("L2")
        self.fin[-1][0]["bands"]["G"].remove("L2")
        self.assertEqual(avis(self.d)["suggestion"], "C")

    def test_dernier_recours(self):
        for g in self.fin:
            for f in g:
                f["pos_dev_m"] = 0.2
        a = avis(self.d)
        self.assertIn("dernier recours", a["raison"])
        self.assertEqual(a["suggestion"], "A")

    def test_reference_absente(self):
        self.d["minutes"][0]["qc"].pop(0)
        a = avis(self.d)
        self.assertFalse(a["bases"]["A"]["comparable"])
        self.assertEqual(a["suggestion"], "A")

    def test_pas_de_double_comptage(self):
        self.fin[0].append(self.fin[0][0])
        with self.assertRaises(ValueError):
            avis(self.d)

    def test_trou_temporel(self):
        self.d["minutes"][-1]["debut_s"] += 60
        with self.assertRaises(ValueError):
            avis(self.d)


if __name__ == "__main__":
    unittest.main()
