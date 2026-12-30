#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Publication du hub pendant que le caster démarre : aucun compte perdu, tout est repris au passage suivant.

Au démarrage, deploy/caster/entrypoint.sh écarte puis repose les fichiers que le hub publie.
  1. source.auth écarté exactement entre deux étapes de la publication (tests/deplace_fichier.c) : la publication
     est refusée en entier, dite, puis reprise seule par mh-poller à la minute suivante ;
  2. le vrai entrypoint.sh lancé en boucle pendant des dizaines de publications : à la fin, tous les comptes y sont.

Base jetable et boucle locale. ENTREE : autre entrypoint.sh à essayer.
"""
import argparse
import os
import re
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402
from essai_journaux_d4 import requete  # noqa: E402
from essai_moderation_caster import ADMIN, connexion, faux_caster  # noqa: E402
from essai_publication_caster import verifier  # noqa: E402

DEPOT = Path(__file__).resolve().parents[3]
CASTER = DEPOT / 'deploy' / 'caster'
MINUTE = 75


def essai(h, racine, url):
    gen, marque = racine / 'hub' / 'caster', racine / 'deplace'
    auth = gen / 'source.auth'
    verifier(h.attendre(), 'le hub démarre')
    jeton = connexion(h)

    repris = []  # « caster_reloaded » de chaque création

    def base(n):
        st, doc = requete(h.port, 'POST', '/api/v1/bases', {'mountpoint': f'B{n}', 'identifier': f'Base {n}', 'country': 'FRA',
                                                          'lat': 45.0, 'lon': 3.0, 'state': 'active'}, jeton=jeton)
        verifier(st in (200, 201), f'création de B{n}') if n < 4 else None
        repris.append(doc.get('caster_reloaded'))
        return st

    def en_base():
        return set(socle.psql(url, 'demarrage', 'SELECT mountpoint FROM bases').split('\n'))

    def publies():
        try:
            return {li.split(':')[0] for li in auth.read_text().splitlines() if re.match(r'B\d+:.+:.+', li)}
        except FileNotFoundError:
            return set()

    def attendre(f, delai):
        fin = time.time() + delai
        while time.time() < fin and not f():
            time.sleep(0.2)
        return f()

    def propre():
        return not [p.name for p in gen.iterdir() if p.name.endswith(('.tmp', '.ancien')) or p.name.startswith(('.tmp-', '.avant-'))]

    base(1)
    verifier(attendre(lambda: publies() == en_base(), MINUTE), 'compte de B1 publié')
    for n, etape in ((2, 'openat'), (3, 'linkat')):
        avant = publies()
        (marque / etape).touch()
        base(n)
        verifier(attendre(lambda e=etape: not (marque / e).exists(), 10), f'fichier écarté pendant la publication ({etape})')
        verifier(repris[-1] is False and publies() == avant and propre(),
                 'publication refusée en entier et dite à Vigie, comptes précédents en place')
        verifier(attendre(lambda: publies() == en_base() and propre(), MINUTE), f'compte de B{n} publié seul au passage suivant')
        verifier(attendre(lambda: not (racine / 'prive' / 'reload-pending').exists(), 10), 'et le caster rechargé')

    # Le vrai démarrage du caster, en boucle ; un mot de passe d'administration qui change l'oblige à remplacer source.auth.
    script = racine / 'entree.sh'
    texte = Path(os.environ.get('ENTREE') or CASTER / 'entrypoint.sh').read_text()
    etc = racine / 'etc'
    etc.mkdir()
    for f in ('caster.yaml', 'caster-vbs.yaml', 'sourcetable.header', 'host.auth', 'blocklist'):
        (etc / f).write_bytes((CASTER / f).read_bytes())
    (etc / 'generated').symlink_to(gen)
    script.write_text(texte.replace('/etc/rtkc', str(etc)))

    def demarrer(mdp):
        return subprocess.run(['sh', str(script), 'true'], capture_output=True, text=True,
                              env={'PATH': '/usr/bin:/bin', 'MAPI_PASSWORD': mdp, 'FRONTAL_SUBNET_PREFIX': '172.31.254'})
    fini, codes, journal = threading.Event(), [], []

    def boucle():
        while not fini.is_set():
            p = demarrer(f'autre-{len(codes)}')
            codes.append(p.returncode)
            journal.append(p.stderr)
    f = threading.Thread(target=boucle)
    f.start()
    statuts = []
    try:
        for n in range(4, 64):
            statuts.append(base(n))
            requete(h.port, 'POST', '/api/v1/caster/reload', jeton=jeton)
    finally:
        fini.set()
        f.join()
    verifier(set(statuts) <= {200, 201}, '60 bases créées pendant les démarrages')
    verifier(set(codes) == {0}, f'{len(codes)} démarrages, tous réussis')
    print('       fichier du hub gardé par le démarrage :', sum('publié par le hub pendant le démarrage' in j for j in journal),
          '; publications refusées :', repris.count(False))
    verifier(demarrer('mapi-factice').returncode == 0, 'dernier démarrage, avec le bon mot de passe')
    verifier(attendre(lambda: publies() == en_base() and propre(), MINUTE) and len(en_base()) == 63,
             'les 63 comptes sont dans source.auth au passage suivant, rien ne traîne')
    verifier(attendre(lambda: re.findall(r'^admin:admin:(...)', auth.read_text(), re.M) == ['$6$'], MINUTE), 'le compte du hub aussi, réécrit par lui')
    # Le hub compare chaque fichier octet par octet : rien à refaire, mots de passe compris.
    st, doc = requete(h.port, 'POST', '/api/v1/caster/reload', jeton=jeton)
    verifier(st == 200 and doc['regenerated'] is False, 'fichiers identiques à ceux que le hub écrirait')


def main():
    ap = argparse.ArgumentParser()
    for nom in ('c', 'poller', 'deplace'):
        ap.add_argument('--' + nom, required=True, type=Path)
    args = ap.parse_args()
    url = os.environ['MH_PUB_DB_URL']
    socle.psql(url, 'postgres', 'CREATE DATABASE demarrage')
    with tempfile.TemporaryDirectory(prefix='publication-demarrage-') as dossier:
        racine = Path(dossier)
        (racine / 'deplace').mkdir()
        fc, port, log = faux_caster(args.c.resolve().parent / 'faux-caster', racine / 'faux')
        try:
            h = socle.Hub(args.c.resolve(), url, 'demarrage', racine / 'hub',
                          {'ADMIN_PASSWORD': ADMIN, 'CASTER_ADM_PORT': str(port), 'MH_RUN_DIR': str(racine / 'prive'), 'MH_LOG': 'info',
                           'MH_POLLER': str(args.poller.resolve()), 'DEPLACE': str(racine / 'deplace'),
                           'LD_PRELOAD': str(args.deplace.resolve()),
                           # La bibliothèque d'essai passe avant celle des assainisseurs.
                           'ASAN_OPTIONS': 'verify_asan_link_order=0:detect_leaks=1'})
            try:
                essai(h, racine, url)
            except RuntimeError:
                print(h.texte()[-3000:])
                raise
            finally:
                code = h.arreter()
            verifier(code == 0, 'arrêt propre du hub')
            socle.sans_rapport_assainisseur(h.texte(), 'journal du hub')
            verifier(not socle.ECHECS, 'aucune erreur des assainisseurs')
        finally:
            fc.terminate()
            fc.wait(timeout=10)
            log.close()


if __name__ == '__main__':
    main()
