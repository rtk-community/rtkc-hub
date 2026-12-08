#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Demande de nouvelle moyenne par la Station (contrat docs/contrat-api/23-demande-moyenne.md),
PROPRE AU HUB C, de bout en bout : le hub C (assainisseurs) sur une base vide jetable, sur
127.0.0.1 seulement, des jetons de station émis par le hub lui-même ; rien ne sort de la machine.
Le levé accepté n'est pas calculé (aucun service gnss-ppp, SURVEY_DOWNLOAD=0) : seule sa création
dans abs_surveys est vérifiée, comme pour POST /api/v1/bases/{mp}/surveys.

1. Station : état lu (aucune demande), contre-épreuves sans rien noter (sans jeton, portée
   absente, autre base, champ inconnu, motif hors liste, commentaire refusé, JSON illisible, corps
   trop gros, base archivée).
2. Demande : 201, en attente, aucun levé lancé, alerte « warning » ouverte, journal de modération.
3. Double demande : la nouvelle remplace l'ancienne (une seule en attente, ancienne alerte close,
   remplacement noté).
4. Équipe : liste des demandes (droits : équipe, propriétaire de la base seulement).
5. Refus : droits (propriétaire, lecteur, compte IA refusés), motif refusé ; dans Chromium
   (scripts/test-hub-vigie-demande-moyenne.cjs) : alerte, lien vers la fiche, refus avec motif lu par
   la Station, demande déjà traitée.
