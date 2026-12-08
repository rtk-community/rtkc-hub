#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Retrait d'un message aux rovers (src/routes_rover_messages.c, propre au hub C), de bout en bout.

Le hub C (assainisseurs) démarre sur une base vide jetable, sur 127.0.0.1, avec trois appareils de
rover écrits à la main (le troisième révoqué). On vérifie :

  1. éteint par défaut : rien n'est noté, la réponse de POST /api/v1/rover-messages est celle du
     hub Rust (mêmes champs), un retrait est refusé (409) ;
  2. droits : lecture du réglage pour le personnel, réglage pour un administrateur, historique et
     retrait pour un opérateur ; corps inconnu ou mal typé refusé ;
  3. allumé (journal de modération) : chaque message est noté avec ses destinataires et le numéro
     de leur événement ; la réponse du POST ne change pas ;
  4. retrait : un événement `operator_message` (data.withdrawn = true, extrait du message) va aux
     seuls appareils dont c'était encore le dernier message de l'opérateur ; second retrait : 409 ;
     message inconnu : 404 ; identifiant illisible : 400 ;
  5. purge au plafond de conservation (mh-hubctl purge) : 182 jours + 5 s effacé, 182 jours − 5 s
     gardé ; puis réglage du back-office à 60 jours ;
  6. éteindre efface tout (messages et destinataires), et plus rien n'est noté ;
  7. journal du hub sans rapport d'assainisseur ni nom de compte.

  tools/base_jetable.sh python3 -I tools/essai_retrait_messages.py --c build/mh-backoffice-san \
      --hubctl build/mh-hubctl-san

