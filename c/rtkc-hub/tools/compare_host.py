#!/usr/bin/env python3
"""Agent serveur du hub C (`mh-host`, src/host_main.c) comparé en service au binaire Rust
`hub-host` (crates/hub/src/bin/hub_host.rs).

Chaque agent tourne pour de vrai, chacun avec ses faux fichiers de l'hôte (HOST_PROC, HOST_SYS,
HOST_ROOT, HOST_STATE_DIR : arbres posés à l'identique sur le disque de la machine d'essai), sa
fausse socket Docker (serveur local qui rend des réponses écrites ici) et son faux back-office
(HTTP sur 127.0.0.1) : rien n'est lu de la vraie machine sauf statvfs des faux dossiers (et, dans
le scénario « racine native », la racine « / » de la machine d'essai, en lecture), rien n'est
exécuté sur l'hôte. Les demandes d'action (mise à jour, nettoyage, redémarrage) ne sont que
rendues par le faux back-office : l'agent les écrit dans `request`, on compare le fichier.

Comparé, relevé par relevé : le JSON envoyé (débits réseau seulement présents ou non : ils
dépendent de l'horloge ; places libres sur disque à 64 Mio près), les en-têtes utiles, les
requêtes faites à Docker et leur ordre, le fichier `request`, le journal (messages sans
l'horodatage), et pour les erreurs de démarrage le code de sortie et stderr.

    python3 -I tools/compare_host.py --rust …/hub-host --c build/mh-host-san [--tmp DIR]
"""
import argparse
import copy
import hashlib
import http.server
import json
import os
import re
import shutil
import socket
import socketserver
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

ECARTS = []
NB = {'cas': 0}


def diff(a, b, chemin=''):
    if isinstance(a, dict) and isinstance(b, dict):
        out = []
        for k in sorted(set(a) | set(b)):
            out += diff(a.get(k, '<absent>'), b.get(k, '<absent>'), f'{chemin}.{k}')
        return out
    if isinstance(a, list) and isinstance(b, list) and len(a) == len(b):
        out = []
        for i, (x, y) in enumerate(zip(a, b)):
            out += diff(x, y, f'{chemin}[{i}]')
        return out
    return [] if a == b else [f'{chemin}: rust {a!r:.300} / c {b!r:.300}']


def egal(nom, r, c):
    NB['cas'] += 1
    if r != c:
        ECARTS.append(nom)
        if len(ECARTS) <= 60:
            print(f'ÉCART {nom}', file=sys.stderr)
            for l in diff(r, c)[:6]:
                print(f'    {l}', file=sys.stderr)


# ------------------------------------------------------------------ faux Docker


class FauxDocker(threading.Thread):
    def __init__(self, path, reponses):
        super().__init__(daemon=True)
        self.path, self.reponses, self.vues = path, reponses, []
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.s.bind(str(path))
        self.s.listen(16)
        self.fin = False

    def run(self):
        while not self.fin:
            try:
                c, _ = self.s.accept()
            except OSError:
                return
            try:
                req = b''
                c.settimeout(5)
                while b'\r\n\r\n' not in req:
                    k = c.recv(4096)
                    if not k:
                        break
                    req += k
                ligne = req.split(b'\r\n', 1)[0].decode('latin-1')
                chemin = ligne.split(' ')[1] if ' ' in ligne else ''
                self.vues.append((ligne, req.decode('latin-1')))
                rep = self.reponses(chemin)
                if rep is not None:
                    c.sendall(rep)
            except OSError:
                pass
            finally:
                c.close()

    def arreter(self):
        self.fin = True
        try:
            self.s.close()
        except OSError:
            pass


def http_json(v, chunked=False, statut='200 OK', brut=None):
    corps = brut if brut is not None else json.dumps(v).encode()
    if chunked:
        morceaux = [corps[i:i + 7] for i in range(0, len(corps), 7)]
        b = b''.join(b'%x\r\n%s\r\n' % (len(m), m) for m in morceaux) + b'0\r\n\r\n'
        return f'HTTP/1.1 {statut}\r\nTransfer-Encoding: chunked\r\n\r\n'.encode() + b
    return f'HTTP/1.1 {statut}\r\nContent-Length: {len(corps)}\r\n\r\n'.encode() + corps


# ------------------------------------------------------------------ faux back-office


