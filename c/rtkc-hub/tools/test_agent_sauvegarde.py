#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Réglages et inventaire sur une arborescence temporaire, sans service ni base."""
import contextlib
import datetime
import fcntl
import gzip
import hashlib
import importlib.util
import io
import json
import os
from pathlib import Path
import re
import runpy
import shutil
import subprocess
import tempfile
import time
import unittest
from unittest.mock import patch

SOURCE = Path(__file__).resolve().parents[3] / 'deploy/host/sauvegarde-vigie.py'


class Agent(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.addCleanup(os.chdir, Path.cwd())
        self.hub = h = Path(tmp.name)
        os.chdir(h)
        for rep in ('c/rtkc-hub', 'data/tls/essai', 'data/backup/.vigie', 'backups',
                    'data/antex', 'data/host', 'data/updates/.sauvegarde', 'simulation'):
            (h / rep).mkdir(parents=True, exist_ok=True)
        (h / 'c/rtkc-hub/VERSION').write_text('0.1.0')
        module = importlib.util.spec_from_file_location('agent', SOURCE)
        self.a = a = importlib.util.module_from_spec(module)
        module.loader.exec_module(a)
        a.WG = h / 'simulation'
        a.etat['task'] = {}
        (h / '.env').write_text('DB_PASSWORD=local\n')
        (h / '.env.example').write_text('SMTP_URL=\nJWT_SECRET=\nMAPI_PASSWORD=\n')
        (h / 'docker-compose.yml').touch()

    def test_lecture(self):
        d = self.hub / 'data/tls/essai'
        (d / 'temoin').write_bytes(b'A')
        chemin = dict(self.a.fichiers())['data/tls/essai/temoin']
        d.rename(d.with_name('original'))
        d.symlink_to('original', target_is_directory=True)
        with self.assertRaises((OSError, self.a.Refus)):
            with self.a.regulier(chemin):
                pass

    def test_reglages(self):
        contenu = self.hub / 'contenu'
        contenu.mkdir()
        param = contenu / '.env'
        debut = 'DB_PASSWORD=db\nJWT_SECRET=jwt\nMAPI_PASSWORD=api\n'
        for texte in ('valeur' + chr(96) + 'suite', '"mot de passe" # essai', '$' + '{X}'):
            param.write_text(debut + 'SMTP_URL=' + texte + '\n')
            env = self.a.parametres(contenu)['.env'].decode()
            self.assertIn('DB_PASSWORD=local', env)
            self.assertIn("SMTP_URL='", env)
            self.assertNotIn('# essai', env)
        param.write_text(debut + 'SMTP_URL="valeur incomplète\n')
        with self.assertRaisesRegex(self.a.Refus, 'setting'):
            self.a.parametres(contenu)
        self.assertEqual(self.a.etat['task'], {'setting': 'SMTP_URL'})

    def test_dollar(self):
        contenu = self.hub / 'contenu'
        contenu.mkdir()
        # Écriture dans .env, puis valeur que Compose donne au hub.
        for texte, valeur in (('pa$$wd', 'pa$wd'), ('"pa$$wd"', 'pa$wd'), (r'"x\$y"', 'x$y'), (r'"x\\$$y"', r'x\$y'),
                              ("'pa$$wd'", 'pa$$wd'), ('"it\'s$$5"', "it's$5"), (r'"a\"$$b"', 'a"$b')):
            for _ in range(3):
                (contenu / '.env').write_text('DB_PASSWORD=db\nJWT_SECRET=jwt\nMAPI_PASSWORD=api\nSMTP_URL=' + texte + '\n')
                env = self.a.parametres(contenu)['.env'].decode()
                texte = next(x for x in env.splitlines() if x.startswith('SMTP_URL='))[9:]
                attendu = ('"' + valeur.replace('\\', '\\\\').replace('$', '$$') + '"' if "'" in valeur
                           else "'" + valeur + "'")
                self.assertEqual(texte, attendu)

    def test_tunnel_eteint(self):
        a, contenu = self.a, self.hub / 'data/backup/.vigie/travail/contenu'
        cle = contenu / a.CLE
        cle.parent.mkdir(parents=True)
        cle.write_bytes(b'A' * 43 + b'=\n')
        (contenu / 'data/wireguard').mkdir(parents=True)
        (contenu / 'data/wireguard/peers.conf').write_text('# essai\n')
        debut = 'DB_PASSWORD=db\nJWT_SECRET=jwt\nMAPI_PASSWORD=api\nWG_ENABLE='
        (contenu / '.env').write_text(debut + '1\n')
        with self.assertRaisesRegex(a.Refus, 'tunnel'):
            a.parametres(contenu)
        with (self.hub / '.env').open('a') as f:
            f.write('WG_ENABLE=1\n')
        with self.assertRaisesRegex(a.Refus, 'tunnel'):
            a.parametres(contenu)
        (self.hub / '.env').write_text('DB_PASSWORD=local\nWG_ENABLE=0\n')
        (contenu / '.env').write_text(debut + '0\n')
        (contenu / 'manifeste.json').write_text(json.dumps({'sha256': {
            x: '' for x in ('base.sql.gz', '.env', a.CLE, 'data/wireguard/peers.conf')}}))
        a.WG.rmdir()  # Machine neuve, sans WireGuard.
        a.JOURNAL.write_text(json.dumps({'avant': 'avant-restauration-20261226-220000', 'phase': 'arret'}))
        a.poser()
        self.assertIn('JWT_SECRET=jwt', (self.hub / '.env').read_text())
        self.assertFalse(a.WG.exists())
        garde = a.PRIVE / 'avant-restauration-20261226-220000/import' / a.CLE
        self.assertEqual(garde.read_bytes(), cle.read_bytes())

    def test_reseau_frontal(self):
        # Vrais fichiers du dépôt : ce sont eux qui disent quels réglages de la copie sont repris.
        for nom in ('docker-compose.yml', '.env.example'):
            shutil.copy(SOURCE.parents[2] / nom, self.hub / nom)
        contenu = self.hub / 'contenu'
        contenu.mkdir()
        (contenu / '.env').write_text('DB_PASSWORD=db\nJWT_SECRET=jwt\nMAPI_PASSWORD=api\nPUBLIC_API_NAME=hub.example\n'
                                      'FRONTAL_SUBNET_PREFIX=172.30.5\nHUB_FRONTAL_CHECK=172.30.5.2:443\n'
                                      'HUB_TRUSTED_PROXIES=172.30.5.2\n')
        for ici in ({'FRONTAL_SUBNET_PREFIX': '10.20.30', 'HUB_FRONTAL_CHECK': '10.20.30.2:443',
                     'HUB_TRUSTED_PROXIES': '10.20.30.2'},
                    # Préfixe par défaut, donc absent des réglages.
                    {'HUB_FRONTAL_CHECK': '172.31.254.2:443', 'HUB_TRUSTED_PROXIES': '172.31.254.2'}, {}):
            (self.hub / '.env').write_text('DB_PASSWORD=local\n' + ''.join(f'{k}={v}\n' for k, v in ici.items()))
            env = self.a.environnement(self.a.parametres(contenu)['.env'], True)
            self.assertIn('hub.example', env['PUBLIC_API_NAME'])
            self.assertEqual({k: v for k, v in env.items() if 'FRONTAL' in k or 'PROXIES' in k}, ici)

    def test_serveur_meteo(self):
        # Refuser ou forcer le serveur météo dépend de cette machine, pas de celle de la copie.
        for nom in ('docker-compose.yml', '.env.example'):
            shutil.copy(SOURCE.parents[2] / nom, self.hub / nom)
        contenu = self.hub / 'contenu'
        contenu.mkdir()
        (contenu / '.env').write_text('DB_PASSWORD=db\nJWT_SECRET=jwt\nMAPI_PASSWORD=api\nPUBLIC_API_NAME=hub.example\n'
                                      'HUB_METEO=on\nHUB_METEO_IMAGE=ailleurs.example/meteo:1\n')
        for ici in ({'HUB_METEO': 'off'}, {}):
            (self.hub / '.env').write_text('DB_PASSWORD=local\n' + ''.join(f'{k}={v}\n' for k, v in ici.items()))
            env = self.a.environnement(self.a.parametres(contenu)['.env'], True)
            self.assertIn('hub.example', env['PUBLIC_API_NAME'])
            self.assertEqual({k: v for k, v in env.items() if 'METEO' in k}, ici)

    def test_adresse_stations(self):
        # Le hub annonce aux Stations la première adresse de HUB_TLS_SANS (mh_station_base_url).
        for nom in ('docker-compose.yml', '.env.example'):
            shutil.copy(SOURCE.parents[2] / nom, self.hub / nom)
        contenu = self.hub / 'contenu'
        contenu.mkdir()
        ici = '192.168.2.9,127.0.0.1,10.88.0.1'
        for copie, attendu in (
                ('192.168.1.8,127.0.0.1,10.88.0.1', ici),
                ('192.168.1.8,hub.example,127.0.0.1,stations.example', ici + ',hub.example,stations.example'),
                ('"hub.example, 2001:db8::8, 192.168.2.9" # copie', ici + ',hub.example'),
                (None, ici)):
            (contenu / '.env').write_text('DB_PASSWORD=db\nJWT_SECRET=jwt\nMAPI_PASSWORD=api\n'
                                          'PUBLIC_API_NAME=hub.example\nHUB_LAN_ADDR=192.168.1.8\n'
                                          + (f'HUB_TLS_SANS={copie}\n' if copie else ''))
            for locale in (ici, f"'{ici}' # cette machine"):
                (self.hub / '.env').write_text(f'DB_PASSWORD=local\nHUB_LAN_ADDR=192.168.2.9\nHUB_TLS_SANS={locale}\n')
                env = self.a.parametres(contenu)['.env'].decode()
                valeurs = self.a.environnement(env.encode(), True)
                self.assertEqual(valeurs['HUB_LAN_ADDR'], '192.168.2.9')
                self.assertEqual(valeurs['HUB_TLS_SANS'], attendu if copie else locale)
            # La mise à jour suivante garde l'adresse de cette machine en tête.
            suite = runpy.run_path(str(SOURCE.parents[1] / 'adresse-stations.py'))['preparer'](env)
            self.assertIn('\nHUB_TLS_SANS=192.168.2.9,', suite)

    def test_adresses_publiques(self):
        # L'adresse IP de l'ancienne machine devient celle de cette machine. Un nom DNS, ou l'adresse
        # publique d'une box, suit la copie.
        for nom in ('docker-compose.yml', '.env.example'):
            shutil.copy(SOURCE.parents[2] / nom, self.hub / nom)
        contenu = self.hub / 'contenu'
        contenu.mkdir()
        ancienne = 'HUB_LAN_ADDR=192.168.1.8\nHUB_TLS_SANS=192.168.1.8,127.0.0.1\n'
        serveur = 'HUB_LAN_ADDR=127.0.0.2\nHUB_TLS_PUBLISH_LAN=203.0.113.8\n'
        ici = 'HUB_LAN_ADDR=192.168.2.9\nWG_ENDPOINT=192.168.2.9:51820\n'
        # Box : le certificat porte son adresse publique, pour les Stations distantes.
        box = ('HUB_LAN_ADDR=192.168.1.8\nHUB_TLS_SANS=192.168.1.8,127.0.0.1,198.51.100.7\n'
               'WG_ENDPOINT=198.51.100.7:51820\nHUB_PUBLIC_CASTER_HOST=198.51.100.7\n'
               'HUB_PUBLIC_URL=http://192.168.1.8/')
        meme = 'HUB_LAN_ADDR=192.168.1.8\nHUB_TLS_SANS=192.168.1.8,127.0.0.1\nWG_ENDPOINT=192.168.1.8:51820\n'
        v6 = 'HUB_TLS_PUBLISH_LAN=[2001:db8::8]\n'
        ici6 = 'HUB_TLS_PUBLISH_LAN=2001:db8::9\n'
        public = ancienne + 'HUB_PUBLIC_CASTER_HOST=192.168.1.8\nHUB_PUBLIC_CASTER_PORT=2102'
        for cle, copie, locale, attendu in (
                # install.sh écrit l'adresse de la machine ; le port d'écoute est repris de la copie.
                ('WG_ENDPOINT', ancienne + 'WG_ENDPOINT=192.168.1.8:51820', ici, '192.168.2.9:51820'),
                ('WG_ENDPOINT', serveur + 'WG_ENDPOINT=203.0.113.8:51999', ici, '192.168.2.9:51999'),
                ('WG_ENDPOINT', ancienne + 'WG_ENDPOINT=192.168.1.8:51820',
                 "WG_ENDPOINT='hub-neuf.example:51820' # nom d'ici\n", 'hub-neuf.example:51820'),
                ('WG_ENDPOINT', 'HUB_TLS_SANS=127.0.0.1,2001:db8::8\nWG_ENDPOINT="[2001:db8::8]:51820"', ici,
                 '192.168.2.9:51820'),
                ('WG_ENDPOINT', ancienne + 'WG_ENDPOINT=198.51.100.7:51820', ici, '198.51.100.7:51820'),
                ('WG_ENDPOINT', ancienne + 'WG_ENDPOINT=hub.example:51820', ici, 'hub.example:51820'),
                ('WG_ENDPOINT', ancienne + 'WG_ENDPOINT=192.168.1.8:51820', '', '192.168.1.8:51820'),
                ('HUB_PUBLIC_CASTER_HOST', ancienne + 'HUB_PUBLIC_CASTER_HOST=192.168.1.8', ici, '192.168.2.9'),
                ('HUB_PUBLIC_CASTER_HOST', serveur + 'HUB_PUBLIC_CASTER_HOST=203.0.113.8',
                 serveur.replace('.8', '.9'), '203.0.113.9'),
                ('HUB_PUBLIC_CASTER_HOST', ancienne + 'HUB_PUBLIC_CASTER_HOST=198.51.100.7', ici, '198.51.100.7'),
                ('HUB_PUBLIC_CASTER_HOST', ancienne + 'HUB_PUBLIC_CASTER_HOST=ntrip.example', ici, 'ntrip.example'),
                ('HUB_PUBLIC_CASTER_HOST', 'HUB_TLS_SANS=192.168.1.8,10.88.0.1\nHUB_PUBLIC_CASTER_HOST=10.88.0.1',
                 ici, '10.88.0.1'),
                ('HUB_PUBLIC_URL', ancienne + 'HUB_PUBLIC_URL=http://192.168.1.8:8080/hub', ici,
                 'http://192.168.2.9:8080/hub'),
                ('HUB_PUBLIC_URL', ancienne + 'HUB_PUBLIC_URL=https://hub.example', ici, 'https://hub.example'),
                # Même machine réinstallée derrière la même box, puis autre machine.
                ('WG_ENDPOINT', box, meme, '198.51.100.7:51820'),
                ('HUB_PUBLIC_CASTER_HOST', box, meme, '198.51.100.7'),
                ('HUB_TLS_SANS', box, meme, '192.168.1.8,127.0.0.1,198.51.100.7'),
                ('WG_ENDPOINT', box, ici, '198.51.100.7:51820'),
                ('HUB_PUBLIC_URL', box, ici, 'http://192.168.2.9/'),
                ('HUB_TLS_SANS', box, ici, '192.168.2.9,127.0.0.1,10.88.0.1,198.51.100.7'),
                # Adresse déjà réglée ici : reprise entière, port et https compris.
                ('HUB_PUBLIC_URL', ancienne + 'HUB_PUBLIC_URL=http://192.168.1.8:8080/hub',
                 ici + 'HUB_PUBLIC_URL=https://hub-neuf.example:8443/\n', 'https://hub-neuf.example:8443/'),
                ('HUB_PUBLIC_CASTER_HOST', public, ici + 'HUB_PUBLIC_CASTER_HOST=neuf.example\n', 'neuf.example'),
                ('HUB_PUBLIC_CASTER_PORT', public, ici + 'HUB_PUBLIC_CASTER_HOST=neuf.example\n', None),
                ('HUB_PUBLIC_CASTER_PORT', public,
                 ici + 'HUB_PUBLIC_CASTER_HOST=neuf.example\nHUB_PUBLIC_CASTER_PORT=443\n', '443'),
                ('HUB_PUBLIC_CASTER_PORT', public, ici, '2102'),
                ('HUB_PUBLIC_CASTER_PORT', public.replace('192.168.1.8', 'ntrip.example'),
                 ici + 'HUB_PUBLIC_CASTER_HOST=ntrip.example\n', '2102'),
                # IPv6 : crochets devant un port ou dans une adresse web, jamais seuls.
                ('HUB_PUBLIC_URL', ancienne + 'HUB_PUBLIC_URL=http://192.168.1.8:8080/', ici6,
                 "'http://[2001:db8::9]:8080/'"),
                ('WG_ENDPOINT', ancienne + 'WG_ENDPOINT=192.168.1.8:51820', ici6, "'[2001:db8::9]:51820'"),
                ('HUB_PUBLIC_CASTER_HOST', v6 + 'HUB_PUBLIC_CASTER_HOST=2001:db8::8', ici6, '2001:db8::9'),
                ('HUB_PUBLIC_CASTER_HOST', v6 + 'HUB_PUBLIC_CASTER_HOST=2001:DB8:0::8', ici, '192.168.2.9'),
                ('WG_ENDPOINT', v6 + 'WG_ENDPOINT=[2001:db8::8]:51820', ici, '192.168.2.9:51820'),
                ('HUB_TLS_SANS', 'HUB_TLS_SANS=hub.example', ici6, '2001:db8::9,127.0.0.1,10.88.0.1,hub.example'),
                # Machine sans HUB_TLS_SANS : son adresse passe quand même en tête.
                ('HUB_TLS_SANS', 'HUB_TLS_SANS=192.168.1.8,hub.example,127.0.0.1', ici,
                 '192.168.2.9,127.0.0.1,10.88.0.1,hub.example'),
                ('HUB_TLS_SANS', 'HUB_TLS_SANS=192.168.1.8,hub.example', 'HUB_TLS_SANS=\n' + serveur,
                 '203.0.113.8,127.0.0.1,10.88.0.1,hub.example'),
                ('HUB_TLS_SANS', 'HUB_TLS_SANS=192.168.1.8,hub.example', 'HUB_LAN_ADDR=127.0.0.2\n',
                 '127.0.0.1,10.88.0.1,hub.example')):
            with self.subTest(cle=cle, copie=copie, ici=locale):
                (contenu / '.env').write_text('DB_PASSWORD=db\nJWT_SECRET=jwt\nMAPI_PASSWORD=api\n' + copie + '\n')
                (self.hub / '.env').write_text('DB_PASSWORD=local\n' + locale)
                env = self.a.environnement(self.a.parametres(contenu)['.env'], False)
                self.assertEqual(env.get(cle), attendu)

    def test_taille_machine(self):
        for nom in ('docker-compose.yml', '.env.example'):
            shutil.copy(SOURCE.parents[2] / nom, self.hub / nom)
        # Processeurs et mémoire réservés aux services, lus dans le vrai fichier Compose.
        compose = (self.hub / 'docker-compose.yml').read_text()
        cles = set(re.findall(r'^ +(?:cpus|mem_limit|mem_reservation|shm_size|pids_limit|\w+_NUM_THREADS): \$\{([A-Z_]+)',
                              compose, re.M))
        self.assertLessEqual({'HUB_DB_CPUS', 'HUB_DB_MEMORY', 'GINAN_THREADS', 'GINAN_CPUS'}, cles)
        contenu = self.hub / 'contenu'
        contenu.mkdir()
        (contenu / '.env').write_text('DB_PASSWORD=db\nJWT_SECRET=jwt\nMAPI_PASSWORD=api\nPUBLIC_API_NAME=hub.example\n'
                                      + ''.join(f'{k}=16\n' for k in cles))
        (self.hub / '.env').write_text('DB_PASSWORD=local\nHUB_DB_CPUS=2\n')
        env = self.a.environnement(self.a.parametres(contenu)['.env'], True)
        self.assertIn('hub.example', env['PUBLIC_API_NAME'])
        self.assertEqual({k: v for k, v in env.items() if k in cles}, {'HUB_DB_CPUS': '2'})

    def test_restauration_en_attente(self):
        (self.hub / 'deploy').mkdir()
        shutil.copy(SOURCE.parents[1] / 'restore.sh', self.hub / 'deploy')
        (self.hub / 'copie.sql.gz').write_bytes(gzip.compress(b'-- PostgreSQL database dump complete\n'))
        self.a.JOURNAL.touch()
        r = subprocess.run(['bash', 'deploy/restore.sh', 'copie.sql.gz'], input='oui\n', text=True,
                           capture_output=True, timeout=30)
        self.assertEqual(r.returncode, 75)
        self.assertIn('en cours de reprise', r.stderr)

    def test_reprise_avant_demande(self):
        # Vrai script de l'hôte. Les programmes de la machine sont remplacés par des doublures.
        h = self.hub
        shutil.copytree(SOURCE.parent, h / 'deploy/host')
        shutil.copy(SOURCE.parents[1] / 'git-depot.sh', h / 'deploy')
        shutil.copy(SOURCE.parents[1] / 'suivi-maj.py', h / 'deploy')
        (h / 'deploy/host/sauvegarde-vigie.py').write_text(
            "from pathlib import Path\n"
            "j = Path('data/backup/.vigie/reprise.json')\n"
            "with open('ordre', 'a') as f:\n"
            "    print('reprise' if j.exists() else 'inventaire', file=f)\n"
            "if Path('reprise-ratee').exists():\n"
            "    raise SystemExit(1)\n"
            "j.unlink(missing_ok=True)\n")
        maj = h / 'deploy/update.sh'
        maj.write_text('#!/bin/bash\necho maj >> ordre\n')
        maj.chmod(0o700)
        outils = h / 'outils'
        outils.mkdir()
        for nom in ('git', 'docker', 'apt-get', 'journalctl', 'systemctl', 'vcgencmd', 'smartctl', 'lsblk'):
            (outils / nom).write_text('#!/bin/sh\nexit 1\n')
            (outils / nom).chmod(0o700)
        maintenant = datetime.datetime.now(datetime.timezone.utc)
        def date(minutes):
            return (maintenant + datetime.timedelta(minutes=minutes)).strftime('%Y-%m-%dT%H:%M:%SZ')
        (h / 'data/host/agent-installed').write_text('2020-01-01T00:00:00Z\n')

        numeros = iter(range(9))

        def demander(action):
            for nom in ('ordre', 'data/host/action-result.json'):
                (h / nom).unlink(missing_ok=True)
            (h / 'data/host/request.json').write_text(json.dumps({
                'action': action, 'id': date(next(numeros)), 'requested_at': date(0), 'requested_by': 'essai', 'not_after': date(10)}))
            self.a.JOURNAL.touch()
            r = subprocess.run(['bash', str(h / 'deploy/host/rtkc-hub-host.sh')], capture_output=True, text=True, timeout=60,
                               env={'HUB_DIR': str(h), 'HOME': str(h), 'PATH': str(outils) + ':/usr/bin:/bin'})
            ordre = (h / 'ordre').read_text().split() if (h / 'ordre').exists() else r.stderr
            resultat = json.loads((h / 'data/host/action-result.json').read_text())
            self.assertEqual(resultat['action'], action, r.stderr)
            return ordre, resultat

        ordre, resultat = demander('hub-update')
        self.assertEqual(ordre, ['reprise', 'maj', 'inventaire'])
        self.assertTrue(resultat['ok'])
        # Reprise ratée, journal toujours là : aucune mise à jour, le reste passe.
        (h / 'reprise-ratee').touch()
        for action in ('hub-update', 'hub-update@v1.2.3'):
            ordre, resultat = demander(action)
            self.assertEqual(ordre, ['reprise', 'reprise'])
            self.assertTrue(self.a.JOURNAL.exists())
            self.assertFalse(resultat['ok'])
            self.assertEqual(resultat['refus'], 'maj_en_cours')
            self.assertIn("Rien n'a été fait", resultat['output'])
        for nom in ('docker', 'apt-get', 'journalctl', 'systemctl'):
            (outils / nom).write_text('#!/bin/sh\necho "' + nom + ' $1" >> appels\n')
        for action, appel in (('upgrade', 'apt-get -y'), ('prune', 'docker image'), ('reboot', 'systemctl reboot')):
            (h / 'appels').unlink(missing_ok=True)
            _, resultat = demander(action)
            self.assertTrue(resultat['ok'], action)
            self.assertNotIn('refus', resultat)
            self.assertIn(appel, (h / 'appels').read_text().splitlines())

    def test_verrou_pris_un_instant(self):
        # Demande de Vigie pendant le court passage du minuteur : servie tout de suite après lui.
        h = self.hub
        shutil.copytree(SOURCE.parent, h / 'deploy/host')
        shutil.copy(SOURCE.parents[1] / 'git-depot.sh', h / 'deploy')
        (h / 'deploy/host/sauvegarde-vigie.py').write_text("open('ordre', 'w').write('servie')\n")
        with (h / 'backups/.maj.verrou').open('w') as verrou:
            fcntl.flock(verrou, fcntl.LOCK_EX)
            p = subprocess.Popen(['bash', str(h / 'deploy/host/rtkc-hub-host.sh'), '--sauvegarde'], stderr=subprocess.PIPE,
                                 text=True, env={'HUB_DIR': str(h), 'HOME': str(h), 'PATH': '/usr/bin:/bin'})
            fin = time.monotonic() + 4
            while p.poll() is None and time.monotonic() < fin:
                time.sleep(0.1)
            self.assertFalse((h / 'ordre').exists())
        _, erreurs = p.communicate(timeout=60)
        self.assertEqual(p.returncode, 0, erreurs)
        self.assertEqual((h / 'ordre').read_text(), 'servie')

    def test_demande_illisible(self):
        a, demande = self.a, self.hub / 'data/updates/.sauvegarde/request.json'
        bonne = {'id': 'a' * 32, 'action': 'backup', 'source': '', 'actor': 1, 'size': 0, 'at': 1}
        sans_champ = {k: v for k, v in bonne.items() if k != 'at'}
        for contenu in (b'', b'{"id":', b'\xff', b'[' * 1024, b'[]', json.dumps(sans_champ).encode(),
                        json.dumps(bonne).encode() + b' ' * 1024):
            demande.write_bytes(contenu)
            (a.HOST / 'sauvegarde.json').unlink(missing_ok=True)
            journal = io.StringIO()
            with (patch.object(a, 'commande', return_value=b'1000000000|196'),
                  patch.object(a, 'DEPOT', demande.parent), contextlib.redirect_stderr(journal)):
                a.traiter()
            # Retirée, et l'inventaire que lit la page est rafraîchi : une nouvelle demande peut arriver.
            self.assertFalse(demande.exists(), contenu[:20])
            etat = json.loads((a.HOST / 'sauvegarde.json').read_text())
            self.assertGreater(etat['at'], 0)
            self.assertEqual(etat['task'], {})
            self.assertIn('demande illisible', journal.getvalue())

    def test_espace(self):
        a = self.a
        a.etat.clear()
        (self.hub / 'backups/hub-20261226-0200.sql.gz').write_bytes(bytes(1024))
        (self.hub / 'backups/hub-avant-maj-20261226-123000.sql.gz').touch()
        (self.hub / 'backups/hub-avant-restauration-20261226-220000.sql.gz').touch()
        with patch.object(a, 'commande', return_value=b'1000000000|196'):
            a.inventaire()
        # La réserve du disque s'ajoute à ce que la sauvegarde écrit.
        self.assertGreater(a.etat['needed'], a.reserve())
        self.assertLess(a.etat['needed'] - a.reserve(), 129 * a.MIO)
        self.assertEqual({x['kind'] for x in a.etat['nightly']}, {'nightly', 'before_restore', 'before_update'})
        with patch.object(a, 'commande', return_value=b'disque 1 1 9999999 1% /base'):
            _, besoin = a.place_restauration(1024, {'sql_bytes': 400 * a.MIO})
        self.assertLess(besoin - a.reserve(), 130 * a.MIO)

    def test_profil_de_la_copie(self):
        a = self.a
        source = '20261226-0200'
        nuit = self.hub / 'backups' / ('hub-' + source + '.sql.gz')
        nuit.write_bytes(gzip.compress(b'copie'))
        marque = nuit.with_name('.profil-' + nuit.name)
        self.assertEqual(a.profil(nuit), (None, None))
        empreinte = hashlib.sha256(nuit.read_bytes()).hexdigest()
        for detail in (0, 1):
            marque.write_text(f'{detail} {empreinte}\n')
            self.assertEqual(a.profil(nuit), (bool(detail), empreinte))
        marque.write_text('1 tronqué\n')
        with self.assertRaisesRegex(a.Refus, 'incomplete'):
            a.profil(nuit)
        marque.write_text(f'0 {empreinte}\n')
        nuit.write_bytes(gzip.compress(b'autre copie'))
        a.TRAVAIL.mkdir()
        a.etat['nightly'] = [dict(id=source, date=a.utc(0))]
        sortie = a.TRAVAIL / 'copie.tar.gz'
        with patch.object(a, 'noter'), patch.object(a, 'tuyau') as etapes:
            with self.assertRaisesRegex(a.Refus, 'incomplete'):
                a.fabriquer(sortie, source)
            etapes.assert_not_called()
        self.assertFalse(sortie.exists())

    def test_place_detail_apres_copie_legere(self):
        a = self.a
        nuit = self.hub / 'backups/hub-20261226-0200.sql.gz'
        nuit.write_bytes(bytes(1024))
        marque = nuit.with_name('.profil-' + nuit.name)
        marque.write_text('0 ' + hashlib.sha256(nuit.read_bytes()).hexdigest() + '\n')
        with patch.object(a, 'commande', return_value=b'1000000000|196'):
            a.inventaire()
            legere = a.etat['needed']
            (a.HOST / 'agent-installed').touch()
            a.etat.clear()
            demande = dict(id='b' * 32, action='backup', source='', actor=1, size=0,
                           measurements=True, at=int(time.time()))
            (a.DEPOT / 'request.json').write_text(json.dumps(demande))
            with (patch.object(a, 'libre', return_value=legere),
                  patch.object(a, 'fabriquer', side_effect=AssertionError('copie déjà lancée')) as copie,
                  contextlib.redirect_stderr(io.StringIO())):
                a.traiter()
            copie.assert_not_called()
            self.assertEqual(a.etat['task']['error'], 'space')
            self.assertEqual(a.etat['task']['needed'] - legere, 3 * (1000000000 // 3 - 1024))
            a.inventaire()
            self.assertEqual(a.etat['needed'], legere)

    def test_purge(self):
        a = self.a
        (a.HOST / '.sauvegarde-tmp-exemple').write_bytes(b'incomplet')
        (a.HOST / 'autre').touch()
        # Coupure pendant la pose : clés en clair à côté des réglages, dans tous les dossiers où l'agent écrit.
        restes = [self.hub / 'data' / d / '.sauvegarde-tmp-cle' for d in
                  ('tls', 'tls/essai', 'wireguard', 'caster-conf', 'decipede/sous', 'antex', 'updates')]
        restes.append(a.WG / '.sauvegarde-tmp-cle')
        for p in restes:
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_bytes(b'cle')
            (p.parent / 'voisin').touch()
        # Jamais à travers un lien.
        ailleurs = self.hub / 'ailleurs'
        ailleurs.mkdir()
        (ailleurs / '.sauvegarde-tmp-cle').touch()
        (self.hub / 'data/decipede/lien').symlink_to(ailleurs)
        for i in range(5):
            d = a.PRIVE / ('avant-' + str(i) * 32)
            d.mkdir()
            os.utime(d, (i + 1, i + 1))
        a.purger()
        self.assertEqual([p for p in restes if p.exists()], [])
        self.assertTrue(all((p.parent / 'voisin').exists() for p in restes))
        self.assertTrue((ailleurs / '.sauvegarde-tmp-cle').exists())
        self.assertEqual([x.name for x in a.HOST.iterdir()], ['autre'])
        self.assertEqual(sorted(x.name for x in a.PRIVE.iterdir()), ['avant-' + str(i) * 32 for i in (2, 3, 4)])

    def test_droits(self):
        a = self.a
        for nom, mode in [('data/antex/perso.atx', 0o644), ('data/decipede/config', 0o644),
                          ('data/caster-conf/config', 0o644), ('data/tls/ca.pem', 0o644),
                          ('data/tls/ca.key', 0o600), ('.env', 0o600)]:
            self.assertEqual(a.mode_initial(nom), mode)
            a.poser_fichier(self.hub / nom, b'contenu', os.getuid(), mode, os.getgid())
            self.assertEqual((self.hub / nom).stat().st_mode & 0o777, mode)


if __name__ == '__main__':
    unittest.main()
