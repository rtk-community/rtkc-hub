#!/usr/bin/env python3
"""Graines de la cible libFuzzer rv_reseau, écrites dans le dossier donné (build-fuzz/…, hors de
Git) : une entrée valide par porte (premier octet), pour que le fuzzeur parte de la profondeur
du protocole plutôt que de la reconnaissance de « GET ».

    graines_reseau.py DOSSIER
"""

import os
import sys

WS = (b"GET /api/v1/stream HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: upgrade\r\nUpgrade: websocket\r\n"
      b"Sec-WebSocket-Version: 13\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n"
      b"\x81\x85abcd" + bytes(x ^ k for x, k in zip(b"HELLO", b"abcda")) + b"\x89\x80abcd\x88\x80abcd")
EPOQUE = (b"$GNGGA,123500.00,4850.14800,N,00220.18400,E,4,12,0.58,67.012,M,46.123,M,1.0,0042*5C\r\n"
          b"$GNRMC,123500.00,A,4850.14800,N,00220.18400,E,0.012,,021126,,,R,V*0E\r\n"
          b"\xb5\x62\x01\x07\x00\x00\x08\x19"
          b"\xd3\x00\x06CP\x01\x02\x03\x04\xd1\xebu")
CORPS_HUB = b'{"last_seq":8,"retention_days":7,"events":[{"seq":8,"type":"rover.message","data":{"texte":"x"}}]}'
GRAINES = {
    "api-status": b"\x00GET /api/v1/status HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\nGET /api/v1/position HTTP/1.1\r\nHost: 127.0.0.1\r\nOrigin: http://x\r\n\r\n",
    "api-ws": b"\x00" + WS,
    "api-post": b"\x00POST /api/v1/status HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 2\r\n\r\n{}",
    "caster-v2": b"\x01HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nContent-Type: gnss/data\r\n\r\n"
                 b"b\r\n\xd3\x00\x06CP\x01\x02\x03\x04\xd1\xebu\r\n0\r\n\r\n",
    "caster-v1": b"\x01ICY 200 OK\r\n\r\n\xd3\x00\x06CP\x01\x02\x03\x04\xd1\xebu",
    "caster-st": b"\x01SOURCETABLE 200 OK\r\n\r\nENDSOURCETABLE\r\n",
    "local": b"\x02GET /ROVER HTTP/1.0\r\nUser-Agent: NTRIP x\r\nAuthorization: Basic dTpwdw==\r\n\r\n",
    "local-st": b"\x02GET / HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n",
    "gpsd": b'\x03?WATCH={"enable":true,"json":true,"nmea":true};?POLL;?DEVICES;?VERSION;\n',
    "recepteur": b"\x04" + EPOQUE,
    "source": b"\x05HTTP/1.1 200 OK\r\n\r\n",
    "hub": b"\x06HTTP/1.1 200 OK\r\ncontent-type: application/json\r\ncontent-length: "
           + str(len(CORPS_HUB)).encode() + b"\r\n\r\n" + CORPS_HUB,
    "hub-blocs": b"\x06HTTP/1.1 503 Service Unavailable\r\nretry-after: 1\r\ntransfer-encoding: chunked\r\n\r\n2\r\n{}\r\n0\r\n\r\n",
}

d = sys.argv[1]
os.makedirs(d, exist_ok=True)
for nom, b in GRAINES.items():
    with open(os.path.join(d, nom), "wb") as f:
        f.write(b)
