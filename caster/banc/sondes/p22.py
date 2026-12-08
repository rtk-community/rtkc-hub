# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
# Étape 3 : adresse du client derrière un mandataire (X-Forwarded-For en liste, mandataire non
# fiable, ligne PROXY d'un pair non fiable, PROXY TCP6, ligne PROXY tronquée) ; quota compté sur
# quelle adresse ; journaux.
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sonde import *
import time
Y = YAML_MIN.replace("  - port: @ADMPORT@\n    ip: 127.0.0.1\n",
                     "  - port: @ADMPORT@\n    ip: 127.0.0.1\n    proxy_protocol: true\n")
Y += 'trusted_http_proxy: [ "127.0.0.1" ]\ntrusted_http_ip_header: "X-Forwarded-For"\n'
c = Caster("p22", fichiers_banc(**{"caster.yaml": Y, "blocklist": "0.0.0.0/0 -1\n127.0.0.9 0\n192.0.2.5 1\n"}), port=26460)
c.start(); P = c.port
n = [1]
def q(t, r, port=P, src=None):
    n[0] += 1
    d, e = requete(port, r, 2.5, 0.8, src)
    print("### cnx %d : %s -> [%s] %s" % (n[0], t, e, esc(d.split(b"\r\n")[0])))
q("XFF liste '127.0.0.9, 10.0.0.1'", "GET / HTTP/1.1\r\nX-Forwarded-For: 127.0.0.9, 10.0.0.1\r\n\r\n")
q("XFF liste '10.0.0.1, 127.0.0.9'", "GET / HTTP/1.1\r\nX-Forwarded-For: 10.0.0.1, 127.0.0.9\r\n\r\n")
q("XFF illisible", "GET / HTTP/1.1\r\nX-Forwarded-For: pas-une-adresse\r\n\r\n")
q("XFF d'un pair non fiable (127.0.0.2)", "GET / HTTP/1.1\r\nX-Forwarded-For: 127.0.0.9\r\n\r\n", src="127.0.0.2")
q("XFF en minuscules", "GET / HTTP/1.1\r\nx-forwarded-for: 127.0.0.9\r\n\r\n")
q("XFF deux fois (10.0.0.1 puis 127.0.0.9)", "GET / HTTP/1.1\r\nX-Forwarded-For: 10.0.0.1\r\nX-Forwarded-For: 127.0.0.9\r\n\r\n")
q("PROXY d'un pair non fiable (127.0.0.2)", "PROXY TCP4 192.0.2.10 127.0.0.1 40000 2101\r\nGET / HTTP/1.0\r\n\r\n", port=P + 1, src="127.0.0.2")
q("PROXY TCP6", "PROXY TCP6 2001:db8::1 ::1 40000 2101\r\nGET / HTTP/1.0\r\n\r\n", port=P + 1)
q("PROXY TCP4 adresse bloquée 127.0.0.9", "PROXY TCP4 127.0.0.9 127.0.0.1 40000 2101\r\nGET / HTTP/1.0\r\n\r\n", port=P + 1)
q("PROXY TCP4 trop peu de champs", "PROXY TCP4 192.0.2.10 127.0.0.1 40000\r\nGET / HTTP/1.0\r\n\r\n", port=P + 1)
q("PROXY TCP4 port invalide", "PROXY TCP4 192.0.2.10 127.0.0.1 abc 2101\r\nGET / HTTP/1.0\r\n\r\n", port=P + 1)
q("PROXY TCP4 puis XFF", "PROXY TCP4 192.0.2.10 127.0.0.1 40000 2101\r\nGET / HTTP/1.1\r\nX-Forwarded-For: 127.0.0.9\r\n\r\n", port=P + 1)
q("PROXY en minuscules", "proxy TCP4 192.0.2.10 127.0.0.1 40000 2101\r\nGET / HTTP/1.0\r\n\r\n", port=P + 1)
# quota 1 pour 192.0.2.5 via XFF : deux connexions simultanées
n[0] += 1; a = cnx(P); a.sendall(b"GET /NEAR HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\nX-Forwarded-For: 192.0.2.5\r\n\r\n")
da, ea = lire(a, 0.6, 0.4); print("### cnx %d : XFF 192.0.2.5 (quota 1), première -> %s" % (n[0], esc(da.split(b"\r\n")[0])))
q("XFF 192.0.2.5, deuxième simultanée", "GET / HTTP/1.1\r\nX-Forwarded-For: 192.0.2.5\r\n\r\n")
a.close(); time.sleep(0.3)
c.stop()
print()
print("\n".join(l[24:] for l in c.log("access.log").splitlines()))
print()
print("\n".join(l[24:] for l in c.log().splitlines() if "Reloading" not in l))
