#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Installe les grilles d'altitude du hub C : géoïdes (altitude des bases au-dessus de la mer) et
relief (hauteur des rovers au-dessus du sol), sous le dossier racine MH_ALTI_DIR du hub.

À lancer À LA MAIN par l'administrateur de la machine : le hub ne télécharge jamais rien tout seul,
ni au démarrage ni plus tard. Les calculs s'allument ensuite dans le back-office (Système › Serveur ›
Conservation, « Modèles d'altitude »), éteints par défaut. Documentation : docs/hub-c/altimetrie.md.

  geoides   grilles des géoïdes de PROJ-data (version épinglée {tag}), taille et SHA-256 vérifiées :
            RAF20, RAC23, RAF18b, outre-mer (IGN, Licence Ouverte Etalab 2.0), EGM2008, EGM96 (NGA,
            domaine public).
              installer-grilles.py geoides --dossier /srv/alti/geoide [--modeles raf20,egm2008 | tous]
  glo30     dalles Copernicus GLO-30 (1″, environ 30 m) d'une zone, depuis le jeu public d'AWS Open
  glo90     Data ; GLO-90 (3″) de même. Empreinte ETag (MD5) et taille vérifiées, dimensions lues dans
            l'en-tête TIFF. Une dalle absente de la liste du jeu (mer) est sautée.
              installer-grilles.py glo30 --dossier /srv/alti/glo30 --zone 42 51 -5 9
  ign       RGE ALTI 5 m ou BD ALTI 25 m (IGN, Licence Ouverte Etalab 2.0), un département à la fois :
            archive .7z téléchargée depuis la Géoplateforme (--url, ou --archive si elle est déjà sur
            la machine), ou dossier déjà décompressé (--depuis). En-têtes ASCII Grid vérifiés
            (Lambert-93, pas de 1, 5, 25 ou 75 m). Décompression par la commande 7z (p7zip).
              installer-grilles.py ign --dossier /srv/alti/ign --url https://data.geopf.fr/…/D075….7z \\
                  --md5 <empreinte publiée par l'IGN>

