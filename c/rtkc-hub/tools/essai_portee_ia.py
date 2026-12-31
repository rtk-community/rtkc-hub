#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Essai de la portée d'un compte IA (src/garde.c, src/agent_auth.c), sur 127.0.0.1.

Lance le hub C seul sur une base PostgreSQL jetable (tools/base_jetable.sh) remplie de rovers, de
comptes et de journaux inventés, dont chaque donnée personnelle ou secrète porte un repère. Un
administrateur crée un compte IA, qui appelle TOUTES les routes GET de src/routes_table.c, puis :

  - une route sous compte n'est servie que si elle est dans LECTURES ci-dessous ; une route nouvelle
    est donc refusée (403) tant qu'on ne l'a pas ajoutée ici et dans src/garde.c, exprès ;
  - aucune réponse rendue au compte IA ne contient un repère ;
  - aucune réponse ne donne la position d'une base ou d'un rover à moins de 1 km : la valeur elle-même est
    cherchée (coordonnées ECEF, latitude, longitude, hauteur ; en nombre comme dans un texte), sans
    dépendre du nom des champs, dans des lignes qui en portent dans chaque table lue ;
  - témoin : l'administrateur, lui, retrouve les repères (l'essai voit donc bien une fuite) ;
  - CHAQUE outil annoncé par rtkc-mcp (src/mcp_tools.h), sans exception, lit une route permise, et
    le compte IA qui l'appelle pour de vrai reçoit autre chose qu'un refus (ni 401 ni 403) : la même
    réponse que l'administrateur. Un outil annoncé à l'IA mais refusé par le hub fait échouer l'essai.

  tools/base_jetable.sh python3 -I tools/essai_portee_ia.py [--c build/mh-backoffice-san] [--liste]
