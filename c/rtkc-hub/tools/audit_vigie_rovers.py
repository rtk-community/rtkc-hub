#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Audit des pages Vigie « Rovers » (rovers.html, rovers-carte.html, rovers-moderation.html,
appareils.html) : chaque élément affiché ou cliquable est essayé dans Chromium contre le vrai hub C,
et ce qu'il affiche est comparé à la réponse de l'API (scripts/audit-vigie-rovers.cjs ; tableau des
résultats : vigie/audit/rovers.md).

Hub C (assainisseurs) sur une base jetable, sur 127.0.0.1, avec un faux caster local (API
d'administration : /drop et /reload, réponses notées) ; rien ne sort de la machine. Comptes,
réglages, appareils, applications, blocages et messages sont créés par l'API du hub (dans
l'essai Chromium) ; ce que seul le relevé du caster écrit (sessions en cours, résumé des rovers,
points GGA, signalements, appareil servi par une base) est posé dans la base comme le hub le
ferait. Deux passages : caster joignable, puis caster en panne (réponses 500).

Appelé par tools/essai_vigie_ui.py (« make essai-vigie-ui ») ; les fonctions `verifier` et `node`
de l'appelant sont passées en paramètres.
"""
import http.server
import json
import sys
import threading
import urllib.parse
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
from essai_journaux_d4 import requete, login  # noqa: E402

ADMIN = 'MotDePasseAdminFactice-0001'
MDP = 'MotDePasseFactice-0006'
# Sessions connues du faux caster (caster_id) : /drop rend {"result": 1} ; inconnues : {"result": 0}.
CONNUES = {9101, 9102, 9103, 9104}


class FauxCaster:
    """API d'administration du caster réduite à /adm/api/v1/drop et /reload ; chaque appel est noté
    (nom, champs du formulaire sans les identifiants). `en_panne` : 500 partout."""

    def __init__(self):
        self.en_panne = False
        self.appels = []
        fc = self

        class Gestion(http.server.BaseHTTPRequestHandler):
            def do_POST(self):  # noqa: N802
                quoi = self.path.split('?', 1)[0].rsplit('/', 1)[-1]
                n = int(self.headers.get('Content-Length') or 0)
                champs = urllib.parse.parse_qs(self.rfile.read(n).decode('utf-8', 'replace')) if n else {}
                fc.appels.append((quoi, {k: v[0] for k, v in champs.items() if k not in ('user', 'password')}))
                if fc.en_panne or quoi not in ('drop', 'reload'):
                    self.send_response(500 if fc.en_panne else 404)
                    self.send_header('Content-Length', '0')
                    self.end_headers()
                    return
                doc = {}
                if quoi == 'drop':
                    doc = {'result': 1 if int(champs.get('id', ['0'])[0]) in CONNUES else 0}
                corps = json.dumps(doc).encode()
                self.send_response(200)
                self.send_header('Content-Type', 'application/json')
                self.send_header('Content-Length', str(len(corps)))
                self.end_headers()
                self.wfile.write(corps)

            do_GET = do_POST  # noqa: N815

            def log_message(self, *a):
                pass

        self.srv = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Gestion)
        self.port = self.srv.server_address[1]
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()

    def arreter(self):
        self.srv.shutdown()


def semer(h, q, admin, verifier):
    """Comptes et données du relevé ; rend les jetons d'appareil et d'application pour l'essai."""
    for nom, role in (('proprio', 'owner'), ('equipe', 'operator'), ('lecteur', 'viewer')):
        st, _ = requete(h.port, 'POST', '/api/v1/users', {'username': nom, 'password': MDP, 'role': role}, jeton=admin)
        verifier(st == 200, f'audit rovers : compte {nom} ({role}) créé par l\'API ({st})')
    # Appareil « Drone d'audit », au nom du compte « proprio » (administrateur) ; application de flotte
    # et un appareil créé par elle.
    st, dev = requete(h.port, 'POST', '/api/v1/rover/devices', {'name': 'Drone d\'audit', 'owner': 'proprio'}, jeton=admin)
    verifier(st in (200, 201) and dev and str(dev.get('token', '')).startswith('rv1.'), f'audit rovers : appareil créé par l\'API ({st})')
    st, app = requete(h.port, 'POST', '/api/v1/rover-apps', {'name': 'Flotte d\'audit', 'quota_per_min': 60, 'max_devices': 10}, jeton=admin)
    verifier(st in (200, 201) and app and str(app.get('token', '')).startswith('ra1.'), f'audit rovers : application créée par l\'API ({st})')
    st, dapp = requete(h.port, 'POST', '/api/v1/rover/devices', {'name': 'Semoir de la flotte'}, jeton=app['token'] if app else '')
    verifier(st in (200, 201) and dapp and str(dapp.get('token', '')).startswith('rv1.'), f'audit rovers : appareil créé par le jeton de l\'application ({st})')
    st, _ = requete(h.port, 'POST', '/api/v1/bases', {'mountpoint': 'AUDB', 'origin': 'local', 'identifier': 'Base d\'audit',
                                                      'lat': 47.35, 'lon': -1.45}, jeton=admin)
    verifier(st in (200, 201), f'audit rovers : base AUDB créée par l\'API ({st})')
    did = dev['id'] if dev else ''
    # Ce qu'écrit le relevé du caster (poller.c) : sessions en cours, résumé, points GGA, signalements.
    q(f"""
INSERT INTO sessions (caster_id, kind, mountpoint, ip, user_agent, started_at, last_seen_at, lat, lon, distance_km, user_hash) VALUES
 (9101, 'client', 'AUDB', '198.51.100.21', 'rover-aud-a', now() - interval '20 min', now(), 48.111, -1.678, 3.2, NULL),
 (9102, 'client', 'AUDB', '203.0.113.40', 'rover-aud-b', now() - interval '5 min', now(), 47.218, -1.554, 12.0, NULL),
 (9103, 'client', 'AUDB', '203.0.113.41', 'rover-aud-mer', now() - interval '9 min', now(), 48.5, -5.5, 30.0, NULL),
 (9104, 'client', 'AUDB', '192.0.2.50', 'rover-aud-drone', now() - interval '2 hours', now(), 47.472, -0.551, 7.5,
   (SELECT ntrip_user_hash FROM rover_devices WHERE id = '{did}')),
 (9105, 'client', 'AUDB', '192.0.2.77', 'rover-aud-sanspos', now() - interval '1 min', now(), NULL, NULL, NULL, NULL);
INSERT INTO sessions (caster_id, kind, mountpoint, ip, user_agent, started_at, last_seen_at, ended_at, lat, lon) VALUES
 (9106, 'client', 'AUDB', '198.51.100.99', 'rover-aud-fini', now() - interval '3 hours', now() - interval '2 hours', now() - interval '2 hours', 48.1, -1.7);
INSERT INTO rover_sessions (session_id, class, dominant_class, last_quality, last_nsats, last_alt, speed_ms, gga_count, ttff_s)
 SELECT id, v.c, v.c, v.q, 15, v.alt, v.v, 20, v.t FROM sessions s JOIN (VALUES
   ('rover-aud-a', 'pieton', 4, 35.0, 1.2, 41), ('rover-aud-b', 'vehicule', 5, 20.0, 15.0, 55),
   ('rover-aud-mer', 'statique', 5, 2.0, 4.0, 60), ('rover-aud-drone', 'drone', 4, 120.0, 5.0, 30))
   AS v(ua, c, q, alt, v, t) ON v.ua = s.user_agent;
INSERT INTO gga_points (session_id, lat, lon, mountpoint, alt, quality, nsats, hdop, diff_age, speed_ms)
 SELECT id, 48.1105 + g * 0.0002, -1.6785 + g * 0.0001, 'AUDB', 35, 4, 17, 0.8, 1, 1.2 FROM sessions, generate_series(0, 4) g
  WHERE user_agent = 'rover-aud-a';
INSERT INTO rover_flags (session_id, ip, code, level, message)
 SELECT id, ip, 'position_fixe', 'info', 'GGA figée ou position saisie : le rover ne transmet pas sa position réelle'
   FROM sessions WHERE user_agent = 'rover-aud-a';
INSERT INTO rover_flags (session_id, ip, code, level, message)
 SELECT id, ip, 'saut_position', 'warning', 'Saut de position impossible' FROM sessions WHERE user_agent = 'rover-aud-b';
INSERT INTO rover_flags (session_id, ip, code, level, message)
 VALUES (NULL, '203.0.113.99', 'sessions_multiples', 'info', '12 sessions en même temps depuis cette adresse');
INSERT INTO rover_flags (session_id, ip, code, level, message, closed_at)
 SELECT id, ip, 'gga_invalides', 'warning', 'GGA rejetées en nombre (signalement fermé)', now() - interval '1 hour'
   FROM sessions WHERE user_agent = 'rover-aud-fini';
INSERT INTO rover_watch (device_id, session_id, served) SELECT '{did}', id, 'AUDB' FROM sessions WHERE user_agent = 'rover-aud-drone';
""")
    return {'device': dev, 'app': app, 'device_app': dapp}


