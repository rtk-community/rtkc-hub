#!/usr/bin/env python3
"""Pont Android du rover : librover_android.so du Rust (espace-rover/rover-android) et du C
(c_port/rover/android) comparés au travers d'une vraie JVM.

Le même banc Java (fr/rtkc/rover/Harness.java, mêmes méthodes natives que l'objet Kotlin de
l'application) charge l'une puis l'autre bibliothèque et joue le même scénario : appels JNI
(chaînes nulles, poignée nulle, surrogats isolés, NUL, longueurs négatives), configurations
refusées ou acceptées, liaison de la plateforme face à de faux casters NTRIP sur 127.0.0.1
(corrections rendues à l'octet près, reprise de liaison, file pleine, cœur qui ferme sa liaison
après 30 s de silence, liaisons remises coup sur coup), relevé. Comparés : chaque résultat, ligne
à ligne ; dans les JSON d'état et de position, les horodatages et les compteurs qui dépendent du
temps sont masqués (liste MASQUES), les autres champs comparés tels quels.

    python3 -I compare_android.py --rust …/librover_android.so --c …/librover_android.so
"""
import argparse
import json
import os
import re
import socket
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

ICI = Path(__file__).resolve().parent

# Champs dont la valeur dépend de l'instant ou du nombre de tours d'une boucle d'attente.
MASQUES = {
    'time_ms', 'started_ms', 'connected_since_ms', 'last_data_ms', 'last_sentence_ms', 'last_frame_ms',
    'last_gga_ms', 'next_retry_ms', 'updated_ms', 'last_send_ms', 'uptime_s', 'age_s', 'last_frame_age_s',
    'gga_sent', 'bytes_in', 'frames_in', 'frames_forwarded', 'rtcm_frames_written', 'rtcm_bytes_written',
    'nmea_sentences', 'skipped_bytes', 'rtcm_frames', 'types', 'sentences', 'frames_dropped',
}


def crc24q(b):
    crc = 0
    for x in b:
        crc ^= x << 16
        for _ in range(8):
            crc <<= 1
            if crc & 0x1000000:
                crc ^= 0x1864CFB
    return crc & 0xFFFFFF


def trame(pl):
    f = bytes([0xD3, len(pl) >> 8, len(pl) & 0xFF]) + pl
    c = crc24q(f)
    return f + bytes([c >> 16, (c >> 8) & 0xFF, c & 0xFF])


SALVE = trame(bytes([0x3E, 0xD0, 0x01, 0x02])) + trame(bytes([0x43, 0x50, 0x05, 0x06, 0x07, 0x08]))


class FauxCaster:
    """NTRIP v1 : « ICY 200 OK » puis une salve à chaque ligne GGA reçue (`par_gga`), ou un flot
    continu (`flot`) ; 401 si `refus`."""

    def __init__(self, mode='par_gga', salve=SALVE):
        self.s = socket.socket()
        self.s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.s.bind(('127.0.0.1', 0))
        self.s.listen(16)
        self.port = self.s.getsockname()[1]
        self.mode, self.salve = mode, salve
        self.requetes = []
        self.fin = False
        threading.Thread(target=self.boucle, daemon=True).start()

    def boucle(self):
        while not self.fin:
            try:
                c, _ = self.s.accept()
            except OSError:
                return
            threading.Thread(target=self.client, args=(c,), daemon=True).start()

    def client(self, c):
        try:
            d = b''
            while b'\r\n\r\n' not in d:
                k = c.recv(4096)
                if not k:
                    return
                d += k
            tete, d = d.split(b'\r\n\r\n', 1)
            self.requetes.append(tete.split(b'\r\n')[0].decode('latin-1'))
            if self.mode == 'refus':
                c.sendall(b'HTTP/1.0 401 Unauthorized\r\n\r\n')
                return
            c.sendall(b'ICY 200 OK\r\n\r\n')
            if self.mode == 'flot':
                while not self.fin:
                    c.sendall(self.salve)
                    time.sleep(0.002)
                return
            while not self.fin:
                while b'\n' in d:
                    ligne, d = d.split(b'\n', 1)
                    if b'GGA' in ligne:
                        c.sendall(self.salve)
                k = c.recv(4096)
                if not k:
                    return
                d += k
        except OSError:
            pass
        finally:
            c.close()

    def fermer(self):
        self.fin = True
        self.s.close()


def cfg_ntrip(port, **extra):
    n = {'host': '127.0.0.1', 'port': port, 'mountpoint': 'NEAR', 'version': 1, 'gga_interval_s': 1,
         'wait_position_s': 5}
    n.update(extra)
    return json.dumps({'ntrip': n, 'nmea': [], 'api': {'enabled': False}})


