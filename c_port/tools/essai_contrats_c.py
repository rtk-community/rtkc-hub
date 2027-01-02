#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Frontières IGS, historique RINEX et refus d'une couverture réduite."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import contrats_c as c


def charge(version, seconde):
    bits = f"{4076:012b}{version:03b}{21:08b}{seconde:020b}"
    return "x" + int(bits.ljust(80, "0"), 2).to_bytes(10, "big").hex()


def fichier(version, etiquettes):
    lignes = [f"{version:>9}{'':51}RINEX VERSION / TYPE"]
    lignes += [" " * 60 + e for e in etiquettes + ["END OF HEADER"]]
    return c.texte("\n".join(lignes))


class Contrats(unittest.TestCase):
    def test_decodage(self):
        for fonction in ("decode_ssr", "decode_igs_ssr_header"):
            for version, seconde, attendu in ((6, 604799, "ok"), (7, 0, "~"), (1, 604800, "~")):
                self.assertEqual(c.attendu(fonction, charge(version, seconde), "ok"), attendu)
            self.assertEqual(c.attendu(fonction, "x" + "ff" * 10, "autre"), "autre")

    def test_encodage(self):
        def message(version, seconde, constellation=0):
            return f"1 {version} 0 {constellation} {seconde} 0 0 0 ~ 0 1 1 ~ ~ 0 0"
        self.assertEqual(c.attendu("encode_ssr_igs", message(6, 604799), "ok"), "ok")
        self.assertEqual(c.attendu("encode_ssr_igs", message(7, 0, -1), "type"), "type")
        for version, seconde, champ in ((7, 604800, "version IGS SSR"), (1, 604800, "époque")):
            entree = message(version, seconde)
            erreur = c.attendu("encode_ssr_igs", entree, "ok")
            self.assertEqual(bytes.fromhex(erreur.split()[2][1:]).decode(), champ)
            self.assertEqual(c.attendu("encode_ssr_igs_split", entree, "ok"), f"0 0 {erreur} x 1")

    def test_pgm(self):
        pgm = "PGM / RUN BY / DATE"
        # Aucun système, un avertissement antérieur dans le rapport, aucun satellite.
        avant = "x x x x 0 ~ ~ ~ 0 0 0 0 0 1 1 1 5 x41 0"
        for version, etiquettes, ligne in (("3.05", ["COMMENT"], None), ("4.00", [pgm, pgm], None),
                                           ("4.01", ["COMMENT", pgm], 2), ("4.02", [pgm, "COMMENT", pgm], 4)):
            apres = c.attendu("rinexqc", fichier(version, etiquettes), avant)
            if ligne is None:
                self.assertEqual(apres, avant)
            else:
                self.assertEqual(apres.split()[12:17], ["1", "1", "2", "0", str(ligne)])
                self.assertIn(pgm.encode(), bytes.fromhex(apres.split()[17][1:]))
                self.assertTrue(apres.endswith(" 1 5 x41 0"))

    def test_couverture(self):
        c.couverture("corpus-engine", True, 298609, {"st_feed": 2}, {"rinexqc": 120})
        for total, ecartes, contrats in ((298608, 2, 120), (298609, 3, 120), (298609, 2, 119)):
            with self.assertRaisesRegex(SystemExit, "ÉCART de couverture"):
                c.couverture("corpus-engine", True, total, {"st_feed": ecartes}, {"rinexqc": contrats})


if __name__ == "__main__":
    unittest.main()
