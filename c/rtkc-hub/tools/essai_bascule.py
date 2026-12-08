#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Essai des routes du contrôle de bascule du hub C (src/routes_bascule.c), sur 127.0.0.1.

Lance le hub C seul sur une base PostgreSQL jetable (tools/base_jetable.sh, qui donne son adresse
dans MH_PUB_DB_URL ; le hub applique lui-même les migrations), puis vérifie :

  - fermé par défaut : sans MH_BASCULE_DIR, 403 après le contrôle du compte, 401 sans compte ;
  - ouvert : lecture des réglages (choix recommandés, outil éteint), rien n'est créé par une lecture ;
  - enregistrement par un administrateur seulement ; valeurs hors bornes refusées (conservation de
    182 jours au plus, jamais 183) sans toucher au fichier ; champ inconnu refusé ;
  - le fichier écrit par le hub est relu par deploy/bascule/controle-bascule.sh (mêmes valeurs) ;
  - un relevé produit par le script sur la base du hub apparaît dans la liste (nom et date), un
    relevé trop vieux est signalé, et le hub n'en lit ni n'en supprime aucun ;
  - un fichier de réglages abîmé à la main est signalé (409), puis réparé par un enregistrement ;
  - arrêt propre, journal sans rapport d'assainisseur.

  tools/base_jetable.sh python3 -I tools/essai_bascule.py [--c build/mh-backoffice-san]

Code de sortie : 0 si tout passe, 1 sinon. Les mots de passe sont tirés au hasard à chaque
passage et ne sont jamais affichés.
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
import time
import urllib.error
import urllib.request
from pathlib import Path

ICI = Path(__file__).resolve().parent
RACINE = ICI.parent.parent.parent
SCRIPT = RACINE / 'deploy' / 'bascule' / 'controle-bascule.sh'
sys.path.insert(0, str(ICI.parent / 'banc'))
import banc  # noqa: E402

echecs = []
passes = 0


def verifier(nom, ok, detail=''):
    global passes
    print(f"  {'ok   ' if ok else 'ÉCHEC'} {nom}" + (f' : {detail}' if detail and not ok else ''))
    if ok:
        passes += 1
    else:
        echecs.append(nom)


def appel(port, methode, chemin, jeton=None, corps=None):
    """(statut, JSON ou None)."""
    tetes = {'Content-Type': 'application/json'} if corps is not None else {}
    if jeton:
        tetes['Authorization'] = f'Bearer {jeton}'
    req = urllib.request.Request(f'http://127.0.0.1:{port}{chemin}', method=methode, headers=tetes,
                                 data=None if corps is None else json.dumps(corps).encode())
    try:
        with urllib.request.urlopen(req, timeout=20) as r:
            brut, statut = r.read(), r.status
    except urllib.error.HTTPError as e:
        brut, statut = e.read(), e.code
    try:
        return statut, json.loads(brut)
    except ValueError:
        return statut, None


def connexion(port, nom, mdp):
    statut, v = appel(port, 'POST', '/api/v1/auth/login', corps={'username': nom, 'password': mdp})
    if statut != 200:
        raise RuntimeError(f'connexion de {nom} refusée ({statut})')
    return v['token']


def script(dossier, env, *args):
    p = subprocess.run(['sh', str(SCRIPT), '--dossier', str(dossier), *args], env=env, capture_output=True,
                       timeout=120)
    return p.returncode, p.stdout.decode(errors='replace') + p.stderr.decode(errors='replace')


def message(v):
    return json.dumps(v, ensure_ascii=False) if v is not None else ''