CONFIGS_REFUSEES = [
    'pas du json', '', ' ', '[1]', '"x"', 'null', '{', '{"a":1}x', '{}  ', '{"version":1.5}',
    '{"version":-1}', '{"version":18446744073709551615}', '{"version":4294967296}', '{"version":null}',
    '{"inconnu":1}', '{"receiver":null}', '{"receiver":{}}', '{"receiver":{"kind":"x"}}',
    '{"receiver":{"kind":null}}', '{"receiver":{"kind":"tcp"}}', '{"receiver":{"kind":"tcp","address":null}}',
    '{"receiver":{"kind":"tcp","address":"a:1","x":1}}', '{"receiver":["tcp"]}', '{"receiver":["tcp","a:1","b"]}',
    '{"receiver":[]}', '{"receiver":{"kind":"serial","device":"/dev/x","baud":"9600"}}',
    '{"receiver":{"kind":"mavlink","system_id":256}}', '{"receiver":{"kind":"mavlink","device":null,"address":null}}',
    '{"receiver":7}', '{"ntrip":{}}', '{"ntrip":{"host":"h"}}', '{"ntrip":{"host":"","port":2101,"mountpoint":"X"}}',
    '{"ntrip":{"host":"h","port":null,"mountpoint":"X"}}', '{"ntrip":{"host":"h","port":65536,"mountpoint":"X"}}',
    '{"ntrip":{"host":"h","port":2101.0,"mountpoint":"X"}}', '{"ntrip":{"host":"h","mountpoint":"X","version":3}}',
    '{"ntrip":{"host":"h","mountpoint":"X","user":7}}', '{"ntrip":["h"]}', '{"ntrip":"h"}',
    '{"ntrip":{"host":"h","mountpoint":"X","password_file":"absent.txt"}}',
    '{"nmea":null}', '{"nmea":{}}', '{"nmea":[null]}', '{"nmea":[{"kind":"tcp_server","listen":"pas une adresse"}]}',
    '{"nmea":[{"kind":"udp","target":"x"}]}', '{"nmea":[{"kind":"tcp_client"}]}', '{"nmea":[{"kind":"gpsd","max_clients":-1}]}',
    '{"nmea":[{"kind":"tcp_server","listen":"127.0.0.1:1"}]}', '{"api":null}', '{"api":{"enabled":false,"listen":7}}',
    '{"api":{"enabled":true,"listen":"0.0.0.0:99999"}}', '{"api":{"allowed_origins":null}}', '{"api":{"allowed_origins":[1]}}',
    '{"hub":{"url":"x"}}', '{"hub":{"url":"ftp://h","token_file":"t"}}', '{"hub":{"url":"https://h","token_file":"t","ca_file":null}}',
    '{"ntrip_server":{"host":"h","mountpoint":"M"}}', '{"ntrip_local":{"listen":"x"}}', '{"ntrip_local":null,"ntrip_server":null,"hub":null}',
    '{"ntrip":null,"hub":null,"api":{"enabled":false},"nmea":[]}',
    '{"receiver":{"kind":"tcp","address":"a:1"},"api":{"enabled":false},"nmea":[],"version":1}',
    '{"receiver":{"kind":"mavlink","address":"127.0.0.1:1"},"api":{"enabled":false},"nmea":[]}',
    '{"ntrip":{"host":"h\\u00e9\\ud83d\\ude00","mountpoint":"M\\u0000","port":1},"api":{"enabled":false},"nmea":[]}',
    '{"a":1,"a":2}', '{"version":1,"version":"x"}',
]


def scenario_configs():
    lignes = []
    for c in CONFIGS_REFUSEES:
        lignes += [f'start . {c}', 'status', 'stop']
    return lignes


def scenario_jni():
    return [
        'h0', 'status', 'position', 'attach', 'detach', 'feed 0102', 'drain 10', 'stop', 'lasterror',
        'startnull', 'startnulldir {}', 'relevenull', 'feednull',
        'releve {"op":"projeter","lat":46.5,"lon":3.0}', 'releve {}', 'releve pas du json', 'releve {"op":"\\ud800"}',
        'releve {"op":"\\ud83d\\ude00\\0"}', 'releve {"op":"x\\u0000y"}', 'releve {"op":"inverse","e":700000,"n":6600000}',
        'start \\ud800 {"api":{"enabled":false},"nmea":[]}', 'stop',
        'start . {"api":{"enabled":false},"nmea":[],"ntrip":{"host":"127.0.0.1","port":1,"mountpoint":"\\ud83d\\ude00\\u00e9","version":1}}',
        'sleep 300', 'status', 'position', 'drain -5', 'drain 0', 'drain 9000', 'feed 0102', 'attach', 'sleep 200',
        'feed 0102 -3', 'feed 0102 99', 'feednull', 'sleep 200', 'status', 'detach', 'detach', 'status', 'stop', 'lasterror',
    ]


