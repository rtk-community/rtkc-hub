#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Installe les tuiles du relief (format SRTM .hgt) d'une zone, pour la hauteur des rovers au-dessus
du sol du hub C (`agl_m` de GET /api/v1/rovers/motion ; dossier MH_SRTM_DIR du hub).

À lancer À LA MAIN par l'administrateur de la machine : le hub ne télécharge jamais rien tout seul,
ni au démarrage ni plus tard. Le calcul s'allume ensuite dans le back-office (Système › Serveur ›
Conservation, « Hauteur des rovers au-dessus du sol »), éteint par défaut.

Source par défaut : le jeu public « Terrain Tiles » (AWS Open Data, Mapzen/Linux Foundation),
tuiles « skadi » : même disposition que les tuiles SRTMGL1 de la NASA (1° × 1°, 3601 × 3601 points,
entiers 16 bits gros-boutistes, altitudes au-dessus du géoïde EGM96), compressées en gzip. Elles sont
faites de SRTM (NASA/USGS, domaine public) dans la plus grande partie du monde, mais d'EU-DEM
(Copernicus) dans la plupart des pays d'Europe, de 3DEP aux États-Unis, etc. : crédits à citer dans
docs/hub-c/srtm.md et dans le fichier SOURCES.txt écrit dans le dossier. Des tuiles SRTM de la NASA
(SRTMGL1 ou SRTMGL3, compte Earthdata) peuvent aussi être copiées à la main dans le dossier.

Intégrité : l'empreinte ETag du serveur (MD5 du fichier, ou MD5 des morceaux de 8 Mio pour un envoi
en plusieurs parties) est vérifiée, puis le contrôle CRC32 et la longueur du gzip, puis la taille
exacte de la tuile. Une tuile qui échoue n'est jamais écrite. Écriture atomique (fichier temporaire
dans le dossier, fsync, renommage) : le hub ne lit jamais une tuile à moitié écrite.

  python3 -I deploy/srtm/installer-tuiles.py --dossier /var/lib/rtkc/srtm --zone 42 51 -5 9
      (France métropolitaine : latitudes 42 à 51, longitudes -5 à 9 ; 126 tuiles, environ 3,3 Go une fois
       décompressées ; --max à relever en conséquence)