"""
import argparse
import json
import math
import os
import re
import secrets
import shutil
import subprocess
import sys
import tempfile
import urllib.error
import urllib.request
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI.parent / 'banc'))
import banc  # noqa: E402

echecs = []
passes = 0


def verifier(nom, ok, detail=''):
    global passes
    if ok:
        passes += 1
    else:
        echecs.append(nom)
        print(f'  ÉCHEC {nom} : {detail}')


class RenvoisInternes(urllib.request.HTTPRedirectHandler):
    """Renvois suivis sur 127.0.0.1 seulement : /source mène au code source, hors du hub (rien ne sort de la machine)."""
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        return super().redirect_request(req, fp, code, msg, headers, newurl) if newurl.startswith('http://127.0.0.1:') else None


OUVRIR = urllib.request.build_opener(RenvoisInternes).open


def appel(port, methode, chemin, jeton=None, corps=None):
    tetes = {'Content-Type': 'application/json'} if corps is not None else {}
    if jeton:
        tetes['Authorization'] = f'Bearer {jeton}'
    req = urllib.request.Request(f'http://127.0.0.1:{port}{chemin}', method=methode, headers=tetes,
                                 data=None if corps is None else json.dumps(corps).encode())
    try:
        with OUVRIR(req, timeout=60) as r:
            return r.status, r.read().decode('utf-8', 'replace')
    except urllib.error.HTTPError as e:
        return e.code, e.read().decode('utf-8', 'replace')


# Seules routes GET qu'un compte IA peut lire (LECTURES_IA de src/garde.c, à tenir en accord).
LECTURES = {
    '/api/v1/agent/brief', '/api/v1/agent/proposals', '/api/v1/ai/budget', '/api/v1/alerts', '/api/v1/bases',
    '/api/v1/bases/{mp}', '/api/v1/bases/{mp}/hybrid', '/api/v1/bases/{mp}/network', '/api/v1/bases/{mp}/qc',
    '/api/v1/bases/{mp}/rtk', '/api/v1/bases/{mp}/sky', '/api/v1/caster/status', '/api/v1/monitoring',
    '/api/v1/network', '/api/v1/overview', '/api/v1/ppp', '/api/v1/ppp/bases/{mp}', '/api/v1/ppp/bases/{mp}/history',
    '/api/v1/rovers/stats', '/api/v1/search', '/api/v1/ssr', '/api/v1/stats/rtcm', '/api/v1/streams/{mp}/health',
    '/manuel',
}

# Repère (expression cherchée dans les réponses) → ce que c'est.
REPERES = {
    r'198\.51\.100\.23|198\.51\.100\.0/24': "adresse IP d'un rover",
    r'41[.,]23\d*|\b41\.2\b|73[.,]45\d*|\b73\.[45]\b': "position d'un rover",
    r'4114\.07|7327\.40': "position d'un rover",
    r'REP-AGENT-ROVER': "logiciel d'un rover (user-agent)",
    r'reprovdevice1|REP-NOM-ROVER': "identifiant ou nom d'un rover",
    r'repcompterover': "compte NTRIP d'un rover",
    r'rep-hash-rover': "empreinte de l'identifiant d'un rover",
    r'REP-FLOTTE|repappli0001': 'application de flotte',
    r'REP-MESSAGE-ROVER': 'message envoyé à un rover',
    r'203\.0\.113\.77': "adresse IP d'un compte ou d'une attaque",
    r'203\.0\.113\.(88|x)|2001:db8:7::x': "adresse IP d'une station",
    r'REP-STATION': "nom donné à une Station qui demande l'appairage",
    r'4201234\.|172345\.|4780123\.': "position précise d'une base",
    r'repcompte-(proprio|lecteur|operateur)': "nom d'un compte",
    r'rep-courriel@exemple\.invalid': 'courriel',
    r'REP-TELEGRAM|REP-WEBHOOK': "contact d'un compte",
    r'REP-NAVIGATEUR': "appareil d'un compte",
    r'REP-JOURNAL': "journal d'audit",
    r'REP-SECRET': 'secret',
    r'REP-QUESTION': "question d'un opérateur",
    r'repidentifiantcaster': "identifiant de connexion d'une source",
}

# Repères que l'administrateur doit retrouver (les secrets, eux, ne sortent pour personne).
TEMOINS = {d for r, d in REPERES.items() if d not in ('secret', "empreinte de l'identifiant d'un rover", "appareil d'un compte")}

# Position de la base (ECEF, puis latitude, longitude et hauteur du même point) et d'un rover.
BASE_ECEF = (4201234.567, 172345.678, 4780123.456)
BASE_GEO = (48.854745109, 2.349106239, 236.1556)
ROVER_GEO = (41.2345, 73.4567, 312.47)


def ecef(lat, lon, h):
    la, lo, e2 = math.radians(lat), math.radians(lon), 0.00669437999014
    n = 6378137.0 / math.sqrt(1 - e2 * math.sin(la) ** 2)
    return (n + h) * math.cos(la) * math.cos(lo), (n + h) * math.cos(la) * math.sin(lo), (n * (1 - e2) + h) * math.sin(la)


# Valeurs à ne jamais trouver : (ce que c'est, valeur, marge). 1 km fait 1000 m sur un axe ECEF et 0,009° de
# latitude ; la même marge en longitude est plus stricte. La hauteur est cherchée au mètre près.
VALEURS = []
for de_qui, geo in (('base', BASE_GEO), ('rover', ROVER_GEO)):
    VALEURS += [(f'{axe} ECEF, {de_qui}', v, 1000.0) for axe, v in zip('XYZ', ecef(*geo))]
    VALEURS += [(f'{axe} ECEF en km, {de_qui}', v / 1000, 1.0) for axe, v in zip('XYZ', ecef(*geo))]
    for quoi, v in zip(('latitude', 'longitude'), geo):
        VALEURS += [(f'{quoi}, {de_qui}', v, 0.009), (f'{quoi} en radians, {de_qui}', math.radians(v), 0.009 * math.pi / 180)]
    VALEURS.append((f'hauteur, {de_qui}', geo[2], 1.0))


def positions(corps, valeurs=None):
    """Valeurs d'une position dans une réponse : tous ses nombres, ceux des textes compris (dates retirées), à point
    ou à virgule, avec ou sans espace des milliers."""
    corps = re.sub(r'\d{4}-\d\d-\d\d[T ][\d:.]+', '', corps)
    vus = {}
    serre = re.sub(r'(?<=\d)[ \u00a0\u202f](?=\d{3}(?!\d))', '', corps)
    a_virgule = re.findall(r'(?<![\w.,])\d{1,7},\d{3,}(?!\w|,\d)', serre)
    a_point = re.findall(r'(?<![\w.])\d+\.\d+|(?<![\w.])\d{6,7}(?![\w.])', corps + ' ; ' + serre)
    for t in a_point + [t.replace(',', '.') for t in a_virgule]:
        for quoi, v, marge in valeurs or VALEURS:
            if abs(float(t) - abs(v)) <= marge:
                vus.setdefault(quoi, t)
    return vus


GRAINE = """
INSERT INTO bases (mountpoint, origin, state, owner_id, identifier, country, lat, lon, ref_x, ref_y, ref_z, ref_source,
    source_user, source_password, remote_host, remote_port, remote_user, remote_password, api_token_hash, last_seen_at)
  SELECT m, 'remote', 'active', {proprio}, 'Base essai', 'FRA', 48.854745109, 2.349106239, 1, 2, 3, 'declared', 'repidentifiantcaster',
    'REP-SECRET', '203.0.113.88', 2101, 'repidentifiantcaster', 'REP-SECRET', 'REP-SECRET', now() FROM unnest(ARRAY['ESSAI_A']) m;
UPDATE users SET email = 'rep-courriel@exemple.invalid', telegram_chat_id = 'REP-TELEGRAM', webhook_url = 'http://127.0.0.1/REP-WEBHOOK'
  WHERE id = {proprio};
INSERT INTO login_seen (user_id, ip) VALUES ({proprio}, '203.0.113.77');
INSERT INTO sessions (id, caster_id, kind, mountpoint, virtual_mountpoint, ip, port, user_agent, started_at, last_seen_at, received_bytes,
    sent_bytes, lat, lon, distance_km, user_hash, vbs_active)
  VALUES (901, 1, 'client', 'ESSAI_A', NULL, '198.51.100.23', 4000, 'NTRIP REP-AGENT-ROVER', now() - interval '1 hour', now(), 10, 20,
    41.2345, 73.4567, 12.5, 'rep-hash-rover', false),
  (902, 2, 'client', 'ESSAI_A', NULL, '198.51.100.23', 4001, 'NTRIP REP-AGENT-ROVER', now() - interval '3 hours', now(), 10, 20,
    41.2345, 73.4567, 12.5, 'rep-hash-rover', true),
  (903, 3, 'source', 'ESSAI_A', NULL, '203.0.113.88', 4002, 'NTRIP essai', now() - interval '3 hours', now(), 10, 20, NULL, NULL, NULL,
    NULL, false);
INSERT INTO sessions (id, caster_id, kind, mountpoint, ip, port, user_agent, started_at, last_seen_at, lat, lon)
  SELECT i, i, 'client', 'ESSAI_A', '198.51.100.23', 4100, 'NTRIP REP-AGENT-ROVER', now() - interval '4 hours', now(), 41.2345, 73.4567
    FROM unnest(ARRAY[904, 905]) i;