def scenario_liaison(port):
    return [
        f'start . {cfg_ntrip(port)}', 'sleep 200', 'status', 'drain 50', 'feedgga', 'attach', 'sleep 300', 'status',
        f'collect {len(SALVE) * 3} 60 200', 'sleep 300', 'status', 'position',
        'detach', 'feedgga', 'drain 100', 'sleep 300', 'status',
        'attach', f'collect {len(SALVE) * 2} 60 200', 'sleep 300', 'status', 'stop', 'status',
    ]


def scenario_reprises(port):
    return [
        f'start . {cfg_ntrip(port)}', 'attach', 'attach', 'attach', 'sleep 4500', 'status',
        'loop 3 attach', 'sleep 6500', 'status', f'collect {len(SALVE)} 60 200', 'stop',
    ]


def scenario_file_pleine(port):
    return [
        f'start . {cfg_ntrip(port)}', 'attach', 'feedgga', 'sleep 3000', 'status', 'drain 500', 'sleep 300', 'drain 0',
        'stop',
    ]


def scenario_silence(port):
    return [
        f'start . {cfg_ntrip(port)}', 'attach', 'feedgga', f'collect {len(SALVE)} 60 200', 'sleep 31500', 'status',
        'feedgga', 'drain 1000', 'sleep 200', 'status', 'detach', 'attach', 'feedgga', 'sleep 2500', 'status', 'stop',
    ]


def scenario_refus(port):
    return [f'start . {cfg_ntrip(port)}', 'attach', 'feedgga', 'sleep 1500', 'status', 'stop']


def scenario_nmea():
    return [
        'start . {"api":{"enabled":false},"nmea":[{"kind":"tcp_server","listen":"127.0.0.1:0"},{"kind":"udp","target":"127.0.0.1:9"}]}',
        'attach', 'feedgga 3', 'feed 24474e4753412c312c332c2c2c2c2c2c2c2c2c2c2c2c312e302c302e352c302e352a33380d0a',
        'feed d3000a', 'sleep 300', 'status', 'position', 'stop',
    ]


def valeur_alea(r):
    return r.choice([None, True, False, 0, 1, -1, 2101, 65536, 2 ** 64 - 1, 2 ** 63, -2 ** 63, 1.5, 2101.0, 1e300,
                     '', 'x', '127.0.0.1:0', 'é😀', [], [1], {}, {'a': 1}])


def section_alea(r, champs, base):
    """Une section : la base valide, des champs remplacés, retirés ou ajoutés au hasard."""
    d = dict(base)
    for k in champs:
        x = r.random()
        if x < 0.15:
            d[k] = valeur_alea(r)
        elif x < 0.22:
            d.pop(k, None)
    if r.random() < 0.08:
        d[r.choice(['inconnu', 'Host', 'kind'])] = valeur_alea(r)
    if r.random() < 0.05:
        return [d.get(k) for k in champs][:r.randrange(len(champs) + 1)]
    if r.random() < 0.03:
        return valeur_alea(r)
    return d


RECEPTEURS = [
    {'kind': 'tcp', 'address': '127.0.0.1:1'}, {'kind': 'serial', 'device': '/dev/null', 'baud': 9600},
    {'kind': 'mavlink', 'address': '127.0.0.1:1', 'system_id': 255, 'second_gps': True},
]
SORTIES = [
    {'kind': 'tcp_server', 'listen': '127.0.0.1:0', 'max_clients': 2}, {'kind': 'gpsd', 'listen': '127.0.0.1:0'},
    {'kind': 'tcp_client', 'address': '127.0.0.1:1'}, {'kind': 'udp', 'target': '127.0.0.1:9', 'bind': '127.0.0.1:0'},
]


