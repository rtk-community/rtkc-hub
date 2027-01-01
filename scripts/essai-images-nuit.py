#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Joue le choix de l'architecture du flux, sans lancer de construction ni de publication."""
import os
from pathlib import Path
import re
import subprocess
import tempfile
import textwrap

RACINE = Path(__file__).resolve().parents[1]
FLUX = (RACINE / ".github/workflows/images.yml").read_text(encoding="utf-8")


def verifier():
    horaires = re.findall(r'^\s*- cron: "([^"]+)"$', FLUX, re.M)
    assert sorted(horaires) == ["23 3 * * *", "23 5 * * 0"], horaires
    code = FLUX.split("        id: cible\n", 1)[1].split("        run: |\n", 1)[1].split("\n      - ", 1)[0]
    with tempfile.TemporaryDirectory() as dossier:
        fichier = Path(dossier) / "sortie"
        for heure, choix, attendu in (("23 3 * * *", "", "amd64"), ("23 5 * * 0", "", "arm64"),
                                      ("", "amd64", "amd64"), ("", "arm64", "arm64"), ("", "autre", None)):
            fichier.write_text("", encoding="utf-8")
            env = dict(os.environ, HORAIRE=heure, CHOIX=choix, GITHUB_OUTPUT=str(fichier))
            p = subprocess.run(["bash", "-eu", "-c", textwrap.dedent(code)], env=env, cwd=dossier)
            sortie = fichier.read_text(encoding="utf-8").strip()
            if attendu:
                assert p.returncode == 0 and sortie == "arch=" + attendu, (heure, choix, sortie)
            else:
                assert p.returncode != 0 and not sortie
    cible = "${{ steps.cible.outputs.arch }}"
    assert "if: steps.cible.outputs.arch == 'arm64'" in FLUX
    assert "setup-qemu-action@" in FLUX
    recettes = FLUX.split("uses: docker/build-push-action@")[1:]
    assert len(recettes) == 3
    for etape in recettes:
        bloc = etape.split("\n      - ", 1)[0]
        assert "platforms: linux/" + cible in bloc and "push: false" in bloc
        assert bloc.count("scope=") == 2 and bloc.count("-" + cible) == 2
    assert "arm64|amd64)" in (RACINE / "deploy/installer-debian.sh").read_text(encoding="utf-8")
    for chemin in ("README.md", "README.en.md"):
        texte = (RACINE / chemin).read_text(encoding="utf-8")
        assert "amd64" in texte and "arm64" in texte
    print("Deux horaires, deux choix manuels, choix invalide refusé, trois images sans publication.")


if __name__ == "__main__":
    verifier()
