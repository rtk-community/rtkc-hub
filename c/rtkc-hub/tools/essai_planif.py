#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Essai des actions de l'agent hôte planifiées dans une fenêtre de maintenance (hub C :
src/routes_planif.c, src/planif.c, appel dans POST /host/report de src/routes_host.c).

Lance le hub C seul sur une base PostgreSQL jetable (tools/base_jetable.sh), sur 127.0.0.1, avec
un dossier de fenêtres (MH_MAINTENANCE_DIR) et un jeton d'agent (HOST_AGENT_TOKEN) d'essai ; les
relevés de l'agent sont envoyés par l'essai (aucun agent, rien n'est exécuté). Vérifie :

  - désactivé par défaut : planification refusée (409), relevé de l'agent inchangé (aucune
    demande, aucune ligne de réglage créée) ;
  - droits : 401 sans compte, 403 pour l'opérateur ;
  - activation journalisée ; refus d'une action inconnue, d'une fenêtre inconnue, annulée ou déjà
    commencée, d'une seconde action de même sorte ;
  - mise à jour du hub refusée tant que l'agent ne dit pas la signature vérifiée ; acceptée
    ensuite ; non transmise si la signature n'est plus dite vérifiée au relevé ;
  - transmission au premier relevé pendant la fenêtre, une seule action à la fois, jamais avant ;
    abandon (noté) quand la fenêtre est annulée ;
  - désactivation : actions planifiées effacées, notée ; journal sans nom de compte, sans rapport
    d'assainisseur.

  tools/base_jetable.sh python3 -I tools/essai_planif.py [--c build/mh-backoffice-san]
