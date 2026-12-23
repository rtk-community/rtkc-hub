#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Le dernier relevé du serveur se lit par un index (migration 0188), pas en lisant toute la table.

Table host_metrics créée comme par la migration 0010, remplie de 60 000 relevés (trois semaines à un
relevé toutes les 30 s), puis les deux lectures « dernier relevé » du hub (SQL_HOST_LAST et
SQL_RES_OBSERVATION de src/sql_rust.h) : avant 0188 le plan lit toute la table, après il ne lit que
l'index, et la ligne rendue est la même. Lancé sous tools/base_jetable.sh ; rien ne sort de la machine.
"""
import json
import os
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402
import donnees_hub  # noqa: E402

ECHECS = []
ICI = Path(__file__).resolve().parent
DERNIER = ' FROM host_metrics ORDER BY at DESC LIMIT 1'


def verifier(cond, quoi):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi)
    if not cond:
        ECHECS.append(quoi)


def noeuds(plan):
    yield plan['Node Type']
    for p in plan.get('Plans', []):
        yield from noeuds(p)


def main():
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    db = 'essai_host_metrics'
    psql = lambda sql: socle.psql(base_url, db, sql)  # noqa: E731
    socle.psql(base_url, 'postgres', f'DROP DATABASE IF EXISTS {db}')
    socle.psql(base_url, 'postgres', f'CREATE DATABASE {db}')
    mig = donnees_hub.migrations()
    creation = (mig / '0010_host.sql').read_text(encoding='utf-8')
    fin = creation.index('CREATE INDEX host_metrics_at ON host_metrics USING BRIN (at);')
    psql(creation[:fin] + 'CREATE INDEX host_metrics_at ON host_metrics USING BRIN (at);')
    psql("INSERT INTO host_metrics (at, cpu_pct, data) SELECT now() - make_interval(secs => 30 * g), g % 100, "
         "jsonb_build_object('capacity', jsonb_build_object('cores', 4), 'containers', repeat('x', 400)) "
         "FROM generate_series(1, 60000) g; ANALYZE host_metrics")
    # Les deux lectures du hub sont bien celles éprouvées ici.
    sql_c = (ICI.parent / 'src' / 'sql_rust.h').read_text(encoding='utf-8')
    verifier(len(re.findall(re.escape(DERNIER.strip()), sql_c)) >= 2, 'sql_rust.h lit toujours « ORDER BY at DESC LIMIT 1 » (deux lectures)')
    lectures = {'dernier relevé (accueil, serveur)': 'SELECT at, cpu_pct, data' + DERNIER,
                'observation (ressources)': "SELECT jsonb_build_object('at', at, 'capacity', data->'capacity')" + DERNIER}
    avant = {}
    for nom, sql in lectures.items():
        plan = json.loads(psql('EXPLAIN (FORMAT JSON) ' + sql))[0]['Plan']
        verifier('Seq Scan' in set(noeuds(plan)), f'{nom} : sans 0188, toute la table est lue')
        avant[nom] = psql(sql)
    psql((mig / '0188_host_metrics_dernier.sql').read_text(encoding='utf-8'))
    psql((mig / '0188_host_metrics_dernier.sql').read_text(encoding='utf-8'))  # rejouable
    psql('ANALYZE host_metrics')
    for nom, sql in lectures.items():
        plan = json.loads(psql('EXPLAIN (FORMAT JSON) ' + sql))[0]['Plan']
        vus = set(noeuds(plan))
        verifier('Seq Scan' not in vus and 'Sort' not in vus and bool(vus & {'Index Scan', 'Index Only Scan'}),
                 f'{nom} : avec 0188, lecture par l’index ({", ".join(sorted(vus))})')
        verifier(psql(sql) == avant[nom], f'{nom} : même ligne rendue')
    verifier(psql("SELECT count(*) FROM pg_indexes WHERE tablename='host_metrics' AND indexname='host_metrics_at'") == '1',
             'l’index BRIN des lectures par période reste')
    socle.psql(base_url, 'postgres', f'DROP DATABASE {db}')
    print(f'essai_host_metrics_index : {len(ECHECS)} échec(s)')
    sys.exit(1 if ECHECS else 0)


if __name__ == '__main__':
    main()
