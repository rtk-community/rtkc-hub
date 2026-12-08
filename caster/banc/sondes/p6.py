# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sonde import *
import time, threading
MAXW = float(sys.argv[2]); extra = sys.argv[3].replace("\\n", "\n"); nom = sys.argv[1]; port = int(sys.argv[4])
c = Caster(nom, fichiers_banc(**{"caster.yaml": YAML_MIN + extra}), port=port)
c.start(); P = c.port
t0 = time.monotonic(); res = {}
def muet():
    s = cnx(P); d, e = lire(s, MAXW); res["connexion muette"] = (round(time.monotonic()-t0,1), e)
def source_muette():
    s = cnx(P); s.sendall(b"SOURCE motdepasse-base2 /BASE2\r\n\r\n"); d, e = lire(s, MAXW); res["source muette"] = (round(time.monotonic()-t0,1), e)
def client_inactif():
    s = cnx(P); s.sendall(b"SOURCE motdepasse-base3 /BASE3\r\n\r\n"); lire(s, 0.5, 0.4)
    cl = cnx(P); cl.sendall(b"GET /BASE3 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n")
    d, e = lire(cl, MAXW); res["client sans données"] = (round(time.monotonic()-t0,1), e)
def source_bavarde_client_inactif():
    # source qui envoie en continu, client qui ne lit jamais : file d'attente
    s = cnx(P); s.sendall(b"SOURCE motdepasse-base1 /BASE1\r\n\r\n"); lire(s, 0.5, 0.4)
    cl = cnx(P); cl.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4096); cl.sendall(b"GET /BASE1 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n")
    fin = time.monotonic() + MAXW; envoye = 0
    while time.monotonic() < fin:
        try:
            s.sendall(trame(1077, 1000)); envoye += 1006
        except OSError:
            break
        time.sleep(0.01)
        try:
            cl.setblocking(False); x = cl.recv(1, socket.MSG_PEEK)
            if x == b"": break
        except BlockingIOError: pass
        except OSError: break
        finally: cl.setblocking(True)
    res["client lent"] = (round(time.monotonic()-t0,1), "envoyé %d" % envoye)
ths = [threading.Thread(target=f) for f in (muet, source_muette, client_inactif, source_bavarde_client_inactif)]
for t in ths: t.start()
for t in ths: t.join()
for k, v in sorted(res.items()): print(k, v)
c.stop()
print("\n".join(l[24:] for l in c.log().splitlines() if "Reloading" not in l and "New conn" not in l))
