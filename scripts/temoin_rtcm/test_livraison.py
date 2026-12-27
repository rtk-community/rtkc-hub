# SPDX-License-Identifier: AGPL-3.0-or-later
"""Même comptage pour les scénarios de filtrage, bascule et panne de service."""
import sys
import unittest
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent))
from temoin import crc24q
from livraison import relever


def paquet(n):
    base = b'\xd3\x00\x02' + bytes([0x43, n])
    return base + crc24q(base).to_bytes(3, 'big')


A, B, C = map(paquet, (1, 2, 3))


class Reception(unittest.TestCase):
    def test_repetition_legitime(self):
        r, _, _ = relever([A, B, A], A + B)
        self.assertEqual(r['absences'], [3])
        self.assertEqual(r['rangs'], [1, 2])
        self.assertFalse(r['conforme'])

    def test_bords_et_ordre(self):
        r, _, _ = relever([A, B, C, A], C + B)
        self.assertEqual(r['absences'], [1, 4])
        self.assertEqual(r['inversions'], 1)
        self.assertEqual(r['rangs'], [3, 2])

    def test_ajout_et_doublon(self):
        r, _, _ = relever([A, B], A + B + C + A)
        self.assertEqual((r['ajouts'], r['doublons']), (1, 1))
        self.assertFalse(r['conforme'])

    def test_trame_alteree(self):
        r, _, _ = relever([A, B], A + B[:-1] + bytes([B[-1] ^ 1]))
        self.assertEqual(r['absences'], [2])
        self.assertEqual(r['crc'], 1)
        self.assertFalse(r['conforme'])

    def test_aucune_reception(self):
        self.assertFalse(relever([], b'')[0]['conforme'])
        self.assertEqual(relever([A], b'')[0]['absences'], [1])

    def test_dates(self):
        for valeur in (float('nan'), float('inf'), -1):
            with self.assertRaises(ValueError):
                relever([A], A, [0] * 7 + [valeur])
        with self.assertRaises(ValueError):
            relever([A], A, [0])
        self.assertTrue(relever([A, A], A + A, [0] * 8 + [1] * 8)[0]['conforme'])


if __name__ == '__main__':
    unittest.main()
