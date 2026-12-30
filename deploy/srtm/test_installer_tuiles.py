#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Essai de deploy/srtm/installer-tuiles.py, sans réseau extérieur : un petit serveur HTTP sur
127.0.0.1 sert des tuiles SYNTHÉTIQUES (aléatoires ou constantes) avec des empreintes ETag justes ou
fausses, à la façon d'S3. On vérifie : tuile SRTM3 installée (ETag MD5 simple), tuile SRTM1 installée
(ETag en plusieurs parties de 8 Mio), ETag faux, absent ou au mauvais nombre de parties refusé, gzip
corrompu refusé, mauvaise taille refusée, 404 signalée ; jamais de fichier écrit ni de fichier
temporaire laissé pour une tuile refusée ; tuile déjà en place sautée, --forcer ; --max, chemin
relatif, zone fausse refusés avant tout téléchargement ; crédits écrits dans SOURCES.txt.

  python3 -I deploy/srtm/test_installer_tuiles.py
"""
import contextlib
import gzip
import hashlib
import http.server
import importlib.util
import io
import os
import random
import shutil
import struct
import sys
import tempfile
import threading
from pathlib import Path

ICI = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location('installer', ICI / 'installer-tuiles.py')
inst = importlib.util.module_from_spec(spec)
spec.loader.exec_module(inst)
# Le résultat ne dépend pas de la place qui reste sur la machine (réserve : deploy/test_reserve_disque.py).
inst.reserve_disque.reserve = lambda total: 0

ECHECS = []
N1, N3 = 3601, 1201


def verifier(cond, quoi, detail=''):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi + (f' : {detail}' if detail and not cond else ''))
    if not cond:
        ECHECS.append(quoi)


def etag_simple(b):
    return '"' + hashlib.md5(b).hexdigest() + '"'


def etag_parties(b, morceau=8 * 1024 * 1024, faux_n=None):
    ds = [hashlib.md5(b[i:i + morceau]).digest() for i in range(0, len(b), morceau)]
    return '"' + hashlib.md5(b''.join(ds)).hexdigest() + f'-{faux_n or len(ds)}"'


# Chemin → (corps, ETag ou None). Tout est synthétique.
FICHIERS = {}


class Serveur(http.server.BaseHTTPRequestHandler):
    def do_GET(self):  # noqa: N802
        if self.path not in FICHIERS:
            self.send_error(404)
            return
        corps, etag = FICHIERS[self.path]
        self.send_response(200)
        if etag:
            self.send_header('ETag', etag)
        self.send_header('Content-Length', str(len(corps)))
        self.end_headers()
        self.wfile.write(corps)

    def log_message(self, *a):
        pass


def servir(nom, brut, etag='simple', corrompre=False):
    gz = gzip.compress(brut, mtime=0)
    if corrompre:  # CRC32 de fin faux, ETag calculé sur le fichier corrompu
        gz = gz[:-8] + bytes([gz[-8] ^ 0xff]) + gz[-7:]
    e = {'simple': etag_simple(gz), 'parties': etag_parties(gz), 'faux': '"' + '0' * 32 + '"',
         'parties_n': etag_parties(gz, faux_n=7), None: None}[etag]
    FICHIERS[f'/skadi/{nom[:3]}/{nom}.hgt.gz'] = (gz, e)
    return brut


def lancer(*args):
    out, err = io.StringIO(), io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        try:
            rc = inst.main(list(args))
        except SystemExit as e:
            rc = e.code
    return rc, out.getvalue() + err.getvalue()


def main():
    rnd = random.Random(2026)
    # Zone : tuiles de N10E020 à N12E021 (6 tuiles).
    srtm3 = servir('N10E020', b''.join(struct.pack('>h', rnd.randint(-100, 3000)) for _ in range(N3 * N3)))
    servir('N10E021', struct.pack('>h', 5) * (N3 * N3), etag='faux')
    # SRTM1 aléatoire : plus de 8 Mio une fois compressée → ETag en plusieurs parties.
    srtm1 = servir('N11E020', rnd.randbytes(2 * N1 * N1), etag='parties')
    servir('N11E021', struct.pack('>h', 7) * (N3 * N3), corrompre=True)
    servir('N12E020', b'\0' * 1000)
    # N12E021 : absente (404).
    verifier(len(FICHIERS['/skadi/N11/N11E020.hgt.gz'][0]) > 8 * 1024 * 1024
             and FICHIERS['/skadi/N11/N11E020.hgt.gz'][1].endswith('-4"'),
             'tuile SRTM1 synthétique servie en plusieurs parties (ETag « -4 »)')

    srv = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Serveur)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    source = f'http://127.0.0.1:{srv.server_address[1]}/skadi'
    racine = Path(tempfile.mkdtemp(prefix='essai-srtm-installer-'))
    d = racine / 'srtm'
    try:
        print('== zone et arguments')
        verifier(len(inst.tuiles_zone(42, 51, -5, 9)) == 126, 'France métropolitaine : 126 tuiles')
        verifier(sorted(inst.tuiles_zone(-0.5, 0.5, -0.5, 0.5)) == [(-1, -1), (-1, 0), (0, -1), (0, 0)],
                 'zone à cheval sur l’équateur et Greenwich : 4 tuiles')
        verifier(inst.tuiles_zone(10, 11, 20, 21) == [(10, 20)], 'bords nord et est entiers exclus')
        verifier(inst.nom_tuile(-1, -1) == 'S01W001' and inst.nom_tuile(45, 6) == 'N45E006', 'noms des tuiles')
        rc, txt = lancer('--dossier', str(d), '--zone', '10', '13', '20', '22', '--max', '5', '--source', source)
        verifier(rc == 2 and 'plus que --max' in txt and not d.exists(), '--max dépassé : refusé, rien de fait', txt)
        rc, txt = lancer('--dossier', 'srtm', '--zone', '10', '11', '20', '21', '--source', source)
        verifier(rc == 2 and 'chemin absolu' in txt, 'dossier relatif refusé', txt)
        rc, txt = lancer('--dossier', str(d), '--zone', '11', '10', '20', '21', '--source', source)
        verifier(rc == 2 and 'zone' in txt, 'zone à l’envers refusée', txt)
        rc, txt = lancer('--dossier', str(d), '--zone', '10', '11', '20', '21', '--source', 'http://exemple.invalid/x')
        verifier(rc == 2 and 'https' in txt, 'source non https refusée', txt)

        print('== téléchargement')
        rc, txt = lancer('--dossier', str(d), '--zone', '10', '13', '20', '22', '--source', source)
        print(txt.rstrip())
        verifier(rc == 1, 'code 1 : des tuiles manquent')
        verifier((d / 'N10E020.hgt').read_bytes() == srtm3 and 'N10E020 : installée (SRTM3' in txt,
                 'SRTM3, ETag simple : installée à l’identique')
        verifier((d / 'N11E020.hgt').read_bytes() == srtm1 and 'N11E020 : installée (SRTM1' in txt,
                 'SRTM1, ETag en plusieurs parties : installée à l’identique')
        verifier(not (d / 'N10E021.hgt').exists() and 'N10E021 : ÉCHEC, empreinte ETag' in txt, 'ETag faux : refusée')
        verifier(not (d / 'N11E021.hgt').exists() and 'N11E021 : ÉCHEC, gzip invalide' in txt,
                 'gzip corrompu (CRC32) : refusée')
        verifier(not (d / 'N12E020.hgt').exists() and 'N12E020 : ÉCHEC, taille 1000' in txt, 'mauvaise taille : refusée')
        verifier(not (d / 'N12E021.hgt').exists() and 'N12E021 : ÉCHEC, réponse 404' in txt, '404 : signalée')
        verifier('2 tuile(s) en place sur 6 ; 4 échec(s)' in txt, 'bilan : 2 sur 6')
        verifier(sorted(p.name for p in d.iterdir()) == ['N10E020.hgt', 'N11E020.hgt', 'SOURCES.txt'],
                 'aucun fichier temporaire laissé', repr(sorted(p.name for p in d.iterdir())))
        cr = (d / 'SOURCES.txt').read_text(encoding='utf-8')
        verifier('U.S. Geological Survey' in cr and 'Copernicus' in cr and 'EGM96' in cr, 'crédits écrits')
        verifier(oct((d / 'N10E020.hgt').stat().st_mode & 0o777) == '0o644', 'tuile lisible par le hub (0644)')

        print('== déjà en place, ETag absent ou mal compté, --forcer')
        FICHIERS['/skadi/N10/N10E020.hgt.gz'] = (FICHIERS['/skadi/N10/N10E020.hgt.gz'][0], None)
        rc, txt = lancer('--dossier', str(d), '--zone', '10', '11', '20', '21', '--source', source)
        verifier(rc == 0 and 'N10E020 : déjà en place' in txt, 'tuile en place : sautée, sans téléchargement')
        rc, txt = lancer('--dossier', str(d), '--zone', '10', '11', '20', '21', '--source', source, '--forcer')
        verifier(rc == 1 and 'empreinte ETag absente' in txt and (d / 'N10E020.hgt').read_bytes() == srtm3,
                 '--forcer, ETag absent : refusée, l’ancienne tuile reste intacte', txt)
        servir('N11E020', srtm1, etag='parties_n')
        rc, txt = lancer('--dossier', str(d), '--zone', '11', '12', '20', '21', '--source', source, '--forcer')
        verifier(rc == 1 and 'empreinte ETag' in txt, 'ETag au mauvais nombre de parties : refusée', txt)
        servir('N10E020', bytes(2 * N3 * N3))
        rc, txt = lancer('--dossier', str(d), '--zone', '10', '11', '20', '21', '--source', source, '--forcer')
        verifier(rc == 0 and (d / 'N10E020.hgt').read_bytes() == bytes(2 * N3 * N3),
                 '--forcer : tuile remplacée (renommage atomique)')
        verifier(not [p for p in d.iterdir() if p.name.startswith('.')], 'toujours aucun fichier temporaire')

        print('== fonctions')
        verifier(not inst.etag_ok('', 'a', []), 'ETag vide refusé')
        verifier(not inst.etag_ok('"abc-x"', 'a', [b'']), 'ETag « -x » refusé')
    finally:
        srv.shutdown()
        shutil.rmtree(racine, ignore_errors=True)
    print(f'test_installer_tuiles : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
