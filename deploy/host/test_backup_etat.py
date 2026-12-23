#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""rtkc-hub-backup.sh écrit son état (data/host/backup.json) sans suivre de lien.

Le dossier data/host appartient à l'agent du serveur, sans privilèges, et le script tourne en root :
un lien symbolique posé à la place de backup.json, ou de son fichier temporaire, ne doit ni être lu
ni faire écrire ailleurs. Dossier temporaire seulement, sauvegarde non configurée.
"""
import json
import os
import pathlib
import stat
import subprocess
import tempfile
import unittest

SCRIPT = pathlib.Path(__file__).with_name("rtkc-hub-backup.sh")


class EtatDeSauvegarde(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.hub = pathlib.Path(self.tmp.name) / "hub"
        (self.hub / "data/host").mkdir(parents=True)
        self.etat = self.hub / "data/host/backup.json"
        self.dehors = pathlib.Path(self.tmp.name) / "dehors.json"

    def tearDown(self):
        self.tmp.cleanup()

    def passe(self):
        r = subprocess.run(["bash", str(SCRIPT)], env=dict(os.environ, HUB_DIR=str(self.hub)),
                           capture_output=True, text=True, timeout=30)
        self.assertEqual(r.returncode, 0, r.stderr)

    def test_etat_ecrit_et_prive(self):
        self.passe()
        etat = json.loads(self.etat.read_text())
        self.assertEqual((etat["configured"], etat["ok"], etat["offsite_at_utc"]), (False, False, None))
        self.assertEqual(stat.S_IMODE(self.etat.stat().st_mode), 0o600)
        self.assertEqual([p.name for p in self.etat.parent.iterdir()], ["backup.json"])

    def test_ancienne_date_hors_machine_gardee(self):
        self.etat.write_text(json.dumps({"offsite_at_utc": "2026-12-01T03:00:00Z"}))
        self.passe()
        self.assertEqual(json.loads(self.etat.read_text())["offsite_at_utc"], "2026-12-01T03:00:00Z")

    def test_lien_a_la_place_de_l_etat(self):
        self.dehors.write_text(json.dumps({"offsite_at_utc": "2026-12-01T03:00:00Z", "secret": 1}))
        self.etat.symlink_to(self.dehors)
        self.passe()
        self.assertFalse(self.etat.is_symlink())
        # la cible n'est ni lue (date non reprise) ni modifiée
        self.assertIsNone(json.loads(self.etat.read_text())["offsite_at_utc"])
        self.assertEqual(json.loads(self.dehors.read_text())["secret"], 1)

    def test_lien_a_la_place_de_l_ancien_fichier_temporaire(self):
        self.dehors.write_text("intact")
        (self.hub / "data/host/backup.json.tmp").symlink_to(self.dehors)
        self.passe()
        self.assertEqual(self.dehors.read_text(), "intact")
        self.assertIn("configured", json.loads(self.etat.read_text()))


if __name__ == "__main__":
    unittest.main()
