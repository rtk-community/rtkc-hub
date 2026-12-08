# -*- coding: utf-8 -*-
"""Recule l'instant de référence (toe, toc) des éphémérides Galileo d'un fichier RINEX 3 de
navigation, sans changer l'orbite ni l'horloge qu'elles décrivent.

Pourquoi : `gnss-sim network` écrit une éphéméride par satellite, datée de la fin de la
première heure. MRTKLIB (donc vbsd) refuse une éphéméride Galileo dont le toe est postérieur à
la mesure (règle « âge des données positif », comme en temps réel) ; les moteurs en Rust
l'acceptent. Pour que tous lisent le même fichier, on ramène le toe avant le début des mesures.

Le modèle radiodiffusé est linéaire en (t - toe) pour l'anomalie moyenne, le nœud et
l'inclinaison ; les termes harmoniques ne dépendent pas de toe. Le changement est donc exact :
M0' = M0 + n·d, Ω0' = Ω0 + Ω̇·d, i0' = i0 + IDOT·d, af0' = af0 + af1·d + af2·d², af1' = af1 + 2·af2·d.

Usage : python3 nav_galileo.py ENTREE SORTIE [recul_s=7200]
"""

import math
import sys
from datetime import datetime, timedelta

MU_GAL = 3.986004418e14


def nombres(ligne, debut):
    champs = []
    for k in range(debut, len(ligne.rstrip("\n")), 19):
        txt = ligne[k:k + 19].strip().replace("D", "E")
        champs.append(float(txt) if txt else 0.0)
    return champs


def ecrire(v):
    s = "%19.12E" % v
    return s.replace("E", "D")


def reculer(lignes, recul_s):
    sortie = []
    i = 0
    entete = True
    while i < len(lignes):
        ligne = lignes[i]
        if entete:
            sortie.append(ligne)
            if "END OF HEADER" in ligne:
                entete = False
            i += 1
            continue
        if not ligne.startswith("E"):
            sortie.append(ligne)
            i += 1
            continue
        bloc = lignes[i:i + 8]
        i += 8
        sat = bloc[0][:3]
        date = datetime.strptime(bloc[0][4:23], "%Y %m %d %H %M %S")
        af0, af1, af2 = nombres(bloc[0], 23)
        l1 = nombres(bloc[1], 4)   # IODnav, Crs, dn, M0
        l2 = nombres(bloc[2], 4)   # Cuc, e, Cus, sqrtA
        l3 = nombres(bloc[3], 4)   # toe, Cic, Omega0, Cis
        l4 = nombres(bloc[4], 4)   # i0, Crc, omega, OmegaDot
        l5 = nombres(bloc[5], 4)   # IDOT, sources, semaine, -
        l7 = nombres(bloc[7], 4)
        d = -float(recul_s)
        if l3[0] + d < 0:
            raise SystemExit("%s : le recul franchit le début de la semaine" % sat)
        a = l2[3] ** 2
        n = math.sqrt(MU_GAL / a ** 3) + l1[2]
        l1[3] += n * d
        l3[2] += l4[3] * d
        l4[0] += l5[0] * d
        l3[0] += d
        af0n = af0 + af1 * d + af2 * d * d
        af1n = af1 + 2.0 * af2 * d
        date += timedelta(seconds=d)
        if l7:
            l7[0] = l3[0]
        sortie.append("%s %s%s%s%s\n" % (sat, date.strftime("%Y %m %d %H %M %S"),
                                           ecrire(af0n), ecrire(af1n), ecrire(af2)))
        for champs in (l1, l2, l3, l4, l5, nombres(bloc[6], 4), l7):
            sortie.append("    " + "".join(ecrire(v) for v in champs) + "\n")
    return sortie


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    recul = float(sys.argv[3]) if len(sys.argv) > 3 else 7200.0
    with open(sys.argv[1]) as f:
        lignes = f.readlines()
    with open(sys.argv[2], "w") as f:
        f.writelines(reculer(lignes, recul))
    return 0


if __name__ == "__main__":
    sys.exit(main())
