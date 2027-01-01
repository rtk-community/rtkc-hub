#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Le back-office reste joignable (src/places.c, src/server.c), sur 127.0.0.1.

Lance le hub C seul sur une base PostgreSQL jetable (tools/base_jetable.sh), avec une limite et un délai
courts (HUB_MAX_CONNECTIONS_PER_IP, HUB_REQUEST_TIMEOUT_S) et la limite souple de descripteurs d'un Docker
récent (1024), puis vérifie :

  1. une adresse garde au plus sa part des connexions ; les autres adresses et la machine elle-même
     (sonde de santé) sont servies pendant ce temps ; ses places reviennent quand elle ferme ;
  2. derrière le frontal déclaré, chaque visiteur a sa propre part, et une réponse 429 le lui dit ;
  3. une requête incomplète est fermée au bout du délai, en clair comme en TLS ; une connexion au repos
     entre deux requêtes reste ouverte ;
  4. un envoi et un téléchargement plus longs que le délai, mais qui avancent, vont au bout ;
  5. la machine elle-même est servie quand toutes les places communes sont prises, et les descripteurs de
     fichier du service suffisent à ces places (docker-compose.yml) ;
  6. dans un conteneur, la passerelle de Docker porte à la fois la machine (tunnel SSH) et les visiteurs
     d'un mandataire installé sur elle : ces visiteurs ne se partagent pas la part d'une seule adresse, et
     n'ont pas les places gardées à la machine (réseau et conteneur simulés dans un espace de noms privé).

  tools/base_jetable.sh python3 -I tools/essai_places.py [--c build/mh-backoffice-san]

Code de sortie : 0 si tout passe, 1 sinon.
"""
import argparse
import json
import os
import re
import resource
import secrets
import select
import shlex
import shutil
import socket
import ssl
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI.parent / 'banc'))
sys.path.insert(1, str(ICI))
import banc  # noqa: E402
import verif_cadre  # noqa: E402

PART = 20      # HUB_MAX_CONNECTIONS_PER_IP de l'essai
DELAI = 5      # HUB_REQUEST_TIMEOUT_S de l'essai
PLACES = 4096  # valeur de HUB_MAX_CONNECTIONS par défaut
FRONTAL = '127.0.0.9'
PASSERELLE = '172.17.0.1'
SANTE = b'GET /health HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n'
# Requête en cours : le corps annoncé n'est pas encore envoyé.
ATTENTE = (b'POST /api/v1/auth/login HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Type: application/json\r\n'
           b'Content-Length: 2\r\n\r\n')
echecs = []
passes = 0


def verifier(nom, ok, detail=''):
    global passes
    print(f"  {'ok   ' if ok else 'ÉCHEC'} {nom}" + (f' : {detail}' if detail else ''))
    if ok:
        passes += 1
    else:
        echecs.append(nom)


def ouvrir(port, adresse, tls=False):
    s = socket.create_connection(('127.0.0.1', port), timeout=20, source_address=(adresse, 0))
    if tls:
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
        ctx.minimum_version = ssl.TLSVersion.TLSv1_2
        ctx.check_hostname = False
        ctx.verify_mode = ssl.CERT_NONE
        s = ctx.wrap_socket(s)
    return s


def lire(s, delai=20):
    """Une réponse (statut, corps) ; (0, b'') si la connexion se ferme sans réponse."""
    s.settimeout(delai)
    rep = b''
    try:
        while b'\r\n\r\n' not in rep:
            x = s.recv(65536)
            if not x:
                return 0, b''
            rep += x
        tete, _, corps = rep.partition(b'\r\n\r\n')
        m = re.search(rb'\r\ncontent-length: *(\d+)', tete, re.I)
        while len(corps) < int(m.group(1) if m else 0):
            x = s.recv(65536)
            if not x:
                break
            corps += x
        return int(tete.split(b' ', 2)[1]), corps
    except OSError:
        return 0, b''


def lanceur(racine, limite, *commande):
    """Le hub avec une limite de descripteurs, sans hériter de celle de cet essai."""
    f = racine / 'lanceur.sh'
    f.write_text(f'#!/bin/sh\nulimit {limite}\nexec {shlex.join(map(str, commande))}\n')
    f.chmod(0o700)
    return f


def sante(port, adresse, tetes=b''):
    try:
        with ouvrir(port, adresse) as s:
            s.sendall(SANTE[:-2] + tetes + b'\r\n')
            return lire(s)[0]
    except OSError:
        return 0


def visiteur(port, mandataire, adresse, requete=SANTE):
    """Requête d'un visiteur, relayée par `mandataire`."""
    s = ouvrir(port, mandataire)
    s.sendall(requete[:-2] + b'X-Forwarded-For: ' + adresse + b'\r\n\r\n')
    return s


