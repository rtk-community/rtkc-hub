#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Suivi d'une mise à jour du hub (/api/v1/host/update-progress), de bout en bout.

Lance le hub C seul sur une base PostgreSQL jetable (tools/base_jetable.sh), sur 127.0.0.1 ; le fichier
que la machine écrit (maj-suivi.json) est écrit par l'essai. Rien n'est installé ni redémarré. Vérifie :
qui peut lire ; ce qui est rendu et ce qui ne l'est pas ; demande qui attend, puis prise en charge ;
pendant une mise à jour, refus (409) de demander, d'annuler et de déplacer des données, sans rien
changer ; mise à jour demandée jamais remplacée par une autre action ; « sans nouvelles » et fichier abîmé ne bloquent jamais ; « Rechercher » reste permis.

  tools/base_jetable.sh python3 -I tools/essai_maj_suivi.py [--c build/mh-backoffice-san]
"""
import json
import secrets
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_versions_hub as commun  # noqa: E402
from essai_versions_hub import JETON, appel, banc, heure, psql, releve, verifier  # noqa: E402

P = '/api/v1/host/update-progress'
DEMANDE = '/api/v1/host/request'


def essais(args, st, racine):
    port = banc.port_libre()
    env = banc.env_hub(st, 'essai', port, racine)
    dossier = racine / 'host'
    dossier.mkdir()
    env.update(HOST_AGENT_TOKEN=JETON, HUB_HOST_DIR=str(dossier))
    fichier = dossier / 'maj-suivi.json'

    def suivi(**k):
        boot = time.clock_gettime(time.CLOCK_BOOTTIME)
        d = {'v': 1, 'id': 'interne-1', 'etat': 'en_cours', 'etape': 'construction', 'cause': None, 'debut': heure(-60), 'fin': None,
             'duree_s': 60, 'duree_precedente_s': 1840, 'limite_s': 10800, 'action': 'hub-update@v1.0.1', 'rev': '39f5c25bdedf',
             'caster': None, 'images': {'backoffice': ['compilation', 5, 12]}, 'debut_boot': boot - 60, 'avance': boot - 5, 'battement': boot, **k}
        tmp = dossier / 'tmp'
        tmp.write_text(json.dumps(d))
        tmp.replace(fichier)

    hub = banc.Hub('c-versions', Path(args.c).resolve(), env, port, racine)
    try:
        hub.attendre(120)
        admin = appel(port, 'POST', '/api/v1/auth/login', corps={'username': 'admin', 'password': st['admin_password']})[1]['token']
        jetons = {}
        for role in ('operator', 'viewer', 'owner'):
            mdp = secrets.token_urlsafe(18)
            appel(port, 'POST', '/api/v1/users', admin, {'username': 'essai-' + role, 'password': mdp, 'role': role})
            jetons[role] = appel(port, 'POST', '/api/v1/auth/login', corps={'username': 'essai-' + role, 'password': mdp})[1]['token']

        def lire():
            s, v = appel(port, 'GET', P, admin)
            return v if s == 200 else {'statut': s}

        def attente():
            return psql(st['pg_port'], "SELECT coalesce(request, '-') FROM host_state WHERE id = 1")

        releve(port, commun.versions())
        print('Droits et contenu')
        suivi()
        for role, j in jetons.items():
            verifier(f'{role} : 403', appel(port, 'GET', P, j)[0] == 403)
        verifier('sans compte : 401', appel(port, 'GET', P)[0] == 401)
        v = lire()
        verifier('en cours : étape, durée, avancée des images', v.get('etat') == 'en_cours' and v['etape'] == 'construction'
                 and 60 <= v['duree_s'] <= 70 and v['images'] == {'backoffice': ['compilation', 5, 12]} and v['demande'] is None, json.dumps(v))
        verifier('ni identifiant ni horloge de la machine', not {'id', 'v', 'battement', 'debut_boot', 'avance'} & set(v), json.dumps(v))

        print('Pendant la mise à jour : refus, rien ne change')
        for action in ('reboot', 'upgrade', 'prune', 'hub-update'):
            s, e = appel(port, 'POST', DEMANDE, admin, {'action': action})
            verifier(f'{action} : 409', s == 409 and 'le hub se met à jour' in e['error'] and attente() == '-', f'{s} {e} {attente()}')
        s, e = appel(port, 'DELETE', DEMANDE, admin)
        verifier('annuler : 409, trop tard', s == 409 and 'trop tard' in e['error'], f'{s} {e}')
        for action, code in (('hub-update@v1.0.1', 409), ('hub-update', 409), ('reboot', 200)):
            psql(st['pg_port'], f"UPDATE host_state SET request = '{action}', requested_at = now() WHERE id = 1")
            s, e = appel(port, 'DELETE', DEMANDE, admin)
            verifier(f'annuler « {action} » en attente : {code}', s == code and attente() == ('-' if s == 200 else action), f'{s} {e} {attente()}')
        psql(st['pg_port'], 'UPDATE host_state SET request = NULL, requested_at = NULL WHERE id = 1')
        s, e = appel(port, 'POST', '/api/v1/host/storage', admin, {'command': 'apply', 'plan_token': 'a' * 64, 'confirmed': True})
        verifier('déplacer des données : 409', s == 409 and 'le hub se met à jour' in e['error'], f'{s} {e}')
        verifier('opérateur : toujours 403, sans rien apprendre', appel(port, 'POST', DEMANDE, jetons['operator'], {'action': 'reboot'})[0] == 403)
        s, _ = appel(port, 'POST', '/api/v1/host/release/search', admin)
        verifier('« Rechercher » reste permis', s == 200 and attente() == 'hub-check', f'{s} {attente()}')
        psql(st['pg_port'], 'UPDATE host_state SET request = NULL, requested_at = NULL WHERE id = 1')

        print('Jamais bloqué sans preuve de vie')
        boot = time.clock_gettime(time.CLOCK_BOOTTIME)
        for nom, etat, pose in (('silence de plus de 2 minutes', 'sans_nouvelles', lambda: suivi(battement=boot - 200, avance=boot - 220, debut_boot=boot - 900)),
                                ('machine redémarrée', 'interrompue', lambda: suivi(battement=boot + 9000, avance=boot + 8000, debut_boot=boot + 7000)),
                                ('fichier abîmé', 'illisible', lambda: fichier.write_text('{"v":1,"etat":"en_cours"')),
                                ('échec', 'echec', lambda: suivi(etat='echec', fin=heure(-5))),
                                ('aucun fichier', 'aucun', fichier.unlink)):
            pose()
            v = lire()
            s, _ = appel(port, 'POST', DEMANDE, admin, {'action': 'prune'})
            s2, _ = appel(port, 'DELETE', DEMANDE, admin)
            verifier(f'{nom} : {etat}, demande et annulation permises', v.get('etat') == etat and (s, s2) == (200, 200), f'{v} {s} {s2}')

        print('Demande qui attend la machine')
        s, _ = appel(port, 'POST', DEMANDE, admin, {'action': 'hub-update'})
        v = lire()
        verifier('demande montrée avec son heure', s == 200 and v['etat'] == 'aucun' and v['demande']['action'] == 'hub-update'
                 and v['demande']['requested_at'].endswith('Z'), json.dumps(v))
        for action in ('reboot', 'upgrade', 'prune'):
            s, e = appel(port, 'POST', DEMANDE, admin, {'action': action})
            verifier(f'{action} pendant l\'attente : 409, la mise à jour reste demandée', s == 409 and "l'annuler d'abord" in e['error'] and attente() == 'hub-update', f'{s} {e} {attente()}')
        s, e = appel(port, 'POST', '/api/v1/host/storage', admin, {'command': 'apply', 'plan_token': 'a' * 64, 'confirmed': True})
        verifier('déplacer des données pendant l\'attente : 409', s == 409 and "l'annuler d'abord" in e['error'], f'{s} {e}')
        s, _ = appel(port, 'POST', DEMANDE, admin, {'action': 'hub-update'})
        verifier('une mise à jour peut être redemandée', s == 200 and attente() == 'hub-update', f'{s} {attente()}')
        psql(st['pg_port'], "UPDATE host_state SET requested_at = now() - interval '11 minutes' WHERE id = 1")
        s, e = appel(port, 'POST', DEMANDE, admin, {'action': 'prune'})
        verifier('demande jamais prise : ne bloque plus après 10 minutes', s == 200 and 'remplace' not in e, f'{s} {e}')
        s, e = appel(port, 'POST', DEMANDE, admin, {'action': 'hub-update'})
        verifier('mise à jour à la place d\'un nettoyage en attente : dit', s == 200 and e.get('remplace') == 'prune'
                 and e['note'].endswith('remplace la demande en attente : prune') and attente() == 'hub-update', f'{s} {e}')
        s, e = appel(port, 'POST', DEMANDE, admin, {'action': 'hub-update'})
        verifier('... rien de remplacé : rien de dit', s == 200 and 'remplace' not in e and 'remplace' not in e['note'], f'{s} {e}')
        appel(port, 'DELETE', DEMANDE, admin)
        appel(port, 'POST', DEMANDE, admin, {'action': 'hub-update'})
        suivi(etat='reussie', debut=heure(-600), fin=heure(-300))
        verifier('mise à jour plus ancienne finie : la demande attend toujours', (lire()['demande'] or {}).get('action') == 'hub-update')
        suivi(etat='reussie', debut=heure(2), fin=heure(3))
        verifier('mise à jour faite depuis : plus rien en attente, redémarrer est permis', lire()['demande'] is None
                 and appel(port, 'POST', DEMANDE, admin, {'action': 'reboot'})[0] == 200)
        appel(port, 'DELETE', DEMANDE, admin)
        appel(port, 'POST', DEMANDE, admin, {'action': 'prune'})
        fichier.unlink()
        verifier('une autre action n\'est pas une mise à jour', lire()['demande'] is None)
        verifier('fichiers de la machine jamais écrits par le hub', [p.name for p in dossier.iterdir()] == [], str(list(dossier.iterdir())))
    finally:
        rc = hub.arreter()
    verifier('arrêt propre', rc == 0, f'code {rc}')
    journal = (racine / 'c-versions.log').read_text(errors='replace')
    verifier('journal sans rapport d\'assainisseur', not any(x in journal for x in ('ERROR: AddressSanitizer', 'runtime error', 'LeakSanitizer')))


if __name__ == '__main__':
    commun.essais = essais
    commun.main()
