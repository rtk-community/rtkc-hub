#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Contrôle du trajet sur un Hub et deux bases PostgreSQL jetables."""
import http.client
import json
import os
from pathlib import Path
import secrets
import subprocess
import sys
import tempfile
import urllib.parse

ICI = Path(__file__).resolve().parents[1]
SCRIPTS = ICI.parents[1] / 'scripts'
sys.path.insert(0, str(ICI / 'tools'))
import essai_premier_mdp as socle


def verifier(binaire, url, dossier, demo):
    nom = 'trajet_demo' if demo else 'trajet'
    socle.psql(url, 'postgres', 'CREATE DATABASE ' + nom)
    mdp = secrets.token_hex(20) + 'Az!'
    h = socle.Hub(binaire, url, nom, dossier / nom, {'ADMIN_PASSWORD': mdp, 'MH_MODE_DEMO': str(int(demo)),
                                                   'MH_CSP_MODE': 'bloquant'})
    try:
        if not h.attendre():
            raise RuntimeError('démarrage du Hub impossible')
        c = http.client.HTTPConnection('127.0.0.1', h.port, timeout=10)
        c.request('POST', '/api/v1/auth/login', json.dumps(dict(username='admin', password=mdp)),
                  {'Content-Type': 'application/json'})
        auth = json.load(c.getresponse())['token']
        erreurs = []
        for point in (['DEMO01'] if demo else ['INCONNUE']):
            c.request('GET', '/api/v1/bases/' + point + '/receivers?continuity=true',
                      headers={'Authorization': 'Bearer ' + auth})
            rep = c.getresponse()
            rep.read()
            if rep.status != 404:
                erreurs.append(f'{point} HTTP {rep.status} au lieu de 404')
        c.close()
        if not demo:
            for fichier in ('test_reseau.sql', 'test_suivi.sql'):
                try:
                    socle.psql(url, nom, (SCRIPTS / 'temoin_rtcm' / fichier).read_text('utf8'))
                    print(fichier, 'OK')
                except RuntimeError as exc:
                    erreurs.append(fichier + ' ' + str(exc))
            socle.psql(url, nom, """
                INSERT INTO bases(mountpoint,origin,last_seen_at) VALUES ('PARC140','local',now()+interval '45 seconds');
                SELECT vigie_relever('PARC140',floor(extract(epoch FROM now())*1000)::bigint,
                       '{"etat":"fige","recues":0,"lacunes":null,"pas":100,"id":23}');
            """)
        test = SCRIPTS / 'temoin_rtcm' / 'fiche.cjs'
        r = subprocess.run(['node', str(test), str(h.port), str(int(demo))], input=mdp, text=True, timeout=80)
        if r.returncode:
            erreurs.append('navigation Vigie')
        print(nom, erreurs or 'OK', flush=True)
        return not erreurs
    finally:
        if h.arreter() != 0:
            raise RuntimeError('arrêt du Hub en erreur')


def main():
    url = os.environ['MH_PUB_DB_URL']
    if urllib.parse.urlsplit(url).hostname != '127.0.0.1':
        raise RuntimeError('utiliser tools/base_jetable.sh')
    with tempfile.TemporaryDirectory() as d:
        return int(not all([verifier(Path(sys.argv[1]).resolve(), url, Path(d), demo) for demo in (False, True)]))


if __name__ == '__main__':
    sys.exit(main())
