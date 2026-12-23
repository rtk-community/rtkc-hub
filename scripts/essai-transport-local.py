#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Contrôle local du transport avec des sources synthétiques, sans observations GNSS."""
import argparse
import asyncio
from functools import lru_cache
import hashlib
import json
import math
from pathlib import Path
import secrets
import socket
import struct
import subprocess
import sys
import tempfile
import time

ADRESSE = '127.0.0.1'
HORLOGE = time.monotonic_ns
ENTETE = struct.Struct('>4sBIQ')
CORPS = bytes(range(250 - ENTETE.size))
PAS = 250_000_000


def quantile(valeurs, q):
    return sorted(valeurs)[math.ceil(len(valeurs) * q) - 1] if valeurs else None


def reste(octet):
    x = octet << 16
    for _ in range(8):
        x = (x << 1) ^ (0x1864cfb if x & 0x800000 else 0)
    return x


CRC = tuple(map(reste, range(256)))
SIGNATURE = bytes.fromhex('d300f4ffe0')


@lru_cache(maxsize=256)
def trame(source, numero, encadree):
    data = ENTETE.pack(b'SIM1', source, numero, max(numero - 1, 0) * PAS) + CORPS
    if not encadree:
        return data
    bloc = SIGNATURE + data[:-8]
    crc = 0
    for x in bloc:
        crc = ((crc << 8) & 0xffffff) ^ CRC[(crc >> 16) ^ x]
    return bloc + crc.to_bytes(3, 'big')


def config(d, port, *, brut=False):
    lignes, droits, points = [], [], []
    mdp = secrets.token_hex(18)
    for i in range(1, 21):
        mp = f'TEST{i:02}'
        points.append(mp)
        lignes.append(f'STR;{mp};Transport;RAW;;2;GPS;TEST;FRA;46;2;0;0;essai;none;N;N;8000;')
        droits.append(f'{mp}:{mp}:{mdp}')
    for fichier, contenu in [('sources', droits), ('table', lignes), ('hotes', ['# vide']),
                             ('acces', [ADRESSE + ' -1'])]:
        (d / fichier).write_text('\n'.join(contenu) + '\n', encoding='ascii')
    # Le format STR est descriptif. Seuls ces points fictifs dédiés, sans aucun
    # filtre, doivent contourner le découpage RTCM pendant le scénario opaque.
    declaration = 'raw_mountpoints: [' + ', '.join(points) + ']\n' if brut else ''
    (d / 'essai.yaml').write_text(f"""listen:
  - port: {port}
    ip: {ADRESSE}
    queue_size: 1024
host_auth_file: hotes
blocklist_file: acces
source_auth_file: sources
sourcetable_file: table
access_log: acces.log
log: service.log
log_level: INFO
admin_user: admin
{declaration}""", encoding='ascii')
    return mdp


async def attendre(ns):
    while True:
        t = ns - HORLOGE()
        if t <= 0:
            return
        await asyncio.sleep(t / 1e9)


