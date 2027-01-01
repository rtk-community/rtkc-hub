#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Coupures du groupe de processus du seul agent simulé, sur une grappe jetable."""
import argparse
import json
import os
from pathlib import Path
import secrets
import signal
import subprocess
import sys
import tempfile
import time

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
import essai_sauvegarde_vigie as banc  # noqa: E402
from hote_sauvegarde import SERVICES, environnement, passage  # noqa: E402


def interrompre(hub, phase):
    # Instrumenter uniquement la copie temporaire. Le test s'arrête si le
    # point choisi n'est pas atteint, même quand la commande a réussi.
    script = hub / 'deploy/restore.sh'
    agent = hub / 'deploy/host/sauvegarde-vigie.py'
    shell, code = script.read_text(), agent.read_text()
    pause = """python3 -c 'import pathlib,time; pathlib.Path("suspendu").touch(); time.sleep(120)'"""
    if phase == 'arret':
        script.write_text(shell.replace('docker compose $PROFIL stop $SVC\n', 'docker compose $PROFIL stop $SVC\n' + pause + '\n'))
    elif phase == 'pose':
        code_pause = """os.replace(tmp, p)
        if p.name == '.env' and p.parent.resolve() == HUB:
            (HUB / 'suspendu').touch()
            time.sleep(120)"""
        agent.write_text(code.replace('os.replace(tmp, p)', code_pause))
    elif phase == 'echange':
        ligne = next(s for s in shell.splitlines() if '|| abandon "échange des bases refusé' in s)
        script.write_text(shell.replace(ligne, ligne + '\n' + pause))
    elif phase == 'relance':
        (hub / 'interrompre-relance').touch()
    signalement = hub / 'suspendu'
    with subprocess.Popen(['bash', 'deploy/host/rtkc-hub-host.sh', '--sauvegarde'], cwd=hub,
                          env=environnement(hub), stdin=subprocess.DEVNULL, start_new_session=True) as p:
        try:
            fin = time.monotonic() + 90
            while not signalement.exists() and p.poll() is None and time.monotonic() < fin:
                time.sleep(0.02)
            banc.exiger(signalement.exists() and p.poll() is None, 'Étape non atteinte ' + phase)
        finally:
            # La nouvelle session ne contient que le simulateur et ses enfants.
            if p.poll() is None and os.getpgid(p.pid) == p.pid:
                os.killpg(p.pid, signal.SIGKILL)
            p.wait(timeout=10)
            script.write_text(shell)
            agent.write_text(code)
            signalement.unlink(missing_ok=True)
        banc.exiger(p.returncode == -signal.SIGKILL, 'Agent non interrompu')


