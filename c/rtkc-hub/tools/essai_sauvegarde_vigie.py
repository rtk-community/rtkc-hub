#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Sauvegarde depuis Vigie, perte de l'installation, retour d'une Station sans nouvel appairage.

Uniquement sur la boucle locale, avec le hub C, l'hôte simulé et une grappe PostgreSQL jetable.
La Station conserve son jeton et son AC. L'administrateur ne transfère que le fichier téléchargé.

  tools/base_jetable.sh python3 -I tools/essai_sauvegarde_vigie.py --c build/mh-backoffice-san
"""
import argparse
from datetime import datetime
import gzip
import hashlib
import http.client
import io
import json
import tarfile
import os
import re
import secrets
import shutil
import ssl
import subprocess
import sys
import tempfile
import time
from contextlib import contextmanager
from pathlib import Path

ICI = Path(__file__).resolve().parent
DEPOT = ICI.parent.parent.parent
sys.path[:0] = [str(ICI), str(ICI.parent / 'banc')]
import banc  # noqa: E402
import donnees_hub  # noqa: E402
import hote_sauvegarde as hote  # noqa: E402

SAUVEGARDES = '/api/v1/host/backups'
TRACES = '/api/v1/rovers/tracks/settings'
BASE = '/api/v1/bases/SAUV1'
EVENEMENTS = '/api/v1/station/events?wait_s=0'


def exiger(condition, message):
    if not condition:
        raise AssertionError(message)


def psql(pg, sql, base='postgres'):
    return subprocess.run(['psql', '-XAtq', '-h', '127.0.0.1', '-p', str(pg), '-U', 'postgres',
                           '-d', base, '-v', 'ON_ERROR_STOP=1', '-c', sql], check=True,
                          capture_output=True, timeout=60, text=True).stdout.strip()


def grappe_jetable():
    url = os.environ.get('MH_PUB_DB_URL', '')
    m = re.fullmatch(r'postgres://postgres@127\.0\.0\.1:([23]\d{4})/postgres\?gssencmode=disable', url)
    if not m:
        sys.exit('À lancer avec tools/base_jetable.sh')
    pg = int(m[1])
    dossier = Path(psql(pg, 'SHOW data_directory'))
    exiger(dossier.name == 'donnees' and re.fullmatch(r'base-jetable\.[a-zA-Z0-9]{6}', dossier.parent.name)
           and psql(pg, 'SHOW fsync') == 'off', 'Grappe hors du banc temporaire')
    return pg


def lire_env(hub):
    return dict(ligne.split('=', 1) for ligne in (hub / '.env').read_text().splitlines()
                if '=' in ligne and not ligne.lstrip().startswith('#'))


def installer(hub, pg):
    for nom in ('host', 'tls', 'updates', 'wireguard', 'antex', 'decipede', 'caster-conf', 'archive'):
        (hub / 'data' / nom).mkdir(parents=True, mode=0o700)
    env = {k: secrets.token_hex(n) for k, n in (
        ('DB_PASSWORD', 16), ('JWT_SECRET', 32), ('MAPI_PASSWORD', 16), ('HOST_AGENT_TOKEN', 20))}
    env.update(WG_ENABLE='1', WG_SUBNET='10.88.0', WG_PORT='51999' if hub.name == 'premiere' else '51820')
    (hub / '.env').write_text(''.join(f'{k}={v}\n' for k, v in env.items()))
    hote.preparer(hub, pg, 'hub')
    return lire_env(hub)


def configuration(hub, pg, port, tls, initial):
    # Tous les chemins modifiables appartiennent à cette installation factice.
    v = lire_env(hub)
    ferme = str(banc.port_libre())
    env = {
        'PATH': '/usr/bin:/bin', 'HOME': str(hub), 'LANG': 'C.UTF-8',
        'DATABASE_URL': f"postgres://hub:{v['DB_PASSWORD']}@127.0.0.1:{pg}/hub?gssencmode=disable",
        'JWT_SECRET': v['JWT_SECRET'], 'MAPI_PASSWORD': v['MAPI_PASSWORD'], 'HOST_AGENT_TOKEN': v['HOST_AGENT_TOKEN'],
        'HUB_BIND': f'127.0.0.1:{port}', 'HUB_TLS_BIND': f'127.0.0.1:{tls}', 'HUB_STATION_HTTP': 'loopback',
        'CASTER_HOST': '127.0.0.1', 'CASTER_PORT': ferme, 'CASTER_ADM_PORT': ferme, 'CASTER_AUTH_HASH': 'off',
        'UPSTREAM_HOST': '127.0.0.1', 'UPSTREAM_PORT': ferme, 'ANTHROPIC_API_URL': f'http://127.0.0.1:{ferme}',
        'WG_ENABLE': '0', 'VBS_ENABLE': '0', 'SURVEY_DOWNLOAD': '0', 'MH_LOG': 'info',
        'MH_MODE_DEMO': '0', 'MH_FOND_CARTE_DEFAUT': '0',
        'MH_MIGRATIONS_DIR': str(donnees_hub.migrations().resolve()),
        'MH_STATIC_DIR': str(donnees_hub.statique().resolve()),
        'MH_CHARTE_CSS': str(DEPOT / 'crates/charte/charte.css'), 'MH_MANUEL_DIR': str(DEPOT / 'docs/manuel'),
        'ASAN_OPTIONS': 'detect_leaks=1:abort_on_error=1', 'UBSAN_OPTIONS': 'print_stacktrace=1:halt_on_error=1',
    }
    if initial:
        env['ADMIN_PASSWORD'] = initial
    for cle, nom in [('HUB_TLS_DIR', 'tls'), ('HUB_HOST_DIR', 'host'), ('HUB_UPDATES_DIR', 'updates'),
                     ('WG_DIR', 'wireguard'), ('HUB_ARCHIVE_DIR', 'archive'), ('HUB_DECIPEDE_DIR', 'decipede'),
                     ('CASTER_CONFIG_DIR', 'conf-test'), ('VBS_CONFIG_DIR', 'vbs'), ('SURVEY_DIR', 'survey')]:
        dossier = hub / 'data' / nom
        dossier.mkdir(mode=0o700, exist_ok=True)
        env[cle] = str(dossier)
    for cle, nom in [('SOURCETABLE_HEADER', 'header'), ('BLOCKLIST_BASE', 'blocklist')]:
        (hub / nom).touch()
        env[cle] = str(hub / nom)
    return env


@contextmanager
def serveur(binaire, nom, hub, pg, initial=None):
    port, tls = banc.port_libre(), banc.port_libre()
    env = configuration(hub, pg, port, tls, initial)
    processus = banc.Hub(nom, binaire, env, port, hub)
    try:
        processus.attendre(120)
        hote.passage(hub)
        yield Client(hub, port, tls)
    finally:
        rc = processus.arreter()
    exiger(rc == 0, f'Arrêt anormal du serveur {nom} ({rc})')


class Client:
    def __init__(self, hub, port, tls):
        self.hub, self.port, self.tls = hub, port, tls

    def appel(self, methode, chemin, jeton=None, corps=None, *, codes=(200,), ac=None, differer=False):
        entetes = {}
        if chemin == '/api/v1/host/report':
            entetes['X-Host-Token'] = lire_env(self.hub)['HOST_AGENT_TOKEN']
        if jeton:
            entetes['Authorization'] = f'Bearer {jeton}'
        if isinstance(corps, bytes):
            entetes['Content-Type'] = 'application/octet-stream'
        elif corps is not None:
            entetes['Content-Type'] = 'application/json'
            corps = json.dumps(corps).encode()
        if ac:
            connexion = http.client.HTTPSConnection('127.0.0.1', self.tls, timeout=30,
                                                    context=ssl.create_default_context(cafile=str(ac)))
        else:
            connexion = http.client.HTTPConnection('127.0.0.1', self.port, timeout=30)
        try:
            connexion.request(methode, chemin, corps, entetes)
            r = connexion.getresponse()
            contenu = r.read()
        finally:
            connexion.close()
        exiger(r.status in codes, f'{methode} {chemin} retourne {r.status} au lieu de {codes}')
        if not differer:
            hote.passage(self.hub)
        if chemin == '/vigie/sauvegarde.html':
            exiger('text/html' in r.getheader('Content-Type', ''), 'Page sans session ou avec un compte lecteur')
            return None
        if r.status >= 400:
            return None
        if methode == 'GET' and chemin.startswith(SAUVEGARDES + '/'):
            exiger('no-store' in r.getheader('Cache-Control', '')
                   and r.getheader('Content-Disposition', '').startswith('attachment')
                   and r.getheader('Content-Type') == 'application/gzip'
                   and contenu.startswith(b'\x1f\x8b'), 'Téléchargement ou protection du cache')
            self.disposition = r.getheader('Content-Disposition')
            return contenu
        return json.loads(contenu)

    def connexion(self, nom, mdp):
        v = self.appel('POST', '/api/v1/auth/login', corps={'username': nom, 'password': mdp})
        exiger(v.get('token'), 'Connexion sans jeton')
        return v['token']

    def station(self, ac, jeton):
        fin = time.monotonic() + 30
        while True:
            try:
                self.appel('GET', EVENEMENTS, jeton, ac=ac)
                return self.appel('GET', '/api/v1/meta', ac=ac)
            except ConnectionRefusedError:
                if time.monotonic() >= fin:
                    raise
                time.sleep(0.2)

    def demande(self, admin, action, **champs):
        v = self.appel('POST', SAUVEGARDES, admin, {'action': action, **champs},
                       codes=(202,), differer=action == 'restore')
        exiger(re.fullmatch('[a-f0-9]{32}', v['id']), 'Identifiant de tâche')
        return v['id']

    def tache(self, admin, ident, action, etat='done'):
        v = self.appel('GET', SAUVEGARDES, admin)
        t = v.get('task') or {}
        exiger(v.get('available') and t.get('id') == ident and t.get('action') == action and t.get('state') == etat,
               f"Tâche {action}, état {t.get('state')}, erreur {t.get('error')}")
        return t

    def vieillir(self, *noms):
        # Comme si l'envoi avait commencé il y a deux heures.
        depot, date = self.hub / 'data/updates/.sauvegarde', int(time.time()) - 7200
        demande = json.loads((depot / 'upload.json').read_text())
        (depot / 'upload.json').write_text(json.dumps(demande | {'at': date}))
        for nom in ('upload.json', *noms):
            os.utime(depot / nom, (date, date))

    def televerser(self, admin, archive, lent=False):
        ident = self.demande(admin, 'upload', size=len(archive))
        chemin = f'{SAUVEGARDES}/{ident}?offset='
        self.appel('POST', chemin + '1', admin, archive[:8], codes=(409,))
        pas = min(2 << 20, len(archive) // 2)
        for pos in range(0, len(archive), pas):
            v = self.appel('POST', chemin + str(pos), admin, archive[pos:pos + pas], codes=(202,))
            exiger(v.get('id') == ident, 'Changement de tâche pendant le transfert')
            if lent and pos + pas < len(archive):
                self.vieillir()
                hote.passage(self.hub)
        return ident


def journal(hub, nom, confidentiel):
    texte = (hub / f'{nom}.log').read_text(errors='replace')
    exiger(not any(s in texte for s in confidentiel if s), f'Secret en clair dans le journal {nom}')
    exiger(not any(s in texte for s in ('AddressSanitizer', 'LeakSanitizer', 'runtime error:')),
           f'Rapport des assainisseurs dans le journal {nom}')
    return texte


def donnees(sql):
    """Empreintes des lignes du banc, sans imprimer leur contenu. Garder les doublons."""
    tables, sequences, table = {}, {}, None
    for ligne in sql.split(b'\n'):
        if table is not None:
            if ligne == b'\\.':
                table = None
            else:
                tables[table].append(hashlib.sha256(ligne).digest())
        elif ligne.startswith(b'COPY public.'):
            table = ligne.split()[1]
            exiger(table not in tables, 'Table en double')
            tables[table] = [hashlib.sha256(ligne).digest()]
        elif ligne.startswith(b'SELECT pg_catalog.setval('):
            nom = ligne.split(b"'")[1]
            exiger(nom not in sequences, 'Séquence en double')
            sequences[nom] = ligne
    exiger(table is None and tables and sequences, 'Copie sans tables ou séquences')
    return {k: (v[0], sorted(v[1:])) for k, v in tables.items()}, sequences


def comparer(pg, copie, detail, instance, debut, fin):
    # deploy/restore.sh recrée l’identité pour que les Stations repartent du bon curseur.
    # Vérifier les deux seules valeurs qui doivent changer, avant de comparer le reste.
    def identite(donnees):
        lignes = [l for l in donnees.split(b'\n') if l.startswith(b'COPY public.hub_instance ')]
        exiger(len(lignes) == 1 and lignes[0] == b'COPY public.hub_instance (id, instance_id, created_at) FROM stdin;',
               'Schéma de l’identité différent')
        corps = donnees.split(lignes[0] + b'\n', 1)[1].split(b'\n\\.\n', 1)[0].decode()
        cle, valeur, date = corps.split('\t')
        exiger(cle == 't' and '\n' not in date, 'Une seule identité par hub')
        return valeur, datetime.fromisoformat(date)

    exiger(grappe_jetable() == pg, 'Changement de grappe')
    apres = subprocess.run(['pg_dump', '-h', '127.0.0.1', '-p', str(pg), '-U', 'hub', '-d', 'hub',
                            '--no-owner', '--data-only'], capture_output=True, check=True, timeout=60).stdout
    source = gzip.decompress(copie)
    origine, creation = identite(source)
    nouvelle, renouvellement = identite(apres)
    exiger(origine == instance and nouvelle != origine, 'Renouvellement de l’identité')
    exiger(creation < debut <= renouvellement <= fin, 'Date de renouvellement hors de la restauration')
    avant, series = donnees(source)
    tables, compteurs = donnees(apres)
    for nom in (b'public.stream_qc', b'public.stream_sky', b'public.watch_hour'):
        physiques = [k for k in tables if k == nom or k.startswith(nom + b'_part_')]
        exiger(physiques and ((nom in physiques and len(physiques) == 1) or
               (nom + b'_part_avant' in physiques and nom + b'_part_reste' in physiques)),
               'Schéma des mesures incomplet')
        if detail:
            exiger(sum(len(avant[k][1]) for k in physiques) == 1, 'Mesure détaillée manquante')
        else:
            for k in physiques:
                exiger(k not in avant and not tables[k][1], 'Détail inattendu')
                del tables[k]
    exiger(set(avant) == set(tables), 'Liste des tables différente après restauration')
    for nom in avant:
        if nom == b'public.hub_instance':
            exiger(avant[nom][0] == tables[nom][0] and len(avant[nom][1]) == len(tables[nom][1]) == 1,
                   'Schéma ou nombre d’identités modifié')
            continue
        exiger(avant[nom] == tables[nom], f'Données différentes pour {nom.decode()}')
    exiger(series == compteurs, 'Séquences différentes après restauration')
    print(f'{len(avant)} tables, {len(series)} séquences, mesures détaillées {"incluses" if detail else "exclues"}')
    return nouvelle


def essai(binaire, dossiers, pg, detail):
    mdp, lecteur, temporaire = (secrets.token_urlsafe(24) for _ in range(3))
    ac = dossiers / 'station-ca.pem'
    a, b = dossiers / 'premiere', dossiers / 'nouvelle'
    origine = installer(a, pg)
    cle_wg = (a / 'wg-factice/hub-server.key').read_bytes()
    temoins = {
        '.env.ssr': 'SSR_ENABLE=0\n',
        'data/antex/locale.atx': 'Calibration locale fictive\n',
        'data/wireguard/peers.conf': '# Pairs simulés\n',
        'data/caster-conf/caster.yaml': '# Réglage de test\n',
    }
    for nom, texte in temoins.items():
        (a / nom).write_text(texte)
    enregistrement = 'data/archive/hors-sauvegarde.bin'
    (a / enregistrement).write_bytes(secrets.token_bytes(128))
    confidentiel = [mdp, lecteur, temporaire, cle_wg.decode().strip(), *(v for k, v in origine.items() if not k.startswith('WG_'))]
    print('1. Création des comptes, du réglage et de la Station sur le premier serveur')
    with serveur(binaire, 'depart', a, pg, mdp) as c:
        admin = c.connexion('admin', mdp)
        c.appel('POST', '/api/v1/users', admin, {'username': 'lecture', 'role': 'viewer', 'password': lecteur})
        vue = c.connexion('lecture', lecteur)
        reponse = c.appel('POST', '/api/v1/bases', admin, {'mountpoint': 'SAUV1', 'lat': 45.1, 'lon': 3.2},
                          codes=(200, 201))
        jeton = c.appel('POST', BASE + '/station-tokens', admin, {'scopes': ['status:read'], 'expires_days': 30},
                        codes=(200, 201))['token']
        exiger(jeton.startswith('st1.'), 'Jeton de la Station')
        confidentiel.extend([jeton, admin, vue, reponse.get('source_credentials', {}).get('password')])
        exiger(c.appel('PUT', TRACES, admin, {'enabled': True, 'hours': 73})['hours'] == 73,
               'Enregistrement du réglage')
        shutil.copyfile(a / 'data/tls/ca.pem', ac)
        meta = c.station(ac, jeton)
        exiger(meta.get('hub_instance_id') and meta.get('update_signing_key'), 'Identité initiale du hub')
        print('2. Sauvegarde, contrôle des droits et téléchargement sans mise en cache')
        c.appel('GET', '/vigie/sauvegarde.html')
        c.appel('GET', '/vigie/sauvegarde.html', vue)
        c.appel('PUT', '/api/v1/branding/name', admin, {'name': 'Hub du Nord'})
        psql(pg, "UPDATE bases SET identifier=chr(27) || chr(127) WHERE mountpoint='SAUV1'", 'hub')
        psql(pg, """INSERT INTO stream_qc
              (mountpoint, window_s, bytes, frames, crc_errors, epochs, msg_counts, sats, bands,
               has_1005, has_1033, has_1230, has_eph, score)
              VALUES ('SAUV1', 60, 321, 3, 0, 3, '{}', '[]', '{}', true, true, true, true, 80);
              UPDATE watch_hour SET latences=ARRAY[0.2,0.5], effectif=2, pret=true WHERE mp='SAUV1';
              INSERT INTO stream_sky (mountpoint, window_s, sats, suite) VALUES ('SAUV1', 60, '[]', '[]');""", 'hub')
        # Éviter qu'une petite archive ne tienne entièrement dans le tampon réseau du système.
        (a / 'data/antex/ngs20.atx').write_bytes(secrets.token_bytes(5 << 20))
        (a / 'data/antex/antenne (1).atx').write_text('essai')
        (a / 'data/decipede/long').write_bytes(bytes((4 << 20) + 1))
        (a / 'data/tls/lien').symlink_to('ca.pem')
        for mauvais in (0, 1, None, 'oui'):
            c.appel('POST', SAUVEGARDES, admin, {'action': 'backup', 'measurements': mauvais}, codes=(400,))
        c.appel('POST', SAUVEGARDES, admin, {'action': 'preview', 'measurements': True}, codes=(400,))
        c.appel('GET', SAUVEGARDES, codes=(401,))
        c.appel('GET', SAUVEGARDES, vue, codes=(403,))
        c.appel('POST', SAUVEGARDES, vue, {'action': 'backup'}, codes=(403,))
        fichier_env = a / '.env'
        valide = fichier_env.read_text()
        fichier_env.write_text(valide + 'SMTP_URL="valeur incomplète\n')
        invalide = c.demande(admin, 'backup')
        echec = c.tache(admin, invalide, 'backup', 'failed')
        exiger(echec['error'] == 'setting' and echec['setting'] == 'SMTP_URL'
               and 'incomplète' not in str(echec), 'Erreur de réglage non expliquée')
        fichier_env.write_text(valide)
        exiger(psql(pg, "SELECT count(*) FROM watch_hour WHERE mp='SAUV1' AND pret "
                    "AND latences=ARRAY[0.2,0.5]::double precision[]", 'hub') == '1', 'Latences du cache de surveillance')
        ident = c.demande(admin, 'backup', measurements=True) if detail else c.demande(admin, 'backup')
        tache = c.tache(admin, ident, 'backup')
        exiger(tache['metadata'].get('measurements') is detail, 'Contenu annoncé à la création')
        chemin = f'{SAUVEGARDES}/{ident}'
        c.appel('GET', chemin, codes=(401,))
        c.appel('GET', chemin, vue, codes=(403,))
        exiger(set(tache['skipped']) == {'data/antex/antenne (1).atx', 'data/decipede/long', 'data/tls/lien'},
               'Fichiers écartés non signalés')
        def verifier_alerte(nombre):
            c.appel('POST', '/api/v1/host/report',
                    corps={'inventory': {'backup': {'configured': True, 'ok': True, 'remote': False}}})
            ouvertes = psql(pg, "SELECT count(*) FROM alerts WHERE key='host:backup:offsite'"
                            " AND resolved_at IS NULL", 'hub')
            exiger(ouvertes == str(nombre), 'État de l’alerte de copie hors machine')

        verifier_alerte(1)
        connexion = http.client.HTTPConnection('127.0.0.1', c.port, timeout=30)
        connexion.request('GET', chemin, headers={'Authorization': 'Bearer ' + admin})
        lecture = connexion.getresponse()
        exiger(lecture.status == 200 and len(lecture.read(1024)) == 1024, 'Début du transfert')
        lecture.close()
        connexion.close()
        exiger(not c.appel('GET', SAUVEGARDES, admin).get('last_download_utc'), 'Envoi partiel comptabilisé')
        verifier_alerte(1)
        archive = c.appel('GET', chemin, admin)
        m = tache['metadata']
        exiger(f"Hub-du-Nord-{m['date'][:10]}-v{m['version']}.tar.gz" in c.disposition,
               'Le nom du fichier doit indiquer le hub, la date et la version')
        exiger(c.appel('GET', SAUVEGARDES, admin).get('last_download_utc'), 'Envoi complet non enregistré')
        exiger(len(archive) == tache['size'], 'Taille du fichier téléchargé')
        verifier_alerte(0)
        marque = a / 'data/updates/.sauvegarde/dernier-envoi.json'
        marque.write_text(json.dumps({'at': int(time.time()) - 29 * 86400}))
        verifier_alerte(0)
        marque.write_text(json.dumps({'at': int(time.time()) - 30 * 86400}))
        verifier_alerte(1)
        # Le minuteur ne dépend pas d'un onglet resté ouvert.
        prive = a / 'data/backup/.vigie/etat.json'
        etat = json.loads(prive.read_bytes())
        etat['task']['expires'] = int(time.time()) - 1
        prive.write_text(json.dumps(etat))
        hote.passage(a)
        c.appel('GET', chemin, admin, codes=(404,))
        exiger(not list((a / 'data/host').glob('sauvegarde-*.tar.gz')), 'Téléchargement expiré non purgé')
        nuit = '20261118-0230'
        with tarfile.open(fileobj=io.BytesIO(archive)) as tar:
            copie = tar.extractfile('base.sql.gz').read()
        fichier = a / 'backups' / f'hub-{nuit}.sql.gz'
        fichier.write_bytes(copie)
        profil = fichier.with_name('.profil-' + fichier.name)
        profil.write_text(f'{int(detail)} {hashlib.sha256(copie).hexdigest()}\n')
        hote.passage(a)
        nuits = c.appel('GET', SAUVEGARDES, admin)['nightly']
        exiger(len(nuits) == 1 and nuits[0]['size'] == len(copie) and nuits[0]['id'] == nuit, 'Copies de nuit')
        exiger(nuits[0].get('measurements') is detail, 'Contenu de la copie de nuit')
        avant = 'avant-maj-20261118-035959'
        (a / 'backups' / f'hub-{avant}.sql.gz').write_bytes(copie)
        hote.passage(a)
        ident = c.demande(admin, 'preview', source=avant)
        c.tache(admin, ident, 'preview')
        # La date retenue est celle des données : une vieille copie téléchargée aujourd'hui ne rassure pas.
        def telecharger(source, jours=None):
            if jours is not None:
                faite = int(time.time()) - jours * 86400
                os.utime(a / 'backups' / f'hub-{source}.sql.gz', (faite, faite))
                hote.passage(a)
            ident = c.demande(admin, 'download', source=source)
            date = c.tache(admin, ident, 'download')['metadata']['date']
            c.appel('GET', f'{SAUVEGARDES}/{ident}', admin)
            return date, c.appel('GET', SAUVEGARDES, admin)['last_download_utc']

        marque.unlink()
        date, retenue = telecharger(nuit, 40)
        exiger(retenue == date, 'Date de la copie téléchargée')
        verifier_alerte(1)
        recente, retenue = telecharger(avant, 10)
        exiger(retenue == recente, 'Date de la copie plus récente')
        verifier_alerte(0)
        exiger(telecharger(nuit)[1] == recente, 'Une ancienne copie fait oublier la plus récente')
        verifier_alerte(0)
        ident = c.demande(admin, 'preview', source=nuit)
        exiger(c.tache(admin, ident, 'preview')['metadata']['bases'] == 1, 'Aperçu de la nuit')
        c.appel('POST', SAUVEGARDES, admin, {'action': 'upload', 'size': (9 << 30) + 1}, codes=(413,))
    log = journal(a, 'depart', confidentiel)
    exiger('téléchargement par le compte' in log, 'Téléchargement absent du journal')
    print('3. Perte du premier serveur et de sa base. Installation sur une base vide')
    shutil.rmtree(a)
    exiger(grappe_jetable() == pg, 'Changement de grappe')
    psql(pg, 'DROP DATABASE hub')
    psql(pg, 'CREATE DATABASE hub OWNER hub')
    exiger(psql(pg, "SELECT count(*) FROM pg_tables WHERE schemaname='public'", 'hub') == '0',
           'La nouvelle base devrait être vide')
    nouvelle = installer(b, pg)
    confidentiel.extend(v for k, v in nouvelle.items() if not k.startswith('WG_'))
    with serveur(binaire, 'neuf', b, pg, temporaire) as c:
        admin = c.connexion('admin', temporaire)
        confidentiel.append(admin)
        c.appel('GET', BASE, admin, codes=(404,))
        exiger(c.appel('GET', TRACES, admin)['hours'] != 73
               and (b / 'data/tls/ca.pem').read_bytes() != ac.read_bytes(), 'Installation neuve attendue')
        print('4. Refus du fichier tronqué, puis aperçu de la copie intacte')
        invalide = c.televerser(admin, archive[:-8])
        c.tache(admin, invalide, 'preview', 'failed')
        c.appel('POST', SAUVEGARDES, admin, {'action': 'restore', 'source': invalide, 'confirm': True},
                codes=(409,))
        exiger(lire_env(b) == nouvelle, 'Configuration modifiée par un aperçu en échec')
        c.appel('GET', BASE, admin, codes=(404,))
        # Une heure sans données : l'envoi expire.
        abandon = c.demande(admin, 'upload', size=len(archive))
        chemin = f'{SAUVEGARDES}/{abandon}?offset='
        c.appel('POST', chemin + '0', admin, archive[:8], codes=(202,))
        c.vieillir('upload.part')
        c.appel('POST', chemin + '8', admin, archive[8:16], codes=(409,))
        exiger(not (b / 'data/updates/.sauvegarde/upload.part').exists(), 'Envoi abandonné non purgé')
        # Plus d'une heure en tout, mais des données arrivent toujours : l'envoi va au bout.
        apercu = c.televerser(admin, archive, lent=True)
        details = c.tache(admin, apercu, 'preview')['metadata']
        exiger(details.get('measurements') is detail, 'Contenu annoncé avant restauration')
        exiger(details['bases'] == 1 and details['comptes'] == 2 and details['date'] and details['version'],
               'Contenu annoncé dans l’aperçu')
        (b / 'volume-plein').touch()
        hote.passage(b)
        blocage = c.tache(admin, apercu, 'preview')
        exiger(blocage['free'] < blocage['needed'], 'Espace PG insuffisant non relevé')
        c.appel('POST', SAUVEGARDES, admin, {'action': 'restore', 'source': apercu, 'confirm': True},
                codes=(507,))
        (b / 'volume-plein').unlink()
        hote.passage(b)
        c.appel('POST', SAUVEGARDES, admin, {'action': 'restore', 'source': apercu}, codes=(400,))
        c.appel('GET', BASE, admin, codes=(404,))
        exiger(lire_env(b) == nouvelle, 'Changement avant confirmation')
        restauration = c.demande(admin, 'restore', source=apercu, confirm=True)

    # La demande est déposée, le serveur arrêté, les connexions à PostgreSQL fermées.
    print('5. Refus simulé de l’échange, vérification de la base et des réglages précédents')
    (b / 'refuser-echange').touch()
    hote.passage(b)
    (b / 'refuser-echange').unlink()
    exiger(lire_env(b) == nouvelle and (b / 'data/tls/ca.pem').read_bytes() != ac.read_bytes(),
           'Les réglages locaux ne sont pas revenus après refus')
    with serveur(binaire, 'refus', b, pg) as c:
        admin = c.connexion('admin', temporaire)
        c.tache(admin, restauration, 'restore', 'failed')
        c.appel('GET', BASE, admin, codes=(404,))
        apercu = c.televerser(admin, archive)
        c.tache(admin, apercu, 'preview')
        restauration = c.demande(admin, 'restore', source=apercu, confirm=True)
    journal(b, 'refus', confidentiel)
    print('6. Restauration par l’hôte et redémarrage avec la configuration restaurée')
    debut = datetime.fromisoformat(psql(pg, 'SELECT clock_timestamp()'))
    hote.passage(b)
    fin = datetime.fromisoformat(psql(pg, 'SELECT clock_timestamp()'))
    journal(b, 'neuf', confidentiel)
    instance = comparer(pg, copie, detail, meta['hub_instance_id'], debut, fin)
    exiger(any((b / 'backups').glob('hub-avant-restauration-*.sql.gz')), 'Copie de retour absente')
    exiger(psql(pg, "SELECT identifier = chr(27) || chr(127) FROM bases WHERE mountpoint='SAUV1'", 'hub')
           == 't', 'Les caractères ESC et DEL doivent traverser la sauvegarde')
    exiger((b / 'data/antex/ngs20.atx').stat().st_size == 5 << 20 and
           (b / 'data/antex/ngs20.atx').stat().st_mode & 0o777 == 0o644, 'Taille et droits de la calibration')
    restauree = lire_env(b)
    exiger(restauree['DB_PASSWORD'] == nouvelle['DB_PASSWORD']
           and all(restauree[k] == origine[k] for k in ('JWT_SECRET', 'MAPI_PASSWORD', 'HOST_AGENT_TOKEN')),
           'Paramètres locaux ou secrets de l’installation')
    exiger(not (b / '.env').stat().st_mode & 0o077, 'Droits de lecture du .env trop larges')
    exiger((b / 'wg-factice/hub-server.key').read_bytes() == cle_wg
           and (b / 'wg-factice/wghub.base').read_bytes() == b'[Interface]\nAddress = 10.88.0.1/24\nListenPort = 51999\nPrivateKey = ' + cle_wg,
           'Clé du serveur WireGuard et configuration locale')
    for nom, texte in temoins.items():
        exiger((b / nom).read_text() == texte, f'Fichier local différent après restauration ({nom})')
    exiger(not (b / enregistrement).exists(), 'Un enregistrement est revenu avec la sauvegarde')
    with serveur(binaire, 'retour', b, pg) as c:
        admin = c.connexion('admin', mdp)
        vue = c.connexion('lecture', lecteur)
        confidentiel.extend([admin, vue])
        c.tache(admin, restauration, 'restore')
        c.appel('GET', SAUVEGARDES, vue, codes=(403,))
        point = c.appel('GET', BASE, admin)
        exiger((point['mountpoint'], point['lat'], point['lon']) == ('SAUV1', 45.1, 3.2), 'Base restaurée')
        traces = c.appel('GET', TRACES, admin)
        exiger(traces['enabled'] and traces['hours'] == 73 and traces['origin'] == 'reglage',
               'Réglage de conservation restauré')
        print('7. Retour de la Station avec son ancien jeton et son AC épinglée')
        retour = c.station(ac, jeton)
        exiger(retour['update_signing_key'] == meta['update_signing_key'], 'Clé de publication différente')
        exiger(retour['hub_instance_id'] and retour['hub_instance_id'] != meta['hub_instance_id'],
               'Identifiant d’instance inchangé')
        exiger(retour['hub_instance_id'] == instance, 'Identité différente de celle de la base restaurée')
        c.appel('GET', EVENEMENTS, 'st1.' + 'x' * 12 + '.' + 'y' * 32, codes=(401,), ac=ac)
    journal(b, 'retour', confidentiel)
    print('Sauvegarde et restauration par Vigie réussies, Station reconnue.')


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--c', type=Path, default=ICI.parent / 'build/mh-backoffice')
    parser.add_argument('--avec-mesures', action='store_true')
    args = parser.parse_args()
    os.umask(0o077)
    pg = grappe_jetable()
    # Superutilisateur, comme le rôle créé par POSTGRES_USER sur un vrai hub : sans ce droit, PostgreSQL
    # refuse d'arrêter un nettoyage automatique en cours, et la reprise échoue au hasard.
    psql(pg, 'CREATE ROLE hub LOGIN SUPERUSER')
    psql(pg, 'CREATE DATABASE hub OWNER hub')
    with tempfile.TemporaryDirectory(prefix='sauvegarde-vigie.') as chemin:
        essai(args.c.resolve(), Path(chemin), pg, args.avec_mesures)


if __name__ == '__main__':
    main()
