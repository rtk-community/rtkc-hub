#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Nom par défaut du flux SSR combiné (migration 0163_ssr_flux_defaut_neutre.sql), de bout en bout.

Le hub C démarre sur des bases PostgreSQL jetables, sur 127.0.0.1. On vérifie que :

  1. installation NEUVE : la ligne ssr_config créée au premier démarrage a le nom neutre
     « SSR00HUB0 » ; la route GET /api/v1/ssr donne ce nom ;
     aucun fichier de l'interface Vigie servi par le hub n'écrit de nom de flux en dur ;
  2. installation DÉJÀ EN SERVICE (migrations jusqu'à 0162, premier démarrage, puis mise à jour
     avec 0163) : la ligne garde l'ancien défaut, et une valeur réglée par l'administrateur reste
     aussi telle quelle ; seul le défaut de la colonne change ;
  3. la migration est enregistrée dans _sqlx_migrations (format des migrations sqlx, celui du hub
     Rust, qui lit le même dossier crates/hub/migrations) ;
  4. arrêt propre, journal sans rapport d'assainisseur.

Lancé par « make essai-ssr-defaut » sous tools/base_jetable.sh (adresse de la base dans
MH_PUB_DB_URL). Rien ne sort de la machine ; les mots de passe sont factices.
"""
import argparse
import json
import os
import re
import shutil
import sys
import tempfile
import urllib.error
import urllib.request
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
import donnees_hub  # noqa: E402
import essai_premier_mdp as em  # noqa: E402  (Hub, psql, verifier : mêmes réglages du hub)

MIGRATIONS = donnees_hub.migrations()
MIGRATION = '0163_ssr_flux_defaut_neutre.sql'
NEUTRE = 'SSR00HUB0'
# Défaut d'avant 0163, lu dans la migration qui l'a posé (0005) plutôt qu'écrit ici : seulement pour
# l'essai de mise à jour.
ANCIEN = re.search(r"output_mountpoint\s+TEXT NOT NULL DEFAULT '([^']+)'",
                   (MIGRATIONS / '0005_ppp_ssr.sql').read_text()).group(1)
REGLE = 'MONFLUX0'
ADMIN = 'MotDePasseAdminFactice-0163'
verifier = em.verifier


def appel(port, methode, chemin, jeton=None, corps=None):
    tetes = {'Content-Type': 'application/json'} if corps is not None else {}
    if jeton:
        tetes['Authorization'] = f'Bearer {jeton}'
    req = urllib.request.Request(f'http://127.0.0.1:{port}{chemin}', method=methode, headers=tetes,
                                 data=None if corps is None else json.dumps(corps).encode())
    try:
        with urllib.request.urlopen(req, timeout=30) as r:
            brut, statut = r.read(), r.status
    except urllib.error.HTTPError as e:
        brut, statut = e.read(), e.code
    try:
        return statut, json.loads(brut)
    except ValueError:
        return statut, brut


def demarrer(binaire, base_url, db, racine, migrations):
    h = em.Hub(binaire, base_url, db, racine, {'ADMIN_PASSWORD': ADMIN, 'MH_MIGRATIONS_DIR': str(migrations)})
    return h


def arreter(h, quoi):
    code = h.arreter()
    verifier(code == 0, f'{quoi} : le hub s\'arrête proprement (code {code})')
    em.sans_rapport_assainisseur(h.texte(), f'{quoi} : journal')


def neuve(binaire, base_url, racine):
    print('== 1 et 3 : installation neuve')
    em.psql(base_url, 'postgres', 'CREATE DATABASE essai_neuve')
    h = demarrer(binaire, base_url, 'essai_neuve', racine / 'neuve', MIGRATIONS)
    try:
        verifier(h.attendre(), 'le hub démarre sur une base vide')
        verifier(em.psql(base_url, 'essai_neuve', 'SELECT output_mountpoint FROM ssr_config WHERE id = 1') == NEUTRE,
                 f'ligne ssr_config créée avec le nom neutre {NEUTRE}')
        defaut = em.psql(base_url, 'essai_neuve', "SELECT column_default FROM information_schema.columns "
                         "WHERE table_name = 'ssr_config' AND column_name = 'output_mountpoint'")
        verifier(defaut.startswith(f"'{NEUTRE}'"), f'défaut de la colonne : {NEUTRE} ({defaut})')
        verifier(em.psql(base_url, 'essai_neuve', "SELECT count(*) FROM _sqlx_migrations WHERE version = 163 "
                         "AND success AND description = 'ssr flux defaut neutre'") == '1',
                 'migration 163 enregistrée dans _sqlx_migrations (format sqlx du hub Rust)')
        statut, v = appel(h.port, 'POST', '/api/v1/auth/login', corps={'username': 'admin', 'password': ADMIN})
        jeton = v.get('token') if statut == 200 and isinstance(v, dict) else None
        verifier(jeton is not None, f'connexion de l\'administrateur ({statut})')
        statut, v = appel(h.port, 'GET', '/api/v1/ssr', jeton)
        cfg = v.get('config', {}) if isinstance(v, dict) else {}
        verifier(statut == 200 and cfg.get('output_mountpoint') == NEUTRE,
                 f'GET /api/v1/ssr : flux publié = {NEUTRE} ({statut}, {cfg.get("output_mountpoint")!r})')
        # Les fichiers de l'interface ne portent aucun nom de flux : la page n'affiche que la valeur réglée.
        en_dur = []
        for f in sorted((ICI.parent / 'vigie').glob('*.*')):
            if f.suffix in ('.html', '.js', '.css'):
                statut, corps = appel(h.port, 'GET', f'/vigie/{f.name}')
                texte = corps.decode(errors='replace') if isinstance(corps, bytes) else json.dumps(corps)
                if statut == 200 and (NEUTRE in texte or ANCIEN in texte):
                    en_dur.append(f.name)
        verifier(not en_dur, 'aucun fichier Vigie servi n\'écrit de nom de flux SSR en dur ' + str(en_dur))
    finally:
        arreter(h, 'installation neuve')


def mise_a_jour(binaire, base_url, racine):
    print('== 2 : installation déjà en service, mise à jour')
    avant = racine / 'migrations-avant-0163'
    avant.mkdir(parents=True)
    for f in MIGRATIONS.glob('*.sql'):
        if f.name != MIGRATION:
            shutil.copy2(f, avant / f.name)
    verifier(not (avant / MIGRATION).exists() and (MIGRATIONS / MIGRATION).is_file(),
             'dossier des migrations d\'avant 0163 préparé')
    for db, regle in (('essai_ancien', None), ('essai_regle', REGLE)):
        em.psql(base_url, 'postgres', f'CREATE DATABASE {db}')
        h = demarrer(binaire, base_url, db, racine / f'{db}-1', avant)
        try:
            verifier(h.attendre(), f'{db} : le hub d\'avant 0163 démarre')
            verifier(em.psql(base_url, db, 'SELECT output_mountpoint FROM ssr_config WHERE id = 1') == ANCIEN,
                     f'{db} : avant la mise à jour, la ligne a l\'ancien défaut')
            if regle:
                em.psql(base_url, db, f"UPDATE ssr_config SET output_mountpoint = '{regle}' WHERE id = 1")
        finally:
            arreter(h, f'{db}, avant 0163')
        h = demarrer(binaire, base_url, db, racine / f'{db}-2', MIGRATIONS)
        try:
            verifier(h.attendre(), f'{db} : le hub démarre et applique 0163')
            attendu = regle or ANCIEN
            verifier(em.psql(base_url, db, 'SELECT output_mountpoint FROM ssr_config WHERE id = 1') == attendu,
                     f'{db} : la ligne garde sa valeur ({attendu})')
            verifier(em.psql(base_url, db, 'SELECT count(*) FROM ssr_config') == '1', f'{db} : une seule ligne')
            verifier(int(em.psql(base_url, db, 'SELECT max(version) FROM _sqlx_migrations WHERE success')) >= 163,
                     f'{db} : migration 163 appliquée')
            defaut = em.psql(base_url, db, "SELECT column_default FROM information_schema.columns "
                             "WHERE table_name = 'ssr_config' AND column_name = 'output_mountpoint'")
            verifier(defaut.startswith(f"'{NEUTRE}'"), f'{db} : défaut de la colonne changé ({defaut})')
        finally:
            arreter(h, f'{db}, après 0163')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, help='mh-backoffice (compilé avec les assainisseurs)')
    ap.add_argument('--garder', action='store_true', help='garder le dossier de travail')
    args = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    binaire = Path(args.c).resolve()
    racine = Path(tempfile.mkdtemp(prefix='essai-ssr-defaut-'))
    try:
        neuve(binaire, base_url, racine)
        mise_a_jour(binaire, base_url, racine)
    finally:
        if args.garder or em.ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_ssr_defaut : {len(em.ECHECS)} échec(s)')
    return 1 if em.ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
