#!/usr/bin/env python3
"""Veille des nouvelles versions des outils importants (MRTKLIB, vbsd, RTKLIB, Ginan, PostgreSQL…).

  scripts/veille-outils.py [--config scripts/veille-outils.toml] [--racine .]

Lit la liste des outils dans veille-outils.toml, interroge chaque dépôt par « git ls-remote »
ou, pour une image Docker, demande au registre son empreinte (aucun téléchargement, aucune
construction), compare avec la version écrite dans le dépôt et écrit un rapport Markdown sur la
sortie standard. Le rapport ne change rien : aucune version n'est adoptée sans essai.

Codes de sortie : 0 rien de nouveau ; 10 au moins une nouvelle version ; 1 erreur de
configuration (liste illisible, fichier ou motif introuvable, aucune étiquette reconnue), même s'il
y a aussi une nouvelle version : le rapport est écrit quand même. Un dépôt injoignable est signalé
dans le rapport sans faire échouer la veille.
Bibliothèque standard seulement (Python 3.11 et plus).
"""
import argparse
import json
import os
import re
import subprocess
import sys
import time
import tomllib
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

# Pré-versions ignorées : on suit la dernière version publiée.
PRE = re.compile(r"(alpha|beta|rc|dev|pre|test|nightly)", re.IGNORECASE)
# Le nom d'une étiquette vient d'un autre dépôt et finit dans une issue : caractères simples seulement
# (ni « @ », ni « < », ni « | »).
NOM_SUR = re.compile(r"[A-Za-z0-9][A-Za-z0-9._+/-]*")
EMPREINTE = re.compile(r"sha256:[0-9a-f]{64}")
# Une panne passagère ne doit pas cacher un outil toute la semaine.
ESSAIS = 3
PAUSE_S = 5
# Index multi-architecture d'abord : c'est lui que les Dockerfile épinglent.
FORMATS = ", ".join(("application/vnd.oci.image.index.v1+json",
                     "application/vnd.docker.distribution.manifest.list.v2+json",
                     "application/vnd.oci.image.manifest.v1+json",
                     "application/vnd.docker.distribution.manifest.v2+json"))


class Configuration(ValueError):
    """La liste des outils ne correspond plus au dépôt : à corriger, jamais un simple avertissement."""


def sans_danger(texte):
    """Texte venu de l'extérieur, sans les caractères qui agissent dans une issue ou un tableau."""
    return re.sub(r"[@|<>`\[\]#]", " ", " ".join(texte.split()))[:200]


def ls_remote(depot, args):
    """Sortie de « git ls-remote » (lignes « empreinte<TAB>référence »).

    args : options (« --tags ») ou références (« HEAD ») ; les options précèdent le dépôt, les
    références le suivent.
    """
    options = [a for a in args if a.startswith("-")]
    refs = [a for a in args if not a.startswith("-")]
    # Jamais de question (mot de passe) : un dépôt retiré ou devenu privé est « injoignable ».
    env = {**os.environ, "GIT_TERMINAL_PROMPT": "0"}
    r = subprocess.run(["git", "ls-remote", *options, depot, *refs], capture_output=True,
                       text=True, timeout=60, env=env)
    if r.returncode != 0:
        raise RuntimeError(r.stderr or "git ls-remote a échoué")
    return r.stdout


def decouper_image(image):
    """(hôte, dépôt, étiquette) de « debian:trixie-slim » ou « ghcr.io/qui/quoi:1.2 »."""
    nom, sep, etiquette = image.rpartition(":")
    if not sep or not nom or "/" in etiquette:
        raise Configuration(f"image sans étiquette : {image}")
    premier, _, reste = nom.partition("/")
    if reste and ("." in premier or ":" in premier):
        return premier, reste, etiquette
    return "registry-1.docker.io", nom if reste else f"library/{nom}", etiquette


def lire_registre(image, ouvrir=urllib.request.urlopen):
    """Empreinte actuelle (index multi-architecture) d'une image, sans compte ni téléchargement.

    Requête HEAD : elle ne compte pas dans la limite de téléchargement de Docker Hub.
    """
    hote, depot, etiquette = decouper_image(image)
    url = f"https://{hote}/v2/{depot}/manifests/{etiquette}"

    def tete_du_manifeste(entetes):
        demande = urllib.request.Request(url, method="HEAD", headers={"Accept": FORMATS, **entetes})
        with ouvrir(demande, timeout=60) as rep:
            return rep.headers.get("Docker-Content-Digest", "")

    try:
        empreinte = tete_du_manifeste({})
    except urllib.error.HTTPError as e:
        defi = e.headers.get("WWW-Authenticate", "")
        e.close()
        champs = dict(re.findall(r'(\w+)="([^"]*)"', defi))
        if e.code != 401 or not champs.get("realm", "").startswith("https://"):
            raise
        question = urllib.parse.urlencode({"service": champs.get("service", ""),
                                           "scope": f"repository:{depot}:pull"})
        with ouvrir(f"{champs['realm']}?{question}", timeout=60) as rep:
            corps = json.loads(rep.read(1 << 20))
        jeton = corps.get("token") or corps.get("access_token") or ""
        empreinte = tete_du_manifeste({"Authorization": f"Bearer {jeton}"})
    if not EMPREINTE.fullmatch(empreinte):
        raise RuntimeError("le registre n'a pas donné d'empreinte")
    return empreinte


