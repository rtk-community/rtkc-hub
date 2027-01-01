#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Hôte local de l'essai de sauvegarde. Aucun service Docker ni socket de la machine.

Le chemin de recherche du service contient exclusivement les outils nécessaires à la
copie et le substitut ci-dessous. Même absent ou non exécutable, ce dernier ne peut
pas faire place au vrai client Docker. Les deux contrôleurs C lisent leur entrée
standard et PostgreSQL est celui de tools/base_jetable.sh.
"""
import base64
import os
import re
import secrets
import shlex
import shutil
import subprocess
import sys
import time
from pathlib import Path

ICI = Path(__file__).resolve()
DEPOT = ICI.parents[3]
BUILD = ICI.parents[1] / 'build'
SERVICES = ('backoffice', 'qc', 'transform', 'ppp', 'ssr', 'vbsd', 'host', 'caster', 'ginan')
ISOLATION = ['run', '--rm', '-i', '--network=none', '--read-only', '--cap-drop=ALL',
             '--security-opt=no-new-privileges', '--memory=256m', 'rtkc-hub/hub:local']


def tenir_autovacuum(pg_port, pg_bin, ordre):
    """Un nettoyage automatique tient chaque base visée quand l'agent la libère, comme il peut arriver seul."""
    def sql(base, texte):
        return subprocess.run([Path(pg_bin) / 'psql', '-XAtq', '-h', '127.0.0.1', '-p', str(pg_port), '-U', 'postgres',
                               '-d', base, '-v', 'ON_ERROR_STOP=1', '-c', texte], check=True, timeout=60,
                              stdout=subprocess.PIPE, text=True).stdout.split()

    if 'pg_terminate_backend' in ordre:
        base, etape = 'hub', 'fin'
    else:
        cible = re.fullmatch(r'DROP DATABASE (IF EXISTS )?(hub_restauration|hub_remplacee) WITH \(FORCE\);?', ordre)
        if not cible:
            sys.exit('Suppression inattendue lors de la reprise')
        base, etape = cible[2], 'suppression' if cible[1] else 'modele'
    if not sql('postgres', f"SELECT 1 FROM pg_database WHERE datname='{base}'"):
        return
    sql(base, 'CREATE TABLE IF NOT EXISTS essai_autovacuum WITH (autovacuum_vacuum_cost_delay=100, '
              'autovacuum_vacuum_cost_limit=1) AS SELECT generate_series(1, 200000)')
    fin = time.monotonic() + 60
    while not sql('postgres', "SELECT 1 FROM pg_stat_activity WHERE backend_type='autovacuum worker' "
                              f"AND datname='{base}'"):
        if time.monotonic() > fin:
            sys.exit('Aucun nettoyage automatique en cours')
        time.sleep(0.02)
    with Path('autovacuum.log').open('a') as log:
        print(etape, base, file=log)


