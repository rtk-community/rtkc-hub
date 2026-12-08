#!/usr/bin/env python3
"""Tire au sort des pannes de base (amendements D et E du protocole de la mission « réel, partie 2 »).

  python3 reel/pannes-tirees.py LISTE_RESEAUX GRAINE NOMBRE GENRE[,GENRE…] JOUR[,JOUR…]

LISTE_RESEAUX : étiquette, sept bases, un rover (reel/*-reseaux.passages). Pour chaque panne sont tirés : le jour,
le réseau, la base visée, l'heure de début d'une fenêtre de six heures, l'instant de la panne (entre trois et quatre
heures après le début de la fenêtre : le détecteur a eu son temps d'établissement) et sa direction.

Genres : saut-plan (5 cm), derive-plan (2 cm/h), saut-haut (5 cm), derive-haut (2 cm/h), derive-haut-lente (1 cm/h).

Sortie, une ligne par panne :  numéro genre jour heure_de_début réseau bases rover base_visée instant_s spécification
(la spécification est celle de « vp_banc jouer --panne »). Le même appel rend toujours la même liste.
"""
import math, random, sys

GENRES = {"saut-plan": ("saut", 0.05, True), "derive-plan": ("derive", 0.02, True), "saut-haut": ("saut", 0.05, False),
          "derive-haut": ("derive", 0.02, False), "derive-haut-lente": ("derive", 0.01, False)}


def main():
    if len(sys.argv) != 6:
        print(__doc__)
        return 2
    liste, graine, nombre, genres, jours = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), sys.argv[4].split(","), sys.argv[5].split(",")
    reseaux = []
    for l in open(liste, encoding="utf-8"):
        l = l.split("#")[0].split()
        if len(l) >= 3:
            reseaux.append((l[0], l[1], l[2].split(",")[0]))
    alea = random.Random(graine)
    n = 0
    for genre in genres:
        quoi, amplitude, plan = GENRES[genre]
        for _ in range(nombre):
            jour = alea.choice(jours)
            etiq, bases, rover = alea.choice(reseaux)
            base = alea.choice(bases.split(","))
            heure = alea.randrange(0, 19)  # fenêtre de six heures dans la journée
            instant = alea.randrange(3 * 3600, 4 * 3600)
            if plan:
                az = alea.uniform(0.0, 2.0 * math.pi)
                e, nn, u = amplitude * math.sin(az), amplitude * math.cos(az), 0.0
            else:
                e, nn, u = 0.0, 0.0, amplitude * alea.choice((1.0, -1.0))
            n += 1
            print("%04d %s %s %02d %s %s %s %s %d %s:%s:%d:0:%.5f:%.5f:%.5f" % (n, genre, jour, heure, etiq, bases, rover, base, instant, quoi, base, instant, e, nn, u))
    return 0


if __name__ == "__main__":
    sys.exit(main())
