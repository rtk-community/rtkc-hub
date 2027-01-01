"""Veille du hub par la machine (deploy/host/veille-hub.py), sur 127.0.0.1 et des dossiers temporaires.

    python3 -m unittest deploy/host/test_veille_hub.py
"""
import fcntl
import http.server
import importlib.util
import json
import os
from pathlib import Path
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from unittest import mock

HERE = Path(__file__).resolve().parent
SCRIPT = HERE / 'veille-hub.py'
spec = importlib.util.spec_from_file_location('veille_hub', SCRIPT)
veille = importlib.util.module_from_spec(spec)
spec.loader.exec_module(veille)


class Faux(http.server.BaseHTTPRequestHandler):
    """Faux back-office (/health), faux webhook et faux Telegram (/bot…), réglables par l'essai."""
    def log_message(self, *a):
        pass

    def do_GET(self):
        self.repondre(self.server.sante[0], self.server.sante[1])

    def do_POST(self):
        corps = json.loads(self.rfile.read(int(self.headers['Content-Length'])))
        self.server.essais += 1
        if self.path.startswith('/bot'):
            self.server.telegram.append((self.path, corps))
            if not self.server.libre.is_set():
                self.server.libre.wait(30)
                return None  # le client est parti
            return self.repondre(200, b'{"ok":true}')
        if self.server.webhook == 200:
            self.server.recus.append(corps)
        self.repondre(self.server.webhook, b'')

    def repondre(self, statut, corps):
        self.send_response(statut)
        if statut == 302:
            self.send_header('Location', '/ailleurs')
        self.send_header('Content-Length', str(len(corps)))
        self.end_headers()
        self.wfile.write(corps)


BON = (200, b'{"status":"ok","db":true,"caster":false}')
# Tâches de fond arrêtées : le hub le dit lui-même et envoie sa propre alerte.
DEGRADE = (200, b'{"status":"degraded","db":true,"caster":true,"poller":false}')
SANS_BASE = (200, b'{"status":"degraded","db":false,"caster":true}')


# Le programme, avec une autre adresse pour l'API de Telegram : possible ici seulement, par le code.
AVEC_TELEGRAM = '''import importlib.util, sys
spec = importlib.util.spec_from_file_location('veille_hub', sys.argv[1])
v = importlib.util.module_from_spec(spec)
spec.loader.exec_module(v)
v.API_TELEGRAM = sys.argv[2]
sys.exit(v.main(sys.argv[3:]))'''


