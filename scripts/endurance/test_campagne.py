# SPDX-License-Identifier: AGPL-3.0-or-later
import contextlib
import io
import hashlib
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent))
import banc
import pile
from mesure import DUREE, MINUTES, REPRISES, ROVERS


class Campagne(unittest.TestCase):
    def test_rapport_et_banc_partagent_la_limite_age(self):
        from sante_caster.bilan import statut
        from mesure import AGE_MAX_MS
        f = dict(crc=0, epoques=60, trou_s=1, p99_ms=400, age_max_ms=AGE_MAX_MS)
        self.assertEqual(statut(f), 0)
        self.assertEqual(statut(dict(f, age_max_ms=AGE_MAX_MS + 1)), 2)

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

    def livraison(self, racine):
        (racine / "bin").mkdir()
        for nom in pile.PROGRAMMES:
            f = racine / "bin" / nom
            f.write_bytes(nom.encode())
            f.chmod(0o500)
        data = racine / "share/rtkc-hub"
        for nom in ("migrations", "manuel", "static", "polices"):
            (data / nom).mkdir(parents=True)
        (data / "charte.css").touch()

    def test_livraison_hors_ligne(self):
        with tempfile.TemporaryDirectory() as dossier, \
                patch("subprocess.Popen", side_effect=AssertionError), \
                patch("socket.socket", side_effect=AssertionError), \
                contextlib.redirect_stdout(io.StringIO()) as out:
            racine = Path(dossier)
            self.livraison(racine)
            self.assertEqual(banc.main(["--a-blanc", "--livraison", dossier]), 0)
            empreintes = json.loads(out.getvalue())["sha256"]
            self.assertEqual(empreintes, {n: hashlib.sha256(n.encode()).hexdigest() for n in pile.PROGRAMMES})
            prive = racine / "prive"
            prive.mkdir()
            p = pile.Pile(prive, racine)
            p.preparer()
            self.assertEqual(pile.empreintes(p.programmes()), empreintes)
            self.assertEqual(p.env["MH_POLLER"], str(prive / "bin/mh-poller"))
            self.assertEqual(p.caster, prive / "bin/caster")
            (racine / "bin/gnss-qc").chmod(0o400)
            with self.assertRaisesRegex(RuntimeError, "gnss-qc"):
                banc.main(["--a-blanc", "--livraison", dossier])

    def test_bilan_json_programmes_et_pertes(self):
        def mesures(d, ensemble, prises, b):
            b.update(minutes=MINUTES, duree_s=DUREE, epoques=dict.fromkeys(ROVERS, DUREE),
                     rotations=[dict(minute=m, absentes=0, delai_s=1) for m in REPRISES],
                     lacunes_gps=dict.fromkeys(ROVERS, 0), reprises=len(REPRISES))
            b["epoques"]["NEAR"] -= 61

        with tempfile.TemporaryDirectory() as dossier, patch.object(banc, "Pile") as ensemble, \
                patch.object(banc.signal, "signal"), patch.object(banc.os, "umask"), \
                patch.object(banc.os, "getuid", return_value=1000), \
                patch.object(banc, "verifier_reseau"), patch.object(banc, "mesurer", mesures), \
                patch("subprocess.Popen", side_effect=AssertionError), contextlib.redirect_stdout(io.StringIO()):
            racine = Path(dossier)
            self.livraison(racine)
            ensemble.return_value.programmes.return_value = pile.programmes_livres(racine)
            d = racine / "resultats"
            self.assertEqual(banc.campagne(d, racine), 1)
            b = json.loads((d / "bilan.json").read_text())
            self.assertEqual(b["etat"], "echec")
            self.assertEqual(b["absentes"], {"END1": 0, "END2": 0, "NEAR": 61})
            self.assertEqual(b["sha256"], pile.empreintes(pile.programmes_livres(racine)))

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