def essais(args, st, racine, pg_env):
    dossier = racine / 'bascule'
    C = '/api/v1/bascule/controle'

    print('Fermé par défaut (sans MH_BASCULE_DIR)')
    port = banc.port_libre()
    hub = banc.Hub('c-ferme', Path(args.c).resolve(), banc.env_hub(st, 'essai', port, racine), port, racine)
    try:
        hub.attendre(120)
        admin = connexion(port, 'admin', st['admin_password'])
        s, v = appel(port, 'GET', C)
        verifier('sans compte : 401', s == 401, f'{s}')
        s, v = appel(port, 'GET', C, admin)
        verifier('administrateur : 403, fonction fermée', s == 403 and 'MH_BASCULE_DIR' in message(v), f'{s} {message(v)}')
        s, v = appel(port, 'PUT', C, admin, {'actif': True})
        verifier('enregistrement : 403 aussi', s == 403, f'{s}')
        verifier('aucun dossier créé', not dossier.exists())
        s, v = appel(port, 'DELETE', C, admin)
        verifier('autre méthode : 405', s == 405, f'{s}')
    finally:
        rc = hub.arreter()
    verifier('arrêt propre (fermé)', rc == 0, f'code {rc}')

    print('Ouvert (MH_BASCULE_DIR)')
    port = banc.port_libre()
    env = banc.env_hub(st, 'essai', port, racine)
    env['MH_BASCULE_DIR'] = str(dossier)
    hub = banc.Hub('c-ouvert', Path(args.c).resolve(), env, port, racine)
    try:
        hub.attendre(120)
        admin = connexion(port, 'admin', st['admin_password'])
        mdp_op = secrets.token_urlsafe(18)
        s, v = appel(port, 'POST', '/api/v1/users', admin, {'username': 'essai-operateur', 'password': mdp_op,
                                                             'role': 'operator'})
        verifier('compte opérateur créé pour l\'essai', s in (200, 201), f'{s} {message(v)}')
        operateur = connexion(port, 'essai-operateur', mdp_op)

        s, v = appel(port, 'GET', C)
        verifier('sans compte : 401', s == 401, f'{s}')
        s, v = appel(port, 'GET', C, admin)
        attendu = {'actif': False, 'facteur_docker': 5, 'facteur_sauvegardes': 2, 'reserve_mo': 9000,
                   'seuil_disque_pct': 90, 'conservation_jours': 182, 'lignes_max_empreinte': 0,
                   'tables_prevues': ['_sqlx_migrations']}
        verifier('lecture : 200, ouvert', s == 200 and v.get('enabled') is True, f'{s} {message(v)}')
        verifier('réglages = choix recommandés, outil éteint', v and v.get('settings') == attendu, message(v))
        verifier('choix recommandés rendus à part', v and v.get('defaults') == attendu, message(v))
        verifier('aucun relevé', v and v.get('releves') == [] and v.get('releves_total') == 0
                 and v.get('releves_expired') == 0, message(v))
        verifier('dossier inscriptible signalé', v and v.get('dir_writable') is True, message(v))
        verifier('une lecture ne crée rien', not dossier.exists())
        s, v = appel(port, 'GET', C, operateur)
        verifier('opérateur : lecture permise', s == 200, f'{s}')
        s, v = appel(port, 'PUT', C, operateur, {'actif': True})
        verifier('opérateur : enregistrement refusé (403)', s == 403, f'{s}')
        verifier('rien d\'écrit par le refus', not dossier.exists())

        rc, sortie = script(dossier, pg_env, 'releve')
        verifier('le script est éteint tant que le back-office ne l\'allume pas (code 3)', rc == 3, f'{rc} {sortie}')

        s, v = appel(port, 'PUT', C, admin, {'actif': True, 'conservation_jours': 90})
        verifier('administrateur : enregistrement', s == 200 and v['settings']['actif'] is True
                 and v['settings']['conservation_jours'] == 90 and v['settings']['reserve_mo'] == 9000,
                 f'{s} {message(v)}')
        f = dossier / 'reglages.conf'
        verifier('fichier écrit, lisible par son propriétaire seulement',
                 f.is_file() and (f.stat().st_mode & 0o777) == 0o600)
        verifier('pas de fichier provisoire laissé', sorted(p.name for p in dossier.iterdir()) == ['reglages.conf'])
        rc, sortie = script(dossier, pg_env, 'reglages')
        verifier('le script relit le fichier du hub', rc == 0 and re.search(r'^actif +oui$', sortie, re.M)
                 and re.search(r'^conservation_jours +90$', sortie, re.M), f'{rc} {sortie}')
        s, v = appel(port, 'PUT', C, admin, {'tables_prevues': ['_sqlx_migrations', 'sessions'], 'seuil_disque_pct': 85})
        verifier('champs absents gardés (actif, conservation)', s == 200 and v['settings']['actif'] is True
                 and v['settings']['conservation_jours'] == 90 and v['settings']['seuil_disque_pct'] == 85
                 and v['settings']['tables_prevues'] == ['_sqlx_migrations', 'sessions'], f'{s} {message(v)}')
        avant = f.read_bytes()

        print('Refus (le fichier ne change pas)')
        for nom, corps, mot in (
                ('conservation de 183 jours', {'conservation_jours': 183}, '6 mois'),
                ('conservation de 184 jours', {'conservation_jours': 184}, '6 mois'),
                ('conservation de 0 jour', {'conservation_jours': 0}, 'conservation_jours'),
                ('seuil de 100 %', {'seuil_disque_pct': 100}, 'seuil_disque_pct'),
                ('facteur de 21', {'facteur_docker': 21}, 'facteur_docker'),
                ('réserve négative', {'reserve_mo': -1}, 'reserve_mo'),
                ('nom de table avec point-virgule', {'tables_prevues': ['bases;DROP TABLE users']}, 'tables_prevues'),
                ('nom de table avec virgule', {'tables_prevues': ['a,b']}, 'tables_prevues'),
                ('nom de table vide', {'tables_prevues': ['']}, 'tables_prevues'),
                ('nom de table avec octet nul', {'tables_prevues': ['a\u0000b']}, 'tables_prevues'),
                ('33 tables', {'tables_prevues': [f't{i}' for i in range(33)]}, 'tables_prevues')):
            s, v = appel(port, 'PUT', C, admin, corps)
            verifier(f'{nom} : 400', s == 400 and mot in message(v), f'{s} {message(v)}')
        s, v = appel(port, 'PUT', C, admin, {'actif': True, 'inconnu': 1})
        verifier('champ inconnu : refusé', s in (400, 422), f'{s} {message(v)}')
        s, v = appel(port, 'PUT', C, admin, {'actif': 'oui'})
        verifier('mauvais type : refusé', s in (400, 422), f'{s} {message(v)}')
        verifier('fichier inchangé après tous les refus', f.read_bytes() == avant)

        print('Relevés : faits par le script, montrés par le hub')
        rc, sortie = script(dossier, pg_env, 'releve', '--etiquette', 'avant', '--appliquer')
        verifier('le script, allumé par le back-office, garde un relevé', rc == 0, f'{rc} {sortie}')
        vieux = dossier / 'releves' / time.strftime('releve-%Y%m%dT%H%M%SZ-vieux.txt', time.gmtime(time.time() - 91 * 86400))
        vieux.write_text('releve-bascule 1\nfin 0\n')
        (dossier / 'releves' / 'notes.txt').write_text('pas un relevé\n')
        s, v = appel(port, 'GET', C, operateur)
        noms = [r['name'] for r in v['releves']] if v else []
        verifier('deux relevés listés, le plus récent d\'abord', s == 200 and len(noms) == 2
                 and noms[0].endswith('-avant.txt') and noms[1] == vieux.name and v['releves_total'] == 2, message(v))
        verifier('le relevé de 91 jours dépasse la conservation de 90', v and v['releves_expired'] == 1
                 and v['releves'][1]['expired'] is True and v['releves'][0]['expired'] is False, message(v))
        verifier('le contenu des relevés n\'est pas servi', 'stream_qc' not in message(v) and 'colonnes' not in message(v)
                 and 'releve-bascule' not in message(v))
        verifier('le hub ne supprime aucun relevé', vieux.exists())

        print('Fichier abîmé à la main')
        f.write_text('actif=oui\nconservation_jours=999\n')
        s, v = appel(port, 'GET', C, admin)
        verifier('lecture : 409, dit clairement', s == 409 and 'reglages.conf' in message(v), f'{s} {message(v)}')
        s, v = appel(port, 'PUT', C, admin, {'actif': False})
        verifier('un enregistrement le répare (choix recommandés)', s == 200 and v['settings']['actif'] is False
                 and v['settings']['conservation_jours'] == 182, f'{s} {message(v)}')
        rc, sortie = script(dossier, pg_env, 'releve')
        verifier('le script est de nouveau éteint (code 3)', rc == 3, f'{rc}')
    finally:
        rc = hub.arreter()
    verifier('arrêt propre (ouvert)', rc == 0, f'code {rc}')
    for nom in ('c-ferme.log', 'c-ouvert.log'):
        journal = (racine / nom).read_text(errors='replace')
        verifier(f'{nom} sans rapport d\'assainisseur',
                 'ERROR: AddressSanitizer' not in journal and 'runtime error' not in journal
                 and 'LeakSanitizer' not in journal)
        verifier(f'{nom} sans mot de passe', st['admin_password'] not in journal)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', default=str(ICI.parent / 'build' / 'mh-backoffice-san'))
    args = ap.parse_args()
    url = os.environ.get('MH_PUB_DB_URL', '')
    m = re.match(r'postgres://postgres@127\.0\.0\.1:(\d+)/postgres', url)
    if not m:
        sys.exit('essai_bascule : à lancer par tools/base_jetable.sh (MH_PUB_DB_URL absent)')
    pg_port = int(m.group(1))
    racine = Path(tempfile.mkdtemp(prefix='essai-bascule-hub.'))
    # Grappe jetable en « trust » sur la boucle locale : le mot de passe de la base n'est pas vérifié.
    st = {'pg_port': pg_port, 'port_ferme': banc.reserver_port_ferme(), 'hub_db_password': 'sans-objet',
          'jwt_secret': secrets.token_urlsafe(48), 'admin_password': secrets.token_urlsafe(18),
          'mapi_password': secrets.token_urlsafe(18)}
    psql = ['psql', '-X', '-q', '-h', '127.0.0.1', '-p', str(pg_port), '-U', 'postgres', '-d', 'postgres',
            '-v', 'ON_ERROR_STOP=1']
    subprocess.run(psql + ['-c', 'CREATE ROLE hub LOGIN', '-c', 'CREATE DATABASE essai OWNER hub',
                           '-c', 'CREATE ROLE lecteur LOGIN', '-c', 'GRANT pg_read_all_data TO lecteur'],
                   check=True, timeout=60)
    # Le script lit la base du hub avec un compte qui n'a que le droit de lire.
    pg_env = {'PATH': os.environ.get('PATH', '/usr/bin:/bin'), 'PGHOST': '127.0.0.1', 'PGPORT': str(pg_port),
              'PGUSER': 'lecteur', 'PGDATABASE': 'essai'}
    code = 1
    try:
        essais(args, st, racine, pg_env)
        code = 1 if echecs else 0
    finally:
        shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_bascule : {passes} vérifications passées, {len(echecs)} échec(s)'
          + (' : ' + ', '.join(echecs) if echecs else ''))
    sys.exit(code)


if __name__ == '__main__':
    main()