class Machine(unittest.TestCase):
    """Le programme entier, un tour par lancement, comme le minuteur."""

    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.d = Path(d.name)
        (self.d / 'deploy/host').mkdir(parents=True)
        (self.d / 'data/host').mkdir(parents=True)
        (self.d / 'etat').mkdir()
        (self.d / 'run').mkdir()
        shutil.copy(HERE / 'write-host-report.py', self.d / 'deploy/host')
        self.srv = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Faux)
        self.srv.sante, self.srv.webhook, self.srv.recus, self.srv.essais = BON, 200, [], 0
        self.srv.telegram, self.srv.libre = [], threading.Event()
        self.srv.libre.set()
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()
        self.addCleanup(self.srv.server_close)
        self.addCleanup(self.srv.shutdown)
        self.port = self.srv.server_address[1]
        self.regler(self.port)

    def regler(self, port, canal=True):
        url = f'http://127.0.0.1:{self.port}/crochet-secret'
        (self.d / '.env').write_text(f'HUB_HTTP_BIND=127.0.0.1:{port}\n'
                                     + (f'ALERT_WEBHOOK_URL="{url}" # canal\n' if canal else 'ALERT_WEBHOOK_URL=\n'))

    def telegram(self, jeton='1:jeton-secret'):
        with open(self.d / '.env', 'a') as f:
            f.write(f'TELEGRAM_BOT_TOKEN={jeton}\nTELEGRAM_CHAT_ID=42\n')
        return f'http://127.0.0.1:{self.port}'

    def lancer(self, *args, api=None):
        programme = ['-c', AVEC_TELEGRAM, str(SCRIPT), api] if api else [str(SCRIPT)]
        return subprocess.Popen([sys.executable, '-I', *programme, *args], stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                text=True, env={'PATH': os.environ['PATH'], 'HUB_DIR': str(self.d),
                                                'STATE_DIRECTORY': str(self.d / 'etat'),
                                                'RUNTIME_DIRECTORY': str(self.d / 'run')})

    def attendre(self, condition):
        fin = time.monotonic() + 30
        while not condition():
            self.assertLess(time.monotonic(), fin, 'trop long')
            time.sleep(0.02)

    def tour(self, n=1, *args, api=None):
        for _ in range(n):
            with self.lancer(*args, api=api) as p:
                sortie, erreurs = p.communicate(timeout=60)
            r = subprocess.CompletedProcess(args, p.returncode, sortie, erreurs)
            self.assertNotRegex(r.stdout + r.stderr, r'secret|Traceback')
            if not args:
                self.assertEqual(r.returncode, 0, r.stderr)
        return r

    def vue(self):
        return json.loads((self.d / 'data/host/veille.json').read_text())

    def test_hub_arrete_puis_revenu(self):
        self.tour(3)
        self.assertEqual(self.srv.recus, [])
        with socket.socket() as s:  # port sans service
            s.bind(('127.0.0.1', 0))
            self.regler(s.getsockname()[1])
            self.tour(2)
            self.assertEqual(self.srv.recus, [], 'un ou deux échecs : on attend')
            self.tour(4)
        self.assertEqual(len(self.srv.recus), 1, 'un seul message')
        m = self.srv.recus[0]
        self.assertEqual((m['level'], m['source'], m['resolved'], m['mountpoint']), ('critical', 'veille', False, None))
        self.assertIn('le back-office ne répond plus (connexion refusée) depuis le', m['text'])
        self.regler(self.port)
        self.tour(1)
        self.assertEqual(len(self.srv.recus), 1)
        self.tour(4)
        self.assertEqual(len(self.srv.recus), 2, 'un seul « résolu »')
        self.assertTrue(self.srv.recus[1]['resolved'])
        self.assertIn('✅', self.srv.recus[1]['text'])

    def test_base_arretee_courriel_seul(self):
        import email
        import email.policy
        sys.path.insert(0, str(HERE.parents[1] / 'c/rtkc-hub/banc'))
        try:
            from banc import FauxSmtp
        finally:
            sys.path.pop(0)
        serveur = FauxSmtp()
        self.addCleanup(serveur.arreter)
        self.regler(self.port, canal=False)
        with (self.d / '.env').open('a') as f:
            f.write(f'SMTP_URL=smtp://127.0.0.1:{serveur.port}\nSMTP_FROM=Hub <hub@reseau.invalid>\n')
        self.srv.sante = SANS_BASE
        self.tour(4)
        self.assertEqual(len(serveur.messages), 0, 'aucune boîte de veille déclarée')
        with (self.d / '.env').open('a') as f:
            f.write('ALERT_WATCH_EMAIL=veille@reseau.invalid\n')
        self.tour(5)
        self.assertEqual(len(serveur.messages), 1)
        self.srv.sante = BON
        self.tour(4)
        self.assertEqual(len(serveur.messages), 2)
        corps = []
        for m in serveur.messages:
            self.assertEqual(m['a'], ['<veille@reseau.invalid>'])
            corps.append(email.message_from_bytes(m['data'], policy=email.policy.default).get_content())
        self.assertIn('la base de données ne répond plus', corps[0])
        self.assertIn('résolu', corps[1])
        self.assertEqual(self.srv.recus, [])

    def test_base_arretee(self):
        self.srv.sante = SANS_BASE
        self.tour(5)
        self.assertEqual(len(self.srv.recus), 1)
        self.assertIn('la base de données ne répond plus', self.srv.recus[0]['message'])

    def test_reponse_inattendue(self):
        for sante in ((500, b''), (200, b'<html>'), (200, b'[]'), (200, b'{"db":"oui"}')):
            self.srv.sante = sante
            self.assertEqual(veille.sonder('127.0.0.1', self.port), 'hub', sante)
        for sante in (BON, DEGRADE):
            self.srv.sante = sante
            self.assertIsNone(veille.sonder('127.0.0.1', self.port), 'caster ou tâches de fond arrêtés : le hub s\'en charge')

    def test_refuse_ou_sans_reponse(self):
        with socket.socket() as s:
            s.bind(('127.0.0.1', 0))
            self.assertEqual(veille.sonder(*s.getsockname()), 'arrete')
            s.listen()
            self.assertEqual(veille.sonder(*s.getsockname(), delai=0.3), 'bloque')
        self.assertIn('connexion refusée', veille.CAUSES['arrete'])
        self.assertIn('accepte la connexion', veille.CAUSES['bloque'])

    def test_telegram(self):
        self.srv.sante = SANS_BASE
        self.regler(self.port, canal=False)
        api = self.telegram()
        self.tour(5, api=api)
        self.assertEqual(len(self.srv.telegram), 1)
        chemin, corps = self.srv.telegram[0]
        self.assertEqual((chemin, corps['chat_id'], set(corps)), ('/bot1:jeton-secret/sendMessage', '42', {'chat_id', 'text'}))
        self.assertIn('la base de données ne répond plus', corps['text'])
        self.assertEqual(self.vue()['canaux'], ['telegram'])
        self.assertEqual(veille.API_TELEGRAM, 'https://api.telegram.org')

    def test_ni_adresse_ni_jeton_au_journal(self):
        with socket.socket() as s:
            s.bind(('127.0.0.1', 0))
            ferme = f'http://127.0.0.1:{s.getsockname()[1]}'
            self.srv.webhook = 403
            for adresse, jeton, api, attendu in (
                    (ferme + '/secret', '1:secret', ferme, 'impossible (URLError)'),
                    (f'http://127.0.0.1:{self.port}/secret', '1:secret', f'http://127.0.0.1:{self.port}/x', 'refusé (HTTP 403)'),
                    ('secret', '1:secret é', ferme, 'impossible ('),
                    ('http://[secret', '1:se\x01secret', ferme, 'impossible ('),
                    ('http://127.0.0.1:secret/', '1: secret', ferme, 'impossible ('),
                    ('file:///etc/hostname?secret', '1:secret', ferme, 'impossible (')):
                with self.subTest(adresse=adresse):
                    (self.d / '.env').write_text(f'ALERT_WEBHOOK_URL={adresse}\n')
                    self.telegram(jeton)
                    r = self.tour(1, '--essai', api=api)  # « tour » refuse toute trace du secret
                    self.assertEqual(r.returncode, 1)
                    self.assertEqual(r.stderr.count(attendu), 2, r.stderr)

    def test_tour_coupe_pendant_un_envoi(self):
        self.srv.sante = SANS_BASE
        api = self.telegram()
        self.tour(2, api=api)
        self.srv.libre.clear()
        with self.lancer(api=api) as p:
            self.attendre(lambda: self.srv.telegram)
            p.terminate()  # comme systemd au bout de TimeoutStartSec
        self.srv.libre.set()
        self.assertEqual(len(self.srv.recus), 1)
        self.srv.telegram.clear()
        self.tour(1, api=api)
        self.assertEqual((len(self.srv.recus), len(self.srv.telegram)), (1, 1), 'le webhook est déjà servi')
        self.srv.sante = BON
        self.tour(3, api=api)
        self.assertEqual([m['resolved'] for m in self.srv.recus], [False, True])

    def test_essai_reussi_efface_l_avertissement(self):
        (self.d / 'etat/etat.json').write_text('{"envoi":{"ok":false,"at":1700000000}}')
        self.tour(1)
        self.assertIs(self.vue()['envoi_ok'], False)
        self.assertEqual(self.tour(1, '--essai').returncode, 0)
        self.tour(1)
        self.assertIs(self.vue()['envoi_ok'], True)

    def test_essai_reussi_pendant_une_panne(self):
        self.srv.sante, self.srv.webhook = SANS_BASE, 500
        self.tour(5)
        self.assertIs(self.vue()['envoi_ok'], False)
        self.srv.webhook = 200
        self.assertEqual(self.tour(1, '--essai').returncode, 0)
        self.tour(1)
        self.assertIs(self.vue()['envoi_ok'], True)
        self.assertEqual([m['level'] for m in self.srv.recus], ['info', 'critical'], 'l\'annonce due part aussitôt')

    def test_essai_pendant_un_tour(self):
        self.tour(1)
        fichier = self.d / 'etat/etat.json'
        with open(self.d / 'run/verrou') as f:
            fcntl.flock(f, fcntl.LOCK_EX)
            with self.lancer('--essai') as p:
                self.assertIn('message envoyé', p.stdout.readline())
                time.sleep(0.3)
                etat = json.loads(fichier.read_text())
                self.assertNotIn('envoi', etat, 'l\'essai attend la fin du tour')
                fichier.write_text(json.dumps({**etat, 'echecs': 2}))
                fcntl.flock(f, fcntl.LOCK_UN)
                p.communicate(timeout=30)
        etat = json.loads(fichier.read_text())
        self.assertEqual((etat['echecs'], etat['envoi']['ok']), (2, True))

    def test_nouveaux_essais_espaces(self):
        etat, envois = {}, []
        for minute in range(200):
            veille.tour(etat, 'base', False, ['webhook'], lambda c, m, r: envois.append(minute) and False, 60 * minute)
        self.assertEqual(envois, [2, 3, 5, 10, 25, 85, 145])
        envois.clear()
        for minute in range(200):
            veille.tour(etat, None, False, ['webhook'], lambda c, m, r: envois.append(minute) and False, 60 * minute)
        self.assertEqual(envois, [1, 2, 4, 9, 24, 84], '« résolu » : abandonné ensuite')

    def test_un_canal_sur_deux(self):
        etat = {}
        for minute in range(3):
            veille.tour(etat, 'base', False, ['webhook', 'telegram'], lambda c, m, r: c == 'telegram', 60 * minute)
        self.assertEqual((etat['servis'], etat['envoi']['ok']), (['telegram'], False))

    def test_canal_en_panne(self):
        self.srv.sante, self.srv.webhook = SANS_BASE, 500
        self.tour(5)
        self.assertEqual((self.srv.recus, self.srv.essais), ([], 2), 'essayé de nouveau après 1 min, puis 2')
        self.assertIs(self.vue()['envoi_ok'], False)
        self.srv.webhook = 200
        self.tour(2)
        self.assertEqual(len(self.srv.recus), 1)
        self.assertIs(self.vue()['envoi_ok'], True)

    def test_canal_revenu_apres_la_panne(self):
        self.srv.sante, self.srv.webhook = SANS_BASE, 302
        self.tour(4)
        self.srv.sante = BON
        self.tour(3)
        self.srv.webhook = 200
        self.tour(3)
        self.assertEqual([m['resolved'] for m in self.srv.recus], [True])
        self.assertRegex(self.srv.recus[0]['message'], r'du \d\d/\d\d à \d\d:\d\d au ')

    def test_sans_canal(self):
        self.srv.sante = SANS_BASE
        self.regler(self.port, canal=False)
        self.tour(5)
        self.assertEqual(self.srv.recus, [])
        self.assertEqual(self.vue()['canaux'], [], 'Vigie le dit')
        self.regler(self.port)
        self.tour(1)
        self.assertEqual(self.vue()['canaux'], ['webhook'])
        self.assertEqual(self.srv.recus, [], 'compte repris de zéro')

    def test_mise_a_jour_en_cours(self):
        self.srv.sante = SANS_BASE
        (self.d / 'backups').mkdir()
        with open(self.d / 'backups/.maj.verrou', 'w') as f:
            self.tour(1)
            fcntl.flock(f, fcntl.LOCK_EX)
            self.tour(5)
            self.assertEqual(self.srv.recus, [])
        self.tour(2)
        self.assertEqual(len(self.srv.recus), 1, 'encore en panne après la mise à jour')

    def test_mise_a_jour_sans_fin(self):
        etat, recus = {}, []
        for i in range(veille.MAJ_MAX + 5):
            veille.tour(etat, 'hub', True, ['webhook'], lambda c, m, r: recus.append(m) or True, 1000 + 60 * i)
        self.assertEqual(len(recus), 1)

    def test_message_d_essai(self):
        r = self.tour(1, '--essai')
        self.assertEqual((r.returncode, len(self.srv.recus)), (0, 1))
        self.regler(self.port, canal=False)
        self.assertEqual(self.tour(1, '--essai').returncode, 1)

    def test_disque_plein(self):
        """Dossier de l'état lisible, impossible à écrire : un seul message, puis un seul « résolu »."""
        for avant in (0, 2):
            with self.subTest(echecs_deja_notes=avant):
                self.srv.sante = SANS_BASE
                if avant:
                    self.tour(avant)
                (self.d / 'etat/etat.json.tmp').mkdir()  # l'écriture échoue, même pour root
                self.tour(8 - avant)
                self.assertEqual([m['resolved'] for m in self.srv.recus], [False])
                (self.d / 'etat/etat.json.tmp').rmdir()
                self.tour(1)
                self.assertFalse((self.d / 'run/etat.json').exists(), 'le disque a repris')
                self.srv.sante = BON
                self.tour(4)
                self.assertEqual([m['resolved'] for m in self.srv.recus], [False, True])
                self.srv.recus.clear()

    def test_etat_abime(self):
        for contenu in ('', '{', '[]', '{"echecs":"x"}', '{"panne":"autre"}', '{"panne":"hub"}', '{"fin":{}}', '{"fin":3}',
                        '{"attente":3}', '{"attente":{"webhook":"x"}}'):
            (self.d / 'etat/etat.json').write_text(contenu)
            self.tour(1)
            self.assertEqual(json.loads((self.d / 'etat/etat.json').read_text())['bons'], 1, contenu)

    def test_droits_et_ecriture_rare(self):
        self.tour(1)
        self.assertEqual((self.d / 'etat/etat.json').stat().st_mode & 0o777, 0o600)
        avant = self.vue()['at'], (self.d / 'data/host/veille.json').stat().st_ino
        self.tour(1)
        self.assertEqual((self.vue()['at'], (self.d / 'data/host/veille.json').stat().st_ino), avant)