def jouer(binaire, base_url, racine, verifier, node, horloge=None):
    """`horloge` : variables de l'heure simulée du hub (essai_vigie_ui.HORLOGE), les mêmes que celles du
    navigateur et de la base."""
    socle.psql(base_url, 'postgres', 'CREATE DATABASE essai_audit_rovers')
    q = lambda sql: socle.psql(base_url, 'essai_audit_rovers', sql)  # noqa: E731
    fc = FauxCaster()
    rac = racine / 'audit-rovers'
    h = socle.Hub(binaire, base_url, 'essai_audit_rovers', rac,
                  {'ADMIN_PASSWORD': ADMIN, 'MH_CSP_MODE': 'bloquant', 'CASTER_ADM_PORT': str(fc.port), **(horloge or {})})
    try:
        verifier(h.attendre(), 'audit rovers : le hub démarre')
        st, js = login(h.port, 'admin', ADMIN, None)
        verifier(st == 200 and js and 'token' in js, 'audit rovers : connexion de l\'administrateur')
        jetons = semer(h, q, js['token'] if js else '', verifier)
        donnees = rac / 'jetons.json'
        donnees.write_text(json.dumps(jetons))
        hub = f'http://127.0.0.1:{h.port}'
        base_args = ('--hub', hub, '--mdp', ADMIN, '--mdp-comptes', MDP, '--jetons', str(donnees))
        code = node('audit-vigie-rovers.cjs', *base_args, '--phase', 'caster')
        verifier(code == 0, f'audit des pages Rovers, caster joignable (code {code})')
        # Ce que le caster a reçu : coupures demandées (identifiant du caster) et rechargements.
        drops = sorted({c[1].get('id') for c in fc.appels if c[0] == 'drop'})
        verifier('9101' in drops and '9105' in drops, f'audit rovers : le faux caster a reçu les coupures demandées ({drops})')
        verifier(any(c[0] == 'reload' for c in fc.appels), 'audit rovers : le faux caster a été rechargé après un blocage')
        bl = (rac / 'caster' / 'blocklist').read_text() if (rac / 'caster' / 'blocklist').exists() else ''
        verifier('203.0.113.0/24' in bl, f'audit rovers : blocage écrit dans la liste de blocage du caster ({bl.strip()[:120]!r})')
        # Plus de cent rovers : « Afficher les suivants » (sessions sans position).
        q("INSERT INTO sessions (caster_id, kind, mountpoint, ip, user_agent, started_at, last_seen_at)"
          " SELECT 9200 + g, 'client', 'AUDB', '192.0.2.' || g, 'rover-aud-lot-' || g, now() - interval '1 min', now()"
          " FROM generate_series(1, 100) g")
        fc.en_panne = True
        n_avant = len(fc.appels)
        code = node('audit-vigie-rovers.cjs', *base_args, '--phase', 'panne')
        verifier(code == 0, f'audit des pages Rovers, caster en panne (code {code})')
        verifier(len(fc.appels) > n_avant, 'audit rovers : le hub a bien essayé le caster en panne')
        verifier(q("SELECT count(*) FROM moderation_log WHERE action = 'bloquer' AND details ? 'caster_pending'") == '1',
                 'audit rovers : blocage journalisé avec « caster pas encore à jour » pendant la panne')
    finally:
        code = h.arreter()
        fc.arreter()
    verifier(code == 0, f'audit rovers : le hub s\'arrête proprement (code {code})')
    socle.sans_rapport_assainisseur(h.texte(), 'audit rovers : journal du hub')
