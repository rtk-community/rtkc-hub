# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sonde import *
import subprocess
def code(P, req):
    d, e = requete(P, req, 2, 1.0)
    return d.split(b"\r\n")[0].decode(errors="replace") or "(rien, %s)" % e
for nom, extra in [("défauts", ""), ("http_header_max_size 512", "http_header_max_size: 512\n"), ("http_content_length_max 200", "http_content_length_max: 200\n")]:
    c = Caster("p9", fichiers_banc(**{"caster.yaml": YAML_MIN + extra}), port=25500)
    c.start(); P = c.port
    print("=====", nom)
    # seuil sur la longueur d'une ligne d'en-tête
    def ok_ligne(n):
        r = "GET / HTTP/1.1\r\nX: " + "a"*n + "\r\nNtrip-Version: Ntrip/2.0\r\n\r\n"
        return code(P, r)
    lo, hi = 0, 200000
    print("  X: 100000 ->", ok_ligne(100000))
    if "431" in ok_ligne(hi) or "400" in ok_ligne(hi) or "rien" in ok_ligne(hi):
        while hi - lo > 1:
            m = (lo + hi) // 2
            if ok_ligne(m).startswith("HTTP/1.1 200"): lo = m
            else: hi = m
        print("  plus longue valeur acceptée :", lo, "; refus à", hi, "->", ok_ligne(hi))
    # plusieurs en-têtes courts : total
    def ok_multi(k):
        r = "GET / HTTP/1.1\r\n" + "".join("X%d: %s\r\n" % (i, "b"*50) for i in range(k)) + "Ntrip-Version: Ntrip/2.0\r\n\r\n"
        return code(P, r)
    lo, hi = 0, 4000
    while hi - lo > 1:
        m = (lo + hi) // 2
        if ok_multi(m).startswith("HTTP/1.1 200"): lo = m
        else: hi = m
    print("  en-têtes de 56 octets : %d acceptés, %d -> %s" % (lo, hi, ok_multi(hi)))
    # ligne de requête longue
    def ok_url(n):
        return code(P, "GET /" + "u"*n + " HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n")
    lo, hi = 0, 200000
    if not ok_url(hi).startswith("HTTP/1.1 404"):
        while hi - lo > 1:
            m = (lo + hi) // 2
            if ok_url(m).startswith("HTTP/1.1 404"): lo = m
            else: hi = m
        print("  ligne de requête : chemin de %d accepté, %d -> %s" % (lo, hi, ok_url(hi)))
    # Content-Length
    for n in [0, 1, 199, 200, 201, 10000, 1000000, 10**9, 10**12, -1]:
        r = "POST /BASE1 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\nAuthorization: Basic %s\r\nContent-Length: %d\r\n\r\n" % (b64("base1","motdepasse-base1"), n)
        print("  POST Content-Length %d -> %s" % (n, code(P, r)))
    for n in [0, 201, 10**9]:
        r = "GET / HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\nContent-Length: %d\r\n\r\n" % n
        print("  GET / Content-Length %d -> %s" % (n, code(P, r)))
    # backlog_socket : SO_SNDBUF d'un client abonné
    s = cnx(P); s.sendall(b"SOURCE motdepasse-base1 /BASE1\r\n\r\n"); lire(s, 0.5, 0.3)
    cl = cnx(P); cl.sendall(b"GET /BASE1 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n"); lire(cl, 0.5, 0.3)
    lp = cl.getsockname()[1]
    out = subprocess.run(["ss", "-tnm", "dport", "= :%d" % lp], capture_output=True, text=True).stdout
    print("  ss client abonné:", re.findall(r"tb\d+", out))
    s.close(); cl.close()
    c.stop()
    print("  log:", " | ".join(l[24:] for l in c.log().splitlines() if "ength" in l or "eader" in l or "exceeds" in l)[:300])
