# SPDX-License-Identifier: AGPL-3.0-or-later
"""Réserve du disque pour les outils Python de deploy/ : la même que celle du hub, lue dans
c/rtkc-hub/src/disque_reserve.h. Sous elle, aucun gros fichier n'est écrit."""
from pathlib import Path
import re
import shutil

SOURCE = Path(__file__).resolve().parent.parent / 'c/rtkc-hub/src/disque_reserve.h'


def reserve(total):
    """Octets gardés libres sur un disque de `total` octets."""
    texte = SOURCE.read_text(encoding='utf-8')
    part, bas, haut = (int(re.search(rf'^#define MH_RESERVE_{n} (\d+)$', texte, re.M)[1]) for n in ('PCT', 'MIN_GO', 'MAX_GO'))
    return min(max(total * part // 100, bas * 10 ** 9), haut * 10 ** 9)


def place_ok(dossier, octets=0):
    """Vrai si `octets` tiennent sur le disque de `dossier` sans entamer la réserve."""
    d = shutil.disk_usage(dossier)
    return d.total == 0 or d.free - octets >= reserve(d.total)


def exiger(dossier, octets=0):
    if not place_ok(dossier, octets):
        d = shutil.disk_usage(dossier)
        raise SystemExit(f'disque presque plein : {d.free // 10**6} Mo libres sur le disque de {dossier}, '
                         f'{reserve(d.total) // 10**6} Mo de réserve ; rien de plus n\'est écrit')
