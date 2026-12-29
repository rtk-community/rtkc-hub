#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Lien « mot de passe oublié » du hub C, de bout en bout (écarts voulus avec le hub Rust).

Hub C seul, base jetable, faux serveur de courriel local ; rien ne sort de 127.0.0.1.

Vérifie :
  - HUB_PUBLIC_URL absent : le lien du courriel est reconstruit à partir du nom et du port de la
    demande ; un en-tête Host d'une autre forme ne donne ni courriel ni lien en base, avec la même
    réponse 200 ;
  - HUB_PUBLIC_URL réglé : lui seul sert, quel que soit l'en-tête Host ;
  - un lien déjà envoyé ne marche plus après un changement du mot de passe (par le titulaire ou un
    administrateur) ou de l'adresse de courriel (idem), ni après une désactivation du compte, même
    s'il est réactivé ; il reste bon si l'adresse est renvoyée telle quelle, et les liens des autres
    comptes ne sont pas touchés ;
  - une demande de lien qui croise un changement d'adresse ou une désactivation ne laisse pas de
    lien ouvert, et rien ne part à l'ancienne adresse (attentes provoquées par des verrous) ;
  - SMTP_URL sans chiffrement demandé, vers un serveur non local : alerte au démarrage,
    refermée au démarrage qui suit la correction ; mot de passe SMTP ni au journal, ni dans l'alerte.

  tools/base_jetable.sh python3 -I tools/essai_lien_mot_de_passe.py [--c build/mh-backoffice-san]