async def essai(d, chemin, mode, encadree, journal_test=None, *, temoin=False):
    direct = mode == 'direct'
    court = mode == 'court'
    nombre = 20 if court else 200
    duree = 4 if court else 20 if direct else 90 if journal_test else 300
    chauffe = 0 if direct else 1 if court else 60
    vidange = 1 if court or direct else 10
    limite = duree * 4
    sources, lecteurs, taches, retards, delais = [], [], [], [], []
    emis = {}
    vus = [set() for _ in range(nombre)]
    bilan = dict(mode=mode, encadree=encadree, rovers=nombre, sources=20, secondes=duree, attendus=nombre * limite,
                 refus=0, coupures=0, melanges=0, invalides=0, doubles=0, desordre=0, octets_avant_signature=0)
    service = None
    export = None
    instants = []
    fin = False
    borne = None

    async def lire(i, flux):
        source = i % 20 + 1
        dernier = 0
        try:
            # Une entrée en cours de diffusion peut commencer par la fin d'une unité de
            # chauffe. S'aligner une seule fois, sans jamais rechercher de nouvelle
            # signature à la suite d'une corruption de la fenêtre mesurée.
            signature = SIGNATURE if encadree else b''
            debut_bloc = signature + b'SIM1'
            prefixe = await flux.readuntil(debut_bloc)
            avant = len(prefixe) - len(debut_bloc)
            bilan['octets_avant_signature'] += avant
            if avant > 252 or (direct and avant):
                bilan['invalides'] += 1
            while not fin:
                bloc = debut_bloc + await flux.readexactly(250 - len(debut_bloc))
                debut_bloc = b''
                instant = HORLOGE()
                if borne is not None and instant > borne:
                    return
                marque, numero_source, seq, _ = ENTETE.unpack_from(bloc, len(signature))
                if marque != b'SIM1' or seq > limite or bloc != trame(numero_source, seq, encadree):
                    bilan['invalides'] += 1
                elif numero_source != source:
                    bilan['melanges'] += 1
                elif not seq:
                    continue
                elif seq in vus[i]:
                    bilan['doubles'] += 1
                elif (source, seq) not in emis:
                    bilan['invalides'] += 1
                else:
                    if seq < dernier:
                        bilan['desordre'] += 1
                    dernier = max(dernier, seq)
                    vus[i].add(seq)
                    delais.append(instant - emis[source, seq])
                    if journal_test:
                        instants.append(instant)
        except (asyncio.IncompleteReadError, ConnectionError):
            if not fin:
                bilan['coupures'] += 1

    async def connecter(i):
        try:
            async with asyncio.timeout(4):
                if direct:
                    a, b = socket.socketpair()
                    _, src = await asyncio.open_connection(sock=a)
                    sources.append((i % 20 + 1, src))
                    flux, lecteur = await asyncio.open_connection(sock=b)
                else:
                    flux, lecteur = await asyncio.open_connection(ADRESSE, port)
                    lecteur.write(f'GET /TEST{i % 20 + 1:02} HTTP/1.0\r\nUser-Agent: NTRIP essai\r\n\r\n'.encode())
                    await lecteur.drain()
                    ligne = await flux.readline()
                    if not ligne.startswith((b'ICY 200', b'HTTP/1.1 200', b'HTTP/1.0 200')):
                        lecteur.close()
                        bilan['refus'] += 1
                        return
                    if ligne.startswith(b'HTTP/'):
                        while (await flux.readline()).strip():
                            pass
                lecteurs.append(lecteur)
                taches.append(asyncio.create_task(lire(i, flux)))
        except (OSError, TimeoutError):
            bilan['refus'] += 1

    async def ecrire(seq, cible):
        await attendre(cible)
        for k, src in sources:
            src.write(trame(k, seq, encadree))
            instant = HORLOGE()
            if seq:
                # Pour le banc direct, retenir l'instant du premier envoi de la même unité.
                emis.setdefault((k, seq), instant)
                retards.append(instant - cible)
        for _, src in sources:
            await src.drain()

    try:
        if not direct:
            with socket.socket() as sonde:
                sonde.bind((ADRESSE, 0))
                port = sonde.getsockname()[1]
            bilan['brut_declare'] = not (encadree or temoin)
            mdp = config(d, port, brut=bilan['brut_declare'])
            bilan['binaire_sha256'] = hashlib.sha256(chemin.read_bytes()).hexdigest()
            with (d / 'sortie').open('wb') as journal:
                service = subprocess.Popen([str(chemin), '-c', 'essai.yaml'], cwd=d, stdout=journal,
                                           stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL)
            for i in range(1, 21):
                for _ in range(100):
                    if service.poll() is not None:
                        raise RuntimeError('Le processus lancé est arrêté.')
                    try:
                        flux, src = await asyncio.open_connection(ADRESSE, port)
                        break
                    except ConnectionRefusedError:
                        await asyncio.sleep(.03)
                else:
                    raise RuntimeError('Démarrage impossible')
                sources.append((i, src))
                src.write(f'SOURCE {mdp} /TEST{i:02}\r\nSource-Agent: NTRIP essai\r\n\r\n'.encode())
                await src.drain()
                if b'200' not in await asyncio.wait_for(flux.readline(), 3):
                    raise RuntimeError('Source refusée')
            await ecrire(0, HORLOGE())
        debut = HORLOGE()
        connexions = []
        for i in range(nombre):
            await attendre(debut + i * 10_000_000)
            connexions.append(asyncio.create_task(connecter(i)))
            if not direct and i % 25 == 0:
                await ecrire(0, HORLOGE())
        await asyncio.gather(*connexions)
        debut = HORLOGE()
        for i in range(chauffe * 4):
            await ecrire(0, debut + i * PAS)
        debut += chauffe * 1_000_000_000
        await attendre(debut)
        cpu = time.process_time()
        borne = debut + (duree + vidange) * 1_000_000_000
        for seq in range(1, limite + 1):
            if journal_test and seq == 41:
                await attendre(debut + 10_000_000_000)
                test = Path(__file__).resolve().parents[1] / 'c/rtkc-hub/tests/essai_export_journal.py'
                with (d / 'incident').open('wb') as sortie:
                    export = subprocess.Popen([sys.executable, '-IBu', str(test), '--c', str(journal_test),
                                               '--panne-60s'], stdin=subprocess.DEVNULL, stdout=sortie)
            await ecrire(seq, debut + (seq - 1) * PAS)
        await attendre(debut + duree * 1_000_000_000)
        cpu = (time.process_time() - cpu) / duree
        await attendre(borne)
        fin = True
        bilan.update(recus=len(delais), pertes=bilan['attendus'] - len(delais),
                     muets=sum(not v for v in vus), retard_p99_ns=quantile(retards, .99),
                     delai_p99_ns=quantile(delais, .99), cpu_generateur_pct=round(cpu * 100, 3))
        if not direct and service.poll() is not None:
            raise RuntimeError('Arrêt prématuré')
        if journal_test:
            if export.poll() != 0:
                raise RuntimeError("Échec du scénario du journal ou dépassement du temps prévu")
            info = json.loads((d / 'incident').read_text('utf8').splitlines()[0])
            t = info['debut_panne_ns']
            if t < debut or t + 60_000_000_000 > debut + duree * 1_000_000_000:
                raise RuntimeError("Panne hors fenêtre")
            pendant = [delai for ts, delai in zip(instants, delais) if t <= ts < t + 60_000_000_000]
            bilan.update(panne_s=info['duree_s'], journal_maximum=info['maximum'],
                         recus_panne=len(pendant), delai_p99_panne_ns=quantile(pendant, .99))
        return bilan
    finally:
        fin = True
        if export and export.poll() is None:
            export.kill()
            export.wait()
        for t in taches:
            t.cancel()
        await asyncio.gather(*taches, return_exceptions=True)
        for x in lecteurs + [src for _, src in sources]:
            x.close()
        if service and service.poll() is None:
            service.terminate()
            try:
                service.wait(timeout=5)
            except subprocess.TimeoutExpired:
                service.kill()
                service.wait()


