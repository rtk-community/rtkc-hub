#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Blocages d'adresses quand le caster ne répond pas (src/routes_rovers.c), de bout en bout.

Une action enregistrée en base est toujours journalisée, même si le caster est injoignable, et la
réponse le dit (« caster_pending », message « enregistré… pas encore à jour »). Écart voulu avec
le hub Rust, qui répond 502 sans journaliser un blocage pourtant écrit (api/rovers.rs).

  1. caster injoignable : blocage, limitation et levée répondent 200, caster_pending vrai, avec le
     message ; les trois entrent au journal de modération (détails « caster_pending ») ; la liste
     des blocages est juste ; le fichier blocklist du caster est quand même écrit ;
  2. refus inchangés : motif vide, préfixe trop large, levée d'un blocage déjà levé (404) ; rien
     d'écrit ni de journalisé ;
  3. caster joignable (faux caster) : caster_pending faux, rechargement demandé au caster ;
     une plage écrite avec des bits en trop est ramenée à son réseau, à la création comme pour une ligne
     déjà en base, et les blocages suivants passent ; un fichier refusé par le caster ne retarde que ce
     qu'il contient, et la réponse ne dit pas le caster injoignable ;
  4. bannissements en cours du caster : liste, levée journalisée par un opérateur seulement, levée
     d'un bannissement déjà fini (404) ; adresse « sans limite » (quota -1) écrite pour le caster ;
  5. journal du hub : avertissement noté, aucun rapport d'assainisseur.

  tools/base_jetable.sh python3 -I tools/essai_moderation_caster.py --c build/mh-backoffice-san
  (--valgrind : le hub sans assainisseurs, build/mh-backoffice, tourne sous valgrind)

