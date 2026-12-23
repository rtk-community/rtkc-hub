#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Essai du second lot de durcissement du hub C, sur 127.0.0.1.

Lance le hub C seul sur une base PostgreSQL jetable (tools/base_jetable.sh), puis vérifie :

  A1. changer SON courriel (PATCH /me/channels) exige le mot de passe actuel : refus sans mot de
      passe ou avec un mauvais, rien n'est changé ; accepté avec le bon, noté dans moderation_log
      (« email_changed », sans l'adresse) ; renvoyer la même adresse, ou ne changer que Telegram et
      le webhook, ne demande rien ; un administrateur qui modifie un AUTRE compte n'est pas concerné ;
  A2. la double vérification (TOTP) ne se remplace ni ne se retire avec la seule session : il faut
      le mot de passe (remplacement), et le mot de passe plus un code (retrait) ;
  A3. « Se déconnecter » révoque la session ET le jeton (JWT) rendu à la connexion : par cookie, par
      jeton seul, après un changement de mot de passe ; les autres appareils restent connectés ;
      fermer un appareil depuis « Mon compte » fait aussi tomber son jeton ; un jeton d'avant (sans
      session) reste accepté jusqu'à son échéance ;
  F6. fichiers d'état écrits d'un seul coup : un lien symbolique posé d'avance sous l'ancien nom
      temporaire fixe (« actif.tmp », « peers.tmp ») n'est plus suivi (la cible garde son contenu),
      le fichier final est un vrai fichier, aucun fichier temporaire ne reste ;
  journal sans mot de passe ni rapport d'assainisseur.

  tools/base_jetable.sh python3 -I tools/essai_durcissement2.py [--c build/mh-backoffice-san]
"""
import argparse
import base64
import hashlib
import hmac
import json
import os
import re
import secrets
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI.parent / 'banc'))
import banc  # noqa: E402

echecs = []
passes = 0
COOKIE = 'rtkc_hub_session'


def verifier(nom, ok, detail=''):
    global passes
    print(f"  {'ok   ' if ok else 'ÉCHEC'} {nom}" + (f' : {detail}' if detail and not ok else ''))
    if ok:
        passes += 1
    else:
        echecs.append(nom)


def appel(port, methode, chemin, jeton=None, corps=None, cookie=None):
    """(statut, JSON ou None, cookie de session posé ou None)."""
    tetes = {'Content-Type': 'application/json'} if corps is not None else {}
    if jeton:
        tetes['Authorization'] = f'Bearer {jeton}'
    if cookie:
        tetes['Cookie'] = f'{COOKIE}={cookie}'
    req = urllib.request.Request(f'http://127.0.0.1:{port}{chemin}', method=methode, headers=tetes,
                                 data=None if corps is None else json.dumps(corps).encode())
    try:
        with urllib.request.urlopen(req, timeout=30) as r:
            brut, statut, ents = r.read(), r.status, r.headers
    except urllib.error.HTTPError as e:
        brut, statut, ents = e.read(), e.code, e.headers
    pose = None
    for v in ents.get_all('Set-Cookie') or []:
        m = re.match(rf'{COOKIE}=([^;]*)', v)
        if m and m.group(1):
            pose = m.group(1)
    try:
        return statut, json.loads(brut), pose
    except ValueError:
        return statut, None, pose


def connexion(port, nom, mdp, totp=None):
    corps = {'username': nom, 'password': mdp}
    if totp:
        corps['totp'] = totp
    statut, v, pose = appel(port, 'POST', '/api/v1/auth/login', corps=corps)
    if statut != 200:
        raise RuntimeError(f'connexion refusée ({statut})')
    return v['token'], pose


def psql(pg_port, sql):
    p = subprocess.run(['psql', '-X', '-q', '-At', '-h', '127.0.0.1', '-p', str(pg_port), '-U', 'postgres',
                        '-d', 'essai', '-v', 'ON_ERROR_STOP=1', '-c', sql], capture_output=True, timeout=60,
                       check=True)
    return p.stdout.decode().strip()


def message(v):
    return json.dumps(v, ensure_ascii=False) if v is not None else ''


def b64u(b):
    return base64.urlsafe_b64encode(b).rstrip(b'=').decode()


def charge(jeton):
    """Charge utile (JSON) d'un jeton JWT."""
    p = jeton.split('.')[1]
    return json.loads(base64.urlsafe_b64decode(p + '=' * (-len(p) % 4)))


