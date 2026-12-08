#!/usr/bin/env python3
"""Essai du service PPK (contrat des rovers, R9 bis), sans dépendance externe.

    ADMIN_JWT=… python3 scripts/rover-ppk-check.py http://127.0.0.1:18080 BASE journal.rtcm3 lat lon radius_m

Enregistre un appareil, dépose le journal du rover (RTCM 3) pour la base BASE, attend le résultat,
télécharge les positions et vérifie qu'elles sont sur le cercle de rayon `radius_m` autour de
(lat, lon) au centimètre, la plupart fixées ; vérifie l'idempotence et le refus d'un autre corps
sous la même clé. Sortie : une ligne, code 0 si conforme.
"""
import json
import math
import os
import sys
import time
import urllib.error
import urllib.request
import uuid


def call(method, url, token=None, body=None, raw=None, headers=None):
    data = raw if raw is not None else (json.dumps(body).encode() if body is not None else (b"" if method == "POST" else None))
    r = urllib.request.Request(url, data=data, method=method)
    if token:
        r.add_header("Authorization", "Bearer " + token)
    if body is not None:
        r.add_header("Content-Type", "application/json")
    for k, v in (headers or {}).items():
        r.add_header(k, v)
    try:
        with urllib.request.urlopen(r, timeout=60) as resp:
            ct = resp.headers.get("content-type", "")
            payload = resp.read()
            return resp.status, {k.lower(): v for k, v in resp.headers.items()}, (json.loads(payload) if "json" in ct else payload)
    except urllib.error.HTTPError as e:
        hdrs = {k.lower(): v for k, v in e.headers.items()}
        try:
            return e.code, hdrs, json.load(e)
        except Exception:
            return e.code, hdrs, {}


def main():
    base, mount, path = sys.argv[1].rstrip("/"), sys.argv[2], sys.argv[3]
    lat, lon, radius = float(sys.argv[4]), float(sys.argv[5]), float(sys.argv[6])
    admin = os.environ["ADMIN_JWT"]
    log = open(path, "rb").read()
    st, _, d = call("POST", base + "/api/v1/rover/devices", admin, {"name": "essai ppk"})
    if st != 201:
        print("ÉCHEC enregistrement :", st); return 1
    dev, tok = d["id"], d["token"]
    try:
        key = str(uuid.uuid4())
        st, _, job = call("POST", base + f"/api/v1/rover/ppk?mountpoint={mount}", tok, raw=log,
                          headers={"Idempotency-Key": key, "Content-Type": "application/octet-stream"})
        if st != 202:
            print("ÉCHEC dépôt :", st, job); return 1
        jid = job["job_id"]
        st2, h2, job2 = call("POST", base + f"/api/v1/rover/ppk?mountpoint={mount}", tok, raw=log,
                             headers={"Idempotency-Key": key, "Content-Type": "application/octet-stream"})
        if st2 != 202 or job2["job_id"] != jid or h2.get("idempotent-replayed") != "true":
            print("ÉCHEC idempotence :", st2, h2.get("idempotent-replayed")); return 1
        st3, _, e3 = call("POST", base + f"/api/v1/rover/ppk?mountpoint={mount}", tok, raw=log + b"x",
                          headers={"Idempotency-Key": key, "Content-Type": "application/octet-stream"})
        if st3 != 422 or e3.get("code") != "idempotency_conflict":
            print("ÉCHEC conflit d'idempotence :", st3, e3); return 1
        end = time.time() + 180
        while time.time() < end:
            st, _, job = call("GET", base + f"/api/v1/rover/ppk/{jid}", tok)
            if job.get("state") in ("done", "partial", "failed"):
                break
            time.sleep(3)
        if job.get("state") not in ("done", "partial"):
            print("ÉCHEC travail :", job); return 1
        s = job["summary"]
        st, _, csv = call("GET", base + f"/api/v1/rover/ppk/{jid}/positions.csv", tok)
        if st != 200:
            print("ÉCHEC positions :", st); return 1
        lines = csv.decode().splitlines()
        head = lines[0].split(",")
        rows = [dict(zip(head, l.split(","))) for l in lines[1:]]
        if len(rows) != s["solved"]:
            print("ÉCHEC lignes :", len(rows), s["solved"]); return 1
        # Cercle du simulateur (motion=circle) : il passe par le marqueur (lat, lon), son centre est
        # à `radius` m à l'ouest ; distance horizontale au centre ≈ rayon, sur les époques fixées
        # après 60 s. Topocentrique exact (ECEF → ENU au marqueur), pas d'approximation sphérique.
        k = math.pi / 180
        a, fl = 6378137.0, 1 / 298.257223563
        e2 = fl * (2 - fl)
        sp, cp, sl, cl = math.sin(lat * k), math.cos(lat * k), math.sin(lon * k), math.cos(lon * k)
        nn = a / math.sqrt(1 - e2 * sp * sp)
        mx, my, mz = nn * cp * cl, nn * cp * sl, nn * (1 - e2) * sp
        t0 = float(rows[0]["unix_s"])
        worst = 0.0; n = 0
        for r in rows:
            if r["status"] != "fixed" or float(r["unix_s"]) - t0 < 60:
                continue
            dx, dy, dz = float(r["x_m"]) - mx, float(r["y_m"]) - my, float(r["z_m"]) - mz
            de = -sl * dx + cl * dy
            dn = -sp * cl * dx - sp * sl * dy + cp * dz
            worst = max(worst, abs(math.hypot(de + radius, dn) - radius))
            n += 1
        if n < 20:
            print("ÉCHEC trop peu d'époques fixées après convergence :", n, s); return 1
        if worst > 0.05:
            print(f"ÉCHEC écart au cercle {worst:.3f} m", s); return 1
        if s["fixed_pct"] < 50:
            print("ÉCHEC taux de fixation :", s); return 1
        if "generation" not in s.get("reference", {}):
            print("ÉCHEC reçu sans référence :", s); return 1
        print(f"ok {s['solved']} époques résolues, {s['fixed_pct']:.0f} % fixées, {n} vérifiées sur le cercle à {worst*100:.1f} cm près, ligne de base {s['baseline_km']*1000:.0f} m ; idempotence et conflit")
        return 0
    finally:
        call("DELETE", base + f"/api/v1/rover/devices/{dev}", admin)


if __name__ == "__main__":
    sys.exit(main())
