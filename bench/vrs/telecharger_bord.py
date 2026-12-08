# -*- coding: utf-8 -*-
"""Télécharge, en lecture seule, les RINEX 30 s de quelques stations publiques du RGP (IGN) pour
les liaisons de surveillance des bases du bord (docs/vrs/bases-deplacees.md).

Source : serveur du Réseau GNSS Permanent de l'IGN, https://rgpdata.ign.fr/pub/data_v3/.
Licence : « Les données et les produits disponibles sur les serveurs du Réseau GNSS Permanent
(RGP) sont diffusés sous Licence Ouverte » (https://rgp.ign.fr/INFORMATIONS/mentions_legales.php,
consulté le 19/11/2026). Mention de la source : IGN, Réseau GNSS Permanent.

Règles (décision du propriétaire, 19/11/2026) : seulement les journées du banc (les dix jours sans
panne, dont le 12 octobre), un fichier à la fois, au moins 30 s entre deux demandes, arrêt
immédiat à la première réponse 403 ou 429. Aucune autre source (jamais RESIF). Un fichier déjà
présent n'est pas redemandé.

Usage : python bench/vrs/telecharger_bord.py DOSSIER STATION [STATION…]
        (DOSSIER : celui de telecharger.py, avec un sous-dossier par jour ; STATION : NARB00FRA…)
"""

import gzip
import sys
import time
import urllib.error
import urllib.request
from datetime import date, timedelta
from pathlib import Path

JOURS = [
    "2026-276", "2026-279", "2026-282", "2026-285", "2026-286",
    "2026-288", "2026-291", "2026-295", "2026-297", "2026-298",
]
PAUSE_S = 30
AGENT = {"User-Agent": "rtkc-vrs-banc/0.1 (lecture seule, un fichier toutes les 30 s)"}


class Arret(Exception):
    """Le serveur refuse (403) ou demande de ralentir (429) : on s'arrête tout de suite."""


def url_de(station, jour):
    annee, jjj = jour.split("-")
    nom = "%s_R_%s%s0000_01D_30S_MO.crx.gz" % (station, annee, jjj)
    return "https://rgpdata.ign.fr/pub/data_v3/%s/%s/data_30/%s" % (annee, jjj, nom)


def prendre(url, dest):
    """Rend True si le fichier est arrivé ; lève Arret sur 403 ou 429."""
    tmp = dest.with_suffix(dest.suffix + ".part")
    try:
        req = urllib.request.Request(url, headers=AGENT)
        with urllib.request.urlopen(req, timeout=120) as rep, tmp.open("wb") as out:
            while True:
                bloc = rep.read(1 << 16)
                if not bloc:
                    break
                out.write(bloc)
    except urllib.error.HTTPError as exc:
        tmp.unlink(missing_ok=True)
        if exc.code in (403, 429):
            raise Arret("%s : HTTP %d" % (url, exc.code))
        print("absent : %s (HTTP %d)" % (url, exc.code))
        return False
    except Exception as exc:  # réseau, délai : noté, on continue après la pause
        tmp.unlink(missing_ok=True)
        print("absent : %s (%s)" % (url, exc))
        return False
    tmp.replace(dest)
    print("téléchargé : %s (%d o)" % (dest.name, dest.stat().st_size))
    return True


def main():
    if len(sys.argv) < 3:
        print(__doc__, file=sys.stderr)
        return 2
    racine = Path(sys.argv[1])
    stations = sys.argv[2:]
    derniere = None
    manques = []
    try:
        for station in stations:
            for jour in JOURS:
                dossier = racine / jour
                crx = dossier / (station + ".crx")
                gz = dossier / (station + ".crx.gz")
                if crx.is_file() and crx.stat().st_size > 0:
                    print("déjà là : %s %s" % (jour, crx.name))
                    continue
                if not (gz.is_file() and gz.stat().st_size > 0):
                    if derniere is not None:
                        attente = PAUSE_S - (time.monotonic() - derniere)
                        if attente > 0:
                            time.sleep(attente)
                    dossier.mkdir(parents=True, exist_ok=True)
                    derniere = time.monotonic()
                    if not prendre(url_de(station, jour), gz):
                        manques.append(jour + " " + station)
                        continue
                with gzip.open(gz, "rb") as src, crx.open("wb") as out:
                    out.write(src.read())
    except Arret as exc:
        print("ARRÊT : %s" % exc, file=sys.stderr)
        return 3
    if manques:
        print("manquants : " + ", ".join(manques))
    return 0


if __name__ == "__main__":
    sys.exit(main())
