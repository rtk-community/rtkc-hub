#!/usr/bin/env python3
"""Banc du rover (lot D), sur 127.0.0.1 seulement : l'exécutable Rust (rtkc-rover-ref, même
source qu'espace-rover/rover/src/main.rs) et l'exécutable C (rtkc-rover) face aux mêmes faux
serveurs, joués pas à pas par le banc (aucune course entre les deux).

1. `--check`, `--version`, arguments : sorties, codes de retour (cas de cas-check.txt et des
   fichiers engendrés).
2. Scénarios en marche : faux récepteur (NMEA, UBX, RTCM, bruit) qui enregistre ce qu'il reçoit,
   faux caster NTRIP (v1 ICY, v2 en blocs, sourcetable, 401, 409), faux caster pour la sortie
   serveur NTRIP, faux hub (lecture longue), clients NMEA TCP, gpsd, UDP, NTRIP local, API
   HTTP et WebSocket, pilote MAVLink simulé, récepteur série sur une paire pseudo-terminal
   (os.openpty), sortie client TCP, source NTRIP v2. Sont comparés : octets reçus par chaque faux
   serveur et par chaque client, réponses de l'API (horodatages, identifiants de requête et
   en-tête date normalisés), état final (/api/v1/status).

    banc.py REF C [PREFIXE_C...]
"""

import base64
import hashlib
import json
import os
import queue
import re
import shutil
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time

REF, CBIN = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2])
PREFIXE = sys.argv[3:]
TMP = tempfile.mkdtemp(prefix="rover-banc-")
ENV = {k: v for k, v in os.environ.items() if k not in ("RUST_BACKTRACE", "RUST_LIB_BACKTRACE", "RUST_LOG")}
ECARTS = []
COMPTES = {}


def compte(nom, n=1):
    COMPTES[nom] = COMPTES.get(nom, 0) + n


def port_libre():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


def checksum(body):
    c = 0
    for b in body.encode():
        c ^= b
    return f"${body}*{c:02X}\r\n"


def crc24q(data):
    crc = 0
    for b in data:
        crc ^= b << 16
        for _ in range(8):
            crc <<= 1
            if crc & 0x1000000:
                crc ^= 0x1864CFB
    return crc & 0xFFFFFF


def rtcm(payload):
    n = len(payload)
    f = bytes([0xD3, (n >> 8) & 3, n & 0xFF]) + payload
    c = crc24q(f)
    return f + bytes([c >> 16, (c >> 8) & 0xFF, c & 0xFF])


def msg1005(sid=42, x=4201000.0, y=172000.0, z=4780000.0):
    """Charge 1005 (DF003 station, ITRF 0, GPS/GLO/GAL, X/Y/Z en 0,1 mm)."""
    bits = []

    def put(v, n):
        for i in range(n - 1, -1, -1):
            bits.append((v >> i) & 1)

    def puts(v, n):
        put(v & ((1 << n) - 1), n)

    put(1005, 12)
    put(sid, 12)
    put(0, 6)
    put(1, 1)
    put(1, 1)
    put(1, 1)
    put(0, 1)
    puts(round(x * 10000), 38)
    put(0, 1)
    put(0, 1)
    puts(round(y * 10000), 38)
    put(0, 2)
    puts(round(z * 10000), 38)
    while len(bits) % 8:
        bits.append(0)
    return bytes(int("".join(map(str, bits[i : i + 8])), 2) for i in range(0, len(bits), 8))


def ubx(cls, mid, payload):
    f = bytes([cls, mid]) + struct.pack("<H", len(payload)) + payload
    a = b = 0
    for x in f:
        a = (a + x) & 0xFF
        b = (b + a) & 0xFF
    return b"\xb5\x62" + f + bytes([a, b])


def epoch(i, q=4):
    t = f"1235{i % 60:02d}.00"
    out = b""
    for body in [
        f"GNRMC,{t},A,4850.14800,N,00220.18400,E,0.012,,021126,,,R,V",
        f"GNGGA,{t},4850.14800,N,00220.18400,E,{q},12,0.58,67.012,M,46.123,M,1.0,0042",
        "GNGSA,A,3,02,05,12,15,18,20,24,25,29,,,,1.02,0.58,0.84,1",
        "GPGSV,1,1,03,02,45,123,44,05,30,045,40,12,60,270,47,1",
        f"GNGST,{t},0.011,0.012,0.009,45.0,0.010,0.011,0.020",
    ]:
        out += checksum(body).encode()
    out += b"$GNGGA,123500.00,4850.148,N*00\r\n"
    out += ubx(0x01, 0x07, bytes([0x24]) * 92)
    out += b"bruit \x01\x02"
    out += rtcm(bytes([0x43, 0x50, 0x01, 0x02, 0x03, i & 0xFF]))
    return out


# ---- Faux serveurs ------------------------------------------------------------------------------
class Serveur:
    """Écoute TCP ; chaque connexion est confiée à `gerer(conn, n)` dans un fil."""

    def __init__(self, gerer):
        self.l = socket.socket()
        self.l.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.l.bind(("127.0.0.1", 0))
        self.l.listen(16)
        self.port = self.l.getsockname()[1]
        self.gerer = gerer
        self.conns = []
        self.n = 0
        self.fini = False
        threading.Thread(target=self.boucle, daemon=True).start()

    def boucle(self):
        while not self.fini:
            try:
                c, _ = self.l.accept()
            except OSError:
                return
            self.conns.append(c)
            n = self.n
            self.n += 1
            threading.Thread(target=self.gerer, args=(c, n), daemon=True).start()

    def fermer(self):
        self.fini = True
        try:
            self.l.close()
        except OSError:
            pass
        for c in self.conns:
            try:
                c.close()
            except OSError:
                pass