def jwt_sans_session(secret, sub, nom, role, gen):
    """Jeton « d'avant » : même forme que celui du hub, sans le champ de session."""
    tete = b64u(b'{"typ":"JWT","alg":"HS256"}')
    corps = b64u(json.dumps({'sub': sub, 'name': nom, 'role': role, 'exp': int(time.time()) + 3600, 'gen': gen},
                            separators=(',', ':')).encode())
    sig = hmac.new(secret.encode(), f'{tete}.{corps}'.encode(), hashlib.sha256).digest()
    return f'{tete}.{corps}.{b64u(sig)}'


def totp(secret_b32, pas=None):
    cle = base64.b32decode(secret_b32 + '=' * (-len(secret_b32) % 8))
    pas = int(time.time()) // 30 if pas is None else pas
    h = hmac.new(cle, struct.pack('>Q', pas), hashlib.sha1).digest()
    o = h[-1] & 15
    return f'{(struct.unpack(">I", h[o:o + 4])[0] & 0x7fffffff) % 1000000:06d}'


def moi(port, jeton=None, cookie=None, par_adresse=False):
    if par_adresse:
        return appel(port, 'GET', f'/api/v1/me?token={jeton}')[0]
    return appel(port, 'GET', '/api/v1/me', jeton, cookie=cookie)[0]


