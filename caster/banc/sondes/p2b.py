# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sonde import *
import time
BASE = "CAS;h;2101;X;Y;0;FRA;1;2;0.0.0.0;0;http://h/\nSTR;NEAR;n;RTCM 3.3;;2;GPS;N;FRA;46;2;1;0;g;none;B;N;0;\n"
def essai(nom, extra, auth=""):
    c = Caster("p2b", fichiers_banc(**{"caster.yaml": YAML_MIN, "sourcetable.dat": BASE + extra, "source.auth": auth + "admin:admin:adminpw\n"}))
    c.start()
    time.sleep(0.3)
    vivant = c.proc.poll() is None
    print("=== %s : %s" % (nom, "démarré" if vivant else "arrêté, code %s" % c.proc.returncode))
    if vivant:
        d, e = requete(c.port, "GET / HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n")
        print(esc(d.split(b"\r\n\r\n",1)[1]) if b"\r\n\r\n" in d else d)
    c.stop()
    print("  log:", "\n  log: ".join(l[24:] for l in c.log().splitlines() if "listener" not in l and "Reloading" not in l and "connection" not in l.lower()))
    print("  sortie:", c.sortie().strip()[:300])
essai("STR court (4 champs)", "STR;COURT;c;RTCM 3\n")
essai("commentaires CRLF, blancs", "# x\r\n\r\n   \n\t\n")
essai("ligne inconnue FOO", "FOO;bar\n")
essai("str minuscule", "str;MIN;m;RTCM;;2;GPS;N;FRA;46;2;0;0;g;none;B;N;0;\n")
essai("STR précédé d'espaces", "  STR;ESP;m;RTCM;;2;GPS;N;FRA;46;2;0;0;g;none;B;N;0;\n")
essai("lat non numérique", "STR;LATX;m;RTCM;;2;GPS;N;FRA;abc;xyz;0;0;g;none;B;N;0;\n")
essai("STR 18 champs sans ; final", "STR;F18;m;RTCM;;2;GPS;N;FRA;46;2;0;0;g;none;B;N;0\n")
essai("STR 12 champs", "STR;F12;m;RTCM;;2;GPS;N;FRA;46;2;0\n")
essai("STR 11 champs", "STR;F11;m;RTCM;;2;GPS;N;FRA;46;2\n")
essai("STR 10 champs", "STR;F10;m;RTCM;;2;GPS;N;FRA;46\n")
essai("STR 25 champs", "STR;F25;m;RTCM;;2;GPS;N;FRA;46;2;0;0;g;none;B;N;0;a;b;c;d;e;f;g\n")
essai("doublon STR", "STR;D;premier;RTCM;;2;GPS;N;FRA;46;2;0;0;g;none;B;N;0;\nSTR;D;second;RTCM;;2;GPS;N;FRA;46;2;0;0;g;none;B;N;0;\n")
essai("nmea=2", "STR;V2;m;RTCM;;2;GPS;N;FRA;46;2;2;0;g;none;B;N;0;\n")
essai("ligne de 3000 octets", "STR;LONG;" + "x"*3000 + ";RTCM;;2;GPS;N;FRA;46;2;1;0;g;none;B;N;0;\n")
essai("dernière ligne sans fin de ligne", "STR;SANSFIN;s;RTCM;;2;GPS;N;FRA;46;2;1;0;g;none;B;N;0;")
essai("octet nul", "STR;NUL;s\x00x;RTCM;;2;GPS;N;FRA;46;2;1;0;g;none;B;N;0;\n")
essai("mountpoint vide", "STR;;s;RTCM;;2;GPS;N;FRA;46;2;1;0;g;none;B;N;0;\n")
essai("lat 100", "STR;LAT100;s;RTCM;;2;GPS;N;FRA;100;400;1;0;g;none;B;N;0;\n")
