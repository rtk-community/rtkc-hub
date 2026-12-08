# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sonde import *
import time, threading
ST = ("STR;BA;a;RTCM 3.3;;2;GPS;N;FRA;45.0;2.0;0;0;g;none;B;N;0;\nSTR;BB;b;RTCM 3.3;;2;GPS;N;FRA;45.0;2.1;0;0;g;none;B;N;0;\n"
      "STR;NEAR;n;RTCM 3.3;;2;GPS;N;FRA;45;2;1;0;g;none;B;N;0;\n")
AUTH = "BA:a:pa\nBB:b:pb\nadmin:admin:adminpw\n"
def essai(nom, extra, port):
    c = Caster("p13" + nom, fichiers_banc(**{"caster.yaml": YAML_MIN + extra, "sourcetable.dat": ST, "source.auth": AUTH}), port=port)
    c.start(); P = c.port
    sa = cnx(P); sa.sendall(b"SOURCE pa /BA\r\n\r\n"); lire(sa, 0.5, 0.3); sa.sendall(trame_1005(45.0, 2.0))
    sb = cnx(P); sb.sendall(b"SOURCE pb /BB\r\n\r\n"); lire(sb, 0.5, 0.3); sb.sendall(trame_1005(45.0, 2.1))
    time.sleep(0.3)
    r = cnx(P); r.sendall(b"GET /NEAR HTTP/1.0\r\nUser-Agent: NTRIP sonde\r\n\r\n"); lire(r, 1, 0.3)
    arret = [False]
    def flux():
        while not arret[0]:
            sa.sendall(trame(1077, 10, 1)); sb.sendall(trame(1077, 10, 2)); time.sleep(0.5)
    th = threading.Thread(target=flux); th.start()
    def base():
        lire(r, 0.6, 0.6)  # vider
        d, e = lire(r, 1.2, None)
        a = d.count(trame(1077, 10, 1)); b = d.count(trame(1077, 10, 2))
        return "BA" if a and not b else ("BB" if b and not a else "?(%d,%d)" % (a, b))
    r.sendall(gga(45.0, 2.0)); time.sleep(1); print(nom, "départ près de BA :", base())
    for lon in [2.0519, 2.0551, 2.06]:
        time.sleep(10.5); r.sendall(gga(45.0, lon)); time.sleep(1)
        print(nom, "lon %.4f :" % lon, base())
    arret[0] = True; th.join()
    r.close(); sa.close(); sb.close(); c.stop()
    print("\n".join(l[24:] for l in c.log().splitlines() if "dist_table" in l or "Switching" in l))
threads = [threading.Thread(target=essai, args=a) for a in [("defaut", "", 25900), ("h100", "hysteresis_m: 100\n", 25910), ("h0", "hysteresis_m: 0\n", 25920)]]
for t in threads: t.start()
for t in threads: t.join()