6. Débit : 3 demandes par heure et par base ; la quatrième 429 avec retry_after_s.
7. Acceptation dans Chromium : levé de 24 h lancé dans la même transaction (auteur : l'opérateur), lu par la
   Station ; levé déjà en cours : 409 et la demande reste en attente.
8. Le hub s'arrête proprement, sans rapport des assainisseurs.

Lancé par « make essai-demande-moyenne » sous tools/base_jetable.sh.
"""
import argparse
import os
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
from essai_journaux_d4 import requete, login  # noqa: E402

ADMIN = 'MotDePasseAdminFactice-0001'
MDP = 'MotDePasseFactice-0003'
ECHECS = []
URL = '/api/v1/station/survey-request'


def verifier(cond, quoi):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi)
    if not cond:
        ECHECS.append(quoi)


def jeton_station(h, admin, mp, portees):
    st, js = requete(h.port, 'POST', f'/api/v1/bases/{mp}/station-tokens', {'scopes': portees}, jeton=admin)
    verifier(st == 200 and js and str(js.get('token', '')).startswith('st1.'), f'jeton de station émis pour {mp} ({st})')
    return (js or {}).get('token', '')


def brut(h, methode, chemin, data, jeton):
    """Requête au corps brut (octets) : JSON illisible, corps trop gros."""
    import json
    import re
    import socket
    tete = (f'{methode} {chemin} HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\nAuthorization: Bearer {jeton}\r\n'
            f'Content-Type: application/json\r\nContent-Length: {len(data)}\r\n\r\n').encode()
    with socket.create_connection(('127.0.0.1', h.port), timeout=30) as s:
        s.sendall(tete + data)
        recu = b''
        while True:
            c = s.recv(65536)
            if not c:
                break
            recu += c
    m = re.match(rb'HTTP/1\.[01] (\d{3})', recu)
    try:
        js = json.loads(recu.split(b'\r\n\r\n', 1)[1].decode())
    except (ValueError, IndexError):
        js = None
    return (int(m.group(1)) if m else 0), js


def chromium(h, phase):
    """scripts/test-hub-vigie-demande-moyenne.cjs (Chromium) contre ce hub, compte « operateur »."""
    r = subprocess.run(['node', str(socle.DEPOT / 'scripts' / 'test-hub-vigie-demande-moyenne.cjs'), '--hub',
                        f'http://127.0.0.1:{h.port}', '--utilisateur', 'operateur', '--mdp', MDP, '--base', 'DMA',
                        '--phase', phase], cwd=socle.DEPOT, timeout=300)
    return r.returncode == 0


def jouer(binaire, base_url, racine):
    socle.psql(base_url, 'postgres', 'CREATE DATABASE essai_moyenne')
    q = lambda sql: socle.psql(base_url, 'essai_moyenne', sql)  # noqa: E731
    h = socle.Hub(binaire, base_url, 'essai_moyenne', racine / 'a', {'ADMIN_PASSWORD': ADMIN})
    try:
        verifier(h.attendre(), 'le hub démarre')
        st, js = login(h.port, 'admin', ADMIN, None)
        verifier(st == 200 and js and 'token' in js, 'connexion de « admin »')
        admin = js['token'] if js else ''
        jetons = {}
        for nom, role in (('operateur', 'operator'), ('proprio', 'owner'), ('lecteur', 'viewer')):
            st, _ = requete(h.port, 'POST', '/api/v1/users', {'username': nom, 'password': MDP, 'role': role}, jeton=admin)
            verifier(st == 200, f'compte {nom} créé')
            st, js = login(h.port, nom, MDP, None)
            jetons[nom] = js['token'] if js else ''
        st, js = requete(h.port, 'POST', '/api/v1/agents', {'name': 'essai'}, jeton=admin)
        verifier(st == 200 and js and str(js.get('token', '')).startswith('ai1.'), 'compte IA créé')
        ia = (js or {}).get('token', '')
        op, proprio, lecteur = jetons['operateur'], jetons['proprio'], jetons['lecteur']
        id_proprio = q("SELECT id FROM users WHERE username = 'proprio'")
        q("INSERT INTO bases (mountpoint, origin, state, owner_id, antenna_real, arp_height_m) VALUES"
          f" ('DMA', 'local', 'active', {id_proprio}, 'TRM59800.00     NONE', 1.5),"
          " ('DMB', 'local', 'active', NULL, NULL, NULL), ('DMZ', 'local', 'active', NULL, NULL, NULL)")
        ta = jeton_station(h, admin, 'DMA', ['status:read', 'reference:declare'])
        tr = jeton_station(h, admin, 'DMA', ['status:read'])
        tb = jeton_station(h, admin, 'DMB', ['status:read', 'reference:declare'])
        tz = jeton_station(h, admin, 'DMZ', ['status:read', 'reference:declare'])
        q("UPDATE bases SET state = 'archived' WHERE mountpoint = 'DMZ'")
        demandes = lambda: q("SELECT count(*) FROM base_survey_requests")  # noqa: E731
        leves = lambda: q("SELECT count(*) FROM abs_surveys")  # noqa: E731

        # 1. État lu, contre-épreuves
        st, js = requete(h.port, 'GET', URL, jeton=ta)
        verifier(st == 200 and js and js.get('request', 1) is None and js.get('mountpoint') == 'DMA'
                 and js.get('time_scale') == 'UTC' and 'hub_instance_id' in js, f'Station : aucune demande au départ ({st} {js})')
        bon = {'mountpoint': 'DMA', 'reason': 'antenna_moved', 'comment': 'mât déplacé de 2 m vers le nord'}
        for jeton, corps, attendu, code, quoi in (
                (None, bon, 401, 'token_missing', 'sans jeton'),
                ('st1.abcdefghijkl.' + 'x' * 43, bon, 401, None, 'jeton inconnu'),
                (tr, bon, 403, 'scope_missing', 'portée reference:declare absente'),
                (ta, dict(bon, mountpoint='DMB'), 403, 'payload_identity', 'autre base que celle du jeton'),
                (tb, bon, 403, 'payload_identity', 'Station d\'une autre base qui vise DMA'),
                (ta, dict(bon, hours=1), 422, 'payload_fields', 'champ inconnu'),
                (ta, dict(bon, reason='moved'), 422, 'invalid_reason', 'motif hors de la liste'),
                (ta, {'mountpoint': 'DMA'}, 422, 'invalid_reason', 'motif absent'),
                (ta, dict(bon, comment='a\nb'), 422, 'invalid_comment', 'commentaire sur deux lignes'),
                (ta, dict(bon, comment='x' * 281), 422, 'invalid_comment', 'commentaire trop long'),
                (ta, dict(bon, comment=3), 422, 'invalid_comment', 'commentaire pas une chaîne'),
                (tz, dict(bon, mountpoint='DMZ'), 404, 'base_unknown', 'base archivée')):
            st, js = requete(h.port, 'POST', URL, corps, jeton=jeton)
            verifier(st == attendu and isinstance(js, dict) and (code is None or js.get('code') == code)
                     and 'retryable' in js and 'request_id' in js, f'Station refusée : {quoi} ({st} {js})')
        st, js = brut(h, 'POST', URL, b'{"mountpoint": "DMA", ', ta)
        verifier(st == 400 and js and js.get('code') == 'invalid_json', f'Station refusée : JSON illisible ({st} {js})')
        st, js = brut(h, 'POST', URL, b'{"mountpoint":"DMA","reason":"other","comment":"' + b'x' * 17000 + b'"}', ta)
        verifier(st == 413 and js and js.get('code') == 'payload_too_large', f'Station refusée : corps trop gros ({st} {js})')
        verifier(demandes() == '0' and leves() == '0', 'refus : aucune demande notée, aucun levé')

        # 2. Demande
        st, js = requete(h.port, 'POST', URL, bon, jeton=ta)
        r1 = (js or {}).get('request') or {}
        verifier(st == 201 and r1.get('state') == 'pending' and r1.get('reason') == 'antenna_moved'
                 and r1.get('comment') == bon['comment'] and r1.get('decided_at_utc') is None
                 and r1.get('refusal_reason') is None and r1.get('survey_id') is None
                 and str(r1.get('requested_at_utc', '')).endswith('Z') and js.get('replaced') is None
                 and js.get('mountpoint') == 'DMA' and 'decided_by' not in r1 and 'token_id' not in r1,
                 f'demande faite par la Station (201, en attente) ({st} {js})')
        id1 = r1.get('id', 0)
        verifier(leves() == '0', 'demande : aucun levé lancé sans l\'opérateur')
        verifier(q(f"SELECT count(*) FROM alerts WHERE key = 'survey-request:{id1}' AND mountpoint = 'DMA'"
                   " AND level = 'warning' AND resolved_at IS NULL AND message LIKE '%antenne déplacée%'") == '1',
                 'alerte « warning » ouverte pour l\'équipe')
        verifier(q("SELECT count(*) FROM moderation_log WHERE action = 'survey_request_created' AND target = 'DMA'"
                   f" AND actor IS NULL AND (details->>'request')::bigint = {id1} AND details->>'reason' = 'antenna_moved'") == '1',
                 'demande notée au journal de modération')
        st, js = requete(h.port, 'GET', URL, jeton=tr)
        verifier(st == 200 and ((js or {}).get('request') or {}).get('id') == id1, 'Station : demande relue (portée status:read)')
        st, js = requete(h.port, 'GET', URL, jeton=tb)
        verifier(st == 200 and (js or {}).get('request', 1) is None, 'Station d\'une autre base : ne voit pas la demande de DMA')

        # 3. Double demande
        st, js = requete(h.port, 'POST', URL, {'mountpoint': 'DMA', 'reason': 'antenna_replaced'}, jeton=ta)
        r2 = (js or {}).get('request') or {}
        id2 = r2.get('id', 0)
        verifier(st == 201 and r2.get('state') == 'pending' and r2.get('comment') is None and js.get('replaced') == id1,
                 f'double demande : la nouvelle remplace l\'ancienne ({st} {js})')
        verifier(q("SELECT count(*) FROM base_survey_requests WHERE mountpoint = 'DMA' AND state = 'pending'") == '1'
                 and q(f"SELECT state FROM base_survey_requests WHERE id = {id1}") == 'replaced', 'une seule demande en attente')
        verifier(q(f"SELECT count(*) FROM alerts WHERE key = 'survey-request:{id1}' AND resolved_at IS NOT NULL") == '1'
                 and q(f"SELECT count(*) FROM alerts WHERE key = 'survey-request:{id2}' AND resolved_at IS NULL") == '1',
                 'ancienne alerte close, nouvelle ouverte')
        verifier(q("SELECT count(*) FROM moderation_log WHERE action = 'survey_request_replaced'"
                   f" AND (details->>'request')::bigint = {id1} AND (details->>'replaced_by')::bigint = {id2}") == '1',
                 'remplacement noté au journal de modération')

        # 4. Équipe : liste
        st, js = requete(h.port, 'GET', '/api/v1/bases/DMA/survey-requests', jeton=op)
        l = (js or {}).get('requests') or []
        verifier(st == 200 and [x.get('id') for x in l] == [id2, id1] and l[0].get('state') == 'pending'
                 and l[1].get('state') == 'replaced' and l[0].get('mountpoint') == 'DMA' and l[0].get('token_id'),
                 f'équipe : demandes de la base, la plus récente d\'abord ({st})')
        st, js = requete(h.port, 'GET', '/api/v1/bases/DMA/survey-requests', jeton=proprio)
        verifier(st == 200 and len((js or {}).get('requests') or []) == 2, f'propriétaire : demandes de sa base ({st})')
        for jeton, chemin, attendu, quoi in ((None, 'DMA', 401, 'sans compte'), (lecteur, 'DMA', 403, 'lecteur'),
                                             (ia, 'DMA', 403, 'compte IA'), (proprio, 'DMB', 403, 'propriétaire d\'une autre base'),
                                             (op, 'NULLE', 404, 'base inconnue')):
            st, _ = requete(h.port, 'GET', f'/api/v1/bases/{chemin}/survey-requests', jeton=jeton)
            verifier(st == attendu, f'liste refusée : {quoi} ({st})')

        # 5. Refus
        for jeton, attendu, quoi in ((None, 401, 'sans compte'), (proprio, 403, 'propriétaire'), (lecteur, 403, 'lecteur'),
                                     (ia, 403, 'compte IA')):
            for action in ('accept', 'refuse'):
                st, _ = requete(h.port, 'POST', f'/api/v1/survey-requests/{id2}/{action}', {}, jeton=jeton)
                verifier(st == attendu, f'{action} refusé : {quoi} ({st})')
        st, _ = requete(h.port, 'POST', f'/api/v1/survey-requests/{id2}/refuse', {'reason': 'x' * 501}, jeton=op)
        verifier(st == 400, f'refus : motif trop long refusé ({st})')
        st, _ = requete(h.port, 'POST', f'/api/v1/survey-requests/{id2}/refuse', {'reason': 'a\rb'}, jeton=op)
        verifier(st == 400, f'refus : motif avec retour chariot refusé ({st})')
        st, _ = requete(h.port, 'POST', f'/api/v1/survey-requests/{id2}/refuse', {'motif': 'x'}, jeton=op)
        verifier(st == 400, f'refus : champ inconnu refusé ({st})')
        st, _ = requete(h.port, 'POST', '/api/v1/survey-requests/999999/refuse', {}, jeton=op)
        verifier(st == 404, f'refus : demande inconnue ({st})')
        verifier(q(f"SELECT state FROM base_survey_requests WHERE id = {id2}") == 'pending', 'refus refusés : toujours en attente')
        # Refus dans la page (Chromium) : alerte, lien vers la fiche, fenêtre de refus avec motif.
        motif = 'Travaux sur le toit : attendre la repose définitive.'
        verifier(chromium(h, 'refuser'), 'Chromium : refus par l\'opérateur depuis l\'alerte et la fiche de la base')
        st, js = requete(h.port, 'GET', URL, jeton=ta)
        r = (js or {}).get('request') or {}
        verifier(st == 200 and r.get('id') == id2 and r.get('state') == 'refused' and r.get('refusal_reason') == motif
                 and str(r.get('decided_at_utc', '')).endswith('Z') and 'decided_by' not in r,
                 f'Station : refus et motif lus, sans le nom de l\'opérateur ({st} {js})')
        verifier(leves() == '0', 'refus : aucun levé lancé')
        verifier(q(f"SELECT count(*) FROM alerts WHERE key = 'survey-request:{id2}' AND resolved_at IS NOT NULL") == '1',
                 'refus : alerte close')
        verifier(q("SELECT count(*) FROM moderation_log WHERE action = 'survey_request_refused' AND target = 'DMA'"
                   f" AND actor = (SELECT id FROM users WHERE username = 'operateur') AND (details->>'request')::bigint = {id2}") == '1',
                 'refus noté au journal de modération (auteur : l\'opérateur)')
        for action in ('refuse', 'accept'):
            st, _ = requete(h.port, 'POST', f'/api/v1/survey-requests/{id2}/{action}', {}, jeton=op)
            verifier(st == 409, f'{action} : demande déjà traitée ({st})')
        st, _ = requete(h.port, 'POST', f'/api/v1/survey-requests/{id1}/accept', {}, jeton=op)
        verifier(st == 409, f'accepter une demande remplacée : 409 ({st})')
        verifier(leves() == '0', 'toujours aucun levé')

        # 6. Débit
        st, js = requete(h.port, 'POST', URL, {'mountpoint': 'DMA', 'reason': 'receiver_replaced'}, jeton=ta)
        id3 = ((js or {}).get('request') or {}).get('id', 0)
        verifier(st == 201 and (js or {}).get('replaced') is None, f'troisième demande de l\'heure acceptée ({st})')
        st, js = requete(h.port, 'POST', URL, {'mountpoint': 'DMA', 'reason': 'other'}, jeton=ta)
        verifier(st == 429 and js and js.get('code') == 'rate_limited' and isinstance(js.get('retry_after_s'), int)
                 and 3000 < js['retry_after_s'] <= 3600, f'quatrième demande de l\'heure : 429 rate_limited ({st} {js})')
        verifier(q("SELECT count(*) FROM base_survey_requests WHERE mountpoint = 'DMA'") == '3'
                 and q(f"SELECT state FROM base_survey_requests WHERE id = {id3}") == 'pending',
                 'débit : rien noté, la demande en attente reste')
        st, js = requete(h.port, 'POST', URL, {'mountpoint': 'DMB', 'reason': 'other'}, jeton=tb)
        idb = ((js or {}).get('request') or {}).get('id', 0)
        verifier(st == 201, f'débit compté par base : DMB peut demander ({st})')

        # 7. Acceptation
        verifier(chromium(h, 'accepter'), 'Chromium : acceptation par l\'opérateur sur la fiche de la base')
        st, js = requete(h.port, 'GET', '/api/v1/bases/DMA/survey-requests', jeton=op)
        r = ((js or {}).get('requests') or [{}])[0]
        sid = r.get('survey_id')
        verifier(st == 200 and r.get('id') == id3 and r.get('state') == 'accepted' and isinstance(sid, int)
                 and r.get('decided_by') == 'operateur', f'acceptation par l\'opérateur : levé lancé ({st} {r})')
        verifier(q(f"SELECT mountpoint || '|' || created_by || '|' || status || '|' || antenna || '|' || arp_height_m"
                   f" || '|' || (abs(extract(epoch FROM ends_at - now()) - 86400) < 120) FROM abs_surveys WHERE id = {sid or 0}")
                 == 'DMA|operateur|recording|TRM59800.00 NONE|1.5|true',
                 'levé de 24 h de DMA créé comme par POST /bases/{mp}/surveys (auteur, antenne, hauteur, fin)')
        verifier(leves() == '1', 'un seul levé lancé')
        st, js = requete(h.port, 'GET', URL, jeton=ta)
        r = (js or {}).get('request') or {}
        verifier(st == 200 and r.get('state') == 'accepted' and r.get('survey_id') == sid and r.get('refusal_reason') is None,
                 f'Station : acceptation lue ({st} {js})')
        verifier(q(f"SELECT count(*) FROM alerts WHERE key = 'survey-request:{id3}' AND resolved_at IS NOT NULL") == '1'
                 and q("SELECT count(*) FROM moderation_log WHERE action = 'survey_request_accepted'"
                       f" AND (details->>'survey_id')::bigint = {sid or 0}") == '1',
                 'acceptation : alerte close, notée au journal de modération')
        st, js = requete(h.port, 'GET', '/api/v1/bases/DMA/surveys', jeton=op)
        verifier(st == 200 and [x.get('id') for x in (js or {}).get('surveys') or []][:1] == [sid],
                 f'le levé apparaît dans la liste ordinaire des levés ({st})')
        # Levé déjà en cours : l'heure écoulée, nouvelle demande ; l'acceptation est refusée.
        q("UPDATE base_survey_requests SET requested_at = requested_at - interval '2 hours' WHERE mountpoint = 'DMA'")
        st, js = requete(h.port, 'POST', URL, {'mountpoint': 'DMA', 'reason': 'other', 'comment': 'contrôle'}, jeton=ta)
        id4 = ((js or {}).get('request') or {}).get('id', 0)
        verifier(st == 201, f'une heure plus tard : nouvelle demande permise ({st})')
        st, js = requete(h.port, 'POST', f'/api/v1/survey-requests/{id4}/accept', {}, jeton=admin)
        verifier(st == 409 and js and 'déjà en cours' in str(js.get('error', js.get('message', ''))), f'levé déjà en cours : 409 ({st} {js})')
        verifier(q(f"SELECT state FROM base_survey_requests WHERE id = {id4}") == 'pending' and leves() == '1',
                 'levé déjà en cours : la demande reste en attente, aucun levé de plus')
        st, js = requete(h.port, 'POST', f'/api/v1/survey-requests/{idb}/accept', {}, jeton=admin)
        verifier(st == 200 and leves() == '2' and q("SELECT count(*) FROM abs_surveys WHERE mountpoint = 'DMB'") == '1',
                 f'DMB : acceptation par un administrateur, levé de DMB lancé ({st})')
        st, js = requete(h.port, 'GET', '/api/v1/bases/DMA/events?limit=100', jeton=admin)
        types = {str(e.get('type')) for e in (js or {}).get('events') or []}
        verifier(st == 200 and {'survey_request_created', 'survey_request_refused', 'survey_request_accepted'} <= types,
                 f'évènements de la base : demandes, refus, acceptation ({st} {sorted(types)})')
    finally:
        code = h.arreter()
    verifier(code == 0, f'le hub s\'arrête proprement (code {code})')
    socle.sans_rapport_assainisseur(h.texte(), 'journal du hub')


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n', 1)[0])
    ap.add_argument('--c', required=True, help='mh-backoffice (assainisseurs)')
    a = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    with tempfile.TemporaryDirectory(prefix='essai-moyenne-') as d:
        jouer(Path(a.c).resolve(), base_url, Path(d))
    echecs = ECHECS + socle.ECHECS
    print(f'essai de la demande de nouvelle moyenne : {"OK" if not echecs else str(len(echecs)) + " échec(s)"}')
    return 1 if echecs else 0


if __name__ == '__main__':
    sys.exit(main())
