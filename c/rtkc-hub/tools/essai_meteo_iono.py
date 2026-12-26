#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Essai de la surveillance de l'ionosphère du hub C (src/routes_iono.c, src/iono.c, src/iono_flux.c,
mh-qc), propre au hub C.

Lance le hub C et mh-qc sur une base PostgreSQL jetable (tools/base_jetable.sh), sur 127.0.0.1,
avec un FAUX caster (flux MSM7 simulé par build/test-iono-san --flux) et un FAUX serveur du
produit Kp sur 127.0.0.1 (aucun accès à la NOAA), puis vérifie :

  - droits : 401 sans compte, 403 pour un propriétaire de bases, lecture par l'opérateur, 403 en
    écriture ;
  - éteint par défaut : le flux d'une base passe par mh-qc sans qu'aucun ROTI ne soit gardé ;
    aucun Kp demandé au faux serveur ;
  - réglage : masque hors de 0 à 60, adresse refusée (schéma, identifiants), Kp sans adresse ;
    une ligne de moderation_log par changement réel, aucune pour un réglage identique ;
  - allumé : les blocs ROTI rangés par mh-qc sont exactement ceux que le même flux donne hors
    ligne (test-iono-san --flux), relus par GET /api/v1/bases/{mp}/iono (heures 1 à 24) ;
  - réseau (GET /api/v1/meteo/iono/bases) : éteint, liste vide ; allumé, dernier bloc mesuré de chaque base,
    médiane du réseau, base la plus agitée ; bases sans mesure récente, archivées ou en quarantaine
    absentes ; heure de la dernière mesure quand elles se sont arrêtées ; aucune requête sortante ;
  - réseau, 24 h de blocs par base : l'enregistrement de chaque base est lu un petit nombre de fois, compté
    en blocs de la table TOAST par PostgreSQL (pas de chronomètre) ;
  - Kp : les deux formes publiées, échelle G de la NOAA, 72 h gardées, cache d'un quart d'heure
    (une seule requête), échec amont (404, illisible, trop gros) : motif rendu, série gardée ;
    requêtes reçues : GET, aucun identifiant ;
  - éteint de nouveau : ROTI et cache du Kp effacés.

  tools/base_jetable.sh python3 -I tools/essai_meteo_iono.py --c build/mh-backoffice-san \
      --qc build/mh-qc-san --sim build/test-iono-san
