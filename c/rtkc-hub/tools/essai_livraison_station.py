#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Deux exécutables d'essai, un hub TLS et une Station sans récepteur, sur la boucle locale."""
import http.client
import json
import ssl
import os
from pathlib import Path
import secrets
import subprocess
import sys
import tempfile
import time

ICI = Path(__file__).resolve().parent
sys.path[:0] = [str(ICI), str(ICI.parent / 'banc')]
import banc  # noqa: E402
import essai_premier_mdp as socle  # noqa: E402
import essai_publication as pub  # noqa: E402
from essai_journaux_d4 import login, requete  # noqa: E402


def jouer(hub, station, racine):
    assert station.name == 'rtkc-station-publication'
    version = subprocess.check_output([station, '--version'], text=True).strip().split()[-1]
    assert int(version.split('.')[0]) >= 1 and '-' not in version, (
        'Construire la Station avec le numéro de station/VERSION, hors des cibles de parité', version)
    url, db = os.environ['MH_PUB_DB_URL'], 'essai_livraison'
    socle.psql(url, 'postgres', f'CREATE DATABASE {db}')
    tls = racine / 'tls'
    banc.materiel_tls(tls)
    secret, port = secrets.token_hex(18), socle.port_libre()
    h = socle.Hub(hub, url, db, racine, {'ADMIN_PASSWORD': secret, 'ESSAI_PUBLICATION': pub.PUBLIQUE,
                                       'ESSAI_HORS_TUNNEL': '1',
                                       'HUB_TLS_BIND': f'127.0.0.1:{port}', 'HUB_TLS_SANS': '127.0.0.1'})
    d = racine / 'station'
    d.mkdir()
    cfg = d / 'station.toml'

    def passage(fin):
        env = dict(os.environ, STATION_BASE_DIR=str(d), ESSAI_PUBLICATION=pub.PUBLIQUE)
        for cle in ('STATION_DEV_DIR', 'STATION_SYS_DIR', 'STATION_SERIAL_BY_ID', 'STATION_SERIAL_BY_PATH'):
            (d / cle).mkdir(exist_ok=True)
            env[cle] = str(d / cle)
        with (d / 'journal').open('wb') as log:
            p = subprocess.Popen([station, '--config', cfg], cwd=d, env=env, stdout=log, stderr=subprocess.STDOUT)
            try:
                code = p.wait(95)
                assert code == fin, (code, fin)
            finally:
                if p.poll() is None:
                    p.terminate()
                    p.wait(15)

    def sql(t):
        return socle.psql(url, db, t)

    try:
        assert h.attendre()
        code, j = login(h.port, 'admin', secret, None)
        assert code == 200
        compte = j['token']
        sql("INSERT INTO bases(mountpoint,origin,state) VALUES ('TEST','local','active')")
        sql("INSERT INTO bases(mountpoint,origin,state) VALUES ('ANCIENNE','local','active')")
        arch = os.uname().machine + '-gnu'

        def contact(mp, moderne):
            code, r = requete(h.port, 'POST', f'/api/v1/bases/{mp}/station-tokens',
                               {'scopes': ['status:read']}, jeton=compte)
            assert code == 200 and 'token' in r, (mp, code)
            entetes = {'Authorization': 'Bearer ' + r['token']}
            if moderne:
                entetes['X-Station-Update'] = f'project-v1/{version}/{arch}'
            ctx = ssl.create_default_context(cafile=str(tls / 'ca.pem'))
            c = http.client.HTTPSConnection('127.0.0.1', port, context=ctx, timeout=15)
            try:
                c.request('GET', '/api/v1/station/update', headers=entetes)
                rep = c.getresponse()
                assert rep.status == (204 if moderne else 403), (mp, rep.status)
                if not moderne:
                    assert json.loads(rep.read())['code'] == 'vpn_required'
            finally:
                c.close()
            return r['token']

        jeton = contact('TEST', True)
        contact('ANCIENNE', False)
        doc = pub.preuve(arch=arch)
        code, fichier = pub.deposer(h.port, compte, doc, arch)
        assert code == 200, code
        code, rotation = requete(h.port, 'POST', '/api/v1/updates/signing-key/rotate',
                                 {'reason': 'renouvellement', 'force': True}, jeton=compte)
        assert code == 200 and rotation['releases_resigned'] == 1, code
        assert rotation['old_key'] == fichier['signing_key'] != rotation['new_key']
        (d / 'liaison').write_text(jeton + '\n')
        (d / 'liaison').chmod(0o600)
        (d / 'vigie.json').write_text(json.dumps({'maj_auto': 'toutes'}))
        cfg.write_text(f"""[station]
name = "Essai"
[api]
listen = "127.0.0.1:{socle.port_libre()}"
[[pipeline]]
id = "base"
enabled = false
[[pipeline.input]]
kind = "file"
path = "/dev/null"
[[hub]]
url = "https://127.0.0.1:{port}"
ca_file = "{tls / 'ca.pem'}"
token_file = "liaison"
telemetry = false
events = false
reports = false
update = true
update_min_uptime_s = 0
update_signing_key = "{rotation['old_key']}"
""")
        passage(76)
        assert rotation['new_key'] in cfg.read_text()
        print('clé renouvelée, vérifiée et enregistrée par la Station', flush=True)
        # La Station réelle du banc doit annoncer sa propre capacité, sans bénéficier
        # de l'exception de transport de la boucle locale.
        maintenant = time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime(time.time() - 3))
        code, plan = requete(h.port, 'POST', '/api/v1/updates/rollouts',
                            {'release_id': fichier['id'], 'select': {'all': True}, 'jitter_min': 0,
                             'batches': [{'at_utc': maintenant}]}, jeton=compte)
        assert code == 200 and [s['mountpoint'] for s in plan['stations']] == ['TEST'], code
        passage(75)
        code, vue = requete(h.port, 'GET', '/api/v1/updates/releases?preview=true', jeton=compte)
        assert code == 200 and vue['preview']['release_id'] == fichier['id']
        ancienne, ligne = vue['preview']['stations']
        assert ancienne['mountpoint'] == 'ANCIENNE' and ancienne['reason'] == 'vpn_required'
        assert ancienne['path'] == 'outside' and not ancienne['eligible']
        assert ligne['path'] == 'https'
        assert ligne['mountpoint'] == 'TEST' and ligne['arch'] == arch and ligne['version'] == version
        assert ligne['eligible'] and ligne['reason'] == 'ready', ligne['reason']
        assert (d / 'bin/current').resolve().is_relative_to(d)
        assert any(p.is_file() and p.read_bytes() == pub.ELF for p in (d / 'bin').rglob('rtkc-station'))
        assert sql('SELECT state FROM station_updates') == 'applied'
        print('annonce, fichier et rapport sur HTTPS, double signature et bascule en attente de confirmation')
    finally:
        assert h.arreter() == 0


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as dossier:
        jouer(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve(), Path(dossier))
