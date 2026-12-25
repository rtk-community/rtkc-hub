#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Contrats HTTP sur le hub local et une base jetable, avec les seuls appareils simulés du banc."""
import json
import os
import secrets
import sys
import tempfile
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path[:0] = [str(ICI), str(ICI.parent / 'banc')]
import banc  # noqa: E402
import essai_premier_mdp as socle  # noqa: E402
from essai_journaux_d4 import login, requete  # noqa: E402


def verifier(ok, libelle):
    if not ok:
        raise AssertionError(libelle)
    print('ok   ', libelle)


def parcours(sql, appel, station):
    import base64
    import datetime
    import hashlib
    import uuid

    sql("INSERT INTO bases (mountpoint,origin,state) VALUES ('ALPHA','local','active')")
    fin = datetime.datetime.now(datetime.timezone.utc) + datetime.timedelta(days=1)

    def invitation(i, appareil, code=200):
        valeur = secrets.token_bytes(32)
        entree = {'id': i, 'station_id': appareil, 'mountpoint': 'ALPHA',
                  'secret_sha256': hashlib.sha256(valeur).hexdigest(),
                  'scopes': ['status:read'], 'expires_at': fin.isoformat()}
        appel('POST', 'station-invitations', code, {'id': 'lot-' + i, 'entries': [entree]})
        if code == 200:
            station('station-enrollment/' + i, 200, {
                'secret': base64.b64encode(valeur).decode(), 'station_pub': banc.cle_station(i)[1]}, i)

    def vieillir(i):
        sql("UPDATE station_invitations SET receipt_until=receipt_until-interval '11 minutes' "
            f"WHERE id='{i}'")

    invitation('i1', 'essai-1')
    invitation('i2', 'essai-1', 409)
    vieillir('i1')
    invitation('i3', 'essai-1')
    verifier(sql("SELECT state FROM station_invitations WHERE id='i1'") == 'expired', 'ancien reçu échu')
    vieillir('i3')
    rep = station('station-enrollment/i3/confirm', 200, {}, 'i3')
    verifier(rep['state'] == 'confirmed', 'confirmation tardive, accès actif')
    invitation('i4', 'essai-2')
    vieillir('i4')
    sql("UPDATE station_tokens SET revoked_at=now() WHERE token_id="
        "(SELECT token_id FROM station_invitations WHERE id='i4')")
    station('station-enrollment/i4/confirm', 409, {}, 'i4')

    sql("""INSERT INTO update_releases(id,version,edition,arch,size,sha256,manifest,signature)
           VALUES(1,'1.2.3','station','x86_64',10,repeat('0',64),'{}','essai');
           INSERT INTO update_rollouts(id,release_id,name,plan,state) VALUES(1,1,'essai','{}','running');
           INSERT INTO station_updates(id,rollout_id,release_id,mountpoint,batch,not_before,not_after,state)
           VALUES(1,1,1,'ALPHA',1,now(),now()+interval '1 hour','served')""")
    acces = 'bases/ALPHA/station-tokens'
    lecture = appel('POST', acces, 200, {'scopes': ['status:read']})['token']
    rep = appel('POST', 'station/update/1/report', 202, {'state': 'failed', 'reason': 'essai'}, lecture)
    verifier(rep['accepted'] is True and sql('SELECT state FROM station_updates WHERE id=1') == 'failed',
             'rapport pris en compte avec status:read')
    sql("UPDATE update_rollouts SET state='done' WHERE id=1")
    rep = appel('DELETE', 'updates/releases/1', 409)
    verifier("version déjà déployée : gardée pour l'historique" in json.dumps(rep, ensure_ascii=False),
             'motif du maintien de la version')
    emission = appel('POST', acces, 200, {'scopes': ['status:read', 'telemetry:write']})['token']
    cle = str(uuid.uuid4())
    mesure = {'api_version': '1.0', 'mountpoint': 'ALPHA', 'sample_id': cle, 'time_scale': 'UTC',
              'observed_at_utc': '2611-01-01T00:00:00.000Z', 'host': {'cpu': 0.5}}
    rep = appel('POST', 'station/telemetry', 422, mesure, emission, {'Idempotency-Key': cle, 'If-Match': '"0"'})
    verifier('telemetry_age' in json.dumps(rep), 'échantillon hors période refusé')


def jouer(racine):
    url = os.environ['MH_PUB_DB_URL']
    db = 'essai_suivi_stations_http'
    socle.psql(url, 'postgres', f'CREATE DATABASE {db}')

    def sql(texte):
        return socle.psql(url, db, texte)

    secret = secrets.token_hex(18)
    port = socle.port_libre()
    tls = racine / 'tls'
    banc.materiel_tls(tls)
    h = socle.Hub(Path(sys.argv[1]).resolve(), url, db, racine, {
        'ADMIN_PASSWORD': secret, 'HUB_TLS_BIND': f'127.0.0.1:{port}', 'HUB_TLS_SANS': '127.0.0.1',
    })
    try:
        verifier(h.attendre(), 'démarrage')
        s, reponse = login(h.port, 'admin', secret, '127.0.0.1')
        verifier(s == 200, 'administration')
        admin = reponse['token']

        def appel(methode, chemin, statut, corps=None, jeton=admin, entetes=None):
            code, rep = requete(h.port, methode, '/api/v1/' + chemin, corps, jeton=jeton, entetes=entetes)
            verifier(code == statut, f'{methode} {chemin} : {code}, attendu {statut}')
            return rep

        def station(chemin, statut, corps, nom):
            req = {'methode': 'POST', 'chemin': '/api/v1/' + chemin, 'json': corps, 'signer': {'cle': nom}}
            rep = banc.requete_brute(port, banc.construire(req, {}, port), ca=tls / 'ca.pem')
            verifier(rep['statut'] == statut, f"{chemin} : {rep['statut']}, attendu {statut}")
            return json.loads(rep['corps'])

        parcours(sql, appel, station)
    finally:
        banc.oublier_station()
        code = h.arreter()
        verifier(code == 0, 'arrêt propre')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='suivi_stations_http-') as dossier:
        jouer(Path(dossier))
