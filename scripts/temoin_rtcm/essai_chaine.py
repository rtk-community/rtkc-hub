#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Station C, Hub C, caster, PostgreSQL, client TLS et témoin. Pile locale jetable."""
import argparse
import contextlib
import http.client
import json
import os
from pathlib import Path
import secrets
import socket
import subprocess
import sys
import tempfile
import threading
import time

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
from suivi import gps, SEMAINE
from test_suivi import paquet

POINT = 'TEMOIN'
URL = 'https://127.0.0.1:18443'


def api(pile, path, token, body=None, attendu=(200, 201)):
    with contextlib.closing(http.client.HTTPConnection(pile.IP, pile.HUB, timeout=5)) as c:
        c.request('POST' if body else 'GET', '/api/v1/' + path,
                  json.dumps(body) if body else None, {'Authorization': 'Bearer ' + token,
                                                     'Content-Type': 'application/json'})
        r = c.getresponse()
        if r.status not in attendu:
            raise RuntimeError(f'{path} HTTP {r.status}')
        return json.load(r)


def demarrer_station(pile, p, binaire, admin, mdp):
    jeton = api(pile, 'bases/TEMOIN/station-tokens', admin,
                dict(scopes=['status:read', 'telemetry:write', 'metadata:write', 'operations:read']))['token']
    ca = api(pile, 'station-ca', admin)['ca_pem']
    for fichier, valeur in [('jeton', jeton), ('source', mdp), ('hub.pem', ca)]:
        with (p.dossier / fichier).open('x') as out:
            os.fchmod(out.fileno(), 0o600)
            out.write(valeur + '\n')
    (p.dossier / 'station.toml').write_text(f'''[station]
name = "Banc"
[api]
listen = "127.0.0.1:19089"
[[pipeline]]
id = "base"
enabled = true
[pipeline.station]
station_id = 23
ecef = [4201000.5, 177000.25, 4779000.75]
antenna = "TRM59800.00     NONE"
[[pipeline.input]]
kind = "tcp"
address = "127.0.0.1:19088"
[[pipeline.output]]
kind = "ntrip"
host = "127.0.0.1"
port = {pile.SOURCE}
mountpoint = "TEMOIN"
password_file = "source"
[[hub]]
url = "{URL}"
ca_file = "hub.pem"
token_file = "jeton"
telemetry = true
update = false
reports = false
''')
    p.env['STATION_DIAGNOSTIC_HUB'] = URL
    p.lancer('station', binaire, '--config', p.dossier / 'station.toml')


