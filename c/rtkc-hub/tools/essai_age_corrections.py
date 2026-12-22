#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Âge des corrections vu par les rovers (src/routes_age_corrections.c, relevé dans
src/watch_db.c, propre au hub C), de bout en bout.

Le hub C (assainisseurs) démarre sur une base vide jetable, sur 127.0.0.1, avec des points GGA
écrits à la main (une base QVNT, le VBS). On vérifie :

  1. éteint par défaut : GET /api/v1/stats/bases/{mp} et GET /api/v1/vbs/stats rendent les champs
     du hub Rust et rien d'autre ; mh-hubctl purge ne range rien ;
  2. droits : personnel pour lire le réglage, administrateur pour le changer ; corps refusé ;
  3. allumé (journal de modération) : médiane sur 24 h et nombre de points (âges nuls ou absents,
     points de plus de 24 h et autres bases écartés) ; médiane des rovers du VBS ;
  4. relevé horaire par mh-hubctl purge : heures complètes seulement, une ligne par point de
     montage servi, jamais refaite ; historique par jour dans /stats/bases/{mp} ;
  5. purge au plafond de conservation : 182 jours + 5 s effacé, 182 jours − 5 s gardé ; puis
     réglage du back-office à 60 jours ;
  6. éteindre vide l'historique (journalisé avec le nombre effacé), plus rien n'est rangé, les
     réponses redeviennent celles du Rust ; valeur illisible : éteint, signalé ;
  7. journal du hub sans rapport d'assainisseur ni nom de compte.

  tools/base_jetable.sh python3 -I tools/essai_age_corrections.py --c build/mh-backoffice-san \
      --hubctl build/mh-hubctl-san

