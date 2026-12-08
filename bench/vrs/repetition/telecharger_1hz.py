# -*- coding: utf-8 -*-
"""Télécharge en lecture seule les tranches à 1 Hz du RGP (IGN) pour une fenêtre d'un jour.

Usage : python bench/vrs/repetition/telecharger_1hz.py DOSSIER JOUR DEBUT_H HEURES

Écrit DOSSIER/JOUR/tranches/<STATION>_….crx (décompressés de gzip, encore en Hatanaka).
`gnss-vrs repetition fusionner` les assemble ensuite en un fichier par station.
Aucun accès à crtk.net. Un fichier déjà présent et non vide est gardé.
"""
import gzip
import sys
import urllib.request
from pathlib import Path

STATIONS = [
    "AGDE00FRA", "SET100FRA", "MTP200FRA", "STMR00FRA", "PALI00FRA",
    "MARS00FRA", "EXL200FRA", "AXPV00FRA", "MICH00FRA", "TLTG00FRA",
]
AGENT = {"User-Agent": "rtkc-vrs-preuve/0.1 (lecture seule)"}


def prendre(url, dest):
    if dest.is_file() and dest.stat().st_size > 0:
        return True
    try:
        req = urllib.request.Request(url, headers=AGENT)
        with urllib.request.urlopen(req, timeout=120) as rep:
            brut = rep.read()
        dest.write_bytes(gzip.decompress(brut))
        return True
    except Exception as e:  # réponse 404, coupure : le fichier manque, on le dit
        print("manque : %s (%s)" % (url, e))
        return False


def main():
    if len(sys.argv) != 5:
        print(__doc__)
        return 2
    racine, jour = Path(sys.argv[1]), sys.argv[2]
    debut_h, heures = float(sys.argv[3]), float(sys.argv[4])
    annee, jjj = jour.split("-")
    dossier = racine / jour / "tranches"
    dossier.mkdir(parents=True, exist_ok=True)
    quarts = range(int(round(debut_h * 4)), int(round((debut_h + heures) * 4)))
    manques = 0
    for station in STATIONS:
        for q in quarts:
            nom = "%s_R_%s%s%02d%02d_15M_01S_MO.crx" % (station, annee, jjj, q // 4, (q % 4) * 15)
            url = "https://rgpdata.ign.fr/pub/data_v3/%s/%s/data_1/%s.gz" % (annee, jjj, nom)
            if not prendre(url, dossier / nom):
                manques += 1
        print("%s : %d tranches" % (station, len(list(dossier.glob(station + "*.crx")))))
    print("%d tranches manquantes" % manques)
    return 0


if __name__ == "__main__":
    sys.exit(main())
