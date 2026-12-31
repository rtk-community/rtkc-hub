# SPDX-License-Identifier: AGPL-3.0-or-later
"""Contre-épreuves de la comparaison avec le détail historique de gnss-sim."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from compare_sim_flotte import detail_historique  # noqa: E402


class Detail(unittest.TestCase):
    avant = '{"reconnexion_ms_max":1.00'
    apres = ',"gga_envoyees":3}'
    ajout = ',"coupures_plus_10s":1,"coupure_max_ms":10000.000001'

    def test_octets(self):
        ligne = self.avant + self.ajout + self.apres
        self.assertEqual(detail_historique(ligne), self.avant + self.apres)
        self.assertNotEqual(detail_historique(ligne.replace('1.00,', '1.0,')), self.avant + self.apres)
        self.assertNotEqual(detail_historique('{"autre":4' + self.ajout + self.apres), self.avant + self.apres)
        limite = ',"coupures_plus_10s":0,"coupure_max_ms":10000'
        self.assertEqual(detail_historique(self.avant + limite + self.apres), self.avant + self.apres)

    def test_obligatoires(self):
        for ajout in ('', self.ajout * 2, self.ajout.replace(':1,', ':0,'),
                      self.ajout.replace('10000.000001', '10000'), self.ajout.replace(':1,', ':true,'),
                      self.ajout.replace('10000.000001', '-1'), ',"coupure_max_ms":0'):
            with self.subTest(ajout=ajout), self.assertRaises(ValueError):
                detail_historique(self.avant + ajout + self.apres)


if __name__ == '__main__':
    unittest.main()
