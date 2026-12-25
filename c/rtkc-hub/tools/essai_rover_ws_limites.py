#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Limites de la passerelle WebSocket des rovers (src/rover_ws.c, src/rover_ws_base.c) et de l'écoute
des événements (src/server.c), sur 127.0.0.1.

Lance le hub C seul sur une base PostgreSQL jetable (tools/base_jetable.sh), devant un faux caster,
puis vérifie :

  1. un client qui envoie des PING sans lire les réponses est coupé (la file de sortie est bornée) ;
     un client qui lit reçoit toutes ses réponses, même par milliers ; un rover qui a pris du retard
     garde sa session, ses trames et ses réponses ;
  2. un rover qui ne lit plus rend sa place en moins d'une minute, en clair comme en TLS ; un rover
     lent (200 ko/s), ou un rover à qui le caster n'envoie rien, garde la sienne ;
  3. la base ne répond plus (la grappe jetable est suspendue) pendant qu'un appareil est connecté :
     le hub continue de répondre et de relayer les corrections ; au retour de la base, l'appareil
     reçoit les événements arrivés entre-temps ;
  4. idem quand l'écoute des événements est à rouvrir : elle l'est au retour de la base ;
  5. le hub s'arrête proprement pendant une lecture en base bloquée, sans rapport d'assainisseur.

  tools/base_jetable.sh python3 -I tools/essai_rover_ws_limites.py [--c build/mh-backoffice-san]

Code de sortie : 0 si tout passe, 1 sinon. Les mots de passe sont tirés au hasard à chaque passage.
"""
import argparse
import base64
import json
import os
import re
import secrets
import shutil
import signal
import socket
import ssl
import subprocess
import sys
import tempfile
import threading
import time
import urllib.request
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI.parent / 'banc'))
sys.path.insert(1, str(ICI))
import banc  # noqa: E402
from passerelle_ws import crc24q, trame_rtcm  # noqa: E402

MIO = 1024 * 1024
echecs = []
passes = 0


def verifier(nom, ok, detail=''):
    global passes
    print(f"  {'ok   ' if ok else 'ÉCHEC'} {nom}" + (f' : {detail}' if detail else ''), flush=True)
    if ok:
        passes += 1
    else:
        echecs.append(nom)


def attendre(condition, delai, pas=0.1):
    fin = time.monotonic() + delai
    while time.monotonic() < fin:
        if condition():
            return True
        time.sleep(pas)
    return bool(condition())


class Caster:
    """Faux caster NTRIP : une trame par seconde, sans arrêt pour un montage « VITE… », rien pour
    « VIDE… ». Garde, par montage, l'heure à laquelle le hub a fermé sa connexion (la session est alors finie)."""

    def __init__(self):
        self.ecoute = socket.socket()
        self.ecoute.bind(('127.0.0.1', 0))
        self.ecoute.listen(64)
        self.port = self.ecoute.getsockname()[1]
        self.ferme = {}
        self.fin = False
        threading.Thread(target=self._accepter, daemon=True).start()

    def _accepter(self):
        while not self.fin:
            try:
                s, _ = self.ecoute.accept()
            except OSError:
                return
            threading.Thread(target=self._servir, args=(s,), daemon=True).start()

    def _servir(self, s):
        montage = '?'
        try:
            tete = b''
            while b'\r\n\r\n' not in tete:
                x = s.recv(4096)
                if not x:
                    return
                tete += x
            montage = tete.split(b' ')[1].decode().lstrip('/')
            s.sendall(b'ICY 200 OK\r\n')
            vite = montage.startswith('VITE')
            bloc = b''.join(trame_rtcm() for _ in range(16)) if vite else trame_rtcm(100)
            s.settimeout(0.5)
            prochaine = time.monotonic()
            reste = b''
            while not self.fin:
                if vite:
                    try:
                        reste = reste or bloc
                        reste = reste[s.send(reste):]
                    except socket.timeout:
                        pass
                    # Le hub en pause ne lit plus : sa fermeture se voit à la lecture.
                    s.setblocking(False)
                    try:
                        if s.recv(4096) == b'':
                            return
                    except BlockingIOError:
                        pass
                    finally:
                        s.settimeout(0.5)
                else:
                    if montage != 'SILENCE' and (not montage.startswith('VIDE') or time.monotonic() >= prochaine):
                        s.sendall(bloc)
                        prochaine = time.monotonic() + 10
                    fin = time.monotonic() + 1
                    while time.monotonic() < fin:
                        try:
                            if s.recv(4096) == b'':
                                return
                        except socket.timeout:
                            pass
        except OSError:
            pass
        finally:
            self.ferme[montage] = time.monotonic()
            s.close()

    def arreter(self):
        self.fin = True
        self.ecoute.close()


