#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Banc sans réseau extérieur. Aucune inscription de Station réelle."""
import argparse
import contextlib
import os
from pathlib import Path
import secrets
import socket
import subprocess
import sys
import tempfile
import time

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
from essai_chaine import api, demarrer_station, gps, paquet, SEMAINE


def essai(pile, p, station):
    admin = pile.api('/api/v1/auth/login', dict(username='admin', password=p.env['ADMIN_PASSWORD']))['token']
    route = 'bases-live?continuity=true'
    assert api(pile, route, admin)['installed'] is True
    for role in ('owner', 'viewer', 'operator'):
        login = dict(username='banc' + role, password=secrets.token_urlsafe(27) + 'Az7!')
        api(pile, 'users', admin, dict(**login, role=role))
        token = pile.api('/api/v1/auth/login', login)['token']
        if role == 'operator':
            equipe = token
        else:
            api(pile, route, token, attendu=(403, 404))
    assert not api(pile, route, equipe)['items']
    p.commande('psql', '-Xq', '-v', 'ON_ERROR_STOP=1', '-f', str(ICI / 'test_reseau.sql'))
    assert 'bases_total' in api(pile, 'bases-live', equipe)
    base = pile.api('/api/v1/bases', dict(mountpoint='TEMOIN', lat=45.0, lon=3.0, qc_enabled=True), admin)

    def sql(cmd):
        p.commande('psql', '-Xq', '-v', 'ON_ERROR_STOP=1', '-c', cmd)

    with contextlib.ExitStack() as fin:
        port = fin.enter_context(socket.socket())
        port.bind(('127.0.0.1', 19088))
        port.listen()
        port.settimeout(15)
        demarrer_station(pile, p, station, admin, base['source_credentials']['password'])
        entree = fin.enter_context(port.accept()[0])
        entree.settimeout(3)
        # Données de confirmation fictives du cluster éphémère. Deux pipelines,
        # une invitation en attente, aucun identifiant dans les résultats Vigie.
        sql("""INSERT INTO station_cles(station_pub,pipeline,mountpoint) VALUES
                ('fictif','un','TEMOIN'),('fictif','deux','END1');
               INSERT INTO station_invitation_batches(id,body_sha256) VALUES ('banc','fictif');
               INSERT INTO station_invitations(id,batch_id,station_id,mountpoint,secret_sha256,scopes,state,expires_at)
                 VALUES ('banc','banc','fictif','END2','fictif','{}','claimed',now()+interval '1 hour');""")
        for mp in ('END1', 'END2'):
            api(pile, f'bases/{mp}/station-tokens', admin, dict(scopes=['status:read']))
        sql("""UPDATE station_invitations SET token_id=(SELECT token_id FROM station_tokens
               WHERE mountpoint='END2' LIMIT 1) WHERE id='banc'""")

        def points():
            doc = api(pile, route, equipe)
            assert all(x not in str(doc) for x in ('token_id', 'station_pub', 'fictif', 'password'))
            return {x['mp']: x for x in doc['items']}

        assert set(points()) == {'END1', 'TEMOIN'}
        # Aucun compte ni client rover supplémentaire. Attendre la découverte
        # de la base par le processus gnss-qc puis retirer 3 époques à 10 Hz.
        debut = time.monotonic()
        t = gps(time.time(), 18)
        etats = []
        depart = None
        for i in range(1250):
            time.sleep(max(0, debut + i / 10 - time.monotonic()))
            k = i - depart if depart is not None else -1
            date = t + i * 100
            if 150 <= k < 380:
                date = t + (depart + 149) * 100
            if k not in (30, 31, 32):
                entree.sendall(paquet(date % SEMAINE))
            if i == 100:
                sql("UPDATE station_invitations SET state='confirmed' WHERE id='banc'")
                assert 'END2' in points()
            if i == 200:
                sql("UPDATE station_cles SET revoked_at=now() WHERE mountpoint='END1'")
                assert 'END1' not in points()
            if i % 20:
                continue
            lignes = points()
            v = lignes['TEMOIN']['hub']
            if i and i % 200 == 0 and not v:
                print('Attente QC', i, p.sql("SELECT count(*) FROM stream_qc WHERE mountpoint='TEMOIN'"), flush=True)
            if not v or (etats and v['at'] == etats[-1]['at']):
                continue
            etats.append(v)
            print(i, sorted(lignes), v, flush=True)
            if depart is None and v['etat'] == 'ok' and v['pas'] == 100:
                depart = i
            if k >= 520 and v['etat'] == 'ok':
                break
        assert depart is not None
        assert (v['station'], v['pas']) == (23, 100)
        assert any(e['etat'] == 'fige' for e in etats)
        assert any(e['lacunes'] == 3 for e in etats)
        assert any(e['lacunes'] == 230 for e in etats)
        assert v['etat'] == 'ok'
        detail = api(pile, 'bases/TEMOIN/receivers?continuity=true', equipe)
        assert detail['witness']['hub']['etat'] == 'ok'
        assert p.sql("SELECT count(*) FROM sessions WHERE mountpoint='TEMOIN' AND kind='client'") == 0
        assert p.sql("SELECT count(*) FROM sessions WHERE mountpoint='TEMOIN' AND kind='hub'") > 0
        print('Le lecteur QC est classé Hub, aucun rover client compté sur le point de montage.')
        assert detail['origine_mois'] == 'hub' and detail['months'][0]['observe'] >= 50
        sql("""UPDATE station_invitations SET state='revoked' WHERE id='banc';
               UPDATE station_cles SET revoked_at=now() WHERE mountpoint='TEMOIN'""")
        assert not points()
        print('Reprise, 3 + 230 époques manquantes estimées, ajout et retrait à chaud, droits OK')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--banc', type=Path, required=True)
    parser.add_argument('--station', type=Path, required=True)
    args = parser.parse_args()
    if os.getuid() == 0 or {n for _, n in socket.if_nameindex()} != {'lo'}:
        raise RuntimeError('compte non privilégié et boucle locale seule requis')
    sys.path.insert(0, str(args.banc.resolve()))
    import pile
    pile.RACINE = ICI.parents[1]
    pile.CASTER = pile.RACINE / 'target/caster-c23/caster'
    with tempfile.TemporaryDirectory() as dossier:
        p = pile.Pile(Path(dossier))
        p.env.update(HUB_TLS_BIND='127.0.0.1:18443', HUB_TLS_SANS='127.0.0.1')
        try:
            p.demarrer()
            essai(pile, p, args.station.resolve())
        finally:
            p.fermer()


if __name__ == '__main__':
    try:
        main()
    except subprocess.CalledProcessError:
        sys.exit('échec de préparation du banc')
