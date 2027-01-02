#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Demande d'action de l'hôte (mise à jour du système, du hub, nettoyage, redémarrage) : création,
annulation, transmission à l'agent et exécution par le script de l'hôte, de bout en bout.

Incident du 20/12/2026 sur le serveur d’essai : une demande « upgrade » annulée dans Vigie a été exécutée par
l'hôte 7 minutes plus tard. Cause : l'annulation (DELETE /host/request) ne changeait que la base du
hub ; l'agent avait déjà écrit le fichier de l'hôte (data/host/request, au relevé suivant, ≤ 30 s),
que personne ne retirait, et le script de l'hôte l'exécutait au premier passage de son minuteur,
sans date ni contrôle (ici le premier passage du nouvel agent, installé après la demande).

Lance le hub C seul sur une base PostgreSQL jetable (tools/base_jetable.sh), sur 127.0.0.1, avec un
jeton d'agent d'essai ; les relevés de l'agent sont envoyés par l'essai et le fichier de demande est
tenu comme le fait l'agent (même contenu) ; le script de l'hôte (deploy/host/write-host-report.py)
est appelé sur un dossier temporaire. Rien n'est exécuté (aucun apt, aucun redémarrage). Vérifie :

  - demande : l'état « demande » (action, identifiant, échéance 10 min, auteur) n'est rendu qu'à un
    agent qui le sait lire (« demande_v »: 1) ; à chaque relevé tant qu'elle est en attente ;
  - annulation : « demande » null au relevé suivant ; le script de l'hôte n'exécute rien ;
  - scénario de l'incident : demande créée puis annulée, fichier écrit avant l'annulation et laissé
    (ancien agent) : refusée par l'hôte installé après la demande ;
  - échéance : une demande de plus de 10 min est retirée au hub, refusée par l'hôte ;
  - une demande valable est exécutée une seule fois ;
  - journal : auteur (numéro du compte) de chaque demande et annulation, sans nom de compte.

  tools/base_jetable.sh python3 -I tools/essai_demande_hote.py [--c build/mh-backoffice-san]
"""
import argparse
import json
import os
import re
import runpy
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

HOTE = runpy.run_path(str(ICI.parent.parent.parent / 'deploy' / 'host' / 'write-host-report.py'))

echecs = []
passes = 0
JETON = 'jeton-agent-essai-' + secrets.token_hex(8)


def verifier(nom, ok, detail=''):
    global passes
    print(f"  {'ok   ' if ok else 'ÉCHEC'} {nom}" + (f' : {detail}' if detail and not ok else ''))
    if ok:
        passes += 1
    else:
        echecs.append(nom)


def appel(port, methode, chemin, jeton=None, corps=None):
    tetes = {'Content-Type': 'application/json'} if corps is not None else {}
    if jeton:
        tetes['Authorization'] = f'Bearer {jeton}'
    req = urllib.request.Request(f'http://127.0.0.1:{port}{chemin}', method=methode, headers=tetes,
                                 data=None if corps is None else json.dumps(corps).encode())
    try:
        with urllib.request.urlopen(req, timeout=30) as r:
            brut, statut = r.read(), r.status
    except urllib.error.HTTPError as e:
        brut, statut = e.read(), e.code
    try:
        return statut, json.loads(brut)
    except ValueError:
        return statut, None


def releve(port, nouveau=True, **mesures):
    corps = {'cpu_pct': 1.0, 'data': {}, **mesures}
    if nouveau:
        corps['demande_v'] = 1
    req = urllib.request.Request(f'http://127.0.0.1:{port}/api/v1/host/report', method='POST',
                                 headers={'Content-Type': 'application/json', 'X-Host-Token': JETON},
                                 data=json.dumps(corps).encode())
    with urllib.request.urlopen(req, timeout=30) as r:
        return r.status, json.loads(r.read())


def psql(pg_port, sql):
    p = subprocess.run(['psql', '-X', '-q', '-At', '-h', '127.0.0.1', '-p', str(pg_port), '-U', 'postgres',
                        '-d', 'essai', '-v', 'ON_ERROR_STOP=1', '-c', sql], capture_output=True, timeout=60,
                       check=True)
    return p.stdout.decode().strip()


def poser(dossier, demande):
    """Ce que fait l'agent (mh_ha_demande) : request.json écrit, ou retiré si la demande est null."""
    f = dossier / 'request.json'
    if demande is None:
        f.unlink(missing_ok=True)
        (dossier / 'request').unlink(missing_ok=True)
    else:
        f.write_text(json.dumps(demande, sort_keys=True))