Écriture atomique (fichier temporaire dans le dossier, fsync, renommage) : le hub ne lit jamais une
grille à moitié écrite ; une grille qui échoue n'est jamais écrite. Chaque dossier reçoit un fichier
SOURCES.txt (origine, licence, crédit à citer). Code de sortie : 0 si tout est en place, 1 sinon.
"""
import argparse
import datetime
import hashlib
import math
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import urllib.error
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.dont_write_bytecode = True
import reserve_disque  # noqa: E402

PROJ_DATA_TAG = '1.25.0'
SOURCES_GEOIDES = {
    'github': f'https://raw.githubusercontent.com/OSGeo/PROJ-data/{PROJ_DATA_TAG}/{{sous}}/{{fichier}}',
    'cdn': 'https://cdn.proj.org/{fichier}',
}
ETALAB = 'Licence Ouverte Etalab 2.0 (https://www.etalab.gouv.fr/licence-ouverte-open-licence)'
NGA = 'domaine public (National Geospatial-Intelligence Agency, États-Unis)'
# id → (fichier, sous-dossier de PROJ-data, taille, SHA-256, licence, crédit). Empreintes relevées sur
# les fichiers de PROJ-data (dépôt OSGeo/PROJ-data) ; une grille changée est refusée.
GEOIDES = {
    'raf20': ('fr_ign_RAF20.tif', 'fr_ign', 342920,
              'dc0cc2a38f0ea1029fe72cca3b5b7ed6dfe7e1db2a8d8482b7326ce3d6f25605', ETALAB,
              'IGN – grille RAF20 (géodésie, conversion PROJ-data)'),
    'rac23': ('fr_ign_RAC23.tif', 'fr_ign', 9162,
              '075c061558c091f0e188256d62523e95b00deb90e2436550581f041b60811bab', ETALAB,
              'IGN – grille RAC23 (géodésie, conversion PROJ-data)'),
    'raf18b': ('fr_ign_RAF18b.tif', 'fr_ign', 341314,
               '59522db6682a42dd0fa25edd7b6b18c92ae3224324809051d80ab960a76b67e9', ETALAB,
               'IGN – grille RAF18b (géodésie, conversion PROJ-data)'),
    'ragtbt2016': ('fr_ign_RAGTBT2016.tif', 'fr_ign', 33374,
                   '5984c1565e9a65b88d5608c7bd3cdbf39f7f13c84b453e1984feab56384d1baa', ETALAB,
                   'IGN – grille RAGTBT2016 (géodésie, conversion PROJ-data)'),
    'ramart2016': ('fr_ign_RAMART2016.tif', 'fr_ign', 23884,
                   '350a9cd98b5ab68566870c99c698490630ac9d221c34e7595c75afaf4c435243', ETALAB,
                   'IGN – grille RAMART2016 (géodésie, conversion PROJ-data)'),
    'rar07': ('fr_ign_RAR07_bl.tif', 'fr_ign', 10378,
              '730aea12ee8642561d5c3bf26ffc023222e349bfcdf6ee676f999a875531d4a4', ETALAB,
              'IGN – grille RAR07 (géodésie, conversion PROJ-data)'),
    'ggguy15': ('fr_ign_ggguy15.tif', 'fr_ign', 114493,
                '577d18e74ae6f15ee66db245deb9c9837cab0ab460c28bbc40e0f0dbb7a83c49', ETALAB,
                'IGN – grille GGGUY15 (géodésie, conversion PROJ-data)'),
    'ggm23v2': ('fr_ign_ggm23v2.tif', 'fr_ign', 12830,
                '4d927c643d9718228ae2b29b48f076cc900b3a7dfe383ff57a80a00e3e7fb663', ETALAB,
                'IGN – grille GGM23v2 (géodésie, conversion PROJ-data)'),
    'raspm2018': ('fr_ign_RASPM2018.tif', 'fr_ign', 53052,
                  '93f500295f175aa9b69092f169e8ea70173021c3a2b4d3623c4eedc49b1fbcbb', ETALAB,
                  'IGN – grille RASPM2018 (géodésie, conversion PROJ-data)'),
    'egm2008': ('us_nga_egm08_25.tif', 'us_nga', 80585622,
                '4191d471eefebf24091b56dbc604353cb3b8cf8cc70e448bb9ae56a272bef17a', NGA,
                'NGA – EGM2008 (grille de 2,5′, conversion PROJ-data)'),
    'egm96': ('us_nga_egm96_15.tif', 'us_nga', 2710815,
              'db493027562c9b004d7220fa881f5603adada4e1c5029b933fa7de4547b0e78d', NGA,
              'NGA – EGM96 (grille de 15′, conversion PROJ-data)'),
}
PAR_DEFAUT = ['raf20', 'rac23', 'ragtbt2016', 'ramart2016', 'rar07', 'ggguy15', 'ggm23v2', 'raspm2018', 'egm2008']

GLO = {
    'glo30': ('https://copernicus-dem-30m.s3.amazonaws.com', 10, 3600),
    'glo90': ('https://copernicus-dem-90m.s3.amazonaws.com', 30, 1200),
}
COPERNICUS = """Crédit à citer (conditions de la licence Copernicus DEM) :
produced using Copernicus WorldDEM-30 © DLR e.V. 2010-2014 and © Airbus Defence and Space GmbH
2014-2018 provided under COPERNICUS by the European Union and ESA; all rights reserved.
(Pour GLO-90 : Copernicus WorldDEM-90, mêmes ayants droit.)
Licence : accès libre et gratuit, conditions sur
https://spacedata.copernicus.eu/documents/20123/121286/CSCDA_ESA_Mission-specific+Annex_31_Oct_22.pdf
Jeu : Copernicus DEM sur AWS Open Data (https://registry.opendata.aws/copernicus-dem/).
MNS (modèle numérique de SURFACE : arbres, toits), altitudes au-dessus du géoïde EGM2008.
"""
IGN = """Source : IGN, {produit} (https://geoservices.ign.fr/rgealti, https://geoservices.ign.fr/bdalti),
Licence Ouverte Etalab 2.0 ; crédit à citer : « IGN – {produit} ».
MNT (sol nu), Lambert-93 (EPSG:2154), altitudes NGF-IGN69 (NGF-IGN78 en Corse).
"""
MORCEAU = 8 * 1024 * 1024
TAILLE_MAX = 512 * 1024 * 1024


def ecrire_atomique(dossier, nom, donnees=None, depuis=None):
    """Écrit `donnees` (ou déplace le fichier `depuis`) sous dossier/nom, atomiquement."""
    os.makedirs(dossier, mode=0o755, exist_ok=True)
    reserve_disque.exiger(dossier, len(donnees) if donnees is not None else os.path.getsize(depuis))
    fd, tmp = tempfile.mkstemp(prefix=f'.{os.path.basename(nom)}.', suffix='.tmp', dir=dossier)
    try:
        with os.fdopen(fd, 'wb') as f:
            if donnees is not None:
                f.write(donnees)
            else:
                with open(depuis, 'rb') as g:
                    shutil.copyfileobj(g, f, 1 << 20)
            f.flush()
            os.fsync(f.fileno())
        os.chmod(tmp, 0o644)
        os.replace(tmp, os.path.join(dossier, nom))
    except BaseException:
        if os.path.exists(tmp):
            os.unlink(tmp)
        raise
    d = os.open(dossier, os.O_RDONLY | os.O_DIRECTORY)
    try:
        os.fsync(d)
    finally:
        os.close(d)


def telecharger(url, taille_max=TAILLE_MAX):
    """(octets, en-têtes) ; ValueError au-delà de taille_max ou si Content-Length n'est pas tenu."""
    with urllib.request.urlopen(url, timeout=300) as r:
        annonce = r.headers.get('Content-Length')
        if annonce is not None and (not annonce.isdigit() or int(annonce) > taille_max):
            raise ValueError(f'taille annoncée {annonce} refusée')
        morceaux, n = [], 0
        while True:
            bloc = r.read(1 << 20)
            if not bloc:
                break
            n += len(bloc)
            if n > taille_max:
                raise ValueError('fichier trop gros')
            morceaux.append(bloc)
        donnees = b''.join(morceaux)
        if annonce is not None and len(donnees) != int(annonce):
            raise ValueError(f'{len(donnees)} octets reçus, {annonce} annoncés')
        return donnees, r.headers


def etag_ok(etag, donnees):
    """ETag d'S3 : MD5 du fichier, ou MD5 des MD5 des morceaux de 8 Mio suivi de « -N »."""
    e = (etag or '').strip().strip('"').lower()
    if not e:
        return False
    if '-' in e:
        tete, _, n = e.partition('-')
        ds = [hashlib.md5(donnees[i:i + MORCEAU]).digest() for i in range(0, len(donnees), MORCEAU)]
        return n.isdigit() and int(n) == len(ds) and hashlib.md5(b''.join(ds)).hexdigest() == tete
    return hashlib.md5(donnees).hexdigest() == e


def tiff_dims(b):
    """(colonnes, lignes) d'un TIFF classique (premier IFD), ou ValueError."""
    if len(b) < 8 or b[:4] not in (b'II*\0', b'MM\0*'):
        raise ValueError('pas un TIFF classique')
    bo = '<' if b[:2] == b'II' else '>'
    off = struct.unpack(bo + 'I', b[4:8])[0]
    if off + 2 > len(b):
        raise ValueError('IFD hors du fichier')
    n = struct.unpack(bo + 'H', b[off:off + 2])[0]
    if off + 2 + 12 * n > len(b):
        raise ValueError('IFD tronqué')
    dims = {}
    for i in range(n):
        tag, typ, cnt = struct.unpack(bo + 'HHI', b[off + 2 + 12 * i:off + 10 + 12 * i])
        if tag in (256, 257) and cnt == 1 and typ in (3, 4):
            raw = b[off + 10 + 12 * i:off + 14 + 12 * i]
            dims[tag] = struct.unpack(bo + 'H', raw[:2])[0] if typ == 3 else struct.unpack(bo + 'I', raw)[0]
    if 256 not in dims or 257 not in dims:
        raise ValueError('dimensions absentes')
    return dims[256], dims[257]


def sources_txt(dossier, texte):
    with open(os.path.join(dossier, 'SOURCES.txt'), 'w', encoding='utf-8') as f:
        f.write(texte)
        f.write(f'Dernière installation : {datetime.datetime.now(datetime.timezone.utc):%Y-%m-%d %H:%M} UTC.\n')


# ------------------------------------------------------------------ géoïdes

def cmd_geoides(a):
    ids = list(GEOIDES) if a.modeles == 'tous' else PAR_DEFAUT if not a.modeles else a.modeles.split(',')
    inconnus = [i for i in ids if i not in GEOIDES]
    if inconnus:
        raise SystemExit(f'modèle(s) inconnu(s) : {", ".join(inconnus)} (connus : {", ".join(GEOIDES)})')
    modele_url = SOURCES_GEOIDES.get(a.source, a.source)
    if not modele_url.startswith(('https://', 'http://127.0.0.1:')):
        raise SystemExit('--source : github, cdn ou une adresse https:// (« {fichier} » remplacé)')
    if '{fichier}' not in modele_url:
        modele_url = modele_url.rstrip('/') + '/{fichier}'
    os.makedirs(a.dossier, mode=0o755, exist_ok=True)
    echecs = 0
    lignes = []
    for i in ids:
        fichier, sous, taille, sha, licence, credit = GEOIDES[i]
        lignes.append(f'* {fichier} : {credit} ; licence {licence}.')
        chemin = os.path.join(a.dossier, fichier)
        if not a.forcer and os.path.exists(chemin) and os.path.getsize(chemin) == taille:
            with open(chemin, 'rb') as f:
                if hashlib.sha256(f.read()).hexdigest() == sha:
                    print(f'{i} : déjà en place ({fichier})')
                    continue
        url = modele_url.format(sous=sous, fichier=fichier)
        try:
            donnees, _ = telecharger(url, taille_max=taille)
            if len(donnees) != taille:
                raise ValueError(f'{len(donnees)} octets, {taille} attendus')
            if hashlib.sha256(donnees).hexdigest() != sha:
                raise ValueError('empreinte SHA-256 fausse')
            tiff_dims(donnees)
            ecrire_atomique(a.dossier, fichier, donnees)
            print(f'{i} : installée ({fichier}, {taille} octets, SHA-256 vérifiée)')
        except urllib.error.HTTPError as e:
            echecs += 1
            print(f'{i} : ÉCHEC, réponse {e.code} du serveur ({url})', file=sys.stderr)
        except (OSError, ValueError) as e:
            echecs += 1
            print(f'{i} : ÉCHEC, {e}', file=sys.stderr)
    sources_txt(a.dossier, 'Grilles des géoïdes pour l\'altitude des bases (hub C, MH_ALTI_DIR).\n'
                f'Source : PROJ-data {PROJ_DATA_TAG} (https://github.com/OSGeo/PROJ-data), {modele_url}\n'
                + '\n'.join(lignes) + '\n')
    print(f'{len(ids) - echecs} grille(s) en place sur {len(ids)} ; {echecs} échec(s)')
    return 1 if echecs else 0


# ------------------------------------------------------------------ Copernicus

def nom_glo(res, la, lo):
    return (f"Copernicus_DSM_COG_{res}_{'N' if la >= 0 else 'S'}{abs(la):02d}_00_"
            f"{'E' if lo >= 0 else 'W'}{abs(lo):03d}_00_DEM")


def colonnes_glo(la, lignes):
    """Colonnes d'une dalle Copernicus selon la latitude de son bord le plus proche du pôle
    (spécification du produit : le pas en longitude grandit vers les pôles)."""
    m = max(abs(la), abs(la + 1))
    f = 1 if m <= 50 else 1.5 if m <= 60 else 2 if m <= 70 else 3 if m <= 80 else 5 if m <= 85 else 10
    return int(round(lignes / f))


def zone(sud, nord, ouest, est):
    if not (-90 <= sud < nord <= 90 and -180 <= ouest < est <= 180):
        raise ValueError('zone : SUD < NORD dans [-90, 90], OUEST < EST dans [-180, 180]')
    return [(la, lo) for la in range(math.floor(sud), math.ceil(nord))
            for lo in range(math.floor(ouest), math.ceil(est)) if la < 90 and lo < 180]


def cmd_glo(a, quoi):
    base, res, lignes = GLO[quoi]
    base = a.source or base
    if not base.startswith(('https://', 'http://127.0.0.1:')):
        raise SystemExit('--source : adresse https:// attendue')
    try:
        liste = zone(*a.zone)
    except ValueError as e:
        raise SystemExit(str(e)) from None
    if len(liste) > a.max:
        raise SystemExit(f'{len(liste)} dalles dans la zone, plus que --max {a.max}')
    os.makedirs(a.dossier, mode=0o755, exist_ok=True)
    try:
        connues = set(telecharger(base.rstrip('/') + '/tileList.txt', 16 << 20)[0].decode().split())
    except (OSError, ValueError, UnicodeDecodeError) as e:
        print(f'liste des dalles illisible ({e}) : une dalle absente sera comptée en échec', file=sys.stderr)
        connues = None
    echecs = mer = 0
    for la, lo in liste:
        nom = nom_glo(res, la, lo)
        chemin = os.path.join(a.dossier, nom + '.tif')
        if connues is not None and nom not in connues:
            mer += 1
            print(f'{nom} : pas de dalle (mer), sautée')
            continue
        if not a.forcer and os.path.exists(chemin):
            print(f'{nom} : déjà en place')
            continue
        url = f"{base.rstrip('/')}/{nom}/{nom}.tif"
        try:
            donnees, tetes = telecharger(url)
            if not etag_ok(tetes.get('ETag'), donnees):
                raise ValueError(f"empreinte ETag absente ou fausse ({tetes.get('ETag')!r})")
            c, l = tiff_dims(donnees)
            if l != lignes or c != colonnes_glo(la, lignes):
                raise ValueError(f'{c} × {l} points, {colonnes_glo(la, lignes)} × {lignes} attendus')
            ecrire_atomique(a.dossier, nom + '.tif', donnees)
            print(f'{nom} : installée ({c} × {l}, empreinte vérifiée)')
        except urllib.error.HTTPError as e:
            echecs += 1
            print(f'{nom} : ÉCHEC, réponse {e.code} du serveur', file=sys.stderr)
        except (OSError, ValueError) as e:
            echecs += 1
            print(f'{nom} : ÉCHEC, {e}', file=sys.stderr)
    sources_txt(a.dossier, f'Dalles Copernicus {quoi.upper()} pour la hauteur des rovers (hub C, MH_ALTI_DIR).\n'
                f'Source : {base}\n' + COPERNICUS)
    print(f'{len(liste) - echecs - mer} dalle(s) en place, {mer} en mer, sur {len(liste)} ; {echecs} échec(s)')
    return 1 if echecs else 0


# ------------------------------------------------------------------ IGN

ENTETE = re.compile(r'^\s*(ncols|nrows|xllcorner|yllcorner|xllcenter|yllcenter|cellsize|nodata_value)\s+(\S+)\s*$',
                    re.I)


def entete_asc(chemin):
    """Champs de l'en-tête d'un .asc (minuscules → nombres), ou ValueError."""
    with open(chemin, 'rb') as f:
        tete = f.read(4096).decode('ascii', 'replace').splitlines()
    champs = {}
    for ligne in tete[:7]:
        m = ENTETE.match(ligne)
        if not m:
            break
        champs[m.group(1).lower()] = float(m.group(2))
    for k in ('ncols', 'nrows', 'cellsize'):
        if k not in champs:
            raise ValueError(f'en-tête sans {k}')
    x = champs.get('xllcorner', champs.get('xllcenter'))
    y = champs.get('yllcorner', champs.get('yllcenter'))
    if x is None or y is None:
        raise ValueError('en-tête sans coin')
    if champs['cellsize'] not in (1.0, 5.0, 25.0, 75.0):
        raise ValueError(f"pas de {champs['cellsize']} m : ni 1, 5, 25 ni 75")
    if not (0 <= x <= 1.3e6 and 6.0e6 <= y <= 7.2e6):
        raise ValueError(f'coin ({x}, {y}) hors de la France métropolitaine en Lambert-93')
    return champs


def cmd_ign(a):
    sources = [x for x in (a.url, a.archive, a.depuis) if x]
    if len(sources) != 1:
        raise SystemExit('ign : une seule de --url, --archive, --depuis')
    if a.url and not a.url.startswith(('https://', 'http://127.0.0.1:')):
        raise SystemExit('--url : adresse https:// attendue')
    os.makedirs(a.dossier, mode=0o755, exist_ok=True)
    travail = tempfile.mkdtemp(prefix='.ign-', dir=a.dossier)
    try:
        racine = a.depuis
        if not racine:
            archive = a.archive
            if a.url:
                donnees, _ = telecharger(a.url, taille_max=8 << 30)
                archive = os.path.join(travail, 'archive.7z')
                reserve_disque.exiger(travail, len(donnees))
                with open(archive, 'wb') as f:
                    f.write(donnees)
            with open(archive, 'rb') as f:
                contenu = f.read()
            if a.md5 and hashlib.md5(contenu).hexdigest() != a.md5.lower():
                raise SystemExit('ign : empreinte MD5 de l\'archive fausse')
            if a.sha256 and hashlib.sha256(contenu).hexdigest() != a.sha256.lower():
                raise SystemExit('ign : empreinte SHA-256 de l\'archive fausse')
            if not (a.md5 or a.sha256):
                print('ign : aucune empreinte donnée (--md5 ou --sha256) : intégrité non vérifiée', file=sys.stderr)
            sept = shutil.which('7z') or shutil.which('7za') or shutil.which('7zr')
            if not sept:
                raise SystemExit('ign : commande 7z absente (paquet p7zip-full)')
            racine = os.path.join(travail, 'x')
            # Chemins de l'archive : ni absolus ni « .. » (rien ne sort du dossier de travail).
            liste = subprocess.run([sept, 'l', '-slt', '-ba', archive], check=True, capture_output=True,
                                   text=True, errors='replace').stdout
            for ligne in liste.splitlines():
                if ligne.startswith('Path = '):
                    p = ligne[7:]
                    if p.startswith(('/', '\\')) or re.match(r'^[A-Za-z]:', p) or \
                            '..' in re.split(r'[\\/]', p):
                        raise SystemExit(f'ign : chemin refusé dans l\'archive : {p!r}')
            # Décompression dans le dossier de travail seulement (-o), sans écraser ni demander.
            subprocess.run([sept, 'x', '-y', '-bd', f'-o{racine}', archive], check=True, stdout=subprocess.DEVNULL)
        produit = 'BD ALTI' if 'BDALTI' in os.path.basename(os.path.normpath(a.url or a.archive or racine)).upper() \
            else 'RGE ALTI'
        dest = a.sous_dossier or re.sub(r'[^A-Za-z0-9._-]', '_', os.path.basename(
            os.path.normpath(a.url or a.archive or racine)).removesuffix('.7z'))[:100]
        if not dest or dest.startswith('.'):
            raise SystemExit('ign : nom du sous-dossier impossible (--sous-dossier)')
        bonnes = mauvaises = 0
        for d, _, fichiers in os.walk(racine, followlinks=False):
            for nom in sorted(fichiers):
                if not nom.lower().endswith('.asc'):
                    continue
                chemin = os.path.join(d, nom)
                if os.path.islink(chemin) or not os.path.isfile(chemin):
                    continue
                try:
                    entete_asc(chemin)
                except (OSError, ValueError) as e:
                    mauvaises += 1
                    print(f'{nom} : écartée, {e}', file=sys.stderr)
                    continue
                ecrire_atomique(os.path.join(a.dossier, dest), nom, depuis=chemin)
                bonnes += 1
        if bonnes == 0:
            print('ign : aucune dalle .asc valable trouvée', file=sys.stderr)
            return 1
        sources_txt(os.path.join(a.dossier, dest), f'Dalles {produit} pour la hauteur des rovers (hub C, MH_ALTI_DIR).\n'
                    f'Origine : {a.url or a.archive or a.depuis}\n' + IGN.format(produit=produit))
        print(f'ign : {bonnes} dalle(s) installée(s) dans {dest}, {mauvaises} écartée(s)')
        return 0
    finally:
        shutil.rmtree(travail, ignore_errors=True)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0].format(tag=PROJ_DATA_TAG))
    sp = ap.add_subparsers(dest='cmd', required=True)
    g = sp.add_parser('geoides', help='grilles des géoïdes (PROJ-data)')
    g.add_argument('--dossier', required=True, help='dossier des géoïdes (MH_ALTI_DIR/geoide), chemin absolu')
    g.add_argument('--modeles', default='', help=f'liste séparée par des virgules, ou « tous » ; défaut : {",".join(PAR_DEFAUT)}')
    g.add_argument('--source', default='github', help='github (défaut), cdn (cdn.proj.org) ou adresse https://')
    g.add_argument('--forcer', action='store_true')
    for q in GLO:
        c = sp.add_parser(q, help=f'dalles Copernicus {q.upper()} d\'une zone')
        c.add_argument('--dossier', required=True, help=f'dossier (MH_ALTI_DIR/{q}), chemin absolu')
        c.add_argument('--zone', required=True, nargs=4, type=float, metavar=('SUD', 'NORD', 'OUEST', 'EST'))
        c.add_argument('--max', type=int, default=64, help='nombre de dalles au plus (64)')
        c.add_argument('--source', default='', help='miroir de même disposition')
        c.add_argument('--forcer', action='store_true')
    i = sp.add_parser('ign', help='RGE ALTI ou BD ALTI d\'un département (IGN)')
    i.add_argument('--dossier', required=True, help='dossier du relief IGN (MH_ALTI_DIR/ign), chemin absolu')
    i.add_argument('--url', help='adresse de l\'archive .7z sur la Géoplateforme')
    i.add_argument('--archive', help='archive .7z déjà téléchargée')
    i.add_argument('--depuis', help='dossier déjà décompressé')
    i.add_argument('--md5', help='empreinte MD5 publiée de l\'archive')
    i.add_argument('--sha256', help='empreinte SHA-256 de l\'archive')
    i.add_argument('--sous-dossier', help='nom du sous-dossier créé (défaut : nom de l\'archive)')
    a = ap.parse_args(argv)
    if not os.path.isabs(a.dossier):
        ap.error('--dossier : chemin absolu attendu')
    if a.cmd == 'geoides':
        return cmd_geoides(a)
    if a.cmd in GLO:
        return cmd_glo(a, a.cmd)
    return cmd_ign(a)


if __name__ == '__main__':
    sys.exit(main())