Code de sortie : 0 si tout passe. Rien ne sort de la machine ; les mots de passe sont factices.
"""
import argparse
import json
import os
import shutil
import statistics
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
from essai_journaux_d4 import requete  # noqa: E402

ADMIN = 'MotDePasseAdminFactice-0001'
MDP = 'MotDePasseFactice-0005'
ECHECS = []
R = '/api/v1/stats/corrections-age/settings'
CHAMPS_BASE = {'corr_age_median_s', 'corr_age_samples', 'corr_age_daily'}
CHAMPS_VBS = {'corr_age_median_s', 'corr_age_samples'}


def verifier(cond, quoi, detail=''):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi + (f' : {detail}' if detail and not cond else ''))
    if not cond:
        ECHECS.append(quoi)


def jouer(binaire, hubctl, base_url, racine):
    socle.psql(base_url, 'postgres', 'CREATE DATABASE essai_agec')
    q = lambda sql: socle.psql(base_url, 'essai_agec', sql)  # noqa: E731
    h = socle.Hub(binaire, base_url, 'essai_agec', racine / 'hub', {'ADMIN_PASSWORD': ADMIN})

    def purge():
        e = dict(h.env_hubctl)
        e['RETENTION_DAYS'] = '30'
        # Le relevé horaire lit les points GGA gardés : les traces des rovers (aucune par défaut,
        # conservation.h) sont gardées 24 h pour cet essai, comme avant ce changement de défaut.
        e['ROVER_TRACK_HOURS'] = '24'
        res = subprocess.run([str(hubctl), 'purge'], env=e, capture_output=True, timeout=120,
                             stdin=subprocess.DEVNULL)
        return res.returncode, (res.stdout + res.stderr).decode(errors='replace')[:300]

    try:
        verifier(h.attendre(), 'le hub démarre')
        st, js = requete(h.port, 'POST', '/api/v1/auth/login', {'username': 'admin', 'password': ADMIN})
        admin = js['token'] if js else ''
        jetons = {}
        for nom, role in (('essai-operateur', 'operator'), ('essai-lecteur', 'viewer')):
            st, _ = requete(h.port, 'POST', '/api/v1/users', {'username': nom, 'password': MDP, 'role': role},
                            jeton=admin)
            verifier(st in (200, 201), f'compte {nom} créé')
            st, js = requete(h.port, 'POST', '/api/v1/auth/login', {'username': nom, 'password': MDP})
            jetons[role] = js['token'] if js else ''
        op, lect = jetons['operator'], jetons['viewer']
        st, vbs0 = requete(h.port, 'GET', '/api/v1/vbs/stats', jeton=lect)
        vbs = (vbs0 or {}).get('mountpoint', 'VBS')
        q("INSERT INTO sessions (caster_id, kind, mountpoint, started_at, last_seen_at) VALUES"
          " (9201, 'client', 'QVNT', now() - interval '2 days', now()),"
          f" (9202, 'client', '{vbs}', now() - interval '1 hour', now())")
        s1 = q("SELECT id FROM sessions WHERE caster_id = 9201")
        s2 = q("SELECT id FROM sessions WHERE caster_id = 9202")
        # QVNT : 3 points récents, 3 dans l'heure complète d'il y a 2 h, 1 dans celle d'il y a 3 h ;
        # écartés : âge absent, âge négatif, plus de 24 h, autre base. VBS : 2 points servis par QVNT2.
        # Les points « récents » restent dans l'heure en cours (jamais relevée).
        q("INSERT INTO gga_points (session_id, at, lat, lon, mountpoint, diff_age) VALUES"
          f" ({s1}, greatest(date_trunc('hour', now()), now() - interval '10 minutes'), 45, 5, 'QVNT', 0.5),"
          f" ({s1}, greatest(date_trunc('hour', now()), now() - interval '9 minutes'), 45, 5, 'QVNT', 0.9),"
          f" ({s1}, greatest(date_trunc('hour', now()), now() - interval '8 minutes'), 45, 5, 'QVNT', 1.3),"
          f" ({s1}, date_trunc('hour', now()) - interval '2 hours' + interval '5 minutes', 45, 5, 'QVNT', 1),"
          f" ({s1}, date_trunc('hour', now()) - interval '2 hours' + interval '6 minutes', 45, 5, 'QVNT', 2),"
          f" ({s1}, date_trunc('hour', now()) - interval '2 hours' + interval '7 minutes', 45, 5, 'QVNT', 3),"
          f" ({s1}, date_trunc('hour', now()) - interval '3 hours' + interval '1 minute', 45, 5, 'QVNT', 4),"
          f" ({s1}, greatest(date_trunc('hour', now()), now() - interval '7 minutes'), 45, 5, 'QVNT', null),"
          f" ({s1}, greatest(date_trunc('hour', now()), now() - interval '6 minutes'), 45, 5, 'QVNT', -1),"
          f" ({s1}, now() - interval '25 hours', 45, 5, 'QVNT', 100),"
          f" ({s1}, greatest(date_trunc('hour', now()), now() - interval '5 minutes'), 45, 5, 'AUTRE', 50),"
          f" ({s2}, greatest(date_trunc('hour', now()), now() - interval '4 minutes'), 45, 5, 'QVNT2', 1.0),"
          f" ({s2}, greatest(date_trunc('hour', now()), now() - interval '3 minutes'), 45, 5, 'QVNT2', 3.0)")
        attendu = round(statistics.median([0.5, 0.9, 1.3, 1, 2, 3, 4]), 1)

        print('== 1. éteint par défaut')
        st, js = requete(h.port, 'GET', R, jeton=lect)
        verifier(st == 200 and js == {'enabled': False, 'origin': 'defaut', 'default_enabled': False,
                                      'setting_unreadable': False, 'retention_days': 182, 'hours_kept': 0},
                 'réglage : éteint, valeur par défaut, 182 jours', json.dumps(js))
        st, base0 = requete(h.port, 'GET', '/api/v1/stats/bases/QVNT?days=7', jeton=lect)
        verifier(st == 200 and base0 and set(base0) == {'mountpoint', 'days', 'daily', 'sessions', 'qc_avg'},
                 '/stats/bases/QVNT : champs du hub Rust seulement', json.dumps(base0))
        st, js = requete(h.port, 'GET', '/api/v1/vbs/stats', jeton=lect)
        verifier(st == 200 and js and not (CHAMPS_VBS & set(js)), '/vbs/stats : champs du hub Rust seulement')
        rc, sortie = purge()
        verifier(rc == 0 and q('SELECT count(*) FROM corr_age_hourly') == '0', 'éteint : purge sans relevé', sortie)

        print('== 2. droits')
        st, _ = requete(h.port, 'GET', R)
        verifier(st == 401, 'sans compte : 401', f'{st}')
        st, _ = requete(h.port, 'PUT', R, {'enabled': True}, jeton=op)
        verifier(st == 403, 'opérateur : réglage refusé (403)', f'{st}')
        st, _ = requete(h.port, 'PUT', R, {'enabled': True, 'autre': 1}, jeton=admin)
        verifier(st == 400, 'champ inconnu refusé (400)', f'{st}')
        st, _ = requete(h.port, 'PUT', R, {'enabled': 1}, jeton=admin)
        verifier(st == 400, 'mauvais type refusé (400)', f'{st}')
        verifier(q("SELECT count(*) FROM settings WHERE key = 'bases:age_corrections'") == '0',
                 'aucun réglage écrit par les refus')

        print('== 3. allumé')
        st, js = requete(h.port, 'PUT', R, {'enabled': True}, jeton=admin)
        verifier(st == 200 and js and js['enabled'] is True and js['origin'] == 'reglage', 'réglage allumé',
                 json.dumps(js))
        verifier(q("SELECT count(*) FROM moderation_log WHERE action = 'corrections_age_on'") == '1',
                 'allumage journalisé (journal de modération)')
        st, js = requete(h.port, 'GET', '/api/v1/stats/bases/QVNT?days=7', jeton=lect)
        verifier(st == 200 and js.get('corr_age_median_s') == attendu and js.get('corr_age_samples') == 7
                 and js.get('corr_age_daily') == [], f'QVNT : médiane {attendu} s sur 7 points, historique vide',
                 json.dumps(js))
        verifier(all(js.get(k) == base0.get(k) for k in base0), 'QVNT : champs du Rust inchangés')
        st, js = requete(h.port, 'GET', '/api/v1/stats/bases/RIEN', jeton=lect)
        verifier(st == 200 and js.get('corr_age_median_s') is None and js.get('corr_age_samples') == 0,
                 'base sans point : médiane nulle, 0 point', json.dumps(js))
        st, js = requete(h.port, 'GET', '/api/v1/vbs/stats', jeton=lect)
        verifier(st == 200 and js.get('corr_age_median_s') == 2.0 and js.get('corr_age_samples') == 2
                 and 'corr_age_daily' not in js, 'VBS : médiane 2,0 s sur 2 points', json.dumps(js))

        print('== 4. relevé horaire')
        rc, sortie = purge()
        verifier(rc == 0, 'mh-hubctl purge réussit', sortie)
        lignes = q("SELECT mountpoint || '|' || samples || '|' || median_s || '|' ||"
                   " extract(epoch FROM date_trunc('hour', now()) - hour)::int / 3600"
                   " FROM corr_age_hourly ORDER BY mountpoint, hour").splitlines()
        verifier(lignes == ['QVNT|1|4|3', 'QVNT|3|2|2'], 'heures complètes de QVNT seulement (2 lignes)',
                 repr(lignes))
        q("UPDATE gga_points SET diff_age = 9 WHERE mountpoint = 'QVNT' AND diff_age = 2")
        rc, _ = purge()
        verifier(q("SELECT string_agg(median_s::text, ',' ORDER BY hour) FROM corr_age_hourly") == '4,2',
                 'une heure relevée ne change plus')
        st, js = requete(h.port, 'GET', '/api/v1/stats/bases/QVNT?days=7', jeton=lect)
        jours = (js or {}).get('corr_age_daily', [])
        verifier(sum(j['hours'] for j in jours) == 2 and sum(j['samples'] for j in jours) == 4
                 and all(len(j['day']) == 10 and j['median_s'] in (2.0, 3.0, 4.0) for j in jours),
                 'historique par jour : 2 heures, 4 points', json.dumps(jours))
        st, js = requete(h.port, 'GET', R, jeton=lect)
        verifier(js.get('hours_kept') == 2, 'réglage : 2 heures gardées', json.dumps(js))

        print('== 5. purge au plafond de conservation')
        for borne, reglage in ((182, None), (60, 60)):
            if reglage:
                st, _ = requete(h.port, 'PUT', '/api/v1/conservation', {'days': reglage}, jeton=admin)
                verifier(st == 200, f'conservation réglée à {reglage} jours')
            q('DELETE FROM corr_age_hourly')
            for nom, signe in (('VIEUX', '+'), ('JEUNE', '-')):
                q("INSERT INTO corr_age_hourly (mountpoint, hour, samples, median_s) VALUES"
                  f" ('{nom}', clock_timestamp() - make_interval(secs => {borne * 86400}{signe}5), 1, 1)")
            rc, sortie = purge()
            verifier(rc == 0, f'{borne} j : mh-hubctl purge réussit', sortie)
            reste = q("SELECT string_agg(mountpoint, ',' ORDER BY mountpoint) FROM corr_age_hourly"
                      " WHERE mountpoint IN ('VIEUX', 'JEUNE')")
            verifier(reste == 'JEUNE', f'{borne} j + 5 s effacé, {borne} j − 5 s gardé', reste)
        st, _ = requete(h.port, 'PUT', '/api/v1/conservation', {'days': 182}, jeton=admin)

        print('== 6. éteindre vide l\'historique')
        n = q('SELECT count(*) FROM corr_age_hourly')
        verifier(int(n) >= 1, 'historique non vide avant extinction', n)
        st, js = requete(h.port, 'PUT', R, {'enabled': False}, jeton=admin)
        verifier(st == 200 and js and js['enabled'] is False and js['hours_kept'] == 0, 'réglage éteint',
                 json.dumps(js))
        verifier(q('SELECT count(*) FROM corr_age_hourly') == '0', 'historique effacé')
        verifier(q("SELECT details->>'erased_hours' FROM moderation_log WHERE action = 'corrections_age_off'") == n,
                 'extinction journalisée avec le nombre effacé')
        rc, _ = purge()
        verifier(q('SELECT count(*) FROM corr_age_hourly') == '0', 'éteint : plus rien de rangé')
        st, js = requete(h.port, 'GET', '/api/v1/stats/bases/QVNT?days=7', jeton=lect)
        verifier(st == 200 and not (CHAMPS_BASE & set(js)), 'éteint : réponse du Rust')
        q("UPDATE settings SET value = '{\"enabled\": \"oui\"}' WHERE key = 'bases:age_corrections'")
        st, js = requete(h.port, 'GET', R, jeton=admin)
        verifier(st == 200 and js['enabled'] is False and js['setting_unreadable'] is True,
                 'valeur illisible : éteint, signalé', json.dumps(js))
        st, js = requete(h.port, 'GET', '/api/v1/vbs/stats', jeton=lect)
        verifier(st == 200 and not (CHAMPS_VBS & set(js)), 'valeur illisible : réponse du Rust')
    finally:
        rc = h.arreter()
    verifier(rc == 0, 'arrêt propre', f'code {rc}')
    texte = h.texte()
    socle.ECHECS.clear()
    socle.sans_rapport_assainisseur(texte, 'journal du hub')
    ECHECS.extend(socle.ECHECS)
    verifier('âge des corrections vu par les rovers : réglage allumé' in texte, 'journal : allumage noté')
    verifier('historique effacé' in texte, 'journal : extinction notée')
    verifier('essai-operateur' not in texte and ADMIN not in texte and MDP not in texte,
             'journal : ni nom de compte ni mot de passe')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, help='mh-backoffice (compilé avec les assainisseurs)')
    ap.add_argument('--hubctl', required=True, help='mh-hubctl (compilé avec les assainisseurs)')
    args = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    racine = Path(tempfile.mkdtemp(prefix='essai-age-corrections-'))
    try:
        jouer(Path(args.c).resolve(), Path(args.hubctl).resolve(), base_url, racine)
    finally:
        if ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_age_corrections : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