def exercice(racine, pg, binaire, phase):
    hub = racine / phase
    initial = banc.installer(hub, pg)
    (hub / 'data/wireguard/peers.conf').write_text('# essai\n')
    calibration = hub / 'data/antex/locale.atx'
    calibration.write_text('apres')
    calibration.chmod(0o640)
    mot = secrets.token_urlsafe(24)
    with banc.serveur(binaire, 'test', hub, pg, mot) as c:
        admin = c.connexion('admin', mot)
        banc.psql(pg, "INSERT INTO settings (key, value) VALUES ('essai:reprise', '2')", 'hub')
        sauvegarde = c.demande(admin, 'backup')
        c.tache(admin, sauvegarde, 'backup')
        archive = c.appel('GET', f'{banc.SAUVEGARDES}/{sauvegarde}', admin)
        banc.psql(pg, "UPDATE settings SET value='1' WHERE key='essai:reprise'", 'hub')
        calibration.write_text('avant')
        apercu = c.televerser(admin, archive)
        c.tache(admin, apercu, 'preview')
        c.demande(admin, 'restore', source=apercu, confirm=True)
    env = hub / '.env'
    env.write_text(env.read_text().replace(initial['MAPI_PASSWORD'], 'avant'))
    if phase in ('backoffice', 'caster', 'ginan'):
        (hub / 'refuser-service').write_text(phase)
        passage(hub)
    elif phase == 'autovacuum':
        (hub / 'refuser-service').write_text('caster')
        (hub / 'tenir-autovacuum').touch()
        banc.psql(pg, "ALTER SYSTEM SET autovacuum_naptime='1s'")
        banc.psql(pg, 'SELECT pg_reload_conf()')
        try:
            passage(hub)
        finally:
            banc.psql(pg, 'ALTER SYSTEM RESET autovacuum_naptime')
            banc.psql(pg, 'SELECT pg_reload_conf()')
        # Modèle des jours, échange, retour arrière, puis suppression de la base écartée.
        attendu = ['modele hub_restauration', 'fin hub', 'fin hub', 'suppression hub_restauration']
        vu = (hub / 'autovacuum.log').read_text().splitlines()
        banc.exiger(vu == attendu, f'Nettoyage automatique non tenu, étapes observées {vu}')
    elif phase == 'caster-toujours':
        (hub / 'refuser-service').write_text('caster toujours')
        passage(hub)
    elif phase == 'caster-boucle':
        (hub / 'caster-en-boucle').write_text('0')
        passage(hub)
    else:
        interrompre(hub, phase)
        if phase == 'pose':
            banc.exiger(banc.lire_env(hub)['MAPI_PASSWORD'] == initial['MAPI_PASSWORD']
                        and calibration.read_text() == 'avant', 'La coupure doit suivre la première pose')
            journal = hub / 'data/backup/.vigie/reprise.json'
            banc.exiger(journal.exists() and json.loads(journal.read_text())['phase'] == 'pose',
                        'Phase du journal de reprise')
    passage(hub)
    passage(hub)
    apres = phase in ('echange', 'relance', 'ginan')
    etat = json.loads((hub / 'data/host/sauvegarde.json').read_text())
    tache = etat['task']
    banc.exiger(banc.lire_env(hub)['MAPI_PASSWORD'] == (initial['MAPI_PASSWORD'] if apres else 'avant'),
                'Réglages incohérents')
    banc.exiger(calibration.read_text() == ('apres' if apres else 'avant')
                and calibration.stat().st_mode & 0o777 == 0o640, 'Calibration ou droits perdus')
    banc.exiger(banc.psql(pg, "SELECT value FROM settings WHERE key='essai:reprise'", 'hub') ==
                ('2' if apres else '1'), 'Base incohérente')
    banc.exiger(not banc.psql(pg, "SELECT datname FROM pg_database WHERE datname IN "
                              "('hub_restauration','hub_remplacee')"), 'Base temporaire restante')
    tentatives = (hub / 'services.log').read_text().splitlines().count('up backoffice caster')
    attendu = 2 if phase in ('relance', 'backoffice', 'caster', 'autovacuum', 'caster-toujours',
                              'caster-boucle') else 1
    banc.exiger(tentatives == attendu, 'Nombre de tentatives de redémarrage incorrect')
    banc.exiger(not (hub / 'data/backup/.vigie/reprise.json').exists(), 'Journal de reprise encore actif')
    banc.exiger(tache['state'] == ('done' if apres else 'failed'), 'Résultat de la reprise')
    banc.exiger(tache['error'] == ('' if apres else 'rolled_back'), 'Résultat du retour arrière')
    en_cause = {'ginan': ['ginan'], 'caster-toujours': ['caster']}.get(phase, [])
    banc.exiger(tache['services'] == en_cause, 'Avertissements')
    # Les services arrêtés pour l'échange repartent tous, même quand le caster refuse toujours.
    relances = {s for ligne in (hub / 'services.log').read_text().splitlines()
                if ligne.startswith('up ') for s in ligne.split()[1:]}
    banc.exiger(relances == set(SERVICES), 'Services restés arrêtés')
    if apres:
        avant = next(x for x in etat['nightly'] if x['kind'] == 'before_restore')
        banc.exiger(avant['settings'], 'Réglages absents de la copie de retour')
        with banc.serveur(binaire, 'retour', hub, pg) as c:
            admin = c.connexion('admin', mot)
            ident = c.demande(admin, 'download', source=avant['id'])
            c.tache(admin, ident, 'download')
            fichier = c.appel('GET', f'{banc.SAUVEGARDES}/{ident}', admin)
            with banc.tarfile.open(fileobj=banc.io.BytesIO(fichier)) as tar:
                banc.exiger(tar.extractfile('data/antex/locale.atx').read() == b'avant', 'Réglages non associés')
    print('ok   ', phase, 'état restauré' if apres else 'état précédent')


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--c', type=Path, required=True)
    args = parser.parse_args()
    os.umask(0o077)
    pg = banc.grappe_jetable()
    # Superutilisateur, comme le rôle créé par POSTGRES_USER sur un vrai hub : sans ce droit, PostgreSQL
    # refuse d'arrêter un nettoyage automatique en cours, et la reprise échoue au hasard.
    banc.psql(pg, 'CREATE ROLE hub LOGIN SUPERUSER')
    erreurs = []
    with tempfile.TemporaryDirectory(prefix='reprise-vigie.') as dossier:
        for phase in ('arret', 'pose', 'echange', 'relance', 'backoffice', 'caster', 'autovacuum', 'ginan',
                      'caster-toujours', 'caster-boucle'):
            banc.exiger(banc.grappe_jetable() == pg, 'Changement de grappe')
            banc.psql(pg, 'CREATE DATABASE hub OWNER hub')
            try:
                exercice(Path(dossier), pg, args.c.resolve(), phase)
            except AssertionError as e:
                erreurs.append((phase, str(e)))
                print('échec', phase, str(e))
            finally:
                for base in ('hub', 'hub_restauration', 'hub_remplacee'):
                    banc.psql(pg, 'DROP DATABASE IF EXISTS ' + base + ' WITH (FORCE)')
    banc.exiger(not erreurs, str(erreurs))


if __name__ == '__main__':
    main()