def certificat_essai(d):
    """Certificat auto-signé pour 127.0.0.1 : aucun des deux agents ne doit lui faire confiance."""
    import datetime
    import ipaddress
    from cryptography import x509
    from cryptography.hazmat.primitives import hashes, serialization
    from cryptography.hazmat.primitives.asymmetric import ec
    from cryptography.x509.oid import NameOID
    k = ec.generate_private_key(ec.SECP256R1())
    n = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, 'essai')])
    now = datetime.datetime.now(datetime.timezone.utc)
    c = (x509.CertificateBuilder().subject_name(n).issuer_name(n).public_key(k.public_key())
         .serial_number(1).not_valid_before(now - datetime.timedelta(hours=1)).not_valid_after(now + datetime.timedelta(days=1))
         .add_extension(x509.SubjectAlternativeName([x509.IPAddress(ipaddress.ip_address('127.0.0.1'))]), False)
         .sign(k, hashes.SHA256()))
    (d / 'c.pem').write_bytes(c.public_bytes(serialization.Encoding.PEM))
    (d / 'k.pem').write_bytes(k.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                                              serialization.NoEncryption()))
    return d / 'c.pem', d / 'k.pem'


class FauxHub(threading.Thread):
    def __init__(self, reponses, apres, tls=None):
        super().__init__(daemon=True)
        self.recus, self.reponses, self.apres = [], reponses, apres
        hub = self

        class H(http.server.BaseHTTPRequestHandler):
            protocol_version = 'HTTP/1.1'

            def log_message(self, *a):
                pass

            def do_POST(self):
                n = int(self.headers.get('content-length', '0'))
                corps = self.rfile.read(n)
                i = len(hub.recus)
                hub.recus.append({'path': self.path, 'token': self.headers.get('x-host-token'),
                                  'ct': self.headers.get('content-type'), 'corps': corps})
                hub.apres(i)
                st, b = hub.reponses(i)
                b = b if isinstance(b, bytes) else json.dumps(b).encode()
                self.send_response(st)
                self.send_header('Content-Type', 'application/json')
                self.send_header('Content-Length', str(len(b)))
                self.send_header('Connection', 'close')
                self.end_headers()
                self.wfile.write(b)
                self.close_connection = True

        class S(socketserver.ThreadingMixIn, http.server.HTTPServer):
            daemon_threads = True
            allow_reuse_address = True

            def handle_error(self, request, client_address):
                pass  # poignées de main TLS refusées par les agents (attendu)

        self.srv = S(('127.0.0.1', 0), H)
        if tls:
            import ssl
            ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            ctx.load_cert_chain(*tls)
            self.srv.socket = ctx.wrap_socket(self.srv.socket, server_side=True, do_handshake_on_connect=False)
        self.port = self.srv.server_address[1]

    def run(self):
        self.srv.serve_forever(poll_interval=0.1)

    def arreter(self):
        self.srv.shutdown()
        self.srv.server_close()


# ------------------------------------------------------------------ arbres de l'hôte


def ecrire(base, rel, contenu, mode=None):
    p = base / rel
    p.parent.mkdir(parents=True, exist_ok=True)
    if isinstance(contenu, bytes):
        p.write_bytes(contenu)
    else:
        p.write_text(contenu)
    if mode is not None:
        p.chmod(mode)
    return p


STAT = 'cpu  {u} 0 {s} {i} {w} 0 0 0 0 0\ncpu0 1 2 3 4\nintr 1\n'


