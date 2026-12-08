# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sonde import *
import time, json
# amont : une vraie instance de référence (banc), avec BASE1 et BASE2 vivantes
U = Caster("p12u", fichiers_banc(**{"caster.yaml": YAML_MIN}), port=25800)
U.start()
srcs = []
for m, pw, la, lo in [("BASE1", "motdepasse-base1", 48.85, 2.35), ("BASE2", "motdepasse-base2", 45.76, 4.84)]:
    s = cnx(U.port); s.sendall(("SOURCE %s /%s\r\n\r\n" % (pw, m)).encode()); lire(s, 0.5, 0.3); s.sendall(trame_1005(la, lo)); srcs.append(s)
ST_AVAL = "CAS;aval;2101;X;Y;0;FRA;1;2;0.0.0.0;0;http://aval/\nSTR;LOCALE;l;RTCM 3.3;;2;GPS;N;FRA;46;2;0;0;g;none;B;N;0;\n"
def aval(nom, filtre, attendre=1.5):
    y = YAML_MIN + "proxy:\n  - host: 127.0.0.1\n    port: %d\n    table_refresh_delay: 30\n" % U.port
    f = fichiers_banc(**{"sourcetable.dat": ST_AVAL})
    if filtre is not None:
        y += "    filter_file: filtre.json\n"; f["filtre.json"] = filtre
    f["caster.yaml"] = y
    D = Caster("p12d", f, port=25810)
    D.start(); time.sleep(attendre)
    viv = D.proc.poll() is None
    print("===== %s : %s" % (nom, "démarré" if viv else "arrêté code %s" % D.proc.returncode))
    if viv:
        d, e = requete(D.port, "GET / HTTP/1.0\r\nUser-Agent: NTRIP sonde\r\n\r\n"); print(esc(d.split(b"\r\n\r\n",1)[1] if b"\r\n\r\n" in d else d))
    D.stop()
    print("  log:", " | ".join(l[24:] for l in (D.log() + D.sortie()).splitlines() if "ilter" in l or "json" in l.lower() or "sourcetable loaded" in l or "rror" in l)[:500])
    return D
D = aval("amont = référence, sans filtre", None)
r = "GET /BASE2 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n"
aval("filtre sans *", json.dumps({"sources": {"BASE2": {"action": "drop"}}}))
aval("filtre * keep", json.dumps({"sources": {"*": {"action": "keep"}, "BASE2": {"action": "drop"}}}))
aval("action inconnue", json.dumps({"sources": {"BASE2": {"action": "zap"}}}))
aval("action absente", json.dumps({"sources": {"BASE2": {"user": "u"}}}))
aval("sans sources", json.dumps({"description": "x"}))
aval("objet vide", "{}")
aval("JSON invalide", "{ pas du json")
aval("clé inconnue", json.dumps({"sources": {"BASE2": {"action": "drop", "zz": 1}}, "autre": 2}))
aval("user non chaîne", json.dumps({"sources": {"BASE2": {"action": "keep", "user": 5}}}))
aval("fichier absent", None) if False else None
for s in srcs: s.close()
U.stop()
print(U.log("access.log"))
