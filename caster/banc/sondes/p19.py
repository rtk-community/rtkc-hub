# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
# Étape 3 : ligne de requête et en-têtes aux limites ; journaux d'accès et général de chaque cas
# (numéro de connexion = rang du cas + 1, la connexion 1 est celle de la sonde de démarrage).
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sonde import *
import time
c = Caster("p19", fichiers_banc(**{"caster.yaml": YAML_MIN + "idle_max_delay: 3\nntripsrv_default_read_timeout: 2\n"}), port=26400)
c.start(); P = c.port
B1 = b64("base1", "motdepasse-base1")
B2 = b64("base2", "motdepasse-base2")
B3 = b64("base3", "motdepasse-base3")
n = [1]
def q(t, r, delai=2.5, calme=0.8):
    n[0] += 1
    d, e = requete(P, r, delai, calme)
    montrer("cnx %d : %s" % (n[0], t), r, d, e)
q("doubles espaces", "GET  /  HTTP/1.1\r\n\r\n")
q("quatre mots", "GET / HTTP/1.1 extra\r\n\r\n")
q("méthode en minuscules", "get / HTTP/1.1\r\n\r\n")
q("ntrip-version en minuscules", "GET / HTTP/1.1\r\nntrip-version: ntrip/2.0\r\n\r\n")
q("Ntrip-Version sans espace", "GET / HTTP/1.1\r\nNtrip-Version:Ntrip/2.0\r\n\r\n")
q("User-Agent sans espace", "GET / HTTP/1.1\r\nUser-Agent:NTRIP x\r\n\r\n")
q("User-Agent espaces multiples", "GET / HTTP/1.1\r\nUser-Agent:   NTRIP x\r\n\r\n")
q("ligne de continuation", "GET / HTTP/1.1\r\n X: y\r\n\r\n")
q("en-tête vide", "GET / HTTP/1.1\r\nX:\r\n\r\n")
q("Ntrip-Version avec espace final", "GET / HTTP/1.1\r\nNtrip-Version: Ntrip/2.0 \r\n\r\n")
q("URI absolue", "GET http://127.0.0.1/BASE1 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n")
q("point de montage inconnu avec paramètres", "GET /BASE1?x=1 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n")
q("SOURCE sur point de montage virtuel", "SOURCE pw /NEAR\r\n\r\n")
q("SOURCE mauvais mot de passe", "SOURCE mauvais /BASE2\r\n\r\n")
q("POST mauvais identifiants", "POST /BASE2 HTTP/1.1\r\nAuthorization: Basic %s\r\n\r\n" % b64("base2", "faux"))
q("POST sans Authorization", "POST /BASE2 HTTP/1.1\r\n\r\n")
s1 = cnx(P); s1.sendall(b"SOURCE motdepasse-base1 /BASE1\r\n\r\n"); print("cnx %d : source BASE1" % (n[0] + 1), lire(s1, 1, 0.4)); n[0] += 1
s1.sendall(trame_1005(48.85, 2.35))
q("SOURCE sur BASE1 vivante", "SOURCE motdepasse-base1 /BASE1\r\n\r\n")
q("POST sur BASE1 vivante", "POST /BASE1 HTTP/1.1\r\nAuthorization: Basic %s\r\n\r\n" % B1)
q("Transfer-Encoding chunked sur GET", "GET / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n")
q("Transfer-Encoding gzip sur POST", "POST /BASE3 HTTP/1.1\r\nAuthorization: Basic %s\r\nTransfer-Encoding: gzip\r\n\r\n" % B3)
q("User-Agent en double (NTRIP puis curl)", "GET / HTTP/1.1\r\nUser-Agent: NTRIP x\r\nUser-Agent: curl\r\n\r\n")
q("User-Agent en double (curl puis NTRIP)", "GET / HTTP/1.1\r\nUser-Agent: curl\r\nUser-Agent: NTRIP x\r\n\r\n")
q("LF seul", "\n")
q("deux mots", "GET /\r\n\r\n")
q("tabulations", "GET\t/\tHTTP/1.1\r\n\r\n")
q("SOURCE doubles espaces", "SOURCE  motdepasse-base3  /BASE3\r\n\r\n")
q("SOURCE sans point de montage après /", "SOURCE pw /\r\n\r\n")
q("POST / (racine)", "POST / HTTP/1.1\r\nAuthorization: Basic %s\r\n\r\n" % B1)
q("Ntrip-Version 2 et User-Agent NTRIP, point de montage inconnu", "GET /INCONNU HTTP/1.0\r\nUser-Agent: NTRIP x\r\nNtrip-Version: Ntrip/2.0\r\n\r\n")
q("Ntrip-Version: Ntrip/2.0x", "GET /INCONNU HTTP/1.0\r\nUser-Agent: NTRIP x\r\nNtrip-Version: Ntrip/2.0x\r\n\r\n")
q("Ntrip-Version: NTRIP/2.0", "GET /INCONNU HTTP/1.0\r\nUser-Agent: NTRIP x\r\nNtrip-Version: NTRIP/2.0\r\n\r\n")
q("User-Agent ' NTRIP'", "GET /INCONNU HTTP/1.0\r\nUser-Agent: xNTRIP\r\n\r\n")
q("User-Agent 'curl ntrip'", "GET /INCONNU HTTP/1.0\r\nUser-Agent: curl ntrip\r\n\r\n")
q("User-Agent 'NTRI'", "GET /INCONNU HTTP/1.0\r\nUser-Agent: NTRI\r\n\r\n")
q("User-Agent 'Ntrip' seul", "GET /INCONNU HTTP/1.0\r\nUser-Agent: Ntrip\r\n\r\n")
q("en-tête 'X-User-Agent: NTRIP'", "GET /INCONNU HTTP/1.0\r\nX-User-Agent: NTRIP x\r\n\r\n")
q("Ntrip-Version 2.0 puis 1.0", "GET /INCONNU HTTP/1.0\r\nUser-Agent: NTRIP x\r\nNtrip-Version: Ntrip/2.0\r\nNtrip-Version: Ntrip/1.0\r\n\r\n")
q("Ntrip-Version '  Ntrip/2.0'", "GET /INCONNU HTTP/1.0\r\nUser-Agent: NTRIP x\r\nNtrip-Version:\t Ntrip/2.0\r\n\r\n")
q("espace final après la version HTTP", "GET / HTTP/1.1 \r\n\r\n")
q("troisième mot quelconque", "GET / FOO\r\n\r\n")
q("NUL dans un en-tête", "GET / HTTP/1.1\r\nUser-Agent: NTRIP\x00x\r\n\r\n")
q("deux-points en tête", "GET / HTTP/1.1\r\n: x\r\n\r\n")
q("espace avant deux-points", "GET / HTTP/1.1\r\nUser-Agent : NTRIP x\r\n\r\n")
q("Content-Length non numérique", "GET / HTTP/1.1\r\nContent-Length: abc\r\n\r\n")
q("Content-Length 5 sur GET", "GET / HTTP/1.1\r\nContent-Length: 5\r\n\r\nabcde")
q("CR seul en fin de ligne", "GET / HTTP/1.1\r\rUser-Agent: NTRIP x\r\n\r\n")
q("ligne vide puis requête", "\r\nGET / HTTP/1.1\r\n\r\n")
q("méthode CONNECT", "CONNECT 127.0.0.1:80 HTTP/1.1\r\n\r\n")
q("méthode DELETE", "DELETE /BASE1 HTTP/1.1\r\n\r\n")
q("GET sur /adm/ (écoute principale, sans no_adm)", "GET /adm/ HTTP/1.1\r\n\r\n")
# Un rover qui envoie des octets quelconques puis ferme
n[0] += 1
r = cnx(P); r.sendall(b"GET /BASE1 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n"); d, e = lire(r, 0.6, 0.4)
r.sendall(b"des octets quelconques\r\n"); time.sleep(0.3); r.close()
print("cnx %d : rover qui envoie du texte puis ferme" % n[0], esc(d[:20]), e)
# NEAR sans GGA : combien de temps ?
n[0] += 1
t0 = time.monotonic()
r = cnx(P); r.sendall(b"GET /NEAR HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n"); d, e = lire(r, 8)
print("cnx %d : NEAR sans GGA, idle_max_delay 3 : %s après %.1f s, %d octets" % (n[0], e, time.monotonic() - t0, len(d)))
# Rover NTRIP 1 sur NEAR sans GGA
n[0] += 1
t0 = time.monotonic()
r = cnx(P); r.sendall(b"GET /NEAR HTTP/1.0\r\nUser-Agent: NTRIP x\r\n\r\n"); d, e = lire(r, 8)
print("cnx %d : NEAR NTRIP 1 sans GGA : %s après %.1f s, %s" % (n[0], e, time.monotonic() - t0, esc(d)))
# Rover sur base vivante mais muette, qui ne parle pas : coupé par idle (3) ou lecture (2) ?
n[0] += 1
t0 = time.monotonic()
r = cnx(P); r.sendall(b"GET /BASE1 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n"); d, e = lire(r, 8)
print("cnx %d : rover muet sur base muette : %s après %.1f s" % (n[0], e, time.monotonic() - t0))
s1.close()
time.sleep(0.5)
c.stop()
print()
print("\n".join(l[24:] for l in c.log("access.log").splitlines()))
print()
print("\n".join(l[24:] for l in c.log().splitlines()))
