# SPDX-License-Identifier: AGPL-3.0-or-later
"""Distinguer une fin de trame en attente d'une perte sur un flux synthétique."""
import argparse
import asyncio
import json
from pathlib import Path
import runpy
import socket
import subprocess
import tempfile

banc = runpy.run_path(str(Path(__file__).resolve().parents[1] / 'essai-transport-local.py'))
adresse = banc['ADRESSE']


async def verifier(chemin, d, brut):
    with socket.socket() as sonde:
        sonde.bind((adresse, 0))
        port = sonde.getsockname()[1]
    mdp = banc['config'](d, port, brut=brut)
    motif = banc['trame'](1, 16, False)
    position = motif.index(bytes.fromhex('d3 d4 d5'))
    taille = (int.from_bytes(motif[position + 1:position + 3], 'big') & 1023) + 6
    suite = bytes(taille - len(motif) + position)
    assert (len(motif), position, len(suite)) == (250, 228, 197)
    service = subprocess.Popen([str(chemin), '-c', 'essai.yaml'], cwd=d, stdin=subprocess.DEVNULL,
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    connexions = []
    try:
        for _ in range(100):
            if service.poll() is not None:
                raise RuntimeError('Le processus de test a quitté')
            try:
                retour, src = await asyncio.open_connection(adresse, port)
                connexions.append(src)
                break
            except ConnectionRefusedError:
                await asyncio.sleep(.03)
        else:
            raise RuntimeError('Démarrage impossible')
        src.write(f'SOURCE {mdp} /TEST01\r\nSource-Agent: NTRIP essai\r\n\r\n'.encode('ascii'))
        await src.drain()
        assert (await retour.readline()).split()[1] == b'200'
        flux, lecteur = await asyncio.open_connection(adresse, port)
        connexions.append(lecteur)
        lecteur.write(b'GET /TEST01 HTTP/1.0\r\nUser-Agent: NTRIP essai\r\n\r\n')
        await lecteur.drain()
        assert (await flux.readline()).startswith(b'ICY 200')
        src.write(motif)
        await src.drain()
        n = len(motif) if brut else position
        debut = await flux.readexactly(2)
        prefixe = b'' if debut == b'\r\n' else debut
        recu = prefixe + await flux.readexactly(n - len(prefixe))
        assert recu == motif[:n]
        # Lire sans dépasser la durée de vidange du banc. Toute donnée ou fermeture
        # prématurée contredit le découpage attendu, y compris un doublon en brut.
        try:
            await asyncio.wait_for(flux.read(1), timeout=1)
        except TimeoutError:
            pass
        else:
            raise AssertionError('Arrivée supplémentaire ou fin de flux prématurée')
        # Cette relance appartient uniquement au diagnostic, hors mesure de charge.
        src.write(suite)
        await src.drain()
        fin = await flux.readexactly(len(motif) - n + len(suite))
        assert recu + fin == motif + suite
        print(json.dumps(dict(brut_declare=brut, avant_suite=len(recu), differes=len(motif) - n,
                              suite=len(suite), total=len(recu) + len(fin))))
    finally:
        for writer in connexions:
            writer.close()
        if service.poll() is None:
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
    exe = parser.parse_args().caster.resolve()
    for declare in (False, True):
        with tempfile.TemporaryDirectory() as dossier:
            asyncio.run(asyncio.wait_for(verifier(exe, Path(dossier), declare), 12))