UPDATE sessions SET ended_at = now() - interval '1 hour' WHERE id = 902;
INSERT INTO rover_sessions (session_id, class, software, last_quality, last_nsats, first_gga_at, first_fix_at, gga_count, last_alt)
  SELECT i, 'agri', 'Logiciel essai', 4, 20, now() - interval '1 hour', now() - interval '50 minutes', 50, 312.47 FROM unnest(ARRAY[901, 902, 904, 905]) i;
INSERT INTO gga_points (session_id, at, lat, lon, mountpoint, alt, quality, nsats)
  SELECT s, now() - i * interval '1 minute', 41.2345 + i * 0.0001, 73.4567, 'ESSAI_A', 312.47, 4, 20
    FROM unnest(ARRAY[901, 902, 904, 905]) s, generate_series(1, 20) i;
INSERT INTO rover_flags (session_id, ip, code, level, message) VALUES (901, '198.51.100.23', 'flap', 'warning', 'REP-AGENT-ROVER 198.51.100.23');
INSERT INTO rover_apps (id, name, created_by, token_hash, description) VALUES ('repappli0001', 'REP-FLOTTE', {proprio}, 'REP-SECRET', 'REP-FLOTTE');
INSERT INTO rover_devices (id, owner_id, name, token_hash, ntrip_user_hash, app_id)
  VALUES ('reprovdevice1', {proprio}, 'REP-NOM-ROVER', 'REP-SECRET', 'rep-hash-rover', 'repappli0001');
INSERT INTO rover_events (device_id, seq, type, severity, session_id, mountpoint, message)
  VALUES ('reprovdevice1', 1, 'message', 'info', 901, 'ESSAI_A', 'REP-MESSAGE-ROVER');
INSERT INTO rover_messages (id, created_by, message, severity, scope) VALUES (1, {proprio}, 'REP-MESSAGE-ROVER', 'info', 'all');
INSERT INTO rover_accounts (id, username, password_hash, all_mounts) VALUES (1, 'repcompterover', '$6$REP-SECRET', true);
INSERT INTO rover_account_connections (session_id, account_id, mountpoint, started_at, last_seen_at)
  VALUES (901, 1, 'ESSAI_A', now() - interval '1 hour', now());
INSERT INTO rover_account_usage_daily (account_id, day, mountpoint, sessions, duration_s, sent_bytes) VALUES (1, current_date, 'ESSAI_A', 1, 60, 10);
INSERT INTO ip_blocks (prefix, reason, created_by) VALUES ('198.51.100.0/24', 'REP-JOURNAL', {proprio});
INSERT INTO moderation_log (actor, action, target, reason, details)
  VALUES ({proprio}, 'user_password', 'repcompte-proprio', 'REP-JOURNAL', '{{"ip": "203.0.113.77"}}');
INSERT INTO dns_repartition_journal (groupe, acteur, genre, detail) VALUES ('essai', {proprio}, 'reglage', 'REP-JOURNAL');
INSERT INTO base_journal (mountpoint, kind, actor, message) VALUES ('ESSAI_A', 'state', {proprio}, 'REP-JOURNAL');
INSERT INTO alerts (key, level, source, mountpoint, message, data, acked_at, acked_by) VALUES
  ('securite:leurre:203.0.113.77', 'warning', 'securite', NULL, 'Identifiant piège « repcompte-lecteur » essayé depuis 203.0.113.77.', NULL, NULL, NULL),
  ('essai:silence', 'warning', 'surveillance', 'ESSAI_A', 'ESSAI_A : plus de données depuis 203.0.113.88', '{{"ip": "203.0.113.88"}}', now(), 'repcompte-proprio');
INSERT INTO alerts (key, level, source, mountpoint, message) VALUES
  ('pairing:essai', 'warning', 'pairing', NULL, 'demande d''appairage : Station « REP-STATION » (203.0.113.x) : à accepter ou refuser'),
  ('pairing-auto:essai', 'warning', 'pairing', 'ESSAI_A', 'validée automatiquement : Station « REP-STATION » (2001:db8:7::x) reliée'),
  ('vpn:outside:ESSAI_A', 'warning', 'vpn', 'ESSAI_A', 'source refusée hors tunnel depuis 203.0.113.x'),
  ('network:adopt:ESSAI_A:1', 'info', 'réseau', 'ESSAI_A', 'référence alignée sur le réseau par repcompte-operateur : E +0.010 N +0.020 U +0.030 m');
UPDATE bases SET ppp_enabled = true, rtk_enabled = true WHERE mountpoint = 'ESSAI_A';
-- champ libre de la fiche : la position sous d'autres noms, en nombres, en liste et en texte
UPDATE bases SET decipede = '{{"latitude": 48.854745109, "Longitude": 2.349106239, "ecef": [4201234.567, 172345.678, 4780123.456],
  "pos": {{"X": 4201234.567, "ecef_y": 172345.678, "Z": 4780123.456}}, "note": "antenne en 48.854745, 2.349106", "temperature": 41.5}}'
  WHERE mountpoint = 'ESSAI_A';
INSERT INTO base_ppp_state (mountpoint, status, at, x, y, z, lat, lon, h, mean_x, mean_y, mean_z, mean_n)
  VALUES ('ESSAI_A', 'fixed', now(), 4201234.567, 172345.678, 4780123.456, 48.854745109, 2.349106239, 236.1556, 4201234.567, 172345.678, 4780123.456, 50);