def config_alea(r):
    c = {'api': {'enabled': False}, 'nmea': []}
    if r.random() < 0.5:
        c['ntrip'] = section_alea(r, ['host', 'port', 'mountpoint', 'version', 'user', 'password_file', 'password_env',
                                      'send_gga', 'gga_interval_s', 'wait_position_s', 'tls'],
                                  {'host': '127.0.0.1', 'port': 1, 'mountpoint': 'M', 'version': r.choice([1, 2]),
                                   'user': 'u', 'send_gga': True, 'gga_interval_s': 5, 'tls': False})
    if r.random() < 0.4:
        rx = dict(r.choice(RECEPTEURS))
        c['receiver'] = section_alea(r, list(rx), rx)
    if r.random() < 0.4:
        c['nmea'] = [section_alea(r, list(o), o) for o in r.sample(SORTIES, r.randrange(1, 4))]
    if r.random() < 0.3:
        c['api'] = section_alea(r, ['enabled', 'listen', 'allowed_origins'],
                                {'enabled': r.random() < 0.5, 'listen': '127.0.0.1:0', 'allowed_origins': ['http://x']})
    if r.random() < 0.2:
        c['hub'] = section_alea(r, ['url', 'token_file', 'ca_file', 'events'],
                                {'url': 'https://127.0.0.1:1', 'token_file': 'absent', 'events': False})
    if r.random() < 0.2:
        c['ntrip_server'] = section_alea(r, ['host', 'port', 'mountpoint', 'password_env', 'raw'],
                                         {'host': '127.0.0.1', 'port': 1, 'mountpoint': 'S', 'password_env': 'ABSENT_MDP'})
    if r.random() < 0.2:
        c['ntrip_local'] = section_alea(r, ['listen', 'mountpoint', 'max_clients'],
                                        {'listen': '127.0.0.1:0', 'mountpoint': 'L', 'max_clients': 2})
    if r.random() < 0.15:
        c['version'] = valeur_alea(r)
    for k in list(c):
        if r.random() < 0.04:
            c[k] = None
    return json.dumps(c, ensure_ascii=False)


ALEA = {'n': 600, 'graine': 2026}


def scenario_configs_alea():
    n, graine = ALEA['n'], ALEA['graine']
    import random
    r = random.Random(graine)
    lignes = []
    for _ in range(n):
        lignes += [f'start . {config_alea(r)}', 'stop']
    return lignes


def desechapper(s):
    return re.sub(r'\\u([0-9a-f]{4})', lambda m: chr(int(m.group(1), 16)), s)


def masquer(v):
    if isinstance(v, dict):
        return {k: ('<masqué>' if k in MASQUES and v[k] is not None else masquer(x)) for k, x in v.items()}
    if isinstance(v, list):
        return [masquer(x) for x in v]
    return v


def normaliser(ligne):
    """Résultat : une chaîne JSON (état, position, relevé) est relue puis masquée ; les adresses
    des sorties NMEA (port tiré par le système) sont ramenées à « 127.0.0.1:<port> »."""
    if not ligne.startswith('  = "{'):
        return ligne
    brut = desechapper(ligne[5:-1])
    try:
        v = json.loads(brut)
    except ValueError:
        return ligne
    v = masquer(v)
    for o in v.get('nmea_outputs', []) if isinstance(v, dict) else []:
        if isinstance(o.get('address'), str):
            o['address'] = re.sub(r':\d+$', ':<port>', o['address'])
    plat = v.get('platform') if isinstance(v, dict) else None
    if isinstance(plat, dict) and isinstance(plat.get('corrections_dropped_bytes'), int):
        plat['corrections_dropped_bytes'] = 'positif' if plat['corrections_dropped_bytes'] > 0 else 0
    return '  = ' + json.dumps(v, sort_keys=True, ensure_ascii=False)


def chemins(v, p=''):
    if isinstance(v, dict):
        for k, x in v.items():
            yield from chemins(x, f'{p}.{k}')
    elif isinstance(v, list):
        for i, x in enumerate(v):
            yield from chemins(x, f'{p}[{i}]')
    else:
        yield p, v


def difference(x, y):
    """Écart d'une ligne : les champs différents d'un JSON, sinon les deux lignes."""
    try:
        a, b = dict(chemins(json.loads(x[4:]))), dict(chemins(json.loads(y[4:])))
        d = [f'{k} : rust {a.get(k, "<absent>")!r} / c {b.get(k, "<absent>")!r}' for k in sorted(set(a) | set(b))
             if a.get(k, '<absent>') != b.get(k, '<absent>')]
        return '; '.join(d)[:1500]
    except ValueError:
        return f'rust {x[:700]} / c {y[:700]}'


PRECHARGE = {'c': None}


