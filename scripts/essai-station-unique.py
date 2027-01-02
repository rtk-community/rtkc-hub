#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Essais du programme Station C. Réseau isolé, sans périphérique."""

import argparse
from contextlib import contextmanager
import http.client
import json
import os
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time

HOTE = '127.0.0.1'
API = 16411
SORTIE = 16412


def exiger(condition, message):
    if not condition:
        raise RuntimeError(message)


def configuration(identifiants, groupe='toit', entrees=1):
    texte = f'''[station]
name = "Banc"
auto_receivers = false
[api]
listen = "{HOTE}:{API}"
'''
    for i, nom in enumerate(identifiants):
        texte += f'''[[pipeline]]
id = "{nom}"
failover_after_s = 5
[pipeline.station]
station_id = {i + 1}
antenna_group = "{groupe if i == 2 else 'toit'}"
'''
        for j in range(entrees if not i else 1):
            texte += f'''[[pipeline.input]]
kind = "tcp"
address = "{HOTE}:{16420 + i * 10 + j}"
'''
        if not i:
            if len(identifiants) > 1:
                texte += '[pipeline.complete]\nfrom = ["b", "s"]\n'
            texte += f'''[[pipeline.output]]
kind = "tcp_server"
listen = "{HOTE}:{SORTIE}"
'''
    return texte