"""
import argparse
import json
import os
import re
import secrets
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI.parent / 'banc'))
import banc  # noqa: E402

echecs = []
passes = 0
LIEN = re.compile(r'(\S+)/#reinitialiser=([A-Za-z0-9]{40})')


def verifier(nom, ok, detail=''):
    global passes
    print(f"  {'ok   ' if ok else 'ÉCHEC'} {nom}" + (f' : {detail}' if detail and not ok else ''))
    if ok:
        passes += 1
    else:
        echecs.append(nom)


def psql(pg, base, sql):
    p = subprocess.run(['psql', '-X', '-q', '-A', '-t', '-h', '127.0.0.1', '-p', str(pg), '-U', 'postgres',
                        '-d', base, '-v', 'ON_ERROR_STOP=1', '-c', sql],
                       check=True, capture_output=True, text=True, timeout=60)
    return p.stdout.strip()


class Session:
    """Une session psql gardée ouverte : tient un verrou le temps de provoquer un croisement."""

    def __init__(self, pg, base):
        self.p = subprocess.Popen(['psql', '-X', '-q', '-A', '-t', '-h', '127.0.0.1', '-p', str(pg), '-U', 'postgres',
                                   '-d', base, '-v', 'ON_ERROR_STOP=1'],
                                  stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)

    def sql(self, texte):
        self.p.stdin.write(texte + '\n\\echo fait\n')
        self.p.stdin.flush()
        for ligne in self.p.stdout:
            if ligne.strip() == 'fait':
                return
        raise RuntimeError(f'session psql interrompue sur : {texte}')

    def fermer(self):
        self.p.stdin.close()
        self.p.wait(30)
        self.p.stdout.close()


class Essai:
    """Un hub et son faux serveur de courriel, sur une base neuve."""

    def __init__(self, args, st, racine, nom, env):
        self.pg, self.base, self.st, self.n = st['pg_port'], nom, st, 0
        psql(self.pg, 'postgres', f'CREATE DATABASE {nom} OWNER hub')
        self.smtp = banc.FauxSmtp()
        self.port = banc.port_libre()
        dossier = racine / nom
        dossier.mkdir()
        e = banc.env_hub(st, nom, self.port, dossier)
        e.pop('HUB_PUBLIC_URL', None)
        e.update(SMTP_URL=f'smtp://127.0.0.1:{self.smtp.port}', SMTP_FROM='Hub <hub@exemple.invalid>',
                 HUB_TRUSTED_PROXIES='127.0.0.1', HUB_ALLOWED_HOSTS='hub.exemple.invalid,*.maison.lan')
        e.update(env)
        self.hub = banc.Hub('c-' + nom, Path(args.c).resolve(), e, self.port, dossier)
        self.journal = dossier / f'c-{nom}.log'
        self.hub.attendre(120)

    def fermer(self):
        rc = self.hub.arreter()
        texte = self.journal.read_text(errors='replace')
        verifier(f'{self.base} : arrêt propre, journal sans rapport d\'assainisseur', rc == 0
                 and not any(x in texte for x in ('AddressSanitizer', 'runtime error', 'LeakSanitizer')), f'code {rc}')

    def appel(self, methode, chemin, corps, jeton=None, hote=None):
        """Chaque appel vient d'une autre adresse (mandataire déclaré) : quotas par adresse hors sujet."""
        self.n += 1
        brut = json.dumps(corps).encode()
        t = [f'{methode} /api/v1{chemin} HTTP/1.1', f'Host: {hote or f"127.0.0.1:{self.port}"}',
             f'X-Forwarded-For: 192.0.2.{self.n}', 'Content-Type: application/json', f'Content-Length: {len(brut)}']
        if jeton:
            t.append(f'Authorization: Bearer {jeton}')
        r = banc.requete_brute(self.port, '\r\n'.join(t).encode() + b'\r\n\r\n' + brut, 30)
        try:
            return r['statut'], json.loads(r['corps'])
        except ValueError:
            return r['statut'], None

    def compte(self, admin, nom):
        """Compte neuf (un par cas : le quota par compte est hors sujet) ; rend (numéro, mot de passe)."""
        mdp = secrets.token_urlsafe(15)
        s, v = self.appel('POST', '/users', {'username': nom, 'password': mdp, 'role': 'viewer',
                                             'email': f'{nom}@exemple.invalid'}, admin)
        if s != 200:
            raise RuntimeError(f'création du compte {nom} : {s} {v}')
        return v['id'], mdp

    def connexion(self, nom, mdp):
        return self.appel('POST', '/auth/login', {'username': nom, 'password': mdp})

    def oubli(self, nom, hote=None):
        """Demande de lien ; rend (statut, courriels reçus, [(adresse du hub, jeton)])."""
        avant = len(self.smtp.messages)
        s, v = self.appel('POST', '/auth/forgot', {'login': nom}, hote=hote)
        recus = self.smtp.messages[avant:]
        return s, v, len(recus), [x for m in recus for x in LIEN.findall(corps_courriel(m))]

    def ouverts(self, ident):
        return int(psql(self.pg, self.base,
                        f'SELECT count(*) FROM password_resets WHERE user_id = {ident} AND used_at IS NULL'))


    def croiser(self, avant, pendant, action):
        """Lance `action` pendant qu'une session tient les verrous de `avant` ; quand le hub attend,
        joue `pendant` et valide. Rend (le hub a attendu, résultat de l'action)."""
        s, rendu = Session(self.pg, self.base), []
        fil = threading.Thread(target=lambda: rendu.append(action()))
        try:
            s.sql('BEGIN; ' + avant)
            fil.start()
            fin, attend = time.monotonic() + 20, False
            while not attend and fil.is_alive() and time.monotonic() < fin:
                attend = psql(self.pg, self.base, "SELECT count(*) FROM pg_stat_activity WHERE datname = current_database() "
                              "AND usename = 'hub' AND wait_event_type = 'Lock'") != '0'
                time.sleep(0.02)
            s.sql(pendant + ' COMMIT;')
        finally:
            s.fermer()
            if fil.ident:
                fil.join(60)
        return attend, rendu[0] if rendu else None


def corps_courriel(m):
    import email
    import email.policy
    return email.message_from_bytes(m['data'], policy=email.policy.default).get_content()


