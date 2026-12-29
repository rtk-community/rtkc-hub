#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Copie de nuit en 0194, téléchargement, import et migration avant l'échange.

tools/base_jetable.sh python3 -I tools/essai_sauvegarde_ancienne.py --c build/mh-backoffice-san
"""
import argparse
import os
import secrets
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
import essai_sauvegarde_vigie as banc  # noqa: E402

NUIT = '20261224-0115'
HISTORIQUE = "SELECT version, success, encode(checksum, 'hex') FROM _sqlx_migrations ORDER BY version"


def copie_ancienne(hub, pg, mdp):
    # Construire le témoin sans la nouvelle sous-commande : le même essai doit
    # reproduire le refus d'une copie de la veille sur une ancienne installation.
    env = banc.configuration(hub, pg, banc.banc.port_libre(), banc.banc.port_libre(), None)
    ancien = hub / 'migrations-0194'
    ancien.mkdir()
    for sql in Path(env['MH_MIGRATIONS_DIR']).glob('*.sql'):
        if int(sql.name.split('_', 1)[0]) <= 194:
            shutil.copyfile(sql, ancien / sql.name)
    ctl = ICI.parent / 'build/mh-hubctl-san'
    for commande in (['migrate'], ['user', 'add', 'hier', 'admin', mdp]):
        subprocess.run([ctl, *commande], env=dict(env, MH_MIGRATIONS_DIR=str(ancien)),
                       cwd=hub, check=True, capture_output=True, timeout=180)
    banc.exiger(banc.psql(pg, 'SELECT max(version) FROM _sqlx_migrations', 'hub') == '194',
                'Le témoin doit précéder la migration de liaison des Stations')
    banc.psql(pg, "INSERT INTO bases (mountpoint, origin, lat, lon) VALUES ('HIER', 'local', 46, 3);"
              " CREATE VIEW vue_ancienne AS SELECT mountpoint FROM bases", 'hub')
    # pg_dump du rôle du Hub doit aussi pouvoir lire cette vue témoin.
    banc.psql(pg, 'ALTER VIEW vue_ancienne OWNER TO hub', 'hub')
    (hub / 'backups').mkdir(exist_ok=True)
    with (hub / 'backups' / f'hub-{NUIT}.sql.gz').open('xb') as f:
        subprocess.run(['pg_dump', '-h', '127.0.0.1', '-p', str(pg), '-U', 'hub', '-d', 'hub',
                        '--no-owner', '-Z', '6'], stdout=f, check=True, timeout=180)


def refuser_historique_incomplet(hub, pg):
    # Un maximum correct ne suffit pas. Ne jamais combler un trou dans un
    # historique importé, ni appliquer quoi que ce soit après une empreinte erronée.
    env = banc.configuration(hub, pg, banc.banc.port_libre(), banc.banc.port_libre(), None)
    banc.psql(pg, 'CREATE DATABASE hub_restauration OWNER hub TEMPLATE hub')
    for alteration in ("UPDATE _sqlx_migrations SET checksum = decode(repeat('00', 48), 'hex') WHERE version=193",
                       'DELETE FROM _sqlx_migrations WHERE version=193'):
        banc.psql(pg, alteration, 'hub_restauration')
        avant = banc.psql(pg, HISTORIQUE, 'hub_restauration')
        r = subprocess.run([ICI.parent / 'build/mh-hubctl-san', 'migrate-restore', 'finish', '194'],
                           env=env, cwd=hub, capture_output=True, timeout=60)
        banc.exiger(r.returncode == 1 and banc.psql(pg, HISTORIQUE, 'hub_restauration') == avant,
                    'Une incohérence doit arrêter la migration avant toute écriture')
    banc.psql(pg, 'DROP DATABASE hub_restauration')


def essai(hub, pg, binaire):
    ancien, actuel = secrets.token_urlsafe(24), secrets.token_urlsafe(24)
    banc.installer(hub, pg)
    (hub / 'data/wireguard/peers.conf').write_text('# Pairs simulés\n')
    copie_ancienne(hub, pg, ancien)
    refuser_historique_incomplet(hub, pg)
    banc.exiger(banc.grappe_jetable() == pg, 'Changement de grappe')
    banc.psql(pg, 'DROP DATABASE hub')
    banc.psql(pg, 'CREATE DATABASE hub OWNER hub')
    with banc.serveur(binaire, 'actuel', hub, pg, actuel) as client:
        admin = client.connexion('admin', actuel)
        local = banc.psql(pg, HISTORIQUE, 'hub')
        banc.exiger(int(local.splitlines()[-1].split('|')[0]) >= 196, 'Migrations locales incomplètes')
        apercu = client.demande(admin, 'preview', source=NUIT)
        t = client.tache(admin, apercu, 'preview')
        banc.exiger(t.get('upgrade') and t['metadata']['migration'] == 194, 'Aperçu de la copie de nuit')
        telechargement = client.demande(admin, 'download', source=NUIT)
        client.tache(admin, telechargement, 'download')
        archive = client.appel('GET', f'{banc.SAUVEGARDES}/{telechargement}', admin)
        apercu = client.televerser(admin, archive)
        t = client.tache(admin, apercu, 'preview')
        banc.exiger(t.get('upgrade') and t['metadata']['migration'] == 194, 'Aperçu de la copie importée')
        client.appel('GET', '/api/v1/bases/HIER', admin, codes=(404,))
        restauration = client.demande(admin, 'restore', source=apercu, confirm=True)
    # Résidu d'une préparation interrompue avant le journal de reprise.
    banc.psql(pg, 'CREATE DATABASE hub_restauration OWNER hub')
    banc.hote.passage(hub)
    # Contrôler avant le redémarrage : les migrations ordinaires du Hub ne
    # doivent pas pouvoir masquer une migration oubliée par la restauration.
    banc.exiger(banc.psql(pg, HISTORIQUE, 'hub') == local, 'Historique restauré différent du schéma local')
    banc.exiger(banc.psql(pg, "SELECT to_regclass('station_cles') IS NOT NULL AND "
                          "to_regclass('vue_ancienne') IS NULL", 'hub') == 't',
                'Seul le schéma des migrations locales doit être présent')
    with banc.serveur(binaire, 'retour', hub, pg) as client:
        admin = client.connexion('hier', ancien)
        client.tache(admin, restauration, 'restore')
        point = client.appel('GET', '/api/v1/bases/HIER', admin)
        banc.exiger(point['mountpoint'] == 'HIER' and point['lat'] == 46, 'Base HIER non retrouvée')
    print('Copie de nuit et import depuis 0194, migration avant redémarrage, compte et base retrouvés.')


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--c', type=Path, default=ICI.parent / 'build/mh-backoffice-san')
    args = parser.parse_args()
    os.umask(0o077)
    pg = banc.grappe_jetable()
    # Superutilisateur, comme le rôle créé par POSTGRES_USER sur un vrai hub : sans ce droit, PostgreSQL
    # refuse d'arrêter un nettoyage automatique en cours, et la reprise échoue au hasard.
    banc.psql(pg, 'CREATE ROLE hub LOGIN SUPERUSER')
    banc.psql(pg, 'CREATE DATABASE hub OWNER hub')
    with tempfile.TemporaryDirectory(prefix='sauvegarde-ancienne.') as dossier:
        essai(Path(dossier) / 'hub', pg, args.c.resolve())


if __name__ == '__main__':
    main()