def arbre_complet(d, racine_dev='/dev/sda1'):
    proc, sys_, root, state = d / 'proc', d / 'sys', d / 'root', d / 'state'
    for x in (proc, sys_, root, state):
        x.mkdir(parents=True, exist_ok=True)
    ecrire(proc, 'stat', STAT.format(u=100, s=50, i=800, w=50))
    ecrire(proc, 'loadavg', '0.52 0.40 0.30 1/200 1234\n')
    ecrire(proc, 'meminfo', 'MemTotal:        8000000 kB\nMemFree: 1 kB\nMemAvailable:    6000000 kB\n'
                            'SwapTotal:       1000000 kB\nSwapFree:         750000 kB\nHugePages_Total: 0\n')
    ecrire(proc, 'uptime', '12345.67 4567.89\n')
    (root / 'ssd').mkdir()
    (root / 'boot').mkdir()
    ecrire(proc, 'mounts', f'{racine_dev} /host ext4 rw 0 0\n/dev/sda1 /host/etc ext4 rw 0 0\n'
                           '/dev/nvme0n1p1 /ssd ext4 rw 0 0\n/dev/mmcblk0p1 /boot vfat rw 0 0\n'
                           'tmpfs /run tmpfs rw 0 0\n/dev/sdb1 /media/x\\040y ntfs rw 0 0\n'
                           '/dev/nvme0n1p1 /ssd ext4 rw 0 0\nproc /proc proc rw 0 0\n')
    ecrire(proc, 'net/dev', 'Inter-|   Receive\n face |bytes\n'
                            '    lo: 10 1 0 0 0 0 0 0 10 1 0 0 0 0 0 0\n'
                            '  eth0: 1000 10 1 2 0 0 0 0 2000 20 3 0 0 0 0 0\n'
                            'veth12: 5 5 5 5 5 5 5 5 5 5 5 5 5 5 5 5\n'
                            ' wlan0: 300 3 0 0 0 0 0 0 400 4 0 0 0 0 0 0\n'
                            'br-x: 1 1 1 1 1 1 1 1 1 1 1 1 1 1 1 1\n court: 1 2 3\n')
    ecrire(sys_, 'class/net/eth0/operstate', 'up\n')
    ecrire(sys_, 'class/thermal/thermal_zone0/temp', '45123\n')
    ecrire(sys_, 'class/thermal/thermal_zone1/temp', '51999\n')
    ecrire(sys_, 'class/thermal/cooling_device0/temp', '99000\n')
    ecrire(sys_, 'devices/system/cpu/online', '0-3\n')
    ecrire(proc, 'cpuinfo', 'processor\t: 0\nmodel\t: x\n\nprocessor\t: 1\n')
    ecrire(proc, 'sys/kernel/osrelease', '6.1.0-test\n')
    ecrire(proc, 'sys/kernel/hostname', 'hub-essai\n')
    ecrire(proc, 'device-tree/model', 'Raspberry Pi 5 Model B Rev 1.0\x00')
    ecrire(root, 'etc/os-release', 'NAME="Debian"\nPRETTY_NAME="Debian GNU/Linux 12 (bookworm)"\n')
    ecrire(root, 'proc/sys/kernel/random/boot_id', '7b1c0e9e-1111-2222-3333-444455556666\n')
    # stockage : SD, NVMe, disque tournant, loop ignoré
    for name, typ, rot, model, dev, parts in [
            ('mmcblk0', 'SD', '0', '', '179:0', [('mmcblk0p1', '179:1')]),
            ('nvme0n1', '', '0', 'Samsung', '259:0', [('nvme0n1p1', '259:1')]),
            ('sda', '', '1', 'WD', '8:0', [('sda1', '8:1')]),
            ('sdb', '', '0', 'Clé USB', '8:16', [('sdb1', '8:17')]),
            ('loop0', '', '0', '', '7:0', [])]:
        b = sys_ / 'block' / name
        ecrire(b, 'device/type', typ)
        ecrire(b, 'queue/rotational', rot + '\n')
        if model:
            ecrire(b, 'device/model', model)
        ecrire(b, 'dev', dev + '\n')
        ecrire(b, 'size', '2097152\n')
        ecrire(b, 'diskseq', '7\n')
        for pn, pd in parts:
            ecrire(b / pn, 'partition', '1')
            ecrire(b / pn, 'dev', pd)
    ecrire(proc, '1/mountinfo', '1 0 179:1 / / rw - ext4 /dev/mmcblk0p1 rw\n'
                                '2 1 259:1 / /ssd rw,noatime - ext4 /dev/nvme0n1p1 rw\n'
                                '3 1 8:1 / /media/a\\040b ro - ext4 /dev/sda1 ro\n'
                                '4 1 9:9 / /inconnu rw - ext4 /dev/x rw\n'
                                'court\n')
    (root / 'media' / 'a b').mkdir(parents=True)
    (root / 'ssd' / 'pg' / 'main').mkdir(parents=True)
    (root / 'var' / 'lib' / 'archive').mkdir(parents=True)
    os.symlink(root / 'ssd' / 'pg', root / 'pgdata')
    ecrire(state, 'updates.json', json.dumps({'throttled': False, 'upgradable': 3, 'x': 1.5}))
    ecrire(state, 'backup.json', json.dumps({'last_ok': '2026-11-27T03:00:00Z'}))
    return proc, sys_, root, state


ID1, ID2, ID3 = 'a' * 64, 'b1' * 32, 'C' * 64


