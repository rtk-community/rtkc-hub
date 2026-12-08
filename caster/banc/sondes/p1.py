# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sonde import *
import time
c = Caster("p1", fichiers_banc(**{"caster.yaml": YAML_MIN}))
c.start()
P = c.port
# source BASE1 vivante
s = cnx(P); s.sendall(b"SOURCE motdepasse-base1 /BASE1\r\n\r\n"); print(lire(s, 1, 0.5)); s.sendall(trame_1005(48.85, 2.35)); time.sleep(0.3)
cas = [
 ("v1 UA NTRIP HTTP/1.1 sans Ntrip-Version", "GET / HTTP/1.1\r\nUser-Agent: NTRIP x\r\n\r\n"),
 ("UA ntrip minuscule HTTP/1.0", "GET / HTTP/1.0\r\nUser-Agent: ntrip x\r\n\r\n"),
 ("UA NTRIPClient", "GET / HTTP/1.0\r\nUser-Agent: NTRIPClient\r\n\r\n"),
 ("UA NTRIP + Ntrip-Version 2 HTTP/1.0", "GET / HTTP/1.0\r\nUser-Agent: NTRIP x\r\nNtrip-Version: Ntrip/2.0\r\n\r\n"),
 ("pas d'UA, Ntrip-Version 1.0", "GET / HTTP/1.0\r\nNtrip-Version: Ntrip/1.0\r\n\r\n"),
 ("GET /BASE1 HTTP/1.1 UA NTRIP sans version", "GET /BASE1 HTTP/1.1\r\nUser-Agent: NTRIP x\r\n\r\n"),
 ("GET /INCONNU HTTP/1.0 sans UA", "GET /INCONNU HTTP/1.0\r\n\r\n"),
 ("GET /INCONNU HTTP/1.1 sans version UA NTRIP", "GET /INCONNU HTTP/1.1\r\nUser-Agent: NTRIP x\r\n\r\n"),
 ("HEAD /", "HEAD / HTTP/1.1\r\nHost: x\r\nNtrip-Version: Ntrip/2.0\r\n\r\n"),
 ("GET /BASE1 HTTP/1.1 Ntrip-Version 2 Connection keep-alive", "GET /BASE1 HTTP/1.1\r\nHost: x\r\nNtrip-Version: Ntrip/2.0\r\nConnection: keep-alive\r\n\r\n"),
 ("GET /?x=1", "GET /?x=1 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n"),
 ("GET /BASE1?x=1", "GET /BASE1?x=1 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n"),
 ("GET /base1 casse", "GET /base1 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n"),
 ("GET BASE1 sans barre", "GET BASE1 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n"),
 ("LF seuls", "GET / HTTP/1.0\nUser-Agent: NTRIP x\n\n"),
 ("OPTIONS", "OPTIONS / HTTP/1.1\r\n\r\n"),
 ("PUT", "PUT /BASE1 HTTP/1.1\r\n\r\n"),
 ("SOURCE sans espace mot de passe", "SOURCE /BASE1\r\n\r\n"),
 ("GET /BASE1 v1 avec Authorization", "GET /BASE1 HTTP/1.0\r\nUser-Agent: NTRIP x\r\nAuthorization: Basic " + b64("x","y") + "\r\n\r\n"),
]
for t, r in cas:
    d, e = requete(P, r, delai=2, calme=0.8)
    montrer(t, r, d, e)
s.close()
c.stop()
print(c.log("access.log"))
print(c.log())