def lire_tout(c, rec, fin=None):
    c.settimeout(0.2)
    while fin is None or time.time() < fin:
        try:
            b = c.recv(65536)
        except socket.timeout:
            continue
        except OSError:
            return
        if not b:
            return
        rec.extend(b)


def lire_entete(c, rec, delai=5.0):
    fin = time.time() + delai
    c.settimeout(0.1)
    while b"\r\n\r\n" not in rec and time.time() < fin:
        try:
            b = c.recv(4096)
        except socket.timeout:
            continue
        if not b:
            return
        rec.extend(b)


class Recepteur:
    """Faux récepteur : enregistre ce qu'il reçoit ; envoie ce que le banc lui confie."""

    def __init__(self):
        self.rec = bytearray()
        self.conn = None
        self.connexions = 0
        self.s = Serveur(self.gerer)

    def gerer(self, c, n):
        self.connexions += 1
        self.conn = c
        lire_tout(c, self.rec)

    def envoyer(self, b):
        for _ in range(100):
            if self.conn:
                break
            time.sleep(0.05)
        self.conn.sendall(b)


class Caster:
    """Faux caster : réponse au choix, puis morceaux confiés par le banc ; requête enregistrée."""

    def __init__(self, reponse):
        self.reponse = reponse
        self.req = bytearray()
        self.conn = None
        self.prete = threading.Event()
        self.s = Serveur(self.gerer)

    def gerer(self, c, n):
        if n > 0:
            # Reconnexions : réponse immédiate puis fermeture (comptées, non comparées).
            tmp = bytearray()
            lire_entete(c, tmp, 2)
            try:
                c.sendall(b"HTTP/1.1 503 Service Unavailable\r\n\r\n")
            except OSError:
                pass
            c.close()
            return
        lire_entete(c, self.req)
        self.conn = c
        if self.reponse:
            c.sendall(self.reponse)
        self.prete.set()
        lire_tout(c, self.req)

    def envoyer(self, b):
        self.prete.wait(10)
        try:
            self.conn.sendall(b)
        except OSError:
            pass


class Hub:
    """Faux hub : premier appel (dernier numéro 7), puis deux événements, puis attente."""

    def __init__(self, token, etapes=None):
        self.etapes = etapes
        self.reqs = []
        self.token = token
        self.s = Serveur(self.gerer)

    def gerer(self, c, n):
        c.settimeout(0.2)
        buf = bytearray()
        while True:
            while b"\r\n\r\n" not in buf:
                try:
                    b = c.recv(4096)
                except socket.timeout:
                    continue
                except OSError:
                    return
                if not b:
                    return
                buf.extend(b)
            i = buf.index(b"\r\n\r\n") + 4
            req = bytes(buf[:i])
            del buf[:i]
            self.reqs.append(req)
            if self.etapes is not None:
                self.etapes[0].put(True)
                reponse = self.etapes[1].get()
                if reponse is None:
                    return
                statut, corps = reponse
                texte = json.dumps(corps).encode()
                c.sendall(f"HTTP/1.1 {statut} Test\r\ncontent-type: application/json\r\n"
                          f"content-length: {len(texte)}\r\n\r\n".encode() + texte)
                continue
            k = len(self.reqs)
            if k == 1:
                corps = {"hub_instance_id": "h1", "last_seq": 7, "events": [{"seq": 3, "type": "base_degraded"}]}
            elif k == 2:
                corps = {
                    "hub_instance_id": "h1",
                    "last_seq": 9,
                    "events": [
                        {"seq": 8, "type": "base_degraded", "mountpoint": "CT01", "severity": "warning", "message": "dégradée"},
                        {"seq": 9, "type": "operator_message", "mountpoint": None, "severity": "info", "message": "maintenance"},
                    ],
                }
            elif k == 3:
                corps = {"code": "events_expired", "last_seq": 12, "hub_instance_id": "h2"}
            else:
                time.sleep(20)
                return
            texte = json.dumps(corps).encode()
            st = "410 Gone" if k == 3 else "200 OK"
            try:
                c.sendall(
                    f"HTTP/1.1 {st}\r\ncontent-type: application/json\r\ncontent-length: {len(texte)}\r\n\r\n".encode() + texte
                )
            except OSError:
                return


# ---- Clients ------------------------------------------------------------------------------------
class Client:
    def __init__(self, port, envoi=b""):
        self.rec = bytearray()
        self.c = socket.create_connection(("127.0.0.1", port), timeout=5)
        if envoi:
            self.c.sendall(envoi)
        self.t = threading.Thread(target=lire_tout, args=(self.c, self.rec), daemon=True)
        self.t.start()

    def envoyer(self, b):
        self.c.sendall(b)

    def fermer(self):
        try:
            self.c.close()
        except OSError:
            pass


def http(port, req, delai=3.0, suite=None):
    """Envoie req et lit la réponse. suite : octets envoyés seulement après la réponse (ou le délai)."""
    c = socket.create_connection(("127.0.0.1", port), timeout=delai)
    try:
        c.sendall(req)
    except OSError:
        # Seulement pour une tête trop longue (suite) : le serveur peut avoir répondu et fermé.
        if suite is None:
            raise
    rec = bytearray()
    fin = time.time() + delai
    c.settimeout(0.2)
    while time.time() < fin:
        try:
            b = c.recv(65536)
        except socket.timeout:
            if rec and b"\r\n\r\n" in rec:
                h = rec.split(b"\r\n\r\n")[0].decode(errors="replace").lower()
                m = re.search(r"content-length: (\d+)", h)
                if m and len(rec.split(b"\r\n\r\n", 1)[1]) >= int(m.group(1)):
                    break
            continue
        except OSError:
            break
        if not b:
            break
        rec.extend(b)
    if suite is not None:
        try:
            c.sendall(suite)
        except OSError:
            pass
    c.close()
    return bytes(rec)