def docker_complet(chemin):
    if chemin == '/version':
        return http_json({'Version': '27.3.1', 'ApiVersion': '1.47'})
    if chemin == '/containers/json?all=true':
        return http_json([
            {'Id': ID2, 'Names': ['//rtkc-backoffice-1'], 'State': 'running', 'Status': 'Up 2 hours',
             'Image': 'hub:1', 'Labels': {'com.docker.compose.service': 'backoffice'}},
            {'Id': ID1, 'Names': ['/rtkc-db-1'], 'State': 'running', 'Status': 'Up 3 hours (healthy)',
             'Image': 'postgres:19', 'Labels': {'com.docker.compose.service': 'db'}},
            {'Id': ID3, 'Names': ['/arret'], 'State': 'exited', 'Status': 'Exited (0)', 'Image': None},
            {'Id': 'court', 'Names': ['/court'], 'State': 'running'},
            {'Id': 'z' * 64, 'Names': ['/pas-hexa'], 'State': 'running'},
        ], chunked=True)
    if chemin.startswith(f'/containers/{ID1}/stats'):
        return http_json({'cpu_stats': {'cpu_usage': {'total_usage': 5_000_000_000}, 'system_cpu_usage': 900_000_000_000,
                                        'online_cpus': 4},
                          'precpu_stats': {'cpu_usage': {'total_usage': 4_000_000_000}, 'system_cpu_usage': 800_000_000_000},
                          'memory_stats': {'usage': 300_000_000, 'stats': {'inactive_file': 50_000_000},
                                           'limit': 9223372036854771712}})
    if chemin.startswith(f'/containers/{ID2}/stats'):
        return http_json({'cpu_stats': {'cpu_usage': {'total_usage': 1.5e9}, 'system_cpu_usage': 1e9},
                          'precpu_stats': {}, 'memory_stats': {'usage': 1000, 'stats': {'inactive_file': 5000}}})
    if chemin == f'/containers/{ID1}/json':
        return http_json({'Config': {'Env': ['POSTGRES_PASSWORD=secret', 'PGDATA=/var/lib/postgresql/data/main']},
                          'Mounts': [{'Type': 'volume', 'Source': '/pgdata', 'Destination': '/var/lib/postgresql/data'}],
                          'HostConfig': {'NanoCpus': 2_000_000_000, 'CpusetCpus': '0-1'}, 'RestartCount': 2,
                          'State': {'StartedAt': '2026-11-28T10:00:00Z', 'Health': {'Status': 'healthy'}}})
    if chemin == f'/containers/{ID2}/json':
        return http_json({'Config': {'Env': []},
                          'Mounts': [{'Type': 'bind', 'Source': '/var/lib/archive', 'Destination': '/var/lib/hub/archive'},
                                     {'Type': 'tmpfs', 'Destination': '/tmp'}],
                          'HostConfig': {'CpuQuota': 150000, 'CpuPeriod': 100000}, 'RestartCount': 0,
                          'State': {'StartedAt': '2026-11-28T11:00:00Z'}}, chunked=True)
    if chemin == f'/containers/{ID3}/json':
        return http_json(None, brut=b'{pas du json')
    return http_json({}, statut='404 Not Found')


# ------------------------------------------------------------------ un passage


def masque(rep):
    """Valeurs dépendant de l'horloge ou de la place libre réelle du disque d'essai."""
    r = copy.deepcopy(rep)
    for k in ('net_rx_bps', 'net_tx_bps'):
        if r.get(k) is not None:
            r[k] = 'nombre'
    for d in r.get('data', {}).get('disks', []):
        for k in ('free_bytes', 'used_pct'):
            if k in d:
                d[k] = 'disque'
    if r.get('disk_used_pct') is not None:
        r['disk_used_pct'] = 'disque'
    st = r.get('data', {}).get('storage', {})
    for d in st.get('disks', []) if isinstance(st, dict) else []:
        for v in d.get('volumes', []):
            for k in ('free_bytes', 'used_pct', 'alert'):
                if k in v:
                    v[k] = 'disque' if v[k] is not None else None
    up = r.get('data', {}).get('uptime_s')
    # Champs propres au hub C (décision du propriétaire du 16/12) : absents de l'oracle Rust.
    for d in st.get('disks', []) if isinstance(st, dict) else []:
        d.pop('transport', None)
    r.get('data', {}).pop('clock', None)
    r.get('data', {}).pop('hub_volumes', None)
    for c in r.get('data', {}).get('containers', []) or []:
        if isinstance(c, dict):
            c.pop('image_version', None)
    return r


def libres(rep):
    out = [d.get('free_bytes') for d in rep.get('data', {}).get('disks', [])]
    st = rep.get('data', {}).get('storage', {})
    for d in st.get('disks', []) if isinstance(st, dict) else []:
        out += [v.get('free_bytes') for v in d.get('volumes', [])]
    return out


def journal(texte):
    out = []
    for l in texte.splitlines():
        l = re.sub(r'\x1b\[[0-9;]*m', '', l)
        m = re.match(r'^\S+Z\s+(INFO|WARN|ERROR|DEBUG)\s+(.*)$', l)
        if m:
            out.append(f'{m.group(1)} {m.group(2)}')
        elif l.strip():
            out.append(l)
    return out