class Reglages(unittest.TestCase):
    def test_env(self):
        with tempfile.TemporaryDirectory() as d:
            f = Path(d) / '.env'
            f.write_text('# A=1\nA=un # note\nB="deux # pas une note"\nC=\'x\' # y\nD=a#b\nE=\nexport F=6\nA=dernier\n')
            self.assertEqual(veille.lire_env(f), {'A': 'dernier', 'B': 'deux # pas une note', 'C': 'x', 'D': 'a#b', 'E': '', 'F': '6'})
            self.assertEqual(veille.lire_env(Path(d) / 'absent'), {})

    def test_env_comme_docker_compose(self):
        cas = (('=a', 'a'), (' = a', 'a'), (': a', 'a'), ('= "a # b" # c', 'a # b'), (" = 'a$B'", 'a$B'), ("='a\\'b'", "a'b"),
               ('="a\\"b\\\\"', 'a"b\\'), ('="a\\nb"', 'a\nb'), ('="a\nb"', 'a\nb'), ('=a\\nb', 'a\\nb'), ('=a#b', 'a#b'), ('=a #b', 'a'),
               ('=a\r', 'a'), ('=$AUTRE/x', 'autre/x'), ('="${AUTRE}/x"', 'autre/x'), ('=${VIDE:-d}', 'd'), ('=${VIDE}', ''),
               ('=a$$b', 'a$b'), ('="a\\$AUTRE"', 'a$AUTRE'), ('=x"y"', 'x"y"'), ('=', ''))
        attendu = {f'V{i}': v for i, (_, v) in enumerate(cas)}
        with tempfile.TemporaryDirectory() as d:
            f = Path(d) / '.env'
            f.write_bytes(('\ufeffAUTRE=autre\n' + ''.join(f'{"export " * (i % 2)}V{i}{t}\n' for i, (t, _) in enumerate(cas))).encode())
            lu = veille.lire_env(f)
            self.assertEqual({k: lu.get(k) for k in attendu}, attendu)
            # Le vrai Docker Compose, là où il est installé (il ne lui faut pas de moteur ici).
            if shutil.which('docker') is None or subprocess.run(['docker', 'compose', 'version'], capture_output=True).returncode:
                return
            (Path(d) / 'docker-compose.yml').write_text('services:\n  a:\n    image: x\n    environment:\n' + ''.join(
                f'      {k}: "${{{k}:-}}"\n' for k in attendu))
            r = subprocess.run(['docker', 'compose', 'config', '--format', 'json'], cwd=d, capture_output=True, text=True,
                               env={'PATH': os.environ['PATH'], 'HOME': os.environ.get('HOME', d)}, timeout=60)
            self.assertEqual(r.returncode, 0, r.stderr)
            vrai = json.loads(r.stdout)['services']['a']['environment']
            self.assertEqual({k: v.replace('$$', '$') for k, v in vrai.items()}, attendu)

    def test_adresse(self):
        for env, attendu in (({}, ('127.0.0.1', 80)), ({'HUB_HTTP_PORT': '8081'}, ('127.0.0.1', 8081)),
                             ({'HUB_HTTP_BIND': '127.0.0.1:8080', 'HUB_HTTP_PORT': '80'}, ('127.0.0.1', 8080)),
                             ({'HUB_HTTP_BIND': '0.0.0.0:80'}, ('127.0.0.1', 80)),
                             ({'HUB_HTTP_BIND': '192.0.2.8:x'}, ('192.0.2.8', 80))):
            self.assertEqual(veille.adresse(env), attendu)

    def test_canaux(self):
        self.assertEqual(veille.canaux({'TELEGRAM_BOT_TOKEN': 'x'}), [])
        self.assertEqual(veille.canaux({'TELEGRAM_BOT_TOKEN': 'x', 'TELEGRAM_CHAT_ID': '1', 'ALERT_WEBHOOK_URL': 'u'}),
                         ['webhook', 'telegram'])


