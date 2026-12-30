#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Messages reçus pendant un long silence, en temps réel : hub C et mh-poller (assainisseurs), faux
caster, base PostgreSQL jetable et faux webhooks, sur 127.0.0.1 seulement. Environ 25 minutes ; les deux
cas se jouent en même temps, chacun avec son hub. mh-poller est tué au milieu ; le hub le relance.

  silence  10 bases sur 40 muettes pendant 18 minutes, une onzième juste après le premier message :
           l'administrateur reçoit le résumé, la onzième au bout de 3 minutes au plus, puis une fin
           chacune ; le propriétaire reçoit la onzième, puis les dix autres après 15 minutes ;
  arret    caster arrêté pendant 14 minutes, conteneur dit arrêté : l'administrateur reçoit une seule
           alerte critique et une seule fin ; le propriétaire rien, sauf pour sa base lue sur un autre
           caster.

« Tâches de fond arrêtées », envoyé quand mh-poller est tué, est compté à part.
Lancé par « make essai-alertes-silence » (hors de make check : trop long).
"""
import argparse
import http.server
import json
import os
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
import essai_premier_mdp as socle  # noqa: E402
from essai_arret_base_muette import descendants, vivant  # noqa: E402
from essai_journaux_d4 import requete  # noqa: E402

JETON = 'jeton-agent-essai-0001'
DEBUT = time.monotonic()
ECHECS = []


class Cas:
    def __init__(self, nom, args, base_url, racine):
        self.nom, self.base_url, self.dossier = nom, base_url, racine / nom
        self.db = 'essai_silence_' + nom
        self.recus = {'admin': [], 'proprietaire': []}
        self.fc, self.hub, self.fini = None, None, threading.Event()
        self.faux = self.dossier / 'reponses'
        self.faux.mkdir(parents=True)
        (self.faux / 'mem').write_text('{"heap": 1}')
        (self.faux / 'reload.post').write_text('{"result": 1}')
        self.binaire_fc = Path(args.c).resolve().parent / 'faux-caster'
        self.port_fc = socle.port_libre()
        recus, noter = self.recus, self.noter

        class H(http.server.BaseHTTPRequestHandler):
            def do_POST(self):  # noqa: N802
                m = json.loads(self.rfile.read(int(self.headers.get('Content-Length') or 0)))
                qui = self.path.strip('/')
                recus[qui].append((time.monotonic(), m))
                noter(f'{qui} reçoit : {m["text"][:150]}')
                self.send_response(200)
                self.send_header('Content-Length', '0')
                self.end_headers()

            def log_message(self, *a):
                pass

        self.crochet = http.server.ThreadingHTTPServer(('127.0.0.1', 0), H)
        threading.Thread(target=self.crochet.serve_forever, daemon=True).start()
        self.args = args

    def noter(self, texte):
        print(f'[{self.nom} {time.monotonic() - DEBUT:6.0f} s] {texte}', flush=True)

    def verifier(self, cond, quoi, detail=''):
        self.noter(('ok    ' if cond else 'ÉCHEC ') + quoi + ('' if cond else f' : {detail}'))
        if not cond:
            ECHECS.append(quoi)

    def q(self, sql):
        return socle.psql(self.base_url, self.db, sql)

    def attendre(self, cond, delai):
        fin = time.monotonic() + delai
        while time.monotonic() < fin and not cond():
            time.sleep(1)
        return cond()

    def jusqua(self, instant):
        time.sleep(max(0.0, instant - time.monotonic()))

    def sources(self, muettes=()):
        """Bases locales qui diffusent : toutes, sauf les muettes."""
        net = {str(i): {'id': i, 'type': 'source', 'mountpoint': f'B{i:03d}', 'ip': f'192.0.2.{i}', 'received_bytes': 10,
                        'start': '2026-01-01T00:00:00Z'} for i in range(1, 41) if i not in muettes}
        t = self.faux / 'net.nouveau'
        t.write_text(json.dumps(net))
        t.replace(self.faux / 'net')

    def lancer_caster(self):
        self.fc = subprocess.Popen(
            [str(self.binaire_fc), str(self.port_fc), str(self.faux), str(self.dossier / 'faux-caster.journal')],
            env={'MAPI_PASSWORD': 'mapi-factice', 'MAPI_USER': 'admin'}, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        for _ in range(100):
            try:
                socket.create_connection(('127.0.0.1', self.port_fc), timeout=1).close()
                return
            except OSError:
                time.sleep(0.1)
        raise RuntimeError('faux caster injoignable')

    def arreter_caster(self):
        if self.fc and self.fc.poll() is None:
            self.fc.terminate()
            self.fc.wait(timeout=20)

    def demarrer(self):
        socle.psql(self.base_url, 'postgres', f'CREATE DATABASE {self.db}')
        self.sources()
        self.lancer_caster()
        url = f'http://127.0.0.1:{self.crochet.server_address[1]}'
        self.hub = socle.Hub(Path(self.args.c).resolve(), self.base_url, self.db, self.dossier / 'hub', {
            'ADMIN_PASSWORD': 'MotDePasseAdminFactice-0001', 'MH_POLLER': str(Path(self.args.poller).resolve()),
            'CASTER_ADM_PORT': str(self.port_fc), 'ALERT_WEBHOOK_URL': url + '/admin', 'ALERT_WEBHOOK_PRIVE': '1',
            'HOST_AGENT_TOKEN': JETON})
        self.verifier(self.hub.attendre(), 'le hub démarre')
        self.q("INSERT INTO users (username, password_hash, role, webhook_url) VALUES"
               f" ('proprio.essai', 'x', 'owner', '{url}/proprietaire')")
        self.q("INSERT INTO bases (mountpoint, origin, state, country, last_seen_at, owner_id) SELECT 'B' || lpad(i::text, 3, '0'), 'local',"
               " 'active', 'FRA', now(), (SELECT id FROM users WHERE username = 'proprio.essai') FROM generate_series(1, 40) i")
        threading.Thread(target=self.qualite, daemon=True).start()
        time.sleep(100)
        self.verifier(self.q("SELECT count(*) FROM bases WHERE last_seen_at > now() - interval '15 seconds'") == '40'
                      and not self.recus['admin'], '40 bases diffusent, aucun message', str(self.messages('admin')))

    def qualite(self):
        """Un résultat par minute, comme mh-qc, qui n'est pas lancé ici : sans lui, une autre alerte s'ouvre."""
        while True:
            self.q("INSERT INTO stream_qc (mountpoint, window_s, bytes, frames, crc_errors, epochs, msg_counts, sats, bands,"
                   " has_1005, has_1033, has_1230, has_eph, score) VALUES"
                   " ('B040', 10, 5000, 50, 0, 10, '{}', '{}', '{}', true, true, true, true, 100)")
            if self.fini.wait(60):
                return

    def tuer_poller(self):
        def pollers():
            return [p for p in descendants(self.hub.p.pid) if p > 1 and vivant(p)
                    and b'mh-poller' in Path(f'/proc/{p}/cmdline').read_bytes()]
        avant = pollers()
        self.noter(f'mh-poller tué ({len(avant)})')
        for p in avant:
            os.kill(p, signal.SIGKILL)
        self.verifier(self.attendre(lambda: (n := pollers()) and not set(n) & set(avant), 40), 'mh-poller relancé')

    def messages(self, qui):
        """Textes reçus, hors arrêt des tâches de fond, et hors alerte de l'agent de la machine : le banc n'en a
        pas, le hub le dit une fois (« host:agent »)."""
        return [m['text'] for _, m in self.recus[qui]
                if 'tâches de fond' not in m['message'] and "agent de la machine n'a encore rien envoyé" not in m['message']]

    def ouvertes(self, motif):
        return int(self.q(f"SELECT count(*) FROM alerts WHERE resolved_at IS NULL AND key LIKE '{motif}'"))

    def arreter(self):
        self.fini.set()
        self.arreter_caster()
        if self.hub:
            self.hub.arreter()
            t = self.hub.chemin_journal.read_text(errors='replace')
            self.verifier(not any(x in t for x in ('AddressSanitizer', 'runtime error', 'LeakSanitizer')),
                          'aucun rapport d\'assainisseur')
        self.crochet.shutdown()
        self.noter(f'total, hors tâches de fond : administrateur {len(self.messages("admin"))},'
                   f' propriétaire {len(self.messages("proprietaire"))}')


def silence(c):
    c.demarrer()
    muettes = set(range(1, 11))
    c.sources(muettes)
    t0 = time.monotonic()
    c.noter('B001 à B010 se taisent')
    c.verifier(c.attendre(lambda: len(c.messages('admin')) > 0, 200) and '10 bases sur 40' in c.messages('admin')[0],
               'un message résume les dix bases', str(c.messages('admin')))
    c.sources(muettes | {21})
    c.noter('B021 se tait')
    c.verifier(c.attendre(lambda: c.ouvertes('base:silent:B021') == 1, 150), 'B021 est vue muette')
    vue = time.monotonic()
    c.verifier(c.attendre(lambda: any('[B021]' in m for m in c.messages('admin')), 200) and time.monotonic() - vue <= 195,
               'B021 est annoncée en 3 minutes au plus', f'{time.monotonic() - vue:.0f} s')
    c.jusqua(t0 + 420)
    c.tuer_poller()
    c.jusqua(t0 + 18 * 60)
    c.verifier(c.ouvertes('watch:silent:%') == 11, 'la surveillance les voit aussi hors ligne', str(c.ouvertes('watch:silent:%')))
    c.verifier(len(c.messages('admin')) == 2, 'administrateur : deux messages en 18 minutes', str(c.messages('admin')))
    p = c.messages('proprietaire')
    c.verifier(len(p) == 11 and 'B021' in p[0] and all(sum(f'base B{i:03d} ' in m for m in p) == 1 for i in muettes),
               'propriétaire : un message par base, B021 en premier', str(p))
    c.verifier(min(t for t, m in c.recus['proprietaire'] if 'base B021 ' not in m['text']) - t0 >= 900,
               'les dix du résumé après 15 minutes')
    c.sources()
    c.noter('toutes les bases reviennent')
    time.sleep(300)
    a = c.messages('admin')
    c.verifier(len(a) == 4 and sum('résolu — 10 bases sur 40' in m for m in a) == 1 and sum('[B021] : résolu' in m for m in a) == 1,
               'administrateur : une fin pour le résumé, une pour B021', str(a))
    c.verifier(len(c.messages('proprietaire')) == 11, 'propriétaire : rien de plus', str(c.messages('proprietaire')[11:]))
    c.verifier(c.ouvertes('%:silent:%') == 0, 'rien ne reste ouvert')


def releves(c, etat):
    """Relevé de la machine, toutes les 20 s, comme l'agent."""
    while not c.fini.wait(20):
        try:
            requete(c.hub.port, 'POST', '/api/v1/host/report', entetes={'X-Host-Token': JETON},
                    corps={'data': {'containers': [{'service': 'caster', **etat}]}})
        except OSError:
            pass