def docker(pg_port, pg_bin, args):
    if args[:2] == ['compose', '--env-file']:
        chemin = Path(args[2])
        if (chemin.parent.parent != Path.cwd() / 'data/backup/.vigie' or chemin.name != '.env'
                or not chemin.parent.name.startswith('avant-restauration-') or not chemin.is_file()):
            sys.exit('Le retour arrière doit reprendre les réglages précédents')
        args = ['compose', *args[3:]]
    if args[:len(ISOLATION)] == ISOLATION:
        commande = args[len(ISOLATION):]
        if (len(commande) == 3 and commande[0] == '/usr/local/bin/mh-sauvegarde'
                and re.fullmatch(r'[0-9.]+(?:-rc\.[0-9]+)?', commande[1]) and commande[2].isdigit()):
            os.execv(BUILD / 'mh-sauvegarde', commande)
        if (len(commande) == 2 and commande[0] == '/usr/local/bin/mh-sauvegarde-sql'
                and commande[1] in ('--inventaire', '--donnees', '--jours')):
            os.execv(BUILD / 'mh-sauvegarde-sql', commande)
    if (args[:6] == ['compose', 'exec', '-T', 'backoffice', '/usr/local/bin/hubctl', 'migrate-restore']
            and len(args) == 8 and args[6] in ('prepare', 'finish') and args[7].isdigit()):
        migrations = ICI.parents[1] / 'migrations'
        if not migrations.is_dir():
            migrations = DEPOT / 'crates/hub/migrations'
        env = dict(os.environ, MH_MIGRATIONS_DIR=str(migrations), JWT_SECRET=secrets.token_hex(32),
                   MAPI_PASSWORD=secrets.token_hex(16),
                   DATABASE_URL=f'postgres://hub@127.0.0.1:{pg_port}/hub?gssencmode=disable')
        os.execve(BUILD / 'mh-hubctl-san', args[4:], env)
    if args[:4] == ['compose', 'exec', '-T', 'db'] and len(args) > 4:
        outil, options = args[4], args[5:]
        if args[4:] == ['sh', '-c', 'df -Pk "$PGDATA"']:
            disponible = 1 if (Path.cwd() / 'volume-plein').exists() else 10239900
            print(f'volume 10240000 100 {disponible} 1% /base-factice')
            return
        if outil in ('pg_dump', 'psql', 'pg_isready'):
            # L'adresse et le rôle du serveur local restent imposés par l'essai.
            if any(s.startswith(('-h', '-p', '--host', '--port', '--dbname', '--username')) for s in options):
                sys.exit('Changement de connexion PostgreSQL interdit')
            if '-U' not in options or options[options.index('-U') + 1:][:1] != ['hub']:
                sys.exit('Rôle PostgreSQL inattendu')
            for i, option in enumerate(options):
                if option == '-d' and options[i + 1] not in ('hub', 'postgres', 'hub_restauration'):
                    sys.exit('Base de données inattendue')
            chemin = Path(pg_bin) / outil
            if outil == 'psql' and (Path.cwd() / 'refuser-echange').exists() and any(
                    'ALTER DATABASE hub RENAME' in arg for arg in options):
                sys.exit('Refus simulé de la transaction')
            if outil == 'psql' and Path('tenir-autovacuum').exists():
                for ordre in options:
                    if 'pg_terminate_backend' in ordre or 'WITH (FORCE)' in ordre:
                        tenir_autovacuum(pg_port, pg_bin, ordre)
            os.execv(chemin, [str(chemin), '-h', '127.0.0.1', '-p', str(pg_port), *options])
    boucle = Path('caster-en-boucle')
    if args == ['compose', 'ps', '-aq', 'caster']:
        print('conteneur-caster')
        return
    if (args[:2] == ['inspect', '-f'] and args[3:] == ['conteneur-caster']
            and args[2] == '{{.State.Status}} {{.RestartCount}} {{.State.StartedAt}}'):
        # Un caster qui s'arrête aussitôt : en marche à chaque lecture, mais relancé entre deux.
        essais = int(boucle.read_text()) + 1 if boucle.exists() else 0
        if essais:
            boucle.write_text(str(essais))
        print('running', essais, '2026-11-18T03:15:00Z')
        return
    # Le moteur du VBS est installé, sous son propre profil : sans lui, Docker ne connaît pas ce service.
    moteur = args[1:3] == ['--profile', 'vbs-moteur']
    if moteur:
        args = ['compose', *args[3:]]
    if moteur and args == ['compose', 'ps', '-aq', 'vbsd']:
        print('conteneur-vbsd')
        return
    if args == ['compose', 'config', '--services']:
        print('db', *(s for s in SERVICES if moteur or s != 'vbsd'), sep='\n')
        return
    if 'vbsd' in args and not moteur:
        sys.exit('no such service: vbsd')
    for debut in (['compose', 'stop'], ['compose', 'start'], ['compose', 'up', '-d', '--no-deps', '--wait', '--wait-timeout', '180']):
        if args[:len(debut)] == debut and args[len(debut):] and set(args[len(debut):]) <= set(SERVICES):
            services = args[len(debut):]
            with Path('services.log').open('a') as log:
                print(args[1], *services, file=log)
            if args[1] == 'up' and Path('interrompre-relance').exists():
                Path('interrompre-relance').unlink()
                Path('suspendu').touch()
                time.sleep(120)
            if args == ['compose', 'stop', 'backoffice', 'caster']:
                boucle.unlink(missing_ok=True)  # Retour arrière : les anciens réglages conviennent.
            refus = Path('refuser-service')
            vise, _, toujours = refus.read_text().partition(' ') if refus.exists() else ('', '', '')
            if args[1] == 'up' and vise in services:
                if not toujours:
                    refus.unlink()
                sys.exit(1)
            return
    sys.exit('Appel non prévu du substitut Docker')


