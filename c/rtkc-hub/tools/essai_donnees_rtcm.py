#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Messages RTCM par type (pages Vigie, propre au hub C), de bout en bout.

Le hub C et le vrai mh-qc (assainisseurs) démarrent sur une base vide jetable, sur 127.0.0.1.
Une petite source NTRIP écrite ici sert la base locale RTCM1 : chaque seconde une trame 4094 de
16 octets, toutes les deux secondes une trame 4072 de 26 octets (trames complètes, CRC-24Q juste).

  1. collecte « rtcm » éteinte par défaut : mh-qc analyse le flux (stream_qc), rien n'est gardé ;
  2. allumage par un administrateur (un opérateur est refusé) ;
  3. comptes et octets par type, durée observée ; route (une base : cadence ; réseau : sans
     cadence), sommes égales à la base ;
  4. droits du propriétaire et paramètres refusés ;
  5. purge horaire (mh-hubctl purge) au plafond de 182 jours puis à 60 jours, à 5 s près ;
  6. extinction : tout effacé, plus rien de gardé ensuite.

Lancé par « make essai-donnees » sous tools/base_jetable.sh. Rien ne sort de la machine.
"""
import argparse
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402
from essai_journaux_d4 import requete, login  # noqa: E402

ADMIN = 'MotDePasseAdminFactice-0001'
MDP = 'MotDePasseFactice-0003'
DB = 'essai_donnees_rtcm'
ECHECS = []


def verifier(cond, quoi):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi)
    if not cond:
        ECHECS.append(quoi)


def crc24q(d):
    crc = 0
    for o in d:
        crc ^= o << 16
        for _ in range(8):
            crc <<= 1
            if crc & 0x1000000:
                crc ^= 0x1864CFB
    return crc & 0xFFFFFF


def trame(typ, longueur):
    """Trame RTCM 3 complète : D3, longueur, charge (type sur 12 bits puis zéros), CRC-24Q."""
    charge = bytes([typ >> 4, (typ & 0xF) << 4]) + bytes(longueur - 2)
    t = bytes([0xD3, longueur >> 8, longueur & 0xFF]) + charge
    return t + crc24q(t).to_bytes(3, 'big')


T4094 = trame(4094, 10)  # 16 octets
T4072 = trame(4072, 20)  # 26 octets


class Source:
    """Source NTRIP minimale (ICY 200 OK) ; chaque client reçoit le même flux cadencé."""

    def __init__(self):
        self.s = socket.socket()
        self.s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.s.bind(('127.0.0.1', 0))
        self.s.listen(8)
        self.port = self.s.getsockname()[1]
        self.fin = False
        self.demandes = []
        threading.Thread(target=self._accepter, daemon=True).start()

    def _accepter(self):
        while not self.fin:
            try:
                c, _ = self.s.accept()
            except OSError:
                return
            threading.Thread(target=self._servir, args=(c,), daemon=True).start()

    def _servir(self, c):
        try:
            d = b''
            while b'\r\n\r\n' not in d and len(d) < 16384:
                x = c.recv(1)
                if not x:
                    return
                d += x
            self.demandes.append(d.split(b'\r\n')[0].decode('latin-1'))
            c.sendall(b'ICY 200 OK\r\n\r\n')
            k = 0
            while not self.fin:
                c.sendall(T4094 + (T4072 if k % 2 == 0 else b''))
                k += 1
                time.sleep(1)
        except OSError:
            pass
        finally:
            c.close()

    def arreter(self):
        self.fin = True
        self.s.close()


def attendre(q, sql, cond, delai=60):
    fin = time.time() + delai
    v = q(sql)
    while time.time() < fin and not cond(v):
        time.sleep(0.5)
        v = q(sql)
    return v


def jouer(args, base_url, racine):
    socle.psql(base_url, 'postgres', f'CREATE DATABASE {DB}')
    q = lambda sql: socle.psql(base_url, DB, sql)  # noqa: E731
    src = Source()
    h = socle.Hub(Path(args.c).resolve(), base_url, DB, racine / 'hub',
                  {'ADMIN_PASSWORD': ADMIN, 'RETENTION_DAYS': '30', 'HUB_TRUSTED_PROXIES': '127.0.0.1/32'})
    qc = None
    journal_qc = (racine / 'mh-qc.log').open('wb')
    try:
        verifier(h.attendre(), 'le hub démarre')
        q("INSERT INTO bases (mountpoint, origin, state, country) VALUES ('RTCM1', 'local', 'active', 'FRA'),"
          " ('RTCM2', 'local', 'archived', 'FRA')")
        env = dict(h.env_hubctl)
        env.update({'CASTER_HOST': '127.0.0.1', 'CASTER_PORT': str(src.port)})
        qc = subprocess.Popen([str(Path(args.c).resolve().parent / 'mh-qc-san')], env=env, stdout=journal_qc,
                              stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL)
        st, js = login(h.port, 'admin', ADMIN, '198.51.100.40')
        admin = js['token'] if st == 200 and js else ''
        verifier(bool(admin), 'connexion de l\'administrateur')
        for nom, role in (('operateur.essai', 'operator'), ('proprio.essai', 'owner')):
            st, _ = requete(h.port, 'POST', '/api/v1/users', {'username': nom, 'password': MDP, 'role': role},
                            jeton=admin)
            verifier(st == 200, f'compte {nom} ({role}) créé ({st})')
        oper = (login(h.port, 'operateur.essai', MDP, '198.51.100.41')[1] or {}).get('token', '')
        prop = (login(h.port, 'proprio.essai', MDP, '198.51.100.42')[1] or {}).get('token', '')
        q("UPDATE bases SET owner_id = (SELECT id FROM users WHERE username = 'proprio.essai')"
          " WHERE mountpoint = 'RTCM2'")

        def route(qs='', jeton=oper):
            st, js = requete(h.port, 'GET', '/api/v1/stats/rtcm/counts' + qs, jeton=jeton)
            return st, js or {}

        print('== 1. éteinte par défaut')
        st, js = requete(h.port, 'GET', '/api/v1/collectes', jeton=oper)
        d = next((c for c in (js or {}).get('collectes', []) if c.get('name') == 'rtcm'), {})
        verifier(st == 200 and d.get('enabled') is False and d.get('personal') is False
                 and d.get('retention_days') == 182, f'collecte listée, non personnelle, éteinte ({d})')
        v = attendre(q, "SELECT count(*) FROM stream_qc WHERE mountpoint = 'RTCM1'", lambda v: v not in ('', '0'), 90)
        verifier(v not in ('', '0'), f'mh-qc analyse RTCM1 ({v} fenêtres ; demandes {src.demandes[:2]})')
        time.sleep(12)  # au moins une fenêtre de plus
        verifier(q('SELECT count(*) FROM rtcm_counts') == '0' and q('SELECT count(*) FROM rtcm_observed') == '0',
                 'éteinte : rien de gardé')
        st, js = route('?mountpoint=RTCM1')
        verifier(st == 200 and js.get('enabled') is False and js.get('by_type') == [] and js.get('messages') == 0
                 and js.get('since') is None, f'éteinte : route vide ({js})')

        print('== 2. allumage')
        # « 1 h » est l'heure en cours : relevé et lectures (75 s environ) dans la même heure UTC.
        reste = 3600 - time.time() % 3600
        if reste < 150:
            print(f'heure ronde dans {reste:.0f} s : attendue')
            time.sleep(reste + 1)
        st, _ = requete(h.port, 'PUT', '/api/v1/collectes/rtcm', {'enabled': True}, jeton=oper)
        verifier(st == 403, f'allumage par un opérateur refusé ({st})')
        st, js = requete(h.port, 'PUT', '/api/v1/collectes/rtcm', {'enabled': True}, jeton=admin)
        d = next((c for c in (js or {}).get('collectes', []) if c.get('name') == 'rtcm'), {})
        verifier(st == 200 and d.get('enabled') is True and d.get('since'), f'allumée ({st}, {d})')

        print('== 3. comptes et octets')
        v = attendre(q, "SELECT COALESCE(sum(windows), 0) FROM rtcm_observed WHERE mountpoint = 'RTCM1'",
                     lambda v: v not in ('', '0', '1', '2'), 60)
        verifier(int(v or 0) >= 3, f'trois fenêtres de 10 s au moins ({v})')
        lignes = dict(tuple(x.split('|', 1)) for x in q(
            "SELECT type, sum(n) || ',' || sum(bytes) FROM rtcm_counts WHERE mountpoint = 'RTCM1' GROUP BY type"
        ).splitlines())
        verifier(set(lignes) == {'4094', '4072'}, f'deux types comptés ({lignes})')
        n94, b94 = (int(x) for x in lignes.get('4094', '0,0').split(','))
        n72, b72 = (int(x) for x in lignes.get('4072', '0,0').split(','))
        verifier(n94 > 0 and b94 == 16 * n94, f'4094 : {n94} trames de 16 octets ({b94})')
        verifier(n72 > 0 and b72 == 26 * n72, f'4072 : {n72} trames de 26 octets ({b72})')
        obs = int(q("SELECT sum(seconds) FROM rtcm_observed WHERE mountpoint = 'RTCM1'"))
        fen = int(q("SELECT sum(windows) FROM rtcm_observed WHERE mountpoint = 'RTCM1'"))
        verifier(obs == 10 * fen, f'durée observée : 10 s par fenêtre ({obs} s, {fen})')
        verifier(abs(n94 - obs) <= 3 + obs // 20 and abs(2 * n72 - obs) <= 4 + obs // 20,
                 f'cadences : 4094 une par seconde, 4072 une toutes les deux ({n94}, {n72}, {obs} s)')
        verifier(q("SELECT count(*) FROM rtcm_counts WHERE hour <> date_trunc('hour', hour)") == '0',
                 'lignes à l\'heure entière')
        # La route relit la base : on fige le relevé en éteignant mh-qc.
        qc.terminate()
        qc.wait(timeout=30)
        verifier(qc.returncode == 0, f'arrêt propre de mh-qc ({qc.returncode})')
        lignes = dict(tuple(x.split('|', 1)) for x in q(
            "SELECT type, sum(n) || ',' || sum(bytes) FROM rtcm_counts GROUP BY type").splitlines())
        n94, b94 = (int(x) for x in lignes['4094'].split(','))
        n72, b72 = (int(x) for x in lignes['4072'].split(','))
        obs = int(q('SELECT sum(seconds) FROM rtcm_observed'))
        st, js = route('?mountpoint=RTCM1&hours=2')
        bt = {t['type']: t for t in js.get('by_type', [])}
        verifier(st == 200 and js.get('enabled') is True and js.get('since') and js.get('hours') == 2
                 and js.get('mountpoint') == 'RTCM1' and js.get('from', '').endswith(':00:00Z')
                 and js.get('observed_s') == obs and js.get('messages') == n94 + n72 and js.get('bytes') == b94 + b72,
                 f'une base : totaux égaux à la base ({js})')
        verifier([t['type'] for t in js.get('by_type', [])] == [4072, 4094], 'by_type trié par type')
        verifier(bt.get(4094, {}).get('n') == n94 and bt.get(4094, {}).get('bytes') == b94
                 and bt.get(4072, {}).get('n') == n72 and bt.get(4072, {}).get('bytes') == b72, 'par type : n et octets')
        verifier(abs(bt.get(4094, {}).get('cadence_s', 0) - round(obs / n94, 2)) < 0.006
                 and abs(bt.get(4072, {}).get('cadence_s', 0) - round(obs / n72, 2)) < 0.006
                 and abs(bt[4094]['cadence_s'] - 1) < 0.25 and abs(bt[4072]['cadence_s'] - 2) < 0.4,
                 f'cadences : {bt.get(4094, {}).get("cadence_s")} s et {bt.get(4072, {}).get("cadence_s")} s')
        verifier(abs(bt[4094]['per_hour'] - round(n94 * 3600 / obs, 1)) < 0.06
                 and abs(js.get('messages_per_hour', 0) - round((n94 + n72) * 3600 / obs, 1)) < 0.06,
                 'messages par heure de flux')
        verifier(abs(bt[4094]['bytes_pct'] - round(b94 * 100 / (b94 + b72), 1)) < 0.06
                 and abs(bt[4094]['bytes_pct'] + bt[4072]['bytes_pct'] - 100) < 0.2, 'parts des octets')
        st, js = route()
        verifier(st == 200 and js.get('hours') == 1 and js.get('mountpoint') is None and js.get('messages') == n94 + n72
                 and all(t.get('cadence_s') is None for t in js.get('by_type', [])), 'réseau, 1 h : sans cadence')
        q("INSERT INTO rtcm_counts VALUES (date_trunc('hour', now()) - interval '3 hours', 'RTCM1', 1005, 7, 175)")
        q("INSERT INTO rtcm_observed VALUES (date_trunc('hour', now()) - interval '3 hours', 'RTCM1', 70, 7)")
        st, js = route('?mountpoint=RTCM1&hours=3')
        verifier(st == 200 and 1005 not in [t['type'] for t in js.get('by_type', [])], '3 h : il y a 3 h hors fenêtre')
        st, js = route('?mountpoint=RTCM1&hours=4')
        verifier(st == 200 and 1005 in [t['type'] for t in js.get('by_type', [])] and js.get('observed_s') == obs + 70,
                 '4 h : il y a 3 h dans la fenêtre')

        print('== 4. droits et paramètres')
        st, _ = route('', jeton='')
        verifier(st == 401, f'sans compte : 401 ({st})')
        st, _ = route('', jeton=prop)
        verifier(st == 403, f'propriétaire sans base : 403 ({st})')
        st, _ = route('?mountpoint=RTCM1', jeton=prop)
        verifier(st == 403, f'propriétaire, base d\'un autre : 403 ({st})')
        st, js = route('?mountpoint=RTCM2', jeton=prop)
        verifier(st == 200 and js.get('messages') == 0, f'propriétaire, sa base ({st})')
        for mauvais in ('hours=x', 'mountpoint=a%2Fb', 'mountpoint=', 'hours=1&hours=2'):
            st, _ = route('?' + mauvais)
            verifier(st == 400, f'{mauvais} : 400 ({st})')
        st, js = route('?hours=99999')
        verifier(st == 200 and js.get('hours') == 4368, 'hours ramené à 4368 (182 jours)')

        print('== 5. purge au plafond')
        env = dict(h.env_hubctl)
        for reglage, jours in ((None, 182), (60, 60)):
            if reglage:
                q("INSERT INTO settings (key, value) VALUES ('conservation:jours', '{\"jours\": %d}')"
                  " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value" % reglage)
            for t, cols in (('rtcm_counts', "1, 1, 1"), ('rtcm_observed', "1, 1")):
                q(f"INSERT INTO {t} VALUES (clock_timestamp() - make_interval(secs => {jours * 86400 + 5}), 'VIEILLE', {cols}),"
                  f" (clock_timestamp() - make_interval(secs => {jours * 86400 - 5}), 'JEUNE', {cols})")
            r = subprocess.run([str(Path(args.hubctl).resolve()), 'purge'], env=env, capture_output=True, timeout=120,
                               stdin=subprocess.DEVNULL)
            for t in ('rtcm_counts', 'rtcm_observed'):
                verifier(r.returncode == 0 and q(f"SELECT string_agg(mountpoint, ',') FROM {t}"
                                                  " WHERE mountpoint IN ('VIEILLE', 'JEUNE')") == 'JEUNE',
                         f'{t}, plafond {jours} jours : + 5 s effacée, − 5 s gardée')
                q(f"DELETE FROM {t} WHERE mountpoint IN ('VIEILLE', 'JEUNE')")
        q("DELETE FROM settings WHERE key = 'conservation:jours'")

        print('== 6. extinction')
        avant = int(q('SELECT (SELECT count(*) FROM rtcm_counts) + (SELECT count(*) FROM rtcm_observed)'))
        qc = subprocess.Popen([str(Path(args.c).resolve().parent / 'mh-qc-san')], env=env | {
            'CASTER_HOST': '127.0.0.1', 'CASTER_PORT': str(src.port)}, stdout=journal_qc, stderr=subprocess.STDOUT,
            stdin=subprocess.DEVNULL)
        st, js = requete(h.port, 'PUT', '/api/v1/collectes/rtcm', {'enabled': False}, jeton=admin)
        verifier(st == 200 and (js or {}).get('erased', -1) >= avant > 0,
                 f'éteinte : {avant} lignes effacées au moins ({(js or {}).get("erased")})')
        nb = q("SELECT count(*) FROM stream_qc WHERE mountpoint = 'RTCM1'")
        attendre(q, "SELECT count(*) FROM stream_qc WHERE mountpoint = 'RTCM1'", lambda v: int(v) >= int(nb) + 2, 60)
        verifier(q('SELECT count(*) FROM rtcm_counts') == '0' and q('SELECT count(*) FROM rtcm_observed') == '0',
                 'éteinte : rien de gardé ensuite, mh-qc toujours au travail')
        st, js = route('?mountpoint=RTCM1')
        verifier(st == 200 and js.get('enabled') is False and js.get('by_type') == [], 'éteinte : route vide')
    finally:
        if qc and qc.poll() is None:
            qc.terminate()
            try:
                qc.wait(timeout=30)
            except subprocess.TimeoutExpired:
                qc.kill()
        journal_qc.close()
        code = h.arreter()
        src.arreter()
    verifier(code == 0, f'arrêt propre du hub (code {code})')
    journal = h.texte()
    jqc = (racine / 'mh-qc.log').read_text(errors='replace')
    socle.ECHECS.clear()
    socle.sans_rapport_assainisseur(journal, 'journal du hub')
    socle.sans_rapport_assainisseur(jqc, 'journal de mh-qc')
    ECHECS.extend(socle.ECHECS)
    verifier('collecte rtcm allumée dans le back-office par le compte n° ' in journal, 'journal : allumage noté')
    verifier('collecte rtcm éteinte dans le back-office par le compte n° ' in journal, 'journal : extinction notée')
    verifier('messages RTCM de' not in jqc, 'journal de mh-qc : aucun échec de relevé')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, help='mh-backoffice (assainisseurs) ; mh-qc-san à côté')
    ap.add_argument('--hubctl', required=True, help='mh-hubctl (assainisseurs)')
    ap.add_argument('--poller', required=True, help='mh-poller (assainisseurs), inutilisé ici')
    args = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    racine = Path(tempfile.mkdtemp(prefix='essai-donnees-rtcm-'))
    try:
        jouer(args, base_url, racine)
    finally:
        if ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_donnees_rtcm : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
