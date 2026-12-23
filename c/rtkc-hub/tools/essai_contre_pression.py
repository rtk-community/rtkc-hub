#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Essai de sécurité P-02 (docs/securite/audit-hub-c-2026-12.md) : réponses gardées par un client
qui ne lit pas.

Lance un hub seul sur une copie de la base modèle du banc (boucle locale), puis ouvre N connexions
sans compte qui demandent la même ressource statique et ne lisent jamais la réponse.
Le Hub C redirige l'accueil vers Vigie. On vérifie cette redirection, puis on demande le fichier
ECharts servi par mh_resp_static. Le Hub Rust continue de servir sa page d'origine.
L'essai vérifie la mémoire, le contenu avant et après la charge, HEAD et TLS.

  essai_contre_pression.py [--c build/mh-backoffice] [--rust ../../target/debug/backoffice] [-n 300]

Avec --rust, le même essai est joué sur le hub Rust, pour comparer (sa mémoire est affichée, et
jugée avec le même seuil). Avec un programme compilé sous assainisseurs (nom en « -san »), la
mémoire n'est pas jugée (ASan garde ce qui est libéré) : seules les réponses le sont.

Code de sortie : 0 si tout passe, 1 sinon.
"""
import argparse
import shutil
import socket
import ssl
import sys
import time
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI.parent / 'banc'))
sys.path.insert(1, str(ICI))
import banc  # noqa: E402
import donnees_hub  # noqa: E402

MIO = 1024 * 1024
# Taille de la page historique avant la redirection vers Vigie. Environ 54 Mio pour 300 clients.
TAILLE_HISTORIQUE = 756_996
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


def requete(port, methode, chemin, tls=False):
    """Réponse entière (tête, corps) à `methode chemin`, connexion fermée ensuite. En TLS, le
    certificat (AC du hub, créée au démarrage) n'est pas vérifié : seule la page compte ici."""
    s = socket.create_connection(('127.0.0.1', port), timeout=10)
    if tls:
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
        ctx.check_hostname = False
        ctx.verify_mode = ssl.CERT_NONE
        s = ctx.wrap_socket(s)
    s.sendall(f'{methode} {chemin} HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n'.encode())
    rep = b''
    while True:
        x = s.recv(1 << 16)
        if not x:
            break
        rep += x
    s.close()
    tete, _, corps = rep.partition(b'\r\n\r\n')
    return tete, corps


def longueur(tete):
    for ligne in tete.split(b'\r\n')[1:]:
        if ligne.lower().startswith(b'content-length:'):
            return int(ligne.split(b':')[1])
    return -1