def passage(binaire, d, prep, docker, hub_rep, apres, tours, env_extra, hub_url=None, socket_docker=True, tls=False):
    d.mkdir(parents=True)
    paths = prep(d)
    sock = d / 'docker.sock'
    fd = FauxDocker(sock, docker) if socket_docker else None
    if fd:
        fd.start()
    hub = FauxHub(hub_rep, lambda i: apres(i, d), certificat_essai(d) if tls else None)
    hub.start()
    env = {'PATH': '/usr/bin:/bin', 'HUB_URL': hub_url(hub.port) if hub_url else f'http://127.0.0.1:{hub.port}',
           'HOST_AGENT_TOKEN': 'jeton-essai', 'HOST_PROC': str(d / 'proc'), 'HOST_SYS': str(d / 'sys'),
           'HOST_ROOT': str(d / 'root'), 'HOST_STATE_DIR': str(d / 'state'), 'DOCKER_SOCK': str(sock),
           'HOST_INTERVAL_S': '1', 'RUST_LOG': 'info', 'NO_COLOR': '1',
           'ASAN_OPTIONS': 'detect_leaks=0:abort_on_error=1'}
    env.update({k: v for k, v in env_extra.items() if v is not None})
    for k, v in env_extra.items():
        if v is None:
            env.pop(k, None)
    out = open(d / 'stderr.txt', 'wb')
    sortie = open(d / 'stdout.txt', 'wb')
    p = subprocess.Popen([str(binaire)], env=env, stdout=sortie, stderr=out)
    t0 = time.time()
    while len(hub.recus) < tours and time.time() - t0 < 30 + tours * 3 and p.poll() is None:
        time.sleep(0.05)
    if (hub_url or tls) and tours == 0:
        time.sleep(3)
    time.sleep(0.3)
    p.terminate()
    try:
        p.wait(timeout=10)
    except subprocess.TimeoutExpired:
        p.kill()
        p.wait()
    out.close()
    sortie.close()
    hub.arreter()
    if fd:
        fd.arreter()
    req = (d / 'state' / 'request')
    return {'recus': hub.recus[:tours], 'docker': [v[0] for v in fd.vues] if fd else [],
            'docker_brut': [v[1] for v in fd.vues] if fd else [],
            'request': req.read_text() if req.is_file() else None,
            # journal (tracing : sortie standard) puis erreurs de démarrage (stderr), chacun à sa place
            'journal': journal((d / 'stdout.txt').read_text(errors='replace')) + ['--- stderr ---'] +
            journal((d / 'stderr.txt').read_text(errors='replace')), 'code': p.returncode}


def env_cote(cote, env):
    """Renommage rtkc (docs/renommage-rtkc.md) : le C reçoit les variables RTKC_* sous leur
    nouveau nom RTKC_* (son nom principal) ; l'ancien nom, que lit encore le Rust, est essayé à
    part (tests/test_hubctl.c, avec son avertissement)."""
    if cote == 'rust':
        return env
    return {('RTKC_' + k[len('RTKC_'):] if k.startswith('RTKC_') else k): v for k, v in env.items()}


