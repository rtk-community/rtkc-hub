# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
# Étape 4 : points « inconnus » du quota de la blocklist (auth.md § 5) : écoute
# d'administration comptée ou non, quota du mandataire lui-même (ligne PROXY, X-Forwarded-For),
# source et rover comptés ensemble, blocklist rechargée avec un quota plus bas (connexions déjà
# ouvertes), adresse bloquée sur l'écoute d'administration ; et absence de bannissement après
# 20 mots de passe faux (objectif 3 : ce que l'actuel ne fait pas).
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sonde import *
import signal, time
P0 = 26500
Y = YAML_MIN.replace("  - port: @ADMPORT@\n    ip: 127.0.0.1\n", "  - port: @ADMPORT@\n    ip: 127.0.0.1\n"
                     "  - port: %d\n    ip: 127.0.0.1\n    proxy_protocol: true\n" % (P0 + 2))
Y += 'trusted_http_proxy: [ "127.0.0.6" ]\ntrusted_http_ip_header: "X-Forwarded-For"\n'
BL = ("0.0.0.0/0 -1\n127.0.0.5 1\n127.0.0.6 1\n127.0.0.7 3\n127.0.0.8 1\n127.0.0.9 0\n"
      "192.0.2.1 5\n192.0.2.2 5\n")
f = fichiers_banc(**{"caster.yaml": Y, "blocklist": BL})
c = Caster("p24", f, port=P0)
c.start(); P = c.port; ADM = P + 1; PX = P0 + 2
n = [1]


def ouvrir(t, r, port=P, src=None):
    """Connexion laissée ouverte ; affiche la première ligne reçue (ou rien)."""
    n[0] += 1
    s = cnx(port, src)
    if r:
        s.sendall(r.encode("latin-1"))
    d, e = lire(s, 0.8, 0.5)
    print("### cnx %d : %s -> [%s] %s" % (n[0], t, e, esc(d.split(b"\r\n")[0])))
    return s


def q(t, r, port=P, src=None):
    ouvrir(t, r, port, src).close()


ATTENTE = "GET / HTTP/1.1\r\n"  # requête commencée, jamais finie : la connexion reste ouverte
print("== écoute d'administration et quota (127.0.0.5 : quota 1)")
a = ouvrir("127.0.0.5 écoute principale, requête commencée", ATTENTE, P, "127.0.0.5")
q("127.0.0.5 écoute d'administration, pendant la première", "GET / HTTP/1.0\r\n\r\n", ADM, "127.0.0.5")
a.close(); time.sleep(0.3)
a = ouvrir("127.0.0.5 écoute d'administration, requête commencée", ATTENTE, ADM, "127.0.0.5")
q("127.0.0.5 écoute principale, pendant la première", "GET / HTTP/1.0\r\n\r\n", P, "127.0.0.5")
a.close(); time.sleep(0.3)
q("127.0.0.9 (quota 0) sur l'écoute d'administration", "GET / HTTP/1.0\r\n\r\n", ADM, "127.0.0.9")

print("== quota du mandataire lui-même (127.0.0.6 : de confiance, quota 1)")
a = ouvrir("PROXY depuis .6 annonçant 192.0.2.1, requête commencée",
           "PROXY TCP4 192.0.2.1 127.0.0.1 40000 2101\r\n" + ATTENTE, PX, "127.0.0.6")
q("PROXY depuis .6 annonçant 192.0.2.2, pendant la première",
  "PROXY TCP4 192.0.2.2 127.0.0.1 40000 2101\r\nGET / HTTP/1.0\r\n\r\n", PX, "127.0.0.6")
b = ouvrir("PROXY depuis .6, ligne PROXY pas encore envoyée", "", PX, "127.0.0.6")
q("PROXY depuis .6 annonçant 192.0.2.2, pendant une connexion sans ligne PROXY",
  "PROXY TCP4 192.0.2.2 127.0.0.1 40000 2101\r\nGET / HTTP/1.0\r\n\r\n", PX, "127.0.0.6")
a.close(); b.close(); time.sleep(0.3)
a = ouvrir("XFF depuis .6 : 192.0.2.1, en-têtes pas finis",
           "GET / HTTP/1.1\r\nX-Forwarded-For: 192.0.2.1\r\n", P, "127.0.0.6")
q("XFF depuis .6 : 192.0.2.2, pendant la première", "GET / HTTP/1.1\r\nX-Forwarded-For: 192.0.2.2\r\n\r\n", P, "127.0.0.6")
a.close(); time.sleep(0.3)

print("== source et rover de la même adresse (127.0.0.8 : quota 1)")
s = ouvrir("SOURCE BASE1 depuis serveur d’essai", "SOURCE motdepasse-base1 /BASE1\r\n\r\n", P, "127.0.0.8")
q("GET /BASE1 depuis serveur d’essai pendant la source", "GET /BASE1 HTTP/1.0\r\n\r\n", P, "127.0.0.8")
s.close(); time.sleep(0.3)

print("== blocklist rechargée avec un quota plus bas (127.0.0.7 : 3, puis 1)")
v = [ouvrir("127.0.0.7 n° %d, requête commencée" % (k + 1), ATTENTE, P, "127.0.0.7") for k in range(3)]
(c.dir / "blocklist").write_text(BL.replace("127.0.0.7 3", "127.0.0.7 1"))
c.proc.send_signal(signal.SIGHUP); time.sleep(1.0)
q("127.0.0.7 nouvelle connexion après le rechargement, les 3 encore ouvertes", "GET / HTTP/1.0\r\n\r\n", P, "127.0.0.7")
for k, x in enumerate(v):
    x.sendall(b"\r\n")
    d, e = lire(x, 1.0, 0.5)
    print("   connexion .7 n° %d déjà ouverte, requête finie après le rechargement -> [%s] %s" % (k + 1, e, esc(d.split(b"\r\n")[0])))
    x.close()
time.sleep(0.3)
q("127.0.0.7 nouvelle connexion, les 3 fermées", "GET / HTTP/1.0\r\n\r\n", P, "127.0.0.7")

print("== 20 mots de passe faux de suite, puis le bon (127.0.0.10)")
for k in range(20):
    n[0] += 1
    d, e = requete(P, "SOURCE faux-%d /BASE1\r\n\r\n" % k, 1.5, 0.5, "127.0.0.10")
print("   20 essais : dernière réponse [%s] %s" % (e, esc(d)))
q("bon mot de passe après 20 échecs", "SOURCE motdepasse-base1 /BASE1\r\n\r\n", P, "127.0.0.10")
for k in range(10):
    n[0] += 1
    d, e = requete(P, "POST /BASE2 HTTP/1.1\r\nAuthorization: Basic %s\r\n\r\n" % b64("base2", "faux-%d" % k), 1.5, 0.5, "127.0.0.10")
print("   10 POST faux : dernière réponse [%s] %s" % (e, esc(d.split(b"\r\n")[0])))
time.sleep(0.3)
c.stop()
print()
print("\n".join(l[24:] for l in c.log("access.log").splitlines() if "faux-" not in l))
print()
print("\n".join(l[24:] for l in c.log().splitlines() if "Reloading" not in l))
