#!/usr/bin/env python3
"""Essai des appareils de rover (contrat R2, R6, R11), sans dépendance externe.

    ADMIN_JWT=… python3 scripts/rover-device-check.py http://127.0.0.1:18080 127.0.0.1 2101 LAT LON [JETON_STATION]

1. enregistre un appareil (compte du hub) : jeton rv1 et identifiants NTRIP rendus une fois ;
2. ouvre une session NTRIP v2 sur NEAR avec ces identifiants et une GGA ;
3. lit « ma session » avec le jeton de l'appareil : la session NTRIP doit y être, base servie
   comprise, sans position du rover ;
4. jeton de station refusé sur une route de rover (403 wrong_audience) ;
5. quota : au-delà de 30 requêtes par minute, 429 quota_exceeded avec Retry-After ;
6. révocation : le jeton est ensuite refusé (401 token_revoked).
Aucun secret n'est affiché. Code de sortie 0 si tout est conforme.
"""
import base64
import json
import os
import socket
import sys
import threading
import time
import urllib.error
import urllib.request


def call(method, url, token=None, body=None):
    """Requête JSON ; attend une fois si le quota par adresse (essais voisins) est épuisé."""
    st, h, d = _call(method, url, token, body)
    if st == 429 and "adresse" in json.dumps(d, ensure_ascii=False):
        time.sleep(int(h.get("Retry-After") or h.get("retry-after") or 5) + 1)
        st, h, d = _call(method, url, token, body)
    return st, h, d


def _call(method, url, token=None, body=None):
    data = json.dumps(body).encode() if body is not None else None
    r = urllib.request.Request(url, data=data, method=method)
    if token:
        r.add_header("Authorization", "Bearer " + token)
    if data is not None:
        r.add_header("Content-Type", "application/json")
    try:
        with urllib.request.urlopen(r, timeout=40) as resp:
            return resp.status, dict(resp.headers), json.loads(resp.read() or b"null")
    except urllib.error.HTTPError as e:
        return e.code, dict(e.headers), json.loads(e.read() or b"null")


def gga(lat, lon):
    t = time.gmtime()
    def dm(v, w):
        a = abs(v); d = int(a)
        return f"{d:0{w}d}{(a - d) * 60:07.4f}"
    body = (f"GPGGA,{t.tm_hour:02d}{t.tm_min:02d}{t.tm_sec:02d}.00,{dm(lat, 2)},{'N' if lat >= 0 else 'S'},"
            f"{dm(lon, 3)},{'E' if lon >= 0 else 'W'},4,14,0.7,100.0,M,0.0,M,1.0,0042")
    cs = 0
    for ch in body:
        cs ^= ord(ch)
    return f"${body}*{cs:02X}\r\n"


def ntrip_session(host, port, user, pw, lat, lon, seconds, out):
    s = socket.create_connection((host, port), timeout=10)
    auth = base64.b64encode(f"{user}:{pw}".encode()).decode()
    s.sendall((f"GET /NEAR HTTP/1.1\r\nHost: {host}\r\nNtrip-Version: Ntrip/2.0\r\n"
               f"User-Agent: NTRIP essai-appareil/1.0\r\nAuthorization: Basic {auth}\r\n"
               f"Ntrip-GGA: {gga(lat, lon).strip()}\r\n\r\n").encode())
    s.sendall(gga(lat, lon).encode())
    end, last, n = time.time() + seconds, time.time(), 0
    s.settimeout(2)
    while time.time() < end:
        try:
            d = s.recv(4096)
            if not d:
                break
            n += len(d)
        except socket.timeout:
            pass
        if time.time() - last > 5:
            s.sendall(gga(lat, lon).encode()); last = time.time()
    out["bytes"] = n
    s.close()


def fail(msg):
    print("ÉCHEC", msg)
    sys.exit(1)


