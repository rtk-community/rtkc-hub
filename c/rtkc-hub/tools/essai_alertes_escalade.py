#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Escalade des alertes et table des seuils (propres au hub C, escalade ÉTEINTE d'origine), de bout en bout.

Le hub C (assainisseurs) démarre sur une base vide jetable, sur 127.0.0.1, avec son mh-poller, un faux
webhook et un faux serveur de courriel locaux. Rien ne sort de la machine. L'essai vérifie :
  1. d'origine, l'escalade est éteinte et une alerte critique sans réponse depuis 2 heures ne part pas ;
  2. droits (401 sans compte, 403 pour un opérateur qui règle) et corps refusés, rien n'étant gardé ;
     les adresses ne sont rendues qu'à l'administrateur ;
  3. allumée : UN message réunit les alertes dues, par webhook et par courriel ; ni l'alerte acquittée, ni
     la résolue, ni la trop récente, ni l'avertissement (« critiques seulement »), ni l'information ;
  4. pas de deuxième message pour les mêmes alertes, ni avant 5 minutes pour une nouvelle ;
     une alerte acquittée comme avertissement puis devenue critique est à acquitter de nouveau, et son
     délai repart de là ;
  5. un redémarrage ne permet pas un message avant 5 minutes ; ensuite, une seule nouvelle alerte part, les anciennes ne repartent pas ; un envoi
     refusé (500) ne marque pas l'alerte ; « critiques et avertissements » : une alerte signalée comme
     avertissement l'est de nouveau, une fois, quand elle devient critique ;
  6. éteinte de nouveau : plus rien ; réglage illisible en base : éteinte et signalée ;
  7. la table et le journal de modération ne portent aucune adresse ; GET /api/v1/alert-thresholds rend
     la valeur en vigueur des variables ALERT_* et SERVICE_PROBE_*.
