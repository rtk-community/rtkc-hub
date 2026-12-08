# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sonde import *
import time, subprocess
def ecoutes():
    return sorted(set(re.findall(r"127\.0\.0\.1:(\d+)", subprocess.run(["ss","-ltn"],capture_output=True,text=True).stdout)))
# listen sans port
y = YAML_MIN.replace("  - port: @PORT@\n    ip: 127.0.0.1\n", "  - ip: 127.0.0.1\n")
c = Caster("p14a", fichiers_banc(**{"caster.yaml": y}), port=25951); c.start(attendre=False); time.sleep(1)
print("listen sans port : vivant", c.proc.poll() is None, "écoutes", [p for p in ecoutes() if p in ("2101","25951","25952")]); c.stop()
print("  ", c.log().splitlines()[3:6])
# proxy sans port : amont simulé sur 2101
srv = socket.socket(); srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1); srv.bind(("127.0.0.1", 2101)); srv.listen(4); srv.settimeout(3)
y = YAML_MIN + "proxy:\n  - host: 127.0.0.1\n    table_refresh_delay: 30\n"
c = Caster("p14b", fichiers_banc(**{"caster.yaml": y}), port=25960); c.start()
try:
    s, a = srv.accept(); print("proxy sans port : connexion reçue sur 2101 :", s.recv(200)[:40]); s.close()
except socket.timeout:
    print("proxy sans port : rien sur 2101")
c.stop(); print("  ", [l[24:] for l in c.log().splitlines() if "fetcher" in l][:3])
# vbs sans port
y = YAML_MIN + "vbs:\n  - host: 127.0.0.1\n    vbs_min_km: 13\n    vbs_max_km: 60\n    vbs_mountpoint: VBS\n"
ST = "STR;BASE2;l;RTCM 3.3;;2;GPS;N;FRA;45.76;4.84;0;0;g;none;B;N;0;\nSTR;VBS;v;RTCM 3.3;;2;GPS;N;FRA;46;2;1;0;g;none;B;N;0;\n"
c = Caster("p14c", fichiers_banc(**{"caster.yaml": y, "sourcetable.dat": ST}), port=25970); c.start()
src = cnx(c.port); src.sendall(b"SOURCE motdepasse-base2 /BASE2\r\n\r\n"); lire(src, 0.5, 0.3); src.sendall(trame_1005(45.76, 4.84)); time.sleep(0.3)
r = cnx(c.port); r.sendall(b"GET /VBS HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n"); lire(r, 0.5, 0.3); r.sendall(gga(46.0, 4.84, q=4))
try:
    s, a = srv.accept(); print("vbs sans port : connexion reçue sur 2101 :", s.recv(300)); s.close()
except socket.timeout:
    print("vbs sans port : rien sur 2101")
time.sleep(0.5); r.close(); src.close(); c.stop()
print("  ", [l[24:] for l in c.log().splitlines() if "VBS" in l or "vbs" in l][:6])
# vbs sans min/max
y = YAML_MIN + "vbs:\n  - host: 127.0.0.1\n    port: 2101\n    vbs_mountpoint: VBS\n"
c = Caster("p14d", fichiers_banc(**{"caster.yaml": y, "sourcetable.dat": ST}), port=25980); c.start()
src = cnx(c.port); src.sendall(b"SOURCE motdepasse-base2 /BASE2\r\n\r\n"); lire(src, 0.5, 0.3); src.sendall(trame_1005(45.76, 4.84)); time.sleep(0.3)
r = cnx(c.port); r.sendall(b"GET /VBS HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n"); lire(r, 0.5, 0.3); r.sendall(gga(46.0, 4.84, q=4))
try:
    s, a = srv.accept(); print("vbs sans min/max : connexion VBS reçue", s.recv(100)[:50]); s.close()
except socket.timeout:
    print("vbs sans min/max : pas de connexion VBS")
time.sleep(0.5); r.close(); src.close(); c.stop()
print("  ", [l[24:] for l in c.log().splitlines() if "VBS" in l or "vbs" in l or "Switch" in l][:6])
srv.close()
# no_adm: yes / tls: yes
for val in ["yes", "no", "on", "True", "1"]:
    y = YAML_MIN.replace("  - port: @ADMPORT@\n    ip: 127.0.0.1\n", "  - port: @ADMPORT@\n    ip: 127.0.0.1\n    no_adm: %s\n" % val)
    c = Caster("p14e", fichiers_banc(**{"caster.yaml": y}), port=25990); c.start(attendre=False); time.sleep(1)
    if c.proc.poll() is None:
        d, e = requete(c.port + 1, "GET /adm/api/v1/rtcm?user=admin&password=adminpw-banc HTTP/1.1\r\n\r\n")
        print("no_adm: %s ->" % val, d.split(b"\r\n")[0])
    else:
        print("no_adm: %s -> arrêt code %s" % (val, c.proc.returncode), c.sortie().splitlines()[:1])
    c.stop()