def essai(nom, binaire, n, juger_memoire):
    st = banc.etat()
    racine = banc.BANC_DIR / f'essai-contre-pression-{nom}'
    if racine.exists():
        shutil.rmtree(racine)
    racine.mkdir(parents=True)
    db = f'essai_cp_{nom}'
    banc.psql(st, 'postgres', f'DROP DATABASE IF EXISTS {db} WITH (FORCE)')
    banc.psql(st, 'postgres', f'CREATE DATABASE {db} TEMPLATE modele OWNER hub')
    port = banc.port_libre()
    port_tls = banc.port_libre()
    hub = banc.Hub(nom, Path(binaire).resolve(), banc.env_hub(st, db, port, racine), port, racine,
                   extra_env={'HUB_TLS_BIND': f'127.0.0.1:{port_tls}'})
    socks = []
    try:
        hub.attendre()
        pid = hub.p.pid
        print(f'hub {nom} ({binaire}), {n} connexions qui ne lisent pas')
        chemin = '/'
        if nom == 'c':
            for methode in ('GET', 'HEAD'):
                entete, corps = requete(port, methode, '/')
                lignes = entete.lower().split(b'\r\n')
                verifier(f'{nom} : {methode} / mène à Vigie sans cache',
                         entete.startswith(b'HTTP/1.1 302 ') and not corps
                         and b'location: /vigie/accueil.html' in lignes
                         and b'cache-control: no-store' in lignes, repr(lignes[0]))
            chemin = '/vendor/echarts/echarts.min.js'
        tete, page = requete(port, 'GET', chemin)
        if nom == 'c':
            attendu = donnees_hub.statique() / chemin.lstrip('/')
            verifier(f'{nom} : contenu livré identique au dépôt', page == attendu.read_bytes(), chemin)
        taille = len(page)
        verifier(f'{nom} : GET {chemin}', tete.startswith(b'HTTP/1.1 200') and taille == longueur(tete)
                 and taille > 100 * 1024, f'{taille} octets, content-length {longueur(tete)}')
        time.sleep(0.5)
        avant = rss_mio(pid)
        for _ in range(n):
            s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
            # Petite fenêtre de réception : la page reste chez le hub, pas dans le noyau du client.
            s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4096)
            s.settimeout(10)
            s.connect(('127.0.0.1', port))
            s.sendall(f'GET {chemin} HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n'.encode())
            socks.append(s)
        time.sleep(3)
        apres = rss_mio(pid)
        delta = apres - avant
        # Une copie par connexion ferait au moins n × taille ; on exige moins du quart.
        # Garder le plafond de la page historique même si la ressource est plus volumineuse.
        seuil = n * min(taille, TAILLE_HISTORIQUE) / MIO / 4
        if juger_memoire:
            verifier(f'{nom} : hausse mémoire pour {n} lecteurs bloqués sur {chemin} sous {seuil:.2f} Mio', delta < seuil,
                     f'{delta:+.1f} Mio (seuil {seuil:.0f} Mio ; une copie par connexion : '
                     f'{n * taille / MIO:.0f} Mio), mémoire totale {apres:.0f} Mio')
        else:
            print(f'  (mémoire non jugée sous assainisseurs : {delta:+.1f} Mio)')
        for s in socks:
            s.close()
        socks = []
        time.sleep(1)
        tete2, page2 = requete(port, 'GET', chemin)
        verifier(f'{nom} : page identique après', tete2.startswith(b'HTTP/1.1 200') and page2 == page, f'{len(page2)} octets')
        tete3, corps3 = requete(port, 'HEAD', chemin)
        verifier(f'{nom} : HEAD', tete3.startswith(b'HTTP/1.1 200') and longueur(tete3) == taille and not corps3,
                 f'content-length {longueur(tete3)}, {len(corps3)} octets de corps')
        try:
            tete4, page4 = requete(port_tls, 'GET', chemin, tls=True)
        except OSError as e:
            tete4, page4 = repr(e).encode(), b''
        verifier(f'{nom} : page identique en TLS', tete4.startswith(b'HTTP/1.1 200') and page4 == page,
                 f'{len(page4)} octets')
    finally:
        for s in socks:
            s.close()
        rc = hub.arreter()
        journal = (racine / f'{nom}.log').read_text(errors='replace') if (racine / f'{nom}.log').exists() else ''
        propre = rc == 0 and 'ERROR: AddressSanitizer' not in journal and 'runtime error' not in journal
        verifier(f'{nom} : arrêt propre', propre, f'code {rc}, journal sans rapport d\'assainisseur')
        banc.psql(st, 'postgres', f'DROP DATABASE IF EXISTS {db} WITH (FORCE)')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', default=str(ICI.parent / 'build' / 'mh-backoffice'))
    ap.add_argument('--rust')
    ap.add_argument('-n', type=int, default=300)
    args = ap.parse_args()
    if args.rust:
        essai('rust', args.rust, args.n, True)
    essai('c', args.c, args.n, not Path(args.c).name.endswith('-san'))
    print(f'essai_contre_pression : {passes} vérifications passées, {len(echecs)} échec(s)'
          + (' : ' + ', '.join(echecs) if echecs else ''))
    sys.exit(1 if echecs else 0)


if __name__ == '__main__':
    main()
