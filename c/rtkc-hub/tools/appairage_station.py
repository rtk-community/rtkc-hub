# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Appairage d'une vraie Station vu de sa page locale, pour les essais du hub qui la relient.

La Station 1.0.0-rc.2 répond à chaque geste de sa page par un résultat définitif. Les versions suivantes
gardent la demande et la suivent en arrière-plan : la page lit un état, parfois provisoire. Elles l'annoncent
elles-mêmes, par le champ « legacy » de l'état (vrai seulement devant un ancien hub, qui demande encore un
code) et par « poll_s », le rythme de lecture de leur page. Seule cette annonce ouvre droit à l'attente.
"""
import time

# États qu'une Station en arrière-plan fait évoluer seule ; tout autre état est une réponse définitive.
EN_COURS = ('waiting', 'pending', 'confirming')


def arriere_plan(v):
    """La réponse vient d'une Station qui suit sa demande en arrière-plan."""
    return isinstance(v, dict) and isinstance(v.get('legacy'), bool)


def suivre(page, s, v, voulu, delai):
    """Suit comme la page une demande en arrière-plan, de la réponse (s, v) jusqu'à l'état `voulu`.

    `page(chemin)` : une action sur la page de la Station, rend (code, réponse). S'arrête au premier état
    définitif, à la première réponse qui n'est pas un état, ou après `delai` secondes. La réponse définitive
    d'une Station qui n'annonce pas l'arrière-plan est rendue telle quelle, sans attente. Rend le code, la réponse
    (toujours un dictionnaire) et ce qui a été attendu, pour le message d'échec."""
    debut, vus = time.monotonic(), []
    while arriere_plan(v) and s == 200:
        etat = ' '.join(x for x in (str(v.get('state')), v.get('message_code')) if x)
        if etat not in vus[-1:]:
            vus.append(etat)
        if v.get('state') == voulu or v.get('state') not in EN_COURS:
            break
        reste = delai - (time.monotonic() - debut)
        if reste <= 0:
            vus.append(f'« {voulu} » pas atteint en {delai} s')
            break
        time.sleep(min(v.get('poll_s') or 3, reste))
        s, v = page('/api/pairing/poll')
    return s, v if isinstance(v, dict) else {'texte': v}, 'états lus : ' + ', '.join(vus) if vus else ''
