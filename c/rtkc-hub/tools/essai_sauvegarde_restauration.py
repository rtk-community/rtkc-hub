#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Sauvegarde chiffrée du hub, sinistre, restauration : les Stations reviennent sans être
ré-appairées.

Question : l'archive de deploy/host/rtkc-hub-backup.sh contient-elle tout ce qu'il faut pour
remettre le hub en service et que les Stations déjà appairées se reconnectent avec ce qu'elles
gardent chez elles (jeton « st1. », autorité de certification du hub épinglée, clé de publication
épinglée, port du caster où elles poussent leur flux) ?

Tout se passe sur cette machine, sur 127.0.0.1 : une base PostgreSQL jetable
(tools/base_jetable.sh), le hub C lancé seul, un dossier d'installation factice (.env, data/,
deploy/caster/), une clé age d'essai tirée pour l'occasion. Rien n'est envoyé ailleurs (pas de
dépôt distant). Étapes :

  1. hub A : base, jeton de Station, clé de publication, ports du caster réglés sur 443
     (Réseau › Réglages du caster : bloc balisé de data/caster-conf/caster.yaml) ; une Station
     simulée appelle l'API des Stations en HTTPS, AC épinglée ;
  2. sauvegarde chiffrée (le vrai rtkc-hub-backup.sh, copie de la base par pg_dump) ;
  3. sinistre : hub arrêté, base supprimée, .env et data/ effacés ;
  4. machine neuve : archive déchiffrée et remise en place, dossiers préparés comme
     deploy/install.sh (deploy/caster/preparer-conf.sh), base rechargée comme deploy/restore.sh
     (nouvel identifiant d'instance) ; hub B lancé avec le .env restauré ;
  5. la Station simulée revient avec ses anciens identifiants seulement : même jeton, même AC
     épinglée (le certificat du hub B est vérifié contre elle), même clé de publication, même port
     du caster ; le hub B annonce un nouvel identifiant d'instance.

Et : la sortie du script de sauvegarde, son état (data/host/backup.json) et le journal du hub ne
contiennent aucun secret en clair (jeton de Station, mot de passe de la base, JWT_SECRET) ; l'archive
n'est lisible qu'avec la clé age (aucun secret en clair dans le fichier chiffré).

  tools/base_jetable.sh python3 -I tools/essai_sauvegarde_restauration.py [--c build/mh-backoffice]
"""
import argparse
import base64
import json
import os
import re
import secrets
import shutil
import ssl
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request
from pathlib import Path

ICI = Path(__file__).resolve().parent
DEPOT = ICI.parent.parent.parent
sys.path.insert(0, str(ICI.parent / 'banc'))
import banc  # noqa: E402

echecs = []
passes = 0


def verifier(nom, ok, detail=''):
    global passes
    print(f"  {'ok   ' if ok else 'ÉCHEC'} {nom}" + (f' : {detail}' if detail and not ok else ''))
    if ok:
        passes += 1
    else:
        echecs.append(nom)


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
        return statut, None


def station(port_tls, ca, jeton, chemin):
    """Appel de la Station simulée : HTTPS, AC du hub épinglée (nom vérifié : 127.0.0.1)."""
    ctx = ssl.create_default_context(cafile=str(ca))
    req = urllib.request.Request(f'https://127.0.0.1:{port_tls}{chemin}',
                                 headers={'Authorization': f'Bearer {jeton}'} if jeton else {})
    try:
        with urllib.request.urlopen(req, timeout=30, context=ctx) as r:
            return r.status, json.loads(r.read())
    except urllib.error.HTTPError as e:
        return e.code, None
    except (urllib.error.URLError, ssl.SSLError, OSError) as e:
        return 0, str(e)


def attendre_station(port_tls, ca, jeton, delai=30):
    fin = time.time() + delai
    s, v = 0, None
    while time.time() < fin:
        s, v = station(port_tls, ca, jeton, '/api/v1/station/events?wait_s=0')
        if s:
            return s, v
        time.sleep(0.2)
    return s, v


def psql(pg_port, base, sql, utilisateur='postgres'):
    p = subprocess.run(['psql', '-X', '-q', '-At', '-h', '127.0.0.1', '-p', str(pg_port), '-U', utilisateur,
                        '-d', base, '-v', 'ON_ERROR_STOP=1', '-c', sql], capture_output=True, timeout=60, check=True)
    return p.stdout.decode().strip()


def lire_env(f):
    d = {}
    for ligne in f.read_text().splitlines():
        if '=' in ligne and not ligne.lstrip().startswith('#'):
            k, v = ligne.split('=', 1)
            d[k.strip()] = v.strip()
    return d


def env_installation(st, port, racine, hub_dir, port_tls, dotenv, premier):
    """Configuration du hub tirée de l'installation factice : dossiers sous hub_dir/data, secrets
    lus dans son .env (comme docker compose le fait)."""
    env = banc.env_hub(st, 'essai', port, racine)
    env.update({'HUB_TLS_DIR': str(hub_dir / 'data' / 'tls'), 'HUB_UPDATES_DIR': str(hub_dir / 'data' / 'updates'),
                'WG_DIR': str(hub_dir / 'data' / 'wireguard'), 'HUB_TLS_BIND': f'127.0.0.1:{port_tls}',
                'HUB_CASTER_YAML': str(hub_dir / 'data' / 'caster-conf' / 'caster.yaml'),
                'HUB_CASTER_TLS_DIR': str(racine / 'caster-tls'), 'CASTER_AUTH_HASH': 'off'})
    for k in ('JWT_SECRET', 'MAPI_PASSWORD', 'HOST_AGENT_TOKEN'):
        env[k] = dotenv[k]
    if not premier:  # comme install.sh : le mot de passe initial quitte .env après le premier démarrage
        env.pop('ADMIN_PASSWORD', None)
    return env


def preparer_installation(hub_dir):
    """Ce que fait deploy/install.sh pour les dossiers utiles ici (data/tls, data/updates,
    data/wireguard, data/caster-conf par deploy/caster/preparer-conf.sh)."""
    for d in ('backups', 'data/tls', 'data/updates', 'data/wireguard', 'data/host', 'data/backup'):
        (hub_dir / d).mkdir(parents=True, exist_ok=True)
    (hub_dir / 'data' / 'updates').chmod(0o700)
    subprocess.run(['bash', str(hub_dir / 'deploy' / 'caster' / 'preparer-conf.sh')], cwd=hub_dir, check=True,
                   capture_output=True, timeout=60,
                   env=dict(os.environ, PREPARER_CONF_PROPRIETAIRE=str(os.getuid())))


def essais(args, st, racine):
    pg = st['pg_port']
    hub_dir = racine / 'installation'
    (hub_dir / 'deploy').mkdir(parents=True)
    shutil.copytree(DEPOT / 'deploy' / 'caster', hub_dir / 'deploy' / 'caster')
    shutil.copytree(DEPOT / 'deploy' / 'host', hub_dir / 'deploy' / 'host')
    preparer_installation(hub_dir)
    # Certificat du caster pour le port 443 (fourni à part, comme celui du frontal : hors archive).
    tls_caster = racine / 'caster-tls'
    tls_caster.mkdir()
    subprocess.run(['openssl', 'req', '-x509', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:P-256', '-nodes',
                    '-keyout', str(tls_caster / 'privkey.pem'), '-out', str(tls_caster / 'fullchain.pem'),
                    '-days', '30', '-subj', '/CN=essai'], check=True, capture_output=True, timeout=60)
    # .env tiré comme deploy/install.sh le fait (openssl rand, fichier en 0600), puis relu comme
    # docker compose le lit : les secrets d'essai ne passent jamais par une écriture Python.
    subprocess.run(['bash', '-c', 'umask 077; g() { openssl rand -hex "$1"; }; '
                    'printf "DB_PASSWORD=%s\\nJWT_SECRET=%s\\nMAPI_PASSWORD=%s\\nHOST_AGENT_TOKEN=%s\\n" '
                    '"$(g 16)" "$(g 32)" "$(g 16)" "$(g 20)" > .env'],
                   cwd=hub_dir, check=True, capture_output=True, timeout=60)
    dotenv = lire_env(hub_dir / '.env')
    assert sorted(dotenv) == ['DB_PASSWORD', 'HOST_AGENT_TOKEN', 'JWT_SECRET', 'MAPI_PASSWORD'], sorted(dotenv)
    # Clé age du propriétaire (d'essai) : la publique va sur le hub, la privée reste à part.
    cle = racine / 'proprietaire' / 'cle.txt'
    cle.parent.mkdir()
    subprocess.run(['age-keygen', '-o', str(cle)], check=True, capture_output=True, timeout=60)
    publique = re.search(r'age1[0-9a-z]+', cle.read_text()).group(0)
    (hub_dir / 'data' / 'backup' / 'recipients.txt').write_text(publique + '\n')
    (hub_dir / 'data' / 'backup' / 'backup.conf').write_text(f'BACKUP_DIR={racine / "cle-usb"}\nBACKUP_KEEP=2\n')

    port, port_tls = banc.port_libre(), banc.port_libre()
    secrets_vus = [dotenv['DB_PASSWORD'], dotenv['JWT_SECRET'], dotenv['MAPI_PASSWORD'], dotenv['HOST_AGENT_TOKEN'],
                   st['admin_password']]

    print('1. Hub A : base, Station appairée, clé de publication, caster sur 443')
    env_a = env_installation(st, port, racine, hub_dir, port_tls, dotenv, True)
    hub = banc.Hub('hub-a', Path(args.c).resolve(), env_a, port, racine)
    try:
        hub.attendre(120)
        s, v = appel(port, 'POST', '/api/v1/auth/login', corps={'username': 'admin', 'password': st['admin_password']})
        admin = v['token']
        s, v = appel(port, 'POST', '/api/v1/bases', admin, {'mountpoint': 'SAUV1', 'lat': 45.1, 'lon': 3.2})
        verifier('base créée', s in (200, 201), f'{s} {v}')
        mdp_source = (v or {}).get('source_credentials', {}).get('password', '')
        secrets_vus.append(mdp_source)
        s, v = appel(port, 'POST', '/api/v1/bases/SAUV1/station-tokens', admin,
                     {'scopes': ['status:read'], 'expires_days': 30})
        jeton = (v or {}).get('token', '')
        secrets_vus.append(jeton)
        verifier('jeton de Station « st1. » émis', s in (200, 201) and jeton.startswith('st1.'), f'{s}')
        s, v = appel(port, 'PUT', '/api/v1/caster/settings', admin, {'ports': '443'})
        ports = {r['key']: r for r in (v or {}).get('settings', [])}.get('ports', {})
        verifier('caster réglé sur 443 (bloc balisé de data/caster-conf/caster.yaml)',
                 s == 200 and ports.get('current') == '443', f'{s} {v}')
        # Ce que la Station garde chez elle après l'appairage : l'AC du hub (épinglée), son jeton,
        # la clé de publication des mises à jour, le port du caster.
        ca = racine / 'station' / 'ca-epinglee.pem'
        ca.parent.mkdir()
        shutil.copy(hub_dir / 'data' / 'tls' / 'ca.pem', ca)
        s, v = attendre_station(port_tls, ca, jeton)
        verifier('Station : API en HTTPS, AC épinglée, jeton → 200', s == 200, f'{s} {v}')
        s, meta_a = station(port_tls, ca, None, '/api/v1/meta')
        cle_publication = (meta_a or {}).get('update_signing_key') if isinstance(meta_a, dict) else None
        instance_a = (meta_a or {}).get('hub_instance_id') if isinstance(meta_a, dict) else None
        verifier('Station : clé de publication et identifiant du hub relevés',
                 s == 200 and bool(cle_publication) and bool(instance_a), f'{s} {meta_a}')
        port_caster_a = ports.get('current')
    finally:
        rc = hub.arreter()
    verifier('hub A arrêté proprement', rc == 0, f'code {rc}')

    # Tunnel WireGuard des Stations : clé publique du serveur et pairs (écrits par install.sh et par
    # le hub quand WG_ENABLE=1 ; posés ici à la main, le tunnel n'est pas monté dans cet essai).
    wg = {'server.pub': base64.b64encode(secrets.token_bytes(32)).decode() + '\n',
          'peers.conf': '[Peer]\nPublicKey = ' + base64.b64encode(secrets.token_bytes(32)).decode()
                        + '\nAllowedIPs = 10.88.0.2/32\n'}
    for nom, texte in wg.items():
        (hub_dir / 'data' / 'wireguard' / nom).write_text(texte)

    print('2. Sauvegarde chiffrée (deploy/host/rtkc-hub-backup.sh)')
    t = time.monotonic()
    sortie = subprocess.run(['bash', str(hub_dir / 'deploy' / 'host' / 'rtkc-hub-backup.sh')], cwd=hub_dir,
                            capture_output=True, timeout=300,
                            env=dict(os.environ, HUB_DIR=str(hub_dir), PATH=os.environ.get('PATH', '/usr/bin:/bin'),
                                     HUB_PG_DUMP=f'pg_dump -h 127.0.0.1 -p {pg} -U hub -d essai --no-owner'))
    duree_sauvegarde = time.monotonic() - t
    texte = (sortie.stdout + sortie.stderr).decode(errors='replace')
    verifier('sauvegarde réussie', sortie.returncode == 0, texte[-400:])
    etat = json.loads((hub_dir / 'data' / 'host' / 'backup.json').read_text())
    verifier('état : configurée, réussie', etat.get('configured') is True and etat.get('ok') is True, json.dumps(etat))
    archives = sorted((racine / 'cle-usb').glob('rtkc-hub-*.tar.gz.age'))
    verifier('une archive chiffrée', len(archives) == 1, str(archives))
    archive = archives[-1] if archives else racine / 'absente'
    brut = archive.read_bytes() if archive.exists() else b''
    vus = [x for x in secrets_vus if x and (x.encode() in brut or x in texte or x in json.dumps(etat))]
    verifier('aucun secret en clair : sortie du script, état, archive chiffrée', not vus,
             f'{len(vus)} secret(s) lisible(s)')
    verifier('archive lisible par son seul propriétaire (0600)',
             archive.exists() and (archive.stat().st_mode & 0o077) == 0, oct(archive.stat().st_mode) if archive.exists() else '')
    liste = subprocess.run(f'age -d -i {cle} {archive} | tar tz', shell=True, capture_output=True, timeout=60)
    contenu = set(liste.stdout.decode().split())
    print('   contenu de l\'archive : ' + ', '.join(sorted(contenu)))

    print('3. Sinistre : hub arrêté, base supprimée, .env et data/ effacés')
    psql(pg, 'postgres', 'DROP DATABASE essai WITH (FORCE)')
    shutil.rmtree(hub_dir / 'data')
    shutil.rmtree(hub_dir / 'backups')
    (hub_dir / '.env').unlink()
    verifier('plus rien du hub A sur la machine', not (hub_dir / 'data').exists() and not (hub_dir / '.env').exists())

    print('4. Machine neuve : archive remise en place, dossiers préparés, base rechargée')
    t = time.monotonic()
    r = subprocess.run(f'age -d -i {cle} {archive} | tar xzf - -C {hub_dir}', shell=True, capture_output=True,
                       timeout=120)
    verifier('archive déchiffrée et remise en place', r.returncode == 0, r.stderr.decode(errors='replace')[-300:])
    preparer_installation(hub_dir)
    copies = sorted((hub_dir / 'backups').glob('hub-*.sql.gz'))
    verifier('copie de la base dans l\'archive', len(copies) == 1, str(copies))
    psql(pg, 'postgres', 'CREATE DATABASE essai OWNER hub')
    r = subprocess.run(f'gunzip -c {copies[0]} | psql -X -q -h 127.0.0.1 -p {pg} -U hub -d essai -v ON_ERROR_STOP=1',
                       shell=True, capture_output=True, timeout=300) if copies else None
    verifier('base rechargée sans erreur', r is not None and r.returncode == 0,
             r.stderr.decode(errors='replace')[-300:] if r else '')
    # Comme deploy/restore.sh : nouvelle instance du hub pour les Stations (contrat 04).
    psql(pg, 'essai', 'UPDATE hub_instance SET instance_id = gen_random_uuid(), created_at = now()', 'hub')
    verifier('pairs WireGuard des Stations et clé publique du serveur restaurés',
             all((hub_dir / 'data' / 'wireguard' / n).exists()
                 and (hub_dir / 'data' / 'wireguard' / n).read_text() == t for n, t in wg.items()))
    dotenv_b = lire_env(hub_dir / '.env') if (hub_dir / '.env').exists() else {}
    verifier('.env restauré', dotenv_b == dotenv, 'différent ou absent')

    print('5. Hub B : la Station revient avec ses seuls anciens identifiants')
    env_b = env_installation(st, port, racine, hub_dir, port_tls, {**dotenv, **dotenv_b}, False)
    hub = banc.Hub('hub-b', Path(args.c).resolve(), env_b, port, racine)
    try:
        hub.attendre(120)
        s, v = attendre_station(port_tls, ca, jeton)
        duree_restauration = time.monotonic() - t
        verifier('même jeton, même AC épinglée (certificat du hub B vérifié contre elle) → 200', s == 200, f'{s} {v}')
        s, meta_b = station(port_tls, ca, None, '/api/v1/meta')
        meta_b = meta_b if isinstance(meta_b, dict) else {}
        verifier('même clé de publication des mises à jour (épinglée par la Station)',
                 s == 200 and meta_b.get('update_signing_key') == cle_publication,
                 f"{meta_b.get('update_signing_key')} au lieu de {cle_publication}")
        verifier('nouvel identifiant d\'instance (la Station se réconcilie)',
                 meta_b.get('hub_instance_id') not in (None, instance_a), str(meta_b.get('hub_instance_id')))
        s, v = appel(port, 'POST', '/api/v1/auth/login', corps={'username': 'admin', 'password': st['admin_password']})
        admin = (v or {}).get('token')
        verifier('l\'administrateur se reconnecte avec son mot de passe d\'avant', s == 200 and admin, f'{s}')
        s, v = appel(port, 'GET', '/api/v1/caster/settings', admin)
        ports = {r['key']: r for r in (v or {}).get('settings', [])}.get('ports', {})
        verifier('même port du caster que la Station connaît (data/caster-conf restauré)',
                 s == 200 and ports.get('current') == port_caster_a,
                 f"caster sur {ports.get('current')} au lieu de {port_caster_a} : la Station ne trouverait plus le caster")
        s, v = station(port_tls, ca, 'st1.' + 'x' * 12 + '.' + 'y' * 32, '/api/v1/station/events?wait_s=0')
        verifier('un jeton inconnu reste refusé (401)', s == 401, f'{s}')
    finally:
        rc = hub.arreter()
    verifier('hub B arrêté proprement', rc == 0, f'code {rc}')
    for nom in ('hub-a', 'hub-b'):
        journal = (racine / f'{nom}.log').read_text(errors='replace')
        vus = [x for x in secrets_vus if x and x in journal]
        verifier(f'journal du hub {nom[-1].upper()} sans secret en clair', not vus,
                 f'{len(vus)} secret(s)')
        verifier(f'journal du hub {nom[-1].upper()} sans rapport d\'assainisseur',
                 'ERROR: AddressSanitizer' not in journal and 'runtime error' not in journal
                 and 'LeakSanitizer' not in journal)
    print(f'   durées : sauvegarde {duree_sauvegarde:.1f} s ; remise en place jusqu\'au retour de la Station '
          f'{duree_restauration:.1f} s')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', default=str(ICI.parent / 'build' / 'mh-backoffice'))
    args = ap.parse_args()
    url = os.environ.get('MH_PUB_DB_URL', '')
    m = re.match(r'postgres://postgres@127\.0\.0\.1:(\d+)/postgres', url)
    if not m:
        sys.exit('essai_sauvegarde_restauration : à lancer par tools/base_jetable.sh (MH_PUB_DB_URL absent)')
    for outil in ('age', 'age-keygen', 'pg_dump', 'psql', 'openssl', 'tar', 'gzip'):
        if not shutil.which(outil):
            sys.exit(f'essai_sauvegarde_restauration : outil absent : {outil}')
    pg_port = int(m.group(1))
    racine = Path(tempfile.mkdtemp(prefix='essai-sauvegarde.'))
    racine.chmod(0o700)
    st = {'pg_port': pg_port, 'port_ferme': banc.port_libre(), 'hub_db_password': 'sans-objet',
          'jwt_secret': secrets.token_urlsafe(48), 'admin_password': secrets.token_urlsafe(18),
          'mapi_password': secrets.token_urlsafe(18)}
    subprocess.run(['psql', '-X', '-q', '-h', '127.0.0.1', '-p', str(pg_port), '-U', 'postgres', '-d', 'postgres',
                    '-v', 'ON_ERROR_STOP=1', '-c', 'CREATE ROLE hub LOGIN', '-c', 'CREATE DATABASE essai OWNER hub'],
                   check=True, timeout=60)
    code = 1
    try:
        essais(args, st, racine)
        code = 1 if echecs else 0
    finally:
        shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_sauvegarde_restauration : {passes} vérifications passées, {len(echecs)} échec(s)'
          + (' : ' + ', '.join(echecs) if echecs else ''))
    sys.exit(code)


if __name__ == '__main__':
    main()