def verifier_configuration(binaire, cfg, texte, raison=None):
    cfg.write_text(texte, encoding='utf-8')
    p = subprocess.run([binaire, '--check', '--config', cfg], timeout=15, text=True,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if raison is None:
        exiger(p.returncode == 0, 'Configuration valable refusée\n' + p.stdout)
    else:
        exiger(p.returncode > 0 and raison in p.stdout,
               f'Refus motivé attendu ({raison}), code {p.returncode}\n{p.stdout}')


def position(x, identifiant=1):
    """RTCM 1005, repères distincts même si la Station réécrit le numéro de base."""
    champs = [(1005, 12), (identifiant, 12), (0, 6), (14, 4), (x, 38), (0, 2),
              (3100000000, 38), (0, 2), (45300000000, 38)]
    return encoder(champs)


def observation(prn, millisecondes):
    """RTCM 1077, un satellite GPS et une cellule L1C. Une époque nouvelle à chaque envoi."""
    return encoder([(1077, 12), (1, 12), (millisecondes, 30), (0, 19),
                    (1 << (64 - prn), 64), (1 << 30, 32), (1, 1),
                    (73, 8), (0, 4), (500, 10), (0, 14),
                    (0, 20), (0, 24), (55, 10), (0, 1), (704, 10), (0, 15)])


def encoder(champs):
    bits = ''.join(f'{v:0{n}b}' for v, n in champs)
    taille = (len(bits) + 7) // 8
    charge = int(bits.ljust(8 * taille, '0'), 2).to_bytes(taille, 'big')
    corps = bytes((0xd3, 0, taille)) + charge
    crc = 0
    for octet in corps:
        crc ^= octet << 16
        for _ in range(8):
            crc <<= 1
            if crc & 0x1000000:
                crc ^= 0x1864CFB
    return corps + crc.to_bytes(3, 'big')


@contextmanager
def source(port, message, prn):
    fin = threading.Event()
    with socket.create_server((HOTE, port)) as serveur:
        serveur.settimeout(0.2)

        def emettre():
            while not fin.is_set():
                try:
                    client, _ = serveur.accept()
                except TimeoutError:
                    continue
                with client:
                    client.settimeout(1)
                    try:
                        while not fin.wait(0.1):
                            ms = 100 * (int(time.monotonic() * 10) % 6048000)
                            client.sendall(message + observation(prn, ms))
                    except OSError:
                        continue

        fil = threading.Thread(target=emettre)
        fil.start()
        try:
            yield fin
        finally:
            fin.set()
            fil.join()


def lire(chemin, port=API):
    c = http.client.HTTPConnection(HOTE, port, timeout=2)
    try:
        c.request('GET', chemin)
        rep = c.getresponse()
        if chemin == '/':
            exiger(rep.status == 302 and rep.getheader('Location') == '/vigie/accueil.html',
                   'La racine ne mène pas à l’accueil de la Station')
            return lire('/vigie/accueil.html', port)
        exiger(rep.status == 200, f'{chemin} HTTP {rep.status}')
        return rep.read()
    finally:
        c.close()


def attendre(proc, principal):
    limite = time.monotonic() + (30 if principal else 60)
    while time.monotonic() < limite:
        exiger(proc.poll() is None, 'Arrêt prématuré de la Station')
        try:
            p = json.loads(lire('/api/status'))['pipelines'][0]
        except ConnectionRefusedError:
            time.sleep(0.2)
            continue
        if principal:
            if p['active_input'] == 0 and p['outputs'][0]['state'] == 'listening':
                return
        elif p['active_input'] == 1 and p['switches'] >= 1:
            return
        time.sleep(0.25)
    raise RuntimeError('Entrée attendue absente ou sortie inactive')


def recevoir(client, attendu, duree, minimum):
    fin = time.monotonic() + duree
    recu = bytearray()
    while time.monotonic() < fin:
        try:
            bloc = client.recv(4096)
        except TimeoutError:
            continue
        exiger(bloc, 'La Station a fermé la connexion TCP')
        recu.extend(bloc)
    exiger(len(recu) >= minimum and recu.count(attendu) >= 2,
           f'Source attendue non retrouvée dans {len(recu)} octets')
    return recu


def verifier_pages(port):
    accueil = lire('/', port).decode('utf-8')
    exiger('<title>RTKC Station — État</title>' in accueil, 'Titre de la Station')
    page = lire('/vigie/flux.html', port).decode('utf-8')
    exiger('<title>RTKC Station — Flux</title>' in page and 'src="flux.js"' in page, 'Page Flux')
    script = lire('/vigie/flux.js', port).decode('utf-8')
    exiger('rtcm: "Messages RTCM' in script and 'lire(api, "/api/flux/history' in script,
           'Messages RTCM et historique de la page Flux')
    etat = json.loads(lire('/api/update', port))
    exiger(etat['edition'] == 'station' and etat['pending'] is None, 'État initial de la mise à jour')
    historique = json.loads(lire('/api/flux/history?minutes=10&points=50', port))
    exiger(len(historique['chains']) == 1, 'Historique de la chaîne active')
    print('Accueil, page Flux, historique et état de mise à jour vérifiés')


def flux(binaire, cfg):
    a, b = position(44800000000), position(44800002000)
    secours = position(44800002000, 2)
    with source(16420, a, 3) as couper, source(16421, b, 7):
        with subprocess.Popen([binaire, '--config', cfg]) as proc:
            try:
                attendre(proc, True)
                with socket.create_connection((HOTE, SORTIE), timeout=2) as client:
                    client.settimeout(0.25)
                    recu = recevoir(client, a, 6, 200)
                    exiger(b not in recu and secours not in recu, 'Secours déjà présent avant la coupure')
                    print(f'Entrée principale, {len(recu)} octets en 6 secondes')
                    couper.set()
                    attendre(proc, False)
                    # Le secours garde son repère et reçoit le deuxième identifiant.
                    recu = recevoir(client, secours, 5, 2 * len(b))
                    exiger(a not in recu, 'Trame du principal encore présente après la bascule')
                    print('Deuxième source reconnue sur la même connexion TCP')
                verifier_pages(API)
            finally:
                if proc.poll() is None:
                    proc.terminate()
                    try:
                        proc.wait(10)
                    except subprocess.TimeoutExpired:
                        proc.kill()
                        proc.wait()
            exiger(proc.returncode == 0, f'Arrêt anormal de la Station ({proc.returncode})')


def isoler(binaire):
    commande = [sys.executable, '-I', str(Path(__file__).resolve()), '--isole', str(binaire)]
    if os.geteuid() == 0:
        lanceur = ['unshare', '-n']
    elif shutil.which('sudo') and subprocess.run(['sudo', '-n', 'true'], stderr=subprocess.DEVNULL).returncode == 0:
        # Seules la création du réseau et l'activation de lo nécessitent ces droits.
        lanceur = ['sudo', '-n', 'unshare', '-n']
        commande = ['setpriv', '--reuid', str(os.getuid()), '--regid', str(os.getgid()),
                    '--init-groups', '--', *commande]
    else:
        # Poste sans sudo non interactif, si le noyau autorise les espaces utilisateur.
        lanceur = ['unshare', '-rn']
    print('Isolation réseau via ' + ' '.join(lanceur), flush=True)
    os.execvp(lanceur[0], [*lanceur, 'sh', '-ec', 'ip link set lo up; exec "$@"', 'sh', *commande])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('programme', type=Path)
    parser.add_argument('--isole', action='store_true', help=argparse.SUPPRESS)
    args = parser.parse_args()
    binaire = args.programme.resolve(strict=True)
    if not args.isole:
        isoler(binaire)
    exiger([nom for _, nom in socket.if_nameindex()] == ['lo'], 'Espace réseau isolé requis')
    with tempfile.TemporaryDirectory(prefix='station-unique-') as tmp:
        os.chdir(tmp)
        os.environ['HOME'] = os.environ['STATION_BASE_DIR'] = tmp
        cfg = Path(tmp) / 'station.toml'
        verifier_configuration(binaire, cfg, configuration('abs'))
        print('Trois récepteurs, dont deux pour le complément')
        verifier_configuration(binaire, cfg, configuration('a', entrees=5), 'quatre au plus')
        print('Cinquième récepteur refusé, limite précisée')
        verifier_configuration(binaire, cfg, configuration('abs', 'cour'), "même groupe d'antenne")
        print('Groupe différent refusé, motif précisé')
        verifier_configuration(binaire, cfg, configuration('a', entrees=2))
        flux(binaire, cfg)


if __name__ == '__main__':
    main()
