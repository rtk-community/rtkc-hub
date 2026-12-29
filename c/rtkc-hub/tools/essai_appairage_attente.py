#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Attente de l'appairage dans les essais qui relient une vraie Station (tools/appairage_station.py).

Ces essais ne tournent qu'une fois par semaine ; celui-ci, court et sans programme, tourne dans make check. Une
fausse page répond comme la Station publiée ou comme une Station qui suit sa demande en arrière-plan.

  python3 -I tools/essai_appairage_attente.py
"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import appairage_station as ap  # noqa: E402


def fond(etat, code=''):
    return 200, {'state': etat, 'message_code': code, 'legacy': False, 'poll_s': 0.01}


def refus(s, code):
    return s, {'code': code}


# Nom, réponses successives de la page, état voulu, dernier code et dernier état attendus, lectures de la page.
CAS = [
    ('réponse définitive sans arrière-plan : jamais relue', [(200, {'state': 'pending'}), fond('done')], 'done', 200, 'pending', 0),
    ('refus sans arrière-plan : jamais relu', [refus(409, 'pairing_busy'), fond('done')], 'done', 409, None, 0),
    ('état voulu dès la première réponse', [fond('pending'), fond('done')], 'pending', 200, 'pending', 0),
    ('états provisoires suivis', [fond('waiting', 'opening'), fond('pending'), fond('confirming'), fond('done')], 'done', 200, 'done', 3),
    ('arrêt au premier état définitif', [fond('waiting', 'retry'), fond('error', 'identity'), fond('done')], 'done', 200, 'error', 1),
    ('demande refusée par l’opérateur : arrêt', [fond('refused', 'refused'), fond('done')], 'done', 200, 'refused', 0),
    ('demande disparue : arrêt', [fond('pending'), refus(404, 'no_pairing'), fond('done')], 'done', 404, None, 1),
    ('erreur qui porte un état provisoire : arrêt', [fond('pending'), (503, fond('waiting')[1]), fond('done')], 'done', 503, 'waiting', 1),
    ('réponse illisible : arrêt', [fond('pending'), (0, 'réseau : coupé'), fond('done')], 'done', 0, None, 1),
]


def main():
    defauts = []
    for nom, reponses, voulu, code, etat, lectures in CAS:
        suite, lues = iter(reponses[1:]), []

        def page(chemin):
            lues.append(chemin)
            return next(suite)
        s, v, _ = ap.suivre(page, *reponses[0], voulu, 5)
        if (s, v.get('state'), lues) != (code, etat, ['/api/pairing/poll'] * lectures):
            defauts.append(f'{nom} : {s} {v} {lues}')
    s, v, attente = ap.suivre(lambda _: fond('waiting', 'clock'), *fond('waiting', 'clock'), 'pending', 0.05)
    if (s, v['state']) != (200, 'waiting') or attente != 'états lus : waiting clock, « pending » pas atteint en 0.05 s':
        defauts.append(f'délai dépassé : {s} {v} {attente}')
    for x in defauts:
        print('DÉFAUT ' + x)
    print(f'attente de l’appairage : {len(CAS) + 1} cas, {len(defauts)} défaut(s)')
    return 1 if defauts else 0


if __name__ == '__main__':
    sys.exit(main())