def ws(port, nmsg=2, delai=5.0):
    c = socket.create_connection(("127.0.0.1", port), timeout=delai)
    cle = base64.b64encode(b"cle-de-banc-1234").decode()
    c.sendall(
        (
            f"GET /api/v1/stream HTTP/1.1\r\nHost: 127.0.0.1:{port}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
            f"Sec-WebSocket-Key: {cle}\r\nSec-WebSocket-Version: 13\r\n\r\n"
        ).encode()
    )
    rec = bytearray()
    fin = time.time() + delai
    c.settimeout(0.2)
    msgs = []
    entete = None
    while time.time() < fin and len(msgs) < nmsg:
        try:
            b = c.recv(65536)
        except socket.timeout:
            continue
        if not b:
            break
        rec.extend(b)
        if entete is None and b"\r\n\r\n" in rec:
            i = rec.index(b"\r\n\r\n") + 4
            entete = bytes(rec[:i])
            del rec[:i]
        while entete is not None and len(rec) >= 2:
            n = rec[1] & 0x7F
            h = 2
            if n == 126:
                if len(rec) < 4:
                    break
                n = struct.unpack(">H", rec[2:4])[0]
                h = 4
            elif n == 127:
                if len(rec) < 10:
                    break
                n = struct.unpack(">Q", rec[2:10])[0]
                h = 10
            if len(rec) < h + n:
                break
            msgs.append((rec[0], bytes(rec[h : h + n])))
            del rec[: h + n]
    # Fermeture par le client (trame masquée).
    c.sendall(bytes([0x88, 0x80, 1, 2, 3, 4]))
    fin2 = time.time() + 2
    reste = bytearray()
    while time.time() < fin2:
        try:
            b = c.recv(65536)
        except socket.timeout:
            continue
        except OSError:
            break
        if not b:
            break
        reste.extend(b)
    c.close()
    return entete or b"", msgs, bytes(reste)


# ---- Normalisation ------------------------------------------------------------------------------
CLES_TEMPS = {
    "time_ms",
    "started_ms",
    "uptime_s",
    "connected_since_ms",
    "last_data_ms",
    "last_sentence_ms",
    "last_frame_ms",
    "last_gga_ms",
    "last_send_ms",
    "next_retry_ms",
    "updated_ms",
    "age_s",
    "last_frame_age_s",
    "request_id",
    "activated",
}


def norm_json(v, parent=None):
    if isinstance(v, dict):
        return {k: ("<t>" if k in CLES_TEMPS and v[k] is not None else norm_json(x, k)) for k, x in v.items()}
    if isinstance(v, list):
        return [norm_json(x) for x in v]
    return v


def norm_texte(b):
    """Réponse HTTP : date, identifiant de requête ; corps JSON normalisé s'il y en a un."""
    t = b.decode("utf-8", errors="replace")
    t = re.sub(r"date: [^\r]*", "date: <d>", t)
    t = re.sub(r"x-request-id: [A-Za-z0-9]{26}", "x-request-id: <id>", t)
    t = re.sub(r'"request_id":"[A-Za-z0-9]{26}"', '"request_id":"<id>"', t)
    t = re.sub(r"127\.0\.0\.1:\d+", "127.0.0.1:<p>", t)
    if "\r\n\r\n" in t:
        h, corps = t.split("\r\n\r\n", 1)
        try:
            j = norm_json(json.loads(corps))
            corps = json.dumps(j, sort_keys=True, ensure_ascii=False)
            h = re.sub(r"content-length: \d+", "content-length: <n>", h)
        except ValueError:
            pass
        t = h + "\r\n\r\n" + corps
    return t


def norm_lignes_json(b):
    out = []
    for l in b.decode("utf-8", errors="replace").split("\r\n"):
        if not l:
            continue
        try:
            j = norm_json(json.loads(l))
            if j.get("class") == "POLL":
                j["time"] = "<t>"
            out.append(json.dumps(j, sort_keys=True, ensure_ascii=False))
        except ValueError:
            out.append(l)
    return out


def comparer(nom, r, c):
    compte("comparaisons")
    if r != c:
        ECARTS.append(nom)
        rr, cc = repr(r), repr(c)
        k = next((i for i in range(min(len(rr), len(cc))) if rr[i] != cc[i]), min(len(rr), len(cc)))
        a = max(0, k - 300)
        print(f"ÉCART {nom} (à {k})\n  Rust : …{rr[a:k + 500]}\n  C    : …{cc[a:k + 500]}")
    else:
        print(f"identique : {nom}")


# ---- 1. --check -------------------------------------------------------------------------------
SYNTAXE = re.compile(r"(?s)Caused by:\n    TOML (parse error at line \d+, column \d+\n.*|: erreur de syntaxe.*)")


def norm_check(s):
    s = re.sub(r"\x1b\[2m[0-9T:.\-]+Z\x1b\[0m ", "", s)
    # Erreur de syntaxe TOML : seule sa présence est comparée (écart documenté).
    if "Caused by:\n    TOML" in s:
        s = SYNTAXE.sub("Caused by:\n    <erreur de syntaxe TOML>", s) if ("TOML :" in s or not re.search(
            r"\n    (unknown field|missing field|invalid type|invalid value|unknown variant|invalid length)", s)) else s
    return s


