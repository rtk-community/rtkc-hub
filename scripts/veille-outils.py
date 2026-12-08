#!/usr/bin/env python3
"""Veille des nouvelles versions des outils importants (MRTKLIB, vbsd, RTKLIB, Ginan…).

  scripts/veille-outils.py [--config scripts/veille-outils.toml] [--racine .]

Lit la liste des outils dans veille-outils.toml, interroge chaque dépôt par « git ls-remote »
(aucun téléchargement, aucune construction), compare avec la version écrite dans le dépôt et
écrit un rapport Markdown sur la sortie standard.

Codes de sortie : 0 rien de nouveau ; 10 au moins une nouvelle version ; 1 erreur de
configuration. Un dépôt injoignable est signalé dans le rapport sans faire échouer la veille.
Bibliothèque standard seulement (Python 3.11 et plus).
"""
import argparse
import re
import subprocess
import sys
import tomllib
from pathlib import Path

# Pré-versions ignorées : on suit la dernière version publiée.
PRE = re.compile(r"(alpha|beta|rc|dev|pre|test|nightly)", re.IGNORECASE)


def ls_remote(depot, args):
    """Sortie de « git ls-remote » (lignes « empreinte<TAB>référence »).

    args : options (« --tags ») ou références (« HEAD ») ; les options précèdent le dépôt, les
    références le suivent.
    """
    options = [a for a in args if a.startswith("-")]
    refs = [a for a in args if not a.startswith("-")]
    r = subprocess.run(["git", "ls-remote", *options, depot, *refs], capture_output=True,
                       text=True, timeout=60)
    if r.returncode != 0:
        erreur = " ".join((r.stderr or "git ls-remote a échoué").split())
        raise RuntimeError(erreur[:200])
    return r.stdout


def cle_version(nom):
    """Clé de tri « naturelle » d'un nom de version (v0.7.17 > v0.7.9, b34k > b34j)."""
    morceaux = re.findall(r"\d+|[A-Za-z]+", nom)
    return [(0, int(m), "") if m.isdigit() else (1, 0, m.lower()) for m in morceaux]


def derniere_etiquette(sortie):
    """(nom, commit) de la dernière étiquette publiée, d'après la sortie de ls-remote --tags."""
    commits = {}
    for ligne in sortie.splitlines():
        if "\t" not in ligne:
            continue
        sha, ref = ligne.split("\t", 1)
        if not ref.startswith("refs/tags/"):
            continue
        nom = ref[len("refs/tags/"):]
        deref = nom.endswith("^{}")
        nom = nom[:-3] if deref else nom
        if PRE.search(nom) or not re.search(r"\d", nom):
            continue
        # Étiquette annotée : l'empreinte « ^{} » est celle du commit, elle prime.
        if deref or nom not in commits:
            commits[nom] = sha
    if not commits:
        return None
    nom = max(commits, key=cle_version)
    return nom, commits[nom]


def tete(sortie):
    """Commit de HEAD d'après la sortie de « ls-remote <dépôt> HEAD »."""
    for ligne in sortie.splitlines():
        if ligne.endswith("\tHEAD"):
            return ligne.split("\t", 1)[0]
    return None


def version_utilisee(outil, racine):
    """Version écrite dans le dépôt (ou valeur « connu » pour un outil de référence)."""
    fichier = outil.get("fichier", "")
    if not fichier:
        return outil.get("connu", "") or None
    texte = (racine / fichier).read_text(encoding="utf-8")
    m = re.search(outil["motif"], texte)
    if not m:
        raise ValueError(f"{outil['nom']} : motif introuvable dans {fichier}")
    return m.group(1)


def meme_version(utilisee, nom, commit, forme):
    """Vrai si la version utilisée est la dernière.

    forme « etiquette » : comparaison des noms (le « v » initial ne compte pas) ;
    forme « commit » : l'empreinte utilisée (complète ou abrégée, 7 caractères au moins) est un
    préfixe du commit de la dernière version.
    """
    if not utilisee:
        return False
    if forme == "etiquette":
        return utilisee.lstrip("v") == (nom or "").lstrip("v")
    u = utilisee.lower()
    return len(u) >= 7 and bool(commit) and commit.lower().startswith(u)


