# -*- coding: utf-8 -*-
"""Note un passage du rover d'évaluation (`gnss-ppp ppk --csv`) contre la position vraie.

Un second rover, indépendant, sert de contre-épreuve : `mrtk post` de MRTKLIB (`noter_pos`).

Le rover est le même pour toutes les voies comparées : le moteur de ligne de base du dépôt
(`gnss-engine`), en cinématique, époque par époque. Seule change la base qu'on lui donne
(vraie base la plus proche, ou station virtuelle fabriquée par l'un des moteurs).

Critères, ceux du banc VRS du dépôt :
  - fixation : part des époques de la fenêtre où le rover annonce « fixed » ;
  - fausse fixation : époque « fixed » dont l'écart au point vrai dépasse 5 cm en plan ou
    10 cm en hauteur (seuils du moteur, non abaissés) ; « fausse nette » : au double de ces
    seuils, pour séparer l'entier faux d'un dépassement de quelques millimètres ;
  - plan et hauteur : médiane et 95 % de l'écart, sur les époques fixées ;
  - première fixation : secondes entre la première époque de la fenêtre et la première époque
    fixée ; une époque sans base (station virtuelle pas encore servie) compte comme non fixée.

Usage : python3 rover.py --csv PPK.csv --vrai x,y,z [--debut UNIX --fin UNIX] [--json F]
"""

import argparse
import csv
import json
import math
import sys

SEUIL_PLAN_M = 0.05
SEUIL_HAUT_M = 0.10
# « Fausse nette » : au double des seuils. Sépare l'entier faux (décimètres) de la fixation
# juste, mais bruitée ou biaisée, qui dépasse le seuil de quelques millimètres.
NETTE = 2.0
A = 6378137.0
E2 = 6.69437999014e-3


def geodesique(x, y, z):
    lon = math.atan2(y, x)
    p = math.hypot(x, y)
    lat = math.atan2(z, p * (1 - E2))
    for _ in range(6):
        n = A / math.sqrt(1 - E2 * math.sin(lat) ** 2)
        h = p / math.cos(lat) - n
        lat = math.atan2(z, p * (1 - E2 * n / (n + h)))
    n = A / math.sqrt(1 - E2 * math.sin(lat) ** 2)
    return lat, lon, p / math.cos(lat) - n


def enu(d, lat, lon):
    sl, cl, so, co = math.sin(lat), math.cos(lat), math.sin(lon), math.cos(lon)
    e = -so * d[0] + co * d[1]
    n = -sl * co * d[0] - sl * so * d[1] + cl * d[2]
    u = cl * co * d[0] + cl * so * d[1] + sl * d[2]
    return e, n, u


def centile(v, p):
    if not v:
        return None
    w = sorted(v)
    return w[min(len(w) - 1, max(0, int(round(p * (len(w) - 1)))))]


def lire_pos(chemin):
    """Lit une sortie `mrtk post` (format xyz, temps GPS aaaa/mm/jj hh:mm:ss.sss).

    Rend des lignes (secondes GPS depuis le 6/1/1980, état, x, y, z), l'état étant « fixed »
    pour Q = 1 et « float » sinon : le même vocabulaire que `gnss-ppp ppk`.
    """
    import datetime
    origine = datetime.datetime(1980, 1, 6)
    lignes = []
    with open(chemin) as f:
        for ligne in f:
            if not ligne.strip() or ligne.startswith("%"):
                continue
            p = ligne.split()
            try:
                t = datetime.datetime.strptime(p[0] + " " + p[1], "%Y/%m/%d %H:%M:%S.%f")
                lignes.append(((t - origine).total_seconds(),
                               "fixed" if p[5] == "1" else "float",
                               float(p[2]), float(p[3]), float(p[4])))
            except (ValueError, IndexError):
                continue
    return lignes


def noter_pos(chemin, vrai, debut_gps, attendues):
    """Même bilan que `noter`, pour une sortie de MRTKLIB (second rover d'évaluation)."""
    lat, lon, _ = geodesique(*vrai)
    lignes = []
    for t, etat, x, y, z in lire_pos(chemin):
        e, n, u = enu((x - vrai[0], y - vrai[1], z - vrai[2]), lat, lon)
        lignes.append((t, etat, math.hypot(e, n), u))
    return bilan(lignes, debut_gps, attendues)


def noter(chemin, vrai, debut=None, fin=None, attendues=None):
    """Rend le bilan d'un fichier CSV de `gnss-ppp ppk`.

    `attendues` : nombre d'époques de la fenêtre (celles du rover). Si la base manque à
    certaines époques, le CSV en a moins : elles comptent comme non fixées.
    """
    lat, lon, _ = geodesique(*vrai)
    lignes = []
    with open(chemin) as f:
        for r in csv.DictReader(f):
            t = float(r["unix_s"])
            if debut is not None and t < debut:
                continue
            if fin is not None and t >= fin:
                continue
            d = (float(r["x_m"]) - vrai[0], float(r["y_m"]) - vrai[1], float(r["z_m"]) - vrai[2])
            e, n, u = enu(d, lat, lon)
            lignes.append((t, r["status"], math.hypot(e, n), u))
    return bilan(lignes, debut, attendues)


def bilan(lignes, debut=None, attendues=None):
    """Bilan d'une liste (temps, état, écart en plan, écart en hauteur)."""
    total = attendues if attendues else len(lignes)
    fixes = [x for x in lignes if x[1] == "fixed"]
    fausses = [x for x in fixes if x[2] > SEUIL_PLAN_M or abs(x[3]) > SEUIL_HAUT_M]
    nettes = [x for x in fixes
              if x[2] > NETTE * SEUIL_PLAN_M or abs(x[3]) > NETTE * SEUIL_HAUT_M]
    t0 = debut if debut is not None else (lignes[0][0] if lignes else 0.0)
    premiere = (fixes[0][0] - t0) if fixes else None
    plan = [x[2] for x in fixes]
    haut = [abs(x[3]) for x in fixes]
    # Durée de la plus longue fausse fixation, en époques consécutives.
    plus_longue = courante = 0
    faux = {x[0] for x in fausses}
    for x in lignes:
        if x[0] in faux:
            courante += 1
            plus_longue = max(plus_longue, courante)
        else:
            courante = 0
    return {
        "epoques": total,
        "epoques_calculees": len(lignes),
        "fixees": len(fixes),
        "taux_fixation": (len(fixes) / total) if total else 0.0,
        "fausses": len(fausses),
        "fausses_nettes": len(nettes),
        "plus_longue_fausse": plus_longue,
        "plan_median_mm": 1000 * centile(plan, 0.5) if plan else None,
        "plan_95_mm": 1000 * centile(plan, 0.95) if plan else None,
        "haut_median_mm": 1000 * centile(haut, 0.5) if haut else None,
        "haut_95_mm": 1000 * centile(haut, 0.95) if haut else None,
        "biais_haut_mm": 1000 * centile([x[3] for x in fixes], 0.5) if fixes else None,
        "premiere_fixation_s": premiere,
    }


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--csv", required=True)
    p.add_argument("--vrai", required=True)
    p.add_argument("--debut", type=float)
    p.add_argument("--fin", type=float)
    p.add_argument("--attendues", type=int)
    p.add_argument("--json")
    a = p.parse_args()
    vrai = tuple(float(v) for v in a.vrai.split(","))
    r = noter(a.csv, vrai, a.debut, a.fin, a.attendues)
    print(json.dumps(r, indent=1))
    if a.json:
        with open(a.json, "w") as f:
            json.dump(r, f, indent=1)
    return 0


if __name__ == "__main__":
    sys.exit(main())
