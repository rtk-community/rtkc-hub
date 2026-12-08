#!/usr/bin/env python3
"""Essai de la passerelle WebSocket des rovers (contrat R5), sans dépendance externe.

    python3 scripts/rover-ws-check.py http://127.0.0.1:18080 MOUNTPOINT [lat lon]
    ADMIN_JWT=… python3 scripts/rover-ws-check.py http://127.0.0.1:18080 MOUNTPOINT --device

Prend un ticket, ouvre le WebSocket (sous-protocole ntrip.v2.rtkc), envoie une GGA si une
position est donnée, et vérifie que des trames RTCM 3 entières (CRC valide) arrivent, une par
message binaire. Vérifie aussi qu'un ticket ne sert qu'une fois. Avec `--device` (et un jeton
d'administrateur dans `ADMIN_JWT`) : enregistre un appareil, ouvre la session avec son jeton,
fait rétrograder puis rétablir la base par l'opérateur et attend l'événement `base_degraded`
poussé en trame texte dans la liaison (R7 dans R5), sans position du rover. Sortie : une ligne,
code 0 si tout est conforme.
"""
import base64
import json
import os
import socket
import struct
import sys
import time
import urllib.error
import urllib.request
from urllib.parse import urlsplit


def crc24q(d):
    c = 0
    for b in d:
        c ^= b << 16
        for _ in range(8):
            c <<= 1
            if c & 0x1000000:
                c ^= 0x1864CFB
    return c & 0xFFFFFF


def gga(lat, lon):
    t = time.gmtime()
    def dm(v, w):
        a = abs(v)
        d = int(a)
        return f"{d:0{w}d}{(a - d) * 60:07.4f}"
    body = (f"GPGGA,{t.tm_hour:02d}{t.tm_min:02d}{t.tm_sec:02d}.00,{dm(lat, 2)},{'N' if lat >= 0 else 'S'},"
            f"{dm(lon, 3)},{'E' if lon >= 0 else 'W'},1,12,0.8,100.0,M,0.0,M,,")
    cs = 0
    for ch in body:
        cs ^= ord(ch)
    return f"${body}*{cs:02X}"


def call(method, url, token=None, body=None, timeout=10):
    data = json.dumps(body).encode() if body is not None else (b"" if method == "POST" else None)
    r = urllib.request.Request(url, data=data, method=method)
    if token:
        r.add_header("Authorization", "Bearer " + token)
    if body is not None:
        r.add_header("Content-Type", "application/json")
    try:
        with urllib.request.urlopen(r, timeout=timeout) as resp:
            return resp.status, json.load(resp)
    except urllib.error.HTTPError as e:
        try:
            return e.code, json.load(e)
        except Exception:
            return e.code, {}


def ticket(base, token=None):
    return call("POST", base + "/api/v1/rover/ws-ticket", token)[1]["ticket"]


def open_ws(base, mount, tk):
    u = urlsplit(base)
    s = socket.create_connection((u.hostname, u.port or 80), timeout=10)
    key = base64.b64encode(os.urandom(16)).decode()
    s.sendall((f"GET /api/v1/rover/ntrip/{mount}?ticket={tk} HTTP/1.1\r\nHost: {u.netloc}\r\n"
               f"Upgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: {key}\r\n"
               f"Sec-WebSocket-Version: 13\r\nSec-WebSocket-Protocol: ntrip.v2.rtkc\r\n\r\n").encode())
    head = b""
    while b"\r\n\r\n" not in head:
        c = s.recv(1)
        if not c:
            break
        head += c
    return s, head.decode(errors="replace")


def send_text(s, text):
    data = text.encode()
    mask = os.urandom(4)
    hdr = bytes([0x81])
    n = len(data)
    hdr += bytes([0x80 | n]) if n < 126 else bytes([0x80 | 126]) + struct.pack(">H", n)
    s.sendall(hdr + mask + bytes(b ^ mask[i % 4] for i, b in enumerate(data)))


def recv_frame(s):
    def need(n):
        b = b""
        while len(b) < n:
            c = s.recv(n - len(b))
            if not c:
                raise EOFError
            b += c
        return b
    h = need(2)
    op, ln = h[0] & 0x0F, h[1] & 0x7F
    if ln == 126:
        ln = struct.unpack(">H", need(2))[0]
    elif ln == 127:
        ln = struct.unpack(">Q", need(8))[0]
    return op, need(ln)


