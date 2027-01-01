#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Contrôle du chemin d'installation public. Aucun téléchargement ni lancement de commande."""
import re
import unittest
from pathlib import Path

RACINE = Path(__file__).resolve().parents[1]


def texte(nom):
    return (RACINE / nom).read_text(encoding="utf-8")


class Guides(unittest.TestCase):
    def test_machine_du_hub(self):
        for nom in ("deploy/install.sh", "docker-compose.yml", "docs/guides/installer-open-meteo.md",
                    "docs/guides/installer-vbs.md", "docs/exploitation/mise-en-service-casters-publics.md",
                    "docs/exploitation/meteo-serveur-local.md", "docs/publication.md"):
            with self.subTest(fichier=nom):
                self.assertNotRegex(texte(nom), r"(?i)\bRaspberry\b|\bPi\b")

    def test_nouvelle_installation(self):
        for nom in ("README.md", "README.en.md", "docs/manuel/fr/manuel.md", "docs/manuel/en/manual.md",
                    "docs/guides/installer-hub-maison.md", "docs/guides/installer-hub-vps.md"):
            with self.subTest(fichier=nom):
                page = texte(nom)
                self.assertNotRegex(page, r"git clone https://github.com/rtk-community/rtkc-hub|update\.sh main\b")
                self.assertNotIn("/raw/main/deploy/station/install.sh", page)
                self.assertIn("/raw/main/deploy/installer-debian.sh", page)
                option = " --vps" if nom.endswith("-vps.md") else ""
                self.assertIn("sudo bash installer-debian.sh" + option, page)
                self.assertIn("Ubuntu 24.04", page)
                self.assertIn("Debian 13", page)

    def test_restauration_avant_le_demarrage(self):
        for nom in ("docs/exploitation/restauration.md", "docs/exploitation/incidents/restauration-complete.md"):
            with self.subTest(fichier=nom):
                page = texte(nom)
                self.assertNotIn("git clone https://github.com/rtk-community/rtkc-hub", page)
                copie = page.index("sudo cp -a /chemin/sauve/.env ")
                self.assertIn("publication.md", page[:copie])
                self.assertLess(copie, page.index("sudo ./deploy/install.sh"))

    def test_retour_du_code_et_des_images(self):
        guide = texte("docs/exploitation/montee-postgresql.md")
        retour = guide.split("## Retour arrière", 1)[1]
        arret = retour.index("--sans-redemarrer")
        self.assertIn("git switch --detach", retour[arret:])
        code = retour.index("git switch --detach", arret)
        relance = retour.index("docker compose up -d", code)
        self.assertIn("docker compose build", retour[code:relance])

    def test_commandes_identiques(self):
        for fr, en in (("README.md", "README.en.md"), ("docs/manuel/fr/manuel.md", "docs/manuel/en/manual.md")):
            def lignes(nom):
                return [l.split("#")[0].strip() for l in texte(nom).splitlines()
                        if re.match(r"^\s*(curl .*/deploy/installer-debian\.sh|sudo bash installer-debian\.sh)", l)]
            with self.subTest(fichier=fr):
                self.assertGreaterEqual(len(lignes(fr)), 2)
                self.assertEqual(lignes(fr), lignes(en))
                for nom in (fr, en):
                    blocs = re.findall(r"^ *```(?:bash|sh)\n(.*?)^ *```", texte(nom), re.M | re.S)
                    install = [bloc for bloc in blocs if "installer-debian.sh" in bloc]
                    self.assertGreaterEqual(len(install), 2)
                    for bloc in install:
                        self.assertEqual(len(bloc.strip().splitlines()), 1, bloc)


if __name__ == "__main__":
    unittest.main()
