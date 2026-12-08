#!/usr/bin/env python3
"""Ajoute une ligne à docs/validation/historique.csv à partir d'un resultat.json.

Une ligne par station, par jour et par jeu de constellations. Relancer le script
sur le même triplet remplace la ligne : la semaine ne compte pas deux fois.
"""
import csv
import json
import sys
from pathlib import Path

COLUMNS = [
    "semaine",
    "jour",
    "station",
    "systemes",
    "fixation_gnss",
    "fixation_mrtk",
    "premiere_fixation_min_gnss",
    "fausses_fixations_gnss",
    "ecart_plan_mm",
    "ecart_haut_mm",
    "ecart_moteurs_mm",
    "tenu",
    "source",
]


def _min_ou_vide(secondes):
    if secondes is None:
        return ""
    return str(int(round(secondes / 60.0)))


def _mm(metres):
    if metres is None:
        return ""
    return "%.1f" % (metres * 1000.0)


def ligne_de(resultat, semaine, jour, station, systemes, source):
    g = resultat["gnss_engine"]
    m = resultat["mrtklib"]
    return {
        "semaine": semaine,
        "jour": jour,
        "station": station,
        "systemes": systemes,
        "fixation_gnss": "%.3f" % g["fix_rate"],
        "fixation_mrtk": "%.3f" % m["fix_rate"],
        "premiere_fixation_min_gnss": _min_ou_vide(g.get("first_fix_s")),
        "fausses_fixations_gnss": str(g["false_fixes"]),
        "ecart_plan_mm": _mm(g.get("tail_vs_ref_h_m")),
        "ecart_haut_mm": _mm(g.get("tail_vs_ref_v_m")),
        "ecart_moteurs_mm": _mm(resultat.get("engine_diff_3d_m")),
        "tenu": "oui" if resultat.get("pass") else "non",
        "source": source,
    }


def lire(path):
    path = Path(path)
    if not path.exists() or path.stat().st_size == 0:
        return []
    with path.open(newline="", encoding="utf-8") as f:
        return list(csv.DictReader(f))


def ecrire(path, lignes):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=COLUMNS, lineterminator="\n")
        w.writeheader()
        for row in lignes:
            w.writerow({c: row.get(c, "") for c in COLUMNS})


def ajouter(path, ligne):
    cle = (ligne["jour"], ligne["station"], ligne["systemes"])
    lignes = [r for r in lire(path) if (r.get("jour"), r.get("station"), r.get("systemes")) != cle]
    lignes.append(ligne)
    lignes.sort(key=lambda r: (r["jour"], r["station"], r["systemes"]))
    ecrire(path, lignes)
    return lignes


def ajouter_json(csv_path, json_path, semaine, jour, station, systemes, source):
    resultat = json.loads(Path(json_path).read_text(encoding="utf-8"))
    return ajouter(csv_path, ligne_de(resultat, semaine, jour, station, systemes, source))


def main(argv):
    if len(argv) != 8:
        print(
            "usage : historique.py CSV JSON SEMAINE JOUR STATION SYSTEMES SOURCE",
            file=sys.stderr,
        )
        return 2
    ajouter_json(argv[1], argv[2], argv[3], argv[4], argv[5], argv[6], argv[7])
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
