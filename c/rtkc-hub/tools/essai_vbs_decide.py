#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Décision de vbsd pour une position (src/vbs.c, mh_vbs_decide), de bout en bout par
GET /api/v1/vbs/decide : quels fichiers et quelles options le hub passe à `vbsd --decide`.

Écrit en salle blanche : le faux vbsd ci-dessous note seulement ses arguments et répond une
décision au format déjà lu par le hub (mh_vbs_parse_decide) ; il n'imite pas le vrai programme.
Le hub C (assainisseurs) démarre sur une base vide jetable, sur 127.0.0.1. Cas essayés :

  1. sans superviseur (ni lien « applied » ni marque « supervised ») : fichiers de
     VBS_CONFIG_DIR, sans --require-inside-hull ; avec une copie des zones en service : --zones ;
  2. lien « applied » vers ref-<64 chiffres hexadécimaux> : fichiers de ce dossier ; avec la
     marque « inside-hull » dans ce dossier : --require-inside-hull, sans elle : rien ;
  3. superviseur présent (« supervised ») mais rien d'appliqué : refus « fichiers de vbsd non
     encore générés », vbsd jamais lancé ;
  4. cible du lien invalide (pas ref-, majuscules, 63 chiffres, chemin) ou dossier incomplet :
     même refus, vbsd jamais lancé, aucun fichier lu hors du dossier de vbsd ;
  5. droits : 401 sans jeton, position invalide refusée sans lancer vbsd.

  tools/base_jetable.sh python3 -I tools/essai_vbs_decide.py --c build/mh-backoffice-san

