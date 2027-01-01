#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Mesures des bases après purge, via les API du hub sur une grappe jetable."""
import os
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402
from essai_journaux_d4 import login, requete  # noqa: E402

HUB, OUTIL = map(lambda x: Path(x).resolve(), sys.argv[1:])
DB = 'essai_mesures'
URL = os.environ['MH_PUB_DB_URL']
ADMIN = 'Essai-mesures-2026!'
PAGE = '/api/v1/ia-interne/a-faire'
BASE = '/api/v1/bases/TEST/'
DETAIL = {'SKY_DETAIL_DAYS': '2', 'QC_DETAIL_DAYS': '2'}


def sql(s):
    return socle.psql(URL, DB, s)


def jouer(d, nouveaux):
    h = socle.Hub(HUB, URL, DB, d, {'ADMIN_PASSWORD': ADMIN, **(DETAIL if nouveaux else {})})

    def lire(chemin, jeton=None):
        code, valeur = requete(h.port, 'GET', chemin, jeton=jeton or admin)
        assert code == 200, (chemin, code)
        return valeur

    def purger(**e):
        subprocess.run([OUTIL, 'purge'], check=True, env={**h.env_hubctl, **e}, timeout=90)

    def ciel():
        return lire(BASE + 'sky?hours=96')

    def qc():
        return lire(BASE + 'qc?hours=96')['points']

    def originaux(doc):
        return [{k: v for k, v in p.items() if k != 'summarized'} for p in doc['series']]

    try:
        assert h.attendre()
        admin = login(h.port, 'admin', ADMIN, None)[1]['token']
        if nouveaux:
            assert 'suggest_summary' not in lire(PAGE)
            print('Installation neuve avec détail réglé : pas de suggestion.')
            return
        sql("""INSERT INTO bases (mountpoint, origin, state) VALUES ('TEST','local','active');
            CREATE TABLE repere AS SELECT date_trunc('hour',now() - interval '3 days') AS heure;
            INSERT INTO stream_sky (mountpoint, at, window_s, sats, suite)
            SELECT 'TEST', heure + k*interval '1 minute', 60,
              CASE k WHEN 1 THEN '[{"cnr":{"a":40,"b":48},"slips":2}]'::jsonb
                     WHEN 2 THEN '[{"cnr":{"a":50},"slips":1},{"cnr":{},"slips":0}]'::jsonb
                     ELSE '[]'::jsonb END,
              jsonb_build_object('cadence_s', k, 'jitter_s', CASE k WHEN 1 THEN 0.1 END,
                'sigqc', jsonb_build_object('mp_rms_sys_m',jsonb_build_object('G',k),
                'phases',100,'slips', k,'observed', k*10,'expected',100))
            FROM repere, unnest(ARRAY[1,2,21,60,120]) k;
            INSERT INTO stream_qc (mountpoint, at, window_s, bytes, frames, crc_errors, epochs,
                latency_ms_avg, latency_ms_max, msg_counts,sats,bands,has_1005,has_1033,has_1230,has_eph,pos_dev_m,score)
            SELECT 'TEST', heure + k*interval '1 minute', 10, k*10,k,1,k,
                CASE WHEN k<>2 THEN k*10 END,k*20,'{}','{}','{}',true,false,false,false,
                CASE WHEN k=1 THEN 1.0 END, CASE WHEN k=1 THEN 100 ELSE 20 END
            FROM repere, unnest(ARRAY[1,2,21,60,120]) k""")
        a = ciel()
        assert len(a['series']) == 4 and len(qc()) == 4
        purger()
        assert ciel() == a and not any('summarized' in p for p in qc())
        for mauvais in ('', '0', '-1', '3j', '30'):
            purger(SKY_DETAIL_DAYS=mauvais)
            assert ciel() == a
        purger(QC_DETAIL_DAYS='2')
        assert ciel() == a, 'Le réglage QC existant a changé le ciel'
        purger(**DETAIL)
        b = ciel()
        assert sql('SELECT count(*) FROM stream_sky') == '3', 'Une ligne de ciel par heure ancienne'
        assert [p.get('summarized') for p in b['series']] == [True, True, True, None]
        assert originaux(b) == a['series'] and {**b, 'series': a['series']} == a
        assert b['series'][0]['cnr_avg'] == 47 and b['series'][0]['slips'] == 3
        assert b['series'][1]['cnr_avg'] is None and b['series'][1]['jitter_s'] is None
        p = qc()
        assert len(p) == 3 and [x.get('summarized') for x in p] == [True, True, None]
        assert (p[0]['score'], p[0]['latency_ms'], p[0]['pos_dev_m'], p[0]['bytes']) == (47, 110, 1, 240)
        assert p[0]['samples'] == 3 and p[0]['at'].endswith(':00:00+00:00')
        purger(**DETAIL)
        assert ciel() == b and qc() == p
        sql("""INSERT INTO stream_sky (mountpoint, at, window_s, sats, suite)
               SELECT 'TEST', heure + interval '90 seconds', 60, '[{"cnr":{"a":31},"slips":4}]', '{}'
               FROM repere""")
        purger(**DETAIL)
        c = ciel()
        assert sql('SELECT count(*) FROM stream_sky') == '3'
        assert c['series'][0]['cnr_avg'] == (44+50+31)/3 and c['series'][0]['slips'] == 7
        assert c['series'][1:] == b['series'][1:]
        assert lire(PAGE)['suggest_summary'] == ['QC_DETAIL_DAYS', 'SKY_DETAIL_DAYS']
        print('Ancien hub, deux réglages indépendants, limites, moyennes, absences, seconde purge et retard vérifiés.')
    finally:
        statut = h.arreter()
        socle.sans_rapport_assainisseur(h.texte(), 'mesures')
        assert statut == 0 and not socle.ECHECS


with tempfile.TemporaryDirectory(prefix='mesures-') as racine:
    socle.psql(URL, 'postgres', f'CREATE DATABASE {DB}')
    jouer(Path(racine) / 'ancien', False)
    jouer(Path(racine) / 'nouveau', True)
