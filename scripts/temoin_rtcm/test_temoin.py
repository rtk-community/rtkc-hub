# SPDX-License-Identifier: AGPL-3.0-or-later
"""Cas entièrement synthétiques, sans capture ni position réelle."""

import unittest
from io import BytesIO
from unittest.mock import patch

import temoin


def encapsuler(charge):
    corps = b"\xd3" + len(charge).to_bytes(2, "big") + charge
    return corps + temoin.crc24q(corps).to_bytes(3, "big")


def factice(numero, taille, marque=0):
    return encapsuler((numero << 4).to_bytes(2, "big") + bytes([marque]) * (taille - 2))


A = factice(1005, 19)
B = factice(1077, 42)
C = factice(1006, 21)


def examiner(a, b):
    return temoin.analyser(BytesIO(a), BytesIO(b))


class Essais(unittest.TestCase):
    def test_vecteur_crc_independant(self):
        self.assertEqual(temoin.crc24q(b"123456789"), 0xCDE703)

    def test_flux_identiques_et_types_observes(self):
        flux = A + B + C + factice(1131, 21, 0xD3) + factice(1080, 3) + factice(1078, 3)
        rapport, code = examiner(flux, flux)
        self.assertEqual(code, 0)
        self.assertEqual(rapport["rover"]["types_msm_observes"], {1077: 1, 1131: 1})
        self.assertEqual(rapport["entree"]["references_longueur_correcte"], {1005: 1, 1006: 1})
        self.assertEqual(rapport["comparaison"]["hors_ordre_fifo"], 0)

    def test_meme_type_charges_distinctes(self):
        rapport, code = examiner(A + B, A + factice(1077, 42, 1))
        self.assertEqual(code, 1)
        bilan = rapport["comparaison"]
        self.assertEqual(bilan["manquantes_au_rover"], 1)
        self.assertEqual(bilan["ajouts_inedits"], 1)
        self.assertEqual(bilan["doublons_excedentaires_au_rover"], 0)
        self.assertIsNone(bilan["hors_ordre_fifo"])

    def test_ordre_doublons_et_repetitions_normales(self):
        rapport, code = examiner(A + B + A + C, B + A + A + A + C)
        self.assertEqual(code, 1)
        bilan = rapport["comparaison"]
        self.assertEqual(bilan["communes"], 4)
        self.assertEqual(bilan["manquantes_au_rover"], 0)
        self.assertEqual(bilan["doublons_excedentaires_au_rover"], 1)
        self.assertEqual(bilan["repetitions_entree"], 1)
        self.assertEqual(bilan["repetitions_rover"], 2)
        self.assertEqual(bilan["identites_communes_repetees"], 1)
        self.assertEqual(bilan["hors_ordre_fifo"], 1)
        self.assertEqual(examiner(A + A, A + A)[1], 0)

    def test_perte_debut_sans_desordre(self):
        rapport, code = examiner(A + B + C, B + C)
        self.assertEqual(code, 1)
        self.assertEqual(rapport["comparaison"]["manquantes_au_rover"], 1)
        self.assertEqual(rapport["comparaison"]["hors_ordre_fifo"], 0)

    def test_references_absentes_et_longueurs_erronees(self):
        flux = factice(1005, 18) + factice(1006, 22)
        rapport, code = examiner(flux, B)
        self.assertEqual(code, 1)
        self.assertTrue(rapport["rover"]["reference_absente_ou_incorrecte"])
        self.assertTrue(rapport["entree"]["reference_absente_ou_incorrecte"])
        self.assertEqual(rapport["entree"]["references_longueur_incorrecte"], {1005: 1, 1006: 1})
        self.assertEqual(examiner(A + flux, A + flux)[1], 1)

    def test_resynchronisation(self):
        mauvais = B[:-1] + bytes([B[-1] ^ 1])
        bruit = b"\x00\xd3\xff" + mauvais + b"\xd3\x03\xff"
        rapport, code = examiner(bruit + A + b"\xd3", A)
        self.assertEqual(code, 1)
        bilan = rapport["entree"]
        self.assertEqual(bilan["octets_hors_trames"], len(bruit) + 1)
        self.assertGreaterEqual(bilan["candidats_bits_reserves_invalides"], 1)
        self.assertGreaterEqual(bilan["candidats_crc_incorrect"], 1)
        self.assertGreaterEqual(bilan["candidats_tronques"], 2)
        self.assertEqual(rapport["comparaison"]["communes"], 1)

    def test_extraits_inexploitables(self):
        for incomplet in (b"", b"abc", A[:2], A[:-1], B[:-1] + bytes([B[-1] ^ 1])):
            for a, b in ((A, incomplet), (incomplet, A)):
                rapport, code = examiner(a, b)
                self.assertEqual(code, 2)
                self.assertIsNone(rapport["comparaison"])

    def test_charge_trop_courte(self):
        flux = A + encapsuler(b"") + encapsuler(b"\x01")
        rapport, code = examiner(flux, flux)
        self.assertEqual(code, 1)
        self.assertEqual(rapport["rover"]["sans_type_lisible"], 2)

    def test_plafonds_sans_rapport_partiel(self):
        for plafond in ("MAX_OCTETS", "MAX_TRAMES", "MAX_TRAVAIL_CRC"):
            with patch.object(temoin, plafond, 1), self.assertRaises(ValueError):
                examiner(A + B, A)


if __name__ == "__main__":
    unittest.main()
