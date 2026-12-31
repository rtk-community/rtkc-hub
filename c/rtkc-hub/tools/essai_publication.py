#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Dépôt des versions de Station sur un hub de banc et une base jetable."""
import base64
import hashlib
import http.client
import json
import os
from pathlib import Path
import secrets
import sys
import tempfile

from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey


def b64(b):
    return base64.b64encode(b).decode()


PROJET = Ed25519PrivateKey.generate()
PUBLIQUE = 'ed25519:' + b64(PROJET.public_key().public_bytes(
    serialization.Encoding.Raw, serialization.PublicFormat.Raw))
ELF = b'\x7fELF' + bytes(range(256))


def preuve(version='2.9.0', arch='aarch64-musl', cle=PROJET, fichier=ELF, **champs):
    m = dict(version=version, edition='station', arch=arch, sha256=hashlib.sha256(fichier).hexdigest(),
             size=len(fichier), archive_sha256='1' * 64, archive_size=100, severity='normal',
             notes={'fr': ['Mesures de contrôle.'], 'en': ['Test.']})
    m.update(champs)
    canonique = json.dumps(m, sort_keys=True, ensure_ascii=False, separators=(',', ':')).encode()
    return dict(manifest=m, signature='ed25519:' + b64(cle.sign(canonique)))


def deposer(port, jeton, document=None, arch="aarch64-musl"):
    h = {'Authorization': 'Bearer ' + jeton, 'X-Edition': 'station', 'X-Version': '2.9.0',
         'X-Arch': arch, 'Content-Type': 'application/octet-stream'}
    if document is not None:
        h['X-Project-Manifest'] = b64(json.dumps(document, ensure_ascii=False).encode())
    c = http.client.HTTPConnection('127.0.0.1', port, timeout=15)
    try:
        c.request('POST', '/api/v1/updates/releases/upload', ELF, h)
        r = c.getresponse()
        return r.status, json.loads(r.read())
    finally:
        c.close()


def contact(port, admin, mp):
    from essai_journaux_d4 import requete
    code, r = requete(port, 'POST', f'/api/v1/bases/{mp}/station-tokens', {'scopes': ['status:read']}, jeton=admin)
    assert code == 200 and 'token' in r, (mp, code)
    code, _ = requete(port, 'GET', '/api/v1/station/update', jeton=r['token'])
    assert code == 204, (mp, code)
    return r['token']