Code de sortie : 0 si tout passe. Rien ne sort de la machine ; les mots de passe sont factices.
"""
import argparse
import os
import shutil
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
from essai_journaux_d4 import requete  # noqa: E402

ADMIN = 'MotDePasseAdminFactice-0001'
ECHECS = []
R = '/api/v1/vbs/decide?lat=45.1&lon=6.1'
PAS_PRET = 'fichiers de vbsd non encore générés'

FAUX_VBSD = r'''#!/bin/sh
ici=$(dirname "$0")
printf '%s\n' "$*" >> "$ici/appels"
env | cut -d= -f1 | sort > "$ici/noms"
echo "tile H0100C0200 staid 1234 centre 45.10000 6.10000 h 52.3 m"
echo "R2 SERVE: homogeneous UM980 at 18.4 km (2 + 1 backup) (nearest base 9.1 km)"
exit 0
'''


def verifier(cond, quoi, detail=''):
    if not cond:
        ECHECS.append(quoi)
        print('ÉCHEC', quoi, detail)


def jouer(binaire, base_url, racine, a_part):
    print('=== état', 'dans VBS_ETAT_DIR' if a_part else 'à côté du programme')
    base = 'essai_vbsd_a_part' if a_part else 'essai_vbsd'
    socle.psql(base_url, 'postgres', 'CREATE DATABASE ' + base)
    outils = racine / 'outils'
    outils.mkdir(parents=True)
    faux = outils / 'vbsd'
    faux.write_text(FAUX_VBSD)
    faux.chmod(0o755)
    appels = outils / 'appels'
    conf = racine / 'conf'
    conf.mkdir()
    for nom in ('base_cache.json', 'coordinates.json'):
        (conf / nom).write_text('{}\n')
    env = {'ADMIN_PASSWORD': ADMIN, 'VBS_ENABLE': '1', 'VBSD_BIN': str(faux), 'VBS_MOUNTPOINT': 'VBS',
           'VBS_CONFIG_DIR': str(conf)}
    # Deuxième tour : l'état du lanceur dans un autre dossier que le programme, comme dans docker-compose.yml.
    if a_part:
        etat = racine / 'etat'
        etat.mkdir()
        env['VBS_ETAT_DIR'] = str(etat)
        (outils / 'supervised').touch()  # à côté du programme : ne compte plus
    else:
        etat = outils
    h = socle.Hub(binaire, base_url, base, racine / 'hub', env)

    def decide(jeton, chemin=R):
        appels.unlink(missing_ok=True)
        st, js = requete(h.port, 'GET', chemin, jeton=jeton)
        lignes = appels.read_text().splitlines() if appels.exists() else []
        return st, js, lignes

    def lien(cible):
        a = etat / 'applied'
        if a.is_symlink() or a.exists():
            a.unlink()
        if cible is not None:
            a.symlink_to(cible)

    try:
        verifier(h.attendre(), 'le hub démarre')
        st, js = requete(h.port, 'POST', '/api/v1/auth/login', {'username': 'admin', 'password': ADMIN})
        admin = js['token'] if js else ''

        print('== 5. droits')
        st, _, l = decide('')
        verifier(st == 401 and not l, 'sans jeton : 401, vbsd pas lancé', f'{st} {l}')
        st, _, l = decide(admin, '/api/v1/vbs/decide?lat=95&lon=6')
        verifier(st == 400 and not l, 'latitude 95 : 400, vbsd pas lancé', f'{st} {l}')

        print('== 1. sans superviseur')
        st, js, l = decide(admin)
        verifier(st == 200 and js.get('tile') == 'H0100C0200' and js.get('served') is True,
                 'décision rendue', f'{st} {js}')
        noms = set((outils / 'noms').read_text().split())
        verifier('PATH' in noms and noms <= {'PATH', 'TZ', 'PWD', 'OLDPWD', 'SHLVL', '_'},
                 'vbsd reçoit un environnement réduit', f'{sorted(noms)}')
        attendu = f'--cache {conf}/base_cache.json --coords {conf}/coordinates.json --tiles hex --decide 45.100000 6.100000'
        verifier(l == [attendu], 'fichiers de VBS_CONFIG_DIR, sans --require-inside-hull', f'{l}')
        zs = etat / 'zones-en-service.txt'
        zs.write_text('zone alpes hex 100 box 44 5 46 8\n')
        st, js, l = decide(admin)
        verifier(st == 200 and l == [f'--cache {conf}/base_cache.json --coords {conf}/coordinates.json --tiles hex '
                                     f'--zones {zs} --decide 45.100000 6.100000'],
                 'copie des zones en service : --zones', f'{l}')

        print('== 2. lien applied')
        ref = 'ref-' + '0123456789abcdef' * 4
        gen = etat / ref
        gen.mkdir()
        for nom in ('base_cache.json', 'coordinates.json'):
            (gen / nom).write_text('{}\n')
        lien(ref)
        st, js, l = decide(admin)
        verifier(st == 200 and l == [f'--cache {gen}/base_cache.json --coords {gen}/coordinates.json --tiles hex '
                                     '--decide 45.100000 6.100000'],
                 'applied sans inside-hull : fichiers de la génération appliquée, sans option', f'{l}')
        (gen / 'inside-hull').write_text('')
        st, js, l = decide(admin)
        verifier(st == 200 and l == [f'--cache {gen}/base_cache.json --coords {gen}/coordinates.json --tiles hex '
                                     '--decide 45.100000 6.100000 --require-inside-hull'],
                 'applied avec inside-hull : --require-inside-hull', f'{l}')
        # Comportement constaté : avec un lien applied, la copie des zones en service n'est pas passée.
        verifier(not any('--zones' in x for x in l), 'applied : pas de --zones (la génération fait foi)', f'{l}')
        zs.unlink()

        print('== 4. lien invalide ou génération incomplète')
        mauvais = {
            'majuscules': 'ref-' + '0123456789ABCDEF' * 4,
            '63 chiffres': 'ref-' + ('0123456789abcdef' * 4)[:63],
            'sans ref-': 'gen-' + '0123456789abcdef' * 4,
            'chemin absolu': str(gen),
            'remontée': '../' + ref,
        }
        for quoi, cible in mauvais.items():
            lien(cible)
            st, js, l = decide(admin)
            verifier(st != 200 and PAS_PRET in str(js) and not l, f'cible « {quoi} » : refus, vbsd pas lancé',
                     f'{st} {js} {l}')
        lien(ref)
        (gen / 'coordinates.json').unlink()
        st, js, l = decide(admin)
        verifier(st != 200 and PAS_PRET in str(js) and not l, 'génération sans coordinates.json : refus', f'{st} {l}')
        lien('ref-' + 'f' * 64)
        st, js, l = decide(admin)
        verifier(st != 200 and PAS_PRET in str(js) and not l, 'lien vers un dossier absent : refus', f'{st} {l}')

        print('== 3. superviseur sans génération appliquée')
        lien(None)
        (etat / 'supervised').write_text('')
        st, js, l = decide(admin)
        verifier(st != 200 and PAS_PRET in str(js) and not l,
                 'supervised sans applied : refus (pas de repli sur VBS_CONFIG_DIR), vbsd pas lancé', f'{st} {js} {l}')
        (etat / 'supervised').unlink()
        st, js, l = decide(admin)
        verifier(st == 200 and len(l) == 1 and f'{conf}/base_cache.json' in l[0], 'marque retirée : de nouveau servi',
                 f'{st} {l}')
    finally:
        h.arreter()
    verifier('AddressSanitizer' not in h.texte() and 'runtime error' not in h.texte(), 'aucun rapport des assainisseurs')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, help='mh-backoffice (compilé avec les assainisseurs)')
    args = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    racine = Path(tempfile.mkdtemp(prefix='essai-vbs-decide-'))
    os.chmod(racine, 0o755)
    try:
        jouer(Path(args.c).resolve(), base_url, racine / 'cote', False)
        jouer(Path(args.c).resolve(), base_url, racine / 'part', True)
    finally:
        if ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_vbs_decide : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
