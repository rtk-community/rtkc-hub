# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sonde import *
import time, threading, subprocess
MAXW = float(sys.argv[1]) if len(sys.argv) > 1 else 70
c = Caster("p5", fichiers_banc(**{"caster.yaml": YAML_MIN}))
c.start(); P = c.port
t0 = time.monotonic()
res = {}
def muet():
    s = cnx(P); d, e = lire(s, MAXW); res["connexion muette"] = (round(time.monotonic()-t0,1), e, d)
def requete_partielle():
    s = cnx(P); s.sendall(b"GET / HTTP/1.1\r\n"); d, e = lire(s, MAXW); res["requête partielle"] = (round(time.monotonic()-t0,1), e, d[:40])
def source_muette():
    s = cnx(P); s.sendall(b"SOURCE motdepasse-base2 /BASE2\r\n\r\n"); d, e = lire(s, MAXW); res["source muette"] = (round(time.monotonic()-t0,1), e, d)
def source_puis_client():
    s = cnx(P); s.sendall(b"SOURCE motdepasse-base3 /BASE3\r\n\r\n"); lire(s, 0.5, 0.4)
    # source qui envoie une trame par seconde à... personne ; client qui ne reçoit rien car filtré? on teste client sans données
    cl = cnx(P); cl.sendall(b"GET /BASE3 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n")
    d, e = lire(cl, MAXW); res["client sans données (source muette)"] = (round(time.monotonic()-t0,1), e, len(d))
    res["source BASE3"] = (lire(s, 0.1)[1],)
ths = [threading.Thread(target=f) for f in (muet, requete_partielle, source_muette, source_puis_client)]
for t in ths: t.start()
time.sleep(1)
print(subprocess.run(["ss", "-ltnm", "sport", "= :%d" % P], capture_output=True, text=True).stdout)
print(subprocess.run(["ss", "-tnmi", "sport", "= :%d" % P], capture_output=True, text=True).stdout[:3000])
for t in ths: t.join()
for k, v in res.items(): print(k, v)
c.stop()
print("\n".join(l[24:] for l in c.log().splitlines() if "Reloading" not in l and "New conn" not in l))
