#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Crée la base de mesure de la carte de densité (docs/hub-c/densite-rapide.md).

Sur la base PostgreSQL désignée par MH_PUB_DB_URL (une base jetable, tools/base_jetable.sh) : crée
la base DB, la fait migrer par le hub (mh-backoffice, démarré puis arrêté), puis la remplit avec
tools/base_densite.sql (30 jours, 60 000 sessions, 1,5 million de positions GGA, toutes fictives ;
--sessions pour une base plus petite).
Rien ne sort de la machine.

  tools/base_densite.py --c build/mh-backoffice --db banc_densite
"""
import argparse
import os
import subprocess
import sys
import shutil
import tempfile
import urllib.parse
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402

ICI = Path(__file__).resolve().parent.parent


def migrer(binaire, base_url, db, extra=None):
    """Crée la base db et la fait migrer par le hub (démarré puis arrêté)."""
    socle.psql(base_url, 'postgres', f'CREATE DATABASE {db}')
    racine = Path(tempfile.mkdtemp(prefix='base-densite-'))
    try:
        h = socle.Hub(Path(binaire).resolve(), base_url, db, racine / 'hub',
                      {'ADMIN_PASSWORD': 'MotDePasseAdminFactice-0001', **(extra or {})})
        try:
            if not h.attendre():
                sys.exit('base_densite : le hub ne démarre pas :\n' + h.texte())
        finally:
            h.arreter()
    finally:
        shutil.rmtree(racine, ignore_errors=True)


def remplir(base_url, db, sessions=60000):
    """Remplit la base db (déjà migrée) avec tools/base_densite.sql."""
    u = urllib.parse.urlsplit(base_url)
    r = subprocess.run([str(socle.pg_bin() / 'psql'), '-X', '-q', '-h', u.hostname, '-p', str(u.port), '-U', u.username,
                        '-d', db, '-v', 'ON_ERROR_STOP=1', '-v', f'sessions={int(sessions)}',
                        '-f', str(ICI / 'tools' / 'base_densite.sql')], capture_output=True, timeout=1800)
    if r.returncode != 0:
        sys.exit('base_densite : ' + r.stderr.decode(errors='replace'))
    n = socle.psql(base_url, db, "SELECT (SELECT count(*) FROM sessions WHERE caster_id < 0) || ' sessions, '"
                   " || (SELECT count(*) FROM gga_points) || ' positions'")
    print(f'base_densite : {db} : {n}', flush=True)


def creer(binaire, base_url, db, sessions=60000, extra=None):
    migrer(binaire, base_url, db, extra)
    remplir(base_url, db, sessions)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, help='mh-backoffice (fait les migrations)')
    ap.add_argument('--db', default='banc_densite')
    ap.add_argument('--sessions', type=int, default=60000)
    args = ap.parse_args()
    creer(args.c, os.environ['MH_PUB_DB_URL'], args.db, args.sessions)


if __name__ == '__main__':
    main()