def adresse_du_lien(e, admin):
    print('Adresse du lien, HUB_PUBLIC_URL absent')
    # (en-tête Host reçu, adresse attendue dans le courriel ; None : aucun lien)
    cas = [
        (f'127.0.0.1:{e.port}', f'http://127.0.0.1:{e.port}'),
        ('192.168.1.7', 'http://192.168.1.7'),
        ('Hub:8080', 'http://hub:8080'),
        ('HUB.exemple.invalid.:8080', 'http://hub.exemple.invalid:8080'),
        ('pi.maison.lan', 'http://pi.maison.lan'),
        ('[::1]:8080', 'http://[::1]:8080'),
        ('hub:80@site.example', None),
        ('[::1]@site.example', None),
        ('[::1]:80@site.example', None),
        ('hub:80:80', None),
        ('hub:', None),
        ('hub:0', None),
        ('hub:65536', None),
        ('hub:80/chemin', None),
        ('hub/chemin', None),
        ('hub#x', None),
        ('134744072', None),
        ('0x08080808', None),
        ('8.8.8.8', None),
    ]
    reponses = set()
    for i, (hote, attendu) in enumerate(cas):
        ident, _ = e.compte(admin, f'hote{i}')
        s, v, n, liens = e.oubli(f'hote{i}', hote)
        reponses.add((s, json.dumps(v, sort_keys=True)))
        if attendu:
            verifier(f'Host « {hote} » : lien vers {attendu}', n == 1 and [a for a, _ in liens] == [attendu], str(liens and liens[0][0]))
        else:
            verifier(f'Host « {hote} » : ni courriel, ni lien en base', n == 0 and e.ouverts(ident) == 0,
                     f'{n} courriel(s), {[a for a, _ in liens]}')
    verifier('même réponse 200 dans tous les cas', len(reponses) == 1 and next(iter(reponses))[0] == 200, str(reponses))


def liens_annules(e, admin):
    print('Liens annulés')
    neuf = 'nouveau-mot-de-passe'

    def prendre(nom):
        s, _, _, liens = e.oubli(nom)
        if s != 200 or len(liens) != 1:
            raise RuntimeError(f'lien non reçu pour {nom} : {s} {len(liens)}')
        return liens[0][1]

    def refuse(nom, quoi, lien, mdp):
        s, v = e.appel('POST', '/auth/reset', {'token': lien, 'password': 'mot-de-passe-du-lien'})
        verifier(f'{quoi} : ancien lien refusé (400), mot de passe du compte inchangé',
                 s == 400 and 'lien invalide' in json.dumps(v, ensure_ascii=False) and e.connexion(nom, mdp)[0] == 200,
                 f'{s} {v}')

    _, mdp_t = e.compte(admin, 'temoin')
    lien_t = prendre('temoin')

    _, mdp = e.compte(admin, 'titulaire')
    jeton = e.connexion('titulaire', mdp)[1]['token']
    lien = prendre('titulaire')
    s, _ = e.appel('POST', '/me/password', {'current': 'pas-le-bon-mot', 'new': neuf}, jeton)
    ident = psql(e.pg, e.base, "SELECT id FROM users WHERE username = 'titulaire'")
    verifier('changement refusé (mauvais mot de passe) : lien gardé', s == 400 and e.ouverts(ident) == 1, str(s))
    s, _ = e.appel('POST', '/me/password', {'current': mdp, 'new': neuf}, jeton)
    verifier('le titulaire change son mot de passe : 200', s == 200, str(s))
    refuse('titulaire', 'mot de passe changé par le titulaire', lien, neuf)

    ident, mdp = e.compte(admin, 'parladmin')
    lien = prendre('parladmin')
    s, _ = e.appel('PATCH', f'/users/{ident}', {'password': neuf}, admin)
    verifier('un administrateur change le mot de passe : 200', s == 200, str(s))
    refuse('parladmin', 'mot de passe changé par un administrateur', lien, neuf)

    ident, mdp = e.compte(admin, 'adresse')
    lien = prendre('adresse')
    s, _ = e.appel('PATCH', f'/users/{ident}', {'email': 'juste@exemple.invalid'}, admin)
    verifier('un administrateur corrige l\'adresse : 200', s == 200 and psql(
        e.pg, e.base, f'SELECT email FROM users WHERE id = {ident}') == 'juste@exemple.invalid', str(s))
    refuse('adresse', 'adresse corrigée par un administrateur', lien, mdp)

    ident, mdp = e.compte(admin, 'monadresse')
    jeton = e.connexion('monadresse', mdp)[1]['token']
    lien = prendre('monadresse')
    s, _ = e.appel('PATCH', '/me/channels', {'email': 'autre@exemple.invalid', 'current_password': mdp}, jeton)
    verifier('le titulaire change son adresse : 200', s == 200, str(s))
    refuse('monadresse', 'adresse changée par le titulaire', lien, mdp)

    ident, mdp = e.compte(admin, 'suspendu')
    lien = prendre('suspendu')
    s1, _ = e.appel('PATCH', f'/users/{ident}', {'disabled': True}, admin)
    s2, _ = e.appel('PATCH', f'/users/{ident}', {'disabled': False}, admin)
    verifier('un administrateur désactive puis réactive le compte : 200', (s1, s2) == (200, 200), f'{s1} {s2}')
    refuse('suspendu', 'compte désactivé puis réactivé', lien, mdp)

    ident, mdp = e.compte(admin, 'pareil')
    lien = prendre('pareil')
    s, _ = e.appel('PATCH', f'/users/{ident}', {'email': 'pareil@exemple.invalid', 'role': 'viewer'}, admin)
    verifier('adresse renvoyée telle quelle : lien gardé', s == 200 and e.ouverts(ident) == 1, str(s))
    for nom, l in (('pareil', lien), ('temoin', lien_t)):
        s, _ = e.appel('POST', '/auth/reset', {'token': l, 'password': neuf})
        verifier(f'compte « {nom} », non concerné : son lien marche toujours', s == 200 and e.connexion(nom, neuf)[0] == 200,
                 str(s))


