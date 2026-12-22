#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Mot de passe généré au premier démarrage du hub C, de bout en bout (audit de conservation,
écart G3, décision D5 du propriétaire du 08/12/2026).

Le hub C démarre sur une base VIDE, sans ADMIN_PASSWORD, sur 127.0.0.1. On vérifie que :

  1. le mot de passe généré est dans son fichier privé (0600, 20 caractères), et que ce mot de
     passe n'apparaît NI dans le journal du hub (sortie d'erreur, niveau debug) NI dans la base ;
  2. un mauvais mot de passe laisse le fichier en place ;
  3. la première connexion réussie de « admin » efface le fichier ;
  4. un redémarrage sur la même base ne recrée rien ;
  5. avec ADMIN_PASSWORD, aucun fichier n'est écrit et ce mot de passe ne sort pas non plus ;
  6. si le fichier ne peut pas être écrit, le hub refuse de démarrer et ne crée AUCUN compte
     (jamais de compte « admin » dont personne ne connaît le mot de passe) ;
  7. HUB_ADMIN_PASSWORD_FILE doit être un chemin absolu.

Lancé par « make essai-premier-mdp » sous tools/base_jetable.sh (base PostgreSQL jetable, adresse
dans MH_PUB_DB_URL). Rien ne sort de la machine ; tous les secrets sont factices.
"""
import argparse
import json
import os
import re
import shutil
import signal
import socket
import stat
import subprocess
import sys
import tempfile
import time
import urllib.parse
from pathlib import Path

ICI = Path(__file__).resolve().parent
DEPOT = ICI.parent.parent.parent
sys.path.insert(0, str(ICI))
import donnees_hub  # noqa: E402  (migrations et fichiers servis : crates/hub, puis c/rtkc-hub)
ALPHABET = r'[A-HJ-NP-Za-km-z2-9]{20}'
ADMIN_FACTICE = 'MotDePasseAdminFactice-0001'
ECHECS = []


def verifier(cond, quoi):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi)
    if not cond:
        ECHECS.append(quoi)


def pg_bin():
    d = os.environ.get('PG_BIN')
    if d:
        return Path(d)
    c = sorted(Path('/usr/lib/postgresql').glob('*/bin'), key=lambda p: int(p.parent.name))
    if not c:
        sys.exit('PostgreSQL absent (PG_BIN)')
    return c[-1]


def port_libre():
    with socket.socket() as s:
        s.bind(('127.0.0.1', 0))
        return s.getsockname()[1]


def url_pour(base_url, db):
    u = urllib.parse.urlsplit(base_url)
    return urllib.parse.urlunsplit((u.scheme, u.netloc, '/' + db, u.query, ''))


def psql(base_url, db, sql):
    u = urllib.parse.urlsplit(base_url)
    r = subprocess.run([str(pg_bin() / 'psql'), '-X', '-h', u.hostname, '-p', str(u.port), '-U', u.username,
                        '-d', db, '-v', 'ON_ERROR_STOP=1', '-Atqc', sql], capture_output=True, timeout=60)
    if r.returncode != 0:
        raise RuntimeError('psql : ' + r.stderr.decode(errors='replace'))
    return r.stdout.decode().strip()


def copie_base(base_url, db):
    u = urllib.parse.urlsplit(base_url)
    r = subprocess.run([str(pg_bin() / 'pg_dump'), '-h', u.hostname, '-p', str(u.port), '-U', u.username,
                        '--inserts', db], capture_output=True, timeout=120)
    if r.returncode != 0:
        raise RuntimeError('pg_dump : ' + r.stderr.decode(errors='replace'))
    return r.stdout.decode(errors='replace')


def requete(port, methode, chemin, corps=None):
    data = b'' if corps is None else json.dumps(corps).encode()
    tete = f'{methode} {chemin} HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n'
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
    return int(m.group(1)) if m else 0


class Hub:
    def __init__(self, binaire, base_url, db, racine, extra):
        self.port = port_libre()
        ferme = port_libre()
        racine.mkdir(parents=True, exist_ok=True)
        env = {
            'PATH': '/usr/bin:/bin', 'HOME': str(racine), 'LANG': 'C.UTF-8',
            'DATABASE_URL': url_pour(base_url, db),
            'JWT_SECRET': 'secret-jwt-factice-pour-essai-0123456789abcdef',
            'MAPI_PASSWORD': 'mapi-factice',
            'CASTER_HOST': '127.0.0.1', 'CASTER_PORT': str(ferme), 'CASTER_ADM_PORT': str(ferme),
            'UPSTREAM_HOST': '127.0.0.1', 'UPSTREAM_PORT': str(ferme),
            'HUB_BIND': f'127.0.0.1:{self.port}', 'WG_ENABLE': '0', 'VBS_ENABLE': '0',
            'SURVEY_DOWNLOAD': '0', 'ANTHROPIC_API_URL': f'http://127.0.0.1:{ferme}',
            'HUB_STATION_HTTP': 'loopback', 'MH_LOG': 'debug',
            'MH_MIGRATIONS_DIR': str(donnees_hub.migrations()),
            'MH_STATIC_DIR': str(donnees_hub.statique()),
            'MH_CHARTE_CSS': str(DEPOT / 'crates' / 'charte' / 'charte.css'),
            'MH_MANUEL_DIR': str(DEPOT / 'docs' / 'manuel'),
            'ASAN_OPTIONS': 'detect_leaks=1:abort_on_error=1',
            'UBSAN_OPTIONS': 'print_stacktrace=1:halt_on_error=1',
            # Mode démonstration (allumé par défaut dans un vrai hub) : éteint pour les essais, qui
            # supposent un hub vide ; l'essai du mode démo le rallume par extra {'MH_MODE_DEMO': '1'}.
            'MH_MODE_DEMO': '0',
            # Fond de carte éteint : aucun essai ne contacte OpenFreeMap (essai_fond_carte.py a un faux amont).
            'MH_FOND_CARTE_DEFAUT': '0',
        }
        for cle, nom in [('CASTER_CONFIG_DIR', 'caster'), ('HUB_ARCHIVE_DIR', 'archive'),
                         ('HUB_DECIPEDE_DIR', 'decipede'), ('HUB_UPDATES_DIR', 'updates'),
                         ('HUB_TLS_DIR', 'tls'), ('SURVEY_DIR', 'survey'), ('WG_DIR', 'wg'),
                         ('VBS_CONFIG_DIR', 'vbs')]:
            (racine / nom).mkdir(parents=True, exist_ok=True)
            env[cle] = str(racine / nom)
        for cle, nom in [('SOURCETABLE_HEADER', 'header'), ('BLOCKLIST_BASE', 'blocklist')]:
            (racine / nom).write_text('')
            env[cle] = str(racine / nom)
        env.update(extra)
        # Même configuration pour un outil lancé à côté du hub (mh-hubctl).
        self.env_hubctl = dict(env)
        self.chemin_journal = racine / f'hub-{self.port}.log'
        self.journal = self.chemin_journal.open('wb')
        self.p = subprocess.Popen([str(binaire)], env=env, cwd=racine, stdout=self.journal,
                                  stderr=subprocess.STDOUT)

    def attendre(self, delai=120):
        """True quand le hub répond ; False s'il s'est arrêté avant."""
        fin = time.time() + delai
        while time.time() < fin:
            if self.p.poll() is not None:
                return False
            try:
                if requete(self.port, 'GET', '/health'):
                    return True
            except OSError:
                pass
            time.sleep(0.1)
        raise RuntimeError('hub injoignable, voir ' + str(self.chemin_journal))

    def arreter(self):
        if self.p.poll() is None:
            self.p.send_signal(signal.SIGTERM)
            try:
                self.p.wait(timeout=30)
            except subprocess.TimeoutExpired:
                self.p.kill()
                self.p.wait(timeout=5)
        self.journal.close()
        return self.p.returncode

    def texte(self):
        return self.chemin_journal.read_text(errors='replace')


def sans_rapport_assainisseur(texte, quoi):
    for m in ('AddressSanitizer', 'LeakSanitizer', 'runtime error:'):
        verifier(m not in texte, f'{quoi} : aucun rapport « {m} »')


def genere(binaire, base_url, racine):
    print('== 1 à 4 : mot de passe généré (pas d\'ADMIN_PASSWORD)')
    psql(base_url, 'postgres', 'CREATE DATABASE essai_genere')
    fichier = racine / 'a' / 'tls' / 'admin-premier-mot-de-passe'
    h = Hub(binaire, base_url, 'essai_genere', racine / 'a', {})
    mdp = None
    try:
        verifier(h.attendre(), 'le hub démarre sur une base vide')
        verifier(fichier.is_file() and not fichier.is_symlink(), f'le fichier {fichier.name} existe dans HUB_TLS_DIR')
        if fichier.is_file():
            st = fichier.lstat()
            verifier(stat.S_IMODE(st.st_mode) == 0o600, 'droits du fichier : 0600')
            verifier(st.st_uid == os.geteuid(), 'le fichier appartient au compte du service')
            contenu = fichier.read_text()
            verifier(re.fullmatch(ALPHABET + r'\n', contenu) is not None,
                     'contenu : 20 caractères de l\'alphabet sans ambiguïté, puis un saut de ligne')
            mdp = contenu.strip()
        journal = h.texte()
        verifier('compte « admin » créé' in journal, 'le journal annonce la création du compte')
        verifier(str(fichier) in journal, 'le journal donne le chemin du fichier')
        verifier('affiché une seule fois' not in journal, 'l\'ancien message « affiché une seule fois » a disparu')
        if mdp:
            verifier(mdp not in journal, 'le mot de passe n\'est PAS dans le journal du hub')
            verifier(requete(h.port, 'POST', '/api/v1/auth/login', {'username': 'admin', 'password': mdp + 'x'}) == 401,
                     'mauvais mot de passe : refusé (401)')
            verifier(fichier.is_file(), 'après un refus, le fichier est toujours là')
            verifier(requete(h.port, 'POST', '/api/v1/auth/login', {'username': 'admin', 'password': mdp}) == 200,
                     'le mot de passe du fichier ouvre le compte « admin » (200)')
            verifier(not fichier.exists() and not fichier.is_symlink(), 'première connexion réussie : fichier effacé')
            verifier(requete(h.port, 'POST', '/api/v1/auth/login', {'username': 'admin', 'password': mdp}) == 200,
                     'une seconde connexion marche encore, sans fichier')
    finally:
        code = h.arreter()
    verifier(code == 0, f'arrêt propre du hub (code {code})')
    journal = h.texte()
    sans_rapport_assainisseur(journal, 'journal')
    if mdp:
        verifier(mdp not in journal, 'après l\'arrêt, le mot de passe n\'est toujours pas dans le journal')
        verifier('mot de passe du premier démarrage effacé' in journal, 'le journal dit que le fichier est effacé')
        base = copie_base(base_url, 'essai_genere')
        verifier(len(base) > 10000 and 'error_reports' in base, 'copie complète de la base obtenue')
        verifier(mdp not in base, 'le mot de passe n\'est PAS dans la base (copie complète)')
    # Redémarrage sur la même base : rien n'est recréé.
    h = Hub(binaire, base_url, 'essai_genere', racine / 'a', {})
    try:
        verifier(h.attendre(), 'le hub redémarre sur la même base')
        verifier(not fichier.exists(), 'redémarrage : aucun fichier recréé')
        verifier(psql(base_url, 'essai_genere', "SELECT count(*) FROM users WHERE role = 'admin'") == '1',
                 'toujours un seul administrateur')
    finally:
        code = h.arreter()
    verifier(code == 0, f'arrêt propre après le redémarrage (code {code})')
    sans_rapport_assainisseur(h.texte(), 'journal du redémarrage')


def donne(binaire, base_url, racine):
    print('== 5 : ADMIN_PASSWORD donné')
    psql(base_url, 'postgres', 'CREATE DATABASE essai_donne')
    fichier = racine / 'b' / 'tls' / 'admin-premier-mot-de-passe'
    h = Hub(binaire, base_url, 'essai_donne', racine / 'b', {'ADMIN_PASSWORD': ADMIN_FACTICE})
    try:
        verifier(h.attendre(), 'le hub démarre')
        verifier(not fichier.exists(), 'aucun fichier de mot de passe écrit')
        verifier(requete(h.port, 'POST', '/api/v1/auth/login', {'username': 'admin', 'password': ADMIN_FACTICE}) == 200,
                 'ADMIN_PASSWORD ouvre le compte')
    finally:
        code = h.arreter()
    journal = h.texte()
    verifier(code == 0, f'arrêt propre (code {code})')
    verifier(ADMIN_FACTICE not in journal, 'ADMIN_PASSWORD n\'est pas dans le journal')
    verifier(ADMIN_FACTICE not in copie_base(base_url, 'essai_donne'), 'ADMIN_PASSWORD n\'est pas dans la base')
    sans_rapport_assainisseur(journal, 'journal')


def impossible(binaire, base_url, racine):
    print('== 6 : fichier impossible à écrire')
    psql(base_url, 'postgres', 'CREATE DATABASE essai_refus')
    (racine / 'c').mkdir(parents=True)
    bouchon = racine / 'c' / 'pas-un-dossier'
    bouchon.write_text('')
    h = Hub(binaire, base_url, 'essai_refus', racine / 'c',
            {'HUB_ADMIN_PASSWORD_FILE': str(bouchon / 'mdp')})
    try:
        verifier(h.attendre() is False, 'le hub refuse de démarrer')
    finally:
        code = h.arreter()
    journal = h.texte()
    verifier(code == 1, f'code de sortie 1 (obtenu : {code})')
    verifier('fichier du mot de passe du premier démarrage' in journal, 'le journal dit pourquoi')
    verifier(psql(base_url, 'essai_refus', 'SELECT count(*) FROM users') == '0',
             'aucun compte créé (pas de compte « admin » au mot de passe inconnu)')
    verifier(re.search(r'(?<![A-Za-z0-9/_.-])' + ALPHABET + r'(?![A-Za-z0-9/_.-])', journal) is None,
             'aucun mot de 20 caractères de l\'alphabet des mots de passe dans le journal')
    sans_rapport_assainisseur(journal, 'journal')
    print('== 7 : HUB_ADMIN_PASSWORD_FILE relatif')
    psql(base_url, 'postgres', 'CREATE DATABASE essai_relatif')
    h = Hub(binaire, base_url, 'essai_relatif', racine / 'd', {'HUB_ADMIN_PASSWORD_FILE': 'relatif/mdp'})
    try:
        verifier(h.attendre() is False, 'le hub refuse de démarrer')
    finally:
        code = h.arreter()
    verifier(code != 0 and 'HUB_ADMIN_PASSWORD_FILE : chemin absolu attendu' in h.texte(),
             'message « chemin absolu attendu »')
    verifier(psql(base_url, 'essai_relatif', "SELECT to_regclass('public.users') IS NULL") == 't',
             'la base n\'a pas été touchée')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, help='mh-backoffice (compilé avec les assainisseurs)')
    ap.add_argument('--garder', action='store_true', help='garder le dossier de travail')
    args = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    binaire = Path(args.c).resolve()
    racine = Path(tempfile.mkdtemp(prefix='essai-premier-mdp-'))
    try:
        genere(binaire, base_url, racine)
        donne(binaire, base_url, racine)
        impossible(binaire, base_url, racine)
    finally:
        if args.garder or ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_premier_mdp : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
