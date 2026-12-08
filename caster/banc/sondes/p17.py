# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sonde import *
import time, signal
BASE = "STR;NEAR;n;RTCM 3.3;;2;GPS;N;FRA;46;2;1;0;g;none;B;N;0;\n"
def essai(nom, extra):
    c = Caster("p17", fichiers_banc(**{"caster.yaml": YAML_MIN, "sourcetable.dat": BASE + extra}), port=26200)
    c.start(attendre=False); time.sleep(0.8)
    viv = c.proc.poll() is None
    if viv:
        d, e = requete(c.port, "GET / HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n"); corps = esc(d.split(b"\r\n\r\n",1)[1]).replace("\n", " ")
    c.stop()
    print("=== %s : %s" % (nom, ("démarré ; " + corps) if viv else "arrêté ; " + " | ".join(l[24:] for l in c.log().splitlines() if "parse" in l)))
essai("nmea x", "STR;NX;m;RTCM;;2;GPS;N;FRA;46;2;x;0;g;none;B;N;0;\n")
essai("nmea vide", "STR;NV;m;RTCM;;2;GPS;N;FRA;46;2;;0;g;none;B;N;0;\n")
essai("nmea -1", "STR;NM;m;RTCM;;2;GPS;N;FRA;46;2;-1;0;g;none;B;N;0;\n")
essai("nmea 1x", "STR;N1X;m;RTCM;;2;GPS;N;FRA;46;2;1x;0;g;none;B;N;0;\n")
essai("lat 48.85x", "STR;LX;m;RTCM;;2;GPS;N;FRA;48.85x;2;0;0;g;none;B;N;0;\n")
essai("lat vide", "STR;LV;m;RTCM;;2;GPS;N;FRA;;2;0;0;g;none;B;N;0;\n")
essai("lat 1e1", "STR;LE;m;RTCM;;2;GPS;N;FRA;1e1;2;1;0;g;none;B;N;0;\n")
essai("lat nan", "STR;LN;m;RTCM;;2;GPS;N;FRA;nan;2;1;0;g;none;B;N;0;\n")
essai("lat virgule", "STR;LC;m;RTCM;;2;GPS;N;FRA;48,85;2;1;0;g;none;B;N;0;\n")
essai("solution x", "STR;SX;m;RTCM;;2;GPS;N;FRA;46;2;1;x;g;none;B;N;0;\n")
essai("bitrate x", "STR;BX;m;RTCM;;2;GPS;N;FRA;46;2;1;0;g;none;B;N;x;\n")
essai("carrier x", "STR;CX;m;RTCM;;x;GPS;N;FRA;46;2;1;0;g;none;B;N;0;\n")
essai("CAS court", "CAS;x\n")
essai("NET court", "NET;x\n")
essai("STR avec CR au milieu", "STR;CR;m\rx;RTCM;;2;GPS;N;FRA;46;2;1;0;g;none;B;N;0;\n")
essai("STR mountpoint espace", "STR;A B;m;RTCM;;2;GPS;N;FRA;46;2;1;0;g;none;B;N;0;\n")
essai("STR mountpoint 200 car", "STR;" + "M"*200 + ";m;RTCM;;2;GPS;N;FRA;46;2;1;0;g;none;B;N;0;\n")
essai("ENDSOURCETABLE dans le fichier", "ENDSOURCETABLE\n")
essai("fichier vide", "") if False else None
# rechargement : sourcetable invalide au SIGHUP
c = Caster("p17r", fichiers_banc(**{"caster.yaml": YAML_MIN, "sourcetable.dat": BASE}), port=26210); c.start()
(c.dir / "sourcetable.dat").write_text(BASE + "STR;COURT\n"); c.proc.send_signal(signal.SIGHUP); time.sleep(1)
d, e = requete(c.port, "GET / HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n"); print("SIGHUP sourcetable invalide : vivant", c.proc.poll() is None, esc(d.split(b"\r\n\r\n",1)[1]).replace("\n"," "))
(c.dir / "source.auth").write_text("M:u\n"); c.proc.send_signal(signal.SIGHUP); time.sleep(1)
s = cnx(c.port); s.sendall(b"SOURCE motdepasse-base1 /BASE1\r\n\r\n"); print("SIGHUP source.auth invalide : vivant", c.proc.poll() is None, "ancienne source.auth gardée ?", lire(s, 1, 0.5)); s.close()
(c.dir / "blocklist").write_text("x\n"); c.proc.send_signal(signal.SIGHUP); time.sleep(1); print("SIGHUP blocklist invalide : vivant", c.proc.poll() is None)
c.stop(); print("\n".join(l[24:] for l in c.log().splitlines() if "onnection" not in l and "listener" not in l))
# fichier vide
c = Caster("p17v", fichiers_banc(**{"caster.yaml": YAML_MIN, "sourcetable.dat": "", "source.auth": "", "blocklist": ""}), port=26220); c.start()
print("fichiers vides : vivant", c.proc.poll() is None)
d, e = requete(c.port, "GET / HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n"); print(esc(d))
c.stop()
