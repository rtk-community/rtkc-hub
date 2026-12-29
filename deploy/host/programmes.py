#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Relevé des programmes extérieurs du hub, pour « Programmes utilisés » (Système › Mises à jour).

    programmes.py DOSSIER_DU_HUB

Écrit sur la sortie {"debian_auto": …, "items": […]}, ajouté à updates.json par rtkc-hub-host.sh.
Lecture seule et sans réseau : l'état des conteneurs, les fichiers du hub installé et le réglage de
Debian. Rien n'est téléchargé, installé ni arrêté.

Version : celle du conteneur actif (« running »), en pause ou en reprise (« container »), sinon celle que le hub installé
retient (« planned »), sinon null, jamais une supposition. L'étiquette OCI « image.version » n'est
pas lue : les images de Ginan et de MongoDB y laissent la version d'Ubuntu (24.04, 22.04).
Des variables d'un conteneur, seule celle qui porte la version est gardée."""
import json
import os
import re
import subprocess
import sys

VERSION = re.compile(r"[0-9][0-9A-Za-z.+~_-]{0,39}", re.ASCII)
# (nom, service, variable de l'image qui donne la version, processus du calcul). Le lanceur de vbsd et
# celui de Ginan restent en marche sans le calcul : seul le processus dit s'il travaille.
PROGRAMMES = (
    ("postgresql", "db", "PG_VERSION", None),
    ("mongodb", "ginan-mongo", "MONGO_VERSION", None),
    ("ginan", "ginan", None, "pea"),
    ("open-meteo", "open-meteo", None, None),
    ("nginx", "frontal", "NGINX_VERSION", None),
    ("certbot", "certbot", None, None),
    ("vbsd", "vbsd", None, "vbsd"),
    ("mrtklib", "vbsd", None, "vbsd"),
)


def lancer(commande):
    """Sortie de la commande, ou None si elle manque, échoue ou ne répond pas."""
    try:
        r = subprocess.run(commande, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                           timeout=20, check=False)
    except (OSError, subprocess.SubprocessError):
        return None
    return r.stdout.decode("utf-8", "replace") if r.returncode == 0 else None


def lire(*chemin):
    try:
        with open(os.path.join(*chemin), encoding="utf-8", errors="replace") as f:
            return f.read(1 << 20)
    except OSError:
        return ""


def version_etiquette(image):
    """postgres:19 → 19 ; gnssanalysis/ginan:v4.1.4@sha256:… → 4.1.4 ; sans numéro → None."""
    nom = str(image or "").split("@")[0].rsplit("/", 1)[-1]
    v = nom.partition(":")[2].removesuffix("-alpine").removeprefix("v")
    return v if VERSION.fullmatch(v) else None


def version_variable(config, variable):
    """PG_VERSION=19.0-2.pgdg13+1 → 19.0. Les autres variables, mots de passe compris, sont ignorées."""
    for e in (config or {}).get("Env") or []:
        if variable and isinstance(e, str) and e.startswith(variable + "="):
            v = e.partition("=")[2].split("-")[0]
            return v if VERSION.fullmatch(v) else None
    return None


def images_retenues(hub):
    """{service: (image, choisie dans .env)} d'après docker-compose.yml et .env du hub installé."""
    env = {}
    for m in re.finditer(r"^([A-Z][A-Z0-9_]*)=(.*)$", lire(hub, ".env"), re.M):
        env[m[1]] = re.sub(r"\s#.*", "", m[2]).strip().strip("\"'")
    images, service = {}, None
    for ligne in lire(hub, "docker-compose.yml").splitlines():
        if re.match(r"\S", ligne) and not ligne.startswith("#"):
            service = None
        if m := re.fullmatch(r"  ([a-z][a-z0-9-]*):\s*", ligne):
            service = m[1]
        elif service and (m := re.fullmatch(r"    image:\s*(\S+)\s*", ligne)):
            image, choisie = m[1], False
            if v := re.fullmatch(r"\$\{([A-Z0-9_]+):-([^}]*)\}", image):
                image = env.get(v[1]) or v[2]
                choisie = image != v[2]
            images[service] = (image, choisie)
    return images


def versions_construites(hub):
    """Versions épinglées dans les recettes des images construites ici : nginx, vbsd et MRTKLIB."""
    recette = lire(hub, "deploy", "docker", "vbsd.Dockerfile")
    epingle = {k: v for k, v in re.findall(r"^ARG (MRTKLIB|VBS)_COMMIT=([0-9a-f]{40})\s*$", recette, re.M)}
    mrtklib = epingle.get("MRTKLIB")
    # Nom de version de MRTKLIB : seulement s'il est noté pour ce commit précis.
    for chemin in (("tiers", "mrtklib", "ORIGINE"), ("tiers", "versions", "mrtklib.ORIGINE")):
        origine = dict(re.findall(r"^(commit|etiquette)=(\S+)\s*$", lire(hub, *chemin), re.M))
        nom = origine.get("etiquette", "").removeprefix("v")
        if mrtklib and origine.get("commit") == mrtklib and VERSION.fullmatch(nom):
            mrtklib = nom
    m = re.search(r"^FROM (nginx:\S+)", lire(hub, "deploy", "frontal", "Dockerfile"), re.M)
    court = lambda v: v[:12] if v and re.fullmatch(r"[0-9a-f]{40}", v) else v
    return {"nginx": version_etiquette(m[1]) if m else None, "vbsd": court(epingle.get("VBS")), "mrtklib": court(mrtklib)}


