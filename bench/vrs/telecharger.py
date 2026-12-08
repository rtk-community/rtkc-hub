# -*- coding: utf-8 -*-
"""Télécharge en lecture seule les fichiers publics du banc « une station retirée ».

Archives EPN (BKG), RINEX 30 s du RGP (IGN), SINEX hebdomadaire EPN, solution
quotidienne DCAL de l'IGN, éphémérides radiodiffusées, calibration igs20.
Aucun accès à crtk.net. Un fichier déjà présent et non vide est gardé.

Usage : python bench/vrs/telecharger.py DOSSIER
"""

import gzip
import sys
import urllib.request
from datetime import date, timedelta
from pathlib import Path

GPS = date(1980, 1, 6)

def jour_date(cle):
    annee, jjj = cle.split("-")
    return date(int(annee), 1, 1) + timedelta(days=int(jjj) - 1)

# Deux jours du premier banc, dont le 299 sans solution RGP (c'est attendu).
JOURS = {cle: jour_date(cle) for cle in ("2026-285", "2026-299")}
# Dix jours où les dix stations sont dans le SINEX quotidien.
# SET1 manque les jours 270 et 273, MARS le 294, MICH à partir du 300.
# 299 et 313–316 n'ont pas de DCAL.
JOURS_RGP = [
    "2026-276", "2026-279", "2026-282", "2026-285", "2026-286",
    "2026-288", "2026-291", "2026-295", "2026-297", "2026-298",
]
# Toulouse et Marseille : EPN. Le reste : RGP Hérault–Provence (PR #149).
STATIONS = [
    "TLSE00FRA", "TLSG00FRA", "TLMF00FRA",
    "MARS00FRA", "AXPV00FRA", "GRAS00FRA",
    "AGDE00FRA", "SET100FRA", "MTP200FRA", "STMR00FRA", "PALI00FRA",
    "EXL200FRA", "MICH00FRA",
]
# Mêmes stations, plus TLTG : le seul fichier 30 s publié qui ferme un triangle de 20 à 60 km.
STATIONS_RGP = [
    "AGDE00FRA", "SET100FRA", "MTP200FRA", "STMR00FRA", "PALI00FRA",
    "MARS00FRA", "EXL200FRA", "AXPV00FRA", "MICH00FRA", "TLTG00FRA",
]
AGENT = {"User-Agent": "rtkc-vrs-preuve/0.1 (lecture seule)"}


def prendre(url, dest):
    """Télécharge url vers dest. Rend True si le fichier est là (déjà ou maintenant)."""
    dest = Path(dest)
    if dest.is_file() and dest.stat().st_size > 0:
        print("déjà là : %s" % dest.name)
        return True
    dest.parent.mkdir(parents=True, exist_ok=True)
    tmp = dest.with_suffix(dest.suffix + ".part")
    try:
        req = urllib.request.Request(url, headers=AGENT)
        with urllib.request.urlopen(req, timeout=120) as rep, tmp.open("wb") as out:
            while True:
                bloc = rep.read(1 << 16)
                if not bloc:
                    break
                out.write(bloc)
    except Exception as exc:
        tmp.unlink(missing_ok=True)
        print("absent : %s (%s)" % (url, exc))
        return False
    tmp.replace(dest)
    print("téléchargé : %s (%d o)" % (dest.name, dest.stat().st_size))
    return True


def premier(urls, dest):
    for url in urls:
        if prendre(url, dest):
            return True
    return False


