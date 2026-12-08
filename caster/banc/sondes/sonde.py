# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
# Outil des sondes boîte noire (banc/sondes/README.md) : lance un caster (CASTER_REF, par défaut
# le caster de référence) sur 127.0.0.1, lui envoie des requêtes brutes, rend les réponses.
import os, socket, subprocess, time, pathlib, shutil, select, base64, re

ICI = pathlib.Path(__file__).resolve().parent
REF = os.environ.get("CASTER_REF", "")
if not REF:
    raise SystemExit("sondes : donner le binaire à sonder, CASTER_REF=/chemin/caster")
BANC = ICI.parent / "config" / "rtkc"
RACINE = ICI.parent.parent / "build" / "sondes"


def esc(b):
    out = []
    for x in b:
        c = chr(x)
        if c == "\r": out.append("\\r")
        elif c == "\n": out.append("\\n\n")
        elif 32 <= x < 127: out.append(c)
        else: out.append("\\x%02x" % x)
    return "".join(out)


class Caster:
    def __init__(self, nom, fichiers, port=25100, binaire=REF):
        self.dir = RACINE / nom
        if self.dir.exists():
            shutil.rmtree(self.dir)
        self.dir.mkdir(parents=True)
        self.port = port
        for k, v in fichiers.items():
            (self.dir / k).write_text(v.replace("@PORT@", str(port)).replace("@ADMPORT@", str(port + 1)))
        self.binaire = binaire
        self.proc = None

    def start(self, attendre=True, cfg="caster.yaml"):
        self.out = open(self.dir / "sortie.txt", "wb")
        self.t0 = time.monotonic()
        self.proc = subprocess.Popen([self.binaire, "-c", str(self.dir / cfg)], cwd=self.dir,
                                     stdout=self.out, stderr=subprocess.STDOUT, start_new_session=True)
        if not attendre:
            return
        fin = time.monotonic() + 8
        while time.monotonic() < fin:
            if self.proc.poll() is not None:
                return
            try:
                socket.create_connection(("127.0.0.1", self.port), timeout=0.2).close()
                time.sleep(0.3)
                return
            except OSError:
                time.sleep(0.05)

    def stop(self):
        if self.proc and self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(10)
            except subprocess.TimeoutExpired:
                self.proc.kill(); self.proc.wait()
        self.out.close()
        return self.proc.returncode

    def log(self, nom="caster.log"):
        p = self.dir / nom
        return p.read_text(errors="replace") if p.exists() else "(absent)"

    def sortie(self):
        return (self.dir / "sortie.txt").read_text(errors="replace")


def cnx(port, src=None):
    s = socket.create_connection(("127.0.0.1", port), timeout=5, source_address=(src, 0) if src else None)
    return s


def lire(s, delai=3.0, calme=None):
    """Lit jusqu'à EOF ou délai ; rend (octets, 'EOF'|'DÉLAI')."""
    fin = time.monotonic() + delai
    data = b""
    while True:
        reste = fin - time.monotonic()
        if reste <= 0:
            return data, "DÉLAI"
        r, _, _ = select.select([s], [], [], min(reste, calme) if calme else reste)
        if not r:
            if calme:
                return data, "CALME"
            return data, "DÉLAI"
        try:
            d = s.recv(65536)
        except ConnectionResetError:
            return data, "RST"
        if not d:
            return data, "EOF"
        data += d


def requete(port, texte, delai=3.0, calme=None, src=None):
    s = cnx(port, src)
    s.sendall(texte if isinstance(texte, bytes) else texte.encode("latin-1"))
    d, etat = lire(s, delai, calme)
    s.close()
    return d, etat


def montrer(titre, req, rep, etat):
    print("### %s" % titre)
    print(">>> " + esc(req if isinstance(req, bytes) else req.encode("latin-1")).replace("\n", "\n>>> "))
    print("<<< [%s]" % etat)
    print(esc(rep))
    print()


def b64(u, p):
    return base64.b64encode(("%s:%s" % (u, p)).encode()).decode()


def crc24q(data):
    crc = 0
    for b in data:
        crc ^= b << 16
        for _ in range(8):
            crc <<= 1
            if crc & 0x1000000:
                crc ^= 0x1864CFB
    return crc & 0xFFFFFF


def trame(t, n=10, g=0):
    ch = bytearray(n)
    ch[0] = (t >> 4) & 0xFF
    ch[1] = ((t & 0xF) << 4) | (g & 0xF)
    for i in range(2, n):
        ch[i] = (g * 31 + i * 7) & 0xFF
    tr = bytes([0xD3, (n >> 8) & 3, n & 0xFF]) + bytes(ch)
    c = crc24q(tr)
    return tr + bytes([c >> 16, (c >> 8) & 0xFF, c & 0xFF])


def trame_1005(lat, lon, alt=100.0):
    import math
    a = 6378137.0; f = 1 / 298.257223563; e2 = f * (2 - f)
    la, lo = math.radians(lat), math.radians(lon)
    n = a / math.sqrt(1 - e2 * math.sin(la) ** 2)
    x = (n + alt) * math.cos(la) * math.cos(lo); y = (n + alt) * math.cos(la) * math.sin(lo)
    z = (n * (1 - e2) + alt) * math.sin(la)
    bits = []
    def put(v, nb):
        v &= (1 << nb) - 1
        for i in range(nb - 1, -1, -1):
            bits.append((v >> i) & 1)
    put(1005, 12); put(0, 12); put(0, 6); put(1, 1); put(0, 1); put(0, 1); put(0, 1)
    put(round(x * 10000), 38); put(0, 1); put(0, 1); put(round(y * 10000), 38); put(0, 2); put(round(z * 10000), 38)
    while len(bits) % 8:
        bits.append(0)
    ch = bytes(int("".join(map(str, bits[i:i + 8])), 2) for i in range(0, len(bits), 8))
    tr = bytes([0xD3, (len(ch) >> 8) & 3, len(ch) & 0xFF]) + ch
    c = crc24q(tr)
    return tr + bytes([c >> 16, (c >> 8) & 0xFF, c & 0xFF])


def gga(lat, lon, alt=100.0, q=1):
    def dm(v, dd):
        h = abs(v); d = int(h); m = (h - d) * 60
        return "%0*d%010.7f" % (dd, d, m)
    corps = "GPGGA,120000.00,%s,%s,%s,%s,%d,12,0.90,%.3f,M,47.000,M,," % (
        dm(lat, 2), "N" if lat >= 0 else "S", dm(lon, 3), "E" if lon >= 0 else "W", q, alt)
    ck = 0
    for ch in corps:
        ck ^= ord(ch)
    return ("$%s*%02X\r\n" % (corps, ck)).encode()


def fichiers_banc(**remplace):
    d = {}
    for f in BANC.iterdir():
        d[f.name] = f.read_text()
    d.update(remplace)
    return d


YAML_MIN = """listen:
  - port: @PORT@
    ip: 127.0.0.1
  - port: @ADMPORT@
    ip: 127.0.0.1
source_auth_file: source.auth
sourcetable_file: sourcetable.dat
host_auth_file: host.auth
blocklist_file: blocklist
access_log: access.log
log: caster.log
log_level: INFO
admin_user: admin
"""