def ouvertes(clients):
    """Connexions que le hub garde ouvertes (les autres sont fermées sans rien envoyer)."""
    time.sleep(1)
    lisibles = select.poll()
    for s in clients:
        lisibles.register(s, select.POLLIN)
    return len(clients) - len(lisibles.poll(0))


def fermer(clients):
    for s in clients:
        s.close()
    clients.clear()


def duree_fermeture(s, bout, limite):
    """Envoie `bout` toutes les demi-secondes ; (durée avant la fin, statut reçu ou 0)."""
    t = time.monotonic()
    s.settimeout(0.5)
    while time.monotonic() - t < limite:
        try:
            s.sendall(bout)
            x = s.recv(4096)
            return time.monotonic() - t, int(x.split()[1]) if x.startswith(b'HTTP/') else 0
        except TimeoutError:
            continue
        except OSError:
            return time.monotonic() - t, 0
    return limite, -1


def essai_part(port):
    print('1. Part de chaque adresse')
    # `clients` au-delà de la part, sans rien demander : le délai de la tête est plus long que ce contrôle.
    clients = [ouvrir(port, '127.0.0.2') for _ in range(3 * PART)]
    n = ouvertes(clients)
    verifier('une adresse garde au plus sa part', n == PART, f'{n} gardées sur {len(clients)}, part {PART}')
    verifier('une autre adresse est servie', sante(port, '127.0.0.3') == 200)
    locales = [ouvrir(port, '127.0.0.1') for _ in range(2 * PART)]
    verifier('la machine elle-même n\'a pas de limite', ouvertes(locales) == len(locales))
    verifier('la sonde de santé est servie', sante(port, '127.0.0.1') == 200)
    fermer(locales)
    fermer(clients)
    time.sleep(0.5)
    verifier('les places reviennent', sante(port, '127.0.0.2') == 200)


def essai_frontal(port):
    print('2. Visiteurs derrière le frontal')
    un = [visiteur(port, FRONTAL, b'203.0.113.5', ATTENTE) for _ in range(PART)]
    verifier('les requêtes d\'un visiteur sont gardées jusqu\'à sa part', ouvertes(un) == PART)
    s = visiteur(port, FRONTAL, b'203.0.113.5')
    statut, corps = lire(s)
    s.close()
    try:
        code = json.loads(corps).get('code')
    except ValueError:
        code = None
    verifier('au-delà : 429 et une explication', (statut, code) == (429, 'too_many_connections'), f'{statut} {code}')
    autres = [visiteur(port, FRONTAL, f'198.51.100.{i}'.encode()) for i in range(1, PART + 10)]
    verifier('les autres visiteurs sont servis', all(lire(s)[0] == 200 for s in autres))
    # Même connexion du frontal, reprise pour un autre visiteur : la place suit le visiteur.
    s = autres[0]
    s.sendall(SANTE[:-2] + b'X-Forwarded-For: 203.0.113.5\r\n\r\n')
    verifier('la part suit le visiteur, pas la connexion du frontal', lire(s)[0] == 429)
    for s in un:
        s.sendall(b'{}')
    verifier('les requêtes en cours finissent', all(lire(s)[0] in (400, 422) for s in un))
    verifier('les places reviennent dès la réponse', sante(port, FRONTAL, b'X-Forwarded-For: 203.0.113.5\r\n') == 200)
    fermer(un)
    fermer(autres)
    # Adresse illisible : la requête compte au nom du frontal ; sans en-tête, elle est la sienne et n'est pas comptée.
    un = [visiteur(port, FRONTAL, b'inconnue', ATTENTE) for _ in range(PART)]
    time.sleep(0.5)
    verifier('adresse illisible : une part, au nom du frontal', sante(port, FRONTAL, b'X-Forwarded-For: ?\r\n') == 429)
    verifier('les visiteurs et le frontal lui-même sont servis',
             [sante(port, FRONTAL, t) for t in (b'X-Forwarded-For: 203.0.113.5\r\n', b'')] == [200, 200])
    fermer(un)


