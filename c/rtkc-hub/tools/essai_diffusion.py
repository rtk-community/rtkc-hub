#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Table fabriquée de 2 000 noms. Deux sources locales, sans simulation de flotte."""
import secrets
import signal
import socket
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from essai_near_bases import preparer, ecr, appel, attendre, connexion, psql, verifier, Source  # noqa: E402


def essais(args, st, racine):
    port, ntrip, _, gen, dc, sortie, caster, hub = preparer(args, st, racine)
    ouverts = []
    mdp = secrets.token_urlsafe(20)

    def ouvrir(mp, cle):
        src = Source(ntrip, mp, cle)
        ouverts.append(src)
        verifier(mp + ' reçue par le caster', 'OK' in src.reponse, src.reponse[:52])

    def verifier_acces():
        with socket.create_connection(('127.0.0.1', ntrip), 5) as client:
            client.sendall(b'GET / HTTP/1.0\r\nUser-Agent: NTRIP essai\r\n\r\n')
            with client.makefile('rb') as reponse:
                table = reponse.read()
                verifier('table de consultation reçue', b'STR;ZZZ;' in table)
                ligne = next((l for l in table.splitlines() if l.startswith(b'STR;OBS;')), b'')
                if ligne:
                    verifier('table publique sans position déclarée', b';Observation;' in ligne
                             and ligne.split(b';')[9:11] == [b'0.0000', b'0.0000'])
                print('Nom technique présent dans la liste publique :', bool(ligne))
        verifier('base en service accessible au compte complet',
                 ecr.servi(ntrip, 'ZZZ', 'complet', mdp)[0])
        verifier('observation réservée au contrôle', ecr.statut(ntrip, 'OBS') in ('401', '403') and
                 ecr.statut(ntrip, 'OBS', 'complet', mdp) in ('401', '403'))

    def arreter():
        for src in ouverts:
            src.fermer()
        ouverts.clear()
        if caster.poll() is None:
            caster.send_signal(signal.SIGTERM)
            caster.wait(timeout=20)

    try:
        hub.attendre(120)
        admin = connexion(port, 'admin', st['admin_password'])
        psql(st['pg_port'], """INSERT INTO bases (mountpoint,origin,state)
             SELECT 'BASE'||lpad(n::text,6,'0'),'local','active' FROM generate_series(1,1999) n""")
        statut, base = appel(port, 'POST', '/api/v1/bases', admin,
                             {'mountpoint': 'ZZZ', 'identifier': 'Active', 'country': 'FRA',
                              'lat': 48.58, 'lon': 7.75, 'state': 'active'})
        verifier('base de fin de liste créée', statut in (200, 201))
        cle = base['source_credentials']['password']
        psql(st['pg_port'], """INSERT INTO settings (key,value) VALUES ('bases:inscription_libre','{"enabled": true}')""")
        statut, obs = appel(port, 'POST', '/api/v1/register', None, {'mountpoint': 'OBS', 'lat': 48.58, 'lon': 7.75})
        verifier('observation créée', statut == 200)
        nouvelle = obs['ntrip']['password']
        auth = gen / 'rover.auth'
        verifier('aucun groupe inutile', 'group:diffusion' not in auth.read_text())
        table = (gen / 'sourcetable.dat').read_text()
        ligne = next((l for l in table.splitlines() if l.startswith('STR;OBS;')), '')
        verifier('entrée technique hors NEAR et sans coordonnées déclarées', ligne.startswith('STR;OBS;Observation;')
                 and 'no-near' in ligne and ligne.split(';')[9:11] == ['0.0000', '0.0000'])
        verifier('la source reste admise', 'OBS:' in (gen / 'source.auth').read_text())
        statut, _ = appel(port, 'POST', '/api/v1/rover-accounts', admin,
                          {'username': 'complet', 'password': mdp, 'all_mounts': True, 'max_sessions': -1})
        verifier('compte créé', statut == 201)
        lignes = auth.read_bytes().splitlines(keepends=True)
        print('Longueur maximale en octets, fin de ligne comprise :', max(map(len, lignes)))
        verifier('lignes inférieures à 8192 octets', max(map(len, lignes)) < 8192)
        groupes = [l.decode().strip().split(':', 2) for l in lignes if l.startswith(b'group:diffusion')]
        noms = [m for _, _, liste in groupes for m in liste.split(',')]
        verifier('groupes distincts', len({g[1] for g in groupes}) == len(groupes) > 1)
        verifier('tous les noms utiles une fois', len(noms) == len(set(noms)) and 'OBS' not in noms and
                 {'ZZZ', 'NEAR', 'NEAR4', *(f'BASE{n:06d}' for n in range(1, 2000))} <= set(noms))
        ouvrir('ZZZ', cle)
        ouvrir('OBS', nouvelle)
        verifier_acces()
        arreter()
        caster = subprocess.Popen([args.caster, '-c', str(gen / 'caster.yaml')], cwd=dc,
                                  env={'PATH': '/usr/bin:/bin'}, stdout=sortie, stderr=subprocess.STDOUT)

        def disponible():
            with socket.socket() as client:
                return client.connect_ex(('127.0.0.1', ntrip)) == 0
        pret = attendre(lambda: disponible() or caster.poll() is not None, 20)
        verifier('démarrage avec la table complète', pret and caster.poll() is None)
        if caster.poll() is not None:
            raise RuntimeError('démarrage du caster refusé')
        ouvrir('ZZZ', cle)
        ouvrir('OBS', nouvelle)
        verifier_acces()
        psql(st['pg_port'], """WITH t AS (INSERT INTO bases(mountpoint,origin,state)
             SELECT 'H'||n,'local','validation' FROM generate_series(1,10) n RETURNING mountpoint)
             INSERT INTO base_attente(mountpoint,apres_position) SELECT mountpoint,true FROM t""")
        statut, v = appel(port, 'POST', '/api/v1/rover-accounts', admin,
                          {'username': 'temoin', 'password': secrets.token_urlsafe(20), 'all_mounts': True})
        verifier('onze observations et synchronisation', statut == 201 and not v.get('caster_error')
                 and 'user:temoin:' in auth.read_text())
        verifier_acces()
        # Longue liste de bases réservées ou en observation : ZZZ, la dernière, est réservée.
        statut, base = appel(port, 'POST', '/api/v1/bases', admin,
                             {'mountpoint': 'LIBRE', 'identifier': 'Libre', 'country': 'FRA',
                              'lat': 48.58, 'lon': 7.75, 'state': 'active'})
        verifier('base ouverte créée', statut in (200, 201))
        psql(st['pg_port'], """INSERT INTO rover_reserved_mounts(mountpoint) SELECT 'RESERVEE'||lpad(n::text,8,'0')
             FROM generate_series(1,499) n UNION ALL SELECT 'ZZZ';
             WITH t AS (INSERT INTO bases(mountpoint,origin,state)
             SELECT 'LONGUE'||n,'local','validation' FROM generate_series(1,300) n RETURNING mountpoint)
             INSERT INTO base_attente(mountpoint,apres_position) SELECT mountpoint,true FROM t""")
        statut, v = appel(port, 'POST', '/api/v1/rover-accounts', admin,
                          {'username': 'temoin2', 'password': secrets.token_urlsafe(20), 'all_mounts': True})
        lignes = auth.read_bytes().splitlines(keepends=True)
        verifier('longue réservation synchronisée', statut == 201 and not v.get('caster_error')
                 and max(map(len, lignes)) < 8192 and sum(l.startswith(b'group:reservees') for l in lignes) > 1)
        arreter()
        caster = subprocess.Popen([args.caster, '-c', str(gen / 'caster.yaml')], cwd=dc,
                                  env={'PATH': '/usr/bin:/bin'}, stdout=sortie, stderr=subprocess.STDOUT)
        pret = attendre(lambda: disponible() or caster.poll() is not None, 20)
        verifier('démarrage avec la longue réservation', pret and caster.poll() is None)
        if caster.poll() is not None:
            raise RuntimeError('démarrage du caster refusé')
        ouvrir('ZZZ', cle)
        ouvrir('OBS', nouvelle)
        ouvrir('LIBRE', base['source_credentials']['password'])
        verifier_acces()
        verifier('dernier groupe réservé, base ouverte sans compte',
                 ecr.statut(ntrip, 'ZZZ') in ('401', '403') and ecr.servi(ntrip, 'LIBRE')[0])
    finally:
        arreter()
        hub.arreter()
        sortie.close()


if __name__ == '__main__':
    ecr.essais = essais
    ecr.main()
