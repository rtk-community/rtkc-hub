# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sonde import *
c = Caster("p10", fichiers_banc(**{"caster.yaml": YAML_MIN}), port=25600)
c.start(); A = c.port + 1
U = "user=admin&password=adminpw-banc"
def q(t, r):
    d, e = requete(A, r, 2, 1.0); montrer(t, r, d, e)
q("rtcm sans source", "GET /adm/api/v1/rtcm?%s HTTP/1.1\r\n\r\n" % U)
q("net sans compte", "GET /adm/api/v1/net HTTP/1.1\r\n\r\n")
q("metrics sans compte", "GET /adm/api/v1/metrics HTTP/1.1\r\n\r\n")
q("net, compte en Basic", "GET /adm/api/v1/net HTTP/1.1\r\nAuthorization: Basic %s\r\n\r\n" % b64("admin","adminpw-banc"))
q("net, compte en Basic faux", "GET /adm/api/v1/net HTTP/1.1\r\nAuthorization: Basic %s\r\n\r\n" % b64("admin","faux"))
q("/api/v1/net sans /adm", "GET /api/v1/net?%s HTTP/1.1\r\n\r\n" % U)
q("net en POST (corps)", "POST /adm/api/v1/net HTTP/1.1\r\nContent-Type: application/x-www-form-urlencoded\r\nContent-Length: %d\r\n\r\n%s" % (len(U), U))
q("reload mauvais mot de passe", "POST /adm/api/v1/reload HTTP/1.1\r\nContent-Type: application/x-www-form-urlencoded\r\nContent-Length: 29\r\n\r\nuser=admin&password=faux&x=12")
q("reload compte dans l'URL", "POST /adm/api/v1/reload?%s HTTP/1.1\r\nContent-Length: 0\r\n\r\n" % U)
q("reload compte en Basic", "POST /adm/api/v1/reload HTTP/1.1\r\nAuthorization: Basic %s\r\nContent-Length: 0\r\n\r\n" % b64("admin","adminpw-banc"))
body = U + "&id=999"
q("drop id inconnu", "POST /adm/api/v1/drop HTTP/1.1\r\nContent-Type: application/x-www-form-urlencoded\r\nContent-Length: %d\r\n\r\n%s" % (len(body), body))
body = U + "&id=abc"
q("drop id non numérique", "POST /adm/api/v1/drop HTTP/1.1\r\nContent-Type: application/x-www-form-urlencoded\r\nContent-Length: %d\r\n\r\n%s" % (len(body), body))
q("drop sans id", "POST /adm/api/v1/drop HTTP/1.1\r\nContent-Type: application/x-www-form-urlencoded\r\nContent-Length: %d\r\n\r\n%s" % (len(U), U))
q("drop en GET", "GET /adm/api/v1/drop?%s&id=1 HTTP/1.1\r\n\r\n" % U)
q("sourcetables en POST", "POST /adm/api/v1/sourcetables HTTP/1.1\r\nContent-Type: application/x-www-form-urlencoded\r\nContent-Length: %d\r\n\r\n%s" % (len(U), U))
q("mot de passe encodé %", "GET /adm/api/v1/rtcm?user=admin&password=adminpw%%2Dbanc HTTP/1.1\r\n\r\n")
q("mot de passe +", "GET /adm/api/v1/rtcm?user=admin&password=adminpw+banc HTTP/1.1\r\n\r\n")
q("/adm/ racine", "GET /adm/ HTTP/1.1\r\nAuthorization: Basic %s\r\n\r\n" % b64("admin","adminpw-banc"))
q("/adm/api/v1/ vide", "GET /adm/api/v1/?%s HTTP/1.1\r\n\r\n" % U)
q("mem", "GET /adm/api/v1/mem?%s HTTP/1.1\r\n\r\n" % U)
q("keep-alive api", "GET /adm/api/v1/rtcm?%s HTTP/1.1\r\nConnection: keep-alive\r\n\r\nGET /adm/api/v1/rtcm?%s HTTP/1.1\r\n\r\n" % (U, U))
c.stop()
print(c.log("access.log"))
print("\n".join(l[24:] for l in c.log().splitlines() if "New conn" not in l and "closed" not in l))