Lancé par « make essai-alertes-escalade » sous tools/base_jetable.sh.
"""
import argparse
import email
import http.server
import json
import os
import shutil
import socketserver
import sys
import tempfile
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
from essai_journaux_d4 import requete, login  # noqa: E402

ADMIN = 'MotDePasseAdminFactice-0001'
MDP = 'MotDePasseFactice-0011'
DB = 'essai_escalade'
ROUTE = '/api/v1/alert-escalation'
PASSE = 25  # secondes : deux passages au moins de la boucle des notifications (10 s)
ECHECS = []
ETAT = {'statut': 200, 'webhooks': [], 'courriels': []}


def verifier(cond, quoi):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi, flush=True)
    if not cond:
        ECHECS.append(quoi)


class Crochet(http.server.BaseHTTPRequestHandler):
    def do_POST(self):  # noqa: N802
        corps = self.rfile.read(int(self.headers.get('Content-Length') or 0))
        ETAT['webhooks'].append(json.loads(corps))
        self.send_response(ETAT['statut'])
        self.send_header('Content-Length', '0')
        self.end_headers()

    def log_message(self, *a):
        pass


class Courrier(socketserver.StreamRequestHandler):
    def dire(self, ligne):
        self.wfile.write(ligne.encode() + b'\r\n')

    def handle(self):
        self.dire('220 essai')
        vers = []
        while True:
            l = self.rfile.readline()
            if not l:
                return
            m = l.strip().upper()
            if m.startswith(b'RCPT'):
                vers.append(l.strip().decode())
            if m == b'DATA':
                self.dire('354 suite')
                lignes = []
                while (x := self.rfile.readline()) not in (b'.\r\n', b''):
                    lignes.append(x)
                ETAT['courriels'].append((vers, email.message_from_bytes(b''.join(lignes))))
                vers = []
            self.dire('221 fin' if m == b'QUIT' else '250 ok')
            if m == b'QUIT':
                return


class ServeurCourrier(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True


def jusqua(cond, delai=45):
    fin = time.time() + delai
    while time.time() < fin and not cond():
        time.sleep(0.5)
    return cond()


def jouer(binaire, poller, base_url, racine):
    socle.psql(base_url, 'postgres', f'CREATE DATABASE {DB}')
    q = lambda sql: socle.psql(base_url, DB, sql)  # noqa: E731
    srv = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Crochet)
    smtp = ServeurCourrier(('127.0.0.1', 0), Courrier)
    for s in (srv, smtp):
        threading.Thread(target=s.serve_forever, daemon=True).start()
    crochet = f'http://127.0.0.1:{srv.server_address[1]}/crochet-secret'
    env = {'ADMIN_PASSWORD': ADMIN, 'MH_POLLER': str(poller), 'ALERT_WEBHOOK_PRIVE': '1',
           'SMTP_URL': f'smtp://127.0.0.1:{smtp.server_address[1]}', 'SMTP_FROM': 'Hub <hub@exemple.invalid>',
           'ALERT_LATENCY_MS': '1500', 'SERVICE_PROBE_MIN_SATS': '500',
           'SERVICE_PROBE_LATENCY_MS': '2000'}

    def alerte(cle, niveau='critical', age_min=120, reste=''):
        return q("INSERT INTO alerts (key, level, source, message, opened_at) VALUES"
                 f" ('essai:{cle}', '{niveau}', 'server', 'message {cle}', now() - interval '{age_min} minutes') RETURNING id") \
            if not reste else \
            q(f"INSERT INTO alerts (key, level, source, message, opened_at, {reste}) VALUES"
              f" ('essai:{cle}', '{niveau}', 'server', 'message {cle}', now() - interval '{age_min} minutes', now()) RETURNING id")

    escaladees = lambda: q("SELECT coalesce(string_agg(a.key, ',' ORDER BY a.key), '') FROM alert_escalations x"  # noqa: E731
                           " JOIN alerts a ON a.id = x.alert_id WHERE a.key LIKE 'essai:%'")
    h = socle.Hub(binaire, base_url, DB, racine / 'a', env)
    codes = []
    try:
        verifier(h.attendre(), 'le hub démarre (avec mh-poller)')
        # 1. D'origine : éteinte.
        alerte('a')
        verifier(jusqua(lambda: q("SELECT notified_at IS NOT NULL FROM alerts WHERE key = 'essai:a'") == 't'),
                 'la boucle des notifications passe (envois habituels)')
        time.sleep(PASSE)
        verifier(not ETAT['webhooks'] and not ETAT['courriels'] and escaladees() == '',
                 'd\'origine : alerte critique sans réponse depuis 2 h, aucune escalade')
        # 2. Droits et refus.
        for m, r in (('GET', ROUTE), ('PUT', ROUTE), ('GET', '/api/v1/alert-thresholds')):
            st, _ = requete(h.port, m, r, {} if m == 'PUT' else None)
            verifier(st == 401, f'{m} {r} sans compte : 401 ({st})')
        st, js = login(h.port, 'admin', ADMIN, None)
        admin = js['token'] if st == 200 and js else ''
        for nom, role in (('operateur.esc', 'operator'), ('proprietaire.esc', 'owner')):
            st, _ = requete(h.port, 'POST', '/api/v1/users', {'username': nom, 'password': MDP, 'role': role}, jeton=admin)
            verifier(st == 200, f'compte {role} créé ({st})')
        oper = (login(h.port, 'operateur.esc', MDP, None)[1] or {}).get('token', '')
        prop = (login(h.port, 'proprietaire.esc', MDP, None)[1] or {}).get('token', '')
        for r in (ROUTE, '/api/v1/alert-thresholds'):
            st, _ = requete(h.port, 'GET', r, jeton=prop)
            verifier(st == 403, f'propriétaire de base, {r} : 403 ({st})')
        st, js = requete(h.port, 'GET', ROUTE, jeton=admin)
        js = js or {}
        verifier(st == 200 and js.get('enabled') is False and js.get('default_enabled') is False and js.get('delay_min') == 30
                 and js.get('critical_only') is True and js.get('email') == '' and js.get('recent') == []
                 and js.get('mail_ready') is True, f'd\'origine : éteinte, 30 minutes, critiques seulement, personne ({st}, {js})')
        bon = {'enabled': True, 'delay_min': 30, 'critical_only': True, 'email': 'astreinte@exemple.invalid', 'webhook': crochet}
        st, _ = requete(h.port, 'PUT', ROUTE, bon, jeton=oper)
        verifier(st == 403, f'réglage par un opérateur refusé ({st})')
        for quoi, faux in (('délai 4', {'delay_min': 4}), ('délai 1441', {'delay_min': 1441}), ('courriel', {'email': 'a b@c'}),
                           ('courriel que l\'envoi refuserait', {'email': 'nuit@exemple,org'}),
                           ('webhook', {'webhook': 'ftp://x'}), ('personne', {'email': '', 'webhook': ''}), ('inconnu', {'autre': 1})):
            st, _ = requete(h.port, 'PUT', ROUTE, dict(bon, **faux), jeton=admin)
            verifier(400 <= st < 500, f'corps refusé, {quoi} ({st})')
        verifier(q("SELECT count(*) FROM settings WHERE key = 'alertes:escalade'") == '0', 'aucun refus gardé')
        # Montée au niveau critique, escalade éteinte : rien ne change (acquittement gardé, rien de noté).
        monter = lambda cle: q(f"UPDATE alerts SET level = 'critical' WHERE key = 'essai:{cle}'")  # noqa: E731
        acquittee = lambda cle: q(f"SELECT acked_at IS NOT NULL FROM alerts WHERE key = 'essai:{cle}'")  # noqa: E731
        alerte('avant', 'warning', reste='acked_at')
        monter('avant')
        verifier(acquittee('avant') == 't' and q('SELECT count(*) FROM alert_level_rises') == '0',
                 'éteinte : une alerte qui devient critique garde son acquittement, rien n\'est noté')
        # 3. Allumée.
        alerte('b', age_min=45)
        alerte('recente', age_min=10)
        alerte('avertissement', 'warning')
        alerte('info', 'info')
        alerte('acquittee', reste='acked_at')
        alerte('resolue', reste='resolved_at')
        alerte('groupee', reste='resolve_notified_at')  # ouverte, comprise dans un message qui résume
        st, js = requete(h.port, 'PUT', ROUTE, bon, jeton=admin)
        verifier(st == 200 and js and js.get('enabled') is True, f'allumée par l\'administrateur ({st})')
        verifier(jusqua(lambda: escaladees() != ''), 'une escalade part')
        verifier(escaladees() == 'essai:a,essai:b', f'seules les alertes dues sont signalées ({escaladees()})')
        verifier(len(ETAT['webhooks']) == 1 and len(ETAT['courriels']) == 1, 'un seul message par canal pour les deux alertes')
        w = (ETAT['webhooks'] or [{}])[0]
        verifier(w.get('escalation') is True and w.get('alerts', 0) == 2 and 'message a' in w.get('text', '')
                 and 'message b' in w.get('text', ''), f'webhook : les deux alertes ({w})')
        vers, m = (ETAT['courriels'] or [([], email.message_from_string(''))])[0]
        corps = m.get_payload(decode=True).decode() if not m.is_multipart() else str(m)
        verifier(len(vers) == 1 and 'astreinte@exemple.invalid' in vers[0] and 'message a' in corps and 'message b' in corps,
                 f'courriel : à la deuxième personne, les deux alertes ({vers})')
        # Alertes ouvertes depuis 2 h comme avertissements, qui deviennent critiques maintenant.
        alerte('repondue', 'warning', reste='acked_at')
        alerte('montee', 'warning')
        monter('repondue')
        monter('montee')
        verifier(acquittee('repondue') == 'f',
                 'acquittée comme avertissement puis critique : à acquitter de nouveau')
        q("UPDATE alerts SET acked_at = now() WHERE key = 'essai:repondue'")
        q("UPDATE alerts SET message = 'renotifiée', level = 'critical' WHERE key = 'essai:repondue'")
        verifier(acquittee('repondue') == 't', 'acquittée comme critique, renotifiée au même niveau : reste acquittée')
        q("UPDATE alerts SET acked_at = NULL WHERE key = 'essai:repondue'")
        # 4. Une seule fois, et pas plus d'un message toutes les 5 minutes.
        alerte('c')
        time.sleep(PASSE)
        verifier(len(ETAT['webhooks']) == 1 and len(ETAT['courriels']) == 1 and escaladees() == 'essai:a,essai:b',
                 'ni répétition, ni deuxième message avant 5 minutes')
        st, js = requete(h.port, 'GET', ROUTE, jeton=oper)
        js = js or {}
        verifier(st == 200 and 'email' not in js and 'webhook' not in js and js.get('email_set') is True
                 and js.get('webhook_set') is True and len(js.get('recent', [])) == 2 and js['recent'][0]['email'] is True
                 and js['recent'][0]['webhook'] is True, f'opérateur : état et dernières escalades, aucune adresse ({js})')
        # 7. Seuils en vigueur.
        st, js = requete(h.port, 'GET', '/api/v1/alert-thresholds', jeton=oper)
        s = {x['group'] + '.' + x['id']: (x['value'], x['state']) for x in (js or {}).get('items', [])}
        verifier(st == 200 and len(s) == 30 and s.get('serveur.agent_silent_s') == (600, 'fixed')
                 and s.get('flux.latency_warn_ms') == (1500, 'set')
                 and s.get('controle.min_sats') == (200, 'clamped') and s.get('flux.silent_after_s') == (60, 'default')
                 and s.get('controle.latency_warn_ms') == (2000, 'default') and s.get('serveur.temp_c') == (80, 'fixed'), f'seuils en vigueur : réglé, ramené à la borne, d\'origine, fixe ({s})')
        codes.append(h.arreter())
        # 5. Redémarrage, avec un webhook qui refuse et sans courriel.
        ETAT.update(statut=500, webhooks=[], courriels=[])
        q("UPDATE settings SET value = value || '{\"email\": \"\"}' WHERE key = 'alertes:escalade'")
        journal = h.texte()
        h = socle.Hub(binaire, base_url, DB, racine / 'b', env)
        verifier(h.attendre(), 'le hub redémarre')
        time.sleep(PASSE)
        verifier(not ETAT['webhooks'], 'redémarrage moins de 5 minutes après un message : rien de plus')
        vieillir = lambda: q("UPDATE alert_escalations SET at = at - interval '6 minutes'")  # noqa: E731
        vieillir()
        verifier(jusqua(lambda: len(ETAT['webhooks']) == 1), 'la nouvelle alerte est signalée après le redémarrage')
        time.sleep(PASSE)
        w = (ETAT['webhooks'] or [{}])[0]
        verifier(len(ETAT['webhooks']) == 1 and w.get('alerts') == 1 and 'message c' in w.get('text', ''),
                 f'elle seule, et un seul essai en 5 minutes ({len(ETAT["webhooks"])}, {w})')
        verifier(escaladees() == 'essai:a,essai:b', 'envoi refusé : l\'alerte n\'est pas marquée, elle repartira')
        # Montées de niveau : le délai compte depuis le passage à critique, pas depuis l'ouverture.
        journal += h.texte()
        codes.append(h.arreter())
        ETAT.update(statut=200, webhooks=[], courriels=[])
        q("UPDATE settings SET value = value || '{\"critical_only\": false}' WHERE key = 'alertes:escalade'")
        vieillir()
        q("UPDATE alert_level_rises SET at = now() - interval '31 minutes' WHERE alert_id ="
          " (SELECT id FROM alerts WHERE key = 'essai:repondue')")
        h = socle.Hub(binaire, base_url, DB, racine / 'niveaux', env)
        verifier(h.attendre(), 'le hub redémarre, « critiques et avertissements »')
        verifier(jusqua(lambda: len(escaladees().split(',')) > 2), 'une nouvelle escalade part')
        verifier(escaladees() == 'essai:a,essai:avertissement,essai:b,essai:c,essai:repondue',
                 f'critique depuis 31 min : signalée ; critique depuis peu, ouverte depuis 2 h : pas encore ({escaladees()})')
        w = (ETAT['webhooks'] or [{}])[0]
        verifier('(critique depuis 31 min, ouverte depuis 12' in w.get('text', ''), f'le message dit les deux durées ({w})')
        journal += h.texte()
        codes.append(h.arreter())
        ETAT.update(webhooks=[], courriels=[])
        monter('avertissement')
        vieillir()
        q("UPDATE alert_level_rises SET at = now() - interval '31 minutes' WHERE alert_id ="
          " (SELECT id FROM alerts WHERE key = 'essai:avertissement')")
        h = socle.Hub(binaire, base_url, DB, racine / 'critique', env)
        verifier(h.attendre(), 'le hub redémarre encore')
        verifier(jusqua(lambda: len(ETAT['webhooks']) == 1), 'signalée comme avertissement, puis critique : signalée de nouveau')
        time.sleep(PASSE)
        w = (ETAT['webhooks'] or [{}])[0]
        verifier(len(ETAT['webhooks']) == 1 and w.get('alerts') == 1 and 'message avertissement' in w.get('text', ''),
                 f'elle seule, une fois ({len(ETAT["webhooks"])}, {w})')
        verifier(q("SELECT x.level FROM alert_escalations x JOIN alerts a ON a.id = x.alert_id"
                   " WHERE a.key = 'essai:avertissement'") == 'critical', 'le niveau signalé est noté')
        # 6. Éteinte, puis illisible.
        st, js = login(h.port, 'admin', ADMIN, None)
        admin = js['token'] if st == 200 and js else ''
        st, js = requete(h.port, 'PUT', ROUTE, dict(bon, enabled=False), jeton=admin)
        verifier(st == 200 and js and js.get('enabled') is False, f'éteinte ({st})')
        journal += h.texte()
        codes.append(h.arreter())
        ETAT.update(statut=200, webhooks=[], courriels=[])
        h = socle.Hub(binaire, base_url, DB, racine / 'c', env)
        verifier(h.attendre(), 'le hub redémarre, escalade éteinte')
        time.sleep(PASSE)
        verifier(not ETAT['webhooks'] and not ETAT['courriels'], 'éteinte de nouveau : plus aucun message')
        q("UPDATE settings SET value = '{\"enabled\": \"oui\"}' WHERE key = 'alertes:escalade'")
        st, js = login(h.port, 'admin', ADMIN, None)
        st, js = requete(h.port, 'GET', ROUTE, jeton=js['token'] if st == 200 and js else '')
        verifier(st == 200 and js and js.get('enabled') is False and js.get('setting_unreadable') is True,
                 f'réglage illisible : éteinte et signalée ({js})')
        time.sleep(PASSE)
        verifier(not ETAT['webhooks'] and not ETAT['courriels'], 'réglage illisible : aucun message')
        actes = q("SELECT string_agg(action, ',' ORDER BY id) FROM moderation_log WHERE action LIKE 'alert_escalation%'")
        verifier(actes == 'alert_escalation_on,alert_escalation_off', f'journal de modération : allumage, extinction ({actes})')
        tout = q("SELECT coalesce(string_agg(row_to_json(m)::text, ' '), '') FROM moderation_log m WHERE action LIKE 'alert_escalation%'") \
            + q("SELECT string_agg(row_to_json(x)::text, ' ') FROM alert_escalations x")
        verifier('exemple.invalid' not in tout and 'crochet' not in tout, 'aucune adresse au journal ni dans la table')
    finally:
        codes.append(h.arreter())
        srv.shutdown()
        smtp.shutdown()
    verifier(all(c == 0 for c in codes) and len(codes) == 5, f'arrêts propres du hub ({codes})')
    journal += h.texte()
    verifier('astreinte@' not in journal and 'crochet-secret' not in journal, 'journal du hub : aucune adresse')
    socle.ECHECS.clear()
    socle.sans_rapport_assainisseur(journal, 'journal')
    ECHECS.extend(socle.ECHECS)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True)
    ap.add_argument('--poller', required=True)
    args = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    racine = Path(tempfile.mkdtemp(prefix='essai-escalade-'))
    try:
        jouer(Path(args.c).resolve(), Path(args.poller).resolve(), base_url, racine)
    finally:
        if ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_alertes_escalade : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
