# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sonde import *
import time, json, threading
# 1) amont simulé : capture la requête de sourcetable du caster aval
UP = 25790
srv = socket.socket(); srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1); srv.bind(("127.0.0.1", UP)); srv.listen(8)
captures = []
TABLE = (b"CAS;amont;2101;X;Y;0;FRA;1;2;0.0.0.0;0;http://a/\r\nNET;AMONT;A;B;N;u;u;e;none\r\n"
         b"STR;AM1;amont1;RTCM 3.3;;2;GPS;A;FRA;44.00;1.00;0;0;g;none;B;N;0;\r\n"
         b"STR;AM2;amont2;RTCM 3.3;;2;GPS;A;FRA;44.50;1.50;0;0;g;none;B;N;0;\r\n"
         b"STR;BASE1;doublon amont;RTCM 3.3;;2;GPS;A;FRA;40.0;1.0;0;0;g;none;B;N;0;\r\n"
         b"STR;NEARUP;virtuel amont;RTCM 3.3;;2;GPS;A;FRA;44.0;1.0;1;0;g;none;B;N;0;\r\n"
         b"ENDSOURCETABLE\r\n")
def serveur():
    srv.settimeout(1)
    fin = time.monotonic() + 40
    while time.monotonic() < fin:
        try:
            s, a = srv.accept()
        except socket.timeout:
            continue
        s.settimeout(2)
        d = b""
        try:
            while b"\r\n\r\n" not in d:
                x = s.recv(4096)
                if not x: break
                d += x
        except socket.timeout:
            pass
        captures.append((round(time.monotonic() - t0, 1), d))
        if d.startswith(b"GET / "):
            s.sendall(b"SOURCETABLE 200 OK\r\nContent-Type: text/plain\r\nContent-Length: %d\r\n\r\n" % len(TABLE) + TABLE)
            s.close()
        else:
            s.sendall(b"ICY 200 OK\r\n\r\n" + trame(1077, 20)); time.sleep(0.5); s.close()
t0 = time.monotonic()
th = threading.Thread(target=serveur); th.start()
FILTRE = json.dumps({"sources": {"*": {"action": "drop"}, "AM1": {"user": "fu", "password": "fp-filtre", "action": "keep"}, "AM2": {"action": "keep"}, "BASE1": {"action": "keep"}}})
y = YAML_MIN + "proxy:\n  - host: 127.0.0.1\n    port: %d\n    table_refresh_delay: 5\n" % UP
for nom, yy, extra in [("sans filtre", y, {}), ("avec filtre", y + "    filter_file: filtre.json\n", {"filtre.json": FILTRE})]:
    captures.clear()
    f = fichiers_banc(**{"caster.yaml": yy, "host.auth": "127.0.0.1:hu:hp-hote\n"}); f.update(extra)
    c = Caster("p11", f, port=25710)
    c.start(); P = c.port
    s = cnx(P); s.sendall(b"SOURCE motdepasse-base1 /BASE1\r\n\r\n"); lire(s, 0.5, 0.3); s.sendall(trame_1005(48.85, 2.35))
    time.sleep(1.5)
    print("=====", nom)
    d, e = requete(P, "GET / HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n"); print(esc(d.split(b"\r\n\r\n",1)[1]))
    d, e = requete(P+1, "GET /adm/api/v1/sourcetables?user=admin&password=adminpw-banc HTTP/1.1\r\n\r\n")
    j = json.loads(d.split(b"\r\n\r\n",1)[1]); print(json.dumps(j, indent=1)[:2500])
    for m in ["AM1", "AM2", "NEARUP"]:
        r = "GET /%s HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n" % m
        cl = cnx(P); cl.sendall(r.encode()); dd, ee = lire(cl, 2, 1.0); print("client", m, "->", dd.split(b"\r\n")[0], len(dd)); cl.close()
    time.sleep(6.5)
    s.close(); c.stop()
    for t, d in captures: print("capturé à %.1f s :" % t); print(esc(d))
    print("\n".join(l[24:] for l in c.log().splitlines() if "New conn" not in l and "closed (EOF)" not in l and "listener" not in l))
th.join()
