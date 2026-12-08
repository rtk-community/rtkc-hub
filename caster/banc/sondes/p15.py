# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sonde import *
import time, json
c = Caster("p15", fichiers_banc(**{"caster.yaml": YAML_MIN}), port=26000)
c.start(); P = c.port
s1 = cnx(P); s1.sendall(b"SOURCE motdepasse-base1 /BASE1\r\n\r\n"); print("s1", lire(s1, 0.5, 0.3)); s1.sendall(trame_1005(48.85, 2.35))
s2 = cnx(P); s2.sendall(b"SOURCE motdepasse-base2 /BASE2\r\n\r\n"); lire(s2, 0.5, 0.3); s2.sendall(trame_1005(45.76, 4.84))
time.sleep(0.3)
def q(t, r, delai=2, calme=0.8):
    d, e = requete(P, r, delai, calme); montrer(t, r, d, e)
q("v1 : deuxième source sur BASE1", "SOURCE motdepasse-base1 /BASE1\r\n\r\n")
q("v1 : SOURCE sans barre", "SOURCE motdepasse-base3 BASE3\r\n\r\n")
q("v1 : SOURCE avec HTTP/1.0 à la fin ?", "SOURCE motdepasse-base3 /BASE3 HTTP/1.0\r\n\r\n")
q("v2 POST sans Ntrip-Version", "POST /BASE3 HTTP/1.1\r\nAuthorization: Basic %s\r\n\r\n" % b64("base3","motdepasse-base3"))
q("v2 POST HTTP/1.0", "POST /SSR1 HTTP/1.0\r\nNtrip-Version: Ntrip/2.0\r\nAuthorization: Basic %s\r\n\r\n" % b64("ssr1","motdepasse-ssr1"))
q("GET NEAR v2 sans GGA", "GET /NEAR HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n")
# Ntrip-GGA
g = gga(48.86, 2.36).decode().strip()
r = cnx(P); req = "GET /NEAR HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\nNtrip-GGA: %s\r\n\r\n" % g
r.sendall(req.encode()); d, e = lire(r, 1, 0.5); montrer("GET NEAR avec Ntrip-GGA", req, d, e)
time.sleep(0.5); s1.sendall(trame(1077, 10, 1)); s2.sendall(trame(1077, 10, 2)); d, e = lire(r, 1, 0.5)
print("  données reçues après Ntrip-GGA :", "BASE1" if trame(1077,10,1) in d else "", "BASE2" if trame(1077,10,2) in d else "", len(d))
d2, _ = requete(P+1, "GET /adm/api/v1/net?user=admin&password=adminpw-banc HTTP/1.1\r\n\r\n")
j = json.loads(d2.split(b"\r\n\r\n",1)[1])
for k, v in j.items():
    if v.get("mountpoint") == "NEAR": print("  net:", json.dumps(v)[:400])
r.close()
# GGA envoyée dans le flux d'un rover sur une base nommée
r = cnx(P); r.sendall(b"GET /BASE1 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n"); lire(r, 1, 0.4); r.sendall(gga(48.0, 2.0)); time.sleep(0.3)
d2, _ = requete(P+1, "GET /adm/api/v1/net?user=admin&password=adminpw-banc HTTP/1.1\r\n\r\n")
j = json.loads(d2.split(b"\r\n\r\n",1)[1])
for k, v in j.items():
    if v.get("type") == "client": print("  net client BASE1 + GGA:", json.dumps(v)[:500])
r.close()
s1.close(); s2.close(); c.stop()
print(c.log("access.log"))