def main():
    base, chost, cport = sys.argv[1].rstrip("/"), sys.argv[2], int(sys.argv[3])
    lat, lon = float(sys.argv[4]), float(sys.argv[5])
    station_token = sys.argv[6] if len(sys.argv) > 6 else None
    admin = os.environ["ADMIN_JWT"]
    st, _, d = call("POST", base + "/api/v1/rover/devices", admin, {"name": "essai e2e"})
    if st != 201 or not d["token"].startswith("rv1.") or not d["ntrip"]["user"]:
        fail(f"enregistrement : {st}")
    tok, dev = d["token"], d["id"]
    st, _, lst = call("GET", base + "/api/v1/rover/devices", admin)
    if st != 200 or "token" in json.dumps(lst) or not any(x["id"] == dev for x in lst["devices"]):
        fail("liste des appareils (secret présent ou appareil absent)")
    out = {}
    th = threading.Thread(target=ntrip_session, args=(chost, cport, d["ntrip"]["user"], d["ntrip"]["password"], lat, lon, 90, out))
    th.start()
    sess = None
    for _ in range(20):
        time.sleep(1)
        st, _, s = call("GET", base + "/api/v1/rover/session", tok)
        if st == 200 and s["sessions"]:
            sess = s["sessions"][0]
            break
    if not sess:
        th.join()
        fail("session NTRIP de l'appareil non retrouvée")
    # Événements (R7) : la base servie est rétrogradée, puis rétablie, par un opérateur.
    served = sess["served_mountpoint"]
    ev = []
    cursor = 0
    def wait_event(kind, limit):
        nonlocal cursor
        end = time.time() + limit
        while time.time() < end:
            st, _, e = call("GET", base + f"/api/v1/rover/events?after={cursor}&wait_s=10", tok)
            if st != 200:
                fail(f"événements : {st} {e}")
            for x in e["events"]:
                ev.append(x)
                cursor = x["seq"]
                if x["type"] == kind:
                    return x
        return None
    time.sleep(12)  # première observation de la session par la surveillance (10 s)
    _, _, info = call("GET", base + f"/api/v1/bases/{served}", admin)
    original = (info or {}).get("state") or "active"
    call("POST", base + f"/api/v1/bases/{served}/state", admin, {"state": "degraded"})
    e1 = wait_event("base_degraded", 30)
    call("POST", base + f"/api/v1/bases/{served}/state", admin, {"state": original})
    e2 = wait_event("base_restored", 30)
    # Message de l'opérateur aux rovers servis par cette base (R7).
    st_m, _, r = call("POST", base + "/api/v1/rover-messages", admin,
                      {"mountpoints": [served], "message": "essai de message aux rovers"})
    if st_m != 200 or r.get("sent_to", 0) < 1:
        fail(f"message aux rovers : {st_m} {r}")
    e3 = wait_event("operator_message", 15)
    st_m, _, r = call("POST", base + "/api/v1/rover-messages", admin,
                      {"all": True, "zone": {"lat": 45, "lon": 3, "radius_km": 10}, "message": "x"})
    if st_m != 400:
        fail(f"message à deux cibles accepté : {st_m}")
    th.join()
    if not e1 or not e2 or not e3:
        fail(f"événements attendus absents : {[x['type'] for x in ev]}")
    if e3["message"] != "essai de message aux rovers":
        fail(f"message de l'opérateur altéré : {e3}")
    seqs = [x["seq"] for x in ev]
    if seqs != list(range(seqs[0], seqs[0] + len(seqs))):
        fail(f"séquence non contiguë : {seqs}")
    if f"{lat:.3f}" in json.dumps(ev):
        fail("un événement contient la position du rover")
    st, _, e = call("GET", base + f"/api/v1/rover/events?after={cursor + 5}&wait_s=0", tok)
    if st != 409 or e.get("code") != "cursor_ahead":
        fail(f"curseur en avance accepté : {st}")
    if sess["requested_mountpoint"] != "NEAR" or not sess["served_mountpoint"] or sess["transport"] != "ntrip":
        fail(f"session inattendue : {sess}")
    # Retard des corrections situé par le hub (4/11) : GGA « âge 1 s » ⇒ `ok`, latence de la base servie.
    corr = sess.get("corrections") or {}
    if corr.get("verdict") not in ("ok", "unknown", "base", "transport"):
        fail(f"verdict des corrections absent : {sess}")
    if corr.get("age_s") is not None and corr["age_s"] <= 3 and corr["verdict"] != "ok":
        fail(f"verdict des corrections incohérent : {corr}")
    txt = json.dumps(s)
    if f"{lat:.3f}" in txt or f"{lon:.3f}" in txt or d["ntrip"]["user"] in txt:
        fail("la réponse contient la position du rover ou son nom NTRIP")
    if station_token:
        st, _, e = call("GET", base + "/api/v1/rover/session", station_token)
        if st != 403 or e.get("code") != "wrong_audience":
            fail(f"jeton de station accepté sur une route de rover : {st} {e}")
    # RINEX de la base servie pour les 2 dernières minutes (R9), idempotent.
    import uuid as _uuid, hashlib
    key = str(_uuid.uuid4())
    now = time.time()
    fmt = lambda t: time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(t))
    body = {"mountpoint": served, "from_utc": fmt(now - 120), "to_utc": fmt(now - 10),
            "interval_s": 1, "systems": ["GPS", "GAL"]}
    def post_rinex(b, k):
        data = json.dumps(b).encode()
        r = urllib.request.Request(base + "/api/v1/rover/rinex", data=data, method="POST")
        r.add_header("Authorization", "Bearer " + tok)
        r.add_header("Content-Type", "application/json")
        r.add_header("Idempotency-Key", k)
        try:
            with urllib.request.urlopen(r, timeout=40) as resp:
                return resp.status, dict(resp.headers), json.loads(resp.read())
        except urllib.error.HTTPError as e:
            return e.code, dict(e.headers), json.loads(e.read() or b"null")
    st, _, job = post_rinex(body, key)
    if st != 202:
        fail(f"demande de RINEX : {st} {job}")
    st, h, job2 = post_rinex(body, key)
    if st != 202 or job2["job_id"] != job["job_id"] or (h.get("Idempotent-Replayed") or h.get("idempotent-replayed")) != "true":
        fail("RINEX : même clé, même corps → même travail attendu")
    st, _, e = post_rinex(dict(body, interval_s=5), key)
    if st != 422 or e.get("code") != "idempotency_conflict":
        fail(f"RINEX : même clé, autre corps accepté : {st}")
    jid = job["job_id"]
    for _ in range(60):
        st, _, j = call("GET", base + f"/api/v1/rover/rinex/{jid}", tok)
        if j and j.get("state") in ("done", "partial", "failed"):
            break
        time.sleep(1)
    if j.get("state") not in ("done", "partial"):
        fail(f"RINEX : travail {j.get('state')} ({j.get('error')})")
    st, _, f = call("GET", base + f"/api/v1/rover/rinex/{jid}/files", tok)
    rec = f["receipt"]
    def fetch(url):
        r = urllib.request.Request(base + url); r.add_header("Authorization", "Bearer " + tok)
        return urllib.request.urlopen(r, timeout=10).read().decode()
    obs = fetch(f["files"][0]["url"]); nav = fetch(f["files"][1]["url"])
    if "OBSERVATION DATA" not in obs.splitlines()[0] or hashlib.sha256(obs.encode()).hexdigest() != rec["sha256"]["obs"]:
        fail("RINEX : fichier d'observations ou empreinte du reçu incorrects")
    if hashlib.sha256(nav.encode()).hexdigest() != rec["sha256"]["nav"]:
        fail("RINEX : empreinte du fichier de navigation incorrecte")
    n_epochs = sum(1 for l in obs.splitlines() if l.startswith(">"))
    if n_epochs != rec["epochs"] or n_epochs < 60 or rec["reference"]["generation"] is None:
        fail(f"RINEX : {n_epochs} époques (reçu {rec['epochs']})")
    if any(l[0] in "RC" for l in obs.splitlines() if len(l) > 3 and l[:1] in "GRECJ" and l[1:3].isdigit()):
        fail("RINEX : un système non demandé figure dans les observations")
    rinex_txt = f"RINEX {n_epochs} époques ({rec['coverage_pct']} %), {rec['ephemerides']} éphémérides"
    # Requêtes en parallèle : la vérification argon2 du jeton est lente en construction de mise
    # au point, une boucle séquentielle laisserait le quota se remplir.
    from concurrent.futures import ThreadPoolExecutor
    with ThreadPoolExecutor(max_workers=16) as ex:
        res = list(ex.map(lambda _: call("GET", base + "/api/v1/rover/session", tok), range(48)))
    over = [(st, h, e) for st, h, e in res if st == 429]
    got429 = None
    if over:
        st, h, e = over[0]
        got429 = (len(res) - len(over), e.get("code"), h.get("Retry-After") or h.get("retry-after"))
    if not got429 or got429[1] != "quota_exceeded" or not got429[2]:
        fail(f"quota de l'appareil non appliqué : {got429}")
    time.sleep(int(got429[2]) + 1)
    st, _, _ = call("DELETE", base + f"/api/v1/rover/devices/{dev}", admin)
    if st != 200:
        fail(f"révocation : {st}")
    st, _, e = call("GET", base + "/api/v1/rover/session", tok)
    if st != 401 or e.get("code") != "token_revoked":
        fail(f"jeton révoqué accepté : {st} {e}")
    # Effacement (R10) : par l'opérateur (appareil révoqué, sessions comprises), idempotent.
    st, _, er = call("POST", base + f"/api/v1/rover/devices/{dev}/erase", admin)
    st2, _, er2 = call("POST", base + f"/api/v1/rover/devices/{dev}/erase", admin)
    if st != 202 or st2 != 202 or er.get("erased_at_utc") != er2.get("erased_at_utc"):
        fail(f"effacement par l'opérateur : {st} {er} / {st2} {er2}")
    _, _, lst = call("GET", base + "/api/v1/rover/devices", admin)
    if any(x["id"] == dev for x in lst["devices"]):
        fail("appareil effacé encore listé")
    # Par l'appareil lui-même (portée privacy:erase) ; ensuite son jeton est inconnu.
    st, _, d3 = call("POST", base + "/api/v1/rover/devices", admin, {"name": "à effacer"})
    if st != 201 or "privacy:erase" not in d3["scopes"]:
        fail(f"appareil sans portée privacy:erase : {st} {d3.get('scopes')}")
    st, _, e = call("POST", base + f"/api/v1/rover/devices/{dev}/erase", d3["token"])
    if st != 403:
        fail(f"un appareil a pu effacer un autre appareil : {st} {e}")
    st, _, e = call("POST", base + f"/api/v1/rover/devices/{d3['id']}/erase", d3["token"])
    if st != 202:
        fail(f"effacement par l'appareil : {st} {e}")
    st, _, e = call("GET", base + "/api/v1/rover/session", d3["token"])
    if st != 401 or e.get("code") != "token_unknown":
        fail(f"jeton d'un appareil effacé accepté : {st} {e}")
    print(f"ok session NTRIP retrouvée (NEAR → {sess['served_mountpoint']}, {sess['baseline_km']} km, "
          f"événements {[x['type'] for x in ev]}, {rinex_txt}, "
          f"{out.get('bytes', 0)} octets) ; jeton de station refusé ; 429 au-delà de {got429[0]} requêtes "
          f"(Retry-After {got429[2]} s) ; révocation effective ; effacement (opérateur, idempotent ; appareil lui-même)")


if __name__ == "__main__":
    main()
