#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Essai de la route de l'état de la bascule du caster (src/routes_secours_caster.c), sur 127.0.0.1.

Lance le hub C seul sur une base PostgreSQL jetable (tools/base_jetable.sh), puis vérifie :

  - fermé par défaut : sans MH_SECOURS_CASTER_ETAT, 403 après le contrôle du compte, 401 sans compte ;
  - chemin relatif refusé au démarrage ;
  - ouvert : fichier absent (present false, rien n'est créé) ; fichier tel que l'écrit le décideur
    (rendu champ par champ, âge du fichier) ; opérateur : lecture permise ; écriture : 405 ;
  - fichier refusé en entier (409, sans rien rendre de son contenu) : clé inconnue, valeur hors
    liste, texte de contrôle, trop grand, lien symbolique, dossier ;
  - le hub ne modifie jamais le fichier ;
  - avec --decideur CHEMIN (programme caster-bascule du dépôt du caster) : le fichier écrit par le
    vrai décideur, en mode observation, est relu et rendu tel quel ;
  - arrêt propre, journal sans rapport d'assainisseur.

  tools/base_jetable.sh python3 -I tools/essai_secours_caster.py [--c build/mh-backoffice-san]
                                                              [--decideur .../caster-bascule]

Code de sortie : 0 si tout passe, 1 sinon. Les mots de passe sont tirés au hasard à chaque
passage et ne sont jamais affichés.
"""
import argparse
import base64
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
sys.path.insert(0, str(ICI.parent / 'banc'))
import banc  # noqa: E402

echecs = []
passes = 0
R = '/api/v1/bascule/caster'

ETAT = {
    'version': 1, 'etat': 'basculee', 'mode': 'automatique', 'bascule_1': 1797304335, 'bascule_2': 0,
    'heure': 1797304340, 'decision': 'basculer', 'quorum': 2, 'voix_panne': 3, 'voix_secours': 3,
    'voix_retour': 0, 'retour_permis': False, 'dns_actif': True, 'dns_nom': 'caster.secours.test.',
    'dns_lu': '192.0.2.2', 'dns_resultat': 'mise à jour faite et relue', 'alerte': '',
    'observateurs': [
        {'nom': 'hub', 'joint': True, 'avance': True, 'panne': True, 'principal_ok': False, 'secours': 'ok',
         'tour': 184, 'reussies': 0},
        {'nom': 'temoin', 'joint': False, 'avance': False, 'panne': False, 'principal_ok': False,
         'secours': 'absent', 'tour': 0, 'reussies': 0}]}


def verifier(nom, ok, detail=''):
    global passes
    print(f"  {'ok   ' if ok else 'ÉCHEC'} {nom}" + (f' : {detail}' if detail and not ok else ''))
    if ok:
        passes += 1
    else:
        echecs.append(nom)


def appel(port, methode, chemin, jeton=None):
    tetes = {'Authorization': f'Bearer {jeton}'} if jeton else {}
    req = urllib.request.Request(f'http://127.0.0.1:{port}{chemin}', method=methode, headers=tetes)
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
    statut, v = appel_corps(port, '/api/v1/auth/login', {'username': nom, 'password': mdp})
    if statut != 200:
        raise RuntimeError(f'connexion de {nom} refusée ({statut})')
    return v['token']


def appel_corps(port, chemin, corps, jeton=None):
    tetes = {'Content-Type': 'application/json'}
    if jeton:
        tetes['Authorization'] = f'Bearer {jeton}'
    req = urllib.request.Request(f'http://127.0.0.1:{port}{chemin}', method='POST', headers=tetes,
                                 data=json.dumps(corps).encode())
    try:
        with urllib.request.urlopen(req, timeout=20) as r:
            return r.status, json.loads(r.read())
    except urllib.error.HTTPError as e:
        return e.code, None


def message(v):
    return json.dumps(v, ensure_ascii=False) if v is not None else ''


def texte_decideur(e):
    """Même mise en forme que caster-bascule (une clé par ligne)."""
    lignes = [f'"{k}": {json.dumps(v, ensure_ascii=False)}' for k, v in e.items() if k != 'observateurs']
    obs = ', '.join(json.dumps(o, ensure_ascii=False) for o in e['observateurs'])
    return '{\n' + ',\n'.join(lignes) + f',\n"observateurs": [{obs}]\n}}\n'


def essais(args, st, racine):
    fichier = racine / 'etat-bascule.json'

    print('Fermé par défaut (sans MH_SECOURS_CASTER_ETAT)')
    port = banc.port_libre()
    hub = banc.Hub('c-ferme', Path(args.c).resolve(), banc.env_hub(st, 'essai', port, racine), port, racine)
    try:
        hub.attendre(120)
        admin = connexion(port, 'admin', st['admin_password'])
        s, v = appel(port, 'GET', R)
        verifier('sans compte : 401', s == 401, f'{s}')
        s, v = appel(port, 'GET', R, admin)
        verifier('administrateur : 403, fonction fermée', s == 403 and 'MH_SECOURS_CASTER_ETAT' in message(v),
                 f'{s} {message(v)}')
    finally:
        rc = hub.arreter()
    verifier('arrêt propre (fermé)', rc == 0, f'code {rc}')

    print('Chemin relatif refusé')
    port = banc.port_libre()
    env = banc.env_hub(st, 'essai', port, racine)
    env['MH_SECOURS_CASTER_ETAT'] = 'etat-bascule.json'
    p = subprocess.run([str(Path(args.c).resolve())], env=env, capture_output=True, timeout=60, cwd=racine)
    verifier('démarrage refusé', p.returncode != 0 and b'MH_SECOURS_CASTER_ETAT' in p.stderr + p.stdout,
             f'{p.returncode}')

    print('Ouvert (MH_SECOURS_CASTER_ETAT)')
    port = banc.port_libre()
    env = banc.env_hub(st, 'essai', port, racine)
    env['MH_SECOURS_CASTER_ETAT'] = str(fichier)
    hub = banc.Hub('c-ouvert', Path(args.c).resolve(), env, port, racine)
    try:
        hub.attendre(120)
        admin = connexion(port, 'admin', st['admin_password'])
        mdp_op = secrets.token_urlsafe(18)
        s, v = appel_corps(port, '/api/v1/users', {'username': 'essai-operateur', 'password': mdp_op,
                                                   'role': 'operator'}, admin)
        verifier('compte opérateur créé pour l\'essai', s in (200, 201), f'{s}')
        operateur = connexion(port, 'essai-operateur', mdp_op)

        s, v = appel(port, 'GET', R)
        verifier('sans compte : 401', s == 401, f'{s}')
        s, v = appel(port, 'GET', R, admin)
        verifier('fichier absent : present false', s == 200 and v == {'enabled': True, 'present': False,
                                                                       'age_s': None, 'state': None}, f'{s} {message(v)}')
        verifier('une lecture ne crée rien', not fichier.exists())

        fichier.write_text(texte_decideur(ETAT))
        avant = fichier.read_bytes()
        os.utime(fichier, (time.time() - 30, time.time() - 30))
        s, v = appel(port, 'GET', R, admin)
        verifier('fichier du décideur rendu champ par champ', s == 200 and v and v.get('present') is True
                 and v.get('state') == ETAT, f'{s} {message(v)}')
        verifier('âge du fichier rendu', v and isinstance(v.get('age_s'), int) and 29 <= v['age_s'] <= 120,
                 message(v))
        s, v = appel(port, 'GET', R, operateur)
        verifier('opérateur : lecture permise', s == 200 and v and v.get('state') == ETAT, f'{s}')
        for m in ('PUT', 'POST', 'DELETE'):
            s, v = appel(port, m, R, admin)
            verifier(f'{m} : 405 (lecture seule)', s == 405, f'{s}')
        verifier('le hub n\'a pas touché au fichier', fichier.read_bytes() == avant)

        print('Fichiers refusés en entier (409)')
        cas = []
        e = dict(ETAT, inconnue=1)
        cas.append(('clé inconnue', texte_decideur(e)))
        e = dict(ETAT)
        del e['alerte']
        cas.append(('clé manquante', texte_decideur(e)))
        cas.append(('état hors liste', texte_decideur(dict(ETAT, etat='forcee'))))
        cas.append(('quorum hors bornes', texte_decideur(dict(ETAT, quorum=9))))
        cas.append(('texte de contrôle', texte_decideur(dict(ETAT, alerte='\u001b[31mrouge'))))
        cas.append(('nom DNS avec balise', texte_decideur(dict(ETAT, dns_nom='<b>x</b>'))))
        cas.append(('clé en double', texte_decideur(ETAT).replace('"version": 1,', '"version": 1,\n"version": 1,')))
        cas.append(('JSON tronqué', texte_decideur(ETAT)[:200]))
        cas.append(('trop grand', texte_decideur(ETAT) + ' ' * 8192))
        for nom, texte in cas:
            fichier.write_text(texte)
            s, v = appel(port, 'GET', R, admin)
            verifier(f'{nom} : 409, rien du contenu rendu', s == 409 and 'state' not in (v or {})
                     and 'caster.secours.test' not in message(v), f'{s} {message(v)}')
        vrai = racine / 'vrai.json'
        vrai.write_text(texte_decideur(ETAT))
        fichier.unlink()
        os.symlink(vrai, fichier)
        s, v = appel(port, 'GET', R, admin)
        verifier('lien symbolique : jamais suivi (409)', s == 409, f'{s} {message(v)}')
        fichier.unlink()
        fichier.mkdir()
        s, v = appel(port, 'GET', R, admin)
        verifier('dossier à la place du fichier : 409', s == 409, f'{s}')
        fichier.rmdir()

        if args.decideur:
            print('Fichier écrit par le vrai décideur (caster-bascule, mode observation)')
            cle = racine / 'vote.cle'
            cle.write_text(base64.b64encode(secrets.token_bytes(32)).decode() + '\n')
            cle.chmod(0o600)
            fermes = [banc.port_libre() for _ in range(3)]
            cmd = [args.decideur]
            for nom, p_ in zip(('hub', 'secours', 'temoin'), fermes):
                cmd += ['--observateur', f'{nom},127.0.0.1:{p_},{cle}']
            cmd += ['--principal', '192.0.2.1', '--secours', '192.0.2.2', '--etat', str(fichier), '--tours', '2',
                    '--periode', '200', '--delai', '100']
            p = subprocess.run(cmd, capture_output=True, timeout=60)
            verifier('caster-bascule a tourné (mode observation, rien envoyé)', p.returncode == 0
                     and fichier.is_file(), f'{p.returncode} {p.stderr[-300:]!r}')
            s, v = appel(port, 'GET', R, admin)
            relu = json.loads(fichier.read_text()) if fichier.is_file() else None
            verifier('rendu à l\'identique', s == 200 and v and v.get('state') == relu, f'{s} {message(v)}')
            verifier('décision « quorum_injoignable », mode observation, DNS éteint',
                     v and v['state']['decision'] == 'quorum_injoignable' and v['state']['mode'] == 'observation'
                     and v['state']['dns_actif'] is False and len(v['state']['observateurs']) == 3, message(v))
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
    ap.add_argument('--decideur', default='')
    args = ap.parse_args()
    url = os.environ.get('MH_PUB_DB_URL', '')
    m = re.match(r'postgres://postgres@127\.0\.0\.1:(\d+)/postgres', url)
    if not m:
        sys.exit('essai_secours_caster : à lancer par tools/base_jetable.sh (MH_PUB_DB_URL absent)')
    pg_port = int(m.group(1))
    racine = Path(tempfile.mkdtemp(prefix='essai-secours-caster.'))
    st = {'pg_port': pg_port, 'port_ferme': banc.reserver_port_ferme(), 'hub_db_password': 'sans-objet',
          'jwt_secret': secrets.token_urlsafe(48), 'admin_password': secrets.token_urlsafe(18),
          'mapi_password': secrets.token_urlsafe(18)}
    psql = ['psql', '-X', '-q', '-h', '127.0.0.1', '-p', str(pg_port), '-U', 'postgres', '-d', 'postgres',
            '-v', 'ON_ERROR_STOP=1']
    subprocess.run(psql + ['-c', 'CREATE ROLE hub LOGIN', '-c', 'CREATE DATABASE essai OWNER hub'],
                   check=True, timeout=60)
    code = 1
    try:
        essais(args, st, racine)
        code = 1 if echecs else 0
    finally:
        shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_secours_caster : {passes} vérifications passées, {len(echecs)} échec(s)'
          + (' : ' + ', '.join(echecs) if echecs else ''))
    sys.exit(code)


if __name__ == '__main__':
    main()