def device_events(base, mount):
    """Session d'appareil : un événement R7 survenu pendant la session arrive en trame texte."""
    admin = os.environ["ADMIN_JWT"]
    st, d = call("POST", base + "/api/v1/rover/devices", admin, {"name": "essai passerelle"})
    if st != 201 or not d.get("token", "").startswith("rv1."):
        print("ÉCHEC enregistrement de l'appareil :", st); return 1
    dev, tok = d["id"], d["token"]
    try:
        s, head = open_ws(base, mount, ticket(base, tok))
        if " 101 " not in head.split("\r\n")[0]:
            print("ÉCHEC ouverture (appareil) :", head.split("\r\n")[0]); return 1
        s.settimeout(40)
        # Quelques trames d'abord, puis la base est rétrogradée par l'opérateur.
        frames, end = 0, time.time() + 15
        while time.time() < end and frames < 5:
            op, data = recv_frame(s)
            if op == 2:
                frames += 1
        time.sleep(12)  # première observation de la session par la surveillance des rovers (10 s)
        _, info = call("GET", base + f"/api/v1/bases/{mount}", admin)
        original = (info or {}).get("state") or "active"
        # Le changement d'état régénère la configuration du caster (castercfg::sync) : lent sur un
        # runner chargé. Délai large ; l'essai attend toujours l'événement dans la liaison.
        call("POST", base + f"/api/v1/bases/{mount}/state", admin, {"state": "degraded"}, timeout=60)
        got, texts, end = None, [], time.time() + 40
        try:
            while time.time() < end and not got:
                op, data = recv_frame(s)
                if op == 8:
                    print("ÉCHEC fermeture :", data[2:].decode(errors="replace")); return 1
                if op == 1:
                    e = json.loads(data.decode()).get("event") or {}
                    texts.append(e.get("type"))
                    if e.get("type") == "base_degraded" and e.get("mountpoint") == mount:
                        got = e
        finally:
            call("POST", base + f"/api/v1/bases/{mount}/state", admin, {"state": original}, timeout=60)
        s.close()
        if not got:
            print("ÉCHEC base_degraded non reçu dans la liaison :", texts); return 1
        if "lat" in got or "lon" in got or "position" in json.dumps(got):
            print("ÉCHEC l'événement contient une position :", got); return 1
        print(f"ok {frames} trames RTCM puis événement « {got['type']} » ({got.get('severity')}) poussé en trame texte, sans position")
        return 0
    finally:
        call("DELETE", base + f"/api/v1/rover/devices/{dev}", admin)


def main():
    base, mount = sys.argv[1].rstrip("/"), sys.argv[2]
    if len(sys.argv) > 3 and sys.argv[3] == "--device":
        return device_events(base, mount)
    pos = (float(sys.argv[3]), float(sys.argv[4])) if len(sys.argv) > 4 else None
    tk = ticket(base)
    s, head = open_ws(base, mount, tk)
    if " 101 " not in head.split("\r\n")[0] or "ntrip.v2.rtkc" not in head.lower():
        print("ÉCHEC ouverture :", head.split("\r\n")[0]); return 1
    if pos:
        send_text(s, gga(*pos))
    frames, types, end = 0, set(), time.time() + 20
    while time.time() < end and frames < 30:
        op, data = recv_frame(s)
        if op == 8:
            print("ÉCHEC fermeture :", data[2:].decode(errors="replace")); return 1
        if op != 2:
            continue
        if data[0] != 0xD3 or len(data) != (((data[1] & 3) << 8) | data[2]) + 6 \
                or crc24q(data[:-3]) != int.from_bytes(data[-3:], "big"):
            print("ÉCHEC message binaire qui n'est pas une trame RTCM 3 entière"); return 1
        frames += 1
        types.add((data[3] << 4) | (data[4] >> 4))
    s.close()
    if frames < 5:
        print(f"ÉCHEC seulement {frames} trames"); return 1
    s2, head2 = open_ws(base, mount, tk)
    s2.close()
    if " 401 " not in head2.split("\r\n")[0]:
        print("ÉCHEC ticket réutilisable :", head2.split("\r\n")[0]); return 1
    print(f"ok {frames} trames RTCM entières, types {sorted(types)} ; ticket à usage unique")
    return 0


if __name__ == "__main__":
    sys.exit(main())
