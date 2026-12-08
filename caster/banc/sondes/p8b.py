# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sonde import *
import time
def essai(nom, bl, tests):
    c = Caster("p8b", fichiers_banc(**{"caster.yaml": YAML_MIN, "blocklist": bl}), port=25400)
    c.start(); time.sleep(0.2)
    print("=== %s %r" % (nom, bl))
    ouvertes = []
    for src, n in tests:
        res = []
        for i in range(n):
            s = cnx(c.port, src); time.sleep(0.1)
            d, e = lire(s, 0.3, 0.2)
            res.append("coupée" if e == "EOF" else "ouverte"); ouvertes.append(s)
        print("   %s x%d : %s" % (src, n, " ".join(res)))
    for s in ouvertes: s.close()
    c.stop()
    print("   log:", " | ".join(l[24:] for l in c.log().splitlines() if "quota" in l or "nvalid" in l)[:600])
essai("quota 2", "127.0.0.5 2\n", [("127.0.0.5", 3), ("127.0.0.6", 3)])
essai("préfixe /24 quota 2", "127.0.0.0/24 2\n", [("127.0.0.5", 3), ("127.0.0.6", 3)])
essai("/8 1 puis .5 3", "127.0.0.0/8 1\n127.0.0.5 3\n", [("127.0.0.5", 4), ("127.0.0.6", 2)])
essai(".5 3 puis /8 1", "127.0.0.5 3\n127.0.0.0/8 1\n", [("127.0.0.5", 4), ("127.0.0.6", 2)])
essai("doublon 1 puis 3", "127.0.0.5 1\n127.0.0.5 3\n", [("127.0.0.5", 4)])
essai("préfixe non aligné", "127.0.0.5/24 1\n", [("127.0.0.6", 2), ("127.0.0.5", 2)])
essai("/33", "127.0.0.5/33 1\n", [("127.0.0.5", 2)])
essai("quota -2", "127.0.0.5 -2\n", [("127.0.0.5", 2)])
essai("quota abc", "127.0.0.5 abc\n", [("127.0.0.5", 2)])
essai("quota 1x", "127.0.0.5 1x\n", [("127.0.0.5", 2)])
essai("adresse invalide puis valide", "pas-une-ip 0\n127.0.0.5 1\n", [("127.0.0.5", 2)])
essai("quota énorme", "127.0.0.5 99999999999\n", [("127.0.0.5", 2)])
essai("127.1 abrégé", "127.1 1\n", [("127.0.0.1", 2)])
essai("admin port compte aussi ?", "127.0.0.5 1\n", [("127.0.0.5", 1)])
