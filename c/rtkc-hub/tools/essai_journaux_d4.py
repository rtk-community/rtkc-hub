#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Aucun identifiant dans les journaux ni dans les alertes du hub C, de bout en bout (audit de
conservation, écarts G2 et M8, décision D4 du propriétaire du 08/12/2026) : adresse IP abrégée
(« 198.51.100.x », « 2001:db8:1234::x ») et numéro de compte à la place du nom.

Le hub C (assainisseurs, journal au niveau debug) démarre sur une base vide, sur 127.0.0.1. Les
adresses des clients sont des adresses de documentation, données par X-Forwarded-For (127.0.0.1
est déclaré mandataire de confiance pour l'essai). On provoque les lignes J2 à J6 de l'audit, puis
on cherche les marqueurs dans le journal du hub et dans les tables `alerts` et `error_reports` :

  - rafale d'échecs par adresse, par compte existant, par compte qui n'existe pas (dont un mot de
    passe tapé dans le champ « identifiant ») ; identifiant piège ; administrateur depuis une
    adresse jamais vue ; adresse IPv6 ;
  - compte administrateur créé, rôle administrateur donné ; mot de passe changé, appareils
    déconnectés, session fermée ; événement du pare-feu (appareil du réseau local) ;
  - réinitialisation sur la machine (mh-hubctl reset-password), si --hubctl est donné.

Attendu : aucune adresse complète, aucun nom de compte, aucun texte tapé ; à la place l'adresse
abrégée et « compte n° N ». Les adresses complètes restent dans `login_seen` et `user_sessions`
(visibles dans le back-office), ce que l'essai vérifie aussi.

Lancé par « make essai-journaux-d4 » sous tools/base_jetable.sh. Rien ne sort de la machine.
"""
import argparse
import json
import os
import re
import shutil
import socket
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)

ADMIN = 'MotDePasseAdminFactice-0001'
MDP = 'MotDePasseFactice-0002'
TAPE = 'MDP-TAPE-DANS-LE-NOM-FACTICE'
JETON_HOTE = 'jeton-hote-factice-0123456789'
ECHECS = []

# Marqueurs qui ne doivent apparaître nulle part dans le journal ni dans les alertes.
INTERDITS = ['198.51.100.21', '198.51.100.22', '198.51.100.23', '198.51.100.24', '198.51.100.25',
             '198.51.100.26', '198.51.100.27', '192.168.77.45', '2001:db8:1234:5678', 'jean.essai', 'marie.essai',
             'paul.essai', TAPE, TAPE.lower()]


def verifier(cond, quoi):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi)
    if not cond:
        ECHECS.append(quoi)


def requete(port, methode, chemin, corps=None, ip=None, jeton=None, entetes=None):
    data = b'' if corps is None else json.dumps(corps).encode()
    tete = f'{methode} {chemin} HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n'
    if ip:
        tete += f'X-Forwarded-For: {ip}\r\n'
    if jeton:
        tete += f'Authorization: Bearer {jeton}\r\n'
    for k, v in (entetes or {}).items():
        tete += f'{k}: {v}\r\n'
    if corps is not None:
        tete += f'Content-Type: application/json\r\nContent-Length: {len(data)}\r\n'
    with socket.create_connection(('127.0.0.1', port), timeout=30) as s:
        s.sendall(tete.encode() + b'\r\n' + data)
        recu = b''
        while True:
            c = s.recv(65536)
            if not c:
                break
            recu += c
    m = re.match(rb'HTTP/1\.[01] (\d{3})', recu)
    statut = int(m.group(1)) if m else 0
    brut = recu.split(b'\r\n\r\n', 1)[1] if b'\r\n\r\n' in recu else b''
    try:
        js = json.loads(brut.decode())
    except ValueError:
        js = None
    return statut, js


def login(port, user, mdp, ip):
    return requete(port, 'POST', '/api/v1/auth/login', {'username': user, 'password': mdp}, ip=ip)


def jouer(binaire, hubctl, base_url, racine):
    socle.psql(base_url, 'postgres', 'CREATE DATABASE essai_d4')
    q = lambda sql: socle.psql(base_url, 'essai_d4', sql)  # noqa: E731
    h = socle.Hub(binaire, base_url, 'essai_d4', racine / 'a',
                  {'ADMIN_PASSWORD': ADMIN, 'HUB_TRUSTED_PROXIES': '127.0.0.1/32',
                   'HOST_AGENT_TOKEN': JETON_HOTE})
    try:
        verifier(h.attendre(), 'le hub démarre')
        st, js = login(h.port, 'admin', ADMIN, '198.51.100.23')
        verifier(st == 200 and js and 'token' in js, 'connexion de « admin » depuis 198.51.100.23')
        admin = js['token'] if js else ''
        for nom, role in (('jean.essai', 'operator'), ('marie.essai', 'admin'), ('paul.essai', 'operator')):
            st, _ = requete(h.port, 'POST', '/api/v1/users', {'username': nom, 'password': MDP, 'role': role},
                            ip='198.51.100.23', jeton=admin)
            verifier(st == 200, f'compte {nom} ({role}) créé')
        ids = {n: q(f"SELECT id FROM users WHERE username = '{n}'") for n in
               ('admin', 'jean.essai', 'marie.essai', 'paul.essai')}
        st, _ = requete(h.port, 'PATCH', f"/api/v1/users/{ids['paul.essai']}", {'role': 'admin'},
                        ip='198.51.100.23', jeton=admin)
        verifier(st == 200, 'rôle administrateur donné à paul.essai')
        # J2, J3 : rafales (par adresse et par compte existant)
        for _ in range(8):
            login(h.port, 'jean.essai', 'mauvais-mot-de-passe', '198.51.100.21')
        # J3 : compte qui n'existe pas, mot de passe tapé dans le champ identifiant
        for _ in range(8):
            login(h.port, TAPE, 'x', '198.51.100.24')
        # IPv6
        for _ in range(8):
            login(h.port, 'personne', 'x', '2001:db8:1234:5678::9')
        # J4 : identifiant piège
        login(h.port, 'root', '123456', '198.51.100.22')
        # J5 : administrateur depuis une adresse jamais vue
        st, _ = login(h.port, 'admin', ADMIN, '198.51.100.25')
        verifier(st == 200, 'connexion de « admin » depuis une seconde adresse')
        # Une troisième adresse, du même réseau que la seconde : elle doit lever sa propre alerte
        # (l'adresse abrégée est la même ; sans l'instant dans la clé, elle n'aurait rien levé).
        st, _ = login(h.port, 'admin', ADMIN, '198.51.100.27')
        verifier(st == 200, 'connexion de « admin » depuis une troisième adresse, du même réseau')
        # J6 et lignes voisines : mot de passe changé, appareils déconnectés
        st, js = login(h.port, 'marie.essai', MDP, '198.51.100.26')
        marie = js['token'] if st == 200 and js else ''
        verifier(bool(marie), 'connexion de marie.essai')
        st, _ = requete(h.port, 'POST', '/api/v1/me/sessions/revoke-all', {}, ip='198.51.100.26', jeton=marie)
        verifier(st == 200, 'marie.essai : tous les appareils déconnectés')
        st, js = login(h.port, 'marie.essai', MDP, '198.51.100.26')
        marie = js['token'] if st == 200 and js else ''
        st, _ = requete(h.port, 'POST', '/api/v1/me/password', {'current': MDP, 'new': MDP + '-bis'},
                        ip='198.51.100.26', jeton=marie)
        verifier(st == 200, 'marie.essai : mot de passe changé')
        # Pare-feu de l'hôte : appareil du réseau local
        st, _ = requete(h.port, 'POST', '/api/v1/host/security-event',
                        {'kind': 'piege', 'src': '192.168.77.45', 'ports': '23,2323', 'at': '2026-12-08 10:00'},
                        entetes={'X-Host-Token': JETON_HOTE})
        verifier(st == 200, 'événement du pare-feu accepté')
        if hubctl:
            env = dict(h.env_hubctl)
            r = subprocess.run([str(hubctl), 'reset-password', 'jean.essai', '--generer'], env=env,
                               capture_output=True, timeout=120, stdin=subprocess.DEVNULL)
            verifier(r.returncode == 0, 'mh-hubctl reset-password jean.essai')
    finally:
        code = h.arreter()
    verifier(code == 0, f'arrêt propre du hub (code {code})')
    journal = h.texte()
    socle.ECHECS.clear()
    socle.sans_rapport_assainisseur(journal, 'journal')
    ECHECS.extend(socle.ECHECS)

    cles = q("SELECT string_agg(key, ' | ' ORDER BY key) FROM alerts")
    alertes = q("SELECT coalesce(string_agg(key || ' :: ' || message || ' :: ' || coalesce(data::text, ''), E'\\n'), '') FROM alerts")
    rapports = q("SELECT coalesce(string_agg(message, E'\\n'), '') FROM error_reports")
    print('clés des alertes :', cles)
    verifier(len(alertes) > 500, 'des alertes ont bien été levées')
    for quoi, texte in (('journal du hub', journal), ('table alerts', alertes), ('table error_reports', rapports)):
        for m in INTERDITS:
            verifier(m not in texte, f'{quoi} : « {m} » absent')
    # Ce qui doit s'y trouver à la place.
    a, j, ma, p = ids['admin'], ids['jean.essai'], ids['marie.essai'], ids['paul.essai']
    attendues = ['securite:connexion:ip:198.51.100.x', f'securite:connexion:compte:{j}',
                 'securite:connexion:compte:inconnu', 'securite:connexion:ip:2001:db8:1234::x',
                 'securite:leurre:198.51.100.x']
    liste = (cles or '').split(' | ')
    for k in attendues:
        verifier(k in liste, f'alerte « {k} » levée')
    nouvelles = [k for k in liste if re.fullmatch(rf'securite:admin-nouvelle-adresse:{a}:198\.51\.100\.x:\d{{13}}', k)]
    verifier(len(nouvelles) == 2, f'une alerte par adresse nouvelle de l\'administrateur, même réseau compris ({len(nouvelles)})')
    verifier(any(re.fullmatch(r'securite:pare-feu:piege:192\.168\.77\.x:\d{10}', k) for k in liste),
             'alerte du pare-feu : adresse abrégée dans la clé')
    for texte_attendu in ('adresse 198.51.100.x', f'compte n° {j}, dernière adresse 198.51.100.x',
                          'compte inconnu, dernière adresse 198.51.100.x', 'adresse 2001:db8:1234::x',
                          'Identifiant piège « root » essayé depuis 198.51.100.x',
                          f'Connexion de l\'administrateur n° {a} depuis une adresse jamais vue : 198.51.100.x',
                          f'Nouveau compte administrateur n° {ma}, créé par le compte n° {a}.',
                          f'Le compte n° {p} reçoit le rôle administrateur, par le compte n° {a}.',
                          '192.168.77.x a tenté'):
        verifier(texte_attendu in alertes, f'message d\'alerte : « {texte_attendu} »')
    for ligne in (f'compte n° {ma} : tous les appareils déconnectés', f'compte n° {ma} : mot de passe changé'):
        verifier(ligne in journal, f'journal : « {ligne} »')
    if hubctl:
        verifier(f'Mot de passe du compte n° {j} réinitialisé sur la machine du hub' in alertes,
                 'réinitialisation sur la machine : numéro du compte dans l\'alerte')
    # L'adresse entière reste visible dans le back-office (tables purgées à part).
    verifier(q("SELECT count(*) FROM login_seen WHERE ip::text LIKE '198.51.100.25%'") == '1',
             'login_seen garde l\'adresse entière de l\'administrateur')
    verifier(int(q("SELECT count(*) FROM user_sessions WHERE ip::text LIKE '198.51.100.2%'")) >= 2,
             'user_sessions garde l\'adresse entière')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, help='mh-backoffice (compilé avec les assainisseurs)')
    ap.add_argument('--hubctl', help='mh-hubctl (compilé avec les assainisseurs)')
    args = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    racine = Path(tempfile.mkdtemp(prefix='essai-journaux-d4-'))
    try:
        jouer(Path(args.c).resolve(), Path(args.hubctl).resolve() if args.hubctl else None, base_url, racine)
    finally:
        if ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_journaux_d4 : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
