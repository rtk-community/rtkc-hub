#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Interrupteur du VBS (src/routes_vbs_actif.c, cache de src/vbs.c, propre au hub C), de bout en bout.

Écrit en salle blanche : vbsd n'est ni lu ni lancé. Le hub C (assainisseurs) démarre sur une base
vide jetable, sur 127.0.0.1, sans caster (port fermé : le rechargement du caster échoue, les
fichiers sont écrits quand même). On vérifie :

  1. défaut (VBS_ENABLE=0) : éteint, origine « defaut », marqueur actif.conf « actif=0 », pas de
     ligne VBS dans la sourcetable, GET /api/v1/vbs « enabled » faux ;
  2. droits : personnel pour lire, administrateur pour régler ; corps refusés, rien d'écrit ;
  3. allumer : réglage enregistré et journalisé (avec le compte), GET /api/v1/vbs « enabled » vrai
     tout de suite, ligne STR du point de montage VBS dans la sourcetable, fichiers de vbsd et
     marqueur « actif=1 », point de montage VBS annoncé aux rovers (/api/v1/meta), caster
     injoignable dit dans la réponse ; même réglage : rien de plus au journal ;
  4. éteindre : marqueur « actif=0 », plus de ligne VBS, journalisé ;
  5. changement fait en base par un autre programme : vu en 10 s au plus (cache), sans redémarrage ;
  6. valeur illisible : valeur de départ (VBS_ENABLE), signalé ;
  7. redémarrage avec VBS_ENABLE=1 : le réglage de Vigie prime ; sans réglage, VBS_ENABLE=1 allume
     (compatibilité des hubs existants) ;
  8. journal du hub : sans rapport d'assainisseur, sans nom de compte ni mot de passe.

  tools/base_jetable.sh python3 -I tools/essai_vbs_actif.py --c build/mh-backoffice-san

