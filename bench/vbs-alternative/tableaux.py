# -*- coding: utf-8 -*-
"""Tableaux du rapport, à partir des `bilan.json` d'un dossier de travail de `banc.py`.

  python3 tableaux.py distance TRAVAIL [voies]     rover, par groupe de distance et atmosphère
  python3 tableaux.py fabrique TRAVAIL [voies]     observations fabriquées, biais par satellite

`banc.py --tableau` donne les mêmes mesures par classe et cas par cas ; ici la classe « longue »
est coupée en deux (42 km, puis 50 et 57 km) parce que les voies qui lisent l'état du réseau ne
servent pas au-delà de ses liaisons, et le calme est séparé de l'agité.
"""

import glob
import json
import math
import os
import sys

GROUPES = [
    ("courte (5 et 10 km)", lambda b: b["classe"] == "courte"),
    ("moyenne (18 à 33 km)", lambda b: b["classe"] == "moyenne"),
    ("longue, 42 km", lambda b: b["cas"] == "l42"),
    ("longue, 50 et 57 km", lambda b: b["cas"] in ("l50", "l57")),
]
ATMOSPHERES = [(None, "tous passages"), ([1], "passage calme"), ([2, 3], "passages agités")]


def charger(travail):
    bilans = []
    for chemin in sorted(glob.glob(os.path.join(travail, "*", "bilan.json"))):
        with open(chemin) as f:
            bilans.append(json.load(f))
    if not bilans:
        raise SystemExit("aucun bilan dans " + travail)
    return bilans


def nombre(x, forme="%.1f"):
    return "-" if x is None else forme % x


def mediane(v):
    w = sorted(v)
    return w[len(w) // 2] if w else None


def par_distance(bilans, voies):
    for passages, titre in ATMOSPHERES:
        print("\n### %s\n" % titre)
        print("| Distance | Voie | Passages | Fixées | Fausses (dont nettes) | Plan méd./95 % "
              "| Hauteur méd./95 % | 1re fixation (méd.) | Départs sans fixation | Servi |")
        print("|---|---|---|---|---|---|---|---|---|---|")
        for nom, choisi in GROUPES:
            for voie in voies:
                tous = [b for b in bilans
                        if choisi(b) and (passages is None or b["passage"] in passages)]
                lots = [b["voies"][voie] for b in tous if voie in b.get("voies", {})
                        and b["voies"][voie].get("rover") and b["voies"][voie]["rover"]["long"]]
                if not lots:
                    if tous:
                        print("| %s | %s | %d | non servi | | | | | | 0 %% |" % (
                            nom, voie, len(tous)))
                    continue
                longs = [x["rover"]["long"] for x in lots]
                epoques = sum(x["epoques"] for x in longs)
                fixees = sum(x["fixees"] for x in longs)

                def moyenne(cle):
                    v = [(x[cle], x["fixees"]) for x in longs if x[cle] is not None]
                    poids = sum(w for _, w in v)
                    return sum(a * w for a, w in v) / poids if poids else None
                premieres = [t for x in lots for t in x["rover"]["premieres_s"]]
                departs = sum(x["rover"]["departs"] for x in lots)
                sans = sum(x["rover"]["departs_sans_fixation"] for x in lots)
                servi = 100 * sum(x.get("part_servie_fenetre", 1.0) for x in lots) / len(lots)
                print("| %s | %s | %d | %.1f %% | %d (%d) | %s / %s | %s / %s | %s s "
                      "| %d sur %d | %.0f %% |" % (
                          nom, voie, len(lots), 100.0 * fixees / epoques,
                          sum(x["fausses"] for x in longs),
                          sum(x.get("fausses_nettes", 0) for x in longs),
                          nombre(moyenne("plan_median_mm")), nombre(moyenne("plan_95_mm")),
                          nombre(moyenne("haut_median_mm")), nombre(moyenne("haut_95_mm")),
                          nombre(mediane(premieres), "%.0f"), sans, departs, servi))


def fabrique(bilans, voies):
    for passages, titre in ATMOSPHERES[1:]:
        print("\n### %s\n" % titre)
        print("Biais constant par satellite (mm), médiane et maximum sur les satellites.\n")
        print("| Distance | Voie | Phase L1 | Phase L2, E5b | Ionosphère (L1) | Géométrie "
              "| Satellites par époque |")
        print("|---|---|---|---|---|---|---|")
        for nom, choisi in GROUPES:
            for voie in voies:
                lots = [b["voies"][voie] for b in bilans
                        if choisi(b) and b["passage"] in passages and voie in b.get("voies", {})
                        and b["voies"][voie].get("fabrique")
                        and "ionosphere_L1" in b["voies"][voie]["fabrique"]]
                if not lots:
                    continue

                def tire(groupe, cle, f, garde=lambda k: True):
                    v = [s[cle] for x in lots for k, s in x["fabrique"][groupe].items()
                         if garde(k) and s.get(cle) is not None and not math.isnan(s[cle])]
                    return f(v) if v else None
                premiere = lambda k: k.endswith("1")  # noqa: E731
                seconde = lambda k: not k.endswith("1")  # noqa: E731
                med, mx = "biais_par_satellite_abs_median_mm", "biais_par_satellite_abs_max_mm"
                print("| %s | %s | %s / %s | %s / %s | %s / %s | %s / %s | %.1f |" % (
                    nom, voie,
                    nombre(tire("phase", med, mediane, premiere)),
                    nombre(tire("phase", mx, max, premiere)),
                    nombre(tire("phase", med, mediane, seconde)),
                    nombre(tire("phase", mx, max, seconde)),
                    nombre(tire("ionosphere_L1", med, mediane)),
                    nombre(tire("ionosphere_L1", mx, max)),
                    nombre(tire("geometrie", med, mediane)), nombre(tire("geometrie", mx, max)),
                    sum(x["fabrique"]["satellites_par_epoque"] for x in lots) / len(lots)))


def main():
    if len(sys.argv) < 3 or sys.argv[1] not in ("distance", "fabrique"):
        print(__doc__)
        return 2
    bilans = charger(sys.argv[2])
    if sys.argv[1] == "distance":
        par_distance(bilans, (sys.argv[3] if len(sys.argv) > 3 else "A,B,C,D0,D,E").split(","))
    else:
        fabrique(bilans, (sys.argv[3] if len(sys.argv) > 3 else "B,C,D0,D,E").split(","))
    return 0


if __name__ == "__main__":
    sys.exit(main())
