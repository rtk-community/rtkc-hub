# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
# Étape 3 : identifiants des sources NTRIP 2 aux limites (point de montage hors sourcetable,
# joker, Authorization en double, schéma en minuscules, Basic sans « : ») ; SOURCE avec
# Transfer-Encoding: chunked ; journaux.
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sonde import *
import time
AUTH = ("BASE1:base1:motdepasse-base1\nBASE2:base2:motdepasse-base2\nBASE3:base3:motdepasse-base3\n"
        "NOSTR:nostr:pwn\n*:joker:pwj\nadmin:admin:adminpw-banc\n")
c = Caster("p23", fichiers_banc(**{"caster.yaml": YAML_MIN, "source.auth": AUTH}), port=26480)
c.start(); P = c.port
n = [1]
def q(t, r, calme=0.8):
    n[0] += 1
    s = cnx(P); s.sendall(r.encode("latin-1")); d, e = lire(s, 1.5, calme)
    print("### cnx %d : %s -> [%s] %s" % (n[0], t, e, esc(d.split(b"\r\n")[0])))
    return s
q("POST NOSTR (source.auth, pas dans la sourcetable)", "POST /NOSTR HTTP/1.1\r\nAuthorization: Basic %s\r\n\r\n" % b64("nostr", "pwn")).close()
q("POST JOKER1 par le joker", "POST /JOKER1 HTTP/1.1\r\nAuthorization: Basic %s\r\n\r\n" % b64("x", "pwj")).close()
time.sleep(0.2)
q("SOURCE NOSTR", "SOURCE pwn /NOSTR\r\n\r\n").close()
q("POST BASE1 Authorization en double (faux puis bon)", "POST /BASE1 HTTP/1.1\r\nAuthorization: Basic %s\r\nAuthorization: Basic %s\r\n\r\n" % (b64("base1", "faux"), b64("base1", "motdepasse-base1"))).close()
time.sleep(0.2)
q("POST BASE1 Authorization en double (bon puis faux)", "POST /BASE1 HTTP/1.1\r\nAuthorization: Basic %s\r\nAuthorization: Basic %s\r\n\r\n" % (b64("base1", "motdepasse-base1"), b64("base1", "faux"))).close()
time.sleep(0.2)
q("POST BASE1 schéma 'basic' en minuscules", "POST /BASE1 HTTP/1.1\r\nAuthorization: basic %s\r\n\r\n" % b64("base1", "motdepasse-base1")).close()
time.sleep(0.2)
q("POST BASE1 Basic sans deux-points", "POST /BASE1 HTTP/1.1\r\nAuthorization: Basic %s\r\n\r\n" % base64.b64encode(b"motdepasse-base1").decode()).close()
q("POST BASE1 Basic sans remplissage", "POST /BASE1 HTTP/1.1\r\nAuthorization: Basic %s\r\n\r\n" % b64("base1", "motdepasse-base1").rstrip("=")).close()
time.sleep(0.2)
q("POST BASE1 sans barre", "POST BASE1 HTTP/1.1\r\nAuthorization: Basic %s\r\n\r\n" % b64("base1", "motdepasse-base1")).close()
time.sleep(0.2)
# SOURCE avec Transfer-Encoding: chunked : le corps est-il décodé ?
s = q("SOURCE BASE2 avec Transfer-Encoding: chunked", "SOURCE motdepasse-base2 /BASE2\r\nTransfer-Encoding: chunked\r\n\r\n")
n[0] += 1
r = cnx(P); r.sendall(b"GET /BASE2 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n"); lire(r, 0.6, 0.4)
tr = trame(1077, 16, 1)
s.sendall(b"16\r\n" + tr + b"\r\n"); d, e = lire(r, 0.8, 0.4)
print("   rover reçoit %d octets : %s" % (len(d), "corps décodé" if d == tr else "octets bruts" if d.startswith(b"16\r\n") else esc(d)))
s.close(); r.close(); time.sleep(0.3)
c.stop()
print()
print("\n".join(l[24:] for l in c.log("access.log").splitlines()))
print()
print("\n".join(l[24:] for l in c.log().splitlines() if "Reloading" not in l))
