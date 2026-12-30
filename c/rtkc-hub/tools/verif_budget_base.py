#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Budget des connexions PostgreSQL : le plafond de docker-compose.yml couvre ce que le code peut ouvrir.

Le compte part des sources (tailles des groupes, connexions hors groupe), puis se compare au
commentaire et à max_connections de docker-compose.yml, et aux réglages repris par le banc de nuit.
Une connexion ajoutée au code sans place dans le budget fait échouer ce contrôle.
"""
import pathlib
import re
import sys

ICI = pathlib.Path(__file__).resolve().parents[1]
RACINE = ICI.parents[1]
RESERVE_SUPER = 3     # superuser_reserved_connections, défaut de PostgreSQL
PG_DUMP = 1           # deploy/backup.sh
MARGE = 5             # au moins : psql de l'exploitant, reconnexions avant la fermeture de l'ancienne
# Connexions hors groupe du back-office, une à la fois chacune.
HORS_GROUPE = {'server.c': 1, 'rover_ws_base.c': 1, 'routes_dns_repartition.c': 1, 'poller_relance.c': 1}
# De même pour mh-poller : liaison dédiée du fil de surveillance.
HORS_GROUPE_POLLER = {'poller.c': 1}
# Emploient le groupe du back-office en plus des fils HTTP : surveillance du frontal, calcul PPK.
AUTRES_FILS = 2

echecs = []


def verifier(ok, quoi):
    print(('  ok    ' if ok else '  ÉCHEC ') + quoi)
    if not ok:
        echecs.append(quoi)


def lire(p):
    return (RACINE / p).read_text(encoding='utf-8')


def groupe(fichier):
    m = re.findall(r'mh_db_pool_open\([^,()]+, (\d+)\)', lire(f'c/rtkc-hub/src/{fichier}'))
    assert len(m) == 1, f'{fichier} : groupe de connexions illisible'
    return int(m[0])


def journal(fichier):
    return int('mh_journal_start(' in lire(f'c/rtkc-hub/src/{fichier}'))


m = re.search(r'uint64_t w = (\d+), p = (\d+);', lire('c/rtkc-hub/src/config.c'))
assert m, 'config.c : défauts de MH_WORKERS et MH_DB_POOL illisibles'
fils, places = map(int, m.groups())
compte = {'backoffice': places + sum(HORS_GROUPE.values()) + journal('main.c')}
for nom, f in (('mh-poller', 'poller_main.c'), ('qc', 'qc_main.c'), ('ppp', 'ppp_main.c'), ('ssr', 'ssr_main.c'),
               ('transform', 'transform_main.c'), ('hubctl', 'hubctl.c')):
    compte[nom] = groupe(f) + journal(f)
compte['mh-poller'] += sum(HORS_GROUPE_POLLER.values())
compte['pg_dump'] = PG_DUMP
total = sum(compte.values())
print('compte :', ', '.join(f'{k} {v}' for k, v in compte.items()), f'= {total}')

vues = {p.name: len(re.findall(r'(?<!\w)mh_db_connect_\w+\(', p.read_text(encoding='utf-8')))
        for p in sorted((ICI / 'src').glob('*.c'))}
# db.c les définit ; journal.c est compté par programme ; migrate.c passe avant l'ouverture du groupe
vues = {k: v for k, v in vues.items() if v and k not in ('db.c', 'journal.c', 'migrate.c')}
verifier(vues == HORS_GROUPE | HORS_GROUPE_POLLER, f'connexions hors groupe connues : {vues}')
verifier(places >= fils + AUTRES_FILS, f'groupe du back-office ({places}) : {fils} fils HTTP et {AUTRES_FILS} travaux de fond')

compose = lire('docker-compose.yml')
plafond = int(re.search(r'-c max_connections=(\d+)', compose).group(1))
verifier(plafond >= total + RESERVE_SUPER + MARGE,
         f'max_connections={plafond} : {total} + {RESERVE_SUPER} réservées + {MARGE} de marge au moins')
debut = compose.index('# Budget')
texte = re.sub(r'\n\s*#', '', compose[debut:compose.index('command:', debut)])
for nom, n in compte.items():
    verifier(f'{nom} {n}' in texte, f'commentaire du budget : {nom} {n}')
verifier(f'= {total}' in texte, f'commentaire du budget : total {total}')
verifier(f'-c max_connections={plafond} ' in (ICI / 'tools/banc_nuit.py').read_text(encoding='utf-8'),
         'banc de nuit : même plafond')
print(f'verif_budget_base : {len(echecs)} échec(s)')
sys.exit(1 if echecs else 0)
