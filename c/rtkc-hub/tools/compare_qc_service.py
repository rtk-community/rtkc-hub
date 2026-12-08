#!/usr/bin/env python3
"""Contrôle qualité en service : gnss-qc (Rust) et mh-qc (C) comparés.

Chaque programme tourne sur sa copie de la base du banc (banc.py preparer, PostgreSQL local) et
parle à son propre faux caster NTRIP (127.0.0.1 seulement), qui sert les mêmes flux : morceaux de
flux simulés (mh-gnss archive : MSM7, éphémérides, 1005, 1033) envoyés à des instants donnés
depuis l'ouverture de chaque connexion. Les deux programmes sont lancés au même instant.

Comparés, ligne à ligne :
  - stream_qc (fenêtres de 10 s : compteurs, types, satellites, bandes, 1005/1033/1230,
    éphémérides, position, écart, score et détail ; présence de la latence) ;
  - stream_sky (ciel par minute : satellites, C/N0, azimut, élévation, sauts ; suite des messages
    sans les durées mesurées à l'arrivée : cadence, régularité, intervalles, place des époques) ;
  - bases (score, détail, récepteur, référence), base_positions, settings « bench:* » (sans
    l'heure), alerts (clé, niveau, source, base, message, données, close ou non) ;
  - vbs_probes, service_probes et service_probe_results (sans les durées mesurées) ;
  - requêtes reçues par le faux caster (méthode, chemin, en-têtes ; heure de la GGA retirée),
    trames publiées sous le flux d'éphémérides (ensemble des trames), fichiers de l'archive.
Le port du faux caster de chaque côté est remplacé par « PORT » dans les textes comparés.
Hors comparaison : last_by_type (heure de réception de chaque type), notifications pg_notify,
journal error_reports (textes du hub C, comme pour les autres programmes : banc/regles.json).

    python3 -I tools/compare_qc_service.py --rust …/gnss-qc --c build/mh-qc-san --mh-gnss build/mh-gnss [scénarios…]
"""
import argparse
import base64
import json
import os
import random
import re
import socket
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI.parent / 'banc'))
import banc  # noqa: E402


# ----------------------------------------------------------------------------- flux simulés

def trames(b):
    out, i = [], 0
    while i + 6 <= len(b):
        if b[i] != 0xD3:
            i += 1
            continue
        n = ((b[i + 1] & 3) << 8) | b[i + 2]
        out.append(b[i:i + n + 6])
        i += n + 6
    return out


def simule(mh_gnss, d, nom, graine, lat, lon, h, secs=200):
    """Trames d'un flux simulé (secs secondes à 1 Hz), par époque (une liste de trames par seconde)."""
    t0 = 1793437200
    sub = Path(d) / f'sim-{nom}'
    subprocess.run([mh_gnss, 'archive', str(sub), 'B', str(t0), str(secs), '1', str(graine), str(graine + 1),
                    repr(lat), repr(lon), repr(h), '0', str(t0 - 86400)],
                   check=True, capture_output=True, env={'ASAN_OPTIONS': 'detect_leaks=0'}, timeout=600)
    fr = trames(b''.join(f.read_bytes() for f in sorted(sub.rglob('*.rtcm3'))))
    # une seconde = les trames jusqu'à la 1005 suivante (le simulateur l'écrit en tête d'époque)
    secondes, cur = [], []
    for f in fr:
        t = (f[3] << 4) | (f[4] >> 4)
        if t == 1005 and cur:
            secondes.append(cur)
            cur = []
        cur.append(f)
    if cur:
        secondes.append(cur)
    return secondes


def morceaux(secondes, debut=0.3, pas=1.0, n=None, coupe=True):
    """Une seconde de flux par morceau, à debut + k × pas ; parfois coupée au milieu d'une trame."""
    out = []
    reste = b''
    for k, s in enumerate(secondes[:n] if n else secondes):
        b = reste + b''.join(s)
        reste = b''
        if coupe and k % 7 == 3 and len(b) > 10:
            c = len(b) - 5
            b, reste = b[:c], b[c:]
        out.append([debut + k * pas, b.hex()])
    if reste:
        out.append([debut + len(out) * pas, reste.hex()])
    return out


# ----------------------------------------------------------------------------- faux caster