def run_check(binaire, args, cwd, env=None):
    p = subprocess.run(([] if binaire == REF else PREFIXE) + [binaire] + args, cwd=cwd, capture_output=True,
                       env=env or ENV, timeout=60)
    return p.returncode, norm_check(p.stdout.decode(errors="replace")), norm_check(p.stderr.decode(errors="replace"))


def banc_check():
    d = os.path.join(TMP, "check")
    os.makedirs(os.path.join(d, "secrets"), exist_ok=True)
    with open(os.path.join(d, "secrets", "ntrip"), "w") as f:
        f.write("mot-de-passe\r\n")
    os.chmod(os.path.join(d, "secrets", "ntrip"), 0o600)
    with open(os.path.join(d, "pw-ouvert"), "w") as f:
        f.write("x\n")
    os.chmod(os.path.join(d, "pw-ouvert"), 0o644)
    cas = []
    texte = open(os.path.join(os.path.dirname(__file__), "cas-check.txt"), encoding="utf-8").read()
    for bloc in texte.split("\n=====\n"):
        if bloc.strip():
            cas.append(bloc.rstrip("\n").replace("\\t", "\t") + "\n")
    exemple = open(os.path.join(os.path.dirname(__file__), "../../../espace-rover/rover/rover.example.toml"), encoding="utf-8").read()
    cas.append(exemple)
    for i, t in enumerate(cas):
        f = os.path.join(d, f"cas{i}.toml")
        with open(f, "w", encoding="utf-8") as h:
            h.write(t)
        for args in (["--check", "-c", f"cas{i}.toml"], ["--check", "--config", f]):
            r = run_check(REF, args, d)
            c = run_check(CBIN, args, d)
            comparer(f"check {i} {' '.join(args[:-1])}", r, c)
    env = dict(ENV, ROVER_PW="pw", ROVER_CONFIG=os.path.join(d, "cas0.toml"))
    for args in (["--version"], ["-V"], ["--inconnu"], ["-c"], ["--check"], ["--check", "-c", "absent.toml"],
                 ["--check", "-c", "/"], ["x", "--check"]):
        comparer(f"arguments {' '.join(args)}", run_check(REF, args, d, env), run_check(CBIN, args, d, env))
    compte("check", 2 * len(cas) + 8)


# ---- 2. Scénarios en marche --------------------------------------------------------------------
def demarrer(binaire, cfg, dossier):
    f = os.path.join(dossier, "rover.toml")
    with open(f, "w", encoding="utf-8") as h:
        h.write(cfg)
    log = open(os.path.join(dossier, "journal.txt"), "wb")
    p = subprocess.Popen(([] if binaire == REF else PREFIXE) + [binaire, "-c", f], cwd=dossier, stdout=log,
                         stderr=subprocess.STDOUT, env=ENV)
    return p, log


def attendre_port(port, p, delai=20):
    fin = time.time() + delai
    while time.time() < fin:
        try:
            socket.create_connection(("127.0.0.1", port), timeout=0.2).close()
            return
        except OSError:
            if p.poll() is not None:
                raise RuntimeError("arrêté")
            time.sleep(0.05)
    raise RuntimeError("port fermé")


def arreter(p, log):
    p.send_signal(signal.SIGINT)
    try:
        p.wait(timeout=20)
    except subprocess.TimeoutExpired:
        p.kill()
        p.wait()
    log.close()
    return p.returncode


def journal(dossier):
    t = open(os.path.join(dossier, "journal.txt"), encoding="utf-8", errors="replace").read()
    t = re.sub(r"\x1b\[2m[0-9T:.\-]+Z\x1b\[0m ", "", t)
    t = re.sub(r"127\.0\.0\.1:\d+", "127.0.0.1:<p>", t)
    t = re.sub(r"/dev/pts/\d+", "/dev/pts/<n>", t)
    # Ensemble des lignes (un seul fil en C : ordre entre tâches libre), aucune ligne écartée.
    return sorted(set(t.splitlines()))


