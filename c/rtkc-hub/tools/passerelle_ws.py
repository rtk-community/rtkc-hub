#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Client et faux caster de la passerelle WebSocket des rovers (`GET /api/v1/rover/ntrip/{montage}`),
communs à essai_passerelle_ws.py, essai_appels_sortants.py et essai_rover_ws_limites.py. À part, pour
qu'un essai de `make check` les emploie sans dépendre d'un outil qui sait aussi lancer un autre hub.
Boucle locale seulement."""
import base64
import json
import os
import socket
import threading
import time
import urllib.request

MIO = 1024 * 1024


def crc24q(data):
    crc = 0
    for b in data:
        crc ^= b << 16
        for _ in range(8):
            crc <<= 1
            if crc & 0x1000000:
                crc ^= 0x1864CFB
    return crc & 0xFFFFFF


def trame_rtcm(n=1000):
    """Trame RTCM 3 de n octets de charge (type 1077), CRC juste."""
    charge = bytes([0x43, 0x50]) + os.urandom(n - 2)
    t = bytes([0xD3, (n >> 8) & 3, n & 0xFF]) + charge
    return t + crc24q(t).to_bytes(3, 'big')


class FauxCaster:
    """Caster NTRIP : « ICY 200 OK » puis des trames RTCM sans fin, à chaque client. Compte les
    octets envoyés à chacun."""

    def __init__(self):
        self.ecoute = socket.socket()
        self.ecoute.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.ecoute.bind(('127.0.0.1', 0))
        self.ecoute.listen(64)
        self.port = self.ecoute.getsockname()[1]
        self.envoye = []
        self.fin = False
        self.bloc = b''.join(trame_rtcm() for _ in range(64))
        threading.Thread(target=self._accepter, daemon=True).start()

    def _accepter(self):
        while not self.fin:
            try:
                s, _ = self.ecoute.accept()
            except OSError:
                return
            i = len(self.envoye)
            self.envoye.append(0)
            threading.Thread(target=self._servir, args=(s, i), daemon=True).start()

    def _servir(self, s, i):
        try:
            s.settimeout(30)
            tete = b''
            while b'\r\n\r\n' not in tete:
                x = s.recv(4096)
                if not x:
                    return
                tete += x
            s.sendall(b'ICY 200 OK\r\n')
            while not self.fin:
                self.envoye[i] += s.send(self.bloc)
        except OSError:
            pass
        finally:
            s.close()

    def arreter(self):
        self.fin = True
        self.ecoute.close()


def ticket(port):
    r = urllib.request.Request(f'http://127.0.0.1:{port}/api/v1/rover/ws-ticket', method='POST', data=b'')
    return json.load(urllib.request.urlopen(r, timeout=10))['ticket']


def ouvrir(port, lire):
    s = socket.socket()
    if not lire:
        s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4096)
    s.settimeout(10)
    s.connect(('127.0.0.1', port))
    cle = base64.b64encode(os.urandom(16)).decode()
    s.sendall((f'GET /api/v1/rover/ntrip/MP01?ticket={ticket(port)} HTTP/1.1\r\nHost: 127.0.0.1:{port}\r\n'
               f'Upgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: {cle}\r\n'
               f'Sec-WebSocket-Version: 13\r\nSec-WebSocket-Protocol: ntrip.v2.rtkc\r\n\r\n').encode())
    rep = b''
    while b'\r\n\r\n' not in rep:
        x = s.recv(1 if not lire else 4096)
        if not x:
            break
        rep += x
    return s, rep


def trames_lues(s, reste, duree):
    """Lit les trames WebSocket pendant `duree` s : (nombre de trames binaires, RTCM entières)."""
    s.settimeout(0.5)
    data = reste
    fin = time.monotonic() + duree
    while time.monotonic() < fin and len(data) < 4 * MIO:
        try:
            x = s.recv(65536)
        except socket.timeout:
            continue
        if not x:
            break
        data += x
    n = entieres = 0
    i = 0
    while i + 2 <= len(data):
        op, l = data[i] & 15, data[i + 1] & 127
        j = i + 2
        if l == 126:
            l = int.from_bytes(data[j:j + 2], 'big')
            j += 2
        elif l == 127:
            l = int.from_bytes(data[j:j + 8], 'big')
            j += 8
        if j + l > len(data):
            break
        c = data[j:j + l]
        if op == 2:
            n += 1
            if len(c) >= 6 and c[0] == 0xD3 and crc24q(c[:-3]) == int.from_bytes(c[-3:], 'big'):
                entieres += 1
        i = j + l
    return n, entieres