def preparer(hub_dir: Path, pg_port: int, base: str):
    attendu = f'postgres://postgres@127.0.0.1:{pg_port}/postgres?gssencmode=disable'
    if base != 'hub' or not 20000 <= pg_port < 40000 or os.environ.get('MH_PUB_DB_URL') != attendu:
        raise ValueError('Utiliser la grappe PostgreSQL du banc temporaire')
    for nom in ('deploy/git-depot.sh', 'deploy/restore.sh', 'deploy/host/rtkc-hub-host.sh',
                'deploy/host/write-host-report.py', 'deploy/reserve_disque.py', 'docker-compose.yml', '.env.example', 'c/rtkc-hub/VERSION'):
        cible = hub_dir / nom
        cible.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy(DEPOT / nom, cible)
    # Réserve du disque sans plancher : le résultat ne dépend pas de la place qui reste sur la machine.
    regle = Path('c/rtkc-hub/src/disque_reserve.h')
    texte, n = re.subn(r'^(#define MH_RESERVE_(?:MIN|MAX)_GO) \d+$', r'\1 0', (DEPOT / regle).read_text(), flags=re.M)
    if n != 2:
        raise RuntimeError('Réserve du disque de l’hôte simulé à revoir')
    (hub_dir / regle).parent.mkdir(parents=True, exist_ok=True)
    (hub_dir / regle).write_text(texte)
    script = Path('deploy/host/sauvegarde-vigie.py')
    contenu = (DEPOT / script).read_text()
    for avant, apres in (("WG = Path('/etc/wireguard')", "WG = HUB / 'wg-factice'"),
                         ('OBSERVATION = 10\n', 'OBSERVATION = 0.1\n'),
                         ('uid = 10001 if os.getuid() == 0 else os.getuid()', 'uid = os.getuid()')):
        if contenu.count(avant) != 1:
            raise RuntimeError('Adaptation de l’hôte simulé à revoir')
        contenu = contenu.replace(avant, apres)
    if '/etc/wireguard' in contenu:
        raise RuntimeError('Un chemin WireGuard de la machine subsiste')
    (hub_dir / script).write_text(contenu)
    wg = hub_dir / 'wg-factice'
    wg.mkdir(mode=0o700)
    cle = base64.b64encode(secrets.token_bytes(32)) + b'\n'
    (wg / 'hub-server.key').write_bytes(cle)
    (wg / 'wghub.base').write_bytes(b'[Interface]\nAddress = 10.88.0.1/24\nListenPort = 51820\nPrivateKey = ' + cle)

    # Le même choix de version que base_jetable.sh, sans passer par pg_wrapper.
    if os.environ.get('PG_BIN'):
        pg_bin = Path(os.environ['PG_BIN']).resolve()
    else:
        pg_bin = max((p for p in Path('/usr/lib/postgresql').glob('*/bin') if p.parent.name.isdigit()),
                     key=lambda p: int(p.parent.name))
    outils = hub_dir / 'outils-simules'
    outils.mkdir(mode=0o700)
    for nom in ('bash', 'python3', 'dirname', 'mkdir', 'flock', 'gzip', 'gunzip', 'tar', 'tail', 'grep',
                'tr', 'touch', 'date', 'rm', 'mv', 'cp', 'chmod', 'cat', 'du', 'df', 'stat', 'awk', 'sed'):
        chemin = shutil.which(nom, path='/usr/bin:/bin')
        if not chemin:
            raise RuntimeError(f'Outil absent du banc ({nom})')
        (outils / nom).symlink_to(chemin)
    substitut = outils / 'docker'
    commande = shlex.join([sys.executable, '-I', str(ICI), str(pg_port), str(pg_bin)])
    substitut.write_text(f'#!/bin/bash\nexec {commande} "$@"\n')
    substitut.chmod(0o700)


def environnement(hub_dir: Path):
    return {'HUB_DIR': str(hub_dir), 'HOME': str(hub_dir), 'PATH': str(hub_dir / 'outils-simules'),
           'LANG': 'C.UTF-8', 'PGGSSENCMODE': 'disable', 'DOCKER_HOST': 'unix:///dev/null'}


def passage(hub_dir: Path):
    env = environnement(hub_dir)
    subprocess.run(['bash', 'deploy/host/rtkc-hub-host.sh', '--sauvegarde'], cwd=hub_dir, env=env,
                   stdin=subprocess.DEVNULL, timeout=300, check=True)


if __name__ == '__main__':
    docker(int(sys.argv[1]), sys.argv[2], sys.argv[3:])