def arret(c):
    c.demarrer()
    etat = {'state': 'running', 'status': 'Up 3 hours'}
    threading.Thread(target=releves, args=(c, etat), daemon=True).start()
    c.q("INSERT INTO bases (mountpoint, origin, state, country, qc_enabled, remote_host, owner_id) VALUES ('R001', 'remote',"
        " 'active', 'FRA', true, '127.0.0.1', (SELECT id FROM users WHERE username = 'proprio.essai'))")
    c.arreter_caster()
    etat.update(state='exited', status='Exited (1) 5 seconds ago')
    t0 = time.monotonic()
    c.noter('caster arrêté')
    c.jusqua(t0 + 60)
    c.verifier(len(c.messages('admin')) == 1 and 'bases suivies : 40' in c.messages('admin')[0],
               'un message dit le caster arrêté et 40 bases touchées', str(c.messages('admin')))
    # Comme mh-qc, qui n'est pas lancé ici.
    c.q("INSERT INTO alerts (key, level, source, mountpoint, message) VALUES"
        " ('qc:unreachable:R001', 'critical', 'qc', 'R001', 'flux injoignable')")
    c.jusqua(t0 + 300)
    c.tuer_poller()
    c.jusqua(t0 + 14 * 60)
    for motif, n in (('caster:down', 1), ('host:container:caster', 1), ('fleet:hub.silent', 1), ('base:silent:%', 40),
                     ('watch:silent:%', 40)):
        c.verifier(c.ouvertes(motif) == n, f'{motif} : {n} dans la page Alertes', str(c.ouvertes(motif)))
    a = c.messages('admin')
    c.verifier(len(a) == 2 and sum('caster' in m for m in a) == 1 and sum('[R001]' in m for m in a) == 1,
               'administrateur : une alerte pour le caster, une pour la base lue sur un autre caster', str(a))
    c.verifier(len(p := c.messages('proprietaire')) == 1 and 'R001' in p[0], 'propriétaire : R001 seulement', str(p))
    c.lancer_caster()
    etat.update(state='running', status='Up 5 seconds')
    c.q("UPDATE alerts SET resolved_at = now() WHERE key = 'qc:unreachable:R001'")
    c.noter('caster relancé')
    time.sleep(330)
    a = c.messages('admin')
    c.verifier(len(a) == 4 and sum('résolu — caster injoignable' in m for m in a) == 1, 'administrateur : une seule fin pour le caster',
               str(a))
    c.verifier(len(c.messages('proprietaire')) == 1, 'propriétaire : rien de plus', str(c.messages('proprietaire')))


def jouer(cas, quoi):
    try:
        quoi(cas)
    except Exception as e:  # noqa: BLE001
        cas.verifier(False, 'cas interrompu', repr(e))
    finally:
        cas.arreter()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', default=str(ICI.parent / 'build' / 'mh-backoffice-san'))
    ap.add_argument('--poller', default=str(ICI.parent / 'build' / 'mh-poller-san'))
    args = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('essai_alertes_silence : à lancer par tools/base_jetable.sh (MH_PUB_DB_URL absent)')
    racine = Path(tempfile.mkdtemp(prefix='essai-alertes-silence.'))
    try:
        fils = [threading.Thread(target=jouer, args=(Cas(f.__name__, args, base_url, racine), f)) for f in (silence, arret)]
        for f in fils:
            f.start()
        for f in fils:
            f.join()
    finally:
        shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_alertes_silence : {len(ECHECS)} échec(s)')
    sys.exit(1 if ECHECS else 0)


if __name__ == '__main__':
    main()
