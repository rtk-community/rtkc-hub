#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Import TSV sur grappe jetable, avec trois sources NTRIP fabriquées sur la boucle locale."""
import base64
from contextlib import ExitStack
from pathlib import Path
import os
import secrets
import shutil
import socket
import subprocess as sp
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_sauvegarde_vigie as sv
import essai_vbs_caster as sim

PG = sv.grappe_jetable()
CTL, CASTER = (Path(arg).resolve() for arg in sys.argv[1:])
ENTETE = b'mountpoint\tuser\tpassword\n'


def bases():
    return sv.psql(PG, "SELECT count(*) FROM bases WHERE mountpoint LIKE 'TEST%'", 'essai')


def verifier_source(pile, port, nom, ident, secret):
    s = pile.enter_context(socket.create_connection(('127.0.0.1', port), timeout=5))
    auth = base64.b64encode(f'{ident}:{secret}'.encode()).decode('ascii')
    s.sendall((f'POST /{nom} HTTP/1.1\r\nHost: localhost\r\nNtrip-Version: Ntrip/2.0\r\n'
               f'Authorization: Basic {auth}\r\n\r\n').encode('ascii'))
    with s.makefile('rb') as reponse:
        if not reponse.readline(256).startswith(b'HTTP/1.1 200 '):
            raise AssertionError(f'Connexion refusée pour {nom}')
    s.sendall(sim.trame_rtcm())
    print(nom, 'acceptée avec son identifiant et son mot de passe de départ')


def essai(r):
    etc, run = r / 'etc', r / 'run'
    gen = etc / 'generated'
    gen.mkdir(parents=True)
    run.mkdir()
    ntrip, adm = sim.banc.port_libre(), sim.banc.port_libre()
    st = {'pg_port': PG, 'port_ferme': sim.banc.port_libre(), 'hub_db_password': secrets.token_urlsafe(),
          'jwt_secret': secrets.token_urlsafe(48), 'admin_password': secrets.token_urlsafe(18),
          'mapi_password': secrets.token_urlsafe(18)}
    env = sim.banc.env_hub(st, 'essai', sim.banc.port_libre(), r)
    env.update(CASTER_CONFIG_DIR=str(gen), CASTER_PORT=str(ntrip), CASTER_ADM_PORT=str(adm),
               CASTER_AUTH_HASH='sha512', VBS_MOUNTPOINT='VBS',
               SOURCETABLE_HEADER=str(etc / 'sourcetable.header'), BLOCKLIST_BASE=str(etc / 'blocklist'))
    sv.psql(PG, 'CREATE ROLE hub LOGIN')
    sv.psql(PG, 'CREATE DATABASE essai OWNER hub')
    sp.run([CTL, 'migrate'], env=env, cwd=r, check=True, timeout=120)
    lignes = [(f'TEST{i}', f'antenne{i}', secrets.token_urlsafe(18)) for i in range(1, 4)]
    fichier = ENTETE + b''.join(('\t'.join(x) + '\n').encode() for x in lignes)

    def cli(donnees, code, *options):
        res = sp.run([CTL, 'import-bases', *options], input=donnees, env=env, cwd=r,
                     capture_output=True, timeout=45)
        sortie = res.stdout + res.stderr
        if any(secret.encode() in sortie for _, _, secret in lignes):
            raise AssertionError('Mot de passe affiché')
        if res.returncode != code:
            raise AssertionError(f'import-bases {options}, code {res.returncode} au lieu de {code}')
        return sortie.decode()

    apercu = cli(fichier.replace(b'\n', b'\r\n'), 0)
    assert all(nom in apercu for nom, _, _ in lignes) and bases() == '0'
    assert not (gen / 'source.auth').exists()
    print('Aperçu de trois lignes sans écriture ni mot de passe.')
    for contenu, cause in [(fichier + b'test1\tu\tp\n', 'doublon'), (fichier + b'NEAR\tu\tp\n', 'réservé'),
                           (fichier + b'TEST4\tu\tp:q\n', 'ligne 5'), (fichier + b'TEST4\tu\tp\0z\n', 'ligne 5'),
                           (fichier + b'TEST4\tu\tp;z\n', 'ligne 5'), (ENTETE, 'vide'),
                           (fichier + b'TEST4\tu\t' + b'x' * 2000, 'ligne 5'),
                           (fichier[len(ENTETE):], 'ligne 1')]:
        assert cause in cli(contenu, 1, '--apply').lower()
        assert bases() == '0' and not (gen / 'source.auth').exists()
    print('Huit fichiers refusés en entier.')
    sv.psql(PG, "ALTER TABLE bases ADD CONSTRAINT essai_repousse CHECK (mountpoint <> 'TEST3')", 'essai')
    assert 'annul' in cli(fichier, 1, '--apply').lower() and bases() == '0'
    sv.psql(PG, 'ALTER TABLE bases DROP CONSTRAINT essai_repousse', 'essai')
    print('Refus SQL de la troisième base, annulation de tout le lot.')
    for f in ('sourcetable.header', 'blocklist'):
        shutil.copy(sim.RACINE / 'deploy/caster' / f, etc / f)
    (etc / 'host.auth').write_text('# essai local\n')
    (etc / 'caster.yaml').write_text(sim.CASTER_YAML.format(ntrip=ntrip, adm=adm, etc=etc, run=run))
    sim.entrypoint(r, etc, {'VBS_ENABLE': '0'}, st['mapi_password'])
    local = sp.Popen([CASTER, '-c', gen / 'caster.yaml'], cwd=run, stdout=sp.DEVNULL, stderr=sp.DEVNULL)
    try:
        fin = time.monotonic() + 15
        while True:
            with socket.socket() as test:
                if test.connect_ex(('127.0.0.1', adm)) == 0:
                    break
            if time.monotonic() > fin or local.poll() is not None:
                raise RuntimeError('Le simulateur local ne répond pas')
            time.sleep(.05)
        assert '3 bases' in cli(fichier.rstrip(b'\n'), 0, '--apply') and bases() == '3'
        avant = (gen / 'source.auth').read_bytes()
        assert all(secret.encode() not in avant for _, _, secret in lignes)
        assert 'occupé' in cli(fichier, 1, '--apply').lower()
        assert bases() == '3' and avant == (gen / 'source.auth').read_bytes()
        with ExitStack() as pile:
            for ligne in lignes:
                verifier_source(pile, ntrip, *ligne)
    finally:
        if local.poll() is None:
            local.terminate()
        local.wait(timeout=15)


os.umask(0o077)
with tempfile.TemporaryDirectory(prefix='reprise-bases-') as dossier:
    essai(Path(dossier))
