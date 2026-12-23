#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Un réveil tardif ne doit ni répéter ni perdre une époque du simulateur à 1 Hz."""
import concurrent.futures
import signal
import sys
import tempfile
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import compare_gnss_sim_net as net  # noqa: E402


class Banc(net.Banc):
    lent = 1

    def lancer(self, *args, **kwargs):
        p = super().lancer(*args, **kwargs)
        self.pause = threading.Event()

        def suspendre():
            if not self.retarder:
                return
            time.sleep(3)
            if p.poll() is None:
                p.send_signal(signal.SIGSTOP)
                try:
                    time.sleep(2.4)
                finally:
                    p.send_signal(signal.SIGCONT)
                self.pause.set()

        self.fil = threading.Thread(target=suspendre)
        self.fil.start()
        return p

    def finir(self, p, attendre=None):
        self.fil.join()
        return super().finir(p, attendre)


def observer(racine, mode, numero, retard):
    d = racine / (mode + str(retard))
    d.mkdir()
    banc = Banc(d, str(Path(sys.argv[1]).resolve()), str(Path(sys.argv[2]).resolve()), [])
    banc.retarder = retard
    if mode in ('source', 'world'):
        cas = dict(args=[mode, 'BASE', 'essai'], refus={}, blocs=8, mounts=['/BASE'])
        obs = net.cas_source(banc, cas, 1, d)
        trames = obs['flux /BASE'].v[:8]
        if len(trames) != 8 or not all(trames):
            raise RuntimeError(f'{mode} : flux incomplet')
    else:
        cas = dict(args=[mode, 'ADRESSE'], secondes=9, _i=numero)
        obs = net.cas_recepteur(banc, cas, 1, d)
        secondes = {net.instant_seconde(k): v for k, v in obs['secondes'].items()}
        trames = [secondes.get(net.TOW_DEPART + i) for i in range(2, 9)]
        if obs['découpe'] or not all(trames):
            raise RuntimeError(f'{mode} : seconde incomplète')
    if obs['code'] is not None or banc.pause.is_set() != retard:
        raise RuntimeError(f'{mode} : arrêt inattendu ou suspension absente')
    return trames


def verifier(racine, numero, mode):
    normal = observer(racine, mode, numero, False)
    tardif = observer(racine, mode, numero, True)
    if normal != tardif:
        raise RuntimeError(f'{mode} : trames différentes après une suspension de 2,4 s')


if __name__ == '__main__':
    erreurs = 0
    with tempfile.TemporaryDirectory() as dossier, concurrent.futures.ThreadPoolExecutor(4) as pool:
        essais = [pool.submit(verifier, Path(dossier), i, mode)
                  for i, mode in enumerate(('source', 'world', 'f9p', 'mosaic'))]
        for essai in essais:
            try:
                essai.result()
            except Exception as exc:
                erreurs += 1
                print('ÉCHEC', repr(exc))
    print(f'4 comparaisons avec suspension, {erreurs} échec(s)')
    sys.exit(bool(erreurs))