class VeilleurExterieur(unittest.TestCase):
    """docs/exploitation/veille.md : ce que la page dit de sonder existe, et son exemple voit une base arrêtée."""
    PAGE = (HERE.parents[1] / 'docs/exploitation/veille.md').read_text()

    def test_adresse_servie_par_le_frontal(self):
        chemins = set(re.findall(r'https://<PUBLIC_API_NAME>(/[^`\s]*)`', self.PAGE))
        self.assertEqual(chemins, {'/health'}, '/rover et les autres pages publiques sont éteintes par défaut')
        gabarit = (HERE.parent / 'frontal/nginx.conf.template').read_text()
        servis = re.search(r'location ~ (\^/\(rover\|\S+) \{', gabarit).group(1)
        self.assertRegex('/health', servis)

    def test_exemple(self):
        ligne, = re.findall(r'^\*/5 \* \* \* \* (curl .*/health .*)$', self.PAGE, re.M)
        with tempfile.TemporaryDirectory() as d:
            faux = Path(d) / 'curl'
            faux.write_text('#!/bin/sh\ncase "$*" in */health) cat "$0.sante"; exit "$(cat "$0.code")";; esac\necho "$*" >> "$0.envois"\n')
            faux.chmod(0o755)
            for corps, code, envois in ((BON[1], 0, 0), (DEGRADE[1], 0, 0), (SANS_BASE[1], 0, 1), (b'', 28, 1)):
                Path(f'{faux}.sante').write_bytes(corps)
                Path(f'{faux}.code').write_text(str(code))
                Path(f'{faux}.envois').write_text('')
                subprocess.run(['sh', '-c', ligne], env={'PATH': f'{d}:{os.environ["PATH"]}'}, timeout=30)
                self.assertEqual(len(Path(f'{faux}.envois').read_text().splitlines()), envois, corps)


