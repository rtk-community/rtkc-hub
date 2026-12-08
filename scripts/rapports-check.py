#!/usr/bin/env python3
"""Essai des rapports d'erreur (document 15), sans dépendance externe.

    ADMIN_JWT=… python3 scripts/rapports-check.py http://127.0.0.1:18080

Rapport anonyme contenant un jeton, une GGA, une adresse publique et une position dans le
contexte : accepté (202), puis retrouvé expurgé dans la liste des opérateurs ; regroupement de
deux rapports qui ne diffèrent que par des nombres ; rejeu d'un même report_id compté une fois ;
erreurs du hub lui-même présentes ; export sans jeton ; quota anonyme (429).
"""
import json, os, sys, time, uuid, urllib.request, urllib.error

base = sys.argv[1].rstrip("/")
admin = os.environ["ADMIN_JWT"]

def call(method, path, token=None, body=None):
    data = json.dumps(body).encode() if body is not None else None
    r = urllib.request.Request(base + path, data=data, method=method)
    if token:
        r.add_header("Authorization", "Bearer " + token)
    if data is not None:
        r.add_header("Content-Type", "application/json")
    try:
        with urllib.request.urlopen(r, timeout=10) as resp:
            return resp.status, json.loads(resp.read() or b"null")
    except urllib.error.HTTPError as e:
        return e.code, json.loads(e.read() or b"null")

def fail(m):
    print("ÉCHEC", m); sys.exit(1)

secret = "st1.ABCDEFGHJKLM.0123456789abcdefghijkmnopqrstuvwx"
rid = str(uuid.uuid4())
rep = {"report_id": rid, "software": "essai-e2e", "version": "1.0", "platform": "linux-x86_64",
       "level": "error", "code": "essai_code",
       "message": f"échec 3 après 120 s jeton {secret} GGA $GPGGA,120000.00,4500.6000,N,00301.2000,E,4,14,0.7,100.0,M,0.0,M,,*5A depuis 203.0.113.9",
       "context": {"lat": 45.01, "port": "/dev/ttyACM0", "password": "x", "detail": {"position": [1, 2]}}}
st, r = call("POST", "/api/v1/reports", None, rep)
if st != 202 or not r.get("fingerprint"):
    fail(f"rapport anonyme : {st} {r}")
fp = r["fingerprint"]
st, _ = call("POST", "/api/v1/reports", None, rep)                     # rejeu : compté une fois
rep2 = dict(rep, report_id=str(uuid.uuid4()), message=rep["message"].replace("3 après 120", "7 après 4"))
st2, r2 = call("POST", "/api/v1/reports", None, rep2)                  # même groupe
if r2.get("fingerprint") != fp:
    fail("deux rapports qui ne diffèrent que par des nombres ne sont pas regroupés")
st, l = call("GET", "/api/v1/reports?origin=app&since_h=2", admin)
g = next((x for x in l["groups"] if x["fingerprint"] == fp), None)
if not g:
    fail("groupe absent de la liste")
# Horodatages écartés : « …:45.018Z » contient « 45.01 » (la latitude de l'essai), faux échec.
txt = json.dumps({k: v for k, v in g.items() if not k.endswith("_utc")})
if secret[:16] in txt or "4500.6000" in txt or "203.0.113.9" in txt or "45.01" in txt or '"x"' in txt:
    fail(f"rapport mal expurgé : {txt[:300]}")
if g["count"] != 2:
    fail(f"compteur {g['count']} (2 attendu : rejeu non compté)")
st, l = call("GET", "/api/v1/reports?origin=hub&since_h=2", admin)
hub_groups = len(l["groups"])
st, e = call("GET", "/api/v1/reports/export?since_h=2", admin)
et = json.dumps(e)
if st != 200 or e.get("kind") != "rtkc-hub-error-reports" or "st1.ABC" in et:
    fail("export incorrect")
st, s = call("PATCH", f"/api/v1/reports/{fp}", admin, {"status": "acknowledged", "note": "vu"})
if st != 200:
    fail(f"suivi : {st}")
got429 = None
for i in range(15):
    st, r = call("POST", "/api/v1/reports", None, dict(rep, report_id=str(uuid.uuid4())))
    if st == 429:
        got429 = i
        break
if got429 is None:
    fail("quota anonyme non appliqué")
st, r = call("POST", "/api/v1/reports", "rv1.ABCDEFGHJKLM.0123456789abcdefghijkmnopqrstuv", rep)
if st != 401:
    fail(f"jeton d'appareil inconnu accepté : {st}")
print(f"ok rapport expurgé et regroupé (×2, rejeu non compté), {hub_groups} groupes d'erreurs du hub, "
      f"export sans jeton, suivi, quota anonyme après {got429} rapports")