"""
import argparse
import http.server
import json
import os
import re
import secrets
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request
from pathlib import Path

ICI = Path(__file__).resolve().parent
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
        with urllib.request.urlopen(req, timeout=60) as r:
            donnees, statut = r.read(), r.status
    except urllib.error.HTTPError as e:
        donnees, statut = e.read(), e.code
    try:
        return statut, json.loads(donnees)
    except ValueError:
        return statut, None


def connexion(port, nom, mdp):
    statut, v = appel(port, 'POST', '/api/v1/auth/login', corps={'username': nom, 'password': mdp})
    if statut != 200:
        raise RuntimeError(f'connexion refusée ({statut})')
    return v['token']


def psql(pg_port, sql):
    p = subprocess.run(['psql', '-X', '-q', '-At', '-h', '127.0.0.1', '-p', str(pg_port), '-U', 'postgres',
                        '-d', 'essai', '-v', 'ON_ERROR_STOP=1', '-c', sql], capture_output=True, timeout=60,
                       check=True)
    return p.stdout.decode().strip()


def message(v):
    return json.dumps(v, ensure_ascii=False) if v is not None else ''


# --- faux caster (127.0.0.1 seulement) : une connexion n'est servie que quand l'essai le permet ----
class Caster:
    def __init__(self, flux):
        self.flux = flux
        self.s = socket.socket()
        self.s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.s.bind(('127.0.0.1', 0))
        self.s.listen(8)
        self.port = self.s.getsockname()[1]
        self.arrivees = []           # (numéro, ligne de requête)
        self.feux = [threading.Event() for _ in range(8)]
        self.finis = [threading.Event() for _ in range(8)]
        self.fin = False
        threading.Thread(target=self._accepter, daemon=True).start()

    def _accepter(self):
        while not self.fin:
            try:
                c, _ = self.s.accept()
            except OSError:
                return
            threading.Thread(target=self._servir, args=(c, len(self.arrivees)), daemon=True).start()

    def _servir(self, c, k):
        try:
            d = b''
            while b'\r\n\r\n' not in d and len(d) < 16384:
                x = c.recv(1)
                if not x:
                    return
                d += x
            self.arrivees.append((k, d.split(b'\r\n')[0].decode('latin-1')))
            if k >= len(self.feux) or not self.feux[k].wait(8):
                return
            c.sendall(b'ICY 200 OK\r\n\r\n')
            for i in range(0, len(self.flux), 600):
                if self.fin:
                    return
                c.sendall(self.flux[i:i + 600])
                time.sleep(0.025)
            time.sleep(1)
        except OSError:
            pass
        finally:
            c.close()
            if k < len(self.finis):
                self.finis[k].set()

    def attendre_arrivee(self, k, delai=90):
        fin = time.time() + delai
        while time.time() < fin and len(self.arrivees) <= k:
            time.sleep(0.1)
        return len(self.arrivees) > k

    def arreter(self):
        self.fin = True
        for f in self.feux:
            f.set()
        self.s.close()


# --- faux serveur du produit Kp (127.0.0.1 seulement) ----------------------------------------------
class ServeurKp:
    def __init__(self):
        self.reponse = (404, b'non')
        self.requetes = []

    def demarrer(self):
        srv = self

        class H(http.server.BaseHTTPRequestHandler):
            def do_GET(self):  # noqa: N802
                srv.requetes.append((self.command, self.path, dict(self.headers)))
                statut, corps = srv.reponse
                self.send_response(statut)
                self.send_header('Content-Type', 'application/json')
                self.send_header('Content-Length', str(len(corps)))
                self.end_headers()
                try:
                    self.wfile.write(corps)
                except (BrokenPipeError, ConnectionResetError):
                    pass

            def log_message(self, *a):
                pass

        self.srv = http.server.ThreadingHTTPServer(('127.0.0.1', 0), H)
        self.port = self.srv.server_address[1]
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()

    def arreter(self):
        self.srv.shutdown()
        self.srv.server_close()


def produit_tableaux():
    """Forme « tableau de tableaux » (Kp sur 3 h) : en-tête, valeurs en texte. Le premier point a
    plus de 72 h de moins que le dernier : il n'est pas gardé."""
    lignes = [['time_tag', 'Kp', 'a_running', 'station_count'],
              ['2026-12-10 21:00:00.000', '1.00', '4', '8'],
              ['2026-12-11 00:00:00.000', '4.67', '32', '8'],
              ['2026-12-12 03:00:00.000', '5.00', '48', '8'],
              ['2026-12-12 06:00:00.000', '6.33', '80', '8'],
              ['2026-12-13 09:00:00.000', '7.00', '132', '8'],
              ['2026-12-13 12:00:00.000', '8.67', '300', '8'],
              ['2026-12-14 00:00:00.000', '9.00', '400', '8']]
    return json.dumps(lignes).encode()


def produit_objets():
    """Forme « tableau d'objets » (produit à la minute) : estimated_kp préféré à kp_index."""
    return json.dumps([{'time_tag': '2026-12-14T00:01:00', 'kp_index': 2, 'estimated_kp': 2.33, 'kp': '2P'},
                       {'time_tag': '2026-12-14T00:00:00', 'kp_index': 6, 'estimated_kp': 5.67}]).encode()


def heure(minutes):
    """Heure UTC d'il y a `minutes` minutes, écrite comme mh-qc."""
    return time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime(time.time() - 60 * minutes))


def poser_bloc(pg_port, mp, minutes, mediane, maximum, n=9, brut=None):
    """Range deux blocs pour une base : un ancien, très agité (il ne doit jamais compter), puis le dernier,
    commencé il y a `minutes` minutes. Rend l'heure du dernier."""
    ancien = {'t': heure(minutes + 5), 'n': 9, 'median': 8.0, 'max': 9.0, 'max_sat': 'G01', 'sats': {}}
    dernier = {'t': heure(minutes), 'n': n, 'median': mediane, 'max': maximum, 'max_sat': 'G01', 'sats': {}}
    valeur = brut if brut is not None else json.dumps([ancien, dernier])
    psql(pg_port, f"INSERT INTO settings (key, value, updated_at) VALUES ('meteo:roti:{mp}', '{valeur}', now())"
         " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value")
    return dernier['t']


def toast_lus(pg_port):
    return int(psql(pg_port, "SELECT toast_blks_hit + toast_blks_read FROM pg_statio_user_tables"
                    " WHERE relname = 'settings'"))