Code de sortie : 0 si tout passe. Rien ne sort de la machine ; les mots de passe sont factices.
"""
import argparse
import json
import os
import shutil
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
from essai_journaux_d4 import requete  # noqa: E402

ADMIN = 'MotDePasseAdminFactice-0001'
MDP = 'MotDePasseFactice-0007'
ECHECS = []
R = '/api/v1/vbs/settings'


def verifier(cond, quoi, detail=''):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi + (f' : {detail}' if detail and not cond else ''))
    if not cond:
        ECHECS.append(quoi)


def lire(p):
    return p.read_text() if p.exists() else None


def connexion(h, nom, mdp):
    st, js = requete(h.port, 'POST', '/api/v1/auth/login', {'username': nom, 'password': mdp})
    return js['token'] if js and st == 200 else ''


def vbs_enabled(h, jeton):
    st, js = requete(h.port, 'GET', '/api/v1/vbs', jeton=jeton)
    return js.get('enabled') if st == 200 and js else None


def jouer(binaire, base_url, racine):
    socle.psql(base_url, 'postgres', 'CREATE DATABASE essai_vbsa')
    q = lambda sql: socle.psql(base_url, 'essai_vbsa', sql)  # noqa: E731
    hub = racine / 'hub'
    marqueur = hub / 'vbs' / 'actif.conf'
    st_dat = hub / 'caster' / 'sourcetable.dat'
    programme = hub / 'vbs-bin' / 'vbsd'
    env = {'ADMIN_PASSWORD': ADMIN, 'VBS_MOUNTPOINT': 'VBS', 'VBSD_BIN': str(programme)}
    textes = []
    nb_log = lambda: q("SELECT count(*) FROM moderation_log WHERE action = 'vbs_settings'")  # noqa: E731

    h = socle.Hub(binaire, base_url, 'essai_vbsa', hub, env)
    try:
        verifier(h.attendre(), 'le hub démarre')
        admin = connexion(h, 'admin', ADMIN)
        jetons = {}
        for nom, role in (('essai-operateur', 'operator'), ('essai-lecteur', 'viewer')):
            st, _ = requete(h.port, 'POST', '/api/v1/users', {'username': nom, 'password': MDP, 'role': role},
                            jeton=admin)
            verifier(st in (200, 201), f'compte {nom} créé')
            jetons[role] = connexion(h, nom, MDP)
        op, lect = jetons['operator'], jetons['viewer']

        print('== 1. défaut (VBS_ENABLE=0)')
        st, js = requete(h.port, 'GET', R, jeton=lect)
        verifier(st == 200 and js and js['enabled'] is False and js['origin'] == 'defaut'
                 and js['env_default'] is False and js['setting_unreadable'] is False and js['mountpoint'] == 'VBS'
                 and js['propagation_s'] == 10,
                 'défaut : éteint, jamais réglé', json.dumps(js))
        verifier(js and js['marker'] == {'present': True, 'active': False} and js['marker_reason'] is None,
                 'défaut : marqueur présent, vbsd au repos', json.dumps(js))
        verifier(lire(marqueur) == 'actif=0\n', 'défaut : actif.conf « actif=0 » écrit au démarrage', str(lire(marqueur)))
        verifier(vbs_enabled(h, lect) is False, 'défaut : GET /api/v1/vbs « enabled » faux')
        verifier('STR;VBS;' not in (lire(st_dat) or ''), 'défaut : pas de ligne VBS dans la sourcetable')
        verifier(not (hub / 'vbs' / 'base_cache.json').exists(), 'défaut : aucun fichier de vbsd écrit')

        print('== 2. droits')
        st, _ = requete(h.port, 'GET', R)
        verifier(st == 401, 'sans compte : 401', f'{st}')
        st, _ = requete(h.port, 'PUT', R, {'enabled': True})
        verifier(st == 401, 'sans compte, réglage : 401', f'{st}')
        for jeton, quoi in ((op, 'opérateur'), (lect, 'lecteur')):
            st, _ = requete(h.port, 'PUT', R, {'enabled': True}, jeton=jeton)
            verifier(st == 403, f'{quoi} : réglage refusé (403)', f'{st}')
        for corps, quoi in (({}, 'enabled absent'), ({'enabled': 'oui'}, 'enabled en texte'),
                            ({'enabled': 1}, 'enabled en nombre'), ({'enabled': True, 'autre': 1}, 'champ inconnu')):
            st, _ = requete(h.port, 'PUT', R, corps, jeton=admin)
            verifier(st == 400, f'{quoi} : refusé (400)', f'{st}')
        verifier(q("SELECT count(*) FROM settings WHERE key = 'vbs:actif'") == '0' and nb_log() == '0'
                 and lire(marqueur) == 'actif=0\n' and vbs_enabled(h, lect) is False,
                 'refus : ni réglage, ni journal, ni marqueur changé')

        print('== 3. allumer')
        st, js = requete(h.port, 'PUT', R, {'enabled': True}, jeton=admin)
        verifier(st == 200 and js and js['enabled'] is True and js['origin'] == 'reglage'
                 and js['env_default'] is False, 'allumé : réglage enregistré', json.dumps(js))
        verifier(js and js.get('caster', {}).get('synced') is False and js['caster'].get('error'),
                 'allumé : caster injoignable dit dans la réponse (rechargement retenté plus tard)', json.dumps(js))
        verifier(js and js['marker'] == {'present': True, 'active': True}, 'allumé : marqueur « vbsd demandé »',
                 json.dumps(js))
        verifier(lire(marqueur) == 'actif=1\n', 'allumé : actif.conf « actif=1 »', str(lire(marqueur)))
        verifier((hub / 'vbs' / 'base_cache.json').exists() and (hub / 'vbs' / 'coordinates.json').exists(),
                 'allumé : fichiers de vbsd écrits')
        verifier(vbs_enabled(h, lect) is True, 'allumé : GET /api/v1/vbs « enabled » vrai tout de suite')
        verifier('STR;VBS;VBS (station virtuelle);' in (lire(st_dat) or ''),
                 'allumé : ligne STR du point de montage VBS dans la sourcetable', str(lire(st_dat)))
        st, js = requete(h.port, 'GET', '/api/v1/meta')
        verifier(st == 200 and js and js['rover']['ntrip']['vbs_mountpoint'] == 'VBS',
                 'allumé : point de montage VBS annoncé aux rovers (/api/v1/meta)', f'{st} {json.dumps(js)[:300]}')
        lignes = q("SELECT a.username || '|' || m.target || '|' || m.details::text FROM moderation_log m "
                   "JOIN users a ON a.id = m.actor WHERE m.action = 'vbs_settings'").splitlines()
        verifier(len(lignes) == 1 and lignes[0].startswith('admin|vbs:actif|')
                 and json.loads(lignes[0].split('|', 2)[2]) == {'enabled': True, 'previous': False,
                                                                'previous_origin': 'defaut'},
                 'allumé : journalisé (journal de modération, avec le compte)', str(lignes))
        st, js = requete(h.port, 'PUT', R, {'enabled': True}, jeton=admin)
        verifier(st == 200 and nb_log() == '1', 'même réglage : pas de nouvelle ligne au journal')

        print('== 3 bis. moteur vu par son lanceur, repère des coordonnées')
        moteur = lambda: (requete(h.port, 'GET', '/api/v1/vbs', jeton=lect)[1] or {}).get('engine') or {}  # noqa: E731
        verifier(moteur() == {'state': 'absent'}, 'programme absent : moteur « absent »', str(moteur()))
        programme.parent.mkdir()
        programme.write_text('#!/bin/sh\nexit 1\n')
        programme.chmod(0o755)
        verifier(moteur() == {'state': 'unknown'}, 'lanceur qui ne dit rien : moteur « unknown »', str(moteur()))
        etat = {'schema_version': 1, 'at': int(time.time()), 'order': 'demande', 'engine': 'running', 'started_at': 1700000000,
                'falls': 1, 'exit_code': 137, 'cause': 'frozen', 'version': 'ab12', 'mrtklib': 'cd34',
                'address': '127.0.0.9', 'launched_at': 1700000000, 'lat': 47.1}
        fichier = programme.parent / 'moteur-etat.json'
        fichier.write_text(json.dumps(etat))
        m = moteur()
        verifier(m.get('state') == 'running' and (m.get('falls'), m.get('exit_code'), m.get('cause')) == (1, 137, 'frozen')
                 and m.get('version') == 'ab12' and 'lat' not in m and 'address' not in m,
                 'moteur en marche, relancé une fois : dit, sans adresse ni position', str(m))
        fichier.write_text(json.dumps(dict(etat, at=int(time.time()) - 120)))
        verifier(moteur().get('state') == 'silent', 'lanceur muet depuis deux minutes : « silent »', str(moteur()))
        q("INSERT INTO bases (mountpoint, origin, state, lat, lon, ref_x, ref_y, ref_z, identifier, country) VALUES "
          "('VA', 'local', 'active', 45.1, 4.2, 4500000.5, 350000.25, 4490000.75, 'Va', 'FRA'), "
          "('VB', 'local', 'active', 45.2, 4.3, 4500100.5, 350100.25, 4490100.75, 'Vb', 'FRA')")
        st, js = requete(h.port, 'PUT', '/api/v1/vbs/coordinates', {'sources': {
            'VA': {'x_m': 4500000.25, 'y_m': 350000.5, 'z_m': 4490000.5},
            'VB': {'x_m': 4500100.25, 'y_m': 350100.5, 'z_m': 4490100.5, 'reference_frame': 'ITRF2020'}}}, jeton=op)
        lues = json.loads(lire(hub / 'vbs' / 'coordinates.json') or '{}').get('sources', {})
        cache = {b['mp']: b['frame'] for b in json.loads(lire(hub / 'vbs' / 'base_cache.json') or '{}').get('bases', [])}
        verifier(st == 200 and {k: v.get('reference_frame') for k, v in lues.items()} == {'VA': 'ETRF2000', 'VB': 'ITRF2020'}
                 and cache == {'VA': 'ETRF2000', 'VB': 'ITRF2020'},
                 'coordonnées sans repère : celui du hub est écrit, le même que dans le cache', f'{st} {js} {lues} {cache}')

        print('== 4. éteindre')
        st, js = requete(h.port, 'PUT', R, {'enabled': False}, jeton=admin)
        verifier(st == 200 and js and js['enabled'] is False and js['origin'] == 'reglage'
                 and js['marker'] == {'present': True, 'active': False}, 'éteint : réglage enregistré',
                 json.dumps(js))
        verifier(lire(marqueur) == 'actif=0\n', 'éteint : actif.conf « actif=0 »', str(lire(marqueur)))
        verifier(vbs_enabled(h, lect) is False, 'éteint : GET /api/v1/vbs « enabled » faux tout de suite')
        verifier('STR;VBS;' not in (lire(st_dat) or ''), 'éteint : plus de ligne VBS dans la sourcetable')
        st, js = requete(h.port, 'GET', '/api/v1/meta')
        verifier(st == 200 and js and js['rover']['ntrip']['vbs_mountpoint'] is None,
                 'éteint : plus de point de montage VBS annoncé aux rovers')
        verifier(nb_log() == '2', 'éteint : journalisé (2 lignes)')

        print('== 5. changement fait en base par un autre programme : vu en 10 s au plus')
        q("UPDATE settings SET value = '{\"enabled\": true}' WHERE key = 'vbs:actif'")
        t0 = time.monotonic()
        vu = None
        while time.monotonic() - t0 < 15:
            if vbs_enabled(h, lect) is True:
                vu = time.monotonic() - t0
                break
            time.sleep(0.5)
        verifier(vu is not None and vu <= 11, 'changement en base vu sans redémarrage, en 10 s au plus', f'{vu}')
        q("UPDATE settings SET value = '{\"enabled\": false}' WHERE key = 'vbs:actif'")

        print('== 6. valeur illisible')
        q("UPDATE settings SET value = '{\"enabled\": \"oui\"}' WHERE key = 'vbs:actif'")
        st, js = requete(h.port, 'GET', R, jeton=admin)
        verifier(st == 200 and js['setting_unreadable'] is True and js['enabled'] is False
                 and js['origin'] == 'defaut', 'valeur illisible : valeur de départ (éteint), signalée', json.dumps(js))
        q("UPDATE settings SET value = '{\"enabled\": false}' WHERE key = 'vbs:actif'")
    finally:
        rc = h.arreter()
    verifier(rc == 0, 'arrêt propre', f'code {rc}')
    textes.append(h.texte())

    print('== 7. redémarrage avec VBS_ENABLE=1')
    env1 = dict(env, VBS_ENABLE='1')
    h2 = socle.Hub(binaire, base_url, 'essai_vbsa', hub, env1)
    try:
        verifier(h2.attendre(), 'le hub redémarre')
        admin = connexion(h2, 'admin', ADMIN)
        st, js = requete(h2.port, 'GET', R, jeton=admin)
        verifier(st == 200 and js['enabled'] is False and js['origin'] == 'reglage' and js['env_default'] is True,
                 'VBS_ENABLE=1 mais éteint dans Vigie : le réglage de Vigie prime', json.dumps(js))
        verifier(vbs_enabled(h2, admin) is False and lire(marqueur) == 'actif=0\n',
                 'le réglage de Vigie prime : VBS éteint, vbsd au repos')
    finally:
        rc = h2.arreter()
    verifier(rc == 0, 'arrêt propre (2)', f'code {rc}')
    textes.append(h2.texte())
    q("DELETE FROM settings WHERE key = 'vbs:actif'")
    h3 = socle.Hub(binaire, base_url, 'essai_vbsa', hub, env1)
    try:
        verifier(h3.attendre(), 'le hub redémarre (3)')
        admin = connexion(h3, 'admin', ADMIN)
        st, js = requete(h3.port, 'GET', R, jeton=admin)
        verifier(st == 200 and js['enabled'] is True and js['origin'] == 'defaut',
                 'sans réglage, VBS_ENABLE=1 : allumé (hub existant inchangé)', json.dumps(js))
        verifier(vbs_enabled(h3, admin) is True and lire(marqueur) == 'actif=1\n'
                 and 'STR;VBS;' in (lire(st_dat) or ''),
                 'VBS_ENABLE=1 sans réglage : sourcetable et marqueur comme avant')
    finally:
        rc = h3.arreter()
    verifier(rc == 0, 'arrêt propre (3)', f'code {rc}')
    textes.append(h3.texte())

    print('== 8. journal du hub')
    texte = '\n'.join(textes)
    socle.ECHECS.clear()
    socle.sans_rapport_assainisseur(texte, 'journal du hub')
    ECHECS.extend(socle.ECHECS)
    verifier('VBS allumé dans Vigie' in texte and 'VBS éteint dans Vigie' in texte,
             'journal : allumage et extinction notés')
    verifier('vbsd demandé' in texte and 'vbsd mis au repos' in texte, 'journal : marqueur de vbsd noté')
    verifier('VBS allumé (réglage de Vigie)' in texte, 'journal : changement vu par le cache noté')
    verifier('essai-operateur' not in texte and ADMIN not in texte and MDP not in texte,
             'journal : ni nom de compte, ni mot de passe')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, help='mh-backoffice (compilé avec les assainisseurs)')
    args = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    racine = Path(tempfile.mkdtemp(prefix='essai-vbs-actif-'))
    os.chmod(racine, 0o755)
    try:
        jouer(Path(args.c).resolve(), base_url, racine)
    finally:
        if ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_vbs_actif : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