Code de sortie : 0 si tout passe. Rien ne sort de la machine ; les mots de passe sont factices.
"""
import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
from essai_journaux_d4 import requete  # noqa: E402

ADMIN = 'MotDePasseAdminFactice-0001'
MDP = 'MotDePasseFactice-0003'
ECHECS = []
R = '/api/v1/rover-messages'


def verifier(cond, quoi, detail=''):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi + (f' : {detail}' if detail and not cond else ''))
    if not cond:
        ECHECS.append(quoi)


def jouer(binaire, hubctl, base_url, racine):
    socle.psql(base_url, 'postgres', 'CREATE DATABASE essai_rmsg')
    q = lambda sql: socle.psql(base_url, 'essai_rmsg', sql)  # noqa: E731
    h = socle.Hub(binaire, base_url, 'essai_rmsg', racine / 'hub', {'ADMIN_PASSWORD': ADMIN})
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
        q("INSERT INTO rover_devices (id, name, token_hash, ntrip_user_hash) VALUES"
          " ('dev1', 'engin 1', 'x', 'h1'), ('dev2', 'engin 2', 'x', 'h2'), ('dev3', 'engin 3', 'x', 'h3');"
          " UPDATE rover_devices SET revoked_at = now() WHERE id = 'dev3';"
          " INSERT INTO sessions (caster_id, kind, mountpoint, started_at, last_seen_at)"
          "  VALUES (9001, 'client', 'ALPHA', now(), now());"
          " INSERT INTO rover_watch (device_id, session_id, served) SELECT 'dev1', id, 'ALPHA' FROM sessions"
          "  WHERE caster_id = 9001;")

        print('== 1. éteint par défaut')
        st, js = requete(h.port, 'GET', R + '/settings', jeton=lect)
        verifier(st == 200 and js == {'enabled': False, 'origin': 'defaut', 'default_enabled': False,
                                      'retention_days': 182, 'setting_unreadable': False},
                 'réglage : éteint, valeur par défaut, 182 jours', json.dumps(js))
        st, js = requete(h.port, 'POST', R, {'message': 'premier essai', 'all': True}, jeton=op)
        verifier(st == 200 and js == {'sent_to': 2, 'scope': 'all', 'mountpoints': []},
                 'POST : réponse du hub Rust (2 appareils non révoqués)', json.dumps(js))
        verifier(q('SELECT count(*) FROM rover_messages') == '0', 'éteint : rien de noté')
        verifier(q('SELECT count(*) FROM rover_message_targets') == '0', 'éteint : aucun destinataire noté')
        st, js = requete(h.port, 'GET', R + '/history', jeton=op)
        verifier(st == 200 and js == {'enabled': False, 'retention_days': 182, 'messages': []},
                 'historique vide', json.dumps(js))
        st, js = requete(h.port, 'DELETE', R + '/1', jeton=op)
        verifier(st == 409 and 'Système › Serveur › Conservation' in json.dumps(js, ensure_ascii=False),
                 'retrait refusé (409), le message dit où allumer le réglage', f'{st} {js}')

        print('== 2. droits')
        st, _ = requete(h.port, 'GET', R + '/settings')
        verifier(st == 401, 'sans compte : 401', f'{st}')
        st, _ = requete(h.port, 'PUT', R + '/settings', {'enabled': True}, jeton=op)
        verifier(st == 403, 'opérateur : réglage refusé (403)', f'{st}')
        st, _ = requete(h.port, 'GET', R + '/history', jeton=lect)
        verifier(st == 403, 'lecteur : historique refusé (403)', f'{st}')
        st, _ = requete(h.port, 'DELETE', R + '/1', jeton=lect)
        verifier(st == 403, 'lecteur : retrait refusé (403)', f'{st}')
        st, _ = requete(h.port, 'PUT', R + '/settings', {'enabled': True, 'autre': 1}, jeton=admin)
        verifier(st == 400, 'champ inconnu refusé (400)', f'{st}')
        st, _ = requete(h.port, 'PUT', R + '/settings', {'enabled': 'oui'}, jeton=admin)
        verifier(st == 400, 'mauvais type refusé (400)', f'{st}')
        verifier(q("SELECT count(*) FROM settings WHERE key = 'rovers:messages:retrait'") == '0',
                 'aucun réglage écrit par les refus')

        print('== 3. allumé')
        st, js = requete(h.port, 'PUT', R + '/settings', {'enabled': True}, jeton=admin)
        verifier(st == 200 and js and js['enabled'] is True and js['origin'] == 'reglage', 'réglage allumé',
                 json.dumps(js))
        verifier(q("SELECT count(*) FROM moderation_log WHERE action = 'rover_messages_retrait_on'") == '1',
                 'allumage journalisé (journal de modération)')
        st, js = requete(h.port, 'POST', R, {'message': '  Message A : maintenance ce soir  ', 'all': True},
                         jeton=op)
        verifier(st == 200 and js == {'sent_to': 2, 'scope': 'all', 'mountpoints': []},
                 'POST : réponse inchangée', json.dumps(js))
        st, js = requete(h.port, 'POST', R, {'message': 'Message B', 'severity': 'warning',
                                              'mountpoints': ['ALPHA', 'ZZZ']}, jeton=op)
        verifier(st == 200 and js == {'sent_to': 1, 'scope': 'mountpoints', 'mountpoints': ['ALPHA', 'ZZZ']},
                 'POST par bases : réponse inchangée', json.dumps(js))
        lignes = q("SELECT id || '|' || message || '|' || severity || '|' || scope || '|' || mountpoints::text"
                   " || '|' || sent_to FROM rover_messages ORDER BY id").splitlines()
        verifier(len(lignes) == 2 and lignes[0].split('|')[1:] == ['Message A : maintenance ce soir', 'info', 'all',
                                                                      '{}', '2']
                 and lignes[1].split('|')[1:] == ['Message B', 'warning', 'mountpoints', '{ALPHA,ZZZ}', '1'],
                 'deux messages notés (texte nettoyé, gravité, cible)', repr(lignes))
        ida, idb = (l.split('|')[0] for l in lignes) if len(lignes) == 2 else ('0', '0')
        cibles = q("SELECT string_agg(t.device_id || ':' || (t.seq = (SELECT max(seq) FROM rover_events e"
                   " WHERE e.device_id = t.device_id AND e.message = m.message))::text, ',' ORDER BY t.device_id)"
                   f" FROM rover_message_targets t JOIN rover_messages m ON m.id = t.message_id WHERE m.id = {ida}")
        verifier(cibles == 'dev1:true,dev2:true', 'A : destinataires dev1, dev2 avec le numéro de leur événement',
                 cibles)
        verifier(q(f'SELECT string_agg(device_id, \',\') FROM rover_message_targets WHERE message_id = {idb}')
                 == 'dev1', 'B : destinataire dev1 seulement')
        st, js = requete(h.port, 'GET', R + '/history', jeton=op)
        m = js['messages'] if js else []
        verifier(st == 200 and js['enabled'] is True and len(m) == 2 and m[0]['message'] == 'Message B'
                 and m[0]['created_by'] == 'essai-operateur' and m[1]['sent_to'] == 2
                 and m[0]['withdrawn_at_utc'] is None and m[0]['created_at_utc'].endswith('Z'),
                 'historique : du plus récent au plus ancien', json.dumps(js))

        print('== 4. retrait')
        seq1 = q("SELECT event_seq FROM rover_devices WHERE id = 'dev1'")
        # Journal en échec : la route répond 500 SANS avoir prévenu un appareil ni retiré le message
        # (réservation, destinataires et journal dans une transaction, avant tout envoi).
        seq2 = q("SELECT event_seq FROM rover_devices WHERE id = 'dev2'")
        q("CREATE FUNCTION essai_journal_ko() RETURNS trigger LANGUAGE plpgsql AS"
          " $$BEGIN RAISE EXCEPTION 'journal en panne (essai)'; END$$;"
          " CREATE TRIGGER essai_journal_ko BEFORE INSERT ON moderation_log FOR EACH ROW"
          " WHEN (NEW.action = 'rover_message_withdrawn') EXECUTE FUNCTION essai_journal_ko();")
        st, js = requete(h.port, 'DELETE', f'{R}/{ida}', jeton=op)
        verifier(st == 500, 'journal en panne : 500', f'{st}')
        verifier(q("SELECT event_seq FROM rover_devices WHERE id IN ('dev1', 'dev2') ORDER BY id")
                 == f'{seq1}\n{seq2}', 'journal en panne : aucun appareil prévenu')
        verifier(q(f'SELECT withdrawn_at IS NULL AND withdrawn_by IS NULL FROM rover_messages WHERE id = {ida}')
                 == 't', 'journal en panne : message toujours en place')
        q('DROP TRIGGER essai_journal_ko ON moderation_log; DROP FUNCTION essai_journal_ko();')
        st, js = requete(h.port, 'DELETE', f'{R}/{ida}', jeton=op)
        verifier(st == 200 and js == {'id': int(ida), 'targets': 2, 'withdrawn_to': 1},
                 'retrait de A : dev2 seul prévenu (dev1 a reçu B depuis)', json.dumps(js))
        verifier(q("SELECT event_seq FROM rover_devices WHERE id = 'dev1'") == seq1, 'dev1 : aucun événement de plus')
        der = q("SELECT type || '|' || severity || '|' || (data->>'withdrawn') || '|' || (data->>'scope') || '|' || message"
                " FROM rover_events WHERE device_id = 'dev2' ORDER BY seq DESC LIMIT 1")
        verifier(der == 'operator_message|info|true|all|Message de l’opérateur retiré : « Message A : maintenance'
                 ' ce soir »', 'dev2 : événement de retrait (data.withdrawn, extrait)', der)
        verifier(q("SELECT count(*) FROM rover_events WHERE device_id = 'dev3'") == '0', 'dev3 révoqué : rien')
        st, js = requete(h.port, 'DELETE', f'{R}/{ida}', jeton=op)
        verifier(st == 409, 'second retrait : 409', f'{st}')
        st, js = requete(h.port, 'DELETE', f'{R}/999999', jeton=op)
        verifier(st == 404, 'message inconnu : 404', f'{st}')
        st, js = requete(h.port, 'DELETE', f'{R}/abc', jeton=op)
        verifier(st == 400, 'identifiant illisible : 400', f'{st}')
        st, js = requete(h.port, 'GET', R + '/history', jeton=op)
        a = [x for x in (js or {}).get('messages', []) if str(x['id']) == ida]
        verifier(len(a) == 1 and a[0]['withdrawn_by'] == 'essai-operateur' and a[0]['withdrawn_to'] == 1
                 and a[0]['withdrawn_at_utc'], 'historique : A retiré, par qui, combien prévenus', json.dumps(a))
        verifier(q("SELECT count(*) FROM moderation_log WHERE action = 'rover_message_withdrawn'"
                   f" AND target = '{ida}'") == '1', 'retrait journalisé')
        verifier(q("SELECT details::text FROM moderation_log WHERE action = 'rover_message_withdrawn'"
                   f" AND target = '{ida}'") == '{"targets": 2, "to_notify": 1}',
                 'journal : destinataires notés et appareils à prévenir, écrits avant l’envoi')
        # Retrait de B : dev1 prévenu ; puis le retrait de B reste le dernier message de dev1.
        st, js = requete(h.port, 'DELETE', f'{R}/{idb}', jeton=admin)
        verifier(st == 200 and js == {'id': int(idb), 'targets': 1, 'withdrawn_to': 1}, 'retrait de B : dev1',
                 json.dumps(js))

        print('== 5. purge au plafond de conservation')
        for borne, reglage in ((182, None), (60, 60)):
            if reglage:
                st, _ = requete(h.port, 'PUT', '/api/v1/conservation', {'days': reglage}, jeton=admin)
                verifier(st == 200, f'conservation réglée à {reglage} jours')
            q('DELETE FROM rover_messages')
            for nom, signe in (('vieux', '+'), ('jeune', '-')):
                q("INSERT INTO rover_messages (message, severity, scope, created_at) VALUES"
                  f" ('{nom}', 'info', 'all', clock_timestamp() - interval '{borne} days' - interval '{signe}5 seconds')")
                q(f"INSERT INTO rover_message_targets (message_id, device_id, seq) SELECT id, 'dev1', 1"
                  f" FROM rover_messages WHERE message = '{nom}'")
            e = dict(h.env_hubctl)
            e['RETENTION_DAYS'] = '30'
            res = subprocess.run([str(hubctl), 'purge'], env=e, capture_output=True, timeout=120,
                                 stdin=subprocess.DEVNULL)
            verifier(res.returncode == 0, f'{borne} j : mh-hubctl purge réussit',
                     (res.stdout + res.stderr).decode(errors='replace')[:300])
            reste = q("SELECT string_agg(message, ',' ORDER BY message) FROM rover_messages")
            verifier(reste == 'jeune', f'{borne} j + 5 s effacé, {borne} j − 5 s gardé', reste)
            verifier(q('SELECT count(*) FROM rover_message_targets') == '1', f'{borne} j : destinataires suivis')
        st, _ = requete(h.port, 'PUT', '/api/v1/conservation', {'days': 182}, jeton=admin)

        print('== 6. éteindre efface tout')
        requete(h.port, 'POST', R, {'message': 'Message C', 'all': True}, jeton=op)
        verifier(q('SELECT count(*) FROM rover_messages') == '2', 'un message de plus noté')
        st, js = requete(h.port, 'PUT', R + '/settings', {'enabled': False}, jeton=admin)
        verifier(st == 200 and js and js['enabled'] is False, 'réglage éteint', json.dumps(js))
        verifier(q('SELECT count(*) FROM rover_messages') == '0', 'messages notés effacés')
        verifier(q('SELECT count(*) FROM rover_message_targets') == '0', 'destinataires effacés')
        verifier(q("SELECT (details->>'erased_messages') FROM moderation_log WHERE action = 'rover_messages_retrait_off'")
                 == '2', 'extinction journalisée avec le nombre effacé')
        requete(h.port, 'POST', R, {'message': 'Message D', 'all': True}, jeton=op)
        verifier(q('SELECT count(*) FROM rover_messages') == '0', 'éteint : plus rien de noté')
        q("UPDATE settings SET value = '{\"enabled\": \"oui\"}' WHERE key = 'rovers:messages:retrait'")
        st, js = requete(h.port, 'GET', R + '/settings', jeton=admin)
        verifier(st == 200 and js['enabled'] is False and js['setting_unreadable'] is True,
                 'valeur illisible : éteint, signalé', json.dumps(js))
        requete(h.port, 'POST', R, {'message': 'Message E', 'all': True}, jeton=op)
        verifier(q('SELECT count(*) FROM rover_messages') == '0', 'valeur illisible : rien de noté')
    finally:
        rc = h.arreter()
    verifier(rc == 0, 'arrêt propre', f'code {rc}')
    texte = h.texte()
    socle.ECHECS.clear()
    socle.sans_rapport_assainisseur(texte, 'journal du hub')
    ECHECS.extend(socle.ECHECS)
    verifier('retrait des messages aux rovers : réglage allumé' in texte, 'journal : allumage noté')
    verifier('message aux rovers retiré (1 appareils prévenus sur 2)' in texte, 'journal : retrait noté')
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
    racine = Path(tempfile.mkdtemp(prefix='essai-retrait-messages-'))
    try:
        jouer(Path(args.c).resolve(), Path(args.hubctl).resolve(), base_url, racine)
    finally:
        if ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_retrait_messages : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