class RetourReseau(unittest.TestCase):
    def setUp(self):
        self.dossier = tempfile.TemporaryDirectory()
        self.addCleanup(self.dossier.cleanup)
        self.racine = Path(self.dossier.name)
        (self.racine / 'docker-compose.yml').touch()
        self.etat = {'Status': 'exited', 'Error': 'failed to bind host port 192.0.2.29:80/tcp: cannot assign requested address'}
        self.ports = {'8080/tcp': [{'HostIp': '127.0.0.1'}, {'HostIp': '192.0.2.29'}],
                      '8443/tcp': [{'HostIp': '192.0.2.30'}]}
        self.locales = ['127.0.0.1', '192.0.2.29', '192.0.2.30']
        self.ids = 'a' * 64
        self.actions = []
        self.boucle = True

    def lancer(self, commande, **kw):
        self.assertEqual(kw['cwd'], self.racine)
        self.assertGreater(kw['timeout'], 0)
        if commande == ['docker', 'compose', 'ps', '-aq', 'backoffice']:
            retour = self.ids
        elif commande[:2] == ['docker', 'inspect']:
            retour = json.dumps(self.etat) + '\n' + json.dumps(self.ports)
        elif commande == ['ip', '-j', 'route', 'get', '127.0.0.3']:
            retour = json.dumps([{'type': 'local' if self.boucle else 'unicast', 'dst': '127.0.0.3'}])
        elif commande == ['ip', '-j', 'address', 'show']:
            retour = json.dumps([{'addr_info': [{'local': ip} for ip in self.locales]}])
        else:
            self.actions.append(commande)
            retour = ''
        return subprocess.CompletedProcess(commande, 0, stdout=retour)

    def passage(self, age=200, maj=False):
        with mock.patch.object(subprocess, 'run', side_effect=self.lancer), \
             mock.patch.object(veille, 'maj_en_cours', return_value=maj), \
             mock.patch.object(veille, 'dire') as message:
            veille.reprendre_reseau(self.racine, age)
        return ' '.join(x.args[0] for x in message.call_args_list)

    def test_retour_de_la_derniere_adresse(self):
        self.locales.pop()
        self.assertIn('HUB_TLS_PUBLISH_TUNNEL', self.passage())
        self.assertEqual([], self.actions)
        self.locales.append('192.0.2.30')
        self.passage()
        self.assertEqual([['docker', 'start', 'a' * 64]], self.actions)

    def test_boucle_locale_sans_alias_explicite(self):
        self.ports['8443/tcp'].append({'HostIp': '127.0.0.3'})
        self.boucle = False
        self.passage()
        self.assertEqual([], self.actions)
        self.boucle = True
        self.passage()
        self.assertEqual([['docker', 'start', 'a' * 64]], self.actions)

    def test_adresse_changee(self):
        self.locales[1] = '192.0.2.42'
        message = self.passage()
        self.assertIn('HUB_LAN_ADDR', message)
        self.assertIn('docker compose up -d --no-deps backoffice', message)
        self.assertEqual([], self.actions)

    def test_ne_relance_pas_un_arret_ou_un_autre_defaut(self):
        self.passage(maj=True)
        self.passage(age=3600)
        self.etat['Status'] = 'running'
        self.passage()
        self.etat['Status'] = 'exited'
        for erreur in ('', 'port is already allocated', 'cannot assign requested address'):
            self.etat['Error'] = erreur
            self.passage()
        self.assertEqual([], self.actions)

    def test_docker_indisponible(self):
        with mock.patch.object(subprocess, 'run', side_effect=subprocess.TimeoutExpired('docker', 5)):
            veille.reprendre_reseau(self.racine, 200)
        self.assertEqual([], self.actions)