def comparer(nom, args, prep, docker=docker_complet, hub_rep=lambda i: (200, {}), apres=lambda i, d: None, tours=3,
             env=None, hub_url=None, socket_docker=True, journal_tours=None, tls=False):
    tours_attendus = tours
    racine = Path(tempfile.mkdtemp(prefix='hubc-host-', dir=args.tmp))
    try:
        res = {}
        ths = {}
        for cote, b in (('rust', args.rust), ('c', args.c)):
            ths[cote] = threading.Thread(target=lambda cote=cote, b=b: res.__setitem__(cote, passage(
                b, racine / cote, prep, docker, hub_rep, apres, tours, env_cote(cote, env or {}), hub_url, socket_docker, tls)))
            ths[cote].start()
        for t in ths.values():
            t.join()
        r, c = res['rust'], res['c']
        egal(f'{nom} : nombre de relevés', len(r['recus']), len(c['recus']))
        if args.dump:
            Path(args.dump).mkdir(parents=True, exist_ok=True)
            with open(Path(args.dump) / (re.sub(r'[^A-Za-z0-9]+', '_', nom) + '.json'), 'w') as f:
                json.dump([json.loads(x['corps']) for x in c['recus']], f, indent=1, ensure_ascii=False)
        for i, (a, b) in enumerate(zip(r['recus'], c['recus'])):
            ja, jb = json.loads(a['corps']), json.loads(b['corps'])
            ja = json.loads(json.dumps(ja).replace(str(racine / 'rust'), '{R}'))
            jb = json.loads(json.dumps(jb).replace(str(racine / 'c'), '{R}'))
            egal(f'{nom} : relevé {i}', masque(ja), masque(jb))
            for x, y in zip(libres(ja), libres(jb)):
                egal(f'{nom} : relevé {i} : place libre à 64 Mio près',
                     None if x is None else 'n', None if y is None else 'n')
                if x is not None and y is not None and abs(x - y) > 64 << 20:
                    egal(f'{nom} : relevé {i} : place libre', x, y)
            egal(f'{nom} : relevé {i} : en-têtes', (a['path'], a['token'], a['ct']), (b['path'], b['token'], b['ct']))
            egal(f'{nom} : relevé {i} : ordre des clés (serde)', list(ja), list(jb))
        # sans relevé reçu, l'agent tourne pendant un temps fixé : nombre de tours non fixé, seul
        # le début commun est comparé
        nd = min(len(r['docker']), len(c['docker'])) if not tours_attendus else None
        egal(f'{nom} : requêtes Docker', r['docker'][:nd], c['docker'][:nd])
        egal(f'{nom} : requêtes Docker (octets)', r['docker_brut'][:nd], c['docker_brut'][:nd])
        egal(f'{nom} : fichier request', r['request'], c['request'])
        port = lambda l: re.sub(r'127\.0\.0\.1:\d{4,5}', '127.0.0.1:{PORT}', l)
        ra = [port(l.replace(str(racine / 'rust'), '{R}')) for l in r['journal']]
        ca = [port(l.replace(str(racine / 'c'), '{R}')) for l in c['journal']]
        n = journal_tours if journal_tours is not None else min(len(ra), len(ca))
        egal(f'{nom} : journal', ra[:n], ca[:n])
        if not r['recus']:
            egal(f'{nom} : code de sortie', r['code'], c['code'])
        if args.verbeux:
            print(f'  {nom}: {len(c["recus"])} relevés, {len(c["docker"])} requêtes Docker, journal {ca[:4]}')
    finally:
        shutil.rmtree(racine, ignore_errors=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--rust', required=True)
    ap.add_argument('--c', required=True)
    ap.add_argument('--tmp', default=os.environ.get('TMPDIR', '/tmp'))
    ap.add_argument('-v', '--verbeux', action='store_true')
    ap.add_argument('--dump', help='relevés du C écrits ici (un fichier par scénario)')
    a = ap.parse_args()

    def apres_stat(i, d):
        # le processeur avance entre deux relevés ; le réseau aussi
        ecrire(d / 'proc', 'stat', STAT.format(u=100 + 37 * (i + 1), s=50 + 11 * (i + 1), i=800 + 101 * (i + 1),
                                               w=50 + 3 * (i + 1)))

    # 1. nominal, avec demandes d'action (écrites dans request, jamais faites)
    reps = {0: (200, {}), 1: (200, {'request': 'update'}), 2: (500, {'x': 1}), 3: (200, {'request': 'reboot'}),
            4: (404, b''), 5: (200, b'pas du json'), 6: (599, b'')}
    comparer('nominal', a, arbre_complet, hub_rep=lambda i: reps.get(i, (200, {})), apres=apres_stat, tours=7)

    # 2. demande impossible à écrire (request est un dossier)
    def prep_req_dossier(d):
        x = arbre_complet(d)
        (d / 'state' / 'request').mkdir()
        return x
    comparer('request impossible', a, prep_req_dossier, hub_rep=lambda i: (200, {'request': 'docker-prune'}), tours=2)

    # 3. hôte vide : aucun fichier, pas de socket Docker
    def vide(d):
        for x in ('proc', 'sys', 'root', 'state'):
            (d / x).mkdir(parents=True)
    comparer('hôte vide', a, vide, socket_docker=False, tours=2)

    # 4. contenus bizarres de /proc et /sys
    def bizarre(d):
        arbre_complet(d)
        ecrire(d / 'proc', 'stat', 'cpu 18446744073709551615 1 x 5   9 +3\n')
        ecrire(d / 'proc', 'loadavg', 'NaN 1 2\n')
        ecrire(d / 'proc', 'meminfo', 'MemTotal: 100 kB\nMemTotal: 200 kB\nMemAvailable: 300 kB\nSwapTotal: 10 kB\n'
                                      'SwapFree: 20 kB\n:5\nX:\nY: +7 kB\nZ: 1:2\n')
        ecrire(d / 'proc', 'uptime', '1e3\n')
        ecrire(d / 'sys', 'class/thermal/thermal_zone0/temp', 'inf\n')
        ecrire(d / 'sys', 'class/thermal/thermal_zone1/temp', '-50000\n')
        ecrire(d / 'sys', 'class/hwmon/hwmon0/temp1_input', '61500\n')
        ecrire(d / 'sys', 'class/hwmon/hwmon1/temp1_input', 'x\n')
        ecrire(d / 'sys', 'devices/system/cpu/online', '0-2,8,10-11\n')
        ecrire(d / 'proc', 'device-tree/model', b'\xff\xfe')
        ecrire(d / 'sys', 'firmware/devicetree/base/model', 'Modèle\x00\x00 \n')
        ecrire(d / 'root', 'etc/os-release', 'PRETTY_NAME=""Sans fin\n')
        ecrire(d / 'state', 'updates.json', '{"throttled": 1}')
        ecrire(d / 'state', 'action-result.json', json.dumps({'action': 'update', 'ok': True}))
    comparer('contenus bizarres', a, bizarre, apres=apres_stat, tours=3)

    for i, online in enumerate(['', '3-1', '0-65535', '0,0', '0-1,1', 'x', '-1', '+1', '0-4095', '0-4096', ' 5 ',
                                '1,2,3' * 3000, '0 ']):
        def prep_online(d, online=online):
            arbre_complet(d)
            ecrire(d / 'sys', 'devices/system/cpu/online', online)
        comparer(f'processeurs en ligne {i} {online[:20]!r}', a, prep_online, tours=1)

    # 5. Docker : réponses abîmées
    def docker_abime(chemin):
        if chemin == '/version':
            return b'HTTP/1.1 200 OK\r\nTransfer-Encoding: Chunked\r\n\r\nzz\r\n{}\r\n'
        if chemin == '/containers/json?all=true':
            return http_json([{'Id': ID1, 'Names': 'pas une liste', 'State': 'running', 'Labels': {'com.docker.compose.service': 'postgres'}},
                              {'Id': ID3, 'State': 'created'}, {'Id': ID2, 'Names': ['/b'], 'State': 'running'}, 5])
        if chemin.startswith(f'/containers/{ID1}/stats'):
            return b'HTTP/1.1 200 OK\r\n\r\n{"cpu_stats": {"online_cpus": 2}} '
        if chemin.startswith(f'/containers/{ID2}/stats'):
            return b'sans en-tete'
        if chemin == f'/containers/{ID1}/json':
            return http_json({'Config': {'Env': ['PGDATA=/a', 'PGDATA=/b']}, 'Mounts': []})
        if chemin == f'/containers/{ID2}/json':
            return None
        return http_json({'Config': {'Env': ['PGDATA=/pg/../x']}, 'HostConfig': {'NanoCpus': 0, 'CpuQuota': 1}})
    comparer('Docker abîmé', a, arbre_complet, docker=docker_abime, tours=2)

    # data_mount : variantes (montages, PGDATA)
    variantes = [
        {'Config': {'Env': ['PGDATA=/pg/current']}, 'Mounts': [{'Type': 'volume', 'Source': '/ssd/pg', 'Destination': '/pg'},
                                                               {'Type': 'bind', 'Source': '/ssd', 'Destination': '/pg/current'}]},
        {'Config': {'Env': ['PGDATA=/pg/./main']}, 'Mounts': [{'Type': 'volume', 'Source': '/ssd//pg/', 'Destination': '/pg'}]},
        {'Config': {'Env': ['PGDATA=/pg/main']}, 'Mounts': [{'Type': 'volume', 'Source': '/ssd/pg', 'Destination': '/pg'},
                                                            {'Type': 'volume', 'Source': '/ssd', 'Destination': '/pg'}]},
        {'Config': {'Env': ['PGDATA=/pg/main']}, 'Mounts': [{'Type': 'bind', 'Destination': '/pg'}]},
        {'Config': {'Env': ['PGDATA=/pg/main']}, 'Mounts': [{'Type': 'npipe'}, {'Type': 'bind', 'Source': '/ssd', 'Destination': '/'}]},
        {'Config': {'Env': ['PGDATA=relatif']}, 'Mounts': [{'Type': 'bind', 'Source': '/ssd', 'Destination': '/'}]},
        {'Config': {'Env': ['PGDATA=' + '/a' * 2100]}, 'Mounts': [{'Type': 'bind', 'Source': '/ssd', 'Destination': '/'}]},
        {'Config': {'Env': ['PGDATAX=/x', 5]}, 'Mounts': [{'Type': 'bind', 'Source': '/ssd/pg', 'Destination': '/var/lib/postgresql'}]},
        {'Config': {'Env': ['PGDATA=/pg']}, 'Mounts': [{'Type': 'bind', 'Source': '/../ssd', 'Destination': '/pg'}]},
    ]
    for i, info in enumerate(variantes):
        def docker_dm(chemin, info=info):
            if chemin == '/containers/json?all=true':
                return http_json([{'Id': ID1, 'Names': ['/db'], 'State': 'exited', 'Labels': {'com.docker.compose.service': 'db'}}])
            if chemin == f'/containers/{ID1}/json':
                return http_json(info)
            return http_json({'Version': 'x'})
        comparer(f'data_mount {i}', a, arbre_complet, docker=docker_dm, tours=1)

    # 6. SMART de l'hôte (storage-smart.json) : frais, vieux, permissions, lien, mauvais disque
    boot = hashlib.sha256(b'7b1c0e9e-1111-2222-3333-444455556666').hexdigest()
    for i, (snap, mode, lien) in enumerate([
            ({'schema': 1, 'boot_generation': boot, 'captured_unix_s': 'MAINTENANT',
              'disks': [{'device': '/dev/sda', 'diskseq': '7', 'dev_major_minor': '8:0', 'size_bytes': 1073741824, 'smart': 'passed'},
                        {'device': '/dev/nvme0n1', 'diskseq': '7', 'dev_major_minor': '259:0', 'size_bytes': 1073741824, 'smart': 'failed'},
                        {'device': '/dev/sdb', 'diskseq': '8', 'dev_major_minor': '8:16', 'size_bytes': 1073741824, 'smart': 'passed'}]}, 0o600, False),
            ({'schema': 1, 'boot_generation': boot, 'captured_unix_s': 'MAINTENANT',
              'disks': [{'device': '/dev/sda', 'diskseq': '7', 'dev_major_minor': '8:0', 'size_bytes': 1073741824, 'smart': 'passed'}]}, 0o666, False),
            ({'schema': 1, 'boot_generation': boot, 'captured_unix_s': 'MAINTENANT',
              'disks': [{'device': '/dev/sda', 'diskseq': '7', 'dev_major_minor': '8:0', 'size_bytes': 1073741824, 'smart': 'passed'}]}, 0o600, True),
            ({'schema': 1.0, 'boot_generation': boot, 'captured_unix_s': 'MAINTENANT', 'disks': []}, 0o600, False),
            ({'schema': 1, 'boot_generation': boot, 'captured_unix_s': 1000,
              'disks': [{'device': '/dev/sda', 'diskseq': '7', 'dev_major_minor': '8:0', 'size_bytes': 1073741824, 'smart': 'passed'}]}, 0o600, False),
            ({'schema': 1, 'boot_generation': boot, 'captured_unix_s': 'MAINTENANT',
              'disks': [{'device': '/dev/sda', 'diskseq': '7', 'dev_major_minor': '8:0', 'size_bytes': 1073741824.0, 'smart': 'passed'},
                        {'device': '/dev/nvme0n1', 'smart': 'bof'}]}, 0o640, False),
    ]):
        def prep_smart(d, snap=snap, mode=mode, lien=lien):
            arbre_complet(d)
            s = json.loads(json.dumps(snap).replace('"MAINTENANT"', str(int(time.time()))))
            p = ecrire(d / 'state', 'smart-vrai.json' if lien else 'storage-smart.json', json.dumps(s), mode)
            if lien:
                os.symlink(p, d / 'state' / 'storage-smart.json')
        comparer(f'SMART de l\'hôte {i}', a, prep_smart, tours=1)

    # 7. racine native (« / ») : smartctl lancé en lecture seule s'il existe (absent ici : « unavailable »)
    def natif(d):
        arbre_complet(d)
    comparer('racine native', a, natif, tours=1, env={'HOST_ROOT': '/'})

    # 8. back-office injoignable, URL refusée, URL avec « / » final, jeton absent, baux
    comparer('back-office injoignable', a, arbre_complet, tours=0, hub_url=lambda p: 'http://127.0.0.1:1', journal_tours=3)
    comparer('URL refusée', a, arbre_complet, tours=0, hub_url=lambda p: 'pas une url', journal_tours=3)
    comparer('HTTPS non reconnu', a, arbre_complet, tours=0, tls=True,
             hub_url=lambda p: f'https://127.0.0.1:{p}', journal_tours=3)
    comparer('URL avec / final', a, arbre_complet, tours=1, hub_url=lambda p: f'http://127.0.0.1:{p}/')
    comparer('jeton absent', a, arbre_complet, tours=0, env={'HOST_AGENT_TOKEN': '  '})
    # jeton qui n'est pas une valeur d'en-tête valable (reqwest/http : refusé à chaque envoi) ou qui l'est
    for nom_j, j in (('CR LF', 'a\r\nx-injecte: 1'), ('LF', 'a\nb'), ('NUL interne', 'a\x01b'), ('DEL', 'a\x7fb'),
                     ('tabulation', 'a\tb'), ('accent', 'jeton-é'), ('espace final', 'jeton ')):
        comparer(f'jeton {nom_j}', a, arbre_complet, tours=1 if nom_j in ('tabulation', 'accent', 'espace final') else 0,
                 env={'HOST_AGENT_TOKEN': j}, journal_tours=3)
    comparer('baux incomplets', a, arbre_complet, tours=0, env={'RTKC_STORAGE_DATASETS': 'x'})
    comparer('intervalle illisible', a, arbre_complet, tours=1, env={'HOST_INTERVAL_S': ' 2'}, journal_tours=1)

    print(f'compare_host : {NB["cas"]} comparaisons, {len(ECARTS)} écart(s)')
    sys.exit(1 if ECARTS else 0)


if __name__ == '__main__':
    main()