class Rover:
    """Client WebSocket de la passerelle. `lire` : un fil lit et range ce qui arrive."""

    def __init__(self, port, montage, lire=True, jeton=None, rcvbuf=0, chemin=None, tls=0):
        tetes = {'Authorization': f'Bearer {jeton}'} if jeton else {}
        if chemin is None:
            r = urllib.request.Request(f'http://127.0.0.1:{port}/api/v1/rover/ws-ticket', method='POST',
                                       data=b'', headers=tetes)
            t = json.load(urllib.request.urlopen(r, timeout=20))['ticket']
            chemin, tetes = f'/api/v1/rover/ntrip/{montage}?ticket={t}', {}
        self.s = socket.socket()
        if rcvbuf:
            self.s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, rcvbuf)
        self.s.settimeout(20)
        self.s.connect(('127.0.0.1', tls or port))
        if tls:
            # Autorité créée par le hub au démarrage : pas l'objet de cet essai.
            ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
            ctx.minimum_version = ssl.TLSVersion.TLSv1_2
            ctx.check_hostname = False
            ctx.verify_mode = ssl.CERT_NONE
            self.s = ctx.wrap_socket(self.s)
        extra = ''.join(f'{k}: {v}\r\n' for k, v in tetes.items())
        self.s.sendall((f'GET {chemin} HTTP/1.1\r\nHost: 127.0.0.1:{port}\r\nUpgrade: websocket\r\n'
                        f'Connection: Upgrade\r\nSec-WebSocket-Version: 13\r\n{extra}Sec-WebSocket-Key: '
                        f'{base64.b64encode(os.urandom(16)).decode()}\r\n\r\n').encode())
        rep = b''
        while b'\r\n\r\n' not in rep:
            x = self.s.recv(1)
            if not x:
                break
            rep += x
        if not rep.startswith(b'HTTP/1.1 101'):
            raise RuntimeError(f'passerelle : {rep[:80]!r}')
        self.data = b''
        self.pongs, self.textes = [], []
        self.rtcm = self.fausses = 0
        self.derniere_rtcm = 0.0
        self.ferme = False
        self.cloture = None
        if lire:
            self.lire()

    def lire(self, debit=0):
        threading.Thread(target=self._lire, args=(debit,), daemon=True).start()

    def _lire(self, debit):
        self.s.settimeout(None)
        while True:
            try:
                x = self.s.recv(debit // 10 if debit else 65536)
            except OSError:
                x = b''
            if not x:
                self.ferme = True
                return
            self.data += x
            self._trames()
            if debit:
                time.sleep(0.1)

    def _trames(self):
        i, d = 0, self.data
        while i + 2 <= len(d):
            op, n, j = d[i] & 15, d[i + 1] & 127, i + 2
            if n == 126:
                n, j = int.from_bytes(d[j:j + 2], 'big'), j + 2
            elif n == 127:
                n, j = int.from_bytes(d[j:j + 8], 'big'), j + 8
            if j + n > len(d):
                break
            c = d[j:j + n]
            if op == 2:
                self.rtcm += 1
                self.derniere_rtcm = time.monotonic()
                if len(c) < 6 or c[0] != 0xD3 or crc24q(c[:-3]) != int.from_bytes(c[-3:], 'big'):
                    self.fausses += 1
            elif op == 8 and len(c) >= 2:
                self.cloture = (int.from_bytes(c[:2], 'big'), json.loads(c[2:]).get('code'), time.monotonic())
            elif op == 10:
                self.pongs.append(c)
            elif op == 1:
                self.textes.append(json.loads(c))
            i = j + n
        self.data = d[i:]

    def ping(self, charge):
        self.s.sendall(bytes([0x89, 0x80 | len(charge)]) + b'\0\0\0\0' + charge)

    def messages(self):
        return [(t.get('event') or {}).get('message') for t in self.textes]

    def fermer(self):
        try:
            self.s.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass
        self.s.close()


class Grappe:
    """La grappe jetable, et elle seule : requêtes, suspension (SIGSTOP) et reprise."""

    def __init__(self, port):
        self.port = port
        self.dossier = Path(self.sql('SHOW data_directory', 'postgres'))
        if not re.search(r'/base-jetable\.[^/]+/donnees$', str(self.dossier)):
            sys.exit(f'essai_rover_ws_limites : {self.dossier} n\'est pas une grappe jetable')
        self.pid = int((self.dossier / 'postmaster.pid').read_text().split()[0])
        self.suspendus = []

    def sql(self, requete, base='essai'):
        r = subprocess.run(['psql', '-X', '-Atq', '-h', '127.0.0.1', '-p', str(self.port), '-U', 'postgres',
                            '-d', base, '-v', 'ON_ERROR_STOP=1', '-c', requete],
                           check=True, timeout=60, capture_output=True, text=True)
        return r.stdout.strip()

    def suspendre(self):
        # Le père d'abord : il ne lance plus personne.
        os.kill(self.pid, signal.SIGSTOP)
        self.suspendus = [self.pid]
        fils = Path(f'/proc/{self.pid}/task/{self.pid}/children').read_text().split()
        for f in map(int, fils):
            try:
                os.kill(f, signal.SIGSTOP)
                self.suspendus.append(f)
            except ProcessLookupError:
                pass

    def reprendre(self):
        for p in reversed(self.suspendus):
            try:
                os.kill(p, signal.SIGCONT)
            except ProcessLookupError:
                pass
        self.suspendus = []


def pire_reponse(port, duree):
    """Pire temps de réponse d'un fichier intégré au hub (route sans base) pendant `duree` s. Les
    routes qui lisent la base attendent la base : ce n'est pas le sujet ici."""
    pire, fin = 0.0, time.monotonic() + duree
    while time.monotonic() < fin:
        t = time.monotonic()
        try:
            with urllib.request.urlopen(f'http://127.0.0.1:{port}/vigie/publiques.css', timeout=8) as r:
                r.read()
        except OSError as e:
            print(f'    {type(e).__name__} après {time.monotonic() - t:.1f} s')
            pire = 99.0
        pire = max(pire, time.monotonic() - t)
        time.sleep(0.2)
    return pire


def essai_ping(port, caster):
    print('1. Réponses aux PING')
    r = Rover(port, 'PINGMUET', lire=False, rcvbuf=4096)
    bloc = (bytes([0x89, 0x80 | 125]) + b'\0\0\0\0' + b'x' * 125) * 512
    envoye, coupe = 0, False
    r.s.settimeout(20)
    try:
        while envoye < 48 * MIO:
            envoye += r.s.send(bloc)
    except OSError as e:
        coupe = not isinstance(e, socket.timeout)
    verifier('client qui envoie des PING sans lire : coupé', coupe and envoye < 24 * MIO,
             f'{envoye / MIO:.1f} Mio envoyés, {"coupé" if coupe else "jamais coupé"}')
    verifier('sa place est rendue', attendre(lambda: 'PINGMUET' in caster.ferme, 5))
    r.fermer()

    r = Rover(port, 'PINGLIT')
    charges = [f'{i:06d}'.encode() + b'y' * 119 for i in range(6000)]
    try:
        for c in charges:
            r.ping(c)
    except OSError:
        pass
    attendre(lambda: len(r.pongs) >= len(charges) or r.ferme, 30)
    verifier('client qui lit : toutes les réponses, dans l\'ordre', r.pongs == charges and not r.ferme,
             f'{len(r.pongs)} réponses sur {len(charges)}')
    n = r.rtcm
    verifier('et les corrections continuent', attendre(lambda: r.rtcm > n + 1, 10) and not r.fausses)
    r.fermer()

    r = Rover(port, 'VITERETARD', lire=False, rcvbuf=4096)
    time.sleep(4)
    charges = [f'retard {i}'.encode() for i in range(50)]
    for c in charges:
        r.ping(c)
    time.sleep(4)
    r.lire()
    attendre(lambda: len(r.pongs) >= len(charges) or r.ferme, 60)
    n = r.rtcm
    attendre(lambda: r.rtcm > n + 500 or r.ferme, 20)
    verifier('rover en retard : session, réponses et trames gardées',
             r.pongs == charges and r.rtcm > n + 500 and not r.fausses and not r.ferme,
             f'{len(r.pongs)} réponses sur {len(charges)}, {r.rtcm} trames, {r.fausses} abîmées')
    r.fermer()


def essai_muet(port, tls, caster):
    print('2. Rover qui ne lit plus')
    debut = time.monotonic()
    muet = Rover(port, 'VITEMUET', lire=False, rcvbuf=4096)
    lent = Rover(port, 'VITELENT', lire=False)
    lent.lire(debit=200_000)
    muet_tls = Rover(port, 'VITEMUETTLS', lire=False, rcvbuf=4096, tls=tls)
    vides = [Rover(port, 'VIDE'), Rover(port, 'VIDETLS', tls=tls)]
    debut_silence = time.monotonic()
    silence = Rover(port, 'SILENCE')
    for nom, montage in (('', 'VITEMUET'), (' (TLS)', 'VITEMUETTLS')):
        rendue = attendre(lambda: montage in caster.ferme, max(1, debut + 60 - time.monotonic()))
        duree = caster.ferme.get(montage, time.monotonic()) - debut
        verifier(f'sa place est rendue en 25 à 60 s{nom}', rendue and duree >= 25,
                 f'{"rendue" if rendue else "toujours prise"} après {duree:.0f} s')
    attendre(lambda: False, max(0, debut + 45 - time.monotonic()))
    n = lent.rtcm
    verifier('un rover lent (200 ko/s) garde la sienne', attendre(lambda: lent.rtcm > n + 20 or lent.ferme, 10)
             and not lent.ferme and not lent.fausses, f'{lent.rtcm} trames')
    verifier('une petite trame toutes les 10 s garde la place, en clair et en TLS',
             all(v.rtcm >= 4 and not v.fausses for v in vides) and not any(v.ferme for v in vides) and not {'VIDE', 'VIDETLS'} & set(caster.ferme),
             f'{time.monotonic() - debut:.0f} s')
    verifier('fermeture sur silence de la source', silence.cloture is not None
             and silence.cloture[:2] == (1011, 'caster_silent')
             and 29 <= silence.cloture[2] - debut_silence <= 35, str(silence.cloture))
    for x in (muet, muet_tls, lent, silence, *vides):
        x.fermer()


def essai_base(port, grappe, st):
    print('3. Base qui ne répond plus, appareil connecté')

    def poster(chemin, corps, jeton=None):
        tetes = {'Content-Type': 'application/json'}
        if jeton:
            tetes['Authorization'] = f'Bearer {jeton}'
        q = urllib.request.Request(f'http://127.0.0.1:{port}{chemin}', method='POST', headers=tetes,
                                   data=json.dumps(corps).encode())
        return json.load(urllib.request.urlopen(q, timeout=20))

    admin = poster('/api/v1/auth/login', {'username': 'admin', 'password': st['admin_password']})['token']
    app = poster('/api/v1/rover/devices', {'name': 'essai'}, admin)

    def evenement(seq, message):
        grappe.sql('INSERT INTO rover_events (device_id, seq, type, severity, message) VALUES '
                   f"('{app['id']}', {seq}, 'essai', 'info', '{message}')")

    evenement(1, 'avant la session')
    r = Rover(port, 'APPAREIL', jeton=app['token'])
    attendre(lambda: r.rtcm >= 2, 10)
    time.sleep(1)
    evenement(2, 'base normale')
    verifier('événement reçu, sans celui d\'avant la session',
             attendre(lambda: r.messages() == ['base normale'], 15), f'{r.messages()}')
    grappe.suspendre()
    try:
        pire = pire_reponse(port, 14)
        age = time.monotonic() - r.derniere_rtcm
    finally:
        grappe.reprendre()
    verifier('le hub répond toujours', pire < 2, f'pire réponse {pire:.1f} s')
    verifier('les corrections arrivent toujours', age < 4 and not r.ferme, f'dernière trame il y a {age:.1f} s')
    evenement(3, 'après la panne 1')
    evenement(4, 'après la panne 2')
    attendu = ['base normale', 'après la panne 1', 'après la panne 2']
    verifier('événements reçus une fois au retour de la base',
             attendre(lambda: len(r.messages()) >= 3, 25) and not attendre(lambda: r.messages() != attendu, 6),
             f'{r.messages()}')

    print('4. Écoute des événements à rouvrir, base qui ne répond plus')
    ecoute = "FROM pg_stat_activity WHERE datname = 'essai' AND query ILIKE 'LISTEN hub_events%'"
    n = grappe.sql(f'SELECT count(pg_terminate_backend(pid)) {ecoute}')
    grappe.suspendre()
    try:
        pire = pire_reponse(port, 14)
    finally:
        grappe.reprendre()
    verifier('le hub répond toujours', n == '1' and pire < 2, f'{n} écoute coupée, pire réponse {pire:.1f} s')
    verifier('écoute rouverte au retour de la base',
             attendre(lambda: grappe.sql(f'SELECT count(*) {ecoute}') == '1', 25, 0.5))
    w = Rover(port, '', jeton=admin, chemin='/api/v1/ws')
    time.sleep(0.5)
    grappe.sql("NOTIFY hub_events, '{\"type\":\"live\",\"essai\":1}'")
    verifier('événement relayé au navigateur', attendre(lambda: any(t.get('essai') == 1 for t in w.textes), 10))
    w.fermer()
    return r


def essais(args, st, racine, grappe):
    caster = Caster()
    port, tls = banc.port_libre(), banc.port_libre()
    hub = banc.Hub('c', Path(args.c).resolve(), banc.env_hub(st, 'essai', port, racine), port, racine,
                   extra_env={'CASTER_HOST': '127.0.0.1', 'CASTER_PORT': str(caster.port),
                              'HUB_TLS_BIND': f'127.0.0.1:{tls}'})
    verrou = None
    try:
        hub.attendre(120)
        essai_ping(port, caster)
        essai_muet(port, tls, caster)
        r = essai_base(port, grappe, st)
        print('5. Arrêt pendant une lecture en base bloquée')
        verrou = subprocess.Popen(['psql', '-X', '-q', '-h', '127.0.0.1', '-p', str(grappe.port), '-U', 'postgres',
                                   '-d', 'essai', '-c', 'BEGIN; LOCK TABLE rover_events; SELECT pg_sleep(60)'],
                                  stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        attend = "SELECT count(*) FROM pg_stat_activity WHERE wait_event_type = 'Lock' AND query LIKE '%rover_events%'"
        verifier('lecture bloquée', attendre(lambda: grappe.sql(attend) == '1', 15, 0.1))
    finally:
        t = time.monotonic()
        rc = hub.arreter()
        t = time.monotonic() - t
        if verrou:
            verrou.kill()
            verrou.wait()
        caster.arreter()
    verifier('arrêt propre', rc == 0, f'code {rc}, {t:.1f} s')
    r.fermer()
    journal = (racine / 'c.log').read_text(errors='replace')
    verifier('journal sans rapport d\'assainisseur', 'ERROR: AddressSanitizer' not in journal
             and 'runtime error' not in journal and 'LeakSanitizer' not in journal)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', default=str(ICI.parent / 'build' / 'mh-backoffice-san'))
    args = ap.parse_args()
    m = re.match(r'postgres://postgres@127\.0\.0\.1:(\d+)/postgres', os.environ.get('MH_PUB_DB_URL', ''))
    if not m:
        sys.exit('essai_rover_ws_limites : à lancer par tools/base_jetable.sh (MH_PUB_DB_URL absent)')
    grappe = Grappe(int(m.group(1)))
    racine = Path(tempfile.mkdtemp(prefix='essai-rover-ws-limites.'))
    st = {'pg_port': grappe.port, 'port_ferme': banc.reserver_port_ferme(), 'hub_db_password': 'sans-objet',
          'jwt_secret': secrets.token_urlsafe(48), 'admin_password': secrets.token_urlsafe(18),
          'mapi_password': secrets.token_urlsafe(18)}
    grappe.sql('CREATE ROLE hub LOGIN', 'postgres')
    grappe.sql('CREATE DATABASE essai OWNER hub', 'postgres')
    try:
        essais(args, st, racine, grappe)
    finally:
        grappe.reprendre()
        shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_rover_ws_limites : {passes} vérifications passées, {len(echecs)} échec(s)'
          + (' : ' + ', '.join(echecs) if echecs else ''))
    sys.exit(1 if echecs else 0)


if __name__ == '__main__':
    main()
