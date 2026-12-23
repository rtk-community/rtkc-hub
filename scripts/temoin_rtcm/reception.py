# SPDX-License-Identifier: AGPL-3.0-or-later
"""Essai de bout en bout avec deux abonnements sur la boucle locale."""
import argparse
from contextlib import ExitStack
from io import BytesIO
import json
from pathlib import Path
import runpy
import socket
import subprocess
import tempfile
import time

import temoin

outils = runpy.run_path(str(Path(__file__).resolve().parents[1] / 'essai-transport-local.py'))
adresse = outils['ADRESSE']


def trame(type_rtcm, taille, marque):
    charge = (type_rtcm << 4).to_bytes(2, 'big') + bytes([marque]) * (taille - 2)
    bloc = b'\xd3' + taille.to_bytes(2, 'big') + charge
    crc = 0
    for octet in bloc:
        crc ^= octet << 16
        for _ in range(8):
            crc = (crc << 1) ^ (0x1864cfb if crc & 0x800000 else 0)
    return bloc + crc.to_bytes(3, 'big')


def abonnement(pile, port, point, version):
    sock = pile.enter_context(socket.create_connection((adresse, port), timeout=3))
    f = pile.enter_context(sock.makefile('rb'))
    entetes = f'GET /{point} HTTP/1.{version - 1}\r\nUser-Agent: NTRIP test\r\n'
    if version == 2:
        entetes += f'Host: {adresse}:{port}\r\nNtrip-Version: Ntrip/2.0\r\n'
    sock.sendall((entetes + '\r\n').encode('ascii'))
    statut = f.readline(4096).strip().split()
    assert len(statut) >= 2 and statut[1] == b'200', statut[:2]
    assert statut[0] in (b'ICY', b'HTTP/1.0', b'HTTP/1.1')
    champs = {}
    if statut[0] != b'ICY':
        for _ in range(64):
            ligne = f.readline(4096)
            if ligne == b'\r\n':
                break
            cle, valeur = ligne.split(b':', 1)
            champs[cle.lower()] = valeur.strip().lower()
        else:
            raise ValueError('Trop d’en-têtes')
    return sock, f, statut[0], champs


def lecture(sock, f, statut, champs, taille):
    if champs.get(b'transfer-encoding') == b'chunked':
        bloc = bytearray()
        while len(bloc) < taille:
            n = int(f.readline(64).split(b';', 1)[0], 16)
            assert 0 < n <= taille - len(bloc)
            bloc.extend(f.read(n))
            assert f.read(2) == b'\r\n'
        donnees = bytes(bloc)
    else:
        premier = f.read(1)
        if statut == b'ICY' and premier == b'\r':
            assert f.read(1) == b'\n'
            premier = f.read(1)
        donnees = premier + f.read(taille - len(premier))
    sock.settimeout(0.15)
    try:
        extra = f.read(1)
        assert not extra, 'octet supplémentaire après émission'
    except TimeoutError:
        pass
    return donnees


def scenario(port, mdp, i, refs):
    mp = f'TEST{i:02}'
    charge = b''.join(trame(t, 19 if t == 1005 else 21, i) for t in refs)
    charge += trame(1077, 42, 211) + trame(1094, 36, i)
    with ExitStack() as pile:
        src = pile.enter_context(socket.create_connection((adresse, port), timeout=3))
        src.sendall(f'SOURCE {mdp} /{mp}\r\nSource-Agent: NTRIP essai\r\n\r\n'.encode('ascii'))
        assert pile.enter_context(src.makefile('rb')).readline(4096).split()[1] == b'200'
        abos = [abonnement(pile, port, mp, version) for version in (1, 2)]
        src.sendall(charge)
        for version, abo in enumerate(abos, 1):
            if version == 2:
                assert abo[2] == b'HTTP/1.1' and abo[3].get(b'ntrip-version') == b'ntrip/2.0'
            else:
                assert abo[2] == b'ICY'
            recu = lecture(*abo, len(charge))
            rapport, code = temoin.analyser(BytesIO(charge), BytesIO(recu))
            assert recu == charge and code == (0 if refs else 1)
            controle = rapport['rover']
            assert controle['reference_absente_ou_incorrecte'] == (not refs)
            assert controle['types_msm_observes'] == {1077: 1, 1094: 1}
            assert controle['trames_crc_correct'] == len(refs) + 2
            assert not controle['octets_hors_trames']
            print(json.dumps(dict(demande=version, statut=abo[2].decode('ascii'),
                                  v2=abo[3].get(b'ntrip-version') == b'ntrip/2.0',
                                  references=refs, trames=len(refs) + 2, octets=len(recu))))


def main(chemin, d):
    with socket.socket() as sonde:
        sonde.bind((adresse, 0))
        port = sonde.getsockname()[1]
    mdp = outils['config'](d, port)
    with subprocess.Popen([str(chemin), '-c', 'essai.yaml'], cwd=d, stdin=subprocess.DEVNULL,
                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) as service:
        try:
            for _ in range(100):
                assert service.poll() is None
                try:
                    with socket.create_connection((adresse, port), timeout=1):
                        break
                except ConnectionRefusedError:
                    time.sleep(.03)
            else:
                raise RuntimeError('Démarrage impossible')
            for i, refs in enumerate(((1005,), (1006,), (1005, 1006), ()), 1):
                scenario(port, mdp, i, refs)
            a = trame(1006, 21, 0)
            for invalide, cle in ((a[:-1] + bytes([a[-1] ^ 1]), 'candidats_crc_incorrect'),
                                  (trame(1006, 19, 0), 'references_longueur_incorrecte')):
                rapport, code = temoin.analyser(BytesIO(a), BytesIO(a + invalide))
                observation = rapport['rover'][cle]
                assert code == 1 and (observation[1006] if isinstance(observation, dict) else observation) == 1
            print('CRC et longueur de référence incorrects détectés hors ligne')
        finally:
            service.terminate()
            try:
                service.wait(timeout=5)
            except subprocess.TimeoutExpired:
                service.kill()
                service.wait()
                raise


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--caster', required=True, type=Path)
    with tempfile.TemporaryDirectory() as dossier:
        main(parser.parse_args().caster.resolve(), Path(dossier))