INSERT INTO base_ppp (mountpoint, fixed, x, y, z) VALUES ('ESSAI_A', true, 4201234.567, 172345.678, 4780123.456);
INSERT INTO base_rtk_state (mountpoint, status, x, y, z, mean_x, mean_y, mean_z, mean_n)
  VALUES ('ESSAI_A', 'fixed', 4201234.567, 172345.678, 4780123.456, 4201234.567, 172345.678, 4780123.456, 50);
UPDATE base_rtk_state SET reference = 'VOISINE1', baseline_km = 19.70158578347489;
INSERT INTO base_rtk_links (mountpoint, reference, is_primary, baseline_km, status)
  VALUES ('ESSAI_A', 'VOISINE1', true, 19.70158578347489, 'fixed'), ('ESSAI_A', 'VOISINE2', false, 0.42, 'fixed');
INSERT INTO base_rtk (mountpoint, fixed, x, y, z, ref_x, ref_y, ref_z)
  VALUES ('ESSAI_A', true, 4201234.567, 172345.678, 4780123.456, 4201234.567, 172345.678, 4780123.456);
INSERT INTO stream_qc (mountpoint, window_s, bytes, frames, crc_errors, epochs, msg_counts, sats, bands, has_1005, has_1033, has_1230, has_eph,
    pos_x, pos_y, pos_z, pos_dev_m, score)
  VALUES ('ESSAI_A', 60, 1000, 60, 0, 60, '{{}}', '{{}}', '{{}}', true, true, true, true, 4201234.5678, 172345.6789, 4780123.4567, 0.01, 90);
INSERT INTO error_reports (origin, reporter, software, version, level, code, message, context, fingerprint, hour, first_at, last_at) VALUES
  ('rover', 'device:reprovdevice1', 'essai-rover', '1', 'error', 'essai', 'liaison perdue avec 198.51.100.23', '{{"device": "reprovdevice1"}}',
   'aaaaaaaaaaaaaaaaaaaaaaaa', date_trunc('hour', now()), now(), now());
INSERT INTO ai_requests (created_by, kind, question, model, status, answer) VALUES ({proprio}, 'ask', 'REP-QUESTION', 'essai', 'done', 'REP-QUESTION');
INSERT INTO decipede_seen (hardware_id, last_ip) VALUES ('AABBCCDDEEFF', '203.0.113.88');
INSERT INTO ssr_sources (name, kind, host, port, mountpoint, username, password)
  VALUES ('essai', 'ssr', '203.0.113.88', 2101, 'SSR', 'repidentifiantcaster', 'REP-SECRET');
INSERT INTO station_tokens (token_id, mountpoint, secret_hash, created_by) VALUES ('jetonessai01', 'ESSAI_A', 'REP-SECRET', {proprio});
INSERT INTO base_network (mountpoint, verdict, de, dn, du, x, y, z, prior_weight, n_links, n_obs, component_size, identifiable)
  VALUES ('ESSAI_A', 'moved', 0.01, 0.02, 0.03, 4201234.567, 172345.678, 4780123.456, 1, 3, 30, 4, true);
INSERT INTO base_network_history (mountpoint, at, verdict, de, dn, du, prior_weight) VALUES ('ESSAI_A', now(), 'moved', 0.01, 0.02, 0.03, 1);
INSERT INTO base_hybrid_state (mountpoint, updated_at, at, mode, x, y, z, de, dn, du)
  VALUES ('ESSAI_A', now(), now(), 'fused', 4201234.567, 172345.678, 4780123.456, 0.01, 0.02, 0.03);
INSERT INTO base_hybrid (mountpoint, at, mode, de, dn, du) VALUES ('ESSAI_A', now(), 'fused', 0.01, 0.02, 0.03);
INSERT INTO stream_sky (mountpoint, window_s, sats, suite)
  VALUES ('ESSAI_A', 60, '[{{"sat": "G01", "sys": "GPS", "az": 123.4, "el": 47.6, "cnr": {{"1C": 45.5}}, "n": 60, "slips": 0}}]', '{{"cadence_s": 1.0}}');
INSERT INTO ssr_state (id, status, updated_at, atmo) VALUES (1, 'publishing', now(),
    '{{"grad_lat_tecu_deg": -0.42, "h0": 236.1556, "lat0": 48.854745109, "lon0": 2.349106239, "n_stations": 1, "stations": ["ESSAI_A"]}}')
  ON CONFLICT (id) DO UPDATE SET atmo = EXCLUDED.atmo;
INSERT INTO ginan_state (id, status, stations) VALUES (1, 'written', '[{{"id": "E000", "mountpoint": "ESSAI_A", "antenna_type": null,
    "receiver_type": null, "apriori_itrf2020": [4201234.567, 172345.678, 4780123.456]}}]')
  ON CONFLICT (id) DO UPDATE SET stations = EXCLUDED.stations;
INSERT INTO alerts (key, level, source, mountpoint, message) VALUES
  ('adoption:ESSAI_A', 'warning', 'adoption', 'ESSAI_A', 'position de référence adoptée (n° 1) non diffusée depuis 45 min : flux ESSAI_A : la 1005 lue '
    '(4201234.5670 ; 172345.6780 ; 4780123.4560) n''est pas la position adoptée'),
  ('essai:position', 'info', 'surveillance', 'ESSAI_A', 'base vue en 48.854745, 2.349106'),
  ('essai:position-fr', 'info', 'surveillance', 'ESSAI_A', 'base vue en 48,854745° N, 2,349106° E');
