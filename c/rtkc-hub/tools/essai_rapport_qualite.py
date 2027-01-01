#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Rapports de qualité journaliers des bases (propres au hub C, ÉTEINTS d'origine), de bout en bout.

Le hub C, mh-hubctl et mh-poller (assainisseurs) travaillent sur une base jetable, sur 127.0.0.1 ; rien ne sort de la
machine. Les mesures d'une journée entière sont écrites en base comme les écrivent mh-qc et mh-ppp (une
fenêtre toutes les 10 s, un ciel par minute, une solution PPP toutes les 5 minutes). L'essai vérifie :
  1. d'origine, rien n'est écrit ; droits (401, 403) et corps refusés ;
  2. allumés : un rapport par base suivie pour le dernier jour UTC terminé, avec le bon verdict :
     réussi ; échoué pour 5 minutes de latence qu'une moyenne cacherait, pour un silence prouvé par
     l'alerte, pour une antenne déplacée une heure, pour une heure de mauvais signal ; « ne peut pas
     juger » pour une demi-journée, pour aucune mesure, pour un silence pendant une panne du caster ;
  3. un rapport écrit ne change plus ; détail d'une base ; CSV ; un propriétaire ne voit que ses bases ;
  4. le rapport est écrit AVANT le résumé horaire (QC_DETAIL_DAYS) ; recalculé après, il dit
     « ne peut pas juger » au lieu de juger des moyennes ;
  5. éteints de nouveau : plus rien n'est écrit, les anciens restent lisibles et partent au plafond de
     conservation ; réglage illisible : éteints et signalé ;
  6. jamais « réussi » à tort : coupures courtes sans alerte, 1005 qui n'arrive plus ;
  7. jamais « échoué » à cause du hub : quarantaine, accès réseau coupé, caster figé, alerte restée
     ouverte ; mais une vraie panne de la base reste un échec ;
  8. une base en erreur n'empêche pas les rapports des autres ;
  9. mh-poller arrêté pendant le calcul : il n'attend pas la fin du passage, la purge ne passe pas avant les
     rapports qui manquent, et le lancement suivant les écrit.