class FauxCaster:
    """`script` : {mountpoint: [connexion, …]}, connexion = {"morceaux": [[délai_s, hex], …],
    "fin": "fermer"|"silence", "reponse": "icy"|"http"|"sourcetable"} ; la dernière sert aux
    suivantes. `cibles` : {mountpoint: mot de passe} des sources publiées (POST)."""

    def __init__(self, script, cibles):
        self.script, self.cibles = script, cibles
        self.requetes, self.publications, self.connexions = [], [], {}
        self.lock = threading.Lock()
        self.s = socket.socket()
        self.s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.s.bind(('127.0.0.1', 0))
        self.s.listen(32)
        self.port = self.s.getsockname()[1]
        self.ouvertes = []
        self.arret = False
        threading.Thread(target=self._accepter, daemon=True).start()

    def _accepter(self):
        while not self.arret:
            try:
                c, _ = self.s.accept()
            except OSError:
                return
            self.ouvertes.append(c)
            threading.Thread(target=self._servir, args=(c,), daemon=True).start()

    def _servir(self, c):
        try:
            c.settimeout(300)
            d = b''
            while b'\r\n\r\n' not in d and len(d) < 16384:
                x = c.recv(1)
                if not x:
                    return
                d += x
            lignes = d.decode('latin-1').split('\r\n')
            meth, chemin = lignes[0].split(' ')[0], lignes[0].split(' ')[1]
            ent = []
            for l in lignes[1:]:
                if ':' in l:
                    k, v = l.split(':', 1)
                    k, v = k.strip().lower(), v.strip()
                    if k == 'ntrip-gga':  # heure de la GGA : celle de chaque programme
                        v = re.sub(r'^\$(..)GGA,[0-9.]+,', r'$\1GGA,HHMMSS,', v)
                        v = re.sub(r'\*[0-9A-F]{2}$', '*CS', v)
                    ent.append((k, v))
            mp = chemin.lstrip('/')
            with self.lock:
                self.requetes.append((meth, chemin, sorted(ent)))
            if meth == 'GET':
                self._source(c, mp)
            elif meth == 'POST':
                self._cible(c, mp, dict(ent))
        except OSError:
            pass
        finally:
            try:
                c.close()
            except OSError:
                pass

    def _source(self, c, mp):
        conns = self.script.get(mp)
        if not conns:
            c.sendall(b'SOURCETABLE 200 OK\r\nContent-Type: text/plain\r\n\r\nENDSOURCETABLE\r\n')
            return
        with self.lock:
            k = self.connexions.get(mp, 0)
            self.connexions[mp] = k + 1
        cn = conns[min(k, len(conns) - 1)]
        rep = cn.get('reponse', 'icy')
        if rep == 'sourcetable':
            c.sendall(b'SOURCETABLE 200 OK\r\n\r\nENDSOURCETABLE\r\n')
            return
        c.sendall(b'ICY 200 OK\r\n\r\n' if rep == 'icy' else
                  b'HTTP/1.1 200 OK\r\nNtrip-Version: Ntrip/2.0\r\nContent-Type: gnss/data\r\n\r\n')
        t0 = time.time()
        for delai, h in cn.get('morceaux', []):
            time.sleep(max(0.0, t0 + delai - time.time()))
            c.sendall(bytes.fromhex(h))
        if cn.get('fin', 'silence') == 'silence':
            c.settimeout(cn.get('silence_s', 300))
            try:
                while c.recv(4096):  # GGA relues et jetées
                    pass
            except OSError:
                pass

    def _cible(self, c, mp, ent):
        pw = self.cibles.get(mp)
        attendu = 'Basic ' + base64.b64encode(f'hub:{pw}'.encode()).decode() if pw else None
        if not pw or ent.get('authorization') != attendu:
            c.sendall(b'HTTP/1.1 401 Unauthorized\r\n\r\n')
            return
        c.sendall(b'HTTP/1.1 200 OK\r\nNtrip-Version: Ntrip/2.0\r\n\r\n')
        pub = [mp, bytearray()]
        with self.lock:
            self.publications.append(pub)
        f = c.makefile('rb')
        while True:
            l = f.readline()
            if not l:
                return
            n = int(l.strip().split(b';')[0] or b'0', 16)
            if n == 0:
                return
            d = f.read(n)
            f.read(2)
            with self.lock:
                pub[1] += d

    def fermer(self):
        self.arret = True
        self.s.close()
        for c in list(self.ouvertes):
            try:
                c.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass


# ----------------------------------------------------------------------------- scénarios

REF1 = (45.0, 3.0, 300.0)
REF2 = (45.3, 3.4, 150.0)


def ecef(lat, lon, h):
    import math
    a, f = 6378137.0, 1 / 298.257222101
    e2 = f * (2 - f)
    la, lo = math.radians(lat), math.radians(lon)
    n = a / math.sqrt(1 - e2 * math.sin(la) ** 2)
    return ((n + h) * math.cos(la) * math.cos(lo), (n + h) * math.cos(la) * math.sin(lo), (n * (1 - e2) + h) * math.sin(la))


def scenarios(flux):
    b1, b2 = flux['B1'], flux['B2']
    x1 = ecef(*REF1)
    x2 = ecef(*REF2)

    def ref(mp, x):
        return f"UPDATE bases SET ref_x = {x[0]}, ref_y = {x[1]}, ref_z = {x[2]} WHERE mountpoint = '{mp}'"
    return {
        'nominal': {
            'duree': 76,
            'sql': ["INSERT INTO bases (mountpoint, origin, state, qc_enabled) VALUES ('B1', 'local', 'active', true)",
                    "INSERT INTO bases (mountpoint, origin, state, qc_enabled) VALUES ('B2', 'remote', 'active', true)",
                    "INSERT INTO bases (mountpoint, origin, state, qc_enabled) VALUES ('B3', 'remote', 'active', false)",
                    ref('B1', x1), ref('B2', x2), ref('B3', x2)],
            'script': {'B1': [{'morceaux': morceaux(b1, n=80)}], 'B2': [{'morceaux': morceaux(b2, n=80), 'reponse': 'http'}]},
        },
        'reference_et_ecart': {
            'duree': 34,
            'env': {'ALERT_POSITION_M': '0.5'},
            'sql': ["INSERT INTO bases (mountpoint, origin, state, qc_enabled, ref_x, ref_y, ref_z) VALUES "
                    f"('B1', 'local', 'active', true, {x1[0] + 3}, {x1[1]}, {x1[2]})"],
            'script': {'B1': [{'morceaux': morceaux(b1, n=40)}]},
        },
        'muet_et_injoignable': {
            'duree': 62,
            'env': {'ALERT_SILENT_AFTER_S': '15'},
            'sql': ["INSERT INTO bases (mountpoint, origin, state, qc_enabled) VALUES ('B1', 'local', 'active', true)",
                    "INSERT INTO bases (mountpoint, origin, state, qc_enabled) VALUES ('ABSENTE', 'local', 'active', true)",
                    ref('B1', x1), ref('ABSENTE', x2)],
            'script': {'B1': [{'morceaux': morceaux(b1, n=6), 'fin': 'silence'},
                              {'reponse': 'sourcetable'},
                              {'morceaux': morceaux(b1, n=60)}]},
        },
        'bancs': {
            'duree': 64,
            'sql': ["INSERT INTO benches (name) VALUES ('ANT'), ('SEUL')",
                    "INSERT INTO bases (mountpoint, origin, state, qc_enabled, bench) VALUES ('B1', 'local', 'active', true, 'ANT')",
                    "INSERT INTO bases (mountpoint, origin, state, qc_enabled, bench) VALUES ('B2', 'local', 'active', true, 'ANT')",
                    "INSERT INTO bases (mountpoint, origin, state, qc_enabled, bench) VALUES ('B4', 'local', 'active', true, 'SEUL')",
                    ref('B1', x1), ref('B2', x2), ref('B4', x2)],
            'script': {'B1': [{'morceaux': morceaux(b1, n=70)}], 'B2': [{'morceaux': morceaux(b2, n=70)}]},
        },
        'doublons': {
            'duree': 200,
            'sql': ["INSERT INTO bases (mountpoint, origin, state, qc_enabled) VALUES ('B1', 'local', 'active', true)",
                    "INSERT INTO bases (mountpoint, origin, state, qc_enabled) VALUES ('B1BIS', 'local', 'active', true)",
                    ref('B1', x1), ref('B1BIS', x1)],
            'script': {'B1': [{'morceaux': morceaux(b1, n=200)}], 'B1BIS': [{'morceaux': morceaux(b1, n=200)}]},
        },
        'sondes_et_rovers': {
            'duree': 76,
            'env': {'VBS_ENABLE': '1', 'VBS_MOUNTPOINT': 'VBS', 'SERVICE_PROBE_MEASURE_S': '2',
                    'SERVICE_PROBE_CONNECT_TIMEOUT_S': '1', 'SERVICE_PROBE_RAISE_AFTER': '1',
                    'SERVICE_PROBE_RESOLVE_AFTER': '1', 'SERVICE_PROBE_EPOCHS': '3'},
            'sql': [f"INSERT INTO bases (mountpoint, origin, state, qc_enabled, ref_x, ref_y, ref_z) VALUES ('B1', 'remote', 'active', false, {x1[0]}, {x1[1]}, {x1[2]})",
                    "INSERT INTO vbs_probes (name, lat, lon, alt) VALUES ('nord', 45.1, 3.0, 200)",
                    "INSERT INTO vbs_probes (name, lat, lon, alt, enabled) VALUES ('arret', 45.1, 3.0, 200, false)",
                    "INSERT INTO service_probes (name, mountpoint, lat, lon, via_public, interval_s) VALUES ('proche', 'NEAR', 45.0, 3.0, false, 30)",
                    "INSERT INTO service_probes (name, mountpoint, via_public, interval_s) VALUES ('absent', 'NULLEPART', false, 30)"],
            'script': {'VBS': [{'morceaux': morceaux(b1, n=80)}],
                       'NEAR': [{'morceaux': morceaux(b1, debut=0.05, pas=0.1, n=12, coupe=False)}]},
        },
        'ephemerides_et_archive': {
            'duree': 46,
            'archive': True,
            'sql': ["INSERT INTO bases (mountpoint, origin, state, qc_enabled) VALUES ('B1', 'local', 'active', true)",
                    "INSERT INTO bases (mountpoint, origin, state, qc_enabled) VALUES ('B2', 'remote', 'active', true)",
                    "INSERT INTO ssr_config (id, output_password, eph_enabled, eph_mountpoint, eph_password) VALUES "
                    "(1, 'x', true, 'EPHR', 'mdp-eph') ON CONFLICT (id) DO UPDATE SET eph_enabled = true, "
                    "eph_mountpoint = 'EPHR', eph_password = 'mdp-eph'",
                    ref('B1', x1), ref('B2', x2)],
            'cibles': {'EPHR': 'mdp-eph'},
            'script': {'B1': [{'morceaux': morceaux(b1, n=50)}], 'B2': [{'morceaux': morceaux(b2, n=50)}]},
        },
        'retraits': {
            'duree': 70,
            'env': {'SERVICE_PROBE_MEASURE_S': '2', 'SERVICE_PROBE_CONNECT_TIMEOUT_S': '1',
                    'SERVICE_PROBE_RAISE_AFTER': '1'},
            'sql': ["INSERT INTO bases (mountpoint, origin, state, qc_enabled) VALUES ('B1', 'local', 'active', true)",
                    "INSERT INTO bases (mountpoint, origin, state, qc_enabled) VALUES ('B2', 'remote', 'active', true)",
                    "INSERT INTO service_probes (name, mountpoint, via_public, interval_s) VALUES ('perdu', 'NULLEPART', false, 30)",
                    ref('B1', x1), ref('B2', x2)],
            'sql_a': [[32, "UPDATE bases SET state = 'archived' WHERE mountpoint = 'B2'"],
                      [32, "DELETE FROM service_probes WHERE name = 'perdu'"]],
            # B2 : première connexion refusée, la suivante 2 s plus tard (jitter(2 s) = 2 s) : ses
            # minuteries ne tombent pas au même instant que la boucle de 30 s qui l'arrête.
            'script': {'B1': [{'morceaux': morceaux(b1, n=75)}],
                       'B2': [{'reponse': 'sourcetable'}, {'morceaux': morceaux(b2, n=75)}]},
        },
    }


