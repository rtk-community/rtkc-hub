# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sonde import *
import time
def essai(nom, bl, tests):
    c = Caster("p8", fichiers_banc(**{"caster.yaml": YAML_MIN, "blocklist": bl}), port=25400)
    c.start(); time.sleep(0.2)
    viv = c.proc.poll() is None
    print("=== %s %r : %s" % (nom, bl, "démarré" if viv else "arrêté code %s ; %s" % (c.proc.returncode, " | ".join(l[24:] for l in c.log().splitlines() if "blocklist" in l or "Invalid" in l or "parse" in l))))
    if viv:
        for src, n in tests:
            socks = []; res = []
            for i in range(n):
                s = cnx(c.port, src); s.sendall(b"GET /BASE1 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n"); socks.append(s)
                time.sleep(0.05)
            for s in socks:
                d, e = lire(s, 1, 0.3); res.append("ok" if d.startswith(b"HTTP/1.1 404") else ("coupée" if d == b"" else d[:20]))
            print("   %s x%d : %s" % (src, n, " ".join(res)))
            for s in socks: s.close()
            time.sleep(0.2)
        # admin port too?
    c.stop()
    print("   log:", " | ".join(l[24:] for l in c.log().splitlines() if "quota" in l or "nvalid" in l)[:600])
essai("quota 2", "127.0.0.5 2\n", [("127.0.0.5", 3), ("127.0.0.6", 3)])
essai("préfixe /24 quota 2 (somme ?)", "127.0.0.0/24 2\n", [("127.0.0.5", 2), ("127.0.0.6", 3)])
essai("plus long préfixe ou premier ?", "127.0.0.0/8 1\n127.0.0.5 3\n", [("127.0.0.5", 3), ("127.0.0.6", 2)])
essai("ordre inverse", "127.0.0.5 3\n127.0.0.0/8 1\n", [("127.0.0.5", 3), ("127.0.0.6", 2)])
essai("doublon", "127.0.0.5 1\n127.0.0.5 3\n", [("127.0.0.5", 3)])
essai("0.0.0.0/0 1", "0.0.0.0/0 1\n127.0.0.1 -1\n", [("127.0.0.7", 2), ("127.0.0.1", 3)])
essai("tabulation et commentaire", "127.0.0.5\t0 # bloqué\n", [("127.0.0.5", 1)])
essai("commentaire seul fin", "# c\n\n127.0.0.5 0\n", [("127.0.0.5", 1)])
essai("préfixe /33", "127.0.0.5/33 0\n", [("127.0.0.5", 1)])
essai("préfixe non aligné", "127.0.0.5/24 0\n", [("127.0.0.6", 1)])
essai("quota -2", "127.0.0.5 -2\n", [("127.0.0.5", 2)])
essai("quota abc", "127.0.0.5 abc\n", [("127.0.0.5", 1)])
essai("un champ", "127.0.0.5\n", [("127.0.0.5", 1)])
essai("trois champs", "127.0.0.5 0 x\n", [("127.0.0.5", 1)])
essai("adresse invalide", "pas-une-ip 0\n", [("127.0.0.5", 1)])
essai("IPv6", "::9 0\n2001:db8::/32 5\n", [("127.0.0.5", 1)])
essai("CRLF", "127.0.0.5 0\r\n", [("127.0.0.5", 1)])
essai("espaces en tête", "  127.0.0.5 0\n", [("127.0.0.5", 1)])
essai("quota énorme", "127.0.0.5 99999999999\n", [("127.0.0.5", 1)])