def insister(lire):
    """Lecture réseau répétée après une panne passagère ; la dernière erreur est rendue telle quelle."""
    for essai in range(ESSAIS):
        try:
            return lire()
        except Configuration:
            raise
        except (RuntimeError, subprocess.TimeoutExpired, OSError, ValueError):
            if essai == ESSAIS - 1:
                raise
            time.sleep(PAUSE_S)


def cle_version(nom):
    """Clé de tri « naturelle » d'un nom de version (v0.7.17 > v0.7.9, b34k > b34j)."""
    morceaux = re.findall(r"\d+|[A-Za-z]+", nom)
    return [(0, int(m), "") if m.isdigit() else (1, 0, m.lower()) for m in morceaux]


def etiquettes(sortie, forme=None):
    """{version: commit} des étiquettes publiées, d'après la sortie de ls-remote --tags.

    forme : expression régulière du nom entier, dont le premier groupe est la version
    (« REL_(\\d+_\\d+) » : REL_19_1 donne 19.1). Sans elle, tout nom avec un chiffre, sauf les
    pré-versions.
    """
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
        if not NOM_SUR.fullmatch(nom):
            continue
        if forme:
            m = re.fullmatch(forme, nom)
            if not m:
                continue
            nom = m.group(1).replace("_", ".")
        elif PRE.search(nom) or not re.search(r"\d", nom):
            continue
        # Étiquette annotée : l'empreinte « ^{} » est celle du commit, elle prime.
        if deref or nom not in commits:
            commits[nom] = sha
    return commits


def derniere_etiquette(sortie, forme=None):
    """(nom, commit) de la dernière étiquette publiée, ou None."""
    commits = etiquettes(sortie, forme)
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


def fichiers(outil):
    """Fichiers du dépôt où la version est écrite (« fichier » ou « fichiers »)."""
    return list(outil.get("fichiers") or filter(None, [outil.get("fichier", "")]))


def versions_utilisees(outil, racine):
    """Versions différentes écrites dans le dépôt, dans l'ordre (une seule si tout est accordé)."""
    versions = []
    for fichier in fichiers(outil):
        try:
            texte = (racine / fichier).read_text(encoding="utf-8")
        except OSError as e:
            raise Configuration(f"{outil['nom']} : fichier illisible : {fichier}") from e
        trouvees = [m.group(1) for m in re.finditer(outil["motif"], texte)]
        if not trouvees:
            raise Configuration(f"{outil['nom']} : motif introuvable dans {fichier}")
        versions += [v for v in dict.fromkeys(trouvees) if v not in versions]
    return versions


def version_utilisee(outil, racine):
    """Version écrite dans le dépôt (ou valeur « connu » pour un outil de référence)."""
    if not fichiers(outil):
        return outil.get("connu", "") or None
    return " et ".join(versions_utilisees(outil, racine))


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


def court(version):
    """Empreinte d'image abrégée pour le rapport ; toute autre version telle quelle."""
    return version[:19] if EMPREINTE.fullmatch(version) else version


def examiner(outil, racine, lire=ls_remote, registre=lire_registre):
    """Résultat pour un outil : nouveau (bool), utilisee, derniere, majeure, erreur, configuration.

    configuration : vrai si l'erreur vient de la liste des outils (la veille échoue) ; faux pour un
    dépôt injoignable (simple avertissement).
    """
    res = {"nom": outil["nom"], "role": outil.get("role", ""), "nouveau": False,
           "utilisee": None, "derniere": None, "majeure": None, "erreur": None,
           "configuration": False}
    try:
        comparer(outil, racine, res, lambda *a: insister(lambda: lire(*a)),
                 lambda *a: insister(lambda: registre(*a)))
    except (Configuration, KeyError, re.error) as e:
        res["erreur"] = f"clé absente : {e}" if isinstance(e, KeyError) else str(e)
        res["configuration"] = True
    except (RuntimeError, subprocess.TimeoutExpired, OSError, ValueError) as e:
        res["erreur"] = f"dépôt injoignable : {sans_danger(str(e))}"
    return res