if __name__ == '__main__':
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--caster', type=Path, required=True)
    ap.add_argument('--encadree', action='store_true', help='unités de transport encadrées avec CRC24Q')
    ap.add_argument('--palier', action='store_true', help='qualifier le générateur puis essayer 200 rovers')
    ap.add_argument('--incident-journal', type=Path, help='chemin de mh-export-journal pour le scénario de panne')
    ap.add_argument('--motif-sans-d3', action='store_true', help='isoler le rôle du préambule dans le motif brut')
    ap.add_argument('--temoin-decoupage', action='store_true',
                    help='rejouer le motif brut sans déclaration, en conservant le verdict de livraison')
    opt = ap.parse_args()
    if opt.temoin_decoupage and (opt.encadree or opt.palier or opt.incident_journal):
        ap.error("Le témoin sans déclaration est réservé à l’essai court du motif brut")
    if opt.motif_sans_d3:
        if opt.encadree or opt.palier or opt.incident_journal:
            ap.error("Le motif de contrôle concerne uniquement l’essai court brut")
        CORPS = CORPS.replace(bytes([211]), bytes([210]))
    if opt.incident_journal and (not opt.encadree or opt.palier):
        ap.error("Choisir --encadree et --incident-journal sans --palier")
    for etape in (['court', 'direct', 'incident'] if opt.incident_journal else ['court', 'direct', 'palier'] if opt.palier else ['court']):
        with tempfile.TemporaryDirectory() as temporaire:
            resultat = asyncio.run(essai(Path(temporaire), opt.caster.resolve(), etape, opt.encadree,
                                         opt.incident_journal.resolve() if etape == 'incident' else None,
                                         temoin=opt.temoin_decoupage or opt.motif_sans_d3))
        if opt.motif_sans_d3:
            resultat['motif_sans_d3'] = True
        print(json.dumps(resultat, sort_keys=True), flush=True)
        if any(resultat[k] for k in ('refus', 'coupures', 'melanges', 'pertes', 'doubles', 'invalides', 'muets', 'desordre')):
            sys.exit(1)
        if etape != 'court' and (resultat['retard_p99_ns'] >= 5_000_000 or resultat['cpu_generateur_pct'] >= 70):
            sys.exit('Palier non qualifié')
