"""Surveillance du pare-feu sur une Station : alerte notée dans son journal (deploy/pare-feu).

    python3 -I deploy/host/test_surveillance_pare_feu.py
    sudo python3 -I deploy/host/test_surveillance_pare_feu.py     (en plus : droits des fichiers)
"""
import importlib.machinery
import importlib.util
import json
import os
from pathlib import Path
import pwd
import sys
import tempfile
import types
import unittest

OUTIL = Path(__file__).resolve().parents[1] / "pare-feu" / "rtkc-pare-feu"
ANCIENNE = '{"id":"etat-1","subject":"liaison"}\n'


def charger():
    sys.dont_write_bytecode = True
    loader = importlib.machinery.SourceFileLoader("rtkc_pare_feu_surveillance", str(OUTIL))
    mod = importlib.util.module_from_spec(importlib.util.spec_from_loader(loader.name, loader))
    loader.exec_module(mod)
    return mod


class Surveillance(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.d = Path(d.name)
        self.d.chmod(0o755)
        self.station = self.d / "station"
        self.station.mkdir(0o750)
        (self.station / "station.toml").write_text("version = 1\n")
        self.journal = self.station / "journal-etats.jsonl"
        bin_ = self.d / "bin"
        bin_.mkdir()
        (bin_ / "journalctl").write_text(
            "#!/bin/sh\necho 'rtkc-balayage-lan IN=eth0 OUT= SRC=192.0.2.70 DST=192.0.2.7 PROTO=TCP SPT=1 DPT=21 SYN'\n")
        (bin_ / "journalctl").chmod(0o755)
        chemin = os.environ["PATH"]
        self.addCleanup(os.environ.__setitem__, "PATH", chemin)
        os.environ["PATH"] = f"{bin_}:{chemin}"
        self.pf = charger()

    def surveiller(self):
        # État neuf à chaque passage : une adresse déjà signalée se tait pendant une heure.
        self.pf.ETAT_SURVEILLANCE = self.d / "etat" / "surveillance.json"
        self.pf.ETAT_SURVEILLANCE.unlink(missing_ok=True)
        self.pf.cmd_surveiller(types.SimpleNamespace(station=str(self.station / "station.toml"), hub=None))

    def alerte_notee(self, avant=""):
        texte = self.journal.read_text(encoding="utf-8")
        self.assertTrue(texte.startswith(avant), texte)
        lignes = [json.loads(ligne) for ligne in texte[len(avant):].splitlines()]
        self.assertEqual([(e["subject"], e["title"]) for e in lignes], [("securite", "Balayage de ports")])
        self.assertIn("192.0.2.70", lignes[0]["reason"])

    def test_alerte_notee_dans_un_journal_neuf(self):
        self.surveiller()
        self.alerte_notee()

    def test_alerte_ajoutee_au_journal(self):
        self.journal.write_text(ANCIENNE)
        self.surveiller()
        self.alerte_notee(ANCIENNE)

    def test_seul_un_fichier_ordinaire_de_la_station_est_ecrit(self):
        ailleurs = self.d / "ailleurs"
        for existe in (True, False):
            with self.subTest(existe=existe):
                if existe:
                    ailleurs.write_text("autre\n")
                self.journal.symlink_to(ailleurs)
                self.surveiller()
                self.journal.unlink()
                trouve = ailleurs.read_text() if ailleurs.exists() else None
                ailleurs.unlink(missing_ok=True)
                self.assertEqual(trouve, "autre\n" if existe else None)
        os.mkfifo(self.journal)
        lecteur = os.open(self.journal, os.O_RDONLY | os.O_NONBLOCK)
        self.addCleanup(os.close, lecteur)
        self.surveiller()
        self.assertEqual(os.read(lecteur, 4096), b"")
        self.assertEqual(sorted(p.name for p in self.station.iterdir()), ["journal-etats.jsonl", "station.toml"])


@unittest.skipUnless(os.geteuid() == 0, "à lancer avec sudo : fichiers de plusieurs comptes")
class CompteDeLaStation(Surveillance):
    """Même dossier, tenu par le compte de la Station comme sur une vraie installation."""

    def setUp(self):
        super().setUp()
        self.compte = pwd.getpwnam("nobody")
        os.chown(self.station, self.compte.pw_uid, self.compte.pw_gid)

    def alerte_notee(self, avant=""):
        super().alerte_notee(avant)
        s = self.journal.stat()
        self.assertEqual((s.st_uid, s.st_gid), (self.compte.pw_uid, self.compte.pw_gid), "journal au compte de la Station")
        self.assertEqual(sorted(p.name for p in self.station.iterdir()), ["journal-etats.jsonl", "station.toml"])

    # test_alerte_ajoutee_au_journal pose ici un journal à root, laissé par une version d'avant : il
    # est repris au compte de la Station avec ses lignes.

    def test_ajout_avec_les_seuls_droits_du_compte(self):
        ailleurs = self.d / "ailleurs"
        ailleurs.write_text("autre\n")
        os.link(ailleurs, self.journal)
        self.surveiller()
        self.assertEqual(ailleurs.read_text(), "autre\n")


if __name__ == "__main__":
    unittest.main()