Options : --zone SUD NORD OUEST EST (degrés) ; --max N (64 par défaut : refus au-delà) ; --forcer
(retélécharge les tuiles déjà présentes) ; --source URL (miroir de même disposition).
Code de sortie : 0 si toutes les tuiles demandées sont en place, 1 sinon.
"""
import argparse
import datetime
import gzip
import hashlib
import io
import math
import os
import sys
import tempfile
import urllib.error
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.dont_write_bytecode = True
import reserve_disque  # noqa: E402

SOURCE = 'https://elevation-tiles-prod.s3.amazonaws.com/skadi'
TAILLES = {2 * 3601 * 3601: 'SRTM1', 2 * 1201 * 1201: 'SRTM3'}
MORCEAU = 8 * 1024 * 1024
COMPRESSE_MAX = 64 * 1024 * 1024
CREDITS = """Tuiles du relief pour la hauteur des rovers au-dessus du sol (hub C, MH_SRTM_DIR).
Source : Terrain Tiles (AWS Open Data, Mapzen), tuiles « skadi » : {source}
Altitudes en mètres au-dessus du géoïde EGM96.
Crédits (https://github.com/tilezen/joerd/blob/master/docs/attribution.md) :
* SRTM, GMTED2010 et 3DEP : courtesy of the U.S. Geological Survey (domaine public) ;
* Europe : produced using Copernicus data and information funded by the European Union - EU-DEM layers ;
* ETOPO1 : U.S. National Oceanic and Atmospheric Administration ;
* autres sources régionales (ArcticDEM, Australie, Autriche, Canada, Mexique, Norvège,
  Nouvelle-Zélande, Royaume-Uni) : voir le lien ci-dessus.
"""


def nom_tuile(la, lo):
    return f"{'N' if la >= 0 else 'S'}{abs(la):02d}{'E' if lo >= 0 else 'W'}{abs(lo):03d}"


def tuiles_zone(sud, nord, ouest, est):
    """Coins sud-ouest des tuiles qui touchent la zone (bord nord ou est entier exclu)."""
    if not (-90 <= sud < nord <= 90 and -180 <= ouest < est <= 180):
        raise ValueError('zone : SUD < NORD dans [-90, 90], OUEST < EST dans [-180, 180]')
    las = range(math.floor(sud), math.ceil(nord))
    los = range(math.floor(ouest), math.ceil(est))
    return [(la, lo) for la in las for lo in los if la < 90 and lo < 180]


def etag_ok(etag, md5_total, md5_morceaux):
    """ETag d'S3 : MD5 du fichier, ou MD5 des MD5 des morceaux suivi de « -N »."""
    e = (etag or '').strip().strip('"').lower()
    if not e:
        return False
    if '-' in e:
        tete, _, n = e.partition('-')
        if not n.isdigit() or int(n) != len(md5_morceaux):
            return False
        return hashlib.md5(b''.join(md5_morceaux)).hexdigest() == tete
    return md5_total == e


def telecharger(url):
    """(octets, etag) ; lève une erreur au-delà de COMPRESSE_MAX."""
    with urllib.request.urlopen(url, timeout=120) as r:
        etag = r.headers.get('ETag')
        tampon = io.BytesIO()
        while True:
            bloc = r.read(1 << 20)
            if not bloc:
                break
            tampon.write(bloc)
            if tampon.tell() > COMPRESSE_MAX:
                raise ValueError('fichier trop gros')
        return tampon.getvalue(), etag


def verifier(donnees, etag):
    """Tuile décompressée et vérifiée, ou ValueError avec la raison."""
    total = hashlib.md5(donnees).hexdigest()
    morceaux = [hashlib.md5(donnees[i:i + MORCEAU]).digest() for i in range(0, len(donnees), MORCEAU)] or \
        [hashlib.md5(b'').digest()]
    if not etag_ok(etag, total, morceaux):
        raise ValueError(f'empreinte ETag absente ou fausse ({etag!r})')
    try:
        with gzip.GzipFile(fileobj=io.BytesIO(donnees)) as g:
            brut = g.read(max(TAILLES) + 1)
            if g.read(1):
                raise ValueError('tuile trop grande')
    except (OSError, EOFError) as e:  # CRC32 ou longueur du gzip fausse, fichier tronqué
        raise ValueError(f'gzip invalide : {e}') from None
    if len(brut) not in TAILLES:
        raise ValueError(f'taille {len(brut)} : ni SRTM1 ni SRTM3')
    return brut


def ecrire(dossier, nom, brut):
    reserve_disque.exiger(dossier, len(brut))
    fd, tmp = tempfile.mkstemp(prefix=f'.{nom}.', suffix='.tmp', dir=dossier)
    try:
        with os.fdopen(fd, 'wb') as f:
            f.write(brut)
            f.flush()
            os.fsync(f.fileno())
        os.chmod(tmp, 0o644)
        os.replace(tmp, os.path.join(dossier, nom + '.hgt'))
    except BaseException:
        if os.path.exists(tmp):
            os.unlink(tmp)
        raise
    d = os.open(dossier, os.O_RDONLY | os.O_DIRECTORY)
    try:
        os.fsync(d)
    finally:
        os.close(d)


def deja_la(dossier, nom):
    try:
        return os.path.getsize(os.path.join(dossier, nom + '.hgt')) in TAILLES
    except OSError:
        return False


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('--dossier', required=True, help='dossier des tuiles (MH_SRTM_DIR du hub), chemin absolu')
    ap.add_argument('--zone', required=True, nargs=4, type=float, metavar=('SUD', 'NORD', 'OUEST', 'EST'))
    ap.add_argument('--max', type=int, default=64, help='nombre de tuiles au plus (64)')
    ap.add_argument('--forcer', action='store_true', help='retélécharge les tuiles déjà présentes')
    ap.add_argument('--source', default=SOURCE, help='adresse de base (miroir de même disposition)')
    a = ap.parse_args(argv)
    if not os.path.isabs(a.dossier):
        ap.error('--dossier : chemin absolu attendu')
    if not a.source.startswith(('https://', 'http://127.0.0.1:')):
        ap.error('--source : adresse https:// attendue')
    try:
        liste = tuiles_zone(*a.zone)
    except ValueError as e:
        ap.error(str(e))
    if len(liste) > a.max:
        ap.error(f'{len(liste)} tuiles dans la zone, plus que --max {a.max}')
    os.makedirs(a.dossier, mode=0o755, exist_ok=True)
    echecs = 0
    for la, lo in liste:
        nom = nom_tuile(la, lo)
        if not a.forcer and deja_la(a.dossier, nom):
            print(f'{nom} : déjà en place')
            continue
        url = f"{a.source.rstrip('/')}/{nom[:3]}/{nom}.hgt.gz"
        try:
            donnees, etag = telecharger(url)
            brut = verifier(donnees, etag)
            ecrire(a.dossier, nom, brut)
            print(f'{nom} : installée ({TAILLES[len(brut)]}, empreinte vérifiée)')
        except urllib.error.HTTPError as e:
            echecs += 1
            print(f'{nom} : ÉCHEC, réponse {e.code} du serveur', file=sys.stderr)
        except (OSError, ValueError) as e:
            echecs += 1
            print(f'{nom} : ÉCHEC, {e}', file=sys.stderr)
    with open(os.path.join(a.dossier, 'SOURCES.txt'), 'w', encoding='utf-8') as f:
        f.write(CREDITS.format(source=a.source))
        f.write(f'Dernière installation : {datetime.datetime.now(datetime.timezone.utc):%Y-%m-%d %H:%M} UTC, '
                f'zone {a.zone}\n')
    print(f'{len(liste) - echecs} tuile(s) en place sur {len(liste)} ; {echecs} échec(s)')
    return 1 if echecs else 0


if __name__ == '__main__':
    sys.exit(main())