Lancé par « make essai-rapport-qualite » sous tools/base_jetable.sh.
"""
import argparse
import csv
import io
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
from essai_journaux_d4 import requete  # noqa: E402

ADMIN = 'MotDePasseAdminFactice-0001'
MDP = 'MotDePasseFactice-0012'
DB = 'essai_rapport'
R = '/api/v1/quality-reports'
ECHECS = []
# RQNON : base distante sans contrôle qualité, donc sans rapport.
BASES = ('RQBON', 'RQLAT', 'RQMUET', 'RQDEPL', 'RQSIG', 'RQDEMI', 'RQRIEN', 'RQPANNE')
ATTENDUS = {'RQBON': 'passed', 'RQLAT': 'failed', 'RQMUET': 'failed', 'RQDEPL': 'failed', 'RQSIG': 'failed',
            'RQDEMI': 'unknown', 'RQRIEN': 'unknown', 'RQPANNE': 'unknown'}
# Dernier jour UTC terminé depuis 5 minutes, comme rapport_qualite_db.c ; d jours plus tôt.
JOUR = "((now() - interval '5 minutes')::date - 1 - {})"


def verifier(cond, quoi, detail=''):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi + (f' : {detail}' if detail and not cond else ''), flush=True)
    if not cond:
        ECHECS.append(quoi)


def semer(q, mp, avant, de=0, a=1440, latence='400', multitrajet='0.2', ecart='0.01'):
    """Une journée de mesures, de la minute `de` à la minute `a` (non comprise)."""
    t0 = JOUR.format(avant) + '::timestamptz'
    # Sans les déclencheurs : la numérotation des fenêtres des Stations, ligne à ligne, prendrait des minutes.
    q("SET session_replication_role = replica;"
      "INSERT INTO stream_qc (mountpoint, at, window_s, bytes, frames, crc_errors, epochs, latency_ms_avg,"
      " msg_counts, sats, bands, has_1005, has_1033, has_1230, has_eph, pos_dev_m, score)"
      f" SELECT '{mp}', {t0} + (s + 10) * interval '1 second', 10, 9000, 50, 0, 10, {latence}, '{{}}', '{{}}', '{{}}',"
      f" true, true, true, true, 0.002, 95 FROM generate_series({de} * 60, {a} * 60 - 1, 10) s,"
      " LATERAL (SELECT s / 60 AS m) x")
    suite = ("jsonb_build_object('sigqc', jsonb_build_object('mp_rms_sys_m', jsonb_build_object('G', 0.15, 'E', "
             + multitrajet + "), 'slips', 0, 'phases', 5000, 'observed', 1990, 'expected', 2000))")
    q("INSERT INTO stream_sky (mountpoint, at, window_s, sats, suite)"
      f" SELECT '{mp}', {t0} + (m + 1) * interval '1 minute', 60, '[]', {suite} FROM generate_series({de}, {a} - 1) m")
    q("INSERT INTO base_ppp (mountpoint, at, de, dn, du, sigma_u, n_sat, fixed)"
      f" SELECT '{mp}', {t0} + m * interval '1 minute', {ecart}, 0, 0.01, 0.01, 20, true"
      f" FROM generate_series({de}, {a} - 1, 5) m")


def defauts(q, h, admin, purge):
    """Cas 6 à 8 : trois bases, une journée neuve à chaque cas, hub en marche toute la journée."""
    print('== 6. jamais « réussi » à tort')
    t = lambda m: JOUR.format(0) + f"::timestamptz + {m} * interval '1 minute'"  # noqa: E731
    trois = ('RQA', 'RQB', 'RQC')
    for mp in trois:
        requete(h.port, 'POST', '/api/v1/bases',
                {'mountpoint': mp, 'origin': 'local', 'identifier': f'Essai {mp}', 'lat': 47.0, 'lon': 1.0}, jeton=admin)
    q("UPDATE bases SET created_at = now() - interval '30 days', state = 'active', ref_x = 4350000, ref_y = 76000, ref_z = 4640000")
    st, _ = requete(h.port, 'PUT', R, {'enabled': True}, jeton=admin)
    verifier(st == 200, 'rapports rallumés')
    q("INSERT INTO host_metrics (at) SELECT " + t('m') + " + interval '30 seconds' FROM generate_series(0, 1439) m")

    def neuf():
        q("DELETE FROM base_quality_daily; DELETE FROM stream_qc; DELETE FROM stream_sky; DELETE FROM base_ppp; DELETE FROM alerts;"
          " UPDATE bases SET state = 'active'; DELETE FROM station_events")
        for mp in trois:
            semer(q, mp, 0)

    def couper(mp, de, a, alerte='qc:unreachable:', fin=True):
        """Plus rien de la minute `de` à la minute `a`, avec son alerte (ouverte 1 minute après)."""
        q(f"DELETE FROM stream_qc WHERE mountpoint = '{mp}' AND at > {t(de)} AND at <= {t(a)};"
          f"DELETE FROM stream_sky WHERE mountpoint = '{mp}' AND at > {t(de)} AND at <= {t(a)}")
        if alerte:
            ouvrir(alerte + mp, de + 1, a if fin else None)

    def ouvrir(cle, de, a):
        q("INSERT INTO alerts (key, level, source, message, opened_at, resolved_at) VALUES"
          f" ('{cle}', 'critical', 'essai', 'essai', {t(de)}, {t(a) if a is not None else 'NULL'})")

    def etat(mp, m, de, vers):
        q("INSERT INTO station_events (mountpoint, seq, at, type, severity, message, data) SELECT"
          f" '{mp}', COALESCE(max(seq), 0) + 1, {t(m)}, 'state_changed', 'info', 'essai',"
          f" jsonb_build_object('from', '{de}', 'to', '{vers}') FROM station_events WHERE mountpoint = '{mp}'")

    def lire():
        purge()
        res = {}
        for mp in trois:
            _, js = requete(h.port, 'GET', f'/api/v1/bases/{mp}/quality-reports', jeton=admin)
            if js and js['items']:
                res[mp] = (js['items'][0]['verdict'], {c['id']: c for c in js['items'][0]['criteria']})
        return res

    def attendu(res, mp, verdict, quoi, **champs):
        v, c = res.get(mp, (None, {}))
        f = c.get('stream', {})
        verifier(v == verdict and all(f.get(k) == x for k, x in champs.items()), quoi, f'{v} {json.dumps(f)}')

    neuf()
    for k in range(35):
        couper('RQA', 10 + 40 * k, 12 + 40 * k, alerte=None)
    q("UPDATE stream_qc SET has_1005 = false WHERE mountpoint = 'RQB'")
    r = lire()
    attendu(r, 'RQA', 'unknown', '35 coupures de 2 minutes sans alerte : ne peut pas juger', bad=0, reason='measurement_gaps')
    verifier(r['RQB'][0] == 'unknown' and r['RQB'][1]['announced_position']['reason'] == 'not_measured',
             'aucune 1005 de la journée : ne peut pas juger', json.dumps(r['RQB'][1]['announced_position']))
    attendu(r, 'RQC', 'passed', 'la base sans défaut reste réussie', bad=0)

    print('== 7. jamais « échoué » à cause du hub')
    neuf()
    couper('RQA', 13, 1440, fin=False)
    q("UPDATE bases SET state = 'quarantine' WHERE mountpoint = 'RQA'; DELETE FROM station_events")
    couper('RQB', 600, 1440, fin=False)
    etat('RQB', 720, 'active', 'quarantine')
    couper('RQC', 300, 600)
    etat('RQC', 302, 'active', 'quarantine')
    etat('RQC', 600, 'quarantine', 'active')
    r = lire()
    attendu(r, 'RQA', 'unknown', 'en quarantaine, alerte restée ouverte : ne peut pas juger', bad=0, measured=13)
    attendu(r, 'RQB', 'failed', 'panne avant la quarantaine : échec, sans compter la quarantaine', bad=119)
    attendu(r, 'RQC', 'unknown', 'quarantaine levée depuis : ses heures ne comptent pas contre la base', bad=1)

    neuf()
    for mp in trois:
        couper(mp, 600, 628)
    r = lire()
    for mp in trois:
        attendu(r, mp, 'unknown', f'{mp} : toutes les bases muettes ensemble, ne peut pas juger', bad=0, measured=1412)

    neuf()
    couper('RQA', 600, 608)
    couper('RQB', 600, 608, alerte=None)
    couper('RQC', 600, 608, alerte=None)
    r = lire()
    attendu(r, 'RQA', 'unknown', 'même sans alerte chez les autres : reçues juste avant, muettes en même temps', bad=0, measured=1432)

    neuf()
    couper('RQA', 600, 628)
    couper('RQB', 600, 628, alerte='base:silent:')
    r = lire()
    attendu(r, 'RQA', 'failed', 'deux bases muettes, la troisième reçue : échec', bad=27)
    attendu(r, 'RQB', 'failed', 'et pour l\'autre aussi (alerte base:silent)', bad=27)
    attendu(r, 'RQC', 'passed', 'la troisième est réussie')

    neuf()
    for mp in ('RQA', 'RQB'):
        q(f"UPDATE stream_qc SET frames = 0 WHERE mountpoint = '{mp}' AND at > {t(600)} AND at <= {t(610)}")
    ouvrir('caster:down', 600, 610)
    q(f"UPDATE stream_qc SET frames = 0 WHERE mountpoint = 'RQB' AND at > {t(900)} AND at <= {t(910)}")
    r = lire()
    attendu(r, 'RQA', 'unknown', 'fenêtres vides pendant une panne du caster : non mesurées', bad=0, measured=1430)
    attendu(r, 'RQB', 'failed', 'fenêtres vides hors de cette panne : échec', bad=10, measured=1430)

    neuf()
    couper('RQA', 600, 610, fin=False)
    couper('RQA', 900, 1000, alerte=None)
    r = lire()
    attendu(r, 'RQA', 'failed', 'alerte jamais fermée : elle prouve la première coupure, pas la seconde', bad=9, longest=9, measured=1339)

    print('== 8. une base en erreur')
    neuf()
    q("CREATE FUNCTION essai_refus() RETURNS trigger LANGUAGE plpgsql AS $$ BEGIN RAISE EXCEPTION 'essai : refus'; END $$;"
      " CREATE TRIGGER essai_refus BEFORE INSERT ON base_quality_daily FOR EACH ROW WHEN (NEW.mountpoint = 'RQA')"
      " EXECUTE FUNCTION essai_refus()")
    sortie = purge(erreur=True)
    verifier('RQA' in sortie and 'essai : refus' in sortie, 'la base en erreur est nommée', sortie[:400])
    verifier(q("SELECT string_agg(mountpoint, ',' ORDER BY mountpoint) FROM base_quality_daily") == 'RQB,RQC',
             'les bases suivantes ont leur rapport')
    q("DROP TRIGGER essai_refus ON base_quality_daily; DROP FUNCTION essai_refus()")
    verifier(sorted(lire()) == list(trois), 'au passage suivant, la base reprise a le sien')


def arret_en_cours(q, h, fond, racine):
    """Arrêt demandé pendant le calcul des rapports ; chaque écriture est ralentie exprès."""
    print('== 9. arrêt pendant le calcul')
    n = 40
    q("DELETE FROM bases; DELETE FROM base_quality_daily")
    q("INSERT INTO bases (mountpoint, origin, state, created_at) SELECT 'RQT' || i, 'local', 'active', now() - interval '30 days'"
      f" FROM generate_series(1, {n}) i")
    q("UPDATE settings SET value = jsonb_build_object('enabled', true, 'since', to_char((now() - interval '5 minutes')::date, 'YYYY-MM-DD'))"
      " WHERE key = 'bases:rapport_qualite'")
    # Une vieille mesure que seule la purge horaire efface.
    q("INSERT INTO stream_qc (mountpoint, at, window_s, bytes, frames, crc_errors, epochs, latency_ms_avg, msg_counts, sats, bands,"
      " has_1005, has_1033, has_1230, has_eph, pos_dev_m, score) VALUES ('RQT1', now() - interval '900 days', 10, 9000, 50, 0, 10,"
      " 400, '{}', '{}', '{}', true, true, true, true, 0.002, 95)")
    vieille = lambda: q("SELECT count(*) FROM stream_qc WHERE at < now() - interval '800 days'")  # noqa: E731
    ecrits = lambda: int(q('SELECT count(*) FROM base_quality_daily'))  # noqa: E731
    q("CREATE FUNCTION essai_lent() RETURNS trigger LANGUAGE plpgsql AS $$ BEGIN PERFORM pg_sleep(0.5); RETURN NEW; END $$;"
      " CREATE TRIGGER essai_lent BEFORE INSERT ON base_quality_daily FOR EACH ROW EXECUTE FUNCTION essai_lent()")
    vu = fond(lambda t: ecrits() >= 2, racine / 'fond-3.log')
    k = ecrits()
    verifier(vu and 2 <= k < n, f'arrêt demandé en plein calcul : le passage s\'arrête à la base en cours ({k} rapports sur {n})')
    verifier(vieille() == '1', 'passage interrompu : la purge horaire ne passe pas avant les rapports qui manquent')
    q("DROP TRIGGER essai_lent ON base_quality_daily; DROP FUNCTION essai_lent()")
    # Le journal dit « écrit(s) » à la fin du passage ; la purge suit.
    vu = fond(lambda t: ecrits() == n and vieille() == '0', racine / 'fond-4.log')
    verifier(vu and ecrits() == n, 'lancement suivant : les rapports qui manquaient sont écrits, puis la purge passe', f'{ecrits()} {vieille()}')


def jouer(binaire, hubctl, poller, base_url, racine):
    socle.psql(base_url, 'postgres', f'CREATE DATABASE {DB}')
    q = lambda sql: socle.psql(base_url, DB, sql)  # noqa: E731
    h = socle.Hub(binaire, base_url, DB, racine / 'hub', {'ADMIN_PASSWORD': ADMIN, 'RETENTION_DAYS': '30'})

    def purge(erreur=False, **plus):
        e = dict(h.env_hubctl)
        e['RETENTION_DAYS'] = '30'
        e.update(plus)
        res = subprocess.run([str(hubctl), 'purge'], env=e, capture_output=True, timeout=600, stdin=subprocess.DEVNULL)
        sortie = (res.stdout + res.stderr).decode(errors='replace')
        socle.ECHECS.clear()
        socle.sans_rapport_assainisseur(sortie, 'mh-hubctl purge')
        ECHECS.extend(socle.ECHECS)
        verifier(res.returncode == 0 and ('rapports de qualité :' in sortie) == erreur,
                 'mh-hubctl purge ' + ('dit l\'erreur' if erreur else 'sans erreur'), sortie[:400])
        return sortie

    def fond(cond, journal):
        """mh-poller lancé à part : sa boucle de l'heure passe tout de suite. Vrai si cond(son journal) l'est en 90 s."""
        with open(journal, 'wb') as f:
            p = subprocess.Popen([str(poller)], env=dict(h.env_hubctl), cwd=racine, stdout=f, stderr=subprocess.STDOUT)
            vu, fin = False, time.monotonic() + 90
            while not vu and p.poll() is None and time.monotonic() < fin:
                time.sleep(0.5)
                vu = cond(Path(journal).read_text(errors='replace'))
            p.terminate()
            rc = p.wait(timeout=60)
        socle.ECHECS.clear()
        socle.sans_rapport_assainisseur(Path(journal).read_text(errors='replace'), 'mh-poller')
        ECHECS.extend(socle.ECHECS)
        verifier(rc == 0, 'mh-poller : arrêt propre', f'code {rc}')
        return vu

    empreinte = lambda: q("SELECT md5(COALESCE(string_agg(mountpoint || day || report || computed_at, ','"  # noqa: E731
                          " ORDER BY mountpoint, day), '')) FROM base_quality_daily")
    try:
        verifier(h.attendre(), 'le hub démarre')
        st, js = requete(h.port, 'POST', '/api/v1/auth/login', {'username': 'admin', 'password': ADMIN})
        admin = js['token'] if js else ''
        jetons = {}
        for role in ('operator', 'owner'):
            st, _ = requete(h.port, 'POST', '/api/v1/users', {'username': 'essai-' + role, 'password': MDP, 'role': role},
                            jeton=admin)
            verifier(st in (200, 201), f'compte essai-{role} créé')
            st, js = requete(h.port, 'POST', '/api/v1/auth/login', {'username': 'essai-' + role, 'password': MDP})
            jetons[role] = js['token'] if js else ''
        for mp in BASES + ('RQNON',):
            st, _ = requete(h.port, 'POST', '/api/v1/bases',
                            {'mountpoint': mp, 'origin': 'local', 'identifier': f'Essai {mp}', 'lat': 47.0, 'lon': 1.0},
                            jeton=admin)
            verifier(st == 200, f'base {mp} créée par l\'API ({st})')
        q("UPDATE bases SET created_at = now() - interval '30 days', state = 'active', ppp_enabled = true,"
          " ref_x = 4350000, ref_y = 76000, ref_z = 4640000")
        q("UPDATE bases SET origin = 'remote', qc_enabled = false WHERE mountpoint = 'RQNON'")
        q("UPDATE bases SET owner_id = (SELECT id FROM users WHERE username = 'essai-owner') WHERE mountpoint = 'RQLAT'")
        semer(q, 'RQBON', 0)
        # Une fenêtre à 1 % puis une à 2/3 parmi cinq autres sans rejet.
        q("UPDATE stream_qc SET frames = v, crc_errors = r FROM (VALUES (10,99,1), (70,1,2)) AS cas(s,v,r)"
          f" WHERE mountpoint = 'RQBON' AND at = {JOUR.format(0)}::timestamptz + s * interval '1 second'")
        # 03:00 à 03:05 à 9 s : la moyenne du jour reste de 430 ms, bien sous le seuil de 2 000 ms.
        semer(q, 'RQLAT', 0, latence='CASE WHEN x.m BETWEEN 180 AND 184 THEN 9000 ELSE 400 END')
        # Rien pendant 2 heures, alerte ouverte ; pour RQPANNE, le caster du hub est en panne au même moment.
        for mp, h0 in (('RQMUET', 14), ('RQPANNE', 18)):
            semer(q, mp, 0, 0, h0 * 60)
            semer(q, mp, 0, h0 * 60 + 120, 1440)
        semer(q, 'RQDEPL', 0, ecart='CASE WHEN m BETWEEN 600 AND 659 THEN 0.12 ELSE 0.01 END')
        semer(q, 'RQSIG', 0, multitrajet='CASE WHEN m BETWEEN 300 AND 359 THEN 0.9 ELSE 0.2 END')
        semer(q, 'RQDEMI', 0, 0, 720)
        t = ', '.join([JOUR.format(0) + "::timestamptz + interval '{} hours'"] * 2)
        alerte = ("INSERT INTO alerts (key, level, source, mountpoint, message, opened_at, resolved_at) VALUES"
                  " ('{}', 'critical', 'essai', {}, 'essai', " + t + ")")
        q(alerte.format('qc:unreachable:RQMUET', "'RQMUET'", 14, 16))
        q(alerte.format('qc:unreachable:RQPANNE', "'RQPANNE'", 18, 20))
        q(alerte.format('caster:down', 'NULL', 18, 20))

        print('== 1. éteints d\'origine, droits')
        purge()
        verifier(q('SELECT count(*) FROM base_quality_daily') == '0', 'éteints d\'origine : aucun rapport écrit')
        st, js = requete(h.port, 'GET', R, jeton=admin)
        verifier(st == 200 and js['enabled'] is False and js['default_enabled'] is False and js['items'] == []
                 and js['day'] is None and js['days'] == [], 'GET : éteints, aucun jour', json.dumps(js))
        verifier(js and js['rules']['latency_ms'] == 2000 and js['rules']['consecutive_min'] == 5
                 and js['rules']['total_min'] == 15, 'GET : règles en vigueur')
        verifier(requete(h.port, 'GET', R)[0] == 401, 'sans compte : 401')
        for role in ('operator', 'owner'):
            verifier(requete(h.port, 'PUT', R, {'enabled': True}, jeton=jetons[role])[0] == 403, f'{role} ne règle pas : 403')
        for corps in ({}, {'enabled': 1}, {'enabled': True, 'x': 1}):
            st, _ = requete(h.port, 'PUT', R, corps, jeton=admin)
            verifier(400 <= st < 500, f'corps refusé {corps} ({st})')
        verifier(q("SELECT count(*) FROM settings WHERE key = 'bases:rapport_qualite'") == '0', 'rien de gardé après un refus')

        print('== 2. allumés : verdicts')
        st, js = requete(h.port, 'PUT', R, {'enabled': True}, jeton=admin)
        verifier(st == 200 and js['enabled'] is True and js['since'] == q("SELECT now()::date"), 'allumés par l\'administrateur')
        st, _ = requete(h.port, 'PUT', R, {'enabled': True}, jeton=admin)
        verifier(st == 200 and q("SELECT count(*) FROM moderation_log WHERE action = 'quality_reports_on'") == '1',
                 'allumage noté une fois au journal')
        purge()
        st, js = requete(h.port, 'GET', R, jeton=admin)
        jour = q('SELECT ' + JOUR.format(0))
        vus = {i['mountpoint']: i['verdict'] for i in js['items']} if js else {}
        verifier(st == 200 and js['day'] == jour and len(js['days']) == 1, 'un seul jour : le dernier jour UTC terminé')
        for mp, v in ATTENDUS.items():
            verifier(vus.get(mp) == v, f'{mp} : {v}', str(vus.get(mp)))
        verifier('RQNON' not in vus and js['not_followed'] == 1, 'base sans contrôle qualité : dite non suivie')
        verifier(js['days'][0] == {'day': jour, 'passed': 1, 'failed': 4, 'unknown': 3}, 'comptes du jour', json.dumps(js['days']))
        verifier([i['verdict'] for i in js['items']] == ['failed'] * 4 + ['unknown'] * 3 + ['passed'], 'les échecs d\'abord')

        def detail(mp, jeton=None, reste=''):
            st, js = requete(h.port, 'GET', f'/api/v1/bases/{mp}/quality-reports{reste}', jeton=jeton or admin)
            return st, js, {c['id']: c for c in js['items'][0]['criteria']} if st == 200 and js['items'] else {}
        _, _, c = detail('RQBON')
        verifier(c['crc']['bad'] == 1 and c['crc']['worst_at'] == 1 and c['crc']['worst'] == 0.6667,
                 'RQBON : pire part de rejets par fenêtre, seuil strict', json.dumps(c['crc']))
        _, _, c = detail('RQLAT')
        verifier(c['latency']['result'] == 'failed' and c['latency']['worst'] == 9000 and c['latency']['worst_at'] == 180
                 and c['latency']['longest'] == 5 and c['latency']['longest_at'] == 180, 'RQLAT : pire minute et heure', json.dumps(c['latency']))
        verifier(all(c[k]['result'] == 'passed' for k in c if k != 'latency'), 'RQLAT : les autres critères sont réussis', json.dumps(c))
        _, _, c = detail('RQMUET')
        verifier(c['stream']['result'] == 'failed' and c['stream']['longest'] == 120 and c['stream']['longest_at'] == 840
                 and c['stream']['measured'] == 1440, 'RQMUET : 120 minutes sans flux, prouvées par l\'alerte', json.dumps(c['stream']))
        verifier(c['latency']['expected'] == 1320 and c['latency']['result'] == 'passed',
                 'RQMUET : la latence n\'est jugée que quand le flux arrive', json.dumps(c['latency']))
        _, _, c = detail('RQPANNE')
        verifier(c['stream']['reason'] == 'partly_measured' and c['stream']['bad'] == 0 and c['stream']['measured'] == 1320,
                 'RQPANNE : la panne du caster n\'est pas mise sur le dos de la base', json.dumps(c['stream']))
        _, _, c = detail('RQDEPL')
        verifier(c['computed_position']['result'] == 'failed' and c['computed_position']['worst_at'] == 10
                 and c['computed_position']['bad'] == 1, 'RQDEPL : déplacée une heure', json.dumps(c['computed_position']))
        _, _, c = detail('RQSIG')
        verifier(c['signal']['result'] == 'failed' and c['signal']['details']['multipath_m'] == {'worst': 0.9, 'worst_at': 5, 'threshold': 0.3},
                 'RQSIG : pire constellation de la pire heure', json.dumps(c['signal']))
        _, _, c = detail('RQDEMI')
        verifier(c['stream']['reason'] == 'partly_measured' and c['stream']['measured'] == 720, 'RQDEMI : dit ce qui manque')

        print('== 3. figés, propriétaire, CSV')
        e = empreinte()
        q("DELETE FROM stream_qc WHERE mountpoint = 'RQBON'")
        purge()
        verifier(empreinte() == e, 'un rapport écrit ne change plus')
        st, js = requete(h.port, 'GET', R, jeton=jetons['owner'])
        verifier(st == 200 and [i['mountpoint'] for i in js['items']] == ['RQLAT'] and js['days'][0]['failed'] == 1
                 and js['days'][0]['passed'] == 0 and js['not_followed'] == 0, 'propriétaire : sa base seulement', json.dumps(js))
        verifier(detail('RQLAT', jetons['owner'])[0] == 200, 'propriétaire : détail de sa base')
        verifier(detail('RQBON', jetons['owner'])[0] in (403, 404), 'propriétaire : pas le détail d\'une autre base')
        verifier(detail('ABSENTE')[0] == 404, 'base inconnue : 404')
        verifier(detail('RQBON', reste='?days=0')[0] == 400 and detail('RQBON', reste='?days=183')[0] == 400, 'days hors bornes : 400')
        verifier(requete(h.port, 'GET', R + '?day=2026-02-30', jeton=admin)[0] == 400, 'date impossible : 400')
        verifier(requete(h.port, 'GET', R + '?day=2020-01-01', jeton=admin)[1]['items'] == [], 'jour sans rapport : liste vide')

        def lire_csv(jeton, reste=''):
            res = subprocess.run(['curl', '-s', '--noproxy', '*', '-H', 'Authorization: Bearer ' + jeton,
                                  f'http://127.0.0.1:{h.port}{R}.csv{reste}'], capture_output=True, timeout=30)
            return list(csv.DictReader(io.StringIO(res.stdout.decode())))
        lignes = {x['mountpoint']: x for x in lire_csv(admin)}
        verifier({k: v['verdict'] for k, v in lignes.items()} == vus and lignes['RQLAT']['latency_worst'] == '9000.0000'
                 and lignes['RQDEMI']['stream_reason'] == 'partly_measured', 'CSV du jour : mêmes verdicts')
        verifier([x['mountpoint'] for x in lire_csv(jetons['owner'])] == ['RQLAT'], 'CSV du propriétaire : sa base')
        verifier(len(lire_csv(jetons['owner'], '?mountpoint=RQBON')) == 0, 'CSV : pas la base d\'un autre')

        print('== 4. avant le résumé horaire')
        q("DELETE FROM base_quality_daily")
        q("DELETE FROM bases WHERE mountpoint NOT IN ('RQBON', 'RQLAT')")
        for d in (2, 3):
            semer(q, 'RQBON', d, latence='CASE WHEN x.m BETWEEN 180 AND 184 THEN 9000 ELSE 400 END' if d == 3 else '400')
        q("UPDATE settings SET value = jsonb_set(value, '{since}', to_jsonb((now()::date - 40)::text)) WHERE key = 'bases:rapport_qualite'")
        # Le rapport couvre la journée UTC par début de fenêtre. La minute finissant
        # à minuit est stockée avec le lendemain et doit encore compter pour la veille.
        purge(SKY_DETAIL_DAYS='1')
        verifier(q("SELECT count(*) > 0 FROM stream_sky WHERE suite ? 'resume_horaire_hub'") == 't',
                 'ciel résumé seul, y compris les premières minutes du lendemain')
        q("CREATE TABLE avant_ciel AS SELECT mountpoint,day,verdict,report FROM base_quality_daily"
          " WHERE mountpoint='RQBON' AND day IN (now()::date-2,now()::date-3)")
        q("DELETE FROM base_quality_daily")
        purge(QC_DETAIL_DAYS='1')
        verifier(q("SELECT count(*) FROM avant_ciel a JOIN base_quality_daily b USING(mountpoint,day)"
                   " WHERE a.verdict=b.verdict AND a.report::jsonb=b.report::jsonb") == '2',
                 'les deux journées UTC gardent exactement leurs critères et leur verdict après résumé du ciel')
        verdicts = lambda: q("SELECT string_agg(verdict, ',' ORDER BY day DESC) FROM base_quality_daily"  # noqa: E731
                             " WHERE mountpoint = 'RQBON'").split(',')
        v = verdicts()
        verifier(q("SELECT count(*) > 0 FROM stream_qc WHERE health_detail ? 'resume_horaire_hub'") == 't', 'le détail est résumé par heure')
        verifier(v[2:4] == ['passed', 'failed'], 'rapports écrits avec le détail, avant le résumé', str(v))
        verifier(len(v) in (6, 7), 'rattrapage : 7 jours en arrière au plus', str(v))
        q("DELETE FROM base_quality_daily")
        purge(QC_DETAIL_DAYS='1')
        v = verdicts()
        verifier(v[2:4] == ['unknown', 'unknown'], 'après le résumé : ne peut pas juger', str(v))
        _, js, _ = detail('RQBON')
        verifier(js['items'][3]['criteria'][0]['reason'] == 'summarised', 'la raison est dite', json.dumps(js['items'][3]['criteria'][0]))

        q("DELETE FROM base_quality_daily")
        verifier(fond(lambda t: 'rapports de qualité : ' in t and 'écrit(s)' in t, racine / 'fond-1.log')
                 and int(q('SELECT count(*) FROM base_quality_daily')) >= 6, 'mh-poller écrit les rapports dès son démarrage')

        print('== 5. éteints de nouveau, conservation, réglage illisible')
        st, js = requete(h.port, 'PUT', R, {'enabled': False}, jeton=admin)
        verifier(st == 200 and js['enabled'] is False and js['since'] is None, 'éteints')
        q("DELETE FROM base_quality_daily WHERE mountpoint = 'RQLAT'")
        q("INSERT INTO base_quality_daily (mountpoint, day, verdict, report) SELECT 'RQLAT', now()::date - d, 'passed',"
          " '{\"criteria\": []}' FROM unnest(ARRAY[182, 183]) d")
        purge()
        verifier(q("SELECT string_agg((now()::date - day)::text, ',') FROM base_quality_daily WHERE mountpoint = 'RQLAT'") == '182',
                 'éteints : aucun nouveau rapport ; 183 jours : effacé, 182 : gardé')
        verifier(len(requete(h.port, 'GET', R, jeton=admin)[1]['days']) >= 6, 'les anciens restent lisibles')
        q("UPDATE settings SET value = '{\"enabled\": \"oui\"}' WHERE key = 'bases:rapport_qualite'")
        q("DELETE FROM base_quality_daily")
        purge()
        verifier(fond(lambda t: 'rapports de qualité : réglage illisible' in t, racine / 'fond-2.log'), 'réglage illisible : signalé par mh-poller')
        verifier(q('SELECT count(*) FROM base_quality_daily') == '0', 'réglage illisible : éteints')
        st, js = requete(h.port, 'GET', R, jeton=admin)
        verifier(js['enabled'] is False and js['setting_unreadable'] is True, 'réglage illisible : dit par l\'API')
        q("DELETE FROM bases")
        verifier(q("SELECT count(*) FROM moderation_log WHERE action = 'quality_reports_off'") == '1', 'extinction au journal')
        defauts(q, h, admin, purge)
        arret_en_cours(q, h, fond, racine)
    finally:
        rc = h.arreter()
    verifier(rc == 0, 'arrêt propre', f'code {rc}')
    socle.ECHECS.clear()
    socle.sans_rapport_assainisseur(h.texte(), 'journal du hub')
    ECHECS.extend(socle.ECHECS)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, help='mh-backoffice (compilé avec les assainisseurs)')
    ap.add_argument('--hubctl', required=True, help='mh-hubctl (compilé avec les assainisseurs)')
    ap.add_argument('--poller', required=True, help='mh-poller (compilé avec les assainisseurs)')
    args = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    os.environ['PGTZ'] = 'UTC'
    racine = Path(tempfile.mkdtemp(prefix='essai-rapport-qualite-'))
    try:
        jouer(Path(args.c).resolve(), Path(args.hubctl).resolve(), Path(args.poller).resolve(), base_url, racine)
    finally:
        if ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_rapport_qualite : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