# ----------------------------------------------------------------------------- relevés

VOLATILS_SUITE = ('cadence_s', 'jitter_s', 'epoch_fraction_s', 'epoch_grid_s', 'epoch_off_grid_s')


def lignes(st, db, sql):
    out = banc.psql(st, db, sql)
    return [l.split('\x1f') for l in out.splitlines()] if out else []


def releve(st, db, port, cote):
    def norm(s):
        return s.replace(f':{port}', ':PORT').replace(f'"port": {port}', '"port": PORT').replace(f'"port":{port}', '"port":PORT')
    r = {}
    sep = "E'\\x1f'"
    r['stream_qc'] = [norm(l) for l in banc.psql(st, db, f"""SELECT concat_ws({sep}, mountpoint, window_s, bytes, frames,
        crc_errors, epochs, latency_ms_avg IS NOT NULL, latency_ms_max IS NOT NULL, msg_counts, sats, bands, has_1005,
        has_1033, has_1230, has_eph, pos_x, pos_y, pos_z, pos_dev_m, score, health_detail)
        FROM stream_qc ORDER BY mountpoint, id""").splitlines()]
    sky = []
    for l in banc.psql(st, db, f"SELECT concat_ws({sep}, mountpoint, window_s, sats, suite) FROM stream_sky ORDER BY mountpoint, id").splitlines():
        mp, ws, sats, suite = l.split('\x1f')
        u = json.loads(suite)
        for k in VOLATILS_SUITE:
            u.pop(k, None)
        for t in u.get('types', {}).values():
            t.pop('interval_s', None)
        sky.append([mp, ws, json.loads(sats), u])
    r['stream_sky'] = sky
    r['bases'] = banc.psql(st, db, f"""SELECT concat_ws({sep}, mountpoint, health_score, health_detail, receiver, ref_x, ref_y,
        ref_z, ref_source, last_seen_at IS NOT NULL, last_qc_at IS NOT NULL) FROM bases ORDER BY mountpoint""").splitlines()
    r['base_positions'] = banc.psql(st, db, f"""SELECT concat_ws({sep}, mountpoint, source, x, y, z, lat, lon, h)
        FROM base_positions ORDER BY mountpoint, id""").splitlines()
    r['alerts'] = sorted(norm(l) for l in banc.psql(st, db, f"""SELECT concat_ws({sep}, key, level, source,
        coalesce(mountpoint, '-'), message, coalesce(data::text, '-'), resolved_at IS NOT NULL) FROM alerts""").splitlines())
    bench = []
    for l in banc.psql(st, db, f"SELECT concat_ws({sep}, key, value) FROM settings WHERE key LIKE 'bench:%' ORDER BY key").splitlines():
        k, v = l.split('\x1f')
        v = json.loads(v)
        v.pop('at', None)
        bench.append([k, v])
    r['bench'] = bench
    r['vbs_probes'] = banc.psql(st, db, f"""SELECT concat_ws({sep}, name, served_kind, served_by, station_id, pos_lat, pos_lon,
        pos_dist_km, score, detail, last_qc_at IS NOT NULL) FROM vbs_probes ORDER BY name""").splitlines()
    r['service_probes'] = [norm(l) for l in banc.psql(st, db, f"""SELECT concat_ws({sep}, name, state, last_public, last_endpoint,
        last_error, last_reasons, failures, successes, alert_open) FROM service_probes ORDER BY name""").splitlines()]
    r['service_probe_results'] = [norm(l) for l in banc.psql(st, db, f"""SELECT concat_ws({sep}, p.name, r.ok, r.state, r.public_path,
        r.endpoint, r.connect_ms IS NOT NULL, r.first_frame_ms IS NOT NULL, r.frames, r.bytes, r.crc_errors, r.epochs,
        r.latency_ms_avg IS NOT NULL, r.sats, r.has_1005, r.station_id, r.served_by, r.error, r.reasons)
        FROM service_probe_results r JOIN service_probes p ON p.id = r.probe_id ORDER BY p.name, r.id""").splitlines()]
    return r