def jouer(classes, lib, lignes, d, cote='rust'):
    f = d / 'scenario.txt'
    f.write_text('\n'.join(lignes) + '\n', encoding='utf-8')
    # bibliothèque C avec assainisseurs : libasan préchargée dans la JVM ; la JVM se sert de
    # SIGSEGV elle-même (handle_segv=0) ; les fuites de la JVM ne sont pas les nôtres
    env = {'PATH': '/usr/bin:/bin', 'LANG': 'C.UTF-8', 'HOME': str(d),
           'ASAN_OPTIONS': 'detect_leaks=0:handle_segv=0:allow_user_segv_handler=1:halt_on_error=1',
           'UBSAN_OPTIONS': 'print_stacktrace=1:halt_on_error=1'}
    if cote == 'c' and PRECHARGE['c']:
        env['LD_PRELOAD'] = PRECHARGE['c']
    p = subprocess.run(['java', '-Xcheck:jni', '-cp', str(classes), 'fr.rtkc.rover.Harness', lib, str(f)],
                       capture_output=True, timeout=600, env=env, cwd=d)
    sortie = p.stdout.decode('utf-8', 'replace').splitlines()
    err = [l for l in p.stderr.decode('utf-8', 'replace').splitlines() if 'JAVA_TOOL_OPTIONS' not in l]
    return p.returncode, sortie, err


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--rust', required=True)
    ap.add_argument('--c', required=True)
    ap.add_argument('-v', '--verbeux', action='store_true')
    ap.add_argument('--alea', type=int, default=600, help='configurations tirées au hasard')
    ap.add_argument('--graine', type=int, default=2026)
    ap.add_argument('--precharge', help='LD_PRELOAD du côté C (libasan pour une bibliothèque assainie)')
    ap.add_argument('scenarios', nargs='*')
    a = ap.parse_args()
    ALEA.update(n=a.alea, graine=a.graine)
    PRECHARGE['c'] = a.precharge
    sys.stdout.reconfigure(line_buffering=True)
    rust, c = str(Path(a.rust).resolve()), str(Path(a.c).resolve())
    total = nres = 0
    with tempfile.TemporaryDirectory(prefix='rover-android-') as td:
        td = Path(td)
        classes = td / 'classes'
        subprocess.run(['javac', '-d', str(classes)] + [str(p) for p in (ICI / 'fr/rtkc/rover').glob('*.java')],
                       check=True, capture_output=True, timeout=300)
        noms = {
            'configs': lambda: (scenario_configs(), None),
            'configs_alea': lambda: (scenario_configs_alea(), None),
            'jni': lambda: (scenario_jni(), None),
            'nmea': lambda: (scenario_nmea(), None),
            'liaison': lambda: (None, 'par_gga'),
            'reprises': lambda: (None, 'par_gga'),
            'file_pleine': lambda: (None, 'flot'),
            'silence': lambda: (None, 'par_gga'),
            'refus': lambda: (None, 'refus'),
        }
        for nom in a.scenarios or list(noms):
            res = {}
            for cote, lib in (('rust', rust), ('c', c)):
                d = td / f'{nom}-{cote}'
                d.mkdir()
                lignes, mode = noms[nom]()
                fc = None
                if mode:
                    fc = FauxCaster(mode)
                    lignes = globals()[f'scenario_{nom}'](fc.port)
                code, sortie, err = jouer(classes, lib, lignes, d, cote)
                if fc:
                    fc.fermer()
                    # le port du faux caster (un par côté) : « {caster} » partout
                    sortie = [l.replace(str(fc.port), '{caster}') for l in sortie]
                res[cote] = (code, [normaliser(l) for l in sortie], err, fc.requetes if fc else [])
            (ca, sa, ea, ra), (cc, sc, ec, rc) = res['rust'], res['c']
            ecarts = []
            if ca != cc:
                ecarts.append(f'code de la JVM : rust {ca} / c {cc}')
            for i in range(max(len(sa), len(sc))):
                x = sa[i] if i < len(sa) else '<absent>'
                y = sc[i] if i < len(sc) else '<absent>'
                if x != y:
                    ecarts.append(f'ligne {i + 1} : {difference(x, y)}')
            if ra != rc:
                ecarts.append(f'requêtes au caster : rust {ra} / c {rc}')
            if ea != ec:
                ecarts.append(f'stderr : rust {ea[:5]} / c {ec[:5]}')
            n = sum(1 for l in sa if l.startswith('  = '))
            nres += n
            print(f'== {nom} : {n} résultats : {"identiques" if not ecarts else str(len(ecarts)) + " ÉCART(S)"}')
            if a.verbeux:
                print('\n'.join(sa))
            for e in ecarts[:20]:
                print('  ÉCART ' + e)
            total += len(ecarts)
    print(f'TOTAL : {nres} résultats comparés, {total} écart(s)')
    return 1 if total else 0


if __name__ == '__main__':
    sys.exit(main())