def essais(args, st, racine):
    port = banc.port_libre()
    env = banc.env_hub(st, 'essai', port, racine)
    env['HOST_AGENT_TOKEN'] = JETON
    hub = banc.Hub('c-demande', Path(args.c).resolve(), env, port, racine)
    hote = racine / 'hote'
    hote.mkdir()
    try:
        hub.attendre(120)
        s, v = appel(port, 'POST', '/api/v1/auth/login', corps={'username': 'admin', 'password': st['admin_password']})
        admin = v['token']
        id_admin = psql(st['pg_port'], "SELECT id FROM users WHERE username = 'admin'")

        print('Alertes des relevés de la machine')

        def mesurer(cle, attendu, nom, **mesures):
            statut, _ = releve(port, **mesures)
            nb = psql(st['pg_port'], "SELECT count(*) FROM alerts WHERE key = 'host:" + cle
                      + "' AND resolved_at IS NULL")
            verifier(nom, statut == 200 and nb == str(attendu), f'HTTP {statut}, alertes {nb}')

        for synchrone, duree, attendu in [(None, 900, 0), (False, 899, 0), (False, 900, 1),
                                          (False, 930, 1), (None, 0, 1), (True, 0, 0)]:
            mesurer('clock', attendu, f'horloge {synchrone}, {duree} s, {attendu} alerte',
                    data={'clock': {'synchronized': synchrone, 'unsynced_s': duree}})
        def inventaire(etat, age=0):
            return {'at': time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime(time.time() - age)), 'firewall': etat}

        mesurer('firewall', 0, 'état sans date', updates={'firewall': 'absent'})
        mesurer('firewall', 0, 'ancien relevé ignoré', updates=inventaire('absent', 7200))
        mesurer('firewall', 0, 'date future ignorée', updates=inventaire('absent', -7200))
        for etat, attendu in [('unmanaged', 0), ('unknown', 0), ('absent', 1), ('absent', 1),
                              ('temporary', 1), ('unknown', 1), ('enabled', 0), ('temporary', 0),
                              ('absent', 1), ('unmanaged', 0)]:
            mesurer('firewall', attendu, f'pare-feu {etat}, {attendu} alerte', updates=inventaire(etat))
            if etat == 'absent':
                mesurer('firewall', 1, 'pas de résolution sur un ancien relevé', updates=inventaire('enabled', 7200))

        print('Ancien agent : réponse inchangée')
        s, v = releve(port, nouveau=False)
        verifier('relevé sans demande_v : pas de champ « demande »', s == 200 and 'demande' not in v, json.dumps(v))
        s, v = releve(port)
        verifier('relevé demande_v : « demande » null', s == 200 and 'demande' in v and v['demande'] is None, json.dumps(v))

        print("Scénario de l'incident : demande puis annulation")
        s, v = appel(port, 'POST', '/api/v1/host/request', admin, {'action': 'upgrade'})
        verifier('demande upgrade enregistrée', s == 200 and v['action'] == 'upgrade', f'{s} {v}')
        s, ancien = releve(port, nouveau=False)
        verifier('ancien agent : request rendue une fois', ancien.get('request') == 'upgrade', json.dumps(ancien))
        (hote / 'request').write_text('upgrade\n')  # ce qu'écrivait l'ancien agent, jamais retiré
        s, v = releve(port)
        d = v.get('demande') or {}
        verifier('demande rendue : action, identifiant, échéance, auteur',
                 d.get('action') == 'upgrade' and re.fullmatch(r'\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d\.\d{6}Z', d.get('id', ''))
                 and d.get('requested_by') == 'admin' and d.get('not_after', '') > d.get('requested_at', 'z'), json.dumps(v))
        s, v2 = releve(port)
        verifier('rendue à chaque relevé tant qu\'en attente', v2.get('demande') == d, json.dumps(v2))
        poser(hote, d)
        s, v = appel(port, 'DELETE', '/api/v1/host/request', admin)
        verifier('annulation', s == 200, f'{s} {v}')
        s, v = releve(port)
        verifier('après annulation : « demande » null', 'demande' in v and v['demande'] is None, json.dumps(v))
        poser(hote, v['demande'])
        verifier("fichiers de l'hôte retirés par l'agent", not (hote / 'request.json').exists()
                 and not (hote / 'request').exists())
        verifier("l'hôte n'exécute rien", HOTE['take_request'](hote) == '')

        print("Ancien fichier resté avant l'installation du nouvel agent")
        (hote / 'request').write_text('upgrade\n')
        os.utime(hote / 'request', (time.time() - 120, time.time() - 120))
        poser(hote, d)  # demande annulée, fichier laissé (agent arrêté avant l'annulation)
        HOTE['mark_installed'](hote)
        verifier("refusées : demande d'avant l'installation de l'agent", HOTE['take_request'](hote) == '')
        verifier('fichiers consommés sans exécution', not (hote / 'request.json').exists()
                 and not (hote / 'request').exists())

        print('Demande valable : exécutée une seule fois')
        time.sleep(1.1)
        s, v = appel(port, 'POST', '/api/v1/host/request', admin, {'action': 'prune'})
        s, v = releve(port)
        poser(hote, v['demande'])
        verifier('exécutée', HOTE['take_request'](hote) == 'prune')
        poser(hote, v['demande'])  # agent redémarré : même demande réécrite
        verifier('pas deux fois', HOTE['take_request'](hote) == '')
        s, v = releve(port)
        poser(hote, v['demande'])
        s, v = appel(port, 'DELETE', '/api/v1/host/request', admin)

        print('Échéance de 10 min')
        s, v = appel(port, 'POST', '/api/v1/host/request', admin, {'action': 'reboot'})
        s, v = releve(port)
        perimee = v['demande']
        psql(st['pg_port'], "UPDATE host_state SET requested_at = now() - interval '11 minutes'")
        s, v = releve(port)
        verifier('retirée au hub après 10 min', v.get('demande') is None and v.get('request') is None, json.dumps(v))
        verifier('état : plus de demande en attente', appel(port, 'GET', '/api/v1/host', admin)[1]['state']['request'] is None)
        perimee['not_after'] = time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime(time.time() - 60))
        poser(hote, perimee)
        verifier("refusée par l'hôte une fois l'échéance passée", HOTE['take_request'](hote) == '')
    finally:
        rc = hub.arreter()
    verifier('arrêt propre', rc == 0, f'code {rc}')
    journal = (racine / 'c-demande.log').read_text(errors='replace')
    verifier('journal : auteur de la demande', f"demande d'action serveur (upgrade) par le compte n°{id_admin}" in journal)
    verifier("journal : auteur de l'annulation", f"demande d'action serveur (upgrade) annulée par le compte n°{id_admin}" in journal)
    verifier('journal sans rapport d\'assainisseur', 'ERROR: AddressSanitizer' not in journal
             and 'runtime error' not in journal and 'LeakSanitizer' not in journal)
    verifier('journal sans mot de passe ni jeton', st['admin_password'] not in journal and JETON not in journal)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', default=str(ICI.parent / 'build' / 'mh-backoffice-san'))
    args = ap.parse_args()
    url = os.environ.get('MH_PUB_DB_URL', '')
    m = re.match(r'postgres://postgres@127\.0\.0\.1:(\d+)/postgres', url)
    if not m:
        sys.exit('essai_demande_hote : à lancer par tools/base_jetable.sh (MH_PUB_DB_URL absent)')
    pg_port = int(m.group(1))
    racine = Path(tempfile.mkdtemp(prefix='essai-demande-hote.'))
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
    print(f'essai_demande_hote : {passes} vérifications passées, {len(echecs)} échec(s)'
          + (' : ' + ', '.join(echecs) if echecs else ''))
    sys.exit(code)


if __name__ == '__main__':
    main()