def scenario_sessions(binaire, nom):
    """Chaque transition part d'une alerte visible. Aucun autre événement pendant sa vérification."""
    d = os.path.join(TMP, nom)
    os.makedirs(d, exist_ok=True)
    for f, v in (("mdp", "simulation"), ("jeton", "rv1.abc.sekret")):
        with open(os.path.join(d, f), "w") as h:
            h.write(v + "\n")
        os.chmod(os.path.join(d, f), 0o600)
    appels, reponses = queue.Queue(), queue.Queue()
    hub = Hub("rv1.abc.sekret", (appels, reponses))
    rx = Recepteur()
    liaisons = queue.Queue()

    def liaison(c, n):
        lire_entete(c, bytearray())
        c.sendall(b"ICY 200 OK\r\n\r\n")
        liaisons.put(c)
        lire_tout(c, bytearray())

    caster = Serveur(liaison)
    api, gpsd = port_libre(), port_libre()
    cfg = f"""version = 1
[receiver]
kind = "tcp"
address = "127.0.0.1:{rx.s.port}"
[ntrip]
host = "127.0.0.1"
port = {caster.port}
mountpoint = "NEAR"
user = "rover"
password_file = "mdp"
wait_position_s = 20
[[nmea]]
kind = "gpsd"
listen = "127.0.0.1:{gpsd}"
[api]
listen = "127.0.0.1:{api}"
[hub]
url = "http://127.0.0.1:{hub.s.port}/"
token_file = "jeton"
"""
    p, log = demarrer(binaire, cfg, d)
    obs = {}

    def etat():
        msg = http(api, b"GET /api/v1/status HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n")
        return json.loads(msg.split(b"\r\n\r\n", 1)[1])

    def publier(code, instance, seq, alerte=False):
        evs = [{"seq": seq, "type": "base_degraded", "mountpoint": "CT01",
                "severity": "warning", "message": "simulation"}] if alerte else []
        reponses.put((code, {"hub_instance_id": instance, "last_seq": seq, "events": evs}))
        appels.get(timeout=12)
        nombre = len(etat()["hub"]["alerts"])
        assert nombre == int(alerte), (nom, code, seq, nombre)
        obs[f"séquence {seq}"] = nombre

    def attendre_session(n):
        limite = time.monotonic() + 15
        while etat()["corrections"]["sessions"] < n:
            assert time.monotonic() < limite
            rx.envoyer(epoch(n))
            time.sleep(0.2)

    try:
        attendre_port(api, p)
        appels.get(timeout=12)
        publier(200, "a", 1)
        with socket.create_connection(("127.0.0.1", gpsd), timeout=10) as client:
            flux = client.makefile("rb")
            client.sendall(b'?WATCH={"enable":true,"json":true};\n')

            def lire(classe):
                while True:
                    m = json.loads(flux.readline())
                    if m["class"] == classe:
                        return m

            lire("WATCH")
            rx.envoyer(epoch(0))
            tpv = lire("TPV")
            assert tpv["mode"] > 1 and "lat" in tpv and "lon" in tpv
            attente = liaisons.get(timeout=12)
            attendre_session(1)
            publier(200, "a", 2, True)
            attente.shutdown(socket.SHUT_RDWR)
            attendre_session(2)
            assert not etat()["hub"]["alerts"]
            obs["reconnexion"] = True
            for code, seq, instance in [(409, 3, "a"), (410, 5, "a"), (200, 7, "b")]:
                publier(200, "a", seq, True)
                publier(code, instance, seq + 1)
            # Hors réception, pas de TPV spontané. POLL fournit le TPV courant.
            time.sleep(3.3)
            client.sendall(b"?POLL;\n")
            tpv, = lire("POLL")["tpv"]
            assert tpv["class"] == "TPV" and tpv["mode"] == 1 and "lat" not in tpv and "lon" not in tpv, tpv
            obs["TPV périmé"] = tpv["mode"]
            flux.close()
    finally:
        obs["arrêt"] = arreter(p, log)
        reponses.put(None)
    return obs


