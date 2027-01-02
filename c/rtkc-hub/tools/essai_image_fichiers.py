#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Fichiers de l'image du hub C (deploy/docker/hub.Dockerfile) : le hub démarre avec eux.

Sans démon Docker : relit les « COPY <dépôt> /usr/share/rtkc-hub/… » de la dernière étape du
Dockerfile, refait la même arborescence dans un dossier jetable, et lance le hub C avec ses
chemins par défaut ramenés à ce dossier (MH_MIGRATIONS_DIR, MH_STATIC_DIR, MH_CHARTE_CSS,
MH_MANUEL_DIR), sur une base PostgreSQL jetable (tools/base_jetable.sh), sur 127.0.0.1. Vérifie :

  - chaque chemin par défaut du hub sous /usr/share/rtkc-hub est fourni par le Dockerfile ;
  - le hub démarre et sert la charte, la police des titres et sa licence, et chaque fiche d'incident ;
  - la même arborescence sans le dossier polices : le hub refuse de démarrer (la copie est
    nécessaire, l'essai le prouve).

  tools/base_jetable.sh python3 -I tools/essai_image_fichiers.py [--c build/mh-backoffice-san]
"""
import argparse
import os
import re
import secrets
import shutil
import subprocess
import sys
import tempfile
import urllib.error
import urllib.request
from pathlib import Path

ICI = Path(__file__).resolve().parent
DEPOT = ICI.parent.parent.parent
sys.path.insert(0, str(ICI.parent / 'banc'))
sys.path.insert(1, str(ICI))
import banc  # noqa: E402
import donnees_hub  # noqa: E402

PREFIXE = '/usr/share/rtkc-hub/'
DEFAUTS = {'MH_MIGRATIONS_DIR': 'migrations', 'MH_STATIC_DIR': 'static', 'MH_CHARTE_CSS': 'charte.css',
           'MH_MANUEL_DIR': 'manuel'}
echecs = []
passes = 0


def verifier(nom, ok, detail=''):
    global passes
    print(f"  {'ok   ' if ok else 'ÉCHEC'} {nom}" + (f' : {detail}' if detail and not ok else ''))
    if ok:
        passes += 1
    else:
        echecs.append(nom)


def copies():
    """(source dans le dépôt, cible sous PREFIXE) des COPY de la dernière étape, sans --from."""
    lignes = (DEPOT / 'deploy' / 'docker' / 'hub.Dockerfile').read_text().splitlines()
    derniere = max(i for i, l in enumerate(lignes) if l.startswith('FROM '))
    out = []
    for l in lignes[derniere:]:
        m = re.match(r'COPY\s+(\S+)\s+(\S+)\s*$', l)
        if m and not m.group(1).startswith('--') and m.group(2).startswith(PREFIXE):
            out.append((m.group(1), m.group(2)[len(PREFIXE):]))
    return out


def arborescence(racine, sans=()):
    for src, cible in copies():
        if cible in sans:
            continue
        s, d = DEPOT / src, racine / cible
        # Migrations et interface : dans crates/hub tant que le hub Rust existe, puis dans
        # c/rtkc-hub (docs/hub-c/sortie-du-rust.md) ; même contenu aux deux endroits.
        nom = src.rstrip('/').split('/')[-1]
        if not s.exists() and nom in ('migrations', 'static'):
            s = donnees_hub.dossier(nom)
        d.parent.mkdir(parents=True, exist_ok=True)
        if s.is_dir():
            shutil.copytree(s, d)
        else:
            shutil.copy2(s, d)


def get(port, chemin):
    try:
        with urllib.request.urlopen(f'http://127.0.0.1:{port}{chemin}', timeout=30) as r:
            return r.status, r.headers.get('content-type'), r.read()
    except urllib.error.HTTPError as e:
        return e.code, e.headers.get('content-type'), e.read()


def lancer(args, st, racine, image, nom):
    port = banc.port_libre()
    env = banc.env_hub(st, 'essai', port, racine)
    for cle, rel in DEFAUTS.items():
        env[cle] = str(image / rel)
    return banc.Hub(nom, Path(args.c).resolve(), env, port, racine), port


def essais(args, st, racine):
    cibles = [c for _, c in copies()]
    print('Fichiers copiés par le Dockerfile')
    for cle, rel in DEFAUTS.items():
        verifier(f'{cle} ({PREFIXE}{rel}) fourni', rel in cibles, ', '.join(cibles))
    verifier('dossier des polices copié', 'polices' in cibles, ', '.join(cibles))
    # Ces contrôles MCP lisent uniquement le texte du Dockerfile, sans construire l’image.
    # Le programme doit être copié une seule fois, sans lien pointant sur lui-même.
    texte = (DEPOT / 'deploy' / 'docker' / 'hub.Dockerfile').read_text()
    verifier('serveur MCP posé une fois sous rtkc-mcp',
             len(re.findall(r'\bcp\s+mh-mcp\s+/out/rtkc-mcp(?=\s|;|$)', texte)) == 1)
    verifier('rtkc-mcp reste un fichier, sans lien symbolique à sa place',
             re.search(r'\bln\b[^\n;&|]*\s/out/rtkc-mcp(?=\s|;|$)', texte) is None)
    verifier('programmes installés dans /usr/local/bin/',
             re.search(r'(?m)^COPY --from=construction /out/ /usr/local/bin/$', texte) is not None)

    verifier('licence et inventaire des composants extérieurs dans l’image',
             re.search(r'(?m)^COPY LICENSE THIRD_PARTY\.md /usr/share/doc/rtkc-hub/$', texte) is not None
             and all((DEPOT / f).is_file() for f in ('LICENSE', 'THIRD_PARTY.md')))

    # COPY garde les droits des sources : un dépôt récupéré avec un umask strict (077) donnerait au compte
    # rtkc des pages et des migrations illisibles. Les droits sont donc rendus avant le changement de compte.
    fin = texte[texte.rindex('\nFROM '):]
    droits = fin.find('\nRUN chmod -R a+rX /usr/share/rtkc-hub /usr/share/doc/rtkc-hub\n')
    verifier('fichiers lisibles par le compte rtkc, quels que soient les droits des sources',
             fin.rfind('\nCOPY ') < droits < fin.find('\nUSER rtkc\n'))

    print('Le hub démarre avec cette arborescence')
    image = racine / 'image'
    arborescence(image)
    hub, port = lancer(args, st, racine, image, 'c-image')
    try:
        hub.attendre(120)
        police = (DEPOT / 'crates' / 'charte' / 'polices' / 'BricolageGrotesque-variable.ttf').read_bytes()
        s, t, corps = get(port, '/polices/BricolageGrotesque-variable.ttf')
        verifier('police servie depuis l\'image', s == 200 and t == 'font/ttf' and corps == police, f'{s} {t}')
        s, t, corps = get(port, '/polices/OFL-BricolageGrotesque.txt')
        verifier('licence servie', s == 200 and b'SIL OPEN FONT LICENSE' in corps, f'{s}')
        s, t, corps = get(port, '/charte.css')
        verifier('charte servie', s == 200 and corps == (image / 'charte.css').read_bytes(), f'{s}')
        fiches = sorted(p.stem for p in (DEPOT / 'docs' / 'exploitation' / 'incidents').glob('*.md') if p.stem != 'README')
        absentes = [f for f in fiches if get(port, f'/manuel/incidents/{f}')[0] != 200]
        verifier(f'{len(fiches)} fiches d\'incident servies', fiches and not absentes, ', '.join(absentes))
    finally:
        rc = hub.arreter()
    verifier('arrêt propre', rc == 0, f'code {rc}')

    print('Sans le dossier des polices : refus de démarrer')
    image2 = racine / 'image-sans-polices'
    arborescence(image2, sans=('polices',))
    hub, port = lancer(args, st, racine, image2, 'c-image-sans')
    demarre = True
    try:
        hub.attendre(20)
    except Exception:  # noqa: BLE001 - le refus de démarrer est le résultat attendu
        demarre = False
    finally:
        hub.arreter()
    journal = (racine / 'c-image-sans.log').read_text(errors='replace')
    verifier('le hub ne démarre pas', not demarre, journal[-300:])
    verifier('le journal nomme la police manquante', 'BricolageGrotesque' in journal or 'polices' in journal,
             journal[-300:])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', default=str(ICI.parent / 'build' / 'mh-backoffice-san'))
    args = ap.parse_args()
    m = re.match(r'postgres://postgres@127\.0\.0\.1:(\d+)/postgres', os.environ.get('MH_PUB_DB_URL', ''))
    if not m:
        sys.exit('essai_image_fichiers : à lancer par tools/base_jetable.sh (MH_PUB_DB_URL absent)')
    pg_port = int(m.group(1))
    racine = Path(tempfile.mkdtemp(prefix='essai-image-hub.'))
    st = {'pg_port': pg_port, 'port_ferme': banc.port_libre(), 'hub_db_password': 'sans-objet',
          'jwt_secret': secrets.token_urlsafe(48), 'admin_password': secrets.token_urlsafe(18),
          'mapi_password': secrets.token_urlsafe(18)}
    subprocess.run(['psql', '-X', '-q', '-h', '127.0.0.1', '-p', str(pg_port), '-U', 'postgres', '-d', 'postgres',
                    '-v', 'ON_ERROR_STOP=1', '-c', 'CREATE ROLE hub LOGIN', '-c', 'CREATE DATABASE essai OWNER hub'],
                   check=True, timeout=60)
    code = 1
    try:
        essais(args, st, racine)
        code = 1 if echecs else 0
    finally:
        shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_image_fichiers : {passes} vérifications passées, {len(echecs)} échec(s)'
          + (' : ' + ', '.join(echecs) if echecs else ''))
    sys.exit(code)


if __name__ == '__main__':
    main()
