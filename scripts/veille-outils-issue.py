#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Tient à jour l'unique issue « Veille des outils » d'après un rapport de scripts/veille-outils.py.

  scripts/veille-outils-issue.py RAPPORT.md

La description d’une issue ouverte suit le dernier rapport ; un commentaire n'est écrit que pour une
version pas encore signalée. Une issue fermée à la main le reste tant que rien de neuf n'arrive.
Seule une issue ouverte par ce flux est modifiée : le même titre écrit par quelqu'un d'autre ne
compte pas. Passe par « gh » (GH_TOKEN, GH_REPO) ; bibliothèque standard seulement.
"""
import json
import re
import subprocess
import sys
from pathlib import Path

TITRE = "Veille des outils"
SIGNATURE = re.compile(r"<!-- veille-outils: ?(.*?) ?-->")
INCOMPLET = "<!-- veille-outils-incomplete -->"


def gh(*args, entree=None):
    return subprocess.run(["gh", *args], input=entree, check=True, capture_output=True, text=True,
                          timeout=120).stdout


def signales(texte):
    """Ensemble des « outil=version » signalés par un rapport."""
    m = SIGNATURE.search(texte)
    return {s.strip() for s in m.group(1).split(" ; ") if s.strip()} if m else set()


def publier(rapport, gh=gh):
    """Met l'issue à jour ; rend ce qui a été fait, en une phrase."""
    actuels = signales(rapport)
    # La recherche ne sert qu'à réduire la liste ; titre exact et auteur (« --app ») font foi.
    liste = json.loads(gh("issue", "list", "--app", "github-actions", "--state", "all", "--limit", "50",
                          "--search", f'"{TITRE}" in:title sort:created-desc', "--json", "number,title,state,body"))
    issue = next((i for i in liste if i["title"] == TITRE), None)
    if issue is None:
        if not actuels:
            return "rien à signaler"
        gh("issue", "create", "--title", TITRE, "--body-file", "-", entree=rapport)
        return "issue ouverte"
    avant, numero = signales(issue["body"] or ""), str(issue["number"])
    nouveaux = sorted(actuels - avant)
    if issue["state"] != "OPEN" and not nouveaux:
        return "rien de nouveau depuis le dernier rapport"
    if INCOMPLET in rapport:
        # Un outil non lu peut revenir la semaine suivante. Un rapport complet
        # remplacera cette mémoire, y compris pour les versions adoptées.
        signature = " ; ".join(sorted(avant | actuels))
        rapport = SIGNATURE.sub(lambda _: f"<!-- veille-outils: {signature} -->", rapport, count=1)
    if rapport == issue["body"]:
        return "rien de nouveau depuis le dernier rapport"
    gh("issue", "edit", numero, "--body-file", "-", entree=rapport)
    if not nouveaux:
        return "rapport mis à jour, sans commentaire"
    if issue["state"] != "OPEN":
        gh("issue", "reopen", numero)
    gh("issue", "comment", numero, "--body-file", "-",
       entree="Nouveau dans le rapport ci-dessus :\n\n" + "".join(f"- {n}\n" for n in nouveaux))
    return f"{len(nouveaux)} nouveauté(s) signalée(s)"


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    try:
        print(publier(Path(sys.argv[1]).read_text(encoding="utf-8")))
    except subprocess.CalledProcessError as e:
        sys.exit(f"gh a échoué : {e.stderr.strip()}")