def scenario_principal(binaire, nom):
    d = os.path.join(TMP, nom)
    os.makedirs(os.path.join(d, "secrets"), exist_ok=True)
    for f, v in (("ntrip", "mot-de-passe"), ("source", "pw-source"), ("local", "pw-local"), ("jeton", "rv1.abc.sekret")):
        with open(os.path.join(d, "secrets", f), "w") as h:
            h.write(v + "\n")
        os.chmod(os.path.join(d, "secrets", f), 0o600)
    rx = Recepteur()
    caster = Caster(b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nContent-Type: gnss/data\r\n\r\n")
    source = Caster(b"ICY 200 OK\r\n\r\n")
    hub = Hub("rv1.abc.sekret")
    udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    udp.bind(("127.0.0.1", 0))
    udp.settimeout(0.2)
    udp_rec = []

    def lire_udp():
        while True:
            try:
                udp_rec.append(udp.recv(65536))
            except socket.timeout:
                continue
            except OSError:
                return

    threading.Thread(target=lire_udp, daemon=True).start()
    p_nmea, p_gpsd, p_api, p_local = port_libre(), port_libre(), port_libre(), port_libre()
    cfg = f"""version = 1
[receiver]
kind = "tcp"
address = "127.0.0.1:{rx.s.port}"

[ntrip]
host = "127.0.0.1"
port = {caster.s.port}
mountpoint = "NEAR"
user = "rover"
password_file = "secrets/ntrip"
gga_interval_s = 1
wait_position_s = 20

[[nmea]]
kind = "tcp_server"
listen = "127.0.0.1:{p_nmea}"
max_clients = 2

[[nmea]]
kind = "gpsd"
listen = "127.0.0.1:{p_gpsd}"

[[nmea]]
kind = "udp"
target = "127.0.0.1:{udp.getsockname()[1]}"

[api]
listen = "127.0.0.1:{p_api}"
allowed_origins = ["https://hub.example"]

[ntrip_server]
host = "127.0.0.1"
port = {source.s.port}
mountpoint = "BASE"
version = 1
password_file = "secrets/source"

[ntrip_local]
listen = "127.0.0.1:{p_local}"
password_file = "secrets/local"

[hub]
url = "http://127.0.0.1:{hub.s.port}/"
token_file = "secrets/jeton"
"""
    p, log = demarrer(binaire, cfg, d)
    obs = {}
    try:
        attendre_port(p_api, p)
        time.sleep(0.5)
        obs["api 503"] = norm_texte(http(p_api, b"GET /api/v1/position HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n"))
        n1 = Client(p_nmea)
        n2 = Client(p_nmea)
        n3 = Client(p_nmea)  # au-delà de max_clients : fermée aussitôt
        g1 = Client(p_gpsd, b'?WATCH={"enable":true,"json":true};\n')
        g2 = Client(p_gpsd, b'?WATCH={"enable":true,"nmea":true};?DEVICES;?VERSION;?FOO;\n')
        auth = base64.b64encode(b"rover:pw-local").decode()
        loc = Client(p_local, f"GET /ROVER HTTP/1.0\r\nUser-Agent: banc\r\nAuthorization: Basic {auth}\r\n\r\n".encode())
        loc_st = Client(p_local, b"GET / HTTP/1.0\r\n\r\n")
        loc_401 = Client(p_local, b"GET /ROVER HTTP/1.0\r\nAuthorization: Basic eDp5\r\n\r\n")
        time.sleep(0.8)
        for i in range(3):
            rx.envoyer(epoch(i))
            time.sleep(0.4)
        # Le client NTRIP s'est connecté avec la GGA ; le caster envoie ses trames en blocs.
        caster.prete.wait(10)
        time.sleep(0.3)
        trames = [rtcm(msg1005()), rtcm(bytes([0x43, 0x50, 1, 2, 3, 4])), b"\x00\xd3\x00", rtcm(bytes([0x44, 0x70, 0x0A, 0x0B])),
                  rtcm(bytes([0x4C, 0xE0, 0x00]))]
        for t in trames:
            caster.envoyer(f"{len(t):x}\r\n".encode() + t + b"\r\n")
            time.sleep(0.1)
        time.sleep(0.6)
        rx.envoyer(epoch(3))
        time.sleep(1.2)
        rx.envoyer(epoch(4))
        time.sleep(0.6)
        g1.envoyer(b"?POLL;\n")
        time.sleep(0.4)
        obs["api position"] = norm_texte(http(p_api, b"GET /api/v1/position HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n"))
        obs["api head"] = norm_texte(http(p_api, b"HEAD /api/v1/status HTTP/1.1\r\nHost: localhost:8090\r\nConnection: close\r\n\r\n"))
        for k, req in (
            ("hôte refusé", b"GET /api/v1/status HTTP/1.1\r\nHost: evil.example\r\nConnection: close\r\n\r\n"),
            ("origine refusée", b"GET /api/v1/status HTTP/1.1\r\nHost: 127.0.0.1\r\nOrigin: http://evil.example\r\nConnection: close\r\n\r\n"),
            ("origine admise", b"GET /api/v1/status HTTP/1.1\r\nHost: 127.0.0.1\r\nOrigin: https://hub.example\r\nConnection: close\r\n\r\n"),
            ("404", b"GET /api/v1/nope HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n"),
            ("405", b"POST /api/v1/status HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 2\r\nConnection: close\r\n\r\n{}"),
            ("ws sans upgrade", b"GET /api/v1/stream HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n"),
            ("ws sans clé", b"GET /api/v1/stream HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: upgrade\r\nUpgrade: websocket\r\n\r\n"),
            ("ws version", b"GET /api/v1/stream HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: upgrade\r\nUpgrade: websocket\r\nSec-WebSocket-Key: x\r\n\r\n"),
            ("deux requêtes", b"GET /api/v1/nope HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\nGET /api/v1/x HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n"),
            ("octet nul en-tête", b"GET /api/v1/status HTTP/1.1\r\nHost: 127.0.0.1\r\nX-A: a\x00b\r\nConnection: close\r\n\r\n"),
            ("octet nul cible", b"GET /api/v1/st\x00atus HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n"),
            ("en-tête sans deux-points", b"GET /api/v1/status HTTP/1.1\r\nHost: 127.0.0.1\r\nXA\r\nConnection: close\r\n\r\n"),
            ("101 en-têtes", b"GET /api/v1/status HTTP/1.1\r\nHost: 127.0.0.1\r\n" + b"".join(b"X-%d: v\r\n" % i for i in range(100)) + b"\r\n"),
            ("100 en-têtes", b"GET /api/v1/status HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n" + b"".join(b"X-%d: v\r\n" % i for i in range(98)) + b"\r\n"),
            ("tête de 70 ko", b"GET /api/v1/status HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\nX-A: " + b"a" * 70000 + b"\r\n\r\n"),
            ("version HTTP/2.0", b"GET /api/v1/status HTTP/2.0\r\nHost: 127.0.0.1\r\n\r\n"),
        ):
            obs["api " + k] = norm_texte(http(p_api, req))
        # Tête de 500 ko, au-delà du tampon de hyper (417 792 octets) : envoyée en deux temps pour
        # que la réponse ne dépende pas du découpage des lectures. Les 500 ko sans la fin de la
        # tête d'abord : le serveur lit forcément plus que son tampon sans trouver la fin et doit
        # répondre 431 ; la fin (« \r\n\r\n ») n'est envoyée qu'après sa réponse. D'un seul
        # envoi, une même lecture pouvait apporter la fin de la tête avant le contrôle de taille
        # (200), selon la charge de la machine. La réponse est comparée entière.
        obs["api tête de 500 ko"] = norm_texte(http(
            p_api, b"GET /api/v1/status HTTP/1.1\r\nHost: 127.0.0.1\r\nX-A: " + b"a" * 500000, suite=b"\r\n\r\n"))
        entete, msgs, reste = ws(p_api, 1)
        obs["ws entête"] = norm_texte(entete)
        obs["ws messages"] = [(op, json.dumps(norm_json(json.loads(m)), sort_keys=True, ensure_ascii=False)) for op, m in msgs]
        obs["ws fermeture"] = reste
        time.sleep(0.5)
        obs["api status"] = norm_texte(http(p_api, b"GET /api/v1/status HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n"))
    finally:
        code = arreter(p, log)
    time.sleep(0.3)
    obs["code de sortie"] = code
    obs["récepteur reçu (corrections)"] = bytes(rx.rec)
    obs["caster requête"] = bytes(caster.req).decode(errors="replace")
    obs["serveur ntrip requête et flux"] = bytes(source.req)
    obs["hub requêtes"] = [re.sub(rb"host: 127\.0\.0\.1:\d+", b"host: <h>", r) for r in hub.reqs[:3]]
    obs["nmea client 1"] = bytes(n1.rec)
    obs["nmea client 2"] = bytes(n2.rec)
    obs["nmea client 3 (refusé)"] = bytes(n3.rec)
    obs["gpsd json"] = norm_lignes_json(bytes(g1.rec))
    obs["gpsd nmea"] = norm_lignes_json(bytes(g2.rec))
    obs["udp"] = udp_rec
    obs["ntrip local"] = bytes(loc.rec)
    obs["ntrip local sourcetable"] = bytes(loc_st.rec)
    obs["ntrip local 401"] = bytes(loc_401.rec)
    obs["journal"] = journal(d)
    for c in (n1, n2, n3, g1, g2, loc, loc_st, loc_401):
        c.fermer()
    for s in (rx.s, caster.s, source.s, hub.s):
        s.fermer()
    udp.close()
    return obs


def scenario_erreurs(binaire, nom, reponse, version=2, extra=""):
    """Client NTRIP face à un caster qui refuse : état et dernière erreur après le premier essai."""
    d = os.path.join(TMP, nom)
    os.makedirs(d, exist_ok=True)
    rx = Recepteur()
    caster = Caster(reponse)
    p_api = port_libre()
    cfg = f"""[receiver]
kind = "tcp"
address = "127.0.0.1:{rx.s.port}"
[ntrip]
host = "127.0.0.1"
port = {caster.s.port}
mountpoint = "M{version}"
version = {version}
send_gga = false
{extra}
[api]
listen = "127.0.0.1:{p_api}"
nmea = []
""".replace("nmea = []\n", "")
    cfg = "nmea = []\n" + cfg
    p, log = demarrer(binaire, cfg, d)
    obs = {}
    try:
        attendre_port(p_api, p)
        caster.prete.wait(10)
        time.sleep(1.0)
        obs["status"] = norm_texte(http(p_api, b"GET /api/v1/status HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n"))
    finally:
        obs["code"] = arreter(p, log)
    obs["requête"] = bytes(caster.req)
    obs["journal"] = journal(d)
    rx.s.fermer()
    caster.s.fermer()
    return obs


def scenario_mavlink(binaire, nom):
    """Pilote MAVLink en TCP : battement et demande de cadence, GPS_RAW_INT → NMEA, RTCM → GPS_RTCM_DATA."""
    d = os.path.join(TMP, nom)
    os.makedirs(d, exist_ok=True)
    rx = Recepteur()
    caster = Caster(b"ICY 200 OK\r\n\r\n")
    p_api, p_nmea = port_libre(), port_libre()
    cfg = f"""[receiver]
kind = "mavlink"
address = "127.0.0.1:{rx.s.port}"
system_id = 250
[ntrip]
host = "127.0.0.1"
port = {caster.s.port}
mountpoint = "MAV"
version = 1
wait_position_s = 20
[[nmea]]
kind = "tcp_server"
listen = "127.0.0.1:{p_nmea}"
[api]
listen = "127.0.0.1:{p_api}"
"""

    def x25(data, extra):
        crc = 0xFFFF
        for b in list(data) + [extra]:
            t = b ^ (crc & 0xFF)
            t = (t ^ (t << 4)) & 0xFF
            crc = ((crc >> 8) ^ (t << 8) ^ (t << 3) ^ (t >> 4)) & 0xFFFF
        return crc

    def gps_raw(seq):
        p = struct.pack("<QiiiHHHHBBiIIII", 1790000000000000 + seq * 1000000, 488358000, 23364000, 67012, 58, 84, 12, 9000,
                        6, 14, 113135, 14, 21, 0, 0)
        while len(p) > 1 and p[-1] == 0:
            p = p[:-1]
        h = bytes([0xFD, len(p), 0, 0, seq & 0xFF, 1, 1, 24, 0, 0])
        c = x25(h[1:] + p, 24)
        return h + p + struct.pack("<H", c)

    p, log = demarrer(binaire, cfg, d)
    obs = {}
    try:
        attendre_port(p_api, p)
        nm = Client(p_nmea)
        time.sleep(0.5)
        for i in range(3):
            rx.envoyer(gps_raw(i) + b"\xfe\x01bruit")
            time.sleep(0.3)
        caster.prete.wait(10)
        time.sleep(0.3)
        for t in (rtcm(bytes(range(200))), rtcm(bytes([0x43, 0x50, 1, 2])), rtcm(bytes(800))):
            caster.envoyer(t)
            time.sleep(0.2)
        time.sleep(0.5)
        obs["status"] = norm_texte(http(p_api, b"GET /api/v1/status HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n"))
    finally:
        obs["code"] = arreter(p, log)
    # Les battements (1 Hz) dépendent de la durée : seules les trames autres que HEARTBEAT comptent.
    rec = bytes(rx.rec)
    trames, i = [], 0
    while i + 12 <= len(rec):
        if rec[i] != 0xFD:
            i += 1
            continue
        n = rec[i + 1]
        mid = rec[i + 7] | rec[i + 8] << 8 | rec[i + 9] << 16
        f = rec[i : i + 12 + n]
        if mid != 0:
            trames.append(f.hex())
        i += 12 + n
    obs["pilote reçu (hors battements)"] = trames
    obs["premier battement"] = rec[:21].hex()
    obs["caster requête"] = bytes(caster.req)
    obs["nmea"] = bytes(nm.rec)
    obs["journal"] = journal(d)
    nm.fermer()
    rx.s.fermer()
    caster.s.fermer()
    return obs


def scenario_serie(binaire, nom):
    """Récepteur série sur une paire pseudo-terminal (os.openpty), corrections NTRIP v1 avec GGA,
    sortie NMEA client TCP, sortie serveur NTRIP v2 (en blocs)."""
    import tty

    d = os.path.join(TMP, nom)
    os.makedirs(os.path.join(d, "secrets"), exist_ok=True)
    with open(os.path.join(d, "secrets", "source"), "w") as h:
        h.write("pw-source\n")
    os.chmod(os.path.join(d, "secrets", "source"), 0o600)
    maitre, esclave = os.openpty()
    tty.setraw(esclave)
    chemin = os.ttyname(esclave)
    pty_rec = bytearray()

    def lire_pty():
        while True:
            try:
                b = os.read(maitre, 65536)
            except OSError:
                return
            if not b:
                return
            pty_rec.extend(b)

    threading.Thread(target=lire_pty, daemon=True).start()
    caster = Caster(b"ICY 200 OK\r\n\r\n")
    source = Caster(b"HTTP/1.1 200 OK\r\n\r\n")
    cible = Recepteur()
    p_api = port_libre()
    cfg = f"""[receiver]
kind = "serial"
device = "{chemin}"
baud = 115200
[ntrip]
host = "127.0.0.1"
port = {caster.s.port}
mountpoint = "SER"
version = 1
user = "u"
password_env = "ROVER_BANC_PW"
gga_interval_s = 1
wait_position_s = 20
[[nmea]]
kind = "tcp_client"
address = "127.0.0.1:{cible.s.port}"
[ntrip_server]
host = "127.0.0.1"
port = {source.s.port}
mountpoint = "SRC2"
version = 2
user = "base"
password_file = "secrets/source"
[api]
listen = "127.0.0.1:{p_api}"
"""
    os.environ["ROVER_BANC_PW"] = "pw-env"
    ENV["ROVER_BANC_PW"] = "pw-env"
    p, log = demarrer(binaire, cfg, d)
    obs = {}
    try:
        attendre_port(p_api, p)
        time.sleep(0.8)
        for i in range(3):
            os.write(maitre, epoch(i))
            time.sleep(0.4)
        caster.prete.wait(10)
        time.sleep(0.3)
        for t in (rtcm(msg1005()), rtcm(bytes([0x43, 0x50, 1, 2, 3, 4])), b"\x00\xd3", rtcm(bytes(300))):
            caster.envoyer(t)
            time.sleep(0.2)
        time.sleep(0.4)
        os.write(maitre, epoch(3))
        time.sleep(1.2)
        os.write(maitre, epoch(4))
        time.sleep(0.6)
        obs["status"] = norm_texte(http(p_api, b"GET /api/v1/status HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n"))
    finally:
        obs["code"] = arreter(p, log)
    time.sleep(0.3)
    obs["port série reçu (corrections)"] = bytes(pty_rec)
    obs["caster requête et GGA"] = bytes(caster.req)
    obs["client tcp reçu"] = bytes(cible.rec)
    obs["serveur ntrip v2 requête et flux"] = re.sub(rb"Host: 127\.0\.0\.1:\d+", b"Host: <h>", bytes(source.req))
    obs["journal"] = journal(d)
    os.close(maitre)
    os.close(esclave)
    for x in (caster.s, source.s, cible.s):
        x.fermer()
    return obs


def comparer_obs(nom, r, c):
    for k in r:
        if k == "journal":
            # Ordre et répétitions des tâches libres : ensembles comparés.
            comparer(f"{nom} : {k}", r[k], c[k])
        else:
            comparer(f"{nom} : {k}", r[k], c[k])


def main():
    seuls = os.environ.get("BANC_SEULS", "")
    if not seuls or "check" in seuls.split(","):
        banc_check()
    scen = [
        ("principal", scenario_principal),
        ("sessions", scenario_sessions),
        ("mavlink", scenario_mavlink),
        ("série", scenario_serie),
        ("caster 401", lambda b, n: scenario_erreurs(b, n, b"HTTP/1.1 401 Unauthorized\r\n\r\n")),
        ("caster sourcetable", lambda b, n: scenario_erreurs(b, n, b"SOURCETABLE 200 OK\r\nContent-Type: text/plain\r\n\r\nENDSOURCETABLE\r\n", 1)),
        ("caster 409", lambda b, n: scenario_erreurs(b, n, b"HTTP/1.1 409 Conflict\r\n\r\n")),
        ("caster mot de passe", lambda b, n: scenario_erreurs(b, n, b"ERROR - Bad Password\r\n", 1)),
        ("caster réponse inattendue", lambda b, n: scenario_erreurs(b, n, b"XYZ 200\r\n")),
        ("caster 500", lambda b, n: scenario_erreurs(b, n, b"HTTP/1.1 500 Erreur\r\n\r\n")),
        ("caster bloc invalide", lambda b, n: scenario_erreurs(b, n, b"HTTP/1.1 200 OK\r\ntransfer-encoding: chunked\r\n\r\nzz\r\n")),
        ("caster fin de flux", lambda b, n: scenario_erreurs(b, n, b"ICY 200 OK\r\n\r\n" + rtcm(b"\x3e\xd0\x00") , 1)),
    ]
    for nom, f in scen:
        if seuls and nom not in seuls.split(","):
            continue
        r = f(REF, f"rust-{nom.replace(' ', '-')}")
        c = f(CBIN, f"c-{nom.replace(' ', '-')}")
        comparer_obs(nom, r, c)
        compte("scénarios")
    print(f"\nbanc du rover : {COMPTES.get('comparaisons', 0)} comparaisons, {len(ECARTS)} écarts "
          f"({COMPTES.get('check', 0)} exécutions --check, {COMPTES.get('scénarios', 0)} scénarios en marche)")
    if ECARTS:
        print("ÉCARTS :", ", ".join(ECARTS))
        sys.exit(1)
    shutil.rmtree(TMP, ignore_errors=True)


main()
