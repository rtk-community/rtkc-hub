# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sonde import *
import time, json
ST = ("CAS;h;2101;X;Y;0;FRA;1;2;0.0.0.0;0;http://h/\n"
      "STR;b2;x;RTCM 3.3;;2;GPS;N;FRA;48.85;2.35;0;0;g;none;B;N;0;\n"
      "STR;B1;x;RTCM 3.3;;2;GPS;N;FRA;48.80;2.30;0;0;g;none;B;N;0;\n"
      "STR;_U;x;RTCM 3.3;;2;GPS;N;FRA;48.80;2.30;0;0;g;none;B;N;0;\n"
      "STR;A10;x;RTCM 3.3;;2;GPS;N;FRA;48.80;2.30;0;0;g;none;B;N;0;\n"
      "STR;A9;x;RTCM 3.3;;2;GPS;N;FRA;48.80;2.30;0;0;g;none;B;N;0;\n"
      "STR;V2;v;RTCM 3.3;;2;GPS;N;FRA;46;2;2;0;g;none;B;N;0;\n"
      "STR;V1;v;RTCM 3.3;;2;GPS;N;FRA;46;2;1;0;g;none;B;N;0;\n")
AUTH = "b2:u:p\nB1:u:p\n_U:u:p\nA10:u:p\nA9:u:p\nNOSTR:n:pwn\n*:joker:pwj\nadmin:admin:adminpw\n"
c = Caster("p3", fichiers_banc(**{"caster.yaml": YAML_MIN, "sourcetable.dat": ST, "source.auth": AUTH}))
c.start(); P = c.port
srcs = []
for m, pw in [("b2","p"),("B1","p"),("_U","p"),("A10","p"),("A9","p"),("NOSTR","pwn"),("JOKER1","pwj")]:
    s = cnx(P); s.sendall(("SOURCE %s /%s\r\n\r\n" % (pw, m)).encode()); d, e = lire(s, 1, 0.4); print(m, d, e); srcs.append(s)
    s.sendall(trame_1005(48.85, 2.35))
time.sleep(0.3)
r = "GET / HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n"
d, e = requete(P, r); montrer("sourcetable", r, d, e)
d, e = requete(P+1, "GET /adm/api/v1/net?user=admin&password=adminpw HTTP/1.1\r\n\r\n")
j = json.loads(d.split(b"\r\n\r\n",1)[1])
for k,v in j.items(): print("net", k, v.get("type"), v.get("mountpoint"), "wildcard", v.get("wildcard"))
d, e = requete(P+1, "GET /adm/api/v1/sourcetables?user=admin&password=adminpw HTTP/1.1\r\n\r\n")
j = json.loads(d.split(b"\r\n\r\n",1)[1])
for t in j:
  for k,v in t["mountpoints"].items(): print("st", k, v["virtual"])
for m in ["JOKER1", "NOSTR"]:
    r = "GET /%s HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n" % m
    d, e = requete(P, r, 2, 0.6); montrer("client " + m, r, d, e)
for m in ["V2", "V1"]:
    s = cnx(P); r = "GET /%s HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n" % m
    s.sendall(r.encode()); d, e = lire(s, 1, 0.5); montrer("client " + m, r, d, e)
    s.sendall(gga(48.851, 2.351)); time.sleep(0.5)
    for x in srcs:
        try: x.sendall(trame(1077, 20))
        except OSError: pass
    d, e = lire(s, 2, 0.7); print("  après GGA:", len(d), e)
    s.close()
for s in srcs: s.close()
time.sleep(0.3); c.stop()
print("\n".join(l[24:] for l in c.log().splitlines() if "New conn" not in l and "closed" not in l))

# sourcetable_file absent / fichier absent
for nom, y in [("cle absente", YAML_MIN.replace("sourcetable_file: sourcetable.dat\n", "")),
               ("fichier absent", YAML_MIN.replace("sourcetable_file: sourcetable.dat", "sourcetable_file: absent.dat")),
               ("source_auth absent", YAML_MIN.replace("source_auth_file: source.auth", "source_auth_file: absent.auth")),
               ("host_auth absent", YAML_MIN.replace("host_auth_file: host.auth", "host_auth_file: absent.auth")),
               ("blocklist absent", YAML_MIN.replace("blocklist_file: blocklist", "blocklist_file: absent")),
               ("sans source_auth_file", YAML_MIN.replace("source_auth_file: source.auth\n", "")),
               ("sans host_auth_file", YAML_MIN.replace("host_auth_file: host.auth\n", "")),
               ("sans blocklist_file", YAML_MIN.replace("blocklist_file: blocklist\n", "")),
               ]:
    c = Caster("p3b", fichiers_banc(**{"caster.yaml": y}))
    c.start(); time.sleep(0.3)
    viv = c.proc.poll() is None
    print("=== %s : %s" % (nom, "démarré" if viv else "arrêté code %s" % c.proc.returncode))
    if viv:
        d, e = requete(c.port, "GET / HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n"); print(esc(d[:120]).replace("\n"," "))
        s = cnx(c.port); s.sendall(b"SOURCE motdepasse-base1 /BASE1\r\n\r\n"); print("  source:", lire(s, 1, 0.5)); s.close()
    c.stop()
    print("  log:", " | ".join(l[24:] for l in c.log().splitlines() if "listener" not in l and "onnection" not in l))
    print("  sortie:", c.sortie().strip()[:200])