def lectures_reseau(port, pg, route, jeton, bases=20):
    """24 h de blocs de 30 satellites par base. PostgreSQL compte les blocs TOAST lus : une lecture entière des
    enregistrements sert d'unité, la route ne doit pas en faire plus de trois (elle en faisait une par champ
    et par condition)."""
    psql(pg, f"INSERT INTO bases (mountpoint, origin, state, country) SELECT 'JR' || i, 'local', 'active', 'FRA'"
         f" FROM generate_series(1, {bases}) i")
    psql(pg, "INSERT INTO settings (key, value, updated_at) SELECT 'meteo:roti:JR' || i, (SELECT jsonb_agg("
         " jsonb_build_object('t', to_char((now() - make_interval(mins => 5 * k + 2)) AT TIME ZONE 'UTC',"
         " 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), 'n', 30, 'median', 0.2, 'max', 0.9, 'max_sat', 'G01', 'sats',"
         " (SELECT jsonb_object_agg('G' || lpad(q::text, 2, '0'), round((random() + i * 0)::numeric, 3))"
         "  FROM generate_series(1, 30) q WHERE k >= 0)) ORDER BY k DESC) FROM generate_series(0, 287) k), now()"
         f" FROM generate_series(1, {bases}) i")
    avant = toast_lus(pg)
    psql(pg, "SELECT sum(length(value::text)) FROM settings WHERE starts_with(key, 'meteo:roti:')")
    unite = toast_lus(pg) - avant
    avant = toast_lus(pg)
    s, v = appel(port, 'GET', route, jeton)
    # Une connexion ouverte rend ses compteurs après coup (une dizaine de secondes au plus).
    fin = time.time() + 40
    lus = 0
    while time.time() < fin and lus < unite // 2:
        time.sleep(0.5)
        lus = toast_lus(pg) - avant
    n = len([x for x in v['bases'] if x['mountpoint'].startswith('JR')]) if s == 200 else 0
    verifier(f'réseau, 24 h de blocs : enregistrements lus trois fois au plus ({lus} blocs pour une unité de {unite})',
             n == bases and unite > bases and unite // 2 <= lus <= 3 * unite, f'{s} {n} bases')
    s, v = appel(port, 'GET', '/api/v1/bases/JR1/iono?hours=24', jeton)
    s2, v2 = appel(port, 'GET', '/api/v1/bases/JR1/iono?hours=24&detail=false', jeton)
    entier, court = len(json.dumps(v)), len(json.dumps(v2))
    verifier(f'base : detail=false, mêmes blocs sans le détail par satellite ({court} octets au lieu de {entier})',
             s == 200 and s2 == 200 and len(v['blocks']) >= 287 and all(len(x['sats']) == 30 for x in v['blocks'])
             and v2['blocks'] == [{k: y for k, y in x.items() if k != 'sats'} for x in v['blocks']]
             and 'sats' not in v2['latest'] and court * 3 < entier, f'{s} {s2} {len(v["blocks"])}')
    s, _ = appel(port, 'GET', '/api/v1/bases/JR1/iono?detail=peut-etre', jeton)
    verifier('base : detail illisible refusé', s == 400, str(s))
    psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:roti:JR%'")
    psql(pg, "DELETE FROM bases WHERE mountpoint LIKE 'JR%'")


def reseau(port, st, route, jeton, io01, kp):
    """Résumé du réseau : bases simulées à côté de IO01 (dont le bloc vient de mh-qc)."""
    pg = st['pg_port']
    noms = ['IO02', 'IO03', 'IO04', 'IO05', 'IO06', 'IO07', 'IO08', 'IO09', 'IO10', 'IO11']
    psql(pg, "INSERT INTO bases (mountpoint, origin, state, country) VALUES "
         + ', '.join(f"('{m}', 'local', 'active', 'FRA')" for m in noms))
    psql(pg, "UPDATE bases SET state = 'archived' WHERE mountpoint = 'IO10'")
    psql(pg, "UPDATE bases SET state = 'quarantine' WHERE mountpoint = 'IO11'")
    lu = "SELECT md5(string_agg(key || value::text || updated_at::text, '' ORDER BY key)) FROM settings"
    avant = psql(pg, lu)
    haut = io01['median'] + 1
    t2 = poser_bloc(pg, 'IO02', 6, haut, haut + 1)
    # IO03 : un seul satellite très agité, médiane basse : le plus grand maximum, pas la base la plus agitée.
    t3 = poser_bloc(pg, 'IO03', 7, 0, haut + 5)
    t4 = poser_bloc(pg, 'IO04', 120, 7, 9)       # muette depuis deux heures
    poser_bloc(pg, 'IO05', -30, 7, 9)       # datée du futur
    # IO06 : aucun bloc avec satellite. IO09 : dernier bloc sans satellite, le précédent (10 min) mesuré.
    creux = lambda m: {'t': heure(m), 'n': 0, 'median': None, 'max': None, 'max_sat': None, 'sats': {}}  # noqa: E731
    poser_bloc(pg, 'IO06', 5, 0, 0, brut=json.dumps([creux(10), creux(5)]))
    mesure9 = {'t': heure(10), 'n': 8, 'median': io01['median'], 'max': io01['median'], 'max_sat': 'G01', 'sats': {}}
    poser_bloc(pg, 'IO09', 5, 0, 0, brut=json.dumps([mesure9, creux(5)]))
    # Très agitées et récentes, mais archivée ou en quarantaine : elles ne comptent pas.
    poser_bloc(pg, 'IO10', 5, 7, 9)
    poser_bloc(pg, 'IO11', 5, 7, 9)
    poser_bloc(pg, 'IO07', 5, 0, 0, brut='[{"t": "2025-99-99T00:00:00Z", "n": 5, "median": 7, "max": 9}]')
    poser_bloc(pg, 'ABSENTE', 5, 7, 9)      # base qui n'existe plus ; IO08 : aucune mesure
    pose = psql(pg, lu)
    s, v = appel(port, 'GET', route, jeton)
    b = {x['mountpoint']: x for x in v['bases']} if s == 200 else {}
    verifier('réseau : base archivée ou en quarantaine absente', s == 200 and not {'IO10', 'IO11'} & set(b), message(v))
    verifier('réseau : dernier bloc sans satellite, le bloc mesuré juste avant compte', b.get('IO09') == {
        'mountpoint': 'IO09', 'last_block_utc': mesure9['t'], 'median': mesure9['median'], 'max': mesure9['max'],
        'n_sat': 8}, message(b.get('IO09')))
    verifier('réseau : heure de la dernière mesure', s == 200
             and v.get('last_measured_utc') == max(x['last_block_utc'] for x in v['bases']), message(v))
    psql(pg, "DELETE FROM settings WHERE key IN ('meteo:roti:IO09', 'meteo:roti:IO10', 'meteo:roti:IO11')")
    s, v = appel(port, 'GET', route, jeton)
    b = {x['mountpoint']: x for x in v['bases']} if s == 200 else {}
    verifier('réseau : bases sans mesure récente ou illisible absentes, ordre des codes', s == 200
             and [x['mountpoint'] for x in v['bases']] == ['IO01', 'IO02', 'IO03'], f'{s} {message(v)}')
    verifier('réseau : dernier bloc de chaque base, valeurs brutes', b.get('IO02') == {
        'mountpoint': 'IO02', 'last_block_utc': t2, 'median': haut, 'max': haut + 1, 'n_sat': 9}
             and b.get('IO03', {}).get('last_block_utc') == t3, message(b))
    verifier('réseau : médiane des trois bases, plus grand maximum, base à la plus haute médiane', s == 200
             and v['network'] == {'median': io01['median'], 'max': haut + 5, 'worst': 'IO02'}, f'{s} {message(v)}')
    psql(pg, "DELETE FROM settings WHERE key = 'meteo:roti:IO03'")
    s, v = appel(port, 'GET', route, jeton)
    verifier('réseau : deux bases, médiane = milieu des deux', s == 200 and v['network']['worst'] == 'IO02'
             and abs(v['network']['median'] - (io01['median'] + haut) / 2) < 1e-9, f'{s} {message(v)}')
    poser_bloc(pg, 'IO03', 7, 0, haut + 5)
    # Mesures arrêtées : liste vide, mais la dernière mesure est datée (et jamais une date du futur).
    psql(pg, "UPDATE bases SET state = 'archived' WHERE mountpoint IN ('IO01', 'IO02', 'IO03')")
    s, v = appel(port, 'GET', route, jeton)
    verifier('réseau : mesures arrêtées depuis deux heures, liste vide et heure de la dernière', s == 200
             and v['bases'] == [] and v['network']['worst'] is None and v.get('last_measured_utc') == t4,
             f'{s} {message(v)}')
    psql(pg, "UPDATE bases SET state = 'active' WHERE mountpoint IN ('IO01', 'IO02', 'IO03')")
    lectures_reseau(port, pg, route, jeton)
    verifier('réseau : aucune requête sortante', not kp.requetes, message(kp.requetes))
    psql(pg, "DELETE FROM settings WHERE key LIKE 'meteo:roti:%' AND key <> 'meteo:roti:IO01'")
    apres = psql(pg, lu)
    verifier('réseau : la lecture n\'écrit rien', apres == avant and pose != avant, f'{avant} {apres}')


def essais(args, st, racine):
    # Flux simulé : 660 s à 1 Hz qui finissent au plus tard 4 min avant maintenant, alignés sur 5 min
    # (deux blocs fermés), et blocs attendus calculés hors ligne sur ce même flux.
    debut = (int(time.time()) - 900) // 300 * 300
    fichier = racine / 'flux.rtcm'
    p = subprocess.run([str(Path(args.sim).resolve()), '--flux', str(fichier), str(debut), '660'],
                       capture_output=True, timeout=300)
    attendus = [json.loads(x) for x in p.stdout.decode().splitlines() if x.strip()]
    verifier('flux simulé et blocs attendus hors ligne', p.returncode == 0 and len(attendus) == 2
             and all(b['n'] >= 4 for b in attendus), f'{p.returncode} {len(attendus)} {p.stderr[-300:]!r}')
    caster = Caster(fichier.read_bytes())
    port = banc.port_libre()
    env = banc.env_hub(st, 'essai', port, racine)
    env_qc = dict(env)
    env_qc.update({'CASTER_HOST': '127.0.0.1', 'CASTER_PORT': str(caster.port)})
    hub = banc.Hub('c-meteo-iono', Path(args.c).resolve(), env, port, racine)
    kp = ServeurKp()
    kp.demarrer()
    journal_qc = (racine / 'mh-qc.log').open('wb')
    qc = None
    secrets_vus = [st['admin_password']]
    R = '/api/v1/meteo/iono/settings'
    B = '/api/v1/bases/IO01/iono'
    K = '/api/v1/meteo/kp'
    N = '/api/v1/meteo/iono/bases'
    vide = {'median': None, 'max': None, 'worst': None}
    url_kp = f'http://127.0.0.1:{kp.port}/products/kp.json'
    rc = 1
    try:
        hub.attendre(120)
        admin = connexion(port, 'admin', st['admin_password'])
        jetons = {}
        for role, nom in (('operator', 'essai-operateur'), ('owner', 'essai-proprio')):
            mdp = secrets.token_urlsafe(18)
            secrets_vus.append(mdp)
            appel(port, 'POST', '/api/v1/users', admin, {'username': nom, 'password': mdp, 'role': role})
            jetons[role] = connexion(port, nom, mdp)
        psql(st['pg_port'], "INSERT INTO bases (mountpoint, origin, state, country) VALUES ('IO01', 'local', 'active', 'FRA')")
        psql(st['pg_port'], "UPDATE bases SET owner_id = (SELECT id FROM users WHERE username = 'essai-proprio')"
             " WHERE mountpoint = 'IO01'")

        print('Droits')
        for methode, chemin, corps in (('GET', R, None), ('PUT', R, {'enabled': False}), ('GET', B, None),
                                       ('GET', K, None), ('GET', N, None)):
            s, _ = appel(port, methode, chemin, None, corps)
            verifier(f'{methode} {chemin} sans compte : 401', s == 401, str(s))
            s, _ = appel(port, methode, chemin, jetons['owner'], corps)
            verifier(f'{methode} {chemin} propriétaire de bases : 403', s == 403, str(s))
        s, _ = appel(port, 'PUT', R, jetons['operator'], {'enabled': True})
        verifier('PUT réglage par l\'opérateur : 403', s == 403, str(s))

        print('Éteint par défaut')
        s, v = appel(port, 'GET', R, jetons['operator'])
        verifier('réglage par défaut : éteint, masque 30°, Kp éteint sans adresse', s == 200 and v == {
            'enabled': False, 'elevation_mask_deg': 30.0, 'default_elevation_mask_deg': 30.0, 'kp_enabled': False,
            'kp_url': '', 'setting_unreadable': False}, f'{s} {message(v)}')
        s, v = appel(port, 'GET', K, jetons['operator'])
        verifier('Kp éteint : rien, aucune requête', s == 200 and v['enabled'] is False and v['series'] == []
                 and v['latest'] is None and v['source'] == 'NOAA SWPC' and not kp.requetes, f'{s} {message(v)}')
        psql(st['pg_port'], "INSERT INTO alerts(key,level,source,message) "
             "VALUES ('qc:unreachable:IO01','warning','qc','simulation')")
        qc = subprocess.Popen([str(Path(args.qc).resolve())], env=env_qc, cwd=racine, stdout=journal_qc,
                              stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL)
        verifier('mh-qc demande le flux de la base', caster.attendre_arrivee(0)
                 and '/IO01 ' in caster.arrivees[0][1], message(caster.arrivees))
        caster.feux[0].set()
        verifier('premier flux joué en entier', caster.finis[0].wait(120))
        time.sleep(1)
        n = psql(st['pg_port'], "SELECT count(*) FROM settings WHERE key LIKE 'meteo:roti:%'")
        resolue = psql(st['pg_port'], "SELECT count(*) FROM alerts WHERE key='qc:unreachable:IO01' "
                       "AND resolved_at IS NOT NULL")
        verifier('alerte antérieure levée au premier flux reçu', resolue == '1', resolue)
        verifier('éteint : flux reçu, aucun ROTI gardé', n == '0', n)
        s, v = appel(port, 'GET', B, jetons['operator'])
        verifier('éteint : la base ne montre rien', s == 200 and v['enabled'] is False and v['blocks'] == []
                 and v['latest'] is None and v['unit'] == 'TECU/min' and 'aucun seuil' in v['note'],
                 f'{s} {message(v)}')

        # Des blocs restés en base ne sont pas montrés tant que la mesure est éteinte.
        poser_bloc(st['pg_port'], 'IO01', 5, 0.2, 0.4)
        s, v = appel(port, 'GET', N, jetons['operator'])
        verifier('réseau, éteint : enabled faux, liste vide, aucun résumé', s == 200 and v['enabled'] is False
                 and v['bases'] == [] and v['network'] == vide and v['mask_deg'] == 30.0
                 and 'aucun seuil' in v['note'], f'{s} {message(v)}')
        psql(st['pg_port'], "DELETE FROM settings WHERE key LIKE 'meteo:roti:%'")

        print('Réglage')
        for corps, quoi in (({'enabled': True, 'elevation_mask_deg': -1}, 'masque négatif'),
                            ({'enabled': True, 'elevation_mask_deg': 61}, 'masque de 61°'),
                            ({'enabled': True, 'kp_enabled': True}, 'Kp sans adresse'),
                            ({'enabled': True, 'kp_url': 'ftp://127.0.0.1/kp.json'}, 'schéma ftp'),
                            ({'enabled': True, 'kp_url': f'http://u:p@127.0.0.1:{kp.port}/kp'}, 'identifiants'),
                            ({'enabled': 'oui'}, 'enabled non booléen'),
                            ({'enabled': True, 'autre': 1}, 'champ inconnu')):
            s, _ = appel(port, 'PUT', R, admin, corps)
            verifier(f'refusé : {quoi}', s in (400, 422), str(s))
        n0 = psql(st['pg_port'], "SELECT count(*) FROM moderation_log WHERE action = 'meteo_iono'")
        verifier('refus : rien journalisé', n0 == '0', n0)
        s, v = appel(port, 'PUT', R, admin, {'enabled': True, 'elevation_mask_deg': 0})
        verifier('allumé, sans masque', s == 200 and v['enabled'] is True and v['elevation_mask_deg'] == 0,
                 f'{s} {message(v)}')
        s, _ = appel(port, 'PUT', R, admin, {'enabled': True, 'elevation_mask_deg': 0})
        n1 = psql(st['pg_port'], "SELECT count(*) FROM moderation_log WHERE action = 'meteo_iono'")
        verifier('une ligne journalisée par changement réel', s == 200 and n1 == '1', f'{s} {n1}')

        s, v = appel(port, 'GET', N, jetons['operator'])
        verifier('réseau, allumé sans mesure : liste vide, aucun résumé', s == 200 and v['enabled'] is True
                 and v['bases'] == [] and v['network'] == vide and v['mask_deg'] == 0
                 and v.get('last_measured_utc', '') is None, f'{s} {message(v)}')

        print('Allumé : ROTI rangés par mh-qc')
        verifier('mh-qc revient chercher le flux', caster.attendre_arrivee(1), message(caster.arrivees))
        caster.feux[1].set()
        verifier('second flux joué en entier', caster.finis[1].wait(120))
        gardes = []
        fin = time.time() + 20
        while time.time() < fin:
            t = psql(st['pg_port'], "SELECT value::text FROM settings WHERE key = 'meteo:roti:IO01'")
            gardes = json.loads(t) if t else []
            if len(gardes) >= 2:
                break
            time.sleep(0.5)
        verifier('blocs rangés = blocs calculés hors ligne sur le même flux', gardes == attendus,
                 f'{message(gardes)} / {message(attendus)}')
        s, v = appel(port, 'GET', B, jetons['operator'])
        verifier('base : blocs des 6 dernières heures', s == 200 and v['enabled'] is True and v['hours'] == 6
                 and v['blocks'] == attendus and v['latest'] == attendus[-1] and v['mountpoint'] == 'IO01'
                 and v['elevation_mask_deg'] == 0, f'{s} {message(v)}')
        s, v = appel(port, 'GET', B + '?hours=1', admin)
        verifier('base : heure demandée (1)', s == 200 and v['blocks'] == attendus and v['hours'] == 1,
                 f'{s} {message(v)}')
        s, v = appel(port, 'GET', N, jetons['operator'])
        d = attendus[-1]
        verifier('réseau : le dernier bloc rangé par mh-qc', s == 200 and v['bases'] == [
            {'mountpoint': 'IO01', 'last_block_utc': d['t'], 'median': d['median'], 'max': d['max'], 'n_sat': d['n']}]
                 and v['network'] == {'median': d['median'], 'max': d['max'], 'worst': 'IO01'}, f'{s} {message(v)}')
        reseau(port, st, N, admin, d, kp)
        for q in ('0', '25', 'x'):
            s, _ = appel(port, 'GET', f'{B}?hours={q}', admin)
            verifier(f'hours={q} refusé', s == 400, str(s))
        s, _ = appel(port, 'GET', '/api/v1/bases/ABSENTE/iono', admin)
        verifier('base inconnue : 404', s == 404, str(s))
        psql(st['pg_port'], "UPDATE settings SET value = '{\"enabled\": true}' WHERE key = 'meteo:iono'")
        s, v = appel(port, 'GET', B, admin)
        verifier('réglage illisible : éteint, rien montré', s == 200 and v['enabled'] is False and v['blocks'] == [],
                 f'{s} {message(v)}')
        s, v = appel(port, 'GET', N, admin)
        verifier('réglage illisible : réseau éteint, liste vide', s == 200 and v['enabled'] is False
                 and v['bases'] == [] and v['network'] == vide, f'{s} {message(v)}')
        s, v = appel(port, 'GET', R, admin)
        verifier('réglage illisible : signalé', s == 200 and v['setting_unreadable'] is True, f'{s} {message(v)}')

        print('Indice Kp')
        kp.reponse = (200, produit_tableaux())
        s, v = appel(port, 'PUT', R, admin, {'enabled': True, 'elevation_mask_deg': 0, 'kp_enabled': True,
                                             'kp_url': url_kp})
        verifier('Kp allumé', s == 200 and v['kp_enabled'] is True and v['kp_url'] == url_kp, f'{s} {message(v)}')
        s, v = appel(port, 'GET', K, jetons['operator'])
        attendu = [{'t': '2026-12-11T00:00:00Z', 'kp': 4.67, 'g_scale': 0},
                   {'t': '2026-12-12T03:00:00Z', 'kp': 5.0, 'g_scale': 1},
                   {'t': '2026-12-12T06:00:00Z', 'kp': 6.33, 'g_scale': 2},
                   {'t': '2026-12-13T09:00:00Z', 'kp': 7.0, 'g_scale': 3},
                   {'t': '2026-12-13T12:00:00Z', 'kp': 8.67, 'g_scale': 4},
                   {'t': '2026-12-14T00:00:00Z', 'kp': 9.0, 'g_scale': 5}]
        verifier('Kp : 72 h, échelle G de la NOAA, dernier point', s == 200 and v['enabled'] is True
                 and v['series'] == attendu and v['latest'] == attendu[-1] and v['error'] is None
                 and v['fetched_at'] and 'G1 Kp 5' in v['note'], f'{s} {message(v)}')
        verifier('une requête GET, sans identifiant', len(kp.requetes) == 1 and kp.requetes[0][0] == 'GET'
                 and kp.requetes[0][1] == '/products/kp.json'
                 and not any(k.lower() in ('authorization', 'cookie') for k in kp.requetes[0][2]),
                 message([r[:2] for r in kp.requetes]))
        s, v2 = appel(port, 'GET', K, admin)
        verifier('cache d\'un quart d\'heure : aucune nouvelle requête', s == 200 and v2['series'] == attendu
                 and len(kp.requetes) == 1, f'{s} {len(kp.requetes)}')
        for rep, quoi in (((404, b'non'), '404'), ((200, b'<html>'), 'illisible'),
                          ((200, b'[' + b' ' * (9 * 1024 * 1024) + b']'), 'trop gros')):
            kp.reponse = rep
            psql(st['pg_port'], "UPDATE settings SET updated_at = now() - interval '1000 seconds'"
                 " WHERE key = 'meteo:kp:cache'")
            avant = len(kp.requetes)
            s, v = appel(port, 'GET', K, admin)
            verifier(f'amont {quoi} : motif rendu, série précédente gardée', s == 200 and v['error']
                     and v['series'] == attendu and len(kp.requetes) == avant + 1, f'{s} {message(v)[:300]}')
        kp.reponse = (200, produit_objets())
        psql(st['pg_port'], "UPDATE settings SET updated_at = now() - interval '1000 seconds' WHERE key = 'meteo:kp:cache'")
        s, v = appel(port, 'GET', K, admin)
        verifier('forme « objets » : estimated_kp, triée', s == 200 and v['error'] is None and v['series'] == [
            {'t': '2026-12-14T00:00:00Z', 'kp': 5.67, 'g_scale': 1},
            {'t': '2026-12-14T00:01:00Z', 'kp': 2.33, 'g_scale': 0}], f'{s} {message(v)}')
        s, v = appel(port, 'PUT', R, admin, {'enabled': True, 'elevation_mask_deg': 0, 'kp_enabled': False})
        n = psql(st['pg_port'], "SELECT count(*) FROM settings WHERE key = 'meteo:kp:cache'")
        verifier('Kp éteint : cache effacé, adresse gardée', s == 200 and n == '0' and v['kp_enabled'] is False
                 and v['kp_url'] == url_kp, f'{s} {n} {message(v)}')
        avant = len(kp.requetes)
        s, v = appel(port, 'GET', K, admin)
        verifier('Kp éteint : rien, aucune requête', s == 200 and v['enabled'] is False and v['series'] == []
                 and len(kp.requetes) == avant, f'{s} {message(v)}')

        print('Éteint de nouveau')
        appel(port, 'PUT', R, admin, {'enabled': True, 'elevation_mask_deg': 0, 'kp_enabled': True})
        appel(port, 'GET', K, admin)
        s, v = appel(port, 'PUT', R, admin, {'enabled': False})
        n = psql(st['pg_port'], "SELECT count(*) FROM settings WHERE key LIKE 'meteo:roti:%' OR key = 'meteo:kp:cache'")
        verifier('éteint : ROTI et cache du Kp effacés', s == 200 and v['enabled'] is False and n == '0', f'{s} {n}')
        n = psql(st['pg_port'], "SELECT count(*) FROM moderation_log WHERE action = 'meteo_iono'")
        # allumé, Kp allumé, Kp éteint, Kp rallumé, éteint (la retouche directe en base n'est pas une
        # requête de l'administrateur)
        verifier('journal des réglages : une ligne par changement', n == '5', n)
        d = psql(st['pg_port'], "SELECT details::text FROM moderation_log WHERE action = 'meteo_iono' ORDER BY id DESC LIMIT 1")
        verifier('journal : le réglage, rien de personnel', '"enabled": false' in d and 'essai-' not in d, d)
    finally:
        if qc:
            qc.terminate()
            try:
                rqc = qc.wait(30)
            except subprocess.TimeoutExpired:
                qc.kill()
                rqc = -9
        else:
            rqc = 0
        journal_qc.close()
        rc = hub.arreter()
        kp.arreter()
        caster.arreter()
    verifier('arrêt propre du hub', rc == 0, f'code {rc}')
    verifier('arrêt propre de mh-qc', rqc == 0, f'code {rqc}')
    for nom in ('c-meteo-iono.log', 'mh-qc.log'):
        journal = (racine / nom).read_text(errors='replace')
        verifier(f'{nom} sans rapport d\'assainisseur', 'ERROR: AddressSanitizer' not in journal
                 and 'runtime error' not in journal and 'LeakSanitizer' not in journal, journal[-2000:])
        verifier(f'{nom} sans nom de compte ni mot de passe', 'essai-operateur' not in journal
                 and 'essai-proprio' not in journal and not any(m in journal for m in secrets_vus))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', default=str(ICI.parent / 'build' / 'mh-backoffice-san'))
    ap.add_argument('--qc', default=str(ICI.parent / 'build' / 'mh-qc-san'))
    ap.add_argument('--sim', default=str(ICI.parent / 'build' / 'test-iono-san'))
    args = ap.parse_args()
    url = os.environ.get('MH_PUB_DB_URL', '')
    m = re.match(r'postgres://postgres@127\.0\.0\.1:(\d+)/postgres', url)
    if not m:
        sys.exit('essai_meteo_iono : à lancer par tools/base_jetable.sh (MH_PUB_DB_URL absent)')
    pg_port = int(m.group(1))
    racine = Path(tempfile.mkdtemp(prefix='essai-meteo-iono.'))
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
        if code and os.environ.get('GARDER'):
            print(f'journaux gardés dans {racine}')
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_meteo_iono : {passes} vérifications passées, {len(echecs)} échec(s)'
          + (' : ' + ', '.join(echecs) if echecs else ''))
    sys.exit(code)


if __name__ == '__main__':
    main()