def champs(jour, recul):
    d = jour_date(jour)
    jours = (d - GPS).days - 7 * recul
    dimanche = GPS + timedelta(days=jours - jours % 7)
    return {
        "aaaa": "%04d" % d.year,
        "aa": "%02d" % (d.year % 100),
        "jjj": "%03d" % d.timetuple().tm_yday,
        "semaine": "%04d" % (jours // 7),
        "aaaa_sem": "%04d" % dimanche.year,
        "jjj_sem": "%03d" % dimanche.timetuple().tm_yday,
    }


def obs_urls(station, c):
    nom = "%s_R_%s%s0000_01D_30S_MO.crx.gz" % (station, c["aaaa"], c["jjj"])
    return [
        "https://igs.bkg.bund.de/root_ftp/EUREF/obs/%s/%s/%s" % (c["aaaa"], c["jjj"], nom),
        "https://igs.bkg.bund.de/root_ftp/IGS/obs/%s/%s/%s" % (c["aaaa"], c["jjj"], nom),
        "https://rgpdata.ign.fr/pub/data_v3/%s/%s/data_30/%s" % (c["aaaa"], c["jjj"], nom),
    ]


def nav_urls(c):
    base = "https://igs.bkg.bund.de/root_ftp/IGS/BRDC/%s/%s/" % (c["aaaa"], c["jjj"])
    noms = [
        "BRDC00WRD_S_%s%s0000_01D_MN.rnx.gz" % (c["aaaa"], c["jjj"]),
        "BRDC00WRD_R_%s%s0000_01D_MN.rnx.gz" % (c["aaaa"], c["jjj"]),
        "BRDC00IGS_R_%s%s0000_01D_MN.rnx.gz" % (c["aaaa"], c["jjj"]),
    ]
    return [base + n for n in noms]


def snx_epn(c):
    nom = "EUR0OPSSNX_%s%s0000_07D_07D_SOL.SNX.gz" % (c["aaaa_sem"], c["jjj_sem"])
    return "https://igs.bkg.bund.de/root_ftp/EUREF/products/%s/%s" % (c["semaine"], nom)


def snx_rgp(c):
    nom = "DCAL_%s%s0.SNX.gz" % (c["aa"], c["jjj"])
    return "https://rgpdata.ign.fr/pub/products/solution/daily_rapid/%s/%s/%s" % (
        c["aaaa"], c["jjj"], nom)


def main():
    if len(sys.argv) != 2:
        print("usage : telecharger.py DOSSIER", file=sys.stderr)
        return 2
    racine = Path(sys.argv[1])
    premier(["https://files.igs.org/pub/station/general/igs20.atx"], racine / "igs20.atx")
    manques = []
    for jour in JOURS:
        c = champs(jour, 0)
        dossier = racine / jour
        if not premier(nav_urls(c), dossier / "nav.rnx.gz"):
            manques.append(jour + " nav")
        ok = False
        for recul in range(7):
            if prendre(snx_epn(champs(jour, recul)), dossier / "epn.snx.gz"):
                ok = True
                break
        if not ok:
            manques.append(jour + " sinex EPN")
        if not prendre(snx_rgp(c), dossier / "rgp.snx.gz"):
            manques.append(jour + " sinex RGP (attendu pour 2026-299)")
        for station in STATIONS:
            if not premier(obs_urls(station, c), dossier / (station + ".crx.gz")):
                manques.append(jour + " " + station)
    for cle in JOURS_RGP:
        if cle in JOURS:
            c = champs(cle, 0)
            dossier = racine / cle
            if not premier(obs_urls("TLTG00FRA", c), dossier / "TLTG00FRA.crx.gz"):
                manques.append(cle + " TLTG00FRA")
            continue
        c = champs(cle, 0)
        dossier = racine / cle
        if not premier(nav_urls(c), dossier / "nav.rnx.gz"):
            manques.append(cle + " nav")
        if not prendre(snx_rgp(c), dossier / "rgp.snx.gz"):
            manques.append(cle + " sinex RGP")
        for station in STATIONS_RGP:
            if not premier(obs_urls(station, c), dossier / (station + ".crx.gz")):
                manques.append(cle + " " + station)
    for gz in racine.rglob("*.gz"):
        dest = gz.with_suffix("")
        if dest.is_file() and dest.stat().st_size > 0:
            continue
        with gzip.open(gz, "rb") as src, dest.open("wb") as out:
            while True:
                bloc = src.read(1 << 20)
                if not bloc:
                    break
                out.write(bloc)
        print("décompressé : %s" % dest.name)
    if manques:
        print("manquants :")
        for m in manques:
            print("  " + m)
    return 0


if __name__ == "__main__":
    sys.exit(main())
