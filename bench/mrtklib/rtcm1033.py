#!/usr/bin/env python3
"""Récepteur et antenne annoncés par un flux RTCM 3 (message 1033).

  rtcm1033.py FICHIER.rtcm      → JSON : antenne, numéro de série d'antenne, type de récepteur,
                                  micrologiciel, numéro de série du récepteur ; code 1 si aucun 1033.
Bibliothèque standard seulement ; trames vérifiées par CRC-24Q.
"""
import json
import sys

from rtcm_systemes import trames


def lire_1033(payload):
    """Champs du 1033 : DF003, puis chaînes préfixées de leur longueur (DF029-DF032, DF227-DF232)."""
    pos = 24  # 12 bits de numéro de message, 12 bits de station

    def chaine():
        nonlocal pos
        n = payload[pos // 8]
        debut = pos // 8 + 1
        texte = payload[debut:debut + n].decode("latin-1").strip()
        pos += 8 * (n + 1)
        return texte

    if 12 + 12 > len(payload) * 8:
        return None
    antenne = chaine()
    pos += 8  # DF031 : numéro de réglage de l'antenne
    champs = {"antenne": antenne, "antenne_serie": chaine(), "recepteur": chaine(),
              "micrologiciel": chaine(), "recepteur_serie": chaine()}
    return champs if pos <= len(payload) * 8 else None


def descripteurs(data):
    vus = []
    for num, frame in trames(data):
        if num != 1033:
            continue
        try:
            d = lire_1033(frame[3:-3])
        except IndexError:
            d = None
        if d and d not in vus:
            vus.append(d)
    return vus


def main(argv):
    if len(argv) != 2:
        print("usage : rtcm1033.py FICHIER.rtcm", file=sys.stderr)
        return 2
    vus = descripteurs(open(argv[1], "rb").read())
    if not vus:
        print("aucun message 1033", file=sys.stderr)
        return 1
    print(json.dumps(vus[0] if len(vus) == 1 else vus, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