Code de sortie : 0 si tout passe. Rien ne sort de la machine ; les mots de passe sont factices.
"""
import argparse
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
from essai_journaux_d4 import requete  # noqa: E402

ADMIN = 'MotDePasseAdminFactice-0001'
ECHECS = []
B = '/api/v1/moderation/blocks'


def verifier(cond, quoi, detail=''):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi + (f' : {detail}' if detail and not cond else ''))
    if not cond:
        ECHECS.append(quoi)


def faux_caster(binaire, dossier):
    dossier.mkdir(parents=True, exist_ok=True)
    (dossier / 'net').write_text('{}')
    port = socle.port_libre()
    log = (dossier.parent / 'faux-caster.log').open('wb')
    p = subprocess.Popen([str(binaire), str(port), str(dossier), str(dossier.parent / 'faux-caster.journal')],
                         env={'MAPI_PASSWORD': 'mapi-factice', 'MAPI_USER': 'admin',
                              'ASAN_OPTIONS': 'detect_leaks=1'}, stdout=log, stderr=subprocess.STDOUT)
    fin = time.time() + 10
    while time.time() < fin:
        try:
            socket.create_connection(('127.0.0.1', port), timeout=1).close()
            break
        except OSError:
            time.sleep(0.05)
    return p, port, log


def lanceur(binaire, racine, valgrind):
    """Le binaire du hub, ou un petit script qui le lance sous valgrind."""
    if not valgrind:
        return binaire
    s = racine / 'hub-valgrind.sh'
    s.write_text('#!/bin/sh\nexec valgrind --leak-check=full --errors-for-leak-kinds=definite '
                 f'--suppressions={Path(__file__).resolve().parent}/fil_detache.supp '
                 f'--error-exitcode=99 -q --log-file={racine}/valgrind.log {binaire}\n')
    s.chmod(0o755)
    return s


def connexion(h):
    st, js = requete(h.port, 'POST', '/api/v1/auth/login', {'username': 'admin', 'password': ADMIN})
    return js['token'] if st == 200 and js else ''


def journal(q, action):
    return q(f"SELECT count(*) FROM moderation_log WHERE action = '{action}'"
             " AND details ? 'caster_pending'")


def sans_caster(binaire, base_url, racine, valgrind):
    print('== 1 et 2 : caster injoignable')
    socle.psql(base_url, 'postgres', 'CREATE DATABASE essai_modc')
    q = lambda sql: socle.psql(base_url, 'essai_modc', sql)  # noqa: E731
    h = socle.Hub(lanceur(binaire, racine, valgrind), base_url, 'essai_modc', racine / 'hub1',
                  {'ADMIN_PASSWORD': ADMIN})
    try:
        verifier(h.attendre(600 if valgrind else 120), 'le hub démarre')
        admin = connexion(h)
        verifier(bool(admin), 'connexion de l\'administrateur')
        st, js = requete(h.port, 'POST', B, {'prefix': '198.51.100.0/24', 'reason': 'essai bloc'}, jeton=admin)
        js = js or {}
        verifier(st == 200 and js.get('caster_pending') is True and js.get('reloaded') is False,
                 f'blocage enregistré malgré le caster : 200, caster_pending ({st})', json.dumps(js)[:300])
        verifier('enregistré' in js.get('message', '') and 'pas encore à jour' in js.get('message', ''),
                 'la réponse dit « enregistré, caster pas encore à jour »', js.get('message', ''))
        bloc = js.get('id')
        verifier(journal(q, 'bloquer') == '1', 'blocage journalisé (détail caster_pending)')
        st, js = requete(h.port, 'POST', B, {'prefix': '203.0.113.7', 'quota': 2, 'hours': 24,
                                             'reason': 'essai quota'}, jeton=admin)
        js = js or {}
        verifier(st == 200 and js.get('caster_pending') is True and 'limitation' in js.get('message', ''),
                 f'limitation enregistrée : 200, caster_pending ({st})', json.dumps(js)[:300])
        verifier(journal(q, 'limiter') == '1', 'limitation journalisée')
        bl = (racine / 'hub1' / 'caster' / 'blocklist')
        texte = bl.read_text() if bl.exists() else ''
        verifier('198.51.100.0/24' in texte, 'fichier blocklist du caster quand même écrit', texte[:200])
        st, js = requete(h.port, 'GET', B, jeton=admin)
        actifs = [b['prefix'] for b in (js or []) if b.get('active')]
        verifier(st == 200 and sorted(actifs) == ['198.51.100.0/24', '203.0.113.7'],
                 'les deux blocages sont listés, actifs', json.dumps(js)[:300])
        st, js = requete(h.port, 'DELETE', f'{B}/{bloc}', jeton=admin)
        js = js or {}
        verifier(st == 200 and js.get('lifted') is True and js.get('caster_pending') is True
                 and 'levée' in js.get('message', ''), f'levée enregistrée : 200, caster_pending ({st})',
                 json.dumps(js)[:300])
        verifier(journal(q, 'debloquer') == '1', 'levée journalisée')
        avant = q('SELECT count(*) FROM moderation_log') + '/' + q('SELECT count(*) FROM ip_blocks')
        st, _ = requete(h.port, 'DELETE', f'{B}/{bloc}', jeton=admin)
        verifier(st == 404, f'levée d\'un blocage déjà levé : 404 ({st})')
        st, _ = requete(h.port, 'POST', B, {'prefix': '192.0.2.0/24', 'reason': '  '}, jeton=admin)
        verifier(st == 400, f'motif vide refusé ({st})')
        st, _ = requete(h.port, 'POST', B, {'prefix': '10.0.0.0/8', 'reason': 'trop'}, jeton=admin)
        verifier(st == 400, f'préfixe trop large refusé ({st})')
        apres = q('SELECT count(*) FROM moderation_log') + '/' + q('SELECT count(*) FROM ip_blocks')
        verifier(avant == apres, 'refus : rien d\'écrit ni de journalisé', f'{avant} puis {apres}')
    finally:
        rc = h.arreter()
    verifier(rc == 0, 'arrêt propre', f'code {rc}')
    texte = h.texte()
    verifier('enregistré, caster pas encore à jour' in texte, 'journal du hub : avertissement noté')
    socle.ECHECS.clear()
    socle.sans_rapport_assainisseur(texte, 'journal du hub')
    ECHECS.extend(socle.ECHECS)
    if valgrind:
        vg = (racine / 'valgrind.log').read_text() if (racine / 'valgrind.log').exists() else ''
        verifier(vg.strip() == '', 'valgrind : aucune erreur ni fuite certaine', vg[:2000])


def avec_caster(binaire, faux, base_url, racine):
    print('== 3 : caster joignable (faux caster)')
    socle.psql(base_url, 'postgres', 'CREATE DATABASE essai_modc2')
    fc, port_fc, log_fc = faux_caster(faux, racine / 'caster-faux')
    h = socle.Hub(binaire, base_url, 'essai_modc2', racine / 'hub2',
                  {'ADMIN_PASSWORD': ADMIN, 'CASTER_ADM_PORT': str(port_fc)})
    try:
        verifier(h.attendre(), 'le hub démarre')
        admin = connexion(h)
        st, js = requete(h.port, 'POST', B, {'prefix': '198.51.100.9', 'reason': 'essai'}, jeton=admin)
        js = js or {}
        verifier(st == 200 and js.get('caster_pending') is False and 'message' not in js,
                 f'caster joignable : caster_pending faux, pas de message ({st})', json.dumps(js)[:300])
        st, js = requete(h.port, 'DELETE', f'{B}/{js.get("id")}', jeton=admin)
        verifier(st == 200 and (js or {}).get('caster_pending') is False, f'levée : caster_pending faux ({st})')
        liste = racine / 'hub2' / 'caster' / 'blocklist'
        socle.psql(base_url, 'essai_modc2', "INSERT INTO ip_blocks (prefix, quota, reason) VALUES ('2001:db8:5::77/64', 0, 'ancienne')")
        st, js = requete(h.port, 'POST', B, {'prefix': '203.0.113.77/24', 'reason': 'plage'}, jeton=admin)
        verifier(st == 200 and (js or {}).get('prefix') == '203.0.113.0/24',
                 f'plage 203.0.113.77/24 : enregistrée et montrée 203.0.113.0/24 ({st})', json.dumps(js)[:300])
        st, _ = requete(h.port, 'POST', B, {'prefix': '203.0.113.200/25', 'quota': 2147483647, 'reason': 'mobile'}, jeton=admin)
        regles = [li for li in liste.read_text().splitlines() if li and li[0] != '#']
        verifier(regles[-3:] == ['2001:db8:5::/64 0', '203.0.113.0/24 0', '203.0.113.128/25 -1'],
                 'le fichier du caster ne contient que des réseaux exacts, ancienne ligne comprise', regles)
        # IPv4 écrite en IPv6 : le caster compare en IPv4, la règle est donc écrite ainsi.
        st, js = requete(h.port, 'POST', B, {'prefix': '::ffff:192.0.2.77/120', 'reason': 'écrite en IPv6'}, jeton=admin)
        verifier(st == 200 and (js or {}).get('prefix') == '192.0.2.0/24' and '192.0.2.0/24 0' in liste.read_text().splitlines(),
                 f'plage IPv4 écrite en IPv6 : enregistrée 192.0.2.0/24 ({st})', json.dumps(js)[:300])
        st, js = requete(h.port, 'POST', B, {'prefix': '::ffff:192.0.2.99', 'reason': 'écrite en IPv6'}, jeton=admin)
        verifier(st == 200 and (js or {}).get('prefix') == '192.0.2.99', f'adresse IPv4 écrite en IPv6 ({st})', json.dumps(js)[:300])
        # Même limite qu'en IPv4 : /112 vaut /16.
        for refusee in '::ffff:192.0.2.77/24', '::ffff:192.0.2.77/96', '::ffff:192.0.2.77/111':
            st, _ = requete(h.port, 'POST', B, {'prefix': refusee, 'reason': 'trop large'}, jeton=admin)
            verifier(st == 400, f'{refusee} : refusée, elle ne couvrirait pas ce qui est écrit ({st})')
        # Ancienne ligne qui couvre tout l'IPv4 : elle n'est plus écrite ; les autres le restent.
        socle.psql(base_url, 'essai_modc2', "INSERT INTO ip_blocks (prefix, quota, reason) VALUES ('::ffff:0:0/96', 0, 'ancienne'), ('::ffff:198.18.0.0/111', 5, 'ancienne')")
        st, _ = requete(h.port, 'POST', B, {'prefix': '198.51.100.0/24', 'reason': 'après une ancienne ligne'}, jeton=admin)
        regles = [li for li in liste.read_text().splitlines() if li and li[0] != '#']
        verifier(st == 200 and regles[-2:] == ['198.18.0.0/15 5', '198.51.100.0/24 0']
                 and not any(li.startswith(('::ffff:', '0.0.0.0')) for li in regles),
                 "ancienne ligne ::ffff:0:0/96 : absente du fichier, les autres écrites", regles)
        retour = racine / 'caster-faux' / 'reload.post'
        for refuse, attend in ((['host.auth'], False), (['blocklist'], True)):
            retour.write_text(json.dumps({'result': 1, 'kept': refuse}))
            st, js = requete(h.port, 'POST', B, {'prefix': '198.51.100.10', 'reason': 'essai'}, jeton=admin)
            st2, lev = requete(h.port, 'DELETE', f'{B}/{(js or {}).get("id")}', jeton=admin)
            for quoi, code, d in (('blocage', st, js or {}), ('levée', st2, lev or {})):
                verifier(code == 200 and d.get('caster_pending') is attend and ('message' in d) is attend
                         and 'injoignable' not in d.get('message', ''),
                         f'{refuse[0]} refusé par le caster : {quoi} {"en attente" if attend else "en service"}',
                         json.dumps(d, ensure_ascii=False)[:300])
        verifier('garde l\'ancienne liste' in lev.get('message', '') and 'blocklist' in lev.get('message', '')
                 and lev.get('caster_refused') is True, 'la réponse dit que le caster a refusé la liste',
                 lev.get('message', ''))
        retour.unlink()
        jr = racine / 'faux-caster.journal'
        verifier(jr.exists() and 'POST' in jr.read_text(), 'le faux caster a reçu la demande de rechargement')
    finally:
        h.arreter()
        fc.terminate()
        fc.wait(timeout=10)
        log_fc.close()


BANS = '/api/v1/moderation/bans'
LISTE_BANS = {'total': 3, 'bans': [
    {'id': 7, 'kind': 'account', 'ip': '198.51.100.20', 'role': 'rover', 'account': 'alice', 'seconds': 40, 'count': 1},
    {'id': 7, 'kind': 'address', 'ip': '203.0.113.20', 'role': None, 'account': None, 'seconds': 900, 'count': 2},
    {'id': 8, 'kind': 'account', 'ip': '198.51.100.21', 'role': 'source', 'account': None, 'seconds': 5, 'count': 1}]}


def bannissements(binaire, faux, base_url, racine):
    print('== 4 : bannissements en cours du caster')
    socle.psql(base_url, 'postgres', 'CREATE DATABASE essai_modc3')
    q = lambda sql: socle.psql(base_url, 'essai_modc3', sql)  # noqa: E731
    dossier = racine / 'caster-bans' / 'pages'
    fc, port_fc, log_fc = faux_caster(faux, dossier)
    h = socle.Hub(binaire, base_url, 'essai_modc3', racine / 'hub3',
                  {'ADMIN_PASSWORD': ADMIN, 'CASTER_ADM_PORT': str(port_fc)})
    jr = racine / 'caster-bans' / 'faux-caster.journal'
    try:
        verifier(h.attendre(), 'le hub démarre')
        admin = connexion(h)
        st, _ = requete(h.port, 'GET', BANS, jeton=admin)
        verifier(st == 502, f'caster sans cette page : 502, pas une liste vide ({st})')
        (dossier / 'bans').write_text(json.dumps(LISTE_BANS))
        st, js = requete(h.port, 'GET', BANS, jeton=admin)
        verifier(st == 200 and js == LISTE_BANS, f'liste du caster rendue telle quelle ({st})', json.dumps(js)[:300])
        (dossier / 'unban.post').write_text('{"result": 1}')
        st, js = requete(h.port, 'POST', BANS + '/7/lift', {'kind': 'account'}, jeton=admin)
        verifier(st == 200 and (js or {}).get('ip') == '198.51.100.20', f'compte levé ({st})', json.dumps(js)[:300])
        verifier('POST unban id=7 kind=account' in jr.read_text(),
                 'le caster a reçu la levée du bon bannissement', jr.read_text()[-400:])
        verifier(q("SELECT target || ' ' || (details->>'account') FROM moderation_log"
                   " WHERE action = 'lever_bannissement'") == '198.51.100.20 alice', 'levée journalisée')
        for corps, attendu in [({'kind': 'autre'}, 400), ({}, 400), ({'kind': 'address'}, 404)]:
            st, _ = requete(h.port, 'POST', BANS + '/8/lift', corps, jeton=admin)
            verifier(st == attendu or (corps == {} and st == 422), f'levée {corps} refusée ({st})')
        (dossier / 'unban.post').write_text('{"result": 0}')
        st, _ = requete(h.port, 'POST', BANS + '/7/lift', {'kind': 'address'}, jeton=admin)
        verifier(st == 404, f'bannissement fini entre-temps : 404 ({st})')
        verifier(q("SELECT count(*) FROM moderation_log WHERE action = 'lever_bannissement'") == '1',
                 'rien de journalisé pour un refus')
        st, _ = requete(h.port, 'POST', '/api/v1/users', {'username': 'lecteur', 'password': ADMIN, 'role': 'viewer'},
                        jeton=admin)
        verifier(st in (200, 201), f'compte lecture seule créé ({st})')
        st, js = requete(h.port, 'POST', '/api/v1/auth/login', {'username': 'lecteur', 'password': ADMIN})
        lecteur = (js or {}).get('token', '')
        st, _ = requete(h.port, 'POST', BANS + '/7/lift', {'kind': 'account'}, jeton=lecteur)
        verifier(st == 403, f'levée refusée en lecture seule ({st})')
        st, _ = requete(h.port, 'GET', BANS)
        verifier(st == 401, f'liste refusée sans compte ({st})')
        # Adresse sans limite, jamais bannie : -1 dans la liste de blocage du caster.
        st, js = requete(h.port, 'POST', B, {'prefix': '198.51.100.30', 'quota': 2147483647, 'reason': 'réseau mobile'}, jeton=admin)
        verifier(st == 200 and (js or {}).get('quota') == 2147483647, f'adresse sans limite acceptée ({st})', json.dumps(js)[:300])
        texte = (racine / 'hub3' / 'caster' / 'blocklist').read_text()
        verifier('\n198.51.100.30 -1' in texte, 'écrite « -1 » pour le caster', texte[:300])
        verifier(q("SELECT count(*) FROM moderation_log WHERE action = 'exempter'") == '1', 'exemption journalisée')
        st, _ = requete(h.port, 'POST', B, {'prefix': '198.51.100.31', 'quota': -1, 'reason': 'x'}, jeton=admin)
        verifier(st == 400, f'quota négatif refusé comme avant ({st})')
    finally:
        h.arreter()
        fc.terminate()
        fc.wait(timeout=10)
        log_fc.close()
    socle.ECHECS.clear()
    socle.sans_rapport_assainisseur(h.texte(), 'journal du hub')
    ECHECS.extend(socle.ECHECS)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, help='mh-backoffice (compilé avec les assainisseurs)')
    ap.add_argument('--valgrind', help='mh-backoffice sans assainisseurs, lancé sous valgrind (partie 1 et 2)')
    args = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    racine = Path(tempfile.mkdtemp(prefix='essai-moderation-caster-'))
    c = Path(args.c).resolve()
    try:
        if args.valgrind:
            sans_caster(Path(args.valgrind).resolve(), base_url, racine, True)
        else:
            sans_caster(c, base_url, racine, False)
            avec_caster(c, c.parent / 'faux-caster', base_url, racine)
            bannissements(c, c.parent / 'faux-caster', base_url, racine)
    finally:
        if ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_moderation_caster : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