def exercice(pile, p, binaire, aval):
    admin = pile.api('/api/v1/auth/login', dict(username='admin', password=p.env['ADMIN_PASSWORD']))['token']
    base = pile.api('/api/v1/bases', dict(mountpoint=POINT, lat=45.0, lon=3.0, qc_enabled=True), admin)
    route = 'bases/TEMOIN/receivers?continuity=true'
    assert api(pile, route, admin)['operator'] is True
    assert 'receivers' in api(pile, 'bases/TEMOIN/receivers', admin)
    p.commande('psql', '-X', '-v', 'ON_ERROR_STOP=1', '-f', str(ICI / 'test_suivi.sql'))
    print('Chronologie, fenêtres et isolation des mesures vérifiées', flush=True)
    users = {}
    for role in ('owner', 'viewer', 'operator'):
        login = dict(username='essai' + role, password=secrets.token_urlsafe(27) + 'Aa9!')
        api(pile, 'users', admin, dict(**login, role=role))
        users[role] = pile.api('/api/v1/auth/login', login)['token']
    p.commande('psql', '-X', '-v', 'ON_ERROR_STOP=1', '-c',
               "UPDATE bases SET owner_id=(SELECT id FROM users WHERE username='essaiowner') WHERE mountpoint='TEMOIN'")
    api(pile, route, users['viewer'], attendu=(403, 404))
    api(pile, route.replace('TEMOIN', 'END1'), users['owner'], attendu=(403, 404))
    # La Station demande le dernier état QC avant sa première publication.
    # Donner au Hub une vraie fenêtre d'observation avant de lancer la Station.
    p.lancer('amorce', p.dossier / 'bin/gnss-sim', 'world', pile.IP, str(pile.SOURCE),
             POINT, base['source_credentials']['password'], 'lat=45', 'lon=3', 'h=300',
             'systems=GERC', f't0={int(time.time()) // 3600 * 3600}', 'rcv_seed=5')
    pile.attendre('instantané Station', lambda: p.sql(
        "SELECT count(*) FROM stream_qc WHERE mountpoint='TEMOIN' "
        "AND seq IS NOT NULL AND station_snapshot IS NOT NULL") > 0)
    pile.attendre('ciel et signaux', lambda: p.sql(
        "SELECT count(*) FROM stream_sky WHERE mountpoint='TEMOIN'") > 0)
    print('QC et ciel prêts', flush=True)
    amorce = p.services['amorce']
    amorce.terminate()
    amorce.wait(timeout=5)
    del p.services['amorce']
    with contextlib.ExitStack() as fin:
        port = fin.enter_context(socket.socket())
        port.bind(('127.0.0.1', 19088))
        port.listen()
        port.settimeout(10)
        demarrer_station(pile, p, binaire, admin, base['source_credentials']['password'])
        entree = fin.enter_context(port.accept()[0])
        entree.settimeout(3)
        p.comptes[POINT] = p.comptes['END1']
        for _ in range(25):
            entree.sendall(paquet(gps(time.time(), 18)))
            time.sleep(.1)
            try:
                rover = fin.enter_context(pile.connecter(p, POINT))
                break
            except RuntimeError:
                continue
        else:
            raise RuntimeError('source NTRIP non disponible')
        rd, wr = os.pipe()
        ref = fin.enter_context(os.fdopen(wr, 'wb', buffering=0))
        with os.fdopen(rd, 'rb') as lecture:
            obs = subprocess.Popen([sys.executable, '-I', '-B', str(ICI / 'suivi.py'), '--point', POINT,
                                    '--station', '23', '--hz', '10', '--reference-fd', str(lecture.fileno())],
                                   env={'PATH': os.environ['PATH']}, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                   pass_fds=(lecture.fileno(),))
        bilans = []

        def collecter():
            with obs.stdout:
                for ligne in obs.stdout:
                    bilans.append(json.loads(ligne))

        collecte = threading.Thread(target=collecter)
        collecte.start()
        stop = threading.Event()

        # Le scénario aval ne modifie que les trames synthétiques déjà lues
        # par ce client TLS. Reconstituer les trames malgré le découpage TCP.
        remplacements = {}
        traitees = []

        def lire():
            tampon = bytearray()
            while not stop.is_set():
                bloc = rover.recv(16384)
                if not bloc:
                    return
                if aval:
                    tampon.extend(bloc)
                    sortie = bytearray()
                    while len(tampon) >= 3:
                        assert tampon[0] == 0xd3
                        taille = 6 + ((tampon[1] & 3) << 8) + tampon[2]
                        if len(tampon) < taille:
                            break
                        trame = bytes(tampon[:taille])
                        del tampon[:taille]
                        if trame in remplacements:
                            traitees.append(trame)
                        sortie.extend(remplacements.get(trame, trame))
                    bloc = sortie
                obs.stdin.write(bloc)
                obs.stdin.flush()

        client = threading.Thread(target=lire)
        client.start()
        try:
            origine = (int(time.time()) // 5 + 1) * 5
            debut = gps(origine, 18)
            etats = []
            depart = None if aval else 0
            divergence = False
            for i in range(int((time.time() - origine) * 10), 1806):
                time.sleep(max(0, origine + i / 10 - time.time()))
                trame = paquet((debut + i * 100) % SEMAINE)
                ref.write(trame)
                if aval or i not in (30, 31, 32):
                    if not aval and 100 <= i < 200:
                        trame = paquet((debut + 9900) % SEMAINE)
                    entree.sendall(trame)
                if i >= 65 and i % 50 == 15:
                    r = api(pile, route, users['operator'])
                    if not bilans:
                        continue
                    w = bilans[-1]
                    etats.append(w['etat'])
                    print(i, w['etat'], w['recues'], w['pertes'], flush=True)
                    if aval:
                        hub = (r.get('witness') or {}).get('hub', {})
                        if hub.get('etat') == 'ok' and hub.get('id') == 23 and hub.get('pas') == 100:
                            if depart is None:
                                depart = (i // 50 + 1) * 50
                                def vecteur(k):
                                    return paquet((debut + (depart + k) * 100) % SEMAINE)
                                remplacements = {vecteur(k): b'' for k in (30, 31, 32)}
                                remplacements.update({vecteur(k): vecteur(99) for k in range(100, 200)})
                            if w['etat'] == 'fige' and i > depart + 100:
                                divergence = True
                                print('Hub en progression, témoin externe figé', flush=True)
                    if depart is not None and i >= depart + 315 and r['first_telemetry']:
                        break
            if aval:
                assert divergence and len(traitees) == len(set(traitees)) == 103
                assert set(r['witness']) == {'hub'} and r['witness']['hub']['etat'] == 'ok'
            assert 'fige' in etats and 'pertes' in etats and etats[-1] == 'ok'
            jalons = ('first_rover', 'first_source', 'first_telemetry', 'last_use')
            print({k: bool(r[k]) for k in jalons}, flush=True)
            if not r['first_telemetry']:
                with contextlib.closing(http.client.HTTPConnection('127.0.0.1', 19089, timeout=4)) as c:
                    c.request('GET', '/api/status')
                    etat = json.load(c.getresponse())['hubs'][0]
                    cles = ('requests', 'telemetry_sent', 'telemetry_refused', 'state', 'last_error_code')
                    print({k: etat.get(k) for k in cles})
            assert all(r[k] for k in jalons)
            disque = r['samples'][0].get('disk')
            assert disque is None or 0 <= disque <= 100
            pertes = sum(x['pertes'] or 0 for x in bilans)
            assert pertes == 103, pertes
            assert 'months_external' not in r and r['months']
            owner = api(pile, route, users['owner'])
            assert owner['operator'] is False and 'station_token_issued' not in str(owner)
            print(json.dumps(dict(etats=etats, pertes=pertes, disque=disque is not None, telemetrie=True, droits=True)))
        finally:
            stop.set()
            rover.shutdown(socket.SHUT_RDWR)
            client.join(timeout=5)
            obs.stdin.close()
            assert obs.wait(timeout=12) == 0
            collecte.join(timeout=3)
            assert not collecte.is_alive() and not client.is_alive()


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--station', type=Path, required=True, help='binaire C de la Station')
    ap.add_argument('--aval', action='store_true', help='défaut simulé uniquement après le client TLS')
    args = ap.parse_args()
    if os.getuid() == 0 or {n for _, n in socket.if_nameindex()} != {'lo'}:
        raise RuntimeError('compte non privilégié et boucle locale seule requis')
    import pile_locale as pile
    with tempfile.TemporaryDirectory() as dossier:
        p = pile.Pile(Path(dossier))
        p.env.update(HUB_TLS_BIND='127.0.0.1:18443', HUB_TLS_SANS='127.0.0.1')
        try:
            p.demarrer()
            exercice(pile, p, args.station.resolve(), args.aval)
        finally:
            p.fermer()


if __name__ == '__main__':
    try:
        main()
    except subprocess.CalledProcessError:
        sys.exit('échec de préparation du banc')