def essai_delais(port, port_tls):
    print('3. Délai des requêtes')
    for nom, p, tls in (('en clair', port, False), ('en TLS', port_tls, True)):
        s = ouvrir(p, '127.0.0.4', tls)
        s.sendall(b'GET /health HTTP/1.1\r\nHost: 127.0.0.1\r\nX-Essai: ')
        d, _ = duree_fermeture(s, b'a', 4 * DELAI)
        s.close()
        verifier(f'requête incomplète fermée au bout du délai, {nom}', DELAI - 1 <= d < 2 * DELAI, f'{d:.1f} s')
    s = ouvrir(port, '127.0.0.4')
    s.sendall(b'POST /api/v1/auth/login HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Type: application/json\r\n'
              b'Content-Length: 500\r\n\r\n')
    d, statut = duree_fermeture(s, b' ', 4 * DELAI)
    s.close()
    verifier('corps incomplet : 408 au bout du délai', DELAI - 1 <= d < 2 * DELAI and statut == 408,
             f'{d:.1f} s, {statut}')
    s = ouvrir(port, '127.0.0.4')
    s.sendall(SANTE)
    premier = lire(s)[0]
    time.sleep(DELAI + 2)
    s.sendall(SANTE)
    verifier('connexion au repos gardée entre deux requêtes', (premier, lire(s)[0]) == (200, 200))
    s.close()


