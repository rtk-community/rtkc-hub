#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Essai de sécurité P-03 (docs/securite/audit-hub-c-2026-12.md) : passerelle WebSocket des
rovers et rover qui ne lit plus.

Un faux caster NTRIP local (boucle locale) envoie des trames RTCM 3 valides aussi vite qu'il peut.
N rovers sans compte (ticket public) ouvrent la passerelle `GET /api/v1/rover/ntrip/{montage}`,
puis ne lisent plus rien. Le hub Rust attend que chaque trame parte (`ws.send(…).await`) : il cesse
de lire le caster, et le caster est freiné par TCP. Avant la correction, le hub C lisait le caster
sans fin et gardait tout pour le rover : sa mémoire grossissait sans limite.

Mesures, pour chaque hub : octets que le faux caster a pu envoyer pendant 6 s (au plus 16 Mio par
session : les tampons des sockets et le plafond du hub), mémoire du hub (même seuil, hors
assainisseurs). Vérifie aussi qu'un rover qui lit reçoit bien des trames RTCM entières.

  essai_passerelle_ws.py [--c build/mh-backoffice] [--rust ../../target/debug/backoffice] [-n 10]

Code de sortie : 0 si tout passe, 1 sinon.
"""
import argparse
import shutil
import sys
import time
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI.parent / 'banc'))
sys.path.insert(0, str(ICI))
import banc  # noqa: E402
from passerelle_ws import MIO, FauxCaster, ouvrir, trames_lues  # noqa: E402

SEUIL_SESSION = 16 * MIO
DUREE = 6
echecs = []
passes = 0


def verifier(nom, ok, detail):
    global passes
    print(f"  {'ok   ' if ok else 'ÉCHEC'} {nom} : {detail}")
    if ok:
        passes += 1
    else:
        echecs.append(nom)


def rss_mio(pid):
    for ligne in Path(f'/proc/{pid}/status').read_text().splitlines():
        if ligne.startswith('VmRSS'):
            return int(ligne.split()[1]) / 1024
    return 0.0


def essai(nom, binaire, n, juger_memoire):
    st = banc.etat()
    racine = banc.BANC_DIR / f'essai-passerelle-ws-{nom}'
    if racine.exists():
        shutil.rmtree(racine)
    racine.mkdir(parents=True)
    db = f'essai_pws_{nom}'
    banc.psql(st, 'postgres', f'DROP DATABASE IF EXISTS {db} WITH (FORCE)')
    banc.psql(st, 'postgres', f'CREATE DATABASE {db} TEMPLATE modele OWNER hub')
    caster = FauxCaster()
    port = banc.port_libre()
    hub = banc.Hub(nom, Path(binaire).resolve(), banc.env_hub(st, db, port, racine), port, racine,
                   extra_env={'CASTER_HOST': '127.0.0.1', 'CASTER_PORT': str(caster.port)})
    rovers = []
    try:
        hub.attendre()
        pid = hub.p.pid
        print(f'hub {nom} ({binaire}), {n} rovers qui ne lisent pas')
        s, rep = ouvrir(port, True)
        ok101 = rep.startswith(b'HTTP/1.1 101')
        tete, _, reste = rep.partition(b'\r\n\r\n')
        nb, entieres = trames_lues(s, reste, 2) if ok101 else (0, 0)
        s.close()
        ligne = tete.split(b'\r\n')[0].decode(errors='replace')
        verifier(f'{nom} : rover qui lit', ok101 and nb > 10 and entieres == nb,
                 f'{ligne}, {nb} trames, {entieres} RTCM entières')
        time.sleep(0.5)
        avant = rss_mio(pid)
        deja = len(caster.envoye)
        for _ in range(n):
            s, rep = ouvrir(port, False)
            rovers.append(s)
        time.sleep(DUREE)
        apres = rss_mio(pid)
        envois = caster.envoye[deja:]
        pire = max(envois) if envois else 0
        verifier(f'{nom} : caster freiné ({len(envois)} sessions)', len(envois) == n and pire < SEUIL_SESSION,
                 f'au plus {pire / MIO:.1f} Mio envoyés par le caster à une session en {DUREE} s, '
                 f'{sum(envois) / MIO:.0f} Mio en tout')
        if juger_memoire:
            delta = apres - avant
            verifier(f'{nom} : mémoire du hub', delta < n * SEUIL_SESSION / MIO,
                     f'{delta:+.1f} Mio (seuil {n * SEUIL_SESSION // MIO} Mio), mémoire totale {apres:.0f} Mio')
        else:
            print(f'  (mémoire non jugée sous assainisseurs : {apres - avant:+.1f} Mio)')
        for s in rovers:
            s.close()
        rovers = []
        time.sleep(1)
        s, rep = ouvrir(port, True)
        tete, _, reste = rep.partition(b'\r\n\r\n')
        nb, entieres = trames_lues(s, reste, 2) if rep.startswith(b'HTTP/1.1 101') else (0, 0)
        s.close()
        verifier(f'{nom} : passerelle utilisable ensuite', nb > 10 and entieres == nb, f'{nb} trames')
    finally:
        for s in rovers:
            s.close()
        caster.arreter()
        rc = hub.arreter()
        journal = (racine / f'{nom}.log').read_text(errors='replace') if (racine / f'{nom}.log').exists() else ''
        propre = rc == 0 and 'ERROR: AddressSanitizer' not in journal and 'runtime error' not in journal
        verifier(f'{nom} : arrêt propre', propre, f'code {rc}, journal sans rapport d\'assainisseur')
        banc.psql(st, 'postgres', f'DROP DATABASE IF EXISTS {db} WITH (FORCE)')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', default=str(ICI.parent / 'build' / 'mh-backoffice'))
    ap.add_argument('--rust')
    ap.add_argument('-n', type=int, default=10)
    args = ap.parse_args()
    if args.rust:
        essai('rust', args.rust, args.n, True)
    essai('c', args.c, args.n, not Path(args.c).name.endswith('-san'))
    print(f'essai_passerelle_ws : {passes} vérifications passées, {len(echecs)} échec(s)'
          + (' : ' + ', '.join(echecs) if echecs else ''))
    sys.exit(1 if echecs else 0)


if __name__ == '__main__':
    main()