def arbre(d):
    out = {}
    if d and Path(d).exists():
        for p in sorted(Path(d).rglob('*')):
            if p.is_file():
                out[str(p.relative_to(d))] = p.read_bytes().hex()
    return out


def comparer_fenetres(a, b):
    """Fenêtres de 10 s : même suite, au dernier près (arrêt des deux programmes au même instant,
    fenêtre en cours d'écriture d'un côté seulement)."""
    if a == b:
        return True
    par = {}
    for cote, rows in (('r', a), ('c', b)):
        for l in rows:
            par.setdefault(l.split('\x1f')[0], {'r': [], 'c': []})[cote].append(l)
    for mp, v in par.items():
        r, c = v['r'], v['c']
        n = min(len(r), len(c))
        if abs(len(r) - len(c)) > 1 or r[:n] != c[:n]:
            return False
    return True


def un_scenario(st, args, n, nom, sc):
    with tempfile.TemporaryDirectory(prefix='hubc-qc-', dir=args.tmp) as td:
        td = Path(td)
        cotes = []
        for cote, binaire in (('rust', args.rust), ('c', args.c)):
            db = f'qc_{cote}_{n}'
            banc.psql(st, 'postgres', f'DROP DATABASE IF EXISTS {db} WITH (FORCE)')
            banc.psql(st, 'postgres', f'CREATE DATABASE {db} TEMPLATE modele OWNER hub')
            fc = FauxCaster(json.loads(json.dumps(sc['script'])), sc.get('cibles', {}))
            for q in sc['sql']:
                q = q.replace("'remote', 'active'", "'remote', 'active'")
                banc.psql(st, db, q)
            # bases distantes : servies par le même faux caster (endpoint_for)
            banc.psql(st, db, f"UPDATE bases SET remote_host = '127.0.0.1', remote_port = {fc.port} WHERE origin = 'remote'")
            env = {
                'PATH': '/usr/bin:/bin', 'LANG': 'C.UTF-8', 'HOME': str(td),
                'DATABASE_URL': banc.url_base(st, db), 'JWT_SECRET': st['jwt_secret'],
                'MAPI_PASSWORD': st['mapi_password'], 'CASTER_HOST': '127.0.0.1',
                'CASTER_PORT': str(fc.port), 'CASTER_ADM_PORT': str(st['port_ferme']),
                'RUST_LOG': 'info', 'MH_LOG': 'info',
                'ASAN_OPTIONS': 'detect_leaks=1:abort_on_error=1', 'UBSAN_OPTIONS': 'print_stacktrace=1:halt_on_error=1',
            }
            arch = None
            if sc.get('archive'):
                arch = td / f'archive-{cote}'
                env['HUB_ARCHIVE_DIR'] = str(arch)
                env['HUB_ARCHIVE_DAYS'] = '2'
            env.update(sc.get('env', {}))
            cotes.append({'nom': cote, 'db': db, 'fc': fc, 'env': env, 'binaire': binaire, 'arch': arch,
                          'journal': (td / f'{cote}.log').open('wb')})
        for c in cotes:
            c['proc'] = subprocess.Popen([str(Path(c['binaire']).resolve())], env=c['env'], stdout=c['journal'],
                                         stderr=subprocess.STDOUT)
        t0 = time.time()
        sql_a = list(sc.get('sql_a', []))
        while time.time() - t0 < sc['duree']:
            while sql_a and time.time() - t0 >= sql_a[0][0]:
                q = sql_a.pop(0)[1]
                for c in cotes:
                    banc.psql(st, c['db'], q)
            time.sleep(0.2)
        codes = []
        for c in cotes:
            c['proc'].terminate()
            try:
                c['proc'].wait(timeout=15)
            except subprocess.TimeoutExpired:
                c['proc'].kill()
                c['proc'].wait()
            codes.append(c['proc'].returncode)
            c['journal'].close()
            c['fc'].fermer()
        res = []
        for c in cotes:
            r = releve(st, c['db'], c['fc'].port, c['nom'])
            r['requetes'] = sorted(set((m, p, json.dumps(e)) for m, p, e in c['fc'].requetes))
            r['ephemerides'] = sorted(set(f.hex() for mp, b in c['fc'].publications for f in trames(bytes(b))))
            r['archive'] = arbre(c['arch'])
            res.append(r)
            c['texte'] = Path(c['journal'].name).read_text(errors='replace')
        ecarts = []
        for k in res[0]:
            same = comparer_fenetres(res[0][k], res[1][k]) if k == 'stream_qc' else res[0][k] == res[1][k]
            if not same and k == 'stream_qc':
                par = {}
                for cote, rows in (('r', res[0][k]), ('c', res[1][k])):
                    for l in rows:
                        par.setdefault(l.split('\x1f')[0], {'r': [], 'c': []})[cote].append(l)
                for mp, v in par.items():
                    for i, (x, y) in enumerate(zip(v['r'], v['c'])):
                        if x != y:
                            fx, fy = x.split('\x1f'), y.split('\x1f')
                            diff = [(j, a_, b_) for j, (a_, b_) in enumerate(zip(fx, fy)) if a_ != b_]
                            ecarts.append(f'stream_qc {mp} fenêtre {i} (Rust {len(v["r"])}, C {len(v["c"])}) : champs {diff}'
                                          f' ; octets Rust {[l.split(chr(31))[2] for l in v["r"]]}, C {[l.split(chr(31))[2] for l in v["c"]]}')
                            break
                    else:
                        if abs(len(v['r']) - len(v['c'])) > 1:
                            ecarts.append(f'stream_qc {mp} : Rust {len(v["r"])} fenêtres, C {len(v["c"])}')
                continue
            if not same and k == 'stream_sky':
                for i, (x, y) in enumerate(zip(res[0][k], res[1][k])):
                    if x != y:
                        d = [(j, json.dumps(a_)[:300], json.dumps(b_)[:300]) for j, (a_, b_) in enumerate(zip(x, y)) if a_ != b_]
                        if len(d) == 1 and d[0][0] == 3:
                            d = [(kk, x[3].get(kk), y[3].get(kk)) for kk in set(x[3]) | set(y[3]) if x[3].get(kk) != y[3].get(kk)]
                        ecarts.append(f'stream_sky ligne {i} ({x[0]}) : {d}')
                        break
                else:
                    ecarts.append(f'stream_sky : Rust {len(res[0][k])} lignes, C {len(res[1][k])}')
                continue
            if not same:
                ecarts.append(f'{k} : Rust {json.dumps(res[0][k], ensure_ascii=False)[:2500]}\n      C    '
                              f'{json.dumps(res[1][k], ensure_ascii=False)[:2500]}')
        if codes[1] != 0 and Path(args.c).resolve() != Path(args.rust).resolve():
            ecarts.append(f'mh-qc : arrêt avec le code {codes[1]}')
        for motif in ('AddressSanitizer', 'LeakSanitizer', 'runtime error:'):
            if motif in cotes[1]['texte']:
                ecarts.append(f'mh-qc : rapport « {motif} »')
        if ecarts and args.verbeux:
            print(cotes[0]['texte'][-2000:])
            print(cotes[1]['texte'][-3000:])
        for c in cotes:
            banc.psql(st, 'postgres', f'DROP DATABASE IF EXISTS {c["db"]} WITH (FORCE)')
        resume = {k: len(v) for k, v in res[0].items()}
        return ecarts, resume


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--rust', required=True)
    ap.add_argument('--c', required=True)
    ap.add_argument('--mh-gnss', required=True)
    ap.add_argument('--tmp', default=None)
    ap.add_argument('-v', '--verbeux', action='store_true')
    ap.add_argument('scenarios', nargs='*')
    a = ap.parse_args()
    random.seed(2026)
    st = banc.etat()
    with tempfile.TemporaryDirectory(prefix='hubc-qc-sim-', dir=a.tmp) as d:
        flux = {'B1': simule(a.mh_gnss, d, 'B1', 7, *REF1), 'B2': simule(a.mh_gnss, d, 'B2', 11, *REF2)}
    sc = scenarios(flux)
    total = 0
    for n, nom in enumerate(a.scenarios or sc):
        e, s = un_scenario(st, a, n, nom, sc[nom])
        print(f'== {nom} : ' + ', '.join(f'{k} {v}' for k, v in s.items() if v) +
              f' : {"identiques" if not e else str(len(e)) + " ÉCART(S)"}', flush=True)
        for x in e:
            print('  ÉCART ' + x)
        total += len(e)
    print(f'TOTAL : {len(a.scenarios or sc)} scénarios, {total} écart(s)')
    return 1 if total else 0


if __name__ == '__main__':
    sys.exit(main())