"""
import argparse
import concurrent.futures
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


def connexion(port, nom, mdp):
    statut, v = appel(port, 'POST', '/api/v1/auth/login', corps={'username': nom, 'password': mdp})
    if statut != 200:
        raise RuntimeError(f'connexion refusée ({statut})')
    return v['token']


def psql(pg_port, sql):
    p = subprocess.run(['psql', '-X', '-q', '-At', '-h', '127.0.0.1', '-p', str(pg_port), '-U', 'postgres',
                        '-d', 'essai', '-v', 'ON_ERROR_STOP=1', '-c', sql], capture_output=True, timeout=60,
                       check=True)
    return p.stdout.decode().strip()


def message(v):
    return json.dumps(v, ensure_ascii=False) if v is not None else ''


P = '/api/v1/host/scheduled'
JETON = 'jeton-agent-essai-' + secrets.token_hex(8)


def releve(port, updates=None):
    corps = {'cpu_pct': 1.0, 'data': {}}
    if updates is not None:
        corps['updates'] = updates
    req = urllib.request.Request(f'http://127.0.0.1:{port}/api/v1/host/report', method='POST',
                                 headers={'Content-Type': 'application/json', 'X-Host-Token': JETON},
                                 data=json.dumps(corps).encode())
    with urllib.request.urlopen(req, timeout=30) as r:
        return r.status, json.loads(r.read())


def heure(t):
    return time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime(t))


def fenetre(port, jeton, debut, fin):
    s, v = appel(port, 'POST', '/api/v1/maintenance/windows', jeton,
                 {'start': heure(debut), 'end': heure(fin), 'kind': 'autre', 'scope': 'deux',
                  'reason': 'essai de planification'})
    if s not in (200, 201):
        raise RuntimeError(f'fenêtre refusée : {s} {message(v)}')
    return v['id'] if 'id' in v else v['window']['id']


def demande_attente(pg_port):
    return psql(pg_port, "SELECT coalesce(request, '-') || ' ' || coalesce(requested_by, '-') FROM host_state WHERE id = 1")


def essais(args, st, racine):
    port = banc.port_libre()
    env = banc.env_hub(st, 'essai', port, racine)
    (racine / 'maintenance').mkdir(mode=0o700)
    env['MH_MAINTENANCE_DIR'] = str(racine / 'maintenance')
    env['HOST_AGENT_TOKEN'] = JETON
    (racine / 'host').mkdir()
    env['HUB_HOST_DIR'] = str(racine / 'host')
    hub = banc.Hub('c-planif', Path(args.c).resolve(), env, port, racine)
    secrets_vus = [st['admin_password'], JETON]
    try:
        hub.attendre(120)
        admin = connexion(port, 'admin', st['admin_password'])
        mdp = secrets.token_urlsafe(18)
        secrets_vus.append(mdp)
        s, v = appel(port, 'POST', '/api/v1/users', admin, {'username': 'essai-operateur', 'password': mdp,
                                                            'role': 'operator'})
        verifier('opérateur créé', s in (200, 201), f'{s} {message(v)}')
        oper = connexion(port, 'essai-operateur', mdp)
        maintenant = int(time.time())
        fa = fenetre(port, admin, maintenant + 3600, maintenant + 7200)

        print('Désactivé par défaut')
        s, v = appel(port, 'GET', P, admin)
        verifier('vue : désactivé, rien de planifié', s == 200 and v['enabled'] is False and v['planned'] == []
                 and v['maintenance_open'] is True and v['agent_configured'] is True
                 and v['signed_update_verified'] is False, f'{s} {message(v)}')
        s, v = appel(port, 'POST', P, admin, {'action': 'prune', 'window_id': fa})
        verifier('planification refusée : 409', s == 409, f'{s} {message(v)}')
        s, v = releve(port)
        verifier('relevé : aucune demande', s == 200 and v.get('request') is None, message(v))
        n = psql(st['pg_port'], "SELECT count(*) FROM settings WHERE key = 'hote:planification'")
        verifier('aucune ligne de réglage créée', n == '0', n)

        print('Droits')
        for methode, corps in (('GET', None), ('PUT', {'enabled': True}), ('POST', {'action': 'prune', 'window_id': fa})):
            s, _ = appel(port, methode, P, None, corps)
            verifier(f'{methode} sans compte : 401', s == 401, f'{s}')
            s, _ = appel(port, methode, P, oper, corps)
            verifier(f'{methode} opérateur : 403', s == 403, f'{s}')
        s, _ = appel(port, 'DELETE', P + '/p-00000000', oper)
        verifier('DELETE opérateur : 403', s == 403, f'{s}')

        print('Activation et refus')
        for corps in ({'enabled': 1}, {}, {'enabled': True, 'x': 1}):
            s, v = appel(port, 'PUT', P, admin, corps)
            verifier(f'réglage refusé {message(corps)} : 400', s == 400, f'{s}')
        s, v = appel(port, 'PUT', P, admin, {'enabled': True})
        verifier('activé', s == 200 and v['enabled'] is True and isinstance(v['changed_at'], str), f'{s} {message(v)}')
        fc = fenetre(port, admin, maintenant + 3600, maintenant + 4000)
        s, v = appel(port, 'POST', f'/api/v1/maintenance/windows/{fc}/cancel', admin)
        verifier('fenêtre annulée', s == 200, f'{s} {message(v)}')
        for corps, motif, code in (({'action': 'upgrade', 'window_id': fa}, 'action inconnue', 400),
                                   ({'action': 'prune', 'window_id': 'f-1-x'}, 'identifiant illisible', 400),
                                   ({'action': 'prune', 'window_id': 'f-1796386200-ffff'}, 'fenêtre inconnue', 400),
                                   ({'action': 'prune', 'window_id': fc}, 'fenêtre annulée', 400),
                                   ({'action': 'hub-update', 'window_id': fa}, 'signature non vérifiée', 409),
                                   ({'action': 'prune'}, 'fenêtre absente', 400)):
            s, v = appel(port, 'POST', P, admin, corps)
            verifier(f'refusé ({motif}) : {code}', s == code, f'{s} {message(v)}')
        s, v = releve(port, {'hub_rev': 'abc', 'hub_signature': 'valid'})
        verifier('relevé avec la signature vérifiée', s == 200 and v.get('request') is None, message(v))
        s, v = appel(port, 'GET', P, admin)
        verifier('signature vue', v['signed_update_verified'] is True, message(v))
        s, v = appel(port, 'POST', P, admin, {'action': 'hub-update', 'window_id': fa})
        verifier('mise à jour du hub planifiée', s == 200 and len(v['planned']) == 1
                 and v['planned'][0]['window_detail']['state'] == 'a_venir', f'{s} {message(v)}')
        s, v = appel(port, 'POST', P, admin, {'action': 'hub-update', 'window_id': fa})
        verifier('seconde de même sorte : 409', s == 409, f'{s}')

        print('Transmission pendant la fenêtre')
        fb = fenetre(port, admin, int(time.time()) + 6, int(time.time()) + 1800)
        for action in ('reboot', 'prune'):
            s, v = appel(port, 'POST', P, admin, {'action': action, 'window_id': fb})
            verifier(f'{action} planifié', s == 200, f'{s} {message(v)}')
        s, v = releve(port, {'hub_signature': 'valid'})
        verifier('avant la fenêtre : rien transmis', v.get('request') is None, message(v))
        time.sleep(8)
        # Mise à jour du hub en cours : ni transmise ni abandonnée, l'action attend la fin.
        suivi, boot = racine / 'host' / 'maj-suivi.json', time.clock_gettime(time.CLOCK_BOOTTIME)
        suivi.write_text(json.dumps({'v': 1, 'etat': 'en_cours', 'etape': 'construction', 'debut_boot': boot - 5, 'battement': boot}))
        s, v = releve(port, {'hub_signature': 'valid'})
        s2, v2 = appel(port, 'GET', P, admin)
        verifier('pendant une mise à jour du hub : rien transmis, rien perdu', v.get('request') is None and len(v2['planned']) == 3,
                 message([v, v2]))
        suivi.unlink()
        # Relevés simultanés (plusieurs fils du hub) : une seule transmission. La ligne du réglage est
        # tenue 3 s par une autre session : sans verrou, chaque relevé lirait l'action encore
        # planifiée avant que le premier ait pu l'écrire, et tous la transmettraient.
        tenue = subprocess.Popen(['psql', '-X', '-q', '-h', '127.0.0.1', '-p', str(st['pg_port']), '-U', 'postgres',
                                  '-d', 'essai', '-c', 'BEGIN', '-c',
                                  "SELECT 1 FROM settings WHERE key = 'hote:planification' FOR UPDATE",
                                  '-c', 'SELECT pg_sleep(3)', '-c', 'COMMIT'], stdout=subprocess.DEVNULL)
        time.sleep(0.5)
        with concurrent.futures.ThreadPoolExecutor(max_workers=16) as ex:
            reponses = list(ex.map(lambda _: releve(port, {'hub_signature': 'valid'}), range(16)))
        tenue.wait(timeout=60)
        verifier('16 relevés simultanés : tous 200, reboot demandé', all(s == 200 for s, _ in reponses)
                 and {v.get('request') for _, v in reponses} <= {'reboot', None}
                 and any(v.get('request') == 'reboot' for _, v in reponses), message([v for _, v in reponses])[:300])
        n = psql(st['pg_port'], "SELECT count(*) FROM moderation_log WHERE action = 'host_schedule_delivered'")
        verifier('une seule transmission notée', n == '1', n)
        s, v = appel(port, 'GET', P, admin)
        verifier('reboot sorti du réglage, prune toujours planifié',
                 sorted(p['action'] for p in v['planned']) == ['hub-update', 'prune'], message(v['planned']))
        verifier('demande écrite au nom de la planification', demande_attente(st['pg_port']) == 'reboot planification',
                 demande_attente(st['pg_port']))
        s, v = releve(port, {'hub_signature': 'valid'})
        verifier('demande en attente : rien de plus', v.get('request') is None, message(v))
        psql(st['pg_port'], 'UPDATE host_state SET request = NULL, request_sent_at = NULL WHERE id = 1')
        s, v = releve(port, {'hub_signature': 'valid'})
        verifier('suivante : prune transmis', v.get('request') == 'prune', message(v))
        s, v = appel(port, 'GET', P, admin)
        verifier('reste la mise à jour du hub (autre fenêtre)', [p['action'] for p in v['planned']] == ['hub-update'],
                 message(v['planned']))

        print('Signature perdue, fenêtre annulée')
        psql(st['pg_port'], 'UPDATE host_state SET request = NULL, request_sent_at = NULL WHERE id = 1')
        fd = fenetre(port, admin, int(time.time()) + 6, int(time.time()) + 1800)
        s, v = appel(port, 'POST', P, admin, {'action': 'reboot', 'window_id': fd})
        id_reboot = v['planned'][-1]['id'] if s == 200 else None
        s, v = appel(port, 'DELETE', f'{P}/{id_reboot}', admin)
        verifier('retrait : 200', s == 200 and [p['action'] for p in v['planned']] == ['hub-update'], f'{s} {message(v)}')
        s, v = appel(port, 'DELETE', f'{P}/{id_reboot}', admin)
        verifier('retrait d\'une action absente : 404', s == 404, f'{s}')
        s, v = appel(port, 'POST', P, admin, {'action': 'prune', 'window_id': fd})
        verifier('prune planifié', s == 200, f'{s}')
        s, v = appel(port, 'POST', f'/api/v1/maintenance/windows/{fd}/cancel', admin)
        verifier('fenêtre annulée avant son début', s == 200, f'{s}')
        time.sleep(7)
        s, v = releve(port, {'hub_signature': 'unknown'})
        verifier('fenêtre annulée : rien transmis', v.get('request') is None, message(v))
        s, v = appel(port, 'GET', P, admin)
        verifier('action abandonnée retirée', [p['action'] for p in v['planned']] == ['hub-update'], message(v['planned']))
        s, v = appel(port, 'GET', P, admin)
        verifier('signature plus vérifiée', v['signed_update_verified'] is False, message(v))

        print('Désactivation')
        s, v = appel(port, 'PUT', P, admin, {'enabled': False})
        verifier('désactivé, actions effacées', s == 200 and v['enabled'] is False and v['planned'] == [],
                 f'{s} {message(v)}')
        lignes = psql(st['pg_port'], "SELECT action || ' ' || coalesce(actor::text, 'hub') FROM moderation_log"
                                     " WHERE action LIKE 'host_schedule_%' ORDER BY id").splitlines()
        actions = [l.split(' ')[0] for l in lignes]
        verifier('journal des changements', actions == [
            'host_schedule_enabled', 'host_schedule_planned', 'host_schedule_planned', 'host_schedule_planned',
            'host_schedule_delivered', 'host_schedule_delivered', 'host_schedule_planned', 'host_schedule_removed',
            'host_schedule_planned', 'host_schedule_missed', 'host_schedule_disabled'], message(lignes))
        verifier('transmissions et abandons au nom du hub', all(l.endswith(' hub') for l in lignes
                                                                if 'delivered' in l or 'missed' in l), message(lignes))
        d = psql(st['pg_port'], "SELECT details::text FROM moderation_log WHERE action = 'host_schedule_disabled'")
        verifier('effacement noté', '"erased": 1' in d or '"erased":1' in d, d)
    finally:
        rc = hub.arreter()
    verifier('arrêt propre', rc == 0, f'code {rc}')

    journal = (racine / 'c-planif.log').read_text(errors='replace')
    verifier('journal sans rapport d\'assainisseur', 'ERROR: AddressSanitizer' not in journal
             and 'runtime error' not in journal and 'LeakSanitizer' not in journal)
    verifier('journal sans nom de compte', 'essai-operateur' not in journal)
    verifier('journal sans mot de passe ni jeton', not any(m in journal for m in secrets_vus))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', default=str(ICI.parent / 'build' / 'mh-backoffice-san'))
    args = ap.parse_args()
    url = os.environ.get('MH_PUB_DB_URL', '')
    m = re.match(r'postgres://postgres@127\.0\.0\.1:(\d+)/postgres', url)
    if not m:
        sys.exit('essai_planif : à lancer par tools/base_jetable.sh (MH_PUB_DB_URL absent)')
    pg_port = int(m.group(1))
    racine = Path(tempfile.mkdtemp(prefix='essai-planif-hub.'))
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
    print(f'essai_planif : {passes} vérifications passées, {len(echecs)} échec(s)'
          + (' : ' + ', '.join(echecs) if echecs else ''))
    sys.exit(code)


if __name__ == '__main__':
    main()
