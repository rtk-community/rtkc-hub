#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Essai de deploy/altimetrie/installer-grilles.py, sans réseau extérieur : un petit serveur HTTP sur
127.0.0.1 sert des fichiers SYNTHÉTIQUES (petits TIFF, archives .7z fabriquées ici).

On vérifie :
  - géoïdes : grille installée (taille et SHA-256 justes), SHA-256 fausse, taille fausse, 404 et
    modèle inconnu refusés sans rien écrire ; grille en place sautée ; SOURCES.txt avec licences ;
  - Copernicus : dalle installée (ETag MD5 simple, puis en plusieurs parties de 8 Mio), ETag faux,
    dimensions fausses (3600 colonnes au nord de 50°) refusées, dalle hors de la liste sautée (mer),
    dalle listée mais absente comptée en échec ; --max et zone fausse refusés ; crédit Copernicus ;
  - IGN : dossier décompressé (--depuis), archive .7z (--archive, --url, empreinte MD5 juste ou
    fausse), dalles hors Lambert-93 ou au pas inconnu écartées, archive à chemin absolu refusée
    (si la commande 7z est là) ; jamais de fichier temporaire laissé.

  python3 -I deploy/altimetrie/test_installer_grilles.py
"""
import contextlib
import hashlib
import http.server
import importlib.util
import io
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
from pathlib import Path

ICI = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location('installer', ICI / 'installer-grilles.py')
inst = importlib.util.module_from_spec(spec)
spec.loader.exec_module(inst)
# Le résultat ne dépend pas de la place qui reste sur la machine (réserve : deploy/test_reserve_disque.py).
inst.reserve_disque.reserve = lambda total: 0

ECHECS = []
FICHIERS = {}  # chemin → (corps, ETag ou None)


def verifier(cond, quoi, detail=''):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi + (f' : {detail}' if detail and not cond else ''))
    if not cond:
        ECHECS.append(quoi)


class Serveur(http.server.BaseHTTPRequestHandler):
    def do_GET(self):  # noqa: N802
        if self.path not in FICHIERS:
            self.send_error(404)
            return
        corps, etag = FICHIERS[self.path]
        self.send_response(200)
        self.send_header('Content-Length', str(len(corps)))
        if etag:
            self.send_header('ETag', etag)
        self.end_headers()
        self.wfile.write(corps)

    def log_message(self, *a):
        pass


def tiff(c, l, remplissage=0):
    """TIFF classique minimal (petit-boutiste) : largeur, hauteur, puis des octets de remplissage."""
    entrees = [(256, 4, 1, c), (257, 4, 1, l), (258, 3, 1, 32)]
    ifd = struct.pack('<H', len(entrees)) + b''.join(struct.pack('<HHII', *e) for e in entrees) + b'\0\0\0\0'
    return b'II*\0' + struct.pack('<I', 8) + ifd + bytes(remplissage)


def lancer(args):
    sortie, erreurs = io.StringIO(), io.StringIO()
    try:
        with contextlib.redirect_stdout(sortie), contextlib.redirect_stderr(erreurs):
            rc = inst.main(args)
    except SystemExit as e:
        rc = e.code if isinstance(e.code, int) else 2
        erreurs.write(str(e.code))
    return rc, sortie.getvalue() + erreurs.getvalue()


def temporaires(d):
    return [p for p in Path(d).rglob('.*') if p.name != '.']


def asc(chemin, x, y, pas=5.0, n=3):
    chemin.parent.mkdir(parents=True, exist_ok=True)
    chemin.write_text(f'ncols {n}\nnrows {n}\nxllcorner {x}\nyllcorner {y}\ncellsize {pas}\nNODATA_value -99999\n'
                      + '\n'.join(' '.join('1.5' for _ in range(n)) for _ in range(n)) + '\n')


def main():
    srv = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Serveur)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    base = f'http://127.0.0.1:{srv.server_address[1]}'
    tmp = Path(tempfile.mkdtemp(prefix='essai-grilles-'))
    try:
        print('== géoïdes')
        bon = tiff(5, 4, 100)
        faux = tiff(5, 4, 99) + b'x'
        inst.GEOIDES.clear()
        inst.GEOIDES.update({
            'a': ('grille_a.tif', 'fr_ign', len(bon), hashlib.sha256(bon).hexdigest(), 'Etalab 2.0', 'IGN – grille A'),
            'b': ('grille_b.tif', 'fr_ign', len(bon), hashlib.sha256(bon).hexdigest(), 'Etalab 2.0', 'IGN – grille B'),
            'c': ('grille_c.tif', 'us_nga', len(bon) + 1, hashlib.sha256(bon).hexdigest(), 'domaine public', 'NGA – C'),
            'd': ('grille_d.tif', 'us_nga', len(bon), hashlib.sha256(bon).hexdigest(), 'domaine public', 'NGA – D'),
        })
        FICHIERS['/proj/fr_ign/grille_a.tif'] = (bon, None)
        FICHIERS['/proj/fr_ign/grille_b.tif'] = (faux[:len(bon)], None)   # même taille, autre contenu
        FICHIERS['/proj/us_nga/grille_c.tif'] = (bon, None)               # taille annoncée fausse
        g = tmp / 'geoide'
        src = base + '/proj/{sous}/{fichier}'
        rc, out = lancer(['geoides', '--dossier', str(g), '--modeles', 'a', '--source', src])
        verifier(rc == 0 and (g / 'grille_a.tif').read_bytes() == bon, 'grille installée (taille et SHA-256)', out)
        rc, out = lancer(['geoides', '--dossier', str(g), '--modeles', 'a', '--source', src])
        verifier(rc == 0 and 'déjà en place' in out, 'grille en place sautée', out)
        rc, out = lancer(['geoides', '--dossier', str(g), '--modeles', 'b,c,d', '--source', src])
        verifier(rc == 1 and 'SHA-256 fausse' in out and 'réponse 404' in out and 'octets' in out
                 and not any((g / f).exists() for f in ('grille_b.tif', 'grille_c.tif', 'grille_d.tif')),
                 'SHA-256 fausse, taille fausse, 404 : refusés, rien d\'écrit', out)
        rc, out = lancer(['geoides', '--dossier', str(g), '--modeles', 'zz', '--source', src])
        verifier(rc != 0 and 'inconnu' in out, 'modèle inconnu refusé', out)
        rc, out = lancer(['geoides', '--dossier', 'relatif', '--modeles', 'a'])
        verifier(rc != 0, 'dossier relatif refusé')
        rc, out = lancer(['geoides', '--dossier', str(g), '--modeles', 'a', '--source', 'http://exemple.org/{fichier}'])
        verifier(rc != 0 and 'https' in out, 'source non https refusée', out)
        s = (g / 'SOURCES.txt').read_text()
        verifier('Etalab' in s and 'PROJ-data' in s, 'SOURCES.txt : origine et licences', s)
        verifier(temporaires(g) == [], 'aucun fichier temporaire laissé')

        print('== Copernicus')
        n45 = inst.nom_glo(10, 45, 6)
        n50 = inst.nom_glo(10, 50, 2)
        n51 = inst.nom_glo(10, 51, 2)
        n46 = inst.nom_glo(10, 46, 6)
        d45 = tiff(3600, 3600, 64)
        d50 = tiff(2400, 3600, 9 * 1024 * 1024)  # plus de 8 Mio : ETag en deux parties
        mauvais = tiff(3600, 3600, 32)           # 3600 colonnes au nord de 50° : faux
        parts = [hashlib.md5(d50[i:i + (8 << 20)]).digest() for i in range(0, len(d50), 8 << 20)]
        FICHIERS['/glo/tileList.txt'] = ('\n'.join([n45, n50, n51, inst.nom_glo(10, 47, 6)]).encode(), None)
        FICHIERS[f'/glo/{n45}/{n45}.tif'] = (d45, '"' + hashlib.md5(d45).hexdigest() + '"')
        FICHIERS[f'/glo/{n50}/{n50}.tif'] = (d50, '"' + hashlib.md5(b''.join(parts)).hexdigest() + f'-{len(parts)}"')
        FICHIERS[f'/glo/{n51}/{n51}.tif'] = (mauvais, '"' + hashlib.md5(mauvais).hexdigest() + '"')
        c = tmp / 'glo30'
        rc, out = lancer(['glo30', '--dossier', str(c), '--zone', '45', '46', '6', '7', '--source', base + '/glo'])
        verifier(rc == 0 and (c / f'{n45}.tif').read_bytes() == d45, 'dalle N45 installée (ETag MD5)', out)
        rc, out = lancer(['glo30', '--dossier', str(c), '--zone', '50', '51', '2', '3', '--source', base + '/glo'])
        verifier(rc == 0 and (c / f'{n50}.tif').exists() and '2400 × 3600' in out,
                 'dalle N50 installée (ETag en 2 parties, 2400 colonnes)', out)
        rc, out = lancer(['glo30', '--dossier', str(c), '--zone', '51', '52', '2', '3', '--source', base + '/glo'])
        verifier(rc == 1 and 'attendus' in out and not (c / f'{n51}.tif').exists(), 'dimensions fausses refusées', out)
        FICHIERS[f'/glo/{n51}/{n51}.tif'] = (d50, '"0123456789abcdef0123456789abcdef"')
        rc, out = lancer(['glo30', '--dossier', str(c), '--zone', '51', '52', '2', '3', '--source', base + '/glo'])
        verifier(rc == 1 and 'ETag' in out and not (c / f'{n51}.tif').exists(), 'ETag faux refusé', out)
        rc, out = lancer(['glo30', '--dossier', str(c), '--zone', '46', '48', '6', '7', '--source', base + '/glo'])
        verifier(rc == 1 and f'{n46} : pas de dalle (mer)' in out and 'réponse 404' in out,
                 'hors de la liste : mer, sautée ; listée mais absente : échec', out)
        rc, out = lancer(['glo30', '--dossier', str(c), '--zone', '40', '50', '0', '10', '--source', base + '/glo'])
        verifier(rc != 0 and '--max' in out, '--max refusé avant tout téléchargement', out)
        rc, out = lancer(['glo30', '--dossier', str(c), '--zone', '50', '40', '0', '1', '--source', base + '/glo'])
        verifier(rc != 0 and 'zone' in out, 'zone fausse refusée', out)
        verifier('Copernicus WorldDEM-30' in (c / 'SOURCES.txt').read_text(), 'SOURCES.txt : crédit Copernicus')
        verifier(temporaires(c) == [], 'aucun fichier temporaire laissé')
        verifier(inst.colonnes_glo(49, 3600) == 3600 and inst.colonnes_glo(50, 3600) == 2400
                 and inst.colonnes_glo(-51, 3600) == 2400 and inst.colonnes_glo(-50, 3600) == 3600
                 and inst.colonnes_glo(65, 1200) == 600 and inst.colonnes_glo(89, 3600) == 360,
                 'colonnes selon la latitude (spécification Copernicus)')

        print('== IGN')
        src_ign = tmp / 'src' / 'RGEALTI_2-0_5M_ASC_LAMB93-IGN69_D075'
        asc(src_ign / 'dalles' / 'RGEALTI_FXX_0650_6865_MNT_LAMB93_IGN69.asc', 649997.5, 6860002.5)
        asc(src_ign / 'dalles' / 'RGEALTI_FXX_0651_6865_MNT_LAMB93_IGN69.asc', 650997.5, 6860002.5)
        asc(src_ign / 'dalles' / 'hors.asc', 3000000.0, 6860000.0)
        asc(src_ign / 'dalles' / 'pas.asc', 650000.0, 6860000.0, pas=2.0)
        (src_ign / 'lisezmoi.txt').write_text('notice\n')
        i = tmp / 'ign'
        rc, out = lancer(['ign', '--dossier', str(i), '--depuis', str(src_ign)])
        dest = i / src_ign.name
        verifier(rc == 0 and len(list(dest.glob('*.asc'))) == 2 and '2 dalle(s)' in out and '2 écartée(s)' in out,
                 'dossier décompressé : 2 dalles, hors Lambert-93 et pas inconnu écartés', out)
        verifier('RGE ALTI' in (dest / 'SOURCES.txt').read_text() and 'Etalab' in (dest / 'SOURCES.txt').read_text(),
                 'SOURCES.txt : IGN, Etalab')
        sept = shutil.which('7z') or shutil.which('7za')
        if sept:
            arch = tmp / 'BDALTIV2_25M_D069.7z'
            asc(tmp / 'b25' / 'BDALTIV2_25M_0825_6525.asc', 824987.5, 6500012.5, pas=25.0)
            subprocess.run([sept, 'a', '-bd', str(arch), '.'], cwd=tmp / 'b25', check=True, stdout=subprocess.DEVNULL)
            corps = arch.read_bytes()
            md5 = hashlib.md5(corps).hexdigest()
            rc, out = lancer(['ign', '--dossier', str(i), '--archive', str(arch), '--md5', md5])
            verifier(rc == 0 and (i / 'BDALTIV2_25M_D069' / 'BDALTIV2_25M_0825_6525.asc').exists()
                     and 'BD ALTI' in (i / 'BDALTIV2_25M_D069' / 'SOURCES.txt').read_text(),
                     'archive .7z (BD ALTI 25 m), MD5 juste', out)
            rc, out = lancer(['ign', '--dossier', str(i), '--archive', str(arch), '--md5', '0' * 32,
                              '--sous-dossier', 'autre'])
            verifier(rc != 0 and 'MD5' in out and not (i / 'autre').exists(), 'MD5 fausse : refusée', out)
            FICHIERS['/ign/BDALTIV2_25M_D069.7z'] = (corps, None)
            rc, out = lancer(['ign', '--dossier', str(i), '--url', base + '/ign/BDALTIV2_25M_D069.7z', '--sha256',
                              hashlib.sha256(corps).hexdigest(), '--sous-dossier', 'par-url'])
            verifier(rc == 0 and (i / 'par-url' / 'BDALTIV2_25M_0825_6525.asc').exists(), 'archive par --url, SHA-256',
                     out)
            absolu = tmp / 'absolu.7z'
            subprocess.run([sept, 'a', '-bd', '-spf', str(absolu), str(tmp / 'b25' / 'BDALTIV2_25M_0825_6525.asc')],
                           check=True, stdout=subprocess.DEVNULL)
            rc, out = lancer(['ign', '--dossier', str(i), '--archive', str(absolu), '--sous-dossier', 'abs'])
            verifier(rc != 0 and 'chemin refusé' in out and not (i / 'abs').exists(), 'archive à chemin absolu refusée',
                     out)
        else:
            print('(commande 7z absente : archives .7z non essayées)')
        rc, out = lancer(['ign', '--dossier', str(i), '--depuis', str(src_ign), '--archive', 'x.7z'])
        verifier(rc != 0, 'deux sources à la fois refusées')
        verifier(temporaires(i) == [], 'aucun fichier temporaire laissé')
    finally:
        srv.shutdown()
        shutil.rmtree(tmp, ignore_errors=True)
    print(f'test_installer_grilles : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
