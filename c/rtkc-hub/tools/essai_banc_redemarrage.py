#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Banc du fichier .env (BENCH_NAME, BENCH_MOUNTS_*, src/bootstrap.c) : un redémarrage du hub garde les
choix faits depuis dans Vigie.

  1. base vide : le banc et ses bases sont créés, lus et rattachés ;
  2. une base coupée, une base sortie du banc, puis redémarrage avec le même .env : elles le restent,
     les autres ne changent pas ;
  3. une base ajoutée au .env ensuite est créée dans le banc.

  tools/base_jetable.sh python3 -I tools/essai_banc_redemarrage.py --c build/mh-backoffice-san

Code de sortie : 0 si tout passe.
"""
import argparse
import os
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)

ECHECS = []


def egal(vu, attendu, nom):
    if vu == attendu:
        print(f'  ok   {nom}')
    else:
        ECHECS.append(nom)
        print(f'  ÉCHEC {nom}\n       vu      : {vu}\n       attendu : {attendu}')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, help='mh-backoffice (assainisseurs)')
    binaire = Path(ap.parse_args().c).resolve()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    db = 'essai_banc_redemarrage'
    socle.psql(base_url, 'postgres', f'CREATE DATABASE {db}')

    def bases():
        return socle.psql(base_url, db, "SELECT mountpoint || ' ' || origin || ' ' || coalesce(bench, '-') || ' ' || qc_enabled "
                                        'FROM bases ORDER BY mountpoint').splitlines()

    with tempfile.TemporaryDirectory(prefix='essai-banc-') as d:
        def passage(n, caches):
            h = socle.Hub(binaire, base_url, db, Path(d) / f'hub{n}', {
                'BENCH_NAME': 'BANC', 'BENCH_MOUNTS_DECLARED': 'BNA,BNB', 'BENCH_MOUNTS_HIDDEN': caches})
            try:
                egal(h.attendre(), True, f'démarrage {n}')
            finally:
                code = h.arreter()
            egal(code, 0, f'arrêt {n}')
            socle.sans_rapport_assainisseur(h.texte(), f'journal du démarrage {n}')

        passage(1, 'BNC,BND')
        egal(bases(), ['BNA proxy BANC true', 'BNB proxy BANC true', 'BNC remote BANC true', 'BND remote BANC true'],
             'premier démarrage : banc créé, ses quatre bases lues')
        socle.psql(base_url, db, "UPDATE bases SET qc_enabled = false WHERE mountpoint IN ('BNA', 'BNC');"
                                 "UPDATE bases SET bench = NULL WHERE mountpoint IN ('BNB', 'BNC')")
        passage(2, 'BNC,BND,BNE')
        egal(bases(), ['BNA proxy BANC false', 'BNB proxy - true', 'BNC remote - false', 'BND remote BANC true', 'BNE remote BANC true'],
             'redémarrage : bases coupées ou sorties du banc laissées telles quelles, base nouvelle créée')
    echecs = ECHECS + socle.ECHECS
    print(f'banc au redémarrage : {"OK" if not echecs else str(len(echecs)) + " échec(s)"}')
    return 1 if echecs else 0


if __name__ == '__main__':
    sys.exit(main())
