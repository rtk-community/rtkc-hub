#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""GET /vigie/{*name} (propre au hub C) : revalidation (ETag, 304) et compression gzip, de bout en bout.

Le hub C (assainisseurs) démarre sur une base vide jetable, sur 127.0.0.1. Pour une feuille de
style, un script, une page et une police :
  1. sans Accept-Encoding : le fichier tel quel, une étiquette ETag, pas de Content-Encoding ;
  2. avec « gzip » : la version compressée (décompressée = le fichier), Content-Encoding: gzip, son
     étiquette à elle, Vary: Accept-Encoding ; « gzip;q=0 » : le fichier tel quel ;
  3. If-None-Match avec la bonne étiquette : 304 sans corps (même étiquette, même Cache-Control,
     politique de sécurité sur les pages) ; mauvaise étiquette, ou celle de l'autre version : 200 ;
  4. HEAD : mêmes en-têtes, pas de corps ; nom inconnu : 404 inchangé.

Lancé par « make essai-vigie-cache » sous tools/base_jetable.sh. Rien ne sort de la machine.
"""
import argparse
import gzip
import os
import shutil
import socket
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402

ICI = Path(__file__).resolve().parent.parent
ADMIN = 'MotDePasseAdminFactice-0001'
DB = 'essai_vigie_cache'
ECHECS = []


def verifier(cond, quoi):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi, flush=True)
    if not cond:
        ECHECS.append(quoi)


def http(port, chemin, entetes=None, methode='GET'):
    tete = f'{methode} {chemin} HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n'
    for k, v in (entetes or {}).items():
        tete += f'{k}: {v}\r\n'
    with socket.create_connection(('127.0.0.1', port), timeout=30) as s:
        s.sendall(tete.encode() + b'\r\n')
        recu = b''
        while True:
            c = s.recv(65536)
            if not c:
                break
            recu += c
    tete, _, corps = recu.partition(b'\r\n\r\n')
    lignes = tete.decode('latin-1').split('\r\n')
    statut = int(lignes[0].split()[1])
    h = {}
    for ligne in lignes[1:]:
        k, _, v = ligne.partition(':')
        h[k.strip().lower()] = v.strip()
    return statut, h, corps


def jouer(args, base_url, racine):
    socle.psql(base_url, 'postgres', f'CREATE DATABASE {DB}')
    h = socle.Hub(Path(args.c).resolve(), base_url, DB, racine / 'hub', {'ADMIN_PASSWORD': ADMIN})
    try:
        verifier(h.attendre(), 'le hub démarre')
        fichiers = [('hub.css', ICI / 'vigie' / 'hub.css', False), ('coquille.js', ICI / 'vigie' / 'coquille.js', False),
                    ('accueil.html', ICI / 'vigie' / 'accueil.html', True),
                    ('polices/IBMPlexMono-Regular.ttf', ICI / '../../c_port/vigie/polices/IBMPlexMono-Regular.ttf', False)]
        for nom, chemin, page in fichiers:
            brut = chemin.read_bytes()
            ch = '/vigie/' + nom
            st, e, corps = http(h.port, ch)
            et = e.get('etag', '')
            verifier(st == 200 and corps == brut and 'content-encoding' not in e,
                     f'{nom} : fichier tel quel sans Accept-Encoding ({st}, {len(corps)} o)')
            verifier(et.startswith('"') and et.endswith('"') and len(et) == 26, f'{nom} : étiquette {et}')
            verifier(e.get('vary', '').lower() == 'accept-encoding', f'{nom} : Vary: Accept-Encoding')
            cc = e.get('cache-control')
            st, g, corps = http(h.port, ch, {'Accept-Encoding': 'gzip, deflate, br, zstd'})
            etg = g.get('etag', '')
            verifier(st == 200 and g.get('content-encoding') == 'gzip' and gzip.decompress(corps) == brut
                     and len(corps) < len(brut) and int(g.get('content-length', -1)) == len(corps),
                     f'{nom} : version gzip ({len(corps)} o au lieu de {len(brut)})')
            verifier(etg == et[:-1] + '-gz"' and g.get('cache-control') == cc and g.get('vary', '').lower() == 'accept-encoding',
                     f'{nom} : étiquette de la version gzip {etg}, même Cache-Control')
            st, _, corps = http(h.port, ch, {'Accept-Encoding': 'gzip;q=0, br'})
            verifier(st == 200 and corps == brut, f'{nom} : « gzip;q=0 » → fichier tel quel')
            for ae, bonne in ((None, et), ('gzip', etg)):
                ent = {'If-None-Match': bonne}
                if ae:
                    ent['Accept-Encoding'] = ae
                st, r, corps = http(h.port, ch, ent)
                verifier(st == 304 and corps == b'' and r.get('etag') == bonne and r.get('cache-control') == cc
                         and (not page or 'content-security-policy' in r or 'content-security-policy-report-only' in r),
                         f'{nom} : If-None-Match {bonne} ({ae or "identité"}) → 304 sans corps ({st})')
                st, _, corps = http(h.port, ch, {**ent, 'If-None-Match': f'"x", W/{bonne}'})
                verifier(st == 304 and corps == b'', f'{nom} : liste avec W/ → 304')
            st, _, corps = http(h.port, ch, {'If-None-Match': etg})
            verifier(st == 200 and corps == brut, f'{nom} : étiquette de la version gzip sans gzip → 200')
            st, _, corps = http(h.port, ch, {'If-None-Match': '"autre"', 'Accept-Encoding': 'gzip'})
            verifier(st == 200 and len(corps) > 0, f'{nom} : mauvaise étiquette → 200')
            st, r, corps = http(h.port, ch, {'Accept-Encoding': 'gzip'}, 'HEAD')
            verifier(st == 200 and corps == b'' and r.get('content-encoding') == 'gzip' and r.get('etag') == etg,
                     f'{nom} : HEAD → mêmes en-têtes, pas de corps')
        st, _, corps = http(h.port, '/vigie/inconnu.css', {'Accept-Encoding': 'gzip', 'If-None-Match': '*'})
        verifier(st == 404 and corps == b'', 'nom inconnu : 404 sans corps')
    finally:
        code = h.arreter()
    verifier(code == 0, f'arrêt propre du hub (code {code})')
    socle.ECHECS.clear()
    socle.sans_rapport_assainisseur(h.texte(), 'journal du hub')
    ECHECS.extend(socle.ECHECS)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, help='mh-backoffice-san')
    args = ap.parse_args()
    racine = Path(tempfile.mkdtemp(prefix='essai-vigie-cache-'))
    try:
        jouer(args, os.environ['MH_PUB_DB_URL'], racine)
    finally:
        if not ECHECS:
            shutil.rmtree(racine, ignore_errors=True)
    if ECHECS:
        print(f'{len(ECHECS)} échec(s) ; journaux dans {racine}')
        sys.exit(1)
    print('essai_vigie_cache : tout est bon')


if __name__ == '__main__':
    main()