def conteneurs(hub, run):
    """{service: conteneur} de ce hub (celui qui tourne d'abord), ou None si Docker ne répond pas."""
    ids = run(["docker", "ps", "-aq", "--no-trunc", "--filter", "label=com.docker.compose.service"])
    if ids is None:
        return None
    ids = [i for i in ids.split() if re.fullmatch(r"[0-9a-f]{64}", i)]
    if not ids:
        return {}
    try:
        liste = json.loads(run(["docker", "inspect", "--type", "container", *ids]) or "")
    except ValueError:
        return None
    trouves = {}
    for c in liste:
        etiquettes = (c.get("Config") or {}).get("Labels") or {}
        dossier = etiquettes.get("com.docker.compose.project.working_dir")
        if not dossier or os.path.realpath(dossier) != os.path.realpath(hub) \
                or etiquettes.get("com.docker.compose.oneoff") == "True":
            continue
        service = etiquettes.get("com.docker.compose.service")
        if service not in trouves or en_marche(c) or (
                statut(c) in ("paused", "restarting") and not en_marche(trouves[service])):
            trouves[service] = c
    return trouves


def statut(conteneur):
    return ((conteneur or {}).get("State") or {}).get("Status")


def en_marche(conteneur):
    return statut(conteneur) == "running"


def gestion(image, choisie, service):
    if choisie:
        return "setting"
    if service in ("db", "ginan-mongo") and image and "@" not in image:
        return "image"
    return "hub" if image else None


def etat(conteneur, processus, run):
    if conteneur is None or statut(conteneur) in ("exited", "created", "dead"):
        return "off"
    if not en_marche(conteneur):
        return statut(conteneur) if statut(conteneur) in ("paused", "restarting") else None
    if not processus:
        return "on"
    top = run(["docker", "top", str(conteneur.get("Id")), "-eo", "pid,comm"])
    if top is None:
        return None
    return "on" if processus in [ligne.split()[-1] for ligne in top.splitlines()[1:] if ligne.split()] else "idle"


def debian_auto(run):
    """Debian installe-t-elle seule ses correctifs de sécurité ? None : on ne sait pas."""
    texte = run(["apt-config", "dump"])
    if texte is None:
        return None
    reglages = re.findall(r'^(\S+) "(.*)";$', texte, re.M)
    val = dict(reglages)
    origines = [v for k, v in reglages if re.match(r"Unattended-Upgrade::(Origins-Pattern|Allowed-Origins)::", k)]
    if run(["dpkg-query", "-W", "-f", "${db:Status-Abbrev}", "unattended-upgrades"]) != "ii " \
            or val.get("APT::Periodic::Enable") == "0" \
            or val.get("APT::Periodic::Unattended-Upgrade", "0") in ("", "0") \
            or not any("security" in o.lower() for o in origines):
        return False
    # ActiveState : le minuteur masqué ou arrêté ne lance rien, même avec le bon réglage.
    minuteur = run(["systemctl", "show", "-p", "ActiveState", "--value", "apt-daily-upgrade.timer"])
    return None if minuteur is None or not minuteur.strip() else minuteur.strip() == "active"


def relever(hub, run=lancer):
    trouves, images, construites = conteneurs(hub, run), images_retenues(hub), versions_construites(hub)
    items, etats = [], {}
    for nom, service, variable, processus in PROGRAMMES:
        c = (trouves or {}).get(service)
        retenue, choisie = images.get(service, (None, False))
        version, source = None, None
        observe = statut(c) in ("running", "paused", "restarting")
        if observe:
            config = c.get("Config") or {}
            image = config.get("Image")
            version = version_variable(config, variable)
            if not version and nom not in construites:
                version = version_etiquette(image)
            source = ("running" if en_marche(c) else "container") if version else None
        # Un programme lancé d'une autre image que celle retenue ne prend pas la version de celle-ci.
        if not version and (not observe or (en_marche(c) and image == retenue)):
            if variable and retenue:  # image déjà là : son numéro complet
                try:
                    lue = json.loads(run(["docker", "image", "inspect", retenue]) or "[]")
                    version = version_variable(lue[0].get("Config"), variable) if lue else None
                except ValueError:
                    version = None
            version = version or (construites[nom] if nom in construites else version_etiquette(retenue))
            source = "planned" if version else None
        if service not in etats:
            etats[service] = None if trouves is None else etat(c, processus, run)
        items.append({"id": nom, "state": etats[service], "version": version, "source": source,
                      "by": gestion(retenue, choisie, service)})
    return {"debian_auto": debian_auto(run), "items": items}


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("usage : programmes.py DOSSIER_DU_HUB")
    json.dump(relever(sys.argv[1]), sys.stdout)