def essais(args, st, racine):
    port = banc.port_libre()
    env = banc.env_hub(st, 'essai', port, racine)
    env.update({'WG_ENABLE': '1', 'WG_ENDPOINT': 'hub.exemple.invalid:51820', 'WG_SUBNET': '10.88.0'})
    # F6, avant le démarrage : liens posés d'avance sous les anciens noms temporaires fixes. L'ancien
    # code ouvrait « actif.tmp » et « peers.tmp » en suivant les liens : il écrivait dans la cible.
    vbs, wg, caster = Path(env['VBS_CONFIG_DIR']), Path(env['WG_DIR']), Path(env['CASTER_CONFIG_DIR'])
    victimes = {}
    for nom, lien in (('victime-vbs', vbs / 'actif.tmp'), ('victime-wg', wg / 'peers.tmp')):
        v = racine / nom
        v.write_text('contenu à ne pas toucher\n')
        lien.symlink_to(v)
        victimes[nom] = v
    (wg / 'server.pub').write_text('SERVEUR-cle-publique-d-essai-du-banc-44car==\n')
    hub = banc.Hub('c-durcissement2', Path(args.c).resolve(), env, port, racine)
    pg = st['pg_port']
    secrets_vus = [st['admin_password']]
    rc = 1
    try:
        hub.attendre(120)
        admin, _ = connexion(port, 'admin', st['admin_password'])
        mdp = {}
        ids = {}
        for role, nom in (('owner', 'essai-proprio'), ('viewer', 'essai-lecteur'), ('operator', 'essai-operateur')):
            mdp[nom] = secrets.token_urlsafe(18)
            secrets_vus.append(mdp[nom])
            s, v, _ = appel(port, 'POST', '/api/v1/users', admin, {'username': nom, 'password': mdp[nom], 'role': role})
            if s != 200:
                raise RuntimeError(f'compte {nom} non créé ({s} {message(v)})')
            ids[nom] = v['id']

        # ------------------------------------------------------------------ A1
        print('A1. Changer son courriel exige le mot de passe actuel')
        C = '/api/v1/me/channels'
        jp, _ = connexion(port, 'essai-proprio', mdp['essai-proprio'])
        uid = ids['essai-proprio']

        def courriel():
            return psql(pg, f"SELECT COALESCE(email, '') FROM users WHERE id = {uid}")

        def notes():
            return int(psql(pg, f"SELECT count(*) FROM moderation_log WHERE action = 'email_changed' AND target = '{uid}'"))

        s, v, _ = appel(port, 'PATCH', C, jp, {'email': 'voleur@exemple.invalid'})
        verifier('sans mot de passe : 400, raison claire', s == 400 and 'mot de passe actuel requis' in message(v),
                 f'{s} {message(v)}')
        verifier('sans mot de passe : courriel inchangé, rien de noté', courriel() == '' and notes() == 0, courriel())
        s, v, _ = appel(port, 'PATCH', C, jp, {'email': 'voleur@exemple.invalid', 'telegram_chat_id': '42'})
        verifier('refus entier : Telegram n\'est pas changé non plus', s == 400
                 and psql(pg, f"SELECT COALESCE(telegram_chat_id, '') FROM users WHERE id = {uid}") == '', message(v))
        s, v, _ = appel(port, 'PATCH', C, jp, {'email': 'voleur@exemple.invalid', 'current_password': ''})
        verifier('mot de passe vide : 400', s == 400 and 'mot de passe actuel requis' in message(v), f'{s} {message(v)}')
        s, v, _ = appel(port, 'PATCH', C, jp, {'email': 'voleur@exemple.invalid', 'current_password': 'pas-le-bon-mot'})
        verifier('mauvais mot de passe : 400 « mot de passe incorrect », courriel inchangé',
                 s == 400 and 'mot de passe incorrect' in message(v) and courriel() == '', f'{s} {message(v)}')
        s, v, _ = appel(port, 'PATCH', C, jp, {'email': 'voleur@exemple.invalid',
                                               'current_password': st['admin_password']})
        verifier('mot de passe d\'un autre compte : 400', s == 400 and courriel() == '', f'{s} {message(v)}')
        s, v, _ = appel(port, 'PATCH', C, jp, {'email': 'pas-une-adresse', 'current_password': mdp['essai-proprio']})
        verifier('adresse invalide : 400 comme avant', s == 400 and 'adresse de courriel invalide' in message(v), message(v))
        s, v, _ = appel(port, 'PATCH', C, jp, {'email': '  proprio@exemple.invalid ', 'current_password': mdp['essai-proprio']})
        verifier('bon mot de passe : 200, courriel changé (espaces retirés)', s == 200
                 and v['email'] == 'proprio@exemple.invalid' and courriel() == 'proprio@exemple.invalid', f'{s} {message(v)}')
        ligne = psql(pg, "SELECT actor || '|' || target || '|' || details::text FROM moderation_log "
                         f"WHERE action = 'email_changed' AND target = '{uid}'")
        verifier('changement noté dans moderation_log, sans l\'adresse', ligne == f'{uid}|{uid}|{{}}', ligne)
        s, v, _ = appel(port, 'PATCH', C, jp, {'email': 'proprio@exemple.invalid', 'telegram_chat_id': '42',
                                               'webhook_url': 'https://exemple.invalid/w'})
        verifier('même adresse renvoyée (formulaire de Vigie) : aucun mot de passe demandé, canaux enregistrés',
                 s == 200 and v['telegram_chat_id'] == '42' and v['webhook_url'] == 'https://exemple.invalid/w'
                 and notes() == 1, f'{s} {message(v)}')
        s, v, _ = appel(port, 'PATCH', C, jp, {'telegram_chat_id': '43'})
        verifier('Telegram seul : aucun mot de passe demandé', s == 200 and v['telegram_chat_id'] == '43'
                 and v['email'] == 'proprio@exemple.invalid', f'{s} {message(v)}')
        s, v, _ = appel(port, 'PATCH', C, jp, {'email': ''})
        verifier('vider son courriel sans mot de passe : 400, courriel gardé', s == 400
                 and courriel() == 'proprio@exemple.invalid', f'{s} {message(v)}')
        s, v, _ = appel(port, 'PATCH', C, jp, {'email': '', 'current_password': mdp['essai-proprio']})
        verifier('vider son courriel avec le mot de passe : 200, noté', s == 200 and v['email'] is None
                 and courriel() == '' and notes() == 2, f'{s} {message(v)}')
        s, v, _ = appel(port, 'PATCH', C, jp, {'email': ''})
        verifier('courriel déjà vide renvoyé vide : rien à faire, 200', s == 200 and notes() == 2, f'{s} {message(v)}')
        s, v, _ = appel(port, 'PATCH', C, jp, ['44', None, 'liste@exemple.invalid'])
        verifier('forme liste sans mot de passe : même refus', s == 400 and 'mot de passe actuel requis' in message(v)
                 and courriel() == '', f'{s} {message(v)}')
        s, v, _ = appel(port, 'PATCH', f'/api/v1/users/{uid}', admin, {'email': 'pose-par-admin@exemple.invalid'})
        verifier('administrateur qui modifie un AUTRE compte : pas concerné (200 sans mot de passe)',
                 s == 200 and courriel() == 'pose-par-admin@exemple.invalid', f'{s} {message(v)}')
        s, v, _ = appel(port, 'GET', C, jp)
        verifier('lecture de ses canaux : inchangée', s == 200 and v['email'] == 'pose-par-admin@exemple.invalid', message(v))

        # ------------------------------------------------------------------ A3
        print('A3. « Se déconnecter » révoque la session et le jeton')
        nom, m = 'essai-lecteur', mdp['essai-lecteur']
        ja, ca = connexion(port, nom, m)
        jb, cb = connexion(port, nom, m)
        verifier('jeton lié à une session (champ sid), cookie posé', bool(charge(ja).get('sid')) and bool(ca)
                 and charge(ja).get('sid') != charge(jb).get('sid'), message(charge(ja)))
        verifier('avant : jeton, cookie et ?token= acceptés', moi(port, ja) == 200 and moi(port, cookie=ca) == 200
                 and moi(port, ja, par_adresse=True) == 200)
        s, v, _ = appel(port, 'POST', '/api/v1/auth/logout', cookie=ca)
        verifier('déconnexion par cookie : 200, une session révoquée', s == 200 and v == {'ok': True, 'revoked': 1},
                 f'{s} {message(v)}')
        verifier('après : le cookie ne vaut plus', moi(port, cookie=ca) == 401)
        verifier('après : le jeton de cette connexion ne vaut plus (en-tête)', moi(port, ja) == 401)
        verifier('après : le jeton de cette connexion ne vaut plus (?token=)', moi(port, ja, par_adresse=True) == 401)
        verifier('l\'autre appareil reste connecté (jeton et cookie)', moi(port, jb) == 200 and moi(port, cookie=cb) == 200)
        s, v, _ = appel(port, 'POST', '/api/v1/auth/logout', cookie=ca)
        verifier('se déconnecter deux fois : 200, rien de plus à révoquer', s == 200 and v['revoked'] == 0, message(v))
        s, v, _ = appel(port, 'POST', '/api/v1/auth/logout')
        verifier('déconnexion sans rien : 200, rien révoqué', s == 200 and v['revoked'] == 0, message(v))
        s, v, _ = appel(port, 'POST', '/api/v1/auth/logout', jeton=jb[:-2] + ('AA' if jb[-2:] != 'AA' else 'BB'))
        verifier('jeton à la signature fausse : rien révoqué', s == 200 and v['revoked'] == 0 and moi(port, jb) == 200,
                 message(v))
        s, v, _ = appel(port, 'POST', '/api/v1/auth/logout', jeton=jb)
        verifier('déconnexion par jeton seul : 200, sa session révoquée', s == 200 and v['revoked'] == 1, message(v))
        verifier('après : ce jeton et le cookie de la même connexion ne valent plus',
                 moi(port, jb) == 401 and moi(port, cookie=cb) == 401)
        # fermer un appareil depuis « Mon compte » fait tomber son jeton
        jc, cc = connexion(port, nom, m)
        jd, cd = connexion(port, nom, m)
        s, v, _ = appel(port, 'DELETE', f"/api/v1/me/sessions/{charge(jd).get('sid', 'absent')}", jc)
        verifier('appareil fermé depuis un autre : son jeton tombe, l\'autre reste',
                 s == 200 and moi(port, jd) == 401 and moi(port, cookie=cd) == 401 and moi(port, jc) == 200, f'{s}')
        # changement de mot de passe par jeton seul : le nouveau jeton se révoque aussi
        nouveau = secrets.token_urlsafe(18)
        secrets_vus.append(nouveau)
        s, v, pose = appel(port, 'POST', '/api/v1/me/password', jc, {'current': m, 'new': nouveau})
        je = v['token'] if s == 200 else ''
        verifier('mot de passe changé par jeton seul : nouveau jeton lié à une session, pas de cookie posé',
                 s == 200 and bool(je) and bool(charge(je).get('sid')) and pose is None and moi(port, je) == 200 and moi(port, jc) == 401,
                 f'{s} {message(v)}')
        s, v, _ = appel(port, 'POST', '/api/v1/auth/logout', jeton=je)
        verifier('ce nouveau jeton tombe à la déconnexion', s == 200 and v['revoked'] == 1 and moi(port, je) == 401, message(v))
        # avec cookie : nouveau cookie et nouveau jeton, liés
        jf, cf = connexion(port, nom, nouveau)
        dernier = secrets.token_urlsafe(18)
        secrets_vus.append(dernier)
        s, v, pose = appel(port, 'POST', '/api/v1/me/password', jf, {'current': nouveau, 'new': dernier}, cookie=cf)
        jg = v['token'] if s == 200 else ''
        verifier('mot de passe changé avec cookie : nouveau cookie et nouveau jeton',
                 s == 200 and bool(pose) and moi(port, jg) == 200 and moi(port, cookie=pose) == 200, f'{s} {message(v)}')
        s, v, _ = appel(port, 'POST', '/api/v1/auth/logout', cookie=pose)
        verifier('déconnexion par ce cookie : son jeton tombe', s == 200 and moi(port, jg) == 401 and moi(port, cookie=pose) == 401)
        # jeton d'avant (sans session) : toujours accepté, la génération fait foi comme avant
        gen = int(psql(pg, f"SELECT session_gen FROM users WHERE id = {ids[nom]}"))
        vieux = jwt_sans_session(st['jwt_secret'], ids[nom], nom, 'viewer', gen)
        verifier('jeton d\'avant, sans session : accepté jusqu\'à son échéance', moi(port, vieux) == 200)
        verifier('jeton d\'avant d\'une autre génération : refusé comme avant',
                 moi(port, jwt_sans_session(st['jwt_secret'], ids[nom], nom, 'viewer', gen + 1)) == 401)
        s, v, _ = appel(port, 'POST', '/api/v1/auth/logout', jeton=vieux)
        verifier('déconnexion avec un jeton d\'avant : 200, aucune session à révoquer', s == 200 and v['revoked'] == 0,
                 message(v))
        # session d'un AUTRE compte dans un jeton forgé au nom de celui-ci : ne révoque rien
        jh, ch = connexion(port, 'essai-operateur', mdp['essai-operateur'])
        tete = b64u(b'{"typ":"JWT","alg":"HS256"}')
        corps = b64u(json.dumps({'sub': ids[nom], 'name': nom, 'role': 'viewer', 'exp': int(time.time()) + 3600,
                                 'gen': gen, 'sid': charge(jh).get('sid', 'absent')}, separators=(',', ':')).encode())
        croise = f"{tete}.{corps}.{b64u(hmac.new(st['jwt_secret'].encode(), f'{tete}.{corps}'.encode(), hashlib.sha256).digest())}"
        verifier('jeton portant la session d\'un autre compte : refusé', moi(port, croise) == 401)
        s, v, _ = appel(port, 'POST', '/api/v1/auth/logout', jeton=croise)
        verifier('… et ne déconnecte pas cet autre compte', s == 200 and v['revoked'] == 0 and moi(port, jh) == 200, message(v))

        # ------------------------------------------------------------------ A2
        print('A2. La double vérification ne se remplace ni ne se retire avec la seule session')
        nom, m = 'essai-operateur', mdp['essai-operateur']
        T = '/api/v1/auth/totp'
        s, v, _ = appel(port, 'POST', f'{T}/setup', jh, {'password': 'pas-le-bon-mot'})
        verifier('préparer sans le bon mot de passe : 400', s == 400 and 'mot de passe incorrect' in message(v), message(v))
        s, v, _ = appel(port, 'POST', f'{T}/setup', jh, {})
        verifier('préparer sans mot de passe : 400', s in (400, 422), f'{s} {message(v)}')
        s, v, _ = appel(port, 'POST', f'{T}/setup', jh, {'password': m})
        secret1 = v['secret'] if s == 200 else ''
        verifier('préparer avec le mot de passe : 200', s == 200 and bool(secret1), f'{s}')
        s, v, _ = appel(port, 'POST', f'{T}/enable', jh, {'code': totp(secret1)})
        codes = v.get('recovery_codes', []) if s == 200 else []
        verifier('activer avec le premier code : 200, codes de secours rendus', s == 200 and len(codes) >= 2, f'{s} {message(v)}')
        en_base = psql(pg, f"SELECT totp_secret FROM users WHERE id = {ids[nom]}")
        # remplacer : la session seule ne suffit pas
        s, v, _ = appel(port, 'POST', f'{T}/setup', jh, {'password': 'pas-le-bon-mot'})
        verifier('remplacer (nouvelle préparation) sans le bon mot de passe : 400', s == 400, f'{s} {message(v)}')
        s, v, _ = appel(port, 'POST', f'{T}/enable', jh, {'code': '000000'})
        verifier('activer sans préparation en cours : 400, secret inchangé', s == 400
                 and psql(pg, f"SELECT totp_secret FROM users WHERE id = {ids[nom]}") == en_base, f'{s} {message(v)}')
        # retirer : mot de passe ET code
        s, v, _ = appel(port, 'POST', f'{T}/disable', jh, {'password': 'pas-le-bon-mot', 'code': codes[0]})
        verifier('retirer avec un bon code mais sans le bon mot de passe : 400', s == 400, f'{s} {message(v)}')
        s, v, _ = appel(port, 'POST', f'{T}/disable', jh, {'password': m, 'code': '000000'})
        verifier('retirer avec le mot de passe mais un mauvais code : 400', s == 400, f'{s} {message(v)}')
        s, v, _ = appel(port, 'POST', f'{T}/disable', jh, {'code': codes[0]})
        verifier('retirer sans mot de passe : refusé', s in (400, 422), f'{s} {message(v)}')
        verifier('toujours activée après ces refus',
                 psql(pg, f"SELECT totp_secret IS NOT NULL FROM users WHERE id = {ids[nom]}") == 't')
        s, v, _ = appel(port, 'POST', f'{T}/disable', jh, {'password': m, 'code': codes[1]})
        verifier('retirer avec le mot de passe et un code de secours : 200', s == 200 and v == {'enabled': False},
                 f'{s} {message(v)}')

        # ------------------------------------------------------------------ F6
        print('F6. Fichiers d\'état écrits d\'un seul coup')
        actif = vbs / 'actif.conf'
        verifier('actif.conf écrit au démarrage : vrai fichier, contenu entier',
                 actif.is_file() and not actif.is_symlink() and actif.read_text() == 'actif=0\n',
                 f'lien={actif.is_symlink()}')
        verifier('lien posé sous « actif.tmp » : pas suivi, la cible garde son contenu',
                 victimes['victime-vbs'].read_text() == 'contenu à ne pas toucher\n', victimes['victime-vbs'].read_text())
        psql(pg, "INSERT INTO bases (mountpoint, origin, state, identifier, country, lat, lon, vpn_required) "
                 "VALUES ('ESSAI1', 'local', 'active', 'Essai', 'FRA', 45.75, 4.83, true)")
        s, v, _ = appel(port, 'POST', '/api/v1/bases/ESSAI1/vpn', admin)
        pairs = wg / 'peers.conf'
        verifier('pair du tunnel créé : peers.conf est un vrai fichier, contenu entier',
                 s == 200 and pairs.is_file() and not pairs.is_symlink() and '[Peer]' in pairs.read_text()
                 and '# ESSAI1' in pairs.read_text(), f'{s} {message(v)}')
        verifier('lien posé sous « peers.tmp » : pas suivi, la cible garde son contenu',
                 victimes['victime-wg'].read_text() == 'contenu à ne pas toucher\n', victimes['victime-wg'].read_text())
        s, v, _ = appel(port, 'POST', '/api/v1/caster/reload', admin)
        restes = [str(f) for d in (vbs, wg, caster) for f in d.iterdir()
                  if not f.is_symlink() and ('.tmp' in f.name or f.name.startswith('.'))]
        verifier('aucun fichier temporaire laissé (VBS, tunnel, caster)', not restes, ' '.join(restes))
        faits = sorted(f.name for f in caster.iterdir() if f.is_file() and not f.is_symlink())
        verifier('fichiers du caster écrits (sourcetable.dat, source.auth) : vrais fichiers non vides',
                 'sourcetable.dat' in faits and 'source.auth' in faits, ' '.join(faits))
        droits = {f.name: oct(f.stat().st_mode & 0o777) for f in (actif, pairs, caster / 'sourcetable.dat')}
        verifier('droits comme avant (0644 pour le VBS et le tunnel, 0640 pour le caster)',
                 droits == {'actif.conf': '0o644', 'peers.conf': '0o644', 'sourcetable.dat': '0o640'}, message(droits))
    finally:
        rc = hub.arreter()
    verifier('arrêt propre', rc == 0, f'code {rc}')
    journal = (racine / 'c-durcissement2.log').read_text(errors='replace')
    verifier('journal sans rapport d\'assainisseur', 'ERROR: AddressSanitizer' not in journal
             and 'runtime error' not in journal and 'LeakSanitizer' not in journal)
    verifier('journal sans mot de passe ni adresse de courriel', not any(x in journal for x in secrets_vus)
             and 'pas-le-bon-mot' not in journal and '@exemple.invalid' not in journal)
    verifier('journal : changement de courriel dit sans l\'adresse', 'adresse de courriel changée' in journal)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', default=str(ICI.parent / 'build' / 'mh-backoffice-san'))
    args = ap.parse_args()
    url = os.environ.get('MH_PUB_DB_URL', '')
    m = re.match(r'postgres://postgres@127\.0\.0\.1:(\d+)/postgres', url)
    if not m:
        sys.exit('essai_durcissement2 : à lancer par tools/base_jetable.sh (MH_PUB_DB_URL absent)')
    pg_port = int(m.group(1))
    racine = Path(tempfile.mkdtemp(prefix='essai-durcissement2-hub.'))
    st = {'pg_port': pg_port, 'port_ferme': banc.port_libre(), 'hub_db_password': 'sans-objet',
          'jwt_secret': secrets.token_urlsafe(48), 'admin_password': secrets.token_urlsafe(18),
          'mapi_password': secrets.token_urlsafe(18)}
    subprocess.run(['psql', '-X', '-q', '-h', '127.0.0.1', '-p', str(pg_port), '-U', 'postgres', '-d', 'postgres',
                    '-v', 'ON_ERROR_STOP=1', '-c', 'CREATE ROLE hub LOGIN', '-c', 'CREATE DATABASE essai OWNER hub'],
                   check=True, timeout=60)
    code = 1
    try:
        essais(args, st, racine)
        code = 1 if echecs else 0
    finally:
        shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_durcissement2 : {passes} vérifications passées, {len(echecs)} échec(s)'
          + (' : ' + ', '.join(echecs) if echecs else ''))
    sys.exit(code)


if __name__ == '__main__':
    main()