def croisements(e, admin):
    print('Demande de lien qui croise un changement du compte')
    # Le changement est validé pendant que la demande attend d'inscrire son lien.
    for nom, quoi, sql in (('croise1', 'adresse changée', "email = 'ailleurs@exemple.invalid'"),
                           ('croise2', 'compte désactivé', 'disabled = true')):
        ident, _ = e.compte(admin, nom)
        attend, r = e.croiser('LOCK TABLE password_resets IN SHARE MODE;',
                              f'UPDATE users SET {sql} WHERE id = {ident};', lambda n=nom: e.oubli(n))
        verifier(f'{quoi} pendant la demande : 200, ni courriel, ni lien en base',
                 attend and r is not None and r[0] == 200 and r[2] == 0 and e.ouverts(ident) == 0,
                 f'attente {attend}, courriels {r and r[2]}, liens ouverts {e.ouverts(ident)}')
    # Le lien est validé pendant que le changement attend le compte.
    for nom, quoi, corps in (('croise3', 'changement d\'adresse', {'email': 'ailleurs@exemple.invalid'}),
                             ('croise4', 'désactivation', {'disabled': True})):
        ident, _ = e.compte(admin, nom)
        attend, r = e.croiser('INSERT INTO password_resets (user_id, token_hash, expires_at) '
                              f"SELECT id, 'croise-{nom}', now() + interval '30 minutes' FROM users WHERE id = {ident} FOR SHARE;",
                              '', lambda i=ident, k=corps: e.appel('PATCH', f'/users/{i}', k, admin))
        verifier(f'lien inscrit pendant « {quoi} » : 200, lien annulé',
                 attend and r is not None and r[0] == 200 and e.ouverts(ident) == 0,
                 f'attente {attend}, réponse {r and r[0]}, liens ouverts {e.ouverts(ident)}')