def jouer(binaire, racine):
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import essai_premier_mdp as socle
    from essai_journaux_d4 import login, requete
    url = os.environ['MH_PUB_DB_URL']
    db = 'essai_publication'
    socle.psql(url, 'postgres', f'CREATE DATABASE {db}')
    secret = secrets.token_hex(18)
    h = socle.Hub(binaire, url, db, racine, {'ADMIN_PASSWORD': secret, 'ESSAI_PUBLICATION': PUBLIQUE})

    def sql(t):
        return socle.psql(url, db, t)

    try:
        assert h.attendre()
        code, compte = login(h.port, 'admin', secret, None)
        assert code == 200
        jeton = compte['token']
        code, refus = requete(h.port, 'POST', '/api/v1/updates/signing-key/rotate',
                               {'reason': 'renouvellement'}, jeton=jeton)
        assert code == 409 and '1.0.0-rc.1' in json.dumps(refus), code
        for nom, doc in [('absente', None), ('autre clé', preuve(cle=Ed25519PrivateKey.generate())),
                         ('version', preuve(version='2.8.9')), ('architecture', preuve(arch='armv7-musl')),
                         ('taille', preuve(size=2)), ('empreinte', preuve(sha256='2' * 64))]:
            code, j = deposer(h.port, jeton, doc)
            assert code == 400 and 'signature officielle' in json.dumps(j, ensure_ascii=False), (nom, code, j.get('code'))
            assert sql('SELECT count(*) FROM update_releases') == '0'
            print('refus avant dépôt', nom, flush=True)
        doc = preuve()
        code, j = deposer(h.port, jeton, doc)
        assert code == 200 and j['manifest']['project'] == doc and j['signature'] != doc['signature'], code
        assert deposer(h.port, jeton, doc)[0] == 409
        code, catalogue = requete(h.port, 'GET', '/api/v1/updates/releases', jeton=jeton)
        assert code == 200 and catalogue['releases'][0]['official'] is True
        print('dépôt officiel, signature du hub, doublon et catalogue vérifiés')
        assert catalogue['receiver_firmware'] is False
        sql("INSERT INTO bases(mountpoint,origin,state) VALUES ('TEST','local','active'),('ATTENTE','local','active')")
        lecture = contact(h.port, jeton, 'TEST')
        code, vue = requete(h.port, 'GET', '/api/v1/updates/releases?preview=true', jeton=jeton)
        assert code == 200 and vue['preview']['release_id'] == j['id']
        assert [(s['mountpoint'], s['eligible'], s['reason']) for s in vue['preview']['stations']] == [
            ('ATTENTE', False, 'pending'), ('TEST', True, 'ready')], vue['preview']
        code, plan = requete(h.port, 'POST', '/api/v1/updates/rollouts',
                            {'release_id': j['id'], 'select': {'all': True}, 'jitter_min': 0,
                             'batches': [{'at_utc': sql("SELECT to_char(now() AT TIME ZONE 'UTC','YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"')")}]},
                            jeton=jeton)
        assert code == 200 and [s['mountpoint'] for s in plan['stations']] == ['TEST'], (code, plan)
        code, annonce = requete(h.port, 'GET', '/api/v1/station/update', jeton=lecture)
        assert code == 200 and annonce['release']['manifest']['project'] == doc, code
        b = http.client.HTTPConnection('127.0.0.1', h.port, timeout=15)
        try:
            b.request('GET', annonce['release']['url'], headers={'Authorization': 'Bearer ' + lecture, 'Range': 'bytes=23-'})
            r = b.getresponse()
            assert r.status == 206 and r.read() == ELF[23:], r.status
        finally:
            b.close()
        print('aperçu, destinataires, transmission de la preuve et reprise HTTP vérifiés')
        sql("UPDATE update_releases SET manifest=manifest-'project'")
        for chemin in ('/api/v1/station/update', annonce['release']['url']):
            code, erreur = requete(h.port, 'GET', chemin, jeton=lecture)
            assert code == 409 and erreur['code'] == 'project_signature', (code, erreur)
        code, catalogue = requete(h.port, 'GET', '/api/v1/updates/releases', jeton=jeton)
        assert code == 200 and catalogue['releases'][0]['official'] is False
        print('ancien dépôt conservé, annonce et binaire refusés')
        code, r = requete(h.port, 'POST', '/api/v1/bases/TEST/station-tokens',
                         {'scopes': ['receiver:update']}, jeton=jeton)
        assert code == 200, code
        station = r['token']
        sql("""INSERT INTO receiver_firmwares(id,brand,product,version,file_name,size,sha256,manifest,signature)
              VALUES (1,'unicore','essai','1.2','exemple',1,repeat('0',64),'{}','essai');
              INSERT INTO receiver_updates(id,firmware_id,mountpoint,not_before,not_after)
              VALUES (1,1,'TEST',now(),now()+interval '1 hour')""")
        chemin = '/api/v1/station/receiver-update'
        assert requete(h.port, 'GET', chemin, jeton=station)[0] == 204
        assert requete(h.port, 'GET', chemin + '/1/file', jeton=station)[0] == 403
        assert sql('SELECT state FROM receiver_updates') == 'planned'
        print('option éteinte par défaut, historique conservé')
        assert h.arreter() == 0
        h = socle.Hub(binaire, url, db, racine, {'ADMIN_PASSWORD': secret, 'HUB_RECEIVER_FIRMWARE': 'on',
                                                  'ESSAI_HORS_TUNNEL': '1'})
        assert h.attendre()
        for route in (chemin, chemin + '/1/file'):
            code, refus = requete(h.port, 'GET', route, jeton=station,
                                   entetes={'X-Station-Update': 'project-v1/1.0.0/aarch64-musl'})
            assert code == 403 and refus['code'] == 'vpn_required', code
        assert sql('SELECT state FROM receiver_updates') == 'planned'
        print('option activée, offre et fichier refusés hors tunnel')
        assert h.arreter() == 0
        h = socle.Hub(binaire, url, db, racine, {'ADMIN_PASSWORD': secret, 'HUB_RECEIVER_FIRMWARE': 'on'})
        assert h.attendre()
        code, r = requete(h.port, 'GET', chemin, jeton=station)
        assert code == 200 and r['receiver_update_id'] == 1, (code, r)
        assert sql('SELECT state FROM receiver_updates') == 'served'
        print('option activée, ordre simulé relu sur la boucle locale')

    finally:
        assert h.arreter() == 0


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as dossier:
        jouer(Path(sys.argv[1]).resolve(), Path(dossier))
