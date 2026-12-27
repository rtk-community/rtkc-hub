# SPDX-License-Identifier: AGPL-3.0-or-later
"""Mesure commune des trames effectivement lues, après les sorties du caster."""
from collections import defaultdict, deque
from io import BytesIO
import math
from temoin import comparer, lire


def relever(reference, octets, instants=None):
    """Associer chaque lecture à une seule occurrence attendue, rangs à partir de 1."""
    if instants is not None and (len(instants) != len(octets) or any(
            not math.isfinite(t) or (i and t < instants[i - 1]) for i, t in enumerate(instants))):
        raise ValueError("horodatage incomplet ou non monotone")
    qualite, lus = lire(BytesIO(octets))
    compte = comparer(reference, lus)
    attente = defaultdict(deque)
    for rang, trame in enumerate(reference, 1):
        attente[trame].append(rang)
    rangs = []
    for trame in lus:
        disponibles = attente.get(trame)
        rangs.append(disponibles.popleft() if disponibles else None)
    absences = sorted(rang for file in attente.values() for rang in file)
    return dict(conforme=bool(lus) and not qualite["octets_hors_trames"] and lus == reference,
                recues=len(lus), attendues=len(reference), rangs=rangs, absences=absences,
                doublons=compte["doublons_excedentaires_au_rover"],
                inversions=compte["hors_ordre_fifo"], ajouts=compte["ajouts_inedits"],
                octets_inattendus=qualite["octets_hors_trames"],
                crc=qualite["candidats_crc_incorrect"]), qualite, lus
