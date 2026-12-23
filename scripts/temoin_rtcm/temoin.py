# SPDX-License-Identifier: AGPL-3.0-or-later
"""Compare en mémoire deux captures locales du même flux binaire RTCM3."""

import argparse
import json
import os
import stat
import sys
from bisect import bisect_left
from collections import Counter


MAX_OCTETS = 8 * 1024 * 1024
MAX_TRAMES = 100_000
MAX_TRAVAIL_CRC = 4 * MAX_OCTETS
LONGUEURS = {1005: 19, 1006: 21}


def _reste(octet):
    valeur = octet << 16
    for _ in range(8):
        valeur <<= 1
        if valeur & 0x1000000:
            valeur ^= 0x1864CFB
    return valeur


TABLE = tuple(_reste(i) for i in range(256))


def crc24q(donnees):
    crc = 0
    for octet in donnees:
        crc = ((crc << 8) & 0xFFFFFF) ^ TABLE[(crc >> 16) ^ octet]
    return crc


def lire(flux):
    bloc = flux.read(MAX_OCTETS + 1)
    if len(bloc) > MAX_OCTETS:
        raise ValueError("limite de taille dépassée")
    trames = []
    types, erreurs_ref = Counter(), Counter()
    i = travail = reserve = tronque = mauvais_crc = courts = retenus = 0
    while True:
        i = bloc.find(b"\xd3", i)
        if i < 0:
            break
        debut = i
        i += 1  # Sur erreur, rechercher le prochain préambule, même dans le candidat.
        if debut + 2 <= len(bloc) and bloc[debut + 1] & 0xFC:
            reserve += 1
            continue
        if debut + 3 > len(bloc):
            tronque += 1
            continue
        taille = int.from_bytes(bloc[debut + 1:debut + 3], "big")
        fin = debut + 3 + taille
        if fin + 3 > len(bloc):
            tronque += 1
            continue
        travail += fin - debut
        if travail > MAX_TRAVAIL_CRC:
            raise ValueError("limite de travail de resynchronisation dépassée")
        if crc24q(bloc[debut:fin]) != int.from_bytes(bloc[fin:fin + 3], "big"):
            mauvais_crc += 1
            continue
        if len(trames) >= MAX_TRAMES:
            raise ValueError("limite de trames dépassée")
        i = fin + 3
        trames.append(bloc[debut:i])
        retenus += i - debut
        if taille < 2:
            courts += 1
            continue
        numero = int.from_bytes(bloc[debut + 3:debut + 5], "big") >> 4
        types[numero] += 1
        if numero in LONGUEURS and taille != LONGUEURS[numero]:
            erreurs_ref[numero] += 1

    msm = {n: q for n, q in sorted(types.items())
           if 107 <= n // 10 <= 113 and 1 <= n % 10 <= 7}
    references = {n: types[n] - erreurs_ref[n] for n in LONGUEURS}
    bilan = {
        "octets": len(bloc),
        "vide": not bloc,
        "octets_hors_trames": len(bloc) - retenus,
        "candidats_bits_reserves_invalides": reserve,
        "candidats_crc_incorrect": mauvais_crc,
        "candidats_tronques": tronque,
        "trames_crc_correct": len(trames),
        "sans_type_lisible": courts,
        "references_longueur_correcte": references,
        "references_longueur_incorrecte": {n: erreurs_ref[n] for n in LONGUEURS},
        "reference_absente_ou_incorrecte": not any(references.values()),
        "types_msm_observes": msm,
    }
    return bilan, trames


def comparer(entree, rover):
    a, b = Counter(entree), Counter(rover)
    positions = {}
    for i in reversed(range(len(entree))):
        positions.setdefault(entree[i], []).append(i)

    # Longueur de la plus longue sous-suite croissante des indices appariés.
    fins = []
    communes = 0
    for trame in rover:
        disponibles = positions.get(trame)
        if disponibles:
            rang = disponibles.pop()
            communes += 1
            k = bisect_left(fins, rang)
            if k == len(fins):
                fins.append(rang)
            else:
                fins[k] = rang
    return {
        "communes": communes,
        "manquantes_au_rover": len(entree) - communes,
        "ajouts_inedits": sum(q for t, q in b.items() if t not in a),
        "doublons_excedentaires_au_rover": sum(max(0, b[t] - a[t]) for t in a),
        "repetitions_entree": len(entree) - len(a),
        "repetitions_rover": len(rover) - len(b),
        "identites_communes_repetees": sum(
            1 for t in a if b[t] and max(a[t], b[t]) > 1
        ),
        "hors_ordre_fifo": communes - len(fins) if communes >= 2 else None,
    }


def analyser(entree, rover):
    source, a = lire(entree)
    cible, b = lire(rover)
    rapport = {"entree": source, "rover": cible, "comparaison": None}
    if not a or not b:
        rapport["etat"] = "inexploitable"
        return rapport, 2
    rapport["comparaison"] = comparer(a, b)
    anomalie = a != b or any(
        p["octets_hors_trames"] or p["sans_type_lisible"]
        or p["reference_absente_ou_incorrecte"]
        or any(p["references_longueur_incorrecte"].values())
        for p in (source, cible)
    )
    rapport["etat"] = "a_examiner" if anomalie else "aucun_ecart_detecte"
    return rapport, int(anomalie)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("entree", help="capture brute en entrée")
    parser.add_argument("rover", help="capture brute indépendante côté rover")
    args = parser.parse_args()
    try:
        for nom in (args.entree, args.rover):
            if nom.startswith(("//", "\\\\")) or not stat.S_ISREG(os.stat(nom).st_mode):
                raise ValueError("deux fichiers locaux ordinaires sont requis")
        with open(args.entree, "rb") as entree, open(args.rover, "rb") as rover:
            if os.path.sameopenfile(entree.fileno(), rover.fileno()):
                raise ValueError("les deux chemins désignent le même fichier")
            rapport, code = analyser(entree, rover)
    except (OSError, ValueError, MemoryError) as erreur:
        motif = str(erreur) if isinstance(erreur, ValueError) else "lecture ou mémoire indisponible"
        rapport, code = {"etat": "inexploitable", "motif": motif}, 2
    print(json.dumps(rapport, indent=2))
    return code


if __name__ == "__main__":
    sys.exit(main())
