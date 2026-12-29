"""Unités de l'hôte du hub sous leur nom rtkc (deploy/host/unites.sh, renommage rtkc).

    python3 -m pytest deploy/host/test_unites.py
"""
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
DEPLOY = HERE.parent
# Ancien préfixe, lu dans unites.sh (nom protégé de la marque : le même dans la copie publiée, où
# un ancien nom écrit en entier dans cet essai serait renommé).
ANCIEN = re.search(r"^RTKC_ANCIEN_PREFIXE=(\S+)$", (HERE / "unites.sh").read_text(), re.M).group(1)
MARQUE = DEPLOY.parent / "tools" / "marque" / "marque.py"


def ancien(nom):
    return f"{ANCIEN}-{nom[len('rtkc-'):]}"


class PoserUnite(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.d = Path(d.name)
        self.unites = self.d / "unites"
        self.unites.mkdir()
        bin_ = self.d / "bin"
        bin_.mkdir()
        self.journal = self.d / "systemctl.log"
        (bin_ / "systemctl").write_text(f'#!/bin/sh\necho "$@" >> "{self.journal}"\n')
        (bin_ / "systemctl").chmod(0o755)
        self.env = {**os.environ, "PATH": f"{bin_}:{os.environ['PATH']}", "RTKC_UNITES_DIR": str(self.unites)}

    def poser(self, texte=f"[Unit]\n[Install]\nAlias={ANCIEN}-hub-host.timer\n"):
        r = subprocess.run(["bash", "-euc", f'. "{HERE / "unites.sh"}"; rtkc_poser_unite rtkc-hub-host.timer'],
                           input=texte, env=self.env, capture_output=True, text=True, timeout=20)
        self.assertEqual(r.returncode, 0, r.stderr)
        return self.journal.read_text().splitlines() if self.journal.exists() else []

    def test_pose_neuve(self):
        self.assertEqual(self.poser(), [])
        self.assertEqual(sorted(p.name for p in self.unites.iterdir()), ["rtkc-hub-host.timer"])
        self.assertIn(f"Alias={ANCIEN}-hub-host.timer", (self.unites / "rtkc-hub-host.timer").read_text())

    def test_reprise_d_une_ancienne_unite(self):
        (self.unites / f"{ANCIEN}-hub-host.timer").write_text("ancienne")
        self.assertEqual(self.poser(), [f"disable --now {ANCIEN}-hub-host.timer"])
        self.assertEqual(sorted(p.name for p in self.unites.iterdir()), ["rtkc-hub-host.timer"])

    def test_contre_epreuve_lien_de_l_alias_garde(self):
        # Ancien nom déjà posé comme lien (alias d'une installation renommée) : ni arrêté ni retiré.
        (self.unites / "rtkc-hub-host.timer").write_text("nouvelle")
        (self.unites / f"{ANCIEN}-hub-host.timer").symlink_to("rtkc-hub-host.timer")
        self.assertEqual(self.poser(), [])
        self.assertTrue((self.unites / f"{ANCIEN}-hub-host.timer").is_symlink())

    def test_unite_en_service_reecrite_sans_arret(self):
        # Réinstallation : l'unité rtkc en place n'est ni arrêtée ni effacée, seulement réécrite.
        (self.unites / "rtkc-hub-host.timer").write_text("en service")
        self.assertEqual(self.poser("[Unit]\n"), [])
        self.assertEqual((self.unites / "rtkc-hub-host.timer").read_text(), "[Unit]\n")

    def test_alias_de_soi_retire(self):
        # Texte de la copie publiée (la marque a renommé l'alias) : jamais d'unité alias d'elle-même.
        self.assertEqual(self.poser("[Unit]\n[Install]\nWantedBy=timers.target\nAlias=rtkc-hub-host.timer\n"), [])
        self.assertEqual((self.unites / "rtkc-hub-host.timer").read_text(), "[Unit]\n[Install]\nWantedBy=timers.target\n")


class Fichiers(unittest.TestCase):
    def test_unites_du_depot(self):
        noms = [p.name for ext in ("*.service", "*.timer", "*.path") for p in HERE.glob(ext)]
        self.assertEqual(sorted(noms), ["rtkc-hub-backup.service", "rtkc-hub-backup.timer",
                                        "rtkc-hub-host.service", "rtkc-hub-host.timer",
                                        "rtkc-hub-sauvegarde.path", "rtkc-hub-sauvegarde.service",
                                        "rtkc-hub-veille.service", "rtkc-hub-veille.timer"])
        for n in noms:
            texte = (HERE / n).read_text()
            # Dans la copie publiée, la marque en fait l'alias de soi-même, retiré à la pose (unites.sh).
            alias = f"Alias={ancien(n)}\n" if MARQUE.exists() else f"Alias={n}\n"
            if n.startswith("rtkc-hub-sauvegarde."):
                self.assertNotIn("Alias=", texte)
                self.assertIn("request.json" if n.endswith(".path") else "--sauvegarde", texte)
                # Verrou pris par une mise à jour : la demande attend le minuteur, l'unité n'est pas en échec.
                self.assertEqual("SuccessExitStatus=75\n" in texte, n.endswith(".service"))
            else:
                self.assertIn(alias, texte, n)
            self.assertNotIn("Description=RTK Community", texte, n)

    def test_scripts_n_ecrivent_plus_les_anciennes_unites(self):
        for script in ("install.sh", "update.sh"):
            texte = (DEPLOY / script).read_text()
            self.assertIsNone(re.search(rf"> */etc/systemd/system/{ANCIEN}-hub", texte), script)
            self.assertIn(". deploy/host/unites.sh", texte, script)
            self.assertIsNone(re.search(rf"enable[^\n]*{ANCIEN}-hub-", texte), script)


def bloc(texte, debut, fin):
    """Lignes de texte de la première qui contient debut jusqu'à la suivante qui contient fin."""
    lignes = texte.splitlines(keepends=True)
    i = next(n for n, l in enumerate(lignes) if debut in l)
    j = next(n for n in range(i + 1, len(lignes)) if fin in lignes[n])
    return "".join(lignes[i:j + 1])


@unittest.skipUnless(MARQUE.exists(), "outil de marque absent (copie publiée)")
class CopiePubliee(unittest.TestCase):
    """Copie publiée (tools/export-public, marque tools/marque) installée sur une machine de l'ancien
    hub. Défaut vu en service le 20/12/2026 : la marque rendait l'ancien nom égal au nouveau, et
    install.sh laissait actives les unités de l'ancien hub (minuteurs, ancien pare-feu de --vps).
    Les morceaux d'install.sh et d'update.sh de la copie sont lancés tels quels, avec un faux
    systemctl et un faux nft qui notent leurs appels."""

    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        copie = Path(cls.tmp.name) / "copie"
        for rel in ("deploy/host", "deploy/install.sh", "deploy/update.sh"):
            src = DEPLOY.parent / rel
            dst = copie / rel
            dst.parent.mkdir(parents=True, exist_ok=True)
            if src.is_dir():
                shutil.copytree(src, dst, ignore=shutil.ignore_patterns("__pycache__"))
            else:
                shutil.copy2(src, dst)
        subprocess.run(["python3", "-I", str(MARQUE), "appliquer", str(copie)],
                       check=True, capture_output=True)
        cls.copie = copie

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.d = Path(d.name)
        self.unites = self.d / "unites"
        self.unites.mkdir()
        bin_ = self.d / "bin"
        bin_.mkdir()
        self.journal = self.d / "appels.log"
        for outil in ("systemctl", "nft"):
            (bin_ / outil).write_text(f'#!/bin/sh\necho "{outil} $*" >> "{self.journal}"\n')
            (bin_ / outil).chmod(0o755)
        self.env = {**os.environ, "PATH": f"{bin_}:{os.environ['PATH']}", "RTKC_UNITES_DIR": str(self.unites),
                    "HUB_DIR": str(self.copie)}

    def lancer(self, script, morceau):
        r = subprocess.run(["bash", "-euc", morceau], cwd=self.copie, env=self.env, capture_output=True, text=True,
                           timeout=30)
        self.assertEqual(r.returncode, 0, f"{script} : {r.stderr}")
        return self.journal.read_text().splitlines() if self.journal.exists() else []

    def anciennes(self, *noms):
        for n in noms:
            (self.unites / n).write_text("[Unit]\nDescription=ancien hub\n")

    def verifier_unites(self, nouvelles):
        self.assertEqual(sorted(p.name for p in self.unites.iterdir()), sorted(nouvelles), "anciennes unités retirées")
        for n in nouvelles:
            texte = (self.unites / n).read_text()
            self.assertNotIn(f"Alias={n}\n", texte, f"{n} : alias de soi-même")
            self.assertNotIn("Alias=", texte, f"{n} : la copie ne pose aucun alias de l'ancien nom")

    def test_copie_garde_l_ancien_prefixe(self):
        texte = (self.copie / "deploy/host/unites.sh").read_text()
        self.assertRegex(texte, "(?m)^" + re.escape("RTKC_ANCIEN_PREFIXE=millipede") + "$")
        for script in ("install.sh", "update.sh"):
            for ligne in (self.copie / "deploy" / script).read_text().splitlines():
                appel = re.search(r"rtkc_poser_unite\s+(\S+)\s+([^<|\s]\S*)", ligne)
                self.assertIsNone(appel, f"{script} : ancien nom écrit en entier, renommé par la marque : {ligne}")

    def test_install_maintenance_releve_sauvegarde(self):
        noms = [f"rtkc-hub-{u}.{s}" for u in ("maintenance", "host", "backup", "veille") for s in ("service", "timer")]
        self.anciennes(*[ancien(n) for n in noms])
        texte = (self.copie / "deploy/install.sh").read_text()
        appels = self.lancer("install.sh", bloc(texte, "# --- 6. Maintenance hebdomadaire", "rtkc_unites_sauvegarde"))
        for n in noms:
            self.assertIn(f"systemctl disable --now {ancien(n)}", appels)
        self.verifier_unites(noms + ["rtkc-hub-sauvegarde.path", "rtkc-hub-sauvegarde.service"])

    def test_install_wireguard(self):
        noms = ["rtkc-hub-wg.service", "rtkc-hub-wg.path"]
        self.anciennes(f"{ANCIEN}-hub-wg.service", f"{ANCIEN}-hub-wg.path")
        texte = (self.copie / "deploy/install.sh").read_text()
        debut = texte.index("rtkc_poser_unite rtkc-hub-wg.service")
        morceau = ". deploy/host/unites.sh\n" + texte[debut:texte.index("/usr/local/sbin/rtkc-hub-wg-apply ||", debut)]
        appels = self.lancer("install.sh", morceau)
        self.assertIn(f"systemctl disable --now {ANCIEN}-hub-wg.service", appels)
        self.assertIn(f"systemctl disable --now {ANCIEN}-hub-wg.path", appels)
        self.verifier_unites(noms)

    def test_install_ancien_pare_feu_vps(self):
        texte = (self.copie / "deploy/install.sh").read_text()
        morceau = ". deploy/host/unites.sh\n" + bloc(texte, "systemctl disable --now \"$(rtkc_ancien_nom", "nft delete table")
        appels = self.lancer("install.sh", morceau)
        self.assertIn(f"systemctl disable --now {ANCIEN}-hub-pare-feu.service", appels)
        self.assertIn(f"nft delete table inet {ANCIEN}_hub_host", appels)

    def test_update(self):
        noms = [f"rtkc-hub-{u}.{s}" for u in ("host", "backup", "veille") for s in ("service", "timer")]
        self.anciennes(*[ancien(n) for n in noms])
        texte = (self.copie / "deploy/update.sh").read_text()
        appels = self.lancer("update.sh", bloc(texte, ". deploy/host/unites.sh", "systemctl enable --now"))
        for n in noms:
            self.assertIn(f"systemctl disable --now {ancien(n)}", appels)
        self.verifier_unites(noms + ["rtkc-hub-sauvegarde.path", "rtkc-hub-sauvegarde.service"])


if __name__ == "__main__":
    unittest.main()