def essai_longs(port):
    print('4. Envoi et téléchargement longs')
    taille = 120 * 1024
    s = ouvrir(port, '127.0.0.5')
    s.sendall(b'POST /api/v1/auth/login HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Type: application/json\r\n'
              b'Content-Length: %d\r\n\r\n' % taille)
    t = time.monotonic()
    for _ in range(12):
        s.sendall(b' ' * (taille // 12))
        time.sleep(DELAI / 6)
    statut = lire(s)[0]
    verifier('un envoi qui avance va au bout', statut == 400 and time.monotonic() - t > DELAI,
             f'{statut} après {time.monotonic() - t:.1f} s')
    s.close()
    s = socket.socket()
    s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 16384)
    s.bind(('127.0.0.5', 0))
    s.connect(('127.0.0.1', port))
    s.sendall(b'GET /vigie/polices/IBMPlexSans-variable.ttf HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n')
    s.settimeout(20)
    t, n, tete = time.monotonic(), 0, b''
    while True:
        x = s.recv(16384)
        if not x:
            break
        n += len(x)
        if len(tete) < 4096:
            tete += x
        time.sleep(0.25)
    m = re.search(rb'\r\ncontent-length: *(\d+)', tete, re.I)
    attendu = int(m.group(1)) if m else 1 << 60
    verifier('un téléchargement lent va au bout', n > attendu and time.monotonic() - t > DELAI,
             f'{n} octets en {time.monotonic() - t:.1f} s')
    s.close()


def essai_plein(port):
    print('5. Toutes les places communes prises')
    clients = []
    try:
        # Chaque adresse reste dans sa part ; le délai de la tête ferme les premières connexions, d'où
        # une requête complète sur chacune : une connexion au repos est gardée.
        for i in range(PLACES // PART + 2):
            for _ in range(PART):
                s = ouvrir(port, f'127.0.{2 + i // 200}.{1 + i % 200}')
                clients.append(s)
                try:
                    s.sendall(b'GET /robots.txt HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n')
                except OSError:
                    pass
        pleines = sante(port, '127.0.0.3')
        verifier('les places communes sont bien prises', pleines == 0, f'{len(clients)} connexions, réponse {pleines}')
        verifier('la sonde de santé garde une place', sante(port, '127.0.0.1') == 200)
    finally:
        fermer(clients)
    time.sleep(2)
    verifier('le hub sert de nouveau tout le monde', sante(port, '127.0.0.3') == 200)
    service = re.search(r'\n  backoffice:\n(.*?)\n  \w', (ICI.parents[2] / 'docker-compose.yml').read_text(), re.S)
    m = re.search(r'\n    ulimits:\n      nofile: \{ soft: (\d+), hard: (\d+) \}\n', service.group(1))
    verifier('le service a assez de descripteurs', m is not None and min(map(int, m.groups())) >= PLACES + 512)


def reseau_docker():
    """Ce que voit un conteneur : une carte reliée à 172.17.0.0/16, route par défaut par la passerelle."""
    for c in ('link set lo up', 'link add mhd0 type veth peer name mhd1', 'addr add 172.17.0.2/16 dev mhd0',
              'link set mhd0 up', 'link set mhd1 up', f'route add default via {PASSERELLE}',
              f'addr add {PASSERELLE}/32 dev lo'):  # l'adresse d'où l'essai se présente
        verif_cadre.sh('ip', *c.split())


def essai_passerelle(args, st, racine, conteneur):
    """Hub dans un conteneur simulé, 300 places (600 descripteurs), pour les remplir vite."""
    env = {'HUB_MAX_CONNECTIONS_PER_IP': str(PART), 'DATABASE_URL':
           f"postgres://hub@/essai?host={os.environ['MH_PUB_DB_DOSSIER']}&port={st['pg_port']}"}
    commande = lanceur(racine, '-n 600', '/usr/sbin/chroot', conteneur, Path(args.c).resolve())

    def hub(nom, mandataires):
        port = banc.port_libre()
        h = banc.Hub(nom, commande, banc.env_hub(st, 'essai', port, racine), port, racine,
                     extra_env=dict(env, HUB_TRUSTED_PROXIES=mandataires))
        h.attendre(120)
        return h, port
    print('6. Passerelle de Docker, mandataire non déclaré (127.0.0.1 ne le désigne pas)')
    clients = []
    h, port = hub('passerelle', '127.0.0.1')
    try:
        clients += [visiteur(port, PASSERELLE, f'198.51.100.{i}'.encode(), ATTENTE) for i in range(1, 2 * PART + 1)]
        n = ouvertes(clients)
        verifier('ses visiteurs ne se partagent pas une seule part', n == len(clients), f'{n} sur {len(clients)}')
        verifier('le tunnel SSH est servi', sante(port, PASSERELLE) == 200)
        for i in range(300 // PART):
            for _ in range(PART + 1):
                clients.append(ouvrir(port, f'127.0.2.{1 + i}'))
                try:
                    clients[-1].sendall(SANTE)
                except OSError:
                    pass
        verifier('les places communes sont bien prises', sante(port, '127.0.0.3') == 0)
        s = visiteur(port, PASSERELLE, b'198.51.100.99')
        statut = lire(s)[0]
        verifier('les places gardées ne sont pas pour les visiteurs', (statut, ouvertes([s])) == (429, 0), str(statut))
        s.close()
        verifier('le tunnel SSH garde une place', sante(port, PASSERELLE) == 200)
    finally:
        fermer(clients)
        journal = fin(h)
    verifier('un refus par adresse ne cache pas « limite du hub atteinte »',
             journal.index('HUB_MAX_CONNECTIONS_PER_IP') < journal.find('limite du hub atteinte'))
    print('   Le même mandataire, déclaré par l\'adresse de la passerelle')
    h, port = hub('passerelle-declaree', PASSERELLE)
    try:
        clients += [visiteur(port, PASSERELLE, b'203.0.113.5', ATTENTE) for _ in range(PART + 1)]
        verifier('un visiteur garde au plus sa part', ouvertes(clients) == PART)
        verifier('un autre est servi, le tunnel SSH aussi',
                 [sante(port, PASSERELLE, t) for t in (b'X-Forwarded-For: 198.51.100.7\r\n', b'')] == [200, 200])
    finally:
        fermer(clients)
        fin(h)


def fin(hub):
    rc = hub.arreter()
    verifier('arrêt propre', rc == 0, f'code {rc}')
    journal = Path(hub.journal.name).read_text(errors='replace')
    verifier('journal sans rapport d\'assainisseur', 'ERROR: AddressSanitizer' not in journal
             and 'runtime error' not in journal and 'LeakSanitizer' not in journal)
    return journal


def essais(args, st, racine):
    port, tls = banc.port_libre(), banc.port_libre()
    hub = banc.Hub('c', lanceur(racine, '-S -n 1024', Path(args.c).resolve()),
                   banc.env_hub(st, 'essai', port, racine), port, racine,
                   extra_env={'HUB_MAX_CONNECTIONS_PER_IP': str(PART), 'HUB_REQUEST_TIMEOUT_S': str(DELAI),
                              'HUB_TRUSTED_PROXIES': FRONTAL, 'HUB_TLS_BIND': f'127.0.0.1:{tls}'})
    try:
        hub.attendre(120)
        essai_part(port)
        essai_frontal(port)
        essai_delais(port, tls)
        essai_longs(port)
        essai_plein(port)
    finally:
        journal = fin(hub)
    verifier('le journal dit quel réglage a joué', 'HUB_MAX_CONNECTIONS_PER_IP' in journal)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', default=str(ICI.parent / 'build' / 'mh-backoffice-san'))
    ap.add_argument('--passerelle', action='store_true', help='partie 6 seule, dans un espace de noms privé')
    args = ap.parse_args()
    if args.passerelle:
        verif_cadre.entrer_espace(__file__)
    m = re.match(r'postgres://postgres@127\.0\.0\.1:(\d+)/postgres', os.environ.get('MH_PUB_DB_URL', ''))
    if not m:
        sys.exit('essai_places : à lancer par tools/base_jetable.sh (MH_PUB_DB_URL absent)')
    # Deux fois 4096 connexions au plus (l'essai et le hub, chacun les siennes).
    souple, dure = resource.getrlimit(resource.RLIMIT_NOFILE)
    voulu = PLACES + 1024
    if dure != resource.RLIM_INFINITY and dure < voulu:
        sys.exit(f'essai_places : {voulu} descripteurs nécessaires, {dure} permis (ulimit -Hn)')
    if souple != resource.RLIM_INFINITY and souple < voulu:
        resource.setrlimit(resource.RLIMIT_NOFILE, (voulu, dure))
    pg_port = int(m.group(1))
    racine = Path(tempfile.mkdtemp(prefix='essai-places.'))
    st = {'pg_port': pg_port, 'port_ferme': banc.port_libre(), 'hub_db_password': 'sans-objet',
          'jwt_secret': secrets.token_urlsafe(48), 'admin_password': secrets.token_urlsafe(18),
          'mapi_password': secrets.token_urlsafe(18)}
    if args.passerelle:
        conteneur = Path(tempfile.mkdtemp(prefix='hubc-places-', dir='/var/tmp'))
        try:
            reseau_docker()
            essai_passerelle(args, st, racine, verif_cadre.preparer_conteneur(conteneur))
        finally:
            shutil.rmtree(racine, ignore_errors=True)
            # Jamais de suppression récursive ici : les dossiers du faux conteneur sont ceux de la machine.
            subprocess.run(['umount', '-l', str(conteneur)], capture_output=True)
            conteneur.rmdir()
        sys.exit(1 if echecs else 0)
    subprocess.run(['psql', '-X', '-q', '-h', '127.0.0.1', '-p', str(pg_port), '-U', 'postgres', '-d', 'postgres',
                    '-v', 'ON_ERROR_STOP=1', '-c', 'CREATE ROLE hub LOGIN', '-c', 'CREATE DATABASE essai OWNER hub'],
                   check=True, timeout=60)
    try:
        essais(args, st, racine)
    finally:
        shutil.rmtree(racine, ignore_errors=True)
    sys.stdout.flush()
    verifier('passerelle de Docker (détail ci-dessus)',
             subprocess.run([sys.executable, '-I', __file__, '--passerelle', '--c', args.c], timeout=600).returncode == 0)
    print(f'essai_places : {passes} vérifications passées, {len(echecs)} échec(s)'
          + (' : ' + ', '.join(echecs) if echecs else ''))
    sys.exit(1 if echecs else 0)


if __name__ == '__main__':
    main()
