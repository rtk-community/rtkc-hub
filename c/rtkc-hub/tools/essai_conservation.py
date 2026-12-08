#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Conservation des données du hub C, à la seconde près (audit de conservation, écarts G1, G2 et
G10 ; décisions D1 et D3 du propriétaire du 08/12/2026 : plafond dur de 182 jours, jamais 183,
réglable à la baisse seulement dans le back-office).

Le hub C (assainisseurs) démarre sur une base vide jetable, sur 127.0.0.1. Pour CHAQUE purge de
`mh-hubctl purge` (même code que la purge horaire de mh-poller), l'essai écrit deux lignes :
l'une 5 secondes plus vieille que la borne (elle doit partir), l'autre 5 secondes plus jeune
(elle doit rester). Les deux lignes de toutes les tables sont écrites d'un seul coup, juste avant
la purge ; l'essai mesure le temps écoulé et le refuse s'il dépasse 4 secondes (au-delà, la ligne
« jeune » pourrait avoir passé la borne et l'essai ne prouverait plus rien).

Bornes attendues, pour RETENTION_DAYS = R et le réglage du back-office P (182 s'il est absent) :

  - séries (stream_qc, error_reports, traffic, telemetry, base_*, stream_sky, host_metrics,
    station_events, service_probe_results) et sessions des clients : min(R, P) ;
  - sessions des sources, alertes résolues, signalements de rover fermés : min(4 × R, P) ;
  - tables à identifiant (login_seen, user_sessions, ip_blocks levés ou échus, decipede_seen,
    pairing_requests closes ou échues, moderation_log, base_journal,
    base_owner_notices, base_update_offers, rover_messages) et alertes non résolues : P.

Passes : R = 30 ; R = 100 (4 × R au-delà du plafond) ; R = 500 (R au-delà du plafond) ;
réglage du back-office à 60 avec R = 100 puis R = 30 ; R = 0 (séries refusées : les tables à
identifiant sont purgées quand même). Puis le réglage lui-même : GET et PUT de
/api/v1/conservation (lecture pour le personnel, réglage pour un administrateur ; 1 à 182,
183 refusé), sans compte ni adresse dans le journal. Enfin la durée gardée des statistiques
(décision du propriétaire du 16/12/2026) : GET et PUT de /api/v1/stats/retention (7 à 182 jours,
403 pour un opérateur, 400 hors bornes, inscrite au journal de modération), puis purges où la
valeur en base remplace RETENTION_DAYS (90 puis 7 jours avec RETENTION_DAYS = 30 : réduire efface
à la purge suivante).

Lancé par « make essai-conservation » sous tools/base_jetable.sh. Rien ne sort de la machine.
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.parse
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
from essai_journaux_d4 import requete, login  # noqa: E402

ADMIN = 'MotDePasseAdminFactice-0001'
MDP = 'MotDePasseFactice-0003'
MARGE = 5          # secondes de part et d'autre de la borne
DELAI_MAX = 4.0    # écriture des lignes → fin de la purge, au plus
PLAFOND = 182
PLANCHER_ALERTES = 30  # alertes non résolues : jamais moins (décision du 10/12/2026)
ECHECS = []

# (nom, table, colonne de date, famille, valeurs imposées, colonnes de date mises à « maintenant »)
# famille : 'serie' → min(R, P) ; 'longue' → min(4R, P) ; 'id' → P ; 'alerte' → max(P, 30).
PURGES = [
    ('stream_qc', 'stream_qc', 'at', 'serie', {}, []),
    ('error_reports', 'error_reports', 'last_at', 'serie', {}, []),
    ('traffic', 'traffic', 'minute', 'serie', {}, []),
    ('telemetry', 'telemetry', 'at', 'serie', {}, []),
    ('base_ppp', 'base_ppp', 'at', 'serie', {}, []),
    ('base_rtk', 'base_rtk', 'at', 'serie', {}, []),
    ('base_hybrid', 'base_hybrid', 'at', 'serie', {}, []),
    ('base_network_history', 'base_network_history', 'at', 'serie', {}, []),
    ('stream_sky', 'stream_sky', 'at', 'serie', {}, []),
    ('host_metrics', 'host_metrics', 'at', 'serie', {}, []),
    ('station_events', 'station_events', 'at', 'serie', {}, []),
    ('service_probe_results', 'service_probe_results', 'at', 'serie', {}, []),
    ('sessions des clients', 'sessions', 'ended_at', 'serie', {'kind': "'client'"}, []),
    ('sessions des sources', 'sessions', 'ended_at', 'longue', {'kind': "'source'"}, []),
    ('alertes résolues', 'alerts', 'resolved_at', 'longue', {'level': "'info'"}, ['opened_at']),
    ('signalements de rover fermés', 'rover_flags', 'closed_at', 'longue', {}, []),
    ('login_seen', 'login_seen', 'last_seen', 'id', {}, []),
    ('user_sessions (dernière visite)', 'user_sessions', 'last_seen', 'id', {}, []),
    ('user_sessions (révoquées)', 'user_sessions', 'revoked_at', 'id', {}, ['last_seen']),
    ('ip_blocks (levés)', 'ip_blocks', 'lifted_at', 'id', {}, []),
    ('ip_blocks (échus)', 'ip_blocks', 'expires_at', 'id', {}, []),
    ('decipede_seen', 'decipede_seen', 'last_seen_at', 'id', {}, []),
    ('corr_age_hourly', 'corr_age_hourly', 'hour', 'id', {}, []),
    ('pairing_requests (closes)', 'pairing_requests', 'updated_at', 'id', {'state': "'refused'"}, ['expires_at']),
    ('pairing_requests (échues)', 'pairing_requests', 'expires_at', 'id', {'state': "'pending'"}, ['updated_at']),
    ('moderation_log', 'moderation_log', 'at', 'id', {}, []),
    ('base_journal', 'base_journal', 'at', 'id', {}, []),
    ('base_owner_notices', 'base_owner_notices', 'at', 'id', {'status': "'sent'"}, []),
    ('base_update_offers', 'base_update_offers', 'proposed_at', 'id', {'state': "'refused'"}, []),
    ('rover_messages', 'rover_messages', 'created_at', 'id', {}, []),
    # Collectes des pages Vigie (src/collecte_base.c) : au plafond, comme les tables à identifiant.
    ('base_activity_15min', 'base_activity_15min', 'slot', 'id', {}, []),
    ('rover_ids_daily', 'rover_ids_daily', 'day', 'id', {}, []),
    ('rtcm_counts', 'rtcm_counts', 'hour', 'id', {}, []),
    ('rtcm_observed', 'rtcm_observed', 'hour', 'id', {}, []),
    ('ssr_deviation', 'ssr_deviation', 'minute', 'id', {}, []),
    ('alertes non résolues', 'alerts', 'opened_at', 'alerte', {'level': "'warning'"}, []),
]

# Valeurs imposées aux lignes parentes (contraintes CHECK).
PARENTS = {'users': {'role': "'operator'"}}


def verifier(cond, quoi):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi)
    if not cond:
        ECHECS.append(quoi)


class Base:
    """Requêtes sur la base de l'essai (psql, script lu sur l'entrée standard)."""

    def __init__(self, base_url, db):
        self.u = urllib.parse.urlsplit(base_url)
        self.db = db
        self.n = 0
        self.schema = {}
        self.parents = {}
        self.permis = {}

    def script(self, sql):
        r = subprocess.run([str(socle.pg_bin() / 'psql'), '-X', '-h', self.u.hostname, '-p', str(self.u.port),
                            '-U', self.u.username, '-d', self.db, '-v', 'ON_ERROR_STOP=1', '-Atq', '-f', '-'],
                           input=sql.encode(), capture_output=True, timeout=120)
        if r.returncode != 0:
            raise RuntimeError('psql : ' + r.stderr.decode(errors='replace'))
        return r.stdout.decode().splitlines()

    def un(self, sql):
        l = self.script(sql)
        return l[0] if l else ''

    def colonnes(self, table):
        """[(colonne, type, obligatoire)] ; obligatoire = non nulle, sans défaut."""
        if table not in self.schema:
            self.schema[table] = [tuple(l.split('|')) for l in self.script(
                "SELECT column_name, udt_name, (is_nullable = 'NO' AND column_default IS NULL"
                " AND is_identity = 'NO' AND is_generated = 'NEVER')::text FROM information_schema.columns"
                f" WHERE table_schema = 'public' AND table_name = '{table}' ORDER BY ordinal_position;")]
        return self.schema[table]

    def cles_etrangeres(self, table):
        return dict((l.split('|')[0], (l.split('|')[1], l.split('|')[2])) for l in self.script(
            "SELECT a.attname, cf.relname, af.attname FROM pg_constraint co"
            " JOIN pg_class c ON c.oid = co.conrelid JOIN pg_class cf ON cf.oid = co.confrelid"
            " JOIN pg_attribute a ON a.attrelid = co.conrelid AND a.attnum = co.conkey[1]"
            " JOIN pg_attribute af ON af.attrelid = co.confrelid AND af.attnum = co.confkey[1]"
            f" WHERE co.contype = 'f' AND c.relname = '{table}' AND array_length(co.conkey, 1) = 1;"))

    def choix(self, table):
        """Première valeur permise par chaque contrainte CHECK « colonne IN (…) » de la table."""
        out = {}
        for l in self.script(
                "SELECT a.attname, pg_get_constraintdef(co.oid) FROM pg_constraint co"
                " JOIN pg_class c ON c.oid = co.conrelid"
                " JOIN pg_attribute a ON a.attrelid = co.conrelid AND a.attnum = co.conkey[1]"
                f" WHERE co.contype = 'c' AND c.relname = '{table}' AND array_length(co.conkey, 1) = 1;"):
            col, d = l.split('|', 1)
            m = re.search(r"'((?:[^']|'')*)'::", d)
            if m and ('ANY' in d or ' IN ' in d):
                out[col] = "'" + m.group(1) + "'"
        return out

    def valeur(self, typ):
        self.n += 1
        n = self.n
        if typ in ('text', 'varchar', 'bpchar', 'citext'):
            return f"'essai-{n}'"
        if typ in ('int2', 'int4', 'int8', 'numeric'):
            return str(n % 30000 + 1)
        if typ in ('float4', 'float8'):
            return '1.5'
        if typ == 'bool':
            return 'false'
        if typ in ('timestamptz', 'timestamp'):
            return 'now()'
        if typ == 'date':
            return 'current_date'
        if typ in ('json', 'jsonb'):
            return "'{}'"
        if typ == 'inet':
            return f"'198.51.100.{n % 250 + 1}'"
        if typ == 'uuid':
            return 'gen_random_uuid()'
        if typ == 'bytea':
            return "'\\x00'::bytea"
        if typ.startswith('_'):
            return "'{}'"
        raise RuntimeError(f'type {typ} sans valeur d\'essai')

    def parent(self, table, col):
        """Clé d'une ligne de `table` créée pour l'essai (une par table parente)."""
        if (table, col) not in self.parents:
            self.parents[(table, col)] = self.un(self.insertion(table, PARENTS.get(table, {}), {})
                                                 + f' RETURNING {col}::text;')
        return self.parents[(table, col)]

    def insertion(self, table, imposees, dates):
        fk = self.cles_etrangeres(table)
        if table not in self.permis:
            self.permis[table] = self.choix(table)
        noms, vals = [], []
        for col, typ, oblig in self.colonnes(table):
            if col in imposees:
                v = imposees[col]
            elif col in self.permis[table] and oblig == 'true':
                v = self.permis[table][col]
            elif col in dates:
                v = dates[col]
            elif col in fk and fk[col][0] != table and (oblig == 'true' or fk[col][0] in ('bases', 'users')):
                v = "'" + self.parent(*fk[col]).replace("'", "''") + "'"
            elif oblig == 'true':
                v = self.valeur(typ)
            else:
                continue
            noms.append(col)
            vals.append(v)
        return f"INSERT INTO {table} ({', '.join(noms)}) VALUES ({', '.join(vals)})"


def attendues(r, p):
    serie = min(r, p) if r >= 1 else None
    longue = min(4 * r, p) if r >= 1 else None
    return {'serie': serie, 'longue': longue, 'id': p, 'alerte': max(p, PLANCHER_ALERTES)}


def passe(b, hubctl, env, titre, r, p, r_env=None):
    """Une purge : deux lignes par purge, puis mh-hubctl purge avec RETENTION_DAYS = r (ou r_env,
    quand la durée gardée des statistiques réglée en base, r, le remplace)."""
    print(f'== {titre} : R en vigueur {r}, réglage du back-office {p} jours')
    bornes = attendues(r, p)
    lignes = []
    sql = []
    for nom, table, col, fam, imposees, maintenant in PURGES:
        for sens, ecart in (('vieille', MARGE), ('jeune', -MARGE)):
            jours = bornes[fam] if bornes[fam] is not None else PLAFOND
            # Borne en secondes (N jours = N × 86 400 s), comme le hub, dont la session est en UTC
            # (db.c, comme sqlx) : « interval 'N days' » se compterait en jours du calendrier du
            # fuseau de la session de psql, une heure de trop ou de moins quand la borne tombe de
            # l'autre côté d'un changement d'heure (base créée sous TZ=Europe/Paris).
            dates = {col: f"clock_timestamp() - make_interval(secs => {jours * 86400 + ecart})"}
            for m in maintenant:
                dates[m] = 'clock_timestamp()'
            sql.append(b.insertion(table, imposees, dates) + ' RETURNING ctid::text;')
            lignes.append((nom, table, fam, sens))
    # Préparer les lignes parentes avant de mesurer le temps.
    for _, table, _, _, imposees, _ in PURGES:
        b.insertion(table, imposees, {})
    t0 = time.monotonic()
    ctids = b.script('BEGIN;\n' + '\n'.join(sql) + '\nCOMMIT;')
    e = dict(env)
    e['RETENTION_DAYS'] = str(r if r_env is None else r_env)
    res = subprocess.run([str(hubctl), 'purge'], env=e, capture_output=True, timeout=120, stdin=subprocess.DEVNULL)
    duree = time.monotonic() - t0
    sortie = (res.stdout + res.stderr).decode(errors='replace').strip()
    print('   mh-hubctl purge :', res.returncode, sortie.replace('\n', ' / ')[:300])
    socle.ECHECS.clear()
    socle.sans_rapport_assainisseur(sortie, 'mh-hubctl purge')
    ECHECS.extend(socle.ECHECS)
    verifier(duree < DELAI_MAX, f'{titre} : lignes écrites et purge finie en {duree:.2f} s (moins de {DELAI_MAX} s)')
    verifier(len(ctids) == len(lignes), f'{titre} : {len(lignes)} lignes écrites')
    if r >= 1:
        verifier(res.returncode == 0, f'{titre} : mh-hubctl purge réussit')
    else:
        verifier(res.returncode != 0, f'{titre} : mh-hubctl purge signale RETENTION_DAYS invalide')
    for (nom, table, fam, sens), ctid in zip(lignes, ctids):
        reste = b.un(f"SELECT count(*) FROM {table} WHERE ctid = '{ctid}'::tid;") == '1'
        if bornes[fam] is None:
            # Séries refusées (RETENTION_DAYS invalide) : rien n'est attendu, comme avant.
            continue
        if sens == 'vieille':
            verifier(not reste, f'{titre} : {nom}, {bornes[fam]} j + {MARGE} s : effacée')
        else:
            verifier(reste, f'{titre} : {nom}, {bornes[fam]} j − {MARGE} s : gardée')


def jamais_purges(b, hubctl, env):
    """Ce qui ne doit jamais partir : blocage actif (ni levé ni échu), même vieux de 3 ans ;
    session ou alerte récente ; demande d'appairage ouverte et non échue."""
    print('== ce qui reste')
    sql = [
        b.insertion('ip_blocks', {}, {'created_at': "now() - interval '1100 days'"}) + ' RETURNING ctid::text;',
        b.insertion('ip_blocks', {}, {'created_at': "now() - interval '1100 days'",
                                       'expires_at': "now() + interval '10 days'"}) + ' RETURNING ctid::text;',
        b.insertion('alerts', {'level': "'warning'"}, {'opened_at': "now() - interval '181 days'"})
        + ' RETURNING ctid::text;',
    ]
    ctids = b.script('\n'.join(sql))
    e = dict(env)
    e['RETENTION_DAYS'] = '30'
    subprocess.run([str(hubctl), 'purge'], env=e, capture_output=True, timeout=120, stdin=subprocess.DEVNULL)
    for quoi, ctid, table in zip(('blocage actif sans échéance, posé il y a 3 ans',
                                  'blocage actif dont l\'échéance n\'est pas passée',
                                  'alerte non résolue ouverte il y a 181 jours'), ctids,
                                 ('ip_blocks', 'ip_blocks', 'alerts')):
        verifier(b.un(f"SELECT count(*) FROM {table} WHERE ctid = '{ctid}'::tid;") == '1', f'gardé : {quoi}')


def reglage(h, b):
    """GET et PUT /api/v1/conservation."""
    print('== réglage du back-office')
    st, js = requete(h.port, 'GET', '/api/v1/conservation')
    verifier(st == 401, f'lecture sans compte refusée ({st})')
    st, js = login(h.port, 'admin', ADMIN, '198.51.100.40')
    admin = js['token'] if st == 200 and js else ''
    verifier(bool(admin), 'connexion de l\'administrateur')
    st, _ = requete(h.port, 'POST', '/api/v1/users', {'username': 'operateur.essai', 'password': MDP,
                                                       'role': 'operator'}, jeton=admin)
    verifier(st == 200, 'compte opérateur créé')
    st, js = login(h.port, 'operateur.essai', MDP, '198.51.100.41')
    oper = js['token'] if st == 200 and js else ''
    st, js = requete(h.port, 'GET', '/api/v1/conservation', jeton=oper)
    verifier(st == 200 and js is not None, f'lecture par le personnel ({st})')
    js = js or {}
    verifier(js.get('days') == PLAFOND and js.get('origin') == 'defaut' and js.get('max_days') == PLAFOND
             and js.get('recommended_days') == PLAFOND and js.get('default_days') == PLAFOND,
             f'sans réglage : 182 jours, plafond 182, recommandé 182 ({js})')
    verifier(js.get('open_alerts_days') == PLAFOND and js.get('open_alerts_floor_days') == PLANCHER_ALERTES,
             f'alertes non résolues : 182 jours, plancher 30 ({js})')
    verifier(js.get('series_days') == 30 and js.get('long_days') == 120 and js.get('identifiers_days') == PLAFOND
             and js.get('startup_retention_days') == 30,
             'durées en vigueur rendues (séries 30, longues 120, identifiants 182)')
    st, _ = requete(h.port, 'PUT', '/api/v1/conservation', {'days': 60}, jeton=oper)
    verifier(st == 403, f'réglage par un opérateur refusé ({st})')
    for mauvais in (183, 0, -1, 1000, '60', 60.5, None):
        st, _ = requete(h.port, 'PUT', '/api/v1/conservation', {'days': mauvais}, jeton=admin)
        verifier(st == 400, f'réglage {mauvais!r} refusé ({st})')
    st, _ = requete(h.port, 'PUT', '/api/v1/conservation', {}, jeton=admin)
    verifier(st == 400, f'réglage sans durée refusé ({st})')
    verifier(b.un("SELECT count(*) FROM settings WHERE key = 'conservation:jours';") == '0',
             'aucun réglage refusé n\'a été gardé')
    st, js = requete(h.port, 'PUT', '/api/v1/conservation', {'days': 182}, jeton=admin)
    verifier(st == 200 and js and js.get('days') == 182 and js.get('origin') == 'reglage', f'182 accepté ({st})')
    st, js = requete(h.port, 'PUT', '/api/v1/conservation', {'days': 1}, jeton=admin)
    verifier(st == 200 and js and js.get('days') == 1 and js.get('series_days') == 1 and js.get('long_days') == 1,
             f'1 accepté, séries et durées longues ramenées à 1 ({st})')
    verifier(js and js.get('identifiers_days') == 1 and js.get('open_alerts_days') == PLANCHER_ALERTES,
             f'réglage 1 : tables à identifiant 1 jour, alertes non résolues 30 jours (plancher) ({js})')
    for jours, alertes in ((29, 30), (30, 30), (31, 31)):
        st, js = requete(h.port, 'PUT', '/api/v1/conservation', {'days': jours}, jeton=admin)
        verifier(st == 200 and js and js.get('identifiers_days') == jours and js.get('open_alerts_days') == alertes,
                 f'réglage {jours} : alertes non résolues {alertes} jours ({st}, {js})')
    st, js = requete(h.port, 'PUT', '/api/v1/conservation', {'days': 60}, jeton=admin)
    verifier(st == 200 and js and js.get('days') == 60 and js.get('series_days') == 30
             and js.get('long_days') == 60 and js.get('identifiers_days') == 60
             and js.get('open_alerts_days') == 60, f'60 accepté ({st}, {js})')
    st, js = requete(h.port, 'GET', '/api/v1/conservation', jeton=oper)
    verifier(st == 200 and js and js.get('days') == 60 and js.get('origin') == 'reglage', 'réglage relu : 60')
    return admin


def reglage_stats(h, b):
    """GET et PUT /api/v1/stats/retention (durée gardée des statistiques)."""
    print('== durée gardée des statistiques')
    st, _ = requete(h.port, 'GET', '/api/v1/stats/retention')
    verifier(st == 401, f'lecture sans compte refusée ({st})')
    st, js = login(h.port, 'admin', ADMIN, '198.51.100.40')
    admin = js['token'] if st == 200 and js else ''
    st, js = login(h.port, 'operateur.essai', MDP, '198.51.100.41')
    oper = js['token'] if st == 200 and js else ''
    st, js = requete(h.port, 'GET', '/api/v1/stats/retention', jeton=oper)
    js = js or {}
    verifier(st == 200 and js.get('days') == 30 and js.get('origin') == 'environnement'
             and js.get('setting_days') is None and js.get('environment_days') == 30
             and js.get('min_days') == 7 and js.get('max_days') == PLAFOND,
             f'sans réglage : RETENTION_DAYS (30), bornes 7 à 182 ({st}, {js})')
    st, _ = requete(h.port, 'PUT', '/api/v1/stats/retention', {'days': 90}, jeton=oper)
    verifier(st == 403, f'réglage par un opérateur refusé ({st})')
    for mauvais in (183, 6, 0, -1, 365, '90', 90.5, None):
        st, js = requete(h.port, 'PUT', '/api/v1/stats/retention', {'days': mauvais}, jeton=admin)
        verifier(st == 400, f'durée des statistiques {mauvais!r} refusée ({st})')
    st, js = requete(h.port, 'PUT', '/api/v1/stats/retention', {'days': 183}, jeton=admin)
    verifier(st == 400 and js and '182' in str(js.get('error', '')), f'183 : refus qui dit 182 ({js})')
    st, _ = requete(h.port, 'PUT', '/api/v1/stats/retention', {'days': 90, 'autre': 1}, jeton=admin)
    verifier(st in (400, 422), f'champ inconnu refusé ({st})')
    verifier(b.un("SELECT count(*) FROM settings WHERE key = 'conservation:series_jours';") == '0',
             'aucune durée refusée n\'a été gardée')
    n0 = int(b.un("SELECT count(*) FROM moderation_log WHERE action = 'stats_retention_settings';"))
    st, js = requete(h.port, 'PUT', '/api/v1/stats/retention', {'days': 182}, jeton=admin)
    verifier(st == 200 and js and js.get('days') == PLAFOND and js.get('origin') == 'reglage'
             and js.get('setting_days') == 182, f'182 accepté ({st}, {js})')
    st, js = requete(h.port, 'PUT', '/api/v1/stats/retention', {'days': 7}, jeton=admin)
    verifier(st == 200 and js and js.get('days') == 7, f'7 accepté ({st}, {js})')
    st, js = requete(h.port, 'PUT', '/api/v1/stats/retention', {'days': 90}, jeton=admin)
    verifier(st == 200 and js and js.get('days') == 90 and js.get('capped') is False, f'90 accepté ({st}, {js})')
    st, js = requete(h.port, 'GET', '/api/v1/conservation', jeton=oper)
    verifier(st == 200 and js and js.get('series_days') == 90 and js.get('long_days') == PLAFOND,
             f'/conservation suit la durée réglée : séries 90, longues 182 ({js})')
    n1 = int(b.un("SELECT count(*) FROM moderation_log WHERE action = 'stats_retention_settings';"))
    verifier(n1 - n0 == 3, f'journal de modération : trois changements inscrits ({n1 - n0})')
    det = b.un("SELECT details::text FROM moderation_log WHERE action = 'stats_retention_settings'"
               " ORDER BY id DESC LIMIT 1;")
    verifier('"days": 90' in det and '"previous_days": 7' in det, f'journal de modération : 7 → 90 ({det})')
    st, js = requete(h.port, 'PUT', '/api/v1/stats/retention', {'days': 90}, jeton=admin)
    n2 = int(b.un("SELECT count(*) FROM moderation_log WHERE action = 'stats_retention_settings';"))
    verifier(st == 200 and n2 == n1, 'même valeur : rien de plus au journal de modération')


def au_dela(binaire, base_url, racine):
    """RETENTION_DAYS au-delà du plafond : avertissement au démarrage, durées ramenées à 182."""
    print('== RETENTION_DAYS = 500 au démarrage du hub')
    h = socle.Hub(binaire, base_url, 'essai_conservation', racine / 'b',
                  {'ADMIN_PASSWORD': ADMIN, 'RETENTION_DAYS': '500'})
    try:
        verifier(h.attendre(), 'le hub démarre avec RETENTION_DAYS=500')
        st, js = login(h.port, 'admin', ADMIN, None)
        admin = js['token'] if st == 200 and js else ''
        st, js = requete(h.port, 'GET', '/api/v1/conservation', jeton=admin)
        js = js or {}
        verifier(st == 200 and js.get('series_days') == PLAFOND and js.get('long_days') == PLAFOND
                 and js.get('startup_retention_days') == 500 and js.get('startup_retention_capped') is True,
                 f'durées ramenées à 182, valeur du démarrage montrée ({js})')
    finally:
        code = h.arreter()
    verifier(code == 0, f'arrêt propre du hub (code {code})')
    verifier('RETENTION_DAYS=500 au-delà du plafond de 182 jours' in h.texte(),
             'journal : avertissement « au-delà du plafond » au démarrage')


def jouer(binaire, hubctl, base_url, racine):
    socle.psql(base_url, 'postgres', 'CREATE DATABASE essai_conservation')
    b = Base(base_url, 'essai_conservation')
    # Sous TZ=Europe/Paris (cible check), la base jetable doit vraiment être à l'heure française,
    # sinon ce passage ne prouverait rien sur les changements d'heure.
    fuseau = os.environ.get('TZ')
    session = b.un('SHOW TimeZone;')
    print(f'fuseau de la base : {session} (TZ={fuseau})')
    if fuseau == 'Europe/Paris':
        verifier(session == 'Europe/Paris', f'base jetable à l\'heure française ({session})')
    h = socle.Hub(binaire, base_url, 'essai_conservation', racine / 'a',
                  {'ADMIN_PASSWORD': ADMIN, 'RETENTION_DAYS': '30', 'HUB_TRUSTED_PROXIES': '127.0.0.1/32'})
    try:
        verifier(h.attendre(), 'le hub démarre')
        env = dict(h.env_hubctl)
        passe(b, hubctl, env, 'R = 30', 30, PLAFOND)
        passe(b, hubctl, env, 'R = 100', 100, PLAFOND)
        passe(b, hubctl, env, 'R = 500', 500, PLAFOND)
        jamais_purges(b, hubctl, env)
        reglage(h, b)
        passe(b, hubctl, env, 'réglage 60, R = 100', 100, 60)
        passe(b, hubctl, env, 'réglage 60, R = 30', 30, 60)
        for p in (10, 1, 30):
            b.script("INSERT INTO settings (key, value) VALUES ('conservation:jours', '{\"jours\": %d}') "
                     "ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value;" % p)
            passe(b, hubctl, env, f'réglage {p}, R = 30', 30, p)
        b.script("DELETE FROM settings WHERE key = 'conservation:jours';")
        passe(b, hubctl, env, 'R = 0', 0, PLAFOND)
        reglage_stats(h, b)
        passe(b, hubctl, env, 'statistiques réglées à 90, RETENTION_DAYS = 30', 90, PLAFOND, r_env=30)
        b.script("UPDATE settings SET value = '{\"jours\": 7}' WHERE key = 'conservation:series_jours';")
        passe(b, hubctl, env, 'statistiques réduites à 7, RETENTION_DAYS = 30', 7, PLAFOND, r_env=30)
        b.script("UPDATE settings SET value = '{\"jours\": 3}' WHERE key = 'conservation:series_jours';")
        passe(b, hubctl, env, 'statistiques illisibles (3), RETENTION_DAYS = 30', 30, PLAFOND, r_env=30)
        b.script("DELETE FROM settings WHERE key = 'conservation:series_jours';")
    finally:
        code = h.arreter()
    verifier(code == 0, f'arrêt propre du hub (code {code})')
    journal = h.texte()
    socle.ECHECS.clear()
    socle.sans_rapport_assainisseur(journal, 'journal')
    ECHECS.extend(socle.ECHECS)
    for m in ('operateur.essai', '198.51.100.40', '198.51.100.41'):
        verifier(m not in journal, f'journal : « {m} » absent')
    verifier('conservation' in journal and '60 jours' in journal, 'journal : changement de réglage noté (sans compte)')
    verifier('statistiques : durée gardée réglée à 90 jours' in journal,
             'journal : durée des statistiques notée (sans compte)')
    verifier('au-delà du plafond' not in journal, 'journal : aucun avertissement de plafond avec RETENTION_DAYS=30')
    b.script("DELETE FROM settings WHERE key = 'conservation:jours';")
    au_dela(binaire, base_url, racine)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, help='mh-backoffice (compilé avec les assainisseurs)')
    ap.add_argument('--hubctl', required=True, help='mh-hubctl (compilé avec les assainisseurs)')
    args = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    racine = Path(tempfile.mkdtemp(prefix='essai-conservation-'))
    try:
        jouer(Path(args.c).resolve(), Path(args.hubctl).resolve(), base_url, racine)
    finally:
        if ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_conservation : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