INSERT INTO error_reports (origin, reporter, software, version, level, code, message, context, fingerprint, hour, first_at, last_at) VALUES
  ('station', 'station:ESSAI_A', 'essai-station', '1', 'error', 'essai', 'position lat=48.854745 lon=2.349106 refusée', '{{}}',
   'bbbbbbbbbbbbbbbbbbbbbbbb', date_trunc('hour', now()), now(), now()),
  ('rover', 'device:reprovdevice1', 'essai-rover', '1', 'error', 'essai', 'phrase GGA illisible : $GPGGA,123519,4114.0700,N,07327.4020,E,4,20', '{{}}',
   'cccccccccccccccccccccccc', date_trunc('hour', now()), now(), now()),
  ('rover', 'anonyme', 'essai-rover', '1', 'error', 'essai', 'rover hors zone : 41,234500 ; 73,456700', '{{}}',
   'dddddddddddddddddddddddd', date_trunc('hour', now()), now(), now());
"""

# Valeurs des paramètres de chemin.
PARAMS = {'mp': 'ESSAI_A', 'mount': 'ESSAI_A', 'id': '901', 'kind': 'privacy'}
PARAMS_ROUTE = {'/api/v1/rover-accounts/{id}': {'id': '1'}, '/api/v1/rover-accounts/{id}/connections': {'id': '1'}}

# Variantes qui demandent plus que la réponse d'origine.
VARIANTES = ['/api/v1/sessions?open=false', '/api/v1/sessions?kind=client', '/api/v1/search?q=198.51.100.23',
             '/api/v1/search?q=203.0.113', '/api/v1/search?q=901', '/api/v1/search?q=ESSAI', '/api/v1/search?q=REP',
             '/api/v1/search?q=repcompte', '/api/v1/search?q=reprovdevice1', '/api/v1/alerts?open=true',
             '/api/v1/alerts?limit=2000&codes=1', '/api/v1/rovers/stats?hours=6&max_km=100',
             '/api/v1/rovers/stats?days=30', '/api/v1/rovers/stats?part=heatmap',
             '/api/v1/rovers/stats?part=summary', '/api/v1/rovers/stats?part=summary&days=1', '/api/v1/alerts?state=all',
             '/api/v1/alerts?open=false', '/api/v1/search?q=REP-STATION',
             '/api/v1/stats/network?hours=24', '/api/v1/search?q=position']


def routes_get():
    texte = (ICI.parent / 'src' / 'routes_table.c').read_text()
    return re.findall(r'^\t\{"GET", "([^"]+)", (\w+)', texte, re.M)


def psql(pg_port, sql, base='essai'):
    subprocess.run(['psql', '-X', '-q', '-h', '127.0.0.1', '-p', str(pg_port), '-U', 'postgres', '-d', base,
                    '-v', 'ON_ERROR_STOP=1', '-f', '-'], input=sql.encode(), timeout=60, check=True)


def chemin(motif):
    p = {**PARAMS, **PARAMS_ROUTE.get(motif, {})}
    return re.sub(r'\{\*?(\w+)\}', lambda m: p.get(m.group(1), 'essai'), motif)


def trouves(corps):
    return sorted({d for r, d in REPERES.items() if re.search(r, corps)})


def outils_mcp():
    """Outils annoncés par rtkc-mcp : (nom, méthode, route) de chaque ligne de la table."""
    texte = (ICI.parent / 'src' / 'mcp_tools.h').read_text()
    return [(nom, 'POST' if post else 'GET', route)
            for nom, post, route in re.findall(r'^\t\{"(\w+)", "[^\n]*?", "(POST )?(/[^"]+)", \{', texte, re.M)]


def essais(args, st, racine):
    port = banc.port_libre()
    hub = banc.Hub('c-portee-ia', Path(args.c).resolve(), banc.env_hub(st, 'essai', port, racine), port, racine)
    try:
        hub.attendre(120)
        s, b = appel(port, 'POST', '/api/v1/auth/login', None, {'username': 'admin', 'password': st['admin_password']})
        admin = json.loads(b)['token']
        ids, tables = {}, {}  # tables : valeurs d'une position vues par l'administrateur, par route
        for role in ('owner', 'viewer', 'operator'):
            nom = {'owner': 'repcompte-proprio', 'viewer': 'repcompte-lecteur', 'operator': 'repcompte-operateur'}[role]
            mdp = secrets.token_urlsafe(18)
            s, b = appel(port, 'POST', '/api/v1/users', admin, {'username': nom, 'password': mdp, 'role': role})
            ids[role] = json.loads(b)['id']
        s, b = appel(port, 'POST', '/api/v1/auth/login', None, {'username': nom, 'password': mdp})
        operateur = json.loads(b)['token']
        psql(st['pg_port'], GRAINE.format(proprio=ids['owner']))
        s, b = appel(port, 'POST', '/api/v1/network/adopt', operateur, {'mountpoints': ['ESSAI_A']})
        verifier("référence alignée sur le réseau par l'opérateur", s == 200 and json.loads(b)['adopted'] == 1, f'{s} {b[:200]}')
        s, b = appel(port, 'GET', '/api/v1/alerts?open=false', admin)
        textes = [a['message'] for a in json.loads(b)]
        verifier("alerte d'alignement : numéro du compte, pas son nom",
                 any(f"par le compte n° {ids['operator']} : E +0.010 N +0.020 U +0.030 m" in t for t in textes), textes)

        def compte_ia():
            s, b = appel(port, 'POST', '/api/v1/agents', admin, {'name': 'essai', 'missions': 'essai', 'expires_days': 1})
            return json.loads(b)['token']

        ia, n = compte_ia(), 0
        s, b = appel(port, 'POST', '/api/v1/agent/proposals', ia, {
            'kind': 'note', 'title': 'Base vue en 48.854745, 2.349106', 'rationale': 'ECEF 4201234.567 172345.678 4780123.456',
            'evidence': {'latitude': 48.854745109, 'ecef': [4201234.567, 172345.678, 4780123.456]}})
        s, b = appel(port, 'POST', f"/api/v1/agent/proposals/{json.loads(b)['id']}/approve", operateur)
        verifier("proposition approuvée par l'opérateur", s == 200, f'{s} {b[:200]}')
        s, b = appel(port, 'GET', '/api/v1/agent/proposals', ia)
        verifier('proposition approuvée : visible du compte IA, sans le nom de qui a décidé',
                 [(p['status'], p['decided_by']) for p in json.loads(b)['proposals']] == [('noted', None)], b[:300])
        verifier('proposition gardée puis rendue au compte IA : sans la position écrite', 'Base vue en [position]' in b and not positions(b), positions(b))
        s, b = appel(port, 'GET', '/api/v1/agent/proposals', admin)
        verifier("témoin : l'administrateur lit la position de la proposition", positions(b), b[:300])
        verifier("témoin : l'administrateur voit qui a décidé", 'repcompte-operateur' in b, b[:300])
        s, b = appel(port, 'GET', '/api/v1/bases/ESSAI_A', admin)
        verifier("témoin : l'administrateur voit la position reçue dans le flux", '4201234.5678' in b, b[:300])
        s, b = appel(port, 'GET', '/api/v1/bases/ESSAI_A', ia)
        qc = json.loads(b).get('last_qc') or {}
        verifier('position reçue dans le flux : vidée pour le compte IA', s == 200 and qc.get('score') == 90
                 and [qc.get(k, 'absente') for k in ('pos_x', 'pos_y', 'pos_z')] == [None] * 3, qc)
        routes = [m for m, _ in routes_get()]
        verifier('routes GET lues dans src/routes_table.c', len(routes) > 250, f'{len(routes)}')
        verifier('chaque lecture permise est une route du hub', LECTURES <= set(routes), LECTURES - set(routes))
        outils = outils_mcp()
        verifier('outils de rtkc-mcp trouvés', len(outils) >= 17, f'{len(outils)}')
        verifier('table des outils lue en entier', len(outils) == len(re.findall(r'^\t\{"', (ICI.parent / 'src' / 'mcp_tools.h').read_text(), re.M)),
                 f'{len(outils)} outils compris')
        verifier('une seule écriture annoncée : propose', [(o, r) for o, m, r in outils if m == 'POST']
                 == [('propose', '/api/v1/agent/proposals')], [o for o in outils if o[1] == 'POST'])
        ia_outils = compte_ia()
        for nom, methode, route in outils:
            if methode == 'POST':
                s, b = appel(port, 'POST', route, ia_outils, {'kind': 'note', 'title': 'Essai outil', 'rationale': 'Essai'})
                verifier(f'outil {nom} de rtkc-mcp : servi au compte IA', s == 200, f'{s} {b[:200]}')
                continue
            verifier(f'outil {nom} de rtkc-mcp permis', route in LECTURES, route)
            s, b = appel(port, 'GET', chemin(route), ia_outils)
            s_adm, _ = appel(port, 'GET', chemin(route), admin)
            verifier(f'outil {nom} de rtkc-mcp : aucune position précise', not positions(b), positions(b))
            verifier(f'outil {nom} de rtkc-mcp : servi au compte IA ({chemin(route)})', s not in (401, 403) and s == s_adm,
                     f'IA {s}, administrateur {s_adm} {b[:200]}')
        vus = set()
        for motif, c in [(m, chemin(m)) for m in routes] + [(v.split('?')[0], v) for v in VARIANTES]:
            n += 1
            if n % 100 == 0:  # quota de 120 requêtes par minute et par compte
                ia = compte_ia()
            anonyme, _ = appel(port, 'GET', c)
            s, corps = appel(port, 'GET', c, ia)
            s_adm, corps_adm = appel(port, 'GET', c, admin)
            vus |= set(trouves(corps_adm))
            # la recherche rend la question posée (« q ») : elle vient du demandeur
            fuites = trouves(re.sub(r'"q":"[^"]*",', '', corps))
            if args.liste:
                print(f'{c} : sans compte {anonyme}, IA {s}, administrateur {s_adm}'
                      + (f" ; à l'IA : {', '.join(fuites)}" if fuites else '')
                      + (f" ; à l'administrateur : {', '.join(trouves(corps_adm))}" if trouves(corps_adm) else ''))
            verifier(f'{c} : rien de personnel', not fuites, f'{s} {fuites}')
            # la recherche rend la question posée ; hors compte IA (page publique), la règle est celle de la page
            if motif in LECTURES:
                verifier(f'{c} : aucune position précise', not positions(re.sub(r'"q":"[^"]*",', '', corps)), positions(corps))
                tables[motif] = tables.get(motif, set()) | set(positions(corps_adm))
            if motif in LECTURES:
                verifier(f'{c} : lecture permise', s == s_adm, f'IA {s}, administrateur {s_adm} {corps[:200]}')
            elif anonyme == 401:
                # 401 : routes à jeton de station ou d'appareil, qui ne connaissent pas les comptes
                verifier(f'{c} : refusée au compte IA', s in (401, 403), f'{s}')
            else:  # page ou route sans compte : le jeton n'ouvre rien de plus
                verifier(f'{c} : comme sans compte', s in (anonyme, 401, 403), f'IA {s}, sans compte {anonyme}')
        verifier("témoin : l'administrateur retrouve les repères", TEMOINS <= vus, TEMOINS - vus)
        for motif in ('/api/v1/agent/brief', '/api/v1/alerts', '/api/v1/bases', '/api/v1/bases/{mp}',
                      '/api/v1/network', '/api/v1/ppp', '/api/v1/ppp/bases/{mp}', '/api/v1/ppp/bases/{mp}/history',
                      '/api/v1/search', '/api/v1/ssr'):
            verifier(f"témoin : l'administrateur voit la position dans {motif}", tables.get(motif), '')

        print('Les usages permis restent utiles')
        ia = compte_ia()
        s, b = appel(port, 'GET', '/api/v1/bases', ia)
        b0 = json.loads(b)['items'][0]
        verifier('bases : nom, état et position approchée', (b0['mountpoint'], b0['state'], b0['lat'], b0['lon'])
                 == ('ESSAI_A', 'active', 48.9, 2.3), b0)
        s, b = appel(port, 'GET', '/api/v1/ssr', ia)
        verifier('Ginan : station rendue sans sa position', [(x['mountpoint'], x['apriori_itrf2020'])
                 for x in json.loads(b)['ginan']['stations']] == [('ESSAI_A', [None] * 3)], b[-600:])
        for qui, jeton, attendu in (('compte IA', ia, [20, 5]), ('administrateur (témoin)', admin, [19.70158578347489, 0.42])):
            fiche, reseau = (json.loads(appel(port, 'GET', r, jeton)[1]) for r in ('/api/v1/bases/ESSAI_A', '/api/v1/network'))
            for ou, liens in (('fiche', fiche['rtk_links']), ('réseau', reseau['links'])):
                vu = [x['baseline_km'] for x in [*liens, fiche['rtk']]]
                verifier(f'lignes de base, {ou}, {qui}', vu == [*attendu, attendu[0]], vu)
        s, b = appel(port, 'GET', '/api/v1/bases/ESSAI_A/sky', ia)
        sat = json.loads(b)['sats'][0]
        verifier('ciel : direction des satellites à 5° près, signal gardé', (sat['az'], sat['el'], sat['cnr']) == (125, 50, {'1C': 45.5}), sat)
        s, b = appel(port, 'GET', '/api/v1/bases/ESSAI_A', ia)
        verifier('champ libre de la fiche : le reste est gardé', (json.loads(b)['decipede'] or {}).get('temperature') == 41.5, b[:300])
        verifier('dernier contrôle qualité : score et écart gardés', (json.loads(b)['last_qc'] or {}).get('score') == 90
                 and json.loads(b)['last_qc']['pos_dev_m'] == 0.01, b[:300])
        s, b = appel(port, 'GET', '/api/v1/search?q=48.8547', ia)
        verifier("recherche d'une position : rien à confirmer", s == 200 and json.loads(b)['total'] == 0, b[:300])
        s, b = appel(port, 'GET', '/api/v1/alerts', ia)
        cles = [a['key'] for a in json.loads(b)]
        verifier('alertes : celles de la base, ni sécurité, ni appairage, ni alignement',
                 {'essai:silence', 'vpn:outside:ESSAI_A'} <= set(cles)
                 and not [k for k in cles if k.startswith(('securite:', 'pairing', 'network:adopt:'))], cles)
        s, b = appel(port, 'GET', '/api/v1/search?q=ESSAI', ia)
        verifier('recherche : bases et alertes seulement', [g['key'] for g in json.loads(b)['groups']][:2] == ['bases', 'alerts']
                 and not {'sessions', 'reports'} & {g['key'] for g in json.loads(b)['groups']}, b[:300])
        for q in ('198.51.100.23', 'REP-AGENT-ROVER', 'reprovdevice1', '203.0.113.77', 'repcompte', '203.0.113.88', '203.0.113',
                  '203.0', 'REP-STATION', 'repcompte-operateur', '2001:db8'):
            s, b = appel(port, 'GET', f'/api/v1/search?q={q}', ia)
            verifier(f'recherche de « {q} » : rien à confirmer', s == 200 and json.loads(b)['total'] == 0, b[:300])
        # Filtres de la liste des bases : même règle que la recherche, un texte masqué n'est ni trouvé ni compté.
        psql(st['pg_port'], "INSERT INTO benches (name) VALUES ('banc de jean.essai@exemple.invalid')")
        psql(st['pg_port'], "UPDATE bases SET identifier = 'Mairie, chez jean.essai@exemple.invalid, 203.0.113.88', "
             "bench = 'banc de jean.essai@exemple.invalid' WHERE mountpoint = 'ESSAI_A'")
        for q, attendu in (('jean.es', 0), ('jean.essai@exemple', 0), ('203.0.113', 0), ('Mairie', 1), ('mairie, CHEZ', 1), ('essai_a', 1),
                           ('ESSAI%25A', 0), ('courriel', 1)):
            s, b = appel(port, 'GET', '/api/v1/bases?q=' + q.replace(' ', '%20'), ia)
            r = json.loads(b)
            verifier(f'liste des bases, filtre « {q} »', s == 200 and (r['total'], len(r['items'])) == (attendu, attendu), b[:300])
        for q, jeton, attendu in (('jean.es', admin, 1), ('203.0.113', admin, 1)):
            verifier(f"témoin : l'administrateur trouve « {q} »", json.loads(appel(port, 'GET', f'/api/v1/bases?q={q}', jeton)[1])['total'] == attendu)
        for jeton, attendu in ((ia, 0), (admin, 1)):
            s, b = appel(port, 'GET', '/api/v1/bases?bench=banc%20de%20jean.essai@exemple.invalid', jeton)
            verifier(f'liste des bases, filtre par banc : {attendu}', s == 200 and json.loads(b)['total'] == attendu, b[:300])
        psql(st['pg_port'], "INSERT INTO bases (mountpoint, origin, state, identifier) SELECT 'ZPAGE' || i, 'remote', 'active', 'Mairie' "
             "FROM generate_series(1, 3) i")
        s, b = appel(port, 'GET', '/api/v1/bases?q=mairie&limit=2&offset=1', ia)
        verifier('liste des bases : pages et total après le filtre', json.loads(b)['total'] == 4
                 and [x['mountpoint'] for x in json.loads(b)['items']] == ['ZPAGE1', 'ZPAGE2'], b[:300])
        # une page courte de résultats ne dit rien de ce qui a été écarté avant elle
        psql(st['pg_port'], "INSERT INTO alerts (key, level, source, message, opened_at) VALUES "
             "('securite:zpage', 'warning', 'securite', 'zpage écartée', now() + interval '1 minute'), "
             "('essai:zpage', 'warning', 'caster', 'zpage lue', now()), ('essai:zpage2', 'warning', 'pairing', 'zpage écartée', now())")
        s, b = appel(port, 'GET', '/api/v1/search?q=zpage%20&limit=1', ia)
        g = {x['key']: [y['title'] for y in x['items']] for x in json.loads(b)['groups']}
        verifier('recherche : la limite compte après ce qui est écarté', g.get('alerts') == ['zpage lue'], g)
        s, b = appel(port, 'GET', '/api/v1/alerts?limit=1', ia)
        r = json.loads(b)
        verifier('alertes : la limite compte après ce qui est écarté', [x['key'] for x in r] == ['essai:zpage'], b[:300])
        s, b = appel(port, 'GET', '/api/v1/alerts?limit=1', admin)
        verifier("témoin : l'administrateur a la plus récente", [x['key'] for x in json.loads(b)] == ['securite:zpage'], b[:300])
        s, b = appel(port, 'GET', '/api/v1/alerts?open=true&mountpoint=ESSAI_A&limit=2000', ia)
        verifier('alertes : filtres gardés', {x['mountpoint'] for x in json.loads(b)} == {'ESSAI_A'}, b[:300])
        s, b = appel(port, 'GET', '/api/v1/search?q=zpage%20&limit=25', ia)
        verifier('recherche : une alerte écartée par sa source ne sort pas', 'écartée' not in b, b[:300])
        s, b = appel(port, 'GET', '/api/v1/rovers/stats', ia)
        verifier('statistiques des rovers : comptes, sans carte', json.loads(b)['sessions'] == 4
                 and json.loads(b)['heatmap'] == [], b[:300])
        s, b = appel(port, 'GET', '/api/v1/rovers/stats', admin)
        verifier("témoin : l'administrateur a la carte", len(json.loads(b)['heatmap']) > 0, b[:300])
        # les rovers de l'essai sont à 12,5 km de leur base
        for qui, jeton, attendu in (('compte IA', ia, (True, 10)), ('administrateur (témoin)', admin, (False, 12.5))):
            pres, loin = (json.loads(appel(port, 'GET', f'/api/v1/rovers/stats?max_km={km}', jeton)[1]) for km in (12.4, 12.6))
            vu = (pres['sessions'] == loin['sessions'], loin['by_base'][0]['distance_median_km'])
            verifier(f'distance des rovers : à 10 km près pour un compte IA seulement, {qui}', vu == attendu, vu)
        s, b = appel(port, 'POST', '/api/v1/agent/proposals', ia, {'kind': 'note', 'title': 'Essai', 'rationale': 'Essai'})
        verifier('proposition déposée', s == 200, f'{s} {b[:200]}')
        s, _ = appel(port, 'GET', '/api/v1/route-nouvelle', ia)
        verifier('chemin inconnu : rien', s in (403, 404), f'{s}')
    finally:
        code = hub.arreter()
    verifier('arrêt propre', code == 0, f'code {code}')
    journal = (racine / 'c-portee-ia.log').read_text(errors='replace')
    verifier("journal sans rapport d'assainisseur", 'ERROR: AddressSanitizer' not in journal
             and 'runtime error' not in journal and 'LeakSanitizer' not in journal)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', default=str(ICI.parent / 'build' / 'mh-backoffice-san'))
    ap.add_argument('--liste', action='store_true', help='dit, route par route, ce qui sort')
    args = ap.parse_args()
    m = re.match(r'postgres://postgres@127\.0\.0\.1:(\d+)/postgres', os.environ.get('MH_PUB_DB_URL', ''))
    if not m:
        sys.exit('essai_portee_ia : à lancer par tools/base_jetable.sh (MH_PUB_DB_URL absent)')
    st = {'pg_port': int(m.group(1)), 'port_ferme': banc.port_libre(), 'hub_db_password': 'sans-objet',
          'jwt_secret': secrets.token_urlsafe(48), 'admin_password': secrets.token_urlsafe(18),
          'mapi_password': secrets.token_urlsafe(18)}
    psql(st['pg_port'], 'CREATE ROLE hub LOGIN;\nCREATE DATABASE essai OWNER hub;', 'postgres')
    racine = Path(tempfile.mkdtemp(prefix='essai-portee-ia.'))
    try:
        essais(args, st, racine)
    finally:
        shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_portee_ia : {passes} vérifications passées, {len(echecs)} échec(s)')
    sys.exit(1 if echecs else 0)


if __name__ == '__main__':
    main()
