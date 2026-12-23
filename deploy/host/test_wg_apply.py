#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""rtkc-hub-wg-apply ne recopie que des lignes de pairs.

peers.conf est écrit par le back-office (conteneur sans privilèges) et l'outil tourne en root : une
section [Interface] avec PostUp, ou un lien symbolique, fait refuser le fichier et l'ancienne
configuration reste en place. Tout se passe dans un dossier temporaire, avec de faux « wg »,
« wg-quick », « ip » et « systemctl ».
"""
import base64
import os
import pathlib
import subprocess
import tempfile
import unittest

RACINE = pathlib.Path(__file__).resolve().parents[2]
CLE = base64.b64encode(bytes(range(32))).decode()
BON = f"# Généré par le hub\n\n# BASE1\n[Peer]\nPublicKey = {CLE}\nAllowedIPs = 10.77.0.5/32\n"


class WgApply(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        t = pathlib.Path(self.tmp.name)
        self.pairs = t / "hub/data/wireguard/peers.conf"
        self.wg = t / "wg"
        self.pairs.parent.mkdir(parents=True)
        self.wg.mkdir()
        (t / "bin").mkdir()
        (self.wg / "wghub.base").write_text("[Interface]\nPrivateKey = essai\n")
        for nom in ("ip", "wg", "wg-quick", "systemctl"):
            p = t / "bin" / nom
            p.write_text("#!/bin/sh\nexit 0\n")
            p.chmod(0o755)
        self.outil = t / "apply"
        subprocess.run(["bash", "-c", '. deploy/host/wg-apply.sh; poser_wg_apply "$1" "$2" "$3"', "-",
                        str(t / "hub"), str(self.outil), str(self.wg)], cwd=RACINE, check=True)
        self.env = dict(os.environ, PATH=f"{t / 'bin'}:{os.environ['PATH']}")

    def tearDown(self):
        self.tmp.cleanup()

    def appliquer(self):
        return subprocess.run([str(self.outil)], env=self.env, capture_output=True, text=True)

    def test_pairs_du_hub_acceptes(self):
        self.pairs.write_text(BON)
        self.assertEqual(self.appliquer().returncode, 0)
        conf = (self.wg / "wghub.conf").read_text()
        self.assertTrue(conf.startswith("[Interface]\nPrivateKey = essai\n"))
        self.assertIn(f"PublicKey = {CLE}", conf)
        self.assertEqual(os.stat(self.wg / "wghub.conf").st_mode & 0o777, 0o600)

    def test_lignes_etrangeres_refusees(self):
        self.pairs.write_text(BON)
        self.assertEqual(self.appliquer().returncode, 0)
        avant = (self.wg / "wghub.conf").read_bytes()
        for piege in ("[Interface]\nPostUp = touch /tmp/pris\n", "PostUp = id\n", "PreDown=id\n",
                      "PublicKey = trop-court\n", "AllowedIPs = 10.0.0.1/32; id\n", "[Peer]\rPostUp = id\n",
                      "SaveConfig = true\n", "Table = off\n"):
            with self.subTest(piege=piege):
                self.pairs.write_text(BON + piege)
                r = self.appliquer()
                self.assertNotEqual(r.returncode, 0)
                self.assertIn("ancienne configuration gardée", r.stderr)
                self.assertEqual((self.wg / "wghub.conf").read_bytes(), avant)
        self.assertEqual(sorted(p.name for p in self.wg.iterdir()), ["wghub.base", "wghub.conf"])

    def test_lien_symbolique_refuse(self):
        cible = pathlib.Path(self.tmp.name) / "ailleurs"
        cible.write_text(BON)
        self.pairs.symlink_to(cible)
        self.assertNotEqual(self.appliquer().returncode, 0)
        self.assertFalse((self.wg / "wghub.conf").exists())


if __name__ == "__main__":
    unittest.main()
