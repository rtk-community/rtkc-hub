"""Unités systemd de la Station sous leur nom rtkc (deploy/station/install.sh, renommage rtkc).

    python3 -m pytest deploy/station/test_unites_station.py
"""
import os
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
INSTALL = (HERE / "install.sh").read_text()
FONCTION = re.search(r"^poser_unite\(\) \{.*?^\}", INSTALL, re.S | re.M).group(0)


class PoserUnite(unittest.TestCase):
    def lancer(self, unites):
        bin_ = unites.parent / "bin"
        bin_.mkdir(exist_ok=True)
        journal = unites.parent / "systemctl.log"
        (bin_ / "systemctl").write_text(f'#!/bin/sh\necho "$@" >> "{journal}"\n')
        (bin_ / "systemctl").chmod(0o755)
        f = FONCTION.replace("/etc/systemd/system", str(unites))
        r = subprocess.run(["bash", "-euc", f + "\nposer_unite rtkc-station-os.path rtkc-station-os.path"],
                           input="[Install]\nAlias=rtkc-station-os.path\n", capture_output=True, text=True,
                           env={**os.environ, "PATH": f"{bin_}:{os.environ['PATH']}"}, timeout=20)
        self.assertEqual(r.returncode, 0, r.stderr)
        return journal.read_text().splitlines() if journal.exists() else []

    def test_pose_neuve_puis_reprise(self):
        with tempfile.TemporaryDirectory() as d:
            u = Path(d) / "unites"
            u.mkdir()
            self.assertEqual(self.lancer(u), [])
            self.assertEqual([p.name for p in u.iterdir()], ["rtkc-station-os.path"])
        with tempfile.TemporaryDirectory() as d:
            u = Path(d) / "unites"
            u.mkdir()
            (u / "rtkc-station-os.path").write_text("ancienne")
            self.assertEqual(self.lancer(u), ["disable --now rtkc-station-os.path"])
            self.assertEqual([p.name for p in u.iterdir()], ["rtkc-station-os.path"])

    def test_contre_epreuve_lien_garde(self):
        with tempfile.TemporaryDirectory() as d:
            u = Path(d) / "unites"
            u.mkdir()
            (u / "rtkc-station-os.path").write_text("nouvelle")
            (u / "rtkc-station-os.path").symlink_to("rtkc-station-os.path")
            self.assertEqual(self.lancer(u), [])
            self.assertTrue((u / "rtkc-station-os.path").is_symlink())


class Textes(unittest.TestCase):
    def test_unites_posees_sous_le_nouveau_nom_avec_alias(self):
        for nom in ("power.path", "power.service", "os.path", "os.service"):
            bloc = re.search(rf"^poser_unite rtkc-station-{re.escape(nom)} rtkc-station-{re.escape(nom)} <<EOF2\n"
                             r"(.*?)^EOF2$", INSTALL, re.S | re.M)
            self.assertIsNotNone(bloc, nom)
            self.assertIn(f"Alias=rtkc-station-{nom}\n", bloc.group(1), nom)
        self.assertIsNone(re.search(r"cat > /etc/systemd/system/rtkc-station-(power|os)", INSTALL))
        self.assertIsNone(re.search(r"enable --now rtkc-station-(power|os)", INSTALL))

    def test_inscription(self):
        unite = (HERE / "rtkc-station-enrollment.service").read_text()
        self.assertIn("Alias=rtkc-station-enrollment.service", unite)
        self.assertFalse((HERE / "rtkc-station-enrollment.service").exists())
        conf = (HERE / "enrollment-required.conf").read_text()
        self.assertIn("Requires=rtkc-station-enrollment.service", conf)


if __name__ == "__main__":
    unittest.main()