class Installation(unittest.TestCase):
    def test_programme_absent(self):
        """Hub revenu à une version d'avant : l'unité attend le programme, au chemin où il est installé."""
        for script in ('install.sh', 'update.sh'):
            texte = (HERE.parent / script).read_text()
            pose = re.search(r'for u in host backup veille; do\n(.*?)\| rtkc_poser_unite', texte, re.S).group(1)
            r = subprocess.run(['bash', '-euc', 'cd "$1"; u=veille; HUB_DIR=/srv/hub; PWD=/srv/hub; ' + pose, '-', str(HERE.parents[1])],
                               capture_output=True, text=True, timeout=30)
            self.assertIn('\nEnvironment=HUB_DIR=/srv/hub\n', r.stdout, script + r.stderr)
            self.assertIn('\nConditionPathExists=/srv/hub/deploy/host/veille-hub.py\n', r.stdout, script)
            self.assertNotIn('/opt/rtkc-hub', r.stdout, script)

    def test_etat_de_secours_garde(self):
        unite = (HERE / 'rtkc-hub-veille.service').read_text()
        self.assertIn('\nRuntimeDirectoryPreserve=yes\n', unite)
        self.assertNotIn('\nPrivateTmp=', unite)

    def test_posee_et_allumee(self):
        for script in ('install.sh', 'update.sh'):
            texte = (HERE.parent / script).read_text()
            self.assertIn('for u in host backup veille; do', texte, script)
            self.assertRegex(texte, r'systemctl enable --now [^\n]*rtkc-hub-veille\.timer', script)


class PortDuCourriel(unittest.TestCase):
    """Sans port dans SMTP_URL, la veille vise le même que le hub (c/rtkc-hub/src/mail.c)."""

    def test_ports(self):
        for url, attendu, classe in (('smtp://relais.invalid?tls=required', 587, 'SMTP'),
                                     ('smtp://relais.invalid?tls=opportunistic', 587, 'SMTP'),
                                     ('smtp://relais.invalid', 25, 'SMTP'), ('smtps://relais.invalid', 465, 'SMTP_SSL'),
                                     ('smtp://relais.invalid:2525?tls=required', 2525, 'SMTP')):
            with mock.patch.object(veille.smtplib, classe) as relais:
                relais.return_value.send_message.return_value = {}
                veille.courriel({'SMTP_URL': url, 'SMTP_FROM': 'hub@reseau.invalid',
                                 'ALERT_WATCH_EMAIL': 'veille@reseau.invalid'}, 'essai')
                self.assertEqual(relais.call_args.args[:2], ('relais.invalid', attendu), url)

if __name__ == '__main__':
    unittest.main()