def comparer(outil, racine, res, lire, registre):
    """Remplit « res » ; lève Configuration si la liste est à corriger."""
    suivi, forme = outil["suivi"], outil.get("forme", "commit")
    if suivi not in ("tag", "head", "majeure", "image"):
        raise Configuration(f"suivi inconnu : {suivi}")
    if fichiers(outil):
        utilisees = versions_utilisees(outil, racine)
    elif outil.get("connu"):
        # Outil de référence sans fichier : « connu » est un commit (suivi head) ou un nom
        # d'étiquette (suivi tag).
        utilisees = [outil["connu"]]
        forme = "commit" if suivi == "head" else "etiquette"
    else:
        raise Configuration("ni « fichier » ni « connu »")
    res["utilisee"] = " et ".join(court(v) for v in utilisees)

    if suivi == "image":
        empreinte = registre(outil["depot"])
        res["derniere"] = court(empreinte)
        res["nouveau"] = any(v != empreinte for v in utilisees)
        return
    if suivi == "head":
        commit = tete(lire(outil["depot"], ["HEAD"]))
        if commit is None:
            raise RuntimeError("HEAD introuvable")
        res["derniere"] = commit[:10]
        res["nouveau"] = not all(meme_version(v, None, commit, "commit") for v in utilisees)
        return

    versions = etiquettes(lire(outil["depot"], ["--tags"]), outil.get("etiquette"))
    if not versions:
        raise Configuration("aucune étiquette de version")
    if suivi == "majeure":
        # Les données d'une base ne se relisent pas d'une version majeure à l'autre : on compare dans la
        # majeure en service, et une majeure plus récente est dite à part.
        if len(utilisees) != 1:
            raise Configuration(f"plusieurs versions majeures écrites : {res['utilisee']}")
        version = utilisees[0]
        majeure = version.split(".")[0]
        connu = version if "." in version else outil["connu"]
        memes = [v for v in versions if v.split(".")[0] == majeure]
        if not memes or connu.split(".")[0] != majeure:
            raise Configuration(f"« connu » ({connu}) ou étiquettes sans rapport avec la version {majeure}")
        res["utilisee"] = version if "." in version else f"{majeure} (suivie depuis {connu})"
        nom = max(memes, key=cle_version)
        plus_recente = max(versions, key=cle_version)
        if cle_version(plus_recente.split(".")[0]) > cle_version(majeure):
            res["majeure"] = plus_recente
        res["nouveau"] = nom != connu
    else:
        nom = max(versions, key=cle_version)
        res["nouveau"] = not all(meme_version(v, nom, versions[nom], forme) for v in utilisees)
    res["derniere"] = f"{nom} ({versions[nom][:10]})"


def rapport(resultats):
    """Rapport Markdown ; la dernière ligne est une signature pour ne pas répéter une alerte."""
    nouveaux = [r for r in resultats if r["nouveau"]]
    majeures = [r for r in resultats if r["majeure"]]
    erreurs = [r for r in resultats if r["erreur"]]
    lignes = ["## Veille des outils", ""]
    if nouveaux:
        lignes.append(f"**{len(nouveaux)} nouvelle(s) version(s)** (règle : toujours la dernière "
                      "version publiée, une fois essayée).")
    elif erreurs:
        lignes.append("Rien de nouveau parmi les outils lus ; tous n'ont pas pu l'être.")
    else:
        lignes.append("Rien de nouveau : chaque outil est à sa dernière version.")
    lignes += ["", "| Outil | Utilisée | Dernière | État |", "|---|---|---|---|"]
    for r in resultats:
        if r["erreur"]:
            etat = f"**à corriger** : {r['erreur']}" if r["configuration"] else r["erreur"]
        elif r["nouveau"]:
            etat = "**nouvelle version**"
        else:
            etat = "à jour"
        lignes.append(f"| {r['nom']} | {r['utilisee'] or '—'} | {r['derniere'] or '—'} | {etat} |")
    if nouveaux:
        lignes += ["", "À faire pour chaque nouvelle version : lire les changements, mettre à jour "
                   "la version dans le fichier indiqué par `scripts/veille-outils.toml` (ou la "
                   "valeur `connu`), l'essayer, puis passer la CI. La veille ne modifie "
                   "aucune installation. La version utilisée dépend de l’image et des réglages locaux."]
        for r in nouveaux:
            lignes.append(f"- **{r['nom']}** : {r['role']}")
    if majeures:
        lignes += ["", "### Version majeure plus récente", "",
                   "Pas une simple mise à jour : les données en service sont à migrer."]
        for r in majeures:
            lignes.append(f"- **{r['nom']}** : {r['majeure']}")
    if any(not r["configuration"] for r in erreurs):
        lignes += ["", "<!-- veille-outils-incomplete -->"]
    sig = " ; ".join([f"{r['nom']}={r['derniere']}" for r in nouveaux]
                     + [f"{r['nom']}, majeure={r['majeure']}" for r in majeures])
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
    a_corriger = [r for r in resultats if r["configuration"]]
    for r in a_corriger:
        print(f"liste des outils à corriger : {r['nom']} : {r['erreur']}", file=sys.stderr)
    if a_corriger:
        return 1
    return 10 if any(r["nouveau"] or r["majeure"] for r in resultats) else 0


if __name__ == "__main__":
    sys.exit(main())
