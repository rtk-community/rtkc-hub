# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
# Étape 3 : sources NTRIP 2 en « chunked » aux limites (extensions, casse, tailles invalides ou
# énormes, CRLF manquant, fin et en-têtes de fin) ; ce que reçoit un rover, ce que dit le journal.
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sonde import *
import time
c = Caster("p21", fichiers_banc(**{"caster.yaml": YAML_MIN}), port=26440)
c.start(); P = c.port
B3 = b64("base3", "motdepasse-base3")
n = [1]
def essai(titre, morceaux, attente=0.6):
    n[0] += 2
    s = cnx(P)
    s.sendall(("POST /BASE3 HTTP/1.1\r\nAuthorization: Basic %s\r\nTransfer-Encoding: chunked\r\n\r\n" % B3).encode())
    d0, e0 = lire(s, 0.6, 0.4)
    r = cnx(P); r.sendall(b"GET /BASE3 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n"); lire(r, 0.6, 0.4)
    for m in morceaux:
        try:
            s.sendall(m)
        except OSError as e:
            print("   envoi refusé :", type(e).__name__)
        time.sleep(0.1)
    d, e = lire(r, attente, 0.4)
    ds, es = lire(s, 0.3, 0.2)
    print("### cnx %d (source) / %d (rover) : %s" % (n[0] - 1, n[0], titre))
    print("   source :", d0.split(b"\r\n")[0], "puis", es, esc(ds))
    print("   rover  : %d octets [%s] %s" % (len(d), e, esc(d[:80])))
    s.close(); r.close(); time.sleep(0.3)
tr = trame(1077, 10, 1)   # 16 octets = 0x10
essai("taille avec extension '10;x=y'", [b"10;x=y\r\n" + tr + b"\r\n"])
essai("taille en majuscules et zéros en tête '0010'", [b"0010\r\n" + tr + b"\r\n"])
essai("taille illisible 'zz'", [b"zz\r\n" + tr + b"\r\n"])
essai("CRLF manquant après les données", [b"10\r\n" + tr + b"XX10\r\n" + tr + b"\r\n"])
essai("taille énorme 'ffffffff' puis 16 octets", [b"ffffffff\r\n" + tr])
essai("taille énorme 'ffffffffffffffffff'", [b"ffffffffffffffffff\r\n" + tr])
essai("ligne de taille de 600 octets", [b"0" * 600 + b"10\r\n" + tr + b"\r\n"])
essai("fin '0' puis en-têtes de fin", [b"10\r\n" + tr + b"\r\n0\r\nX-Fin: 1\r\n\r\n"])
essai("taille négative '-10'", [b"-10\r\n" + tr + b"\r\n"])
essai("taille avec espace '10 '", [b"10 \r\n" + tr + b"\r\n"])
essai("LF seuls", [b"10\n" + tr + b"\n10\n" + tr + b"\n"])
essai("trame répartie sur deux morceaux", [b"8\r\n" + tr[:8] + b"\r\n", b"8\r\n" + tr[8:] + b"\r\n"])
essai("morceau de 0x400 octets (plusieurs trames)", [b"400\r\n" + (tr * 64) + b"\r\n"])
c.stop()
print()
print("\n".join(l[24:] for l in c.log().splitlines() if "Reloading" not in l and "listener" not in l))
