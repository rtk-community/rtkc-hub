# SPDX-License-Identifier: AGPL-3.0-or-later
import contextlib
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent))
import banc


class Campagne(unittest.TestCase):
    def test_sans_mesure(self):
        with tempfile.TemporaryDirectory() as dossier:
            d = Path(dossier)
            banc.rapport(d, 3)
            self.assertEqual((d / "rapport.html").read_text(), banc.page([], 3))
            self.assertFalse((d / "modele.json").exists())

    def test_absence_entre_deux_releves(self):
        with tempfile.TemporaryDirectory() as dossier:
            d = Path(dossier)
            lignes = [dict(minute=m, duree_s=m * 60) for m in (1, 3)]
            p = d / "minutes.jsonl"
            p.write_text("\n".join(map(json.dumps, lignes)))
            banc.rapport(d, 3)
            self.assertEqual((d / "rapport.html").read_text(), banc.page(lignes, 3))
            p.write_text('{"minute": 2}\n{"minute": 2}\n')
            with self.assertRaises(ValueError):
                banc.rapport(d, 3)

    def test_arret_precoce(self):
        with tempfile.TemporaryDirectory() as dossier, patch.object(banc, "Pile") as pile, \
                patch.object(banc.signal, "signal"), patch.object(banc.os, "umask"), \
                patch.object(banc.os, "getuid", return_value=1000), \
                patch.object(banc, "verifier_reseau"), contextlib.redirect_stdout(io.StringIO()):
            pile.return_value.demarrer.side_effect = KeyboardInterrupt
            d = Path(dossier) / "campagne"
            self.assertEqual(banc.campagne(d), 1)
            pile.return_value.fermer.assert_called_once()
            self.assertTrue((d / "rapport.html").is_file())
            bilan = json.loads((d / "bilan.json").read_text())
            self.assertEqual((bilan["etat"], bilan["minutes"]), ("interrompu", 0))
            modeles = json.loads((d / "modele.json").read_text())
            self.assertEqual([x["dispersion_s"] for x in modeles], [0, 10, 30])
            self.assertTrue(all(x["essai"] == "modele" for x in modeles))


if __name__ == "__main__":
    unittest.main()
