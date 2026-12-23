#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Un réveil tardif ne doit ni répéter ni perdre une époque du simulateur à 1 Hz."""
import concurrent.futures
import os
import signal
import socket
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import compare_gnss_sim_net as net  # noqa: E402


def epoque_gps(bloc):
    """Millisecondes de la semaine dans le MSM GPS (1074 ou 1077) du bloc RTCM."""
    i = 0
    while i + 6 <= len(bloc) and bloc[i] == 0xD3:
        taille = int.from_bytes(bloc[i + 1:i + 3], 'big') & 0x3FF
        if i + taille + 6 > len(bloc):
            break
        charge = bloc[i + 3:i + 3 + taille]
        if len(charge) >= 7 and int.from_bytes(charge[:2], 'big') >> 4 in (1074, 1077):
            # Après le type et la station (12 + 12 bits), 30 bits d'époque.
            return int.from_bytes(charge[3:7], 'big') >> 2
        i += taille + 6
    raise RuntimeError('bloc sans époque MSM GPS')


def observer(racine, mode, retard):
    d = racine / (mode + str(retard))
    d.mkdir()
    banc = net.Banc(d, str(Path(sys.argv[1]).resolve()), str(Path(sys.argv[2]).resolve()), [])
    banc.lent = 1
    suspendu = False

    def progres(p, n):
        nonlocal suspendu
        # Trois secondes complètes reçues. Si le banc a manqué ce point,
        # l'absence de suspension fera échouer l'essai.
        if n != 3 or suspendu:
            return
        p.send_signal(signal.SIGSTOP)
        try:
            if net.attendre(lambda: os.waitid(os.P_PID, p.pid, os.WSTOPPED | os.WNOHANG), 3):
                time.sleep(2.4)
                suspendu = True
        finally:
            p.send_signal(signal.SIGCONT)

    suivi = progres if retard else None
    if mode in ('source', 'world'):
        cas = dict(args=[mode, 'BASE', 'essai'], refus={}, blocs=8, mounts=['/BASE'])
        obs = net.cas_source(banc, cas, 1, d, suivi)
        trames = obs['flux /BASE'].v[:8]
        if len(trames) != 8 or not all(trames):
            raise RuntimeError(f'{mode} : flux incomplet')
        for i, bloc in enumerate(trames):
            attendu = (net.TOW_DEPART + i) * 1000
            recu = epoque_gps(bloc)
            if recu != attendu:
                raise RuntimeError(f'{mode} : bloc {i + 1}, époque GPS {recu} ms au lieu de {attendu} ms')
    else:
        cas = dict(args=[mode, 'ADRESSE'], secondes=9)
        with socket.socket() as s:
            s.bind(('127.0.0.1', 0))
            port = s.getsockname()[1]
        obs = net.cas_recepteur(banc, cas, 1, d, suivi, port)
        secondes = {net.instant_seconde(k): v for k, v in obs['secondes'].items()}
        trames = [secondes.get(net.TOW_DEPART + i) for i in range(2, 9)]
        if obs['découpe'] or not all(trames):
            raise RuntimeError(f'{mode} : seconde incomplète')
    if obs['code'] is not None or suspendu != retard:
        raise RuntimeError(f'{mode} : arrêt inattendu ou suspension absente')
    return trames


def verifier(racine, mode):
    normal = observer(racine, mode, False)
    tardif = observer(racine, mode, True)
    if normal != tardif:
        raise RuntimeError(f'{mode} : trames différentes après une suspension de 2,4 s')


if __name__ == '__main__':
    erreurs = 0
    with tempfile.TemporaryDirectory() as dossier, concurrent.futures.ThreadPoolExecutor(4) as pool:
        essais = [pool.submit(verifier, Path(dossier), mode)
                  for mode in ('source', 'world', 'f9p', 'mosaic')]
        for essai in essais:
            try:
                essai.result()
            except Exception as exc:
                erreurs += 1
                print('ÉCHEC', repr(exc))
    print(f'4 comparaisons avec suspension, {erreurs} échec(s)')
    sys.exit(bool(erreurs))