def examiner(outil, racine, lire=ls_remote):
    """Ligne de résultat pour un outil : dict avec nouveau (bool), utilisee, derniere, erreur."""
    res = {"nom": outil["nom"], "role": outil.get("role", ""), "nouveau": False,
           "utilisee": None, "derniere": None, "erreur": None}
    try:
        res["utilisee"] = version_utilisee(outil, racine)
    except (OSError, ValueError) as e:
        res["erreur"] = str(e)
        return res
    forme = outil.get("forme", "commit")
    try:
        if outil["suivi"] == "tag":
            d = derniere_etiquette(lire(outil["depot"], ["--tags"]))
            if d is None:
                res["erreur"] = "aucune étiquette de version"
                return res
            nom, commit = d
            res["derniere"] = f"{nom} ({commit[:10]})"
        else:
            nom, commit = None, tete(lire(outil["depot"], ["HEAD"]))
            if commit is None:
                res["erreur"] = "HEAD introuvable"
                return res
            res["derniere"] = commit[:10]
    except (RuntimeError, subprocess.TimeoutExpired, OSError) as e:
        res["erreur"] = f"dépôt injoignable : {e}"
        return res
    # Outil de référence sans fichier : « connu » est un commit (suivi head) ou un nom
    # d'étiquette (suivi tag).
    if not outil.get("fichier"):
        forme = "commit" if outil["suivi"] == "head" else "etiquette"
    res["nouveau"] = not meme_version(res["utilisee"], nom, commit, forme)
    return res


def rapport(resultats):
    """Rapport Markdown ; la dernière ligne est une signature pour ne pas répéter une alerte."""
    nouveaux = [r for r in resultats if r["nouveau"]]
    lignes = ["## Veille des outils", ""]
    if nouveaux:
        lignes.append(f"**{len(nouveaux)} nouvelle(s) version(s)** (règle : toujours la dernière "
                      "version publiée).")
    else:
        lignes.append("Rien de nouveau : chaque outil est à sa dernière version.")
    lignes += ["", "| Outil | Utilisée | Dernière | État |", "|---|---|---|---|"]
    for r in resultats:
        if r["erreur"]:
            etat = f"⚠️ {r['erreur']}"
        elif r["nouveau"]:
            etat = "🆕 nouvelle version"
        else:
            etat = "à jour"
        lignes.append(f"| {r['nom']} | {r['utilisee'] or '—'} | {r['derniere'] or '—'} | {etat} |")
    if nouveaux:
        lignes += ["", "À faire pour chaque nouvelle version : lire les changements, mettre à jour "
                   "la version dans le fichier indiqué par `scripts/veille-outils.toml` (ou la "
                   "valeur `connu` pour un outil de référence), puis passer la CI."]
        for r in nouveaux:
            lignes.append(f"- **{r['nom']}** : {r['role']}")
    sig = " ".join(f"{r['nom']}={r['derniere']}" for r in nouveaux)
    lignes += ["", f"<!-- veille-outils: {sig} -->"]
    return "\n".join(lignes) + "\n"


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--config", default="scripts/veille-outils.toml")
    ap.add_argument("--racine", default=".")
    a = ap.parse_args(argv)
    racine = Path(a.racine)
    try:
        outils = tomllib.loads((racine / a.config).read_text(encoding="utf-8"))["outil"]
    except (OSError, KeyError, tomllib.TOMLDecodeError) as e:
        print(f"configuration illisible : {e}", file=sys.stderr)
        return 1
    resultats = [examiner(o, racine) for o in outils]
    sys.stdout.write(rapport(resultats))
    return 10 if any(r["nouveau"] for r in resultats) else 0


if __name__ == "__main__":
    sys.exit(main())
