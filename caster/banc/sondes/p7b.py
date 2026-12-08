# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sonde import *
import time
ST = "STR;M;x;RTCM 3.3;;2;GPS;N;FRA;46;2;0;0;g;none;B;N;0;\n"
def essai(nom, ligne, essais):
    c = Caster("p7b", fichiers_banc(**{"caster.yaml": YAML_MIN, "sourcetable.dat": ST, "source.auth": "admin:admin:adminpw\n" + ligne}), port=25300)
    c.start(); time.sleep(0.2)
    viv = c.proc.poll() is None
    print("=== %s %r : %s" % (nom, ligne, "démarré" if viv else "arrêté code %s ; %s" % (c.proc.returncode, " | ".join(l[24:] for l in c.log().splitlines() if "source.auth" in l))))
    if viv:
        for u, pw in essais:
            r = "POST /M HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\nAuthorization: Basic %s\r\n\r\n" % b64(u, pw)
            s = cnx(c.port); s.sendall(r.encode()); d, e = lire(s, 1.5, 0.5)
            print("   POST user=%r pw=%r -> %s" % (u, pw, d.split(b"\r\n")[0].decode()))
            s.close(); time.sleep(0.05)
    c.stop()
essai("deux-points dans le mot de passe", "M:u:pa:ss\n", [])
essai("2 champs", "M:u\n", [])
essai("1 champ", "M\n", [])
essai("champ vide", "M:u:\n", [("u","")])
essai("utilisateur vide", "M::pw\n", [("","pw")])
essai("espaces", "M:u: avec espace \n", [("u"," avec espace "),("u","avec espace")])
essai("CRLF", "M:u:pwcrlf\r\n", [("u","pwcrlf"),("u","pwcrlf\r")])
essai("tabulation", "M:u:\tpwtab\n", [("u","\tpwtab"),("u","pwtab")])
essai("commentaire après", "M:u:pw # c\n", [("u","pw"),("u","pw # c")])
essai("ligne # indentée", "  # c\nM:u:pw\n", [("u","pw")])
essai("doublon", "M:u:premier\nM:u:second\n", [("u","premier"),("u","second")])
essai("doublon utilisateurs différents", "M:u1:p1\nM:u2:p2\n", [("u1","p1"),("u2","p2")])
essai("$5$", "M:u:$5$sel5$unXd9I0ALO4asryXYhN3GTNug6KHsH/Hgf4kqkQ0Mf3\n", [("u","pw-5"),("u","x")])
essai("$6$", "M:u:$6$sel6$c39BJCehn3GHFmrz.NZM46BXPXauZdCfa6SjR0iwGDjKfjLyrPPCeKurWpMDTtFqgDc.AbGhzrRlAg/JYadJ8.\n", [("u","pw-6"),("u","x"),("U","pw-6"),("autre","pw-6")])
essai("$6$rounds", "M:u:" + __import__("subprocess").run(["openssl","passwd","-6","-salt","rounds=5000$selr","pw-r"],capture_output=True,text=True).stdout.strip() + "\n", [("u","pw-r")])
essai("$y$", "M:u:$y$j9T$PKvK4nLtlBLbx8AUhHXV1/$jN/9a1SA59btSBt1pSd0a28TzNrzR3no/oM9.BhlxTB\n", [("u","pw-y")])
essai("$2b$", "M:u:$2b$05$abcdefghijklmnopqrstuukx6.AeIK8iuSU9vZQvGPrfGY9JWhqlq\n", [("u","pw-b")])
essai("$1$", "M:u:$1$abcdefgh$gTBB34D1QYLhMpRY./qnp1\n", [("u","pw-1")])
essai("DES", "M:u:abStFOg0yD5LU\n", [("u","pw-d"),("u","abStFOg0yD5LU")])
essai("$ seul", "M:u:$abc\n", [("u","$abc")])
essai("$a$b (deux $)", "M:u:$a$b\n", [("u","$a$b")])
essai("$a$b$c (trois $)", "M:u:$a$b$c\n", [("u","$a$b$c")])
essai("$6$ empreinte tronquée", "M:u:$6$sel6$c39BJCehn3\n", [("u","pw-6"),("u","$6$sel6$c39BJCehn3")])
essai("joker *", "*:j:pwj\n", [("j","pwj"),("x","pwj")])
essai("joker et M", "*:j:pwj\nM:u:pw\n", [("j","pwj"),("u","pw")])
essai("sans fin de ligne", "M:u:pw", [("u","pw")])
essai("ligne de 5000 octets", "M:u:" + "p"*5000 + "\n", [("u","p"*5000)])
