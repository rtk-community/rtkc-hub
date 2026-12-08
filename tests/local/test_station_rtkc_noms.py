"""Renommage rtkc de la Station (docs/renommage-rtkc.md) : nouveaux noms posés par install.sh,
anciens noms acceptés. Sans sudo, systemd ni récepteur : lecture des fichiers et bloc shell isolé."""
import os
import pathlib
import subprocess
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
DEPLOY = ROOT / "deploy" / "station"


def section_install(texte):
    return texte.split("[Install]", 1)[1].split("EOF", 1)[0]


class StationRtkcNoms(unittest.TestCase):
    def setUp(self):
        self.installer = (DEPLOY / "install.sh").read_text(encoding="utf-8")
        self.unite = (DEPLOY / "rtkc-station.service").read_text(encoding="utf-8")

    def test_alias_du_service_dans_les_deux_unites(self):
        # unité du dépôt et copie intégrée d'install.sh (script lancé seul) : même alias
        for texte in (self.unite, self.installer):
            install = section_install(texte)
            self.assertIn("\nAlias=rtkc-station.service\n", install)
            self.assertIn("WantedBy=multi-user.target", install)
        # contre-épreuve : le fichier de l'unité garde son ancien nom (provenance, mises à jour)
        self.assertIn("UNIT=/etc/systemd/system/rtkc-station.service", self.installer)

    def test_commande_rtkc_station_posee_et_retiree(self):
        pose = 'install -m 0755 "$TMP/$BIN" "/usr/local/bin/$BIN"\n'
        self.assertIn(pose, self.installer)
        suite = self.installer.split(pose, 1)[1]
        self.assertIn('ln -sfn "$BIN" /usr/local/bin/rtkc-station', suite.split("\n\n", 1)[0])
        desinstall = self.installer.split('if [ "$ACTION" = uninstall ]', 1)[1].split("\nfi\n", 1)[0]
        self.assertIn("/usr/local/bin/rtkc-station", desinstall)
        self.assertIn("/usr/local/bin/rtkc-station ", desinstall)

    def _urls(self, env):
        debut = self.installer.index("# Renommage rtkc (docs/renommage-rtkc.md) : RTKC_RELEASES_URL")
        fin = self.installer.index("\n", self.installer.index('SRC_URL="', debut))
        bloc = self.installer[debut:fin] + '\nprintf "%s\\n%s\\n" "$REPO_URL" "$SRC_URL"\n'
        propre = {k: v for k, v in os.environ.items() if not k.startswith(("RTKC_", "RTKC_"))}
        p = subprocess.run(["bash", "-euo", "pipefail", "-c", bloc], env={**propre, **env},
                           capture_output=True, text=True, timeout=30, check=True)
        return p.stdout.splitlines(), p.stderr

    def test_variables_anciens_noms(self):
        (rel, src), err = self._urls({})
        self.assertTrue(rel.endswith("/releases") and src.endswith(".git"))
        self.assertEqual(err, "")
        (rel, src), err = self._urls({"RTKC_RELEASES_URL": "http://127.0.0.1:9/a",
                                      "RTKC_SOURCE_URL": "http://127.0.0.1:9/b.git"})
        self.assertEqual((rel, src), ("http://127.0.0.1:9/a", "http://127.0.0.1:9/b.git"))
        self.assertEqual(err.count("lue sous son ancien nom"), 2)
        self.assertIn("RTKC_RELEASES_URL lue sous son ancien nom ; renommez-la RTKC_RELEASES_URL", err)

    def test_variables_nouveau_nom_prioritaire(self):
        (rel, src), err = self._urls({"RTKC_RELEASES_URL": "http://127.0.0.1:9/ancien",
                                      "RTKC_RELEASES_URL": "http://127.0.0.1:9/nouveau",
                                      "RTKC_SOURCE_URL": "http://127.0.0.1:9/n.git"})
        self.assertEqual((rel, src), ("http://127.0.0.1:9/nouveau", "http://127.0.0.1:9/n.git"))
        self.assertEqual(err, "")


if __name__ == "__main__":
    unittest.main()