def courriel_en_clair(args, e):
    """Le même hub relancé avec d'autres SMTP_URL (noms en .invalid : rien n'est envoyé)."""
    print('SMTP_URL sans chiffrement')
    alertes = "SELECT coalesce(string_agg(level || ' ' || key, ' '), '') FROM alerts WHERE key LIKE 'securite:demarrage:%' AND resolved_at IS NULL"
    for url, attendu in (('smtp://u:mdp-smtp-essai@smtp.exemple.invalid:587', 'warning securite:demarrage:courriel-starttls'),
                         ('smtp://u:mdp-smtp-essai@smtp.exemple.invalid:587?tls=none', 'warning securite:demarrage:courriel-clair'),
                         ('smtp://smtp.exemple.invalid', 'warning securite:demarrage:courriel-clair'),
                         ('smtp://u:mdp-smtp-essai@smtp.exemple.invalid:587?tls=opportunistic', 'warning securite:demarrage:courriel-starttls'),
                         ('smtp://smtp.exemple.invalid?tls=opportunistic', 'warning securite:demarrage:courriel-clair'),
                         ('smtp://u:mdp-smtp-essai@smtp.exemple.invalid:587?tls=required', '')):
        e.hub.arreter()
        e.hub = banc.Hub('c-' + e.base, Path(args.c).resolve(), dict(e.hub.env, SMTP_URL=url), e.port, e.hub.racine)
        e.hub.attendre(120)
        ouvertes = psql(e.pg, e.base, alertes)
        verifier(f'{url.replace("mdp-smtp-essai", "…")} : {attendu or "aucune alerte"}', ouvertes == attendu, ouvertes)
        verifier('  mot de passe SMTP absent du journal et des alertes', 'mdp-smtp-essai' not in e.journal.read_text(errors='replace')
                 and psql(e.pg, e.base, "SELECT count(*) FROM alerts WHERE message LIKE '%mdp-smtp-essai%'") == '0')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', default=str(ICI.parent / 'build' / 'mh-backoffice-san'))
    args = ap.parse_args()
    m = re.match(r'postgres://postgres@127\.0\.0\.1:(\d+)/postgres', os.environ.get('MH_PUB_DB_URL', ''))
    if not m:
        sys.exit('essai_lien_mot_de_passe : à lancer par tools/base_jetable.sh (MH_PUB_DB_URL absent)')
    racine = Path(tempfile.mkdtemp(prefix='essai-lien-mdp.'))
    st = {'pg_port': int(m.group(1)), 'port_ferme': banc.port_libre(), 'hub_db_password': 'sans-objet',
          'jwt_secret': secrets.token_urlsafe(48), 'admin_password': secrets.token_urlsafe(18),
          'mapi_password': secrets.token_urlsafe(18)}
    psql(st['pg_port'], 'postgres', 'CREATE ROLE hub LOGIN')
    try:
        e = Essai(args, st, racine, 'sans_adresse', {})
        try:
            admin = e.connexion('admin', st['admin_password'])[1]['token']
            adresse_du_lien(e, admin)
            liens_annules(e, admin)
            croisements(e, admin)
            courriel_en_clair(args, e)
        finally:
            e.fermer()
        print('HUB_PUBLIC_URL réglé')
        e = Essai(args, st, racine, 'avec_adresse', {'HUB_PUBLIC_URL': 'https://hub.exemple.invalid/'})
        try:
            admin = e.connexion('admin', st['admin_password'])[1]['token']
            for i, hote in enumerate(('192.168.1.7', 'hub:80@site.example')):
                e.compte(admin, f'regle{i}')
                s, _, n, liens = e.oubli(f'regle{i}', hote)
                verifier(f'Host « {hote} » : lien vers l\'adresse réglée', s == 200 and n == 1
                         and [a for a, _ in liens] == ['https://hub.exemple.invalid'], str(n))
        finally:
            e.fermer()
    finally:
        shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_lien_mot_de_passe : {passes} vérifications passées, {len(echecs)} échec(s)'
          + (' : ' + ', '.join(echecs) if echecs else ''))
    sys.exit(1 if echecs else 0)


if __name__ == '__main__':
    main()
