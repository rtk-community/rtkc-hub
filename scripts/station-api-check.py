#!/usr/bin/env python3
"""Vérifie l'API des stations v1 d'un hub, du point de vue d'une station, et enregistre les réponses.

    STATION_TOKEN=st1.… python3 scripts/station-api-check.py http://127.0.0.1:18080 MP DOSSIER [--message]

Le jeton est lu dans l'environnement (jamais en argument, jamais écrit) ; en HTTPS, STATION_CAFILE
désigne le certificat de l'AC du hub. Contrôles : en-têtes
(JSON, Api-Version 1.x, no-store, X-Request-Id), enveloppe (mountpoint, time_scale UTC, instance),
dates UTC à la milliseconde, fraîcheur, numéro de fenêtre croissant entre deux lectures, événements
contigus, erreurs au format du document 5, aucun jeton dans l'URL, aucune coordonnée ni aucun
secret dans les réponses. Les réponses sont écrites dans DOSSIER/<route>.json.
Sortie : une ligne par contrôle (« ok » / « ÉCHEC »), code de sortie 1 au premier échec.
"""
import datetime as dt
import json
import os
import re
import ssl
import sys
import time
import urllib.error
import urllib.request

UTC_RE = re.compile(r"^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d\.\d{3}Z$")
FORBIDDEN_KEYS = {"x", "y", "z", "lat", "lon", "latitude", "longitude", "ecef", "password",
                  "secret", "token", "authorization", "ip", "ip_public_seen", "source_password"}


def die(msg):
    print("  ÉCHEC  " + msg)
    sys.exit(1)


def ok(msg):
    print("  ok     " + msg)


def call(base, path, token, method="GET"):
    req = urllib.request.Request(base + "/api/v1" + path, method=method)
    if token:
        req.add_header("Authorization", "Bearer " + token)
    req.add_header("Accept", "application/json")
    ctx = ssl.create_default_context(cafile=os.environ["STATION_CAFILE"]) if os.environ.get("STATION_CAFILE") else None
    try:
        with urllib.request.urlopen(req, timeout=70, context=ctx) as r:
            return r.status, {k.lower(): v for k, v in r.getheaders()}, r.read()
    except urllib.error.HTTPError as e:
        return e.code, {k.lower(): v for k, v in e.headers.items()}, e.read()


def stamp(v, what):
    if not isinstance(v, str) or not UTC_RE.match(v):
        die(f"{what} : date UTC invalide {v!r}")
    return dt.datetime.fromisoformat(v.replace("Z", "+00:00")).timestamp()


def walk(v, token, path="$"):
    if isinstance(v, dict):
        for k, c in v.items():
            if k.lower() in FORBIDDEN_KEYS:
                die(f"clé interdite {path}.{k}")
            walk(c, token, f"{path}.{k}")
    elif isinstance(v, list):
        for i, c in enumerate(v):
            walk(c, token, f"{path}[{i}]")
    elif isinstance(v, str) and token and token.split(".")[-1] in v:
        die(f"secret renvoyé dans {path}")


def checked(base, path, token, mp=None, status_expected=200):
    code, h, body = call(base, path, token)
    if h.get("content-type", "").split(";")[0].strip() != "application/json":
        die(f"{path} : Content-Type {h.get('content-type')!r}")
    if not re.fullmatch(r"1\.\d+", h.get("api-version", "")):
        die(f"{path} : Api-Version {h.get('api-version')!r}")
    if h.get("cache-control") != "no-store" or not h.get("x-request-id"):
        die(f"{path} : Cache-Control ou X-Request-Id manquant")
    try:
        d = json.loads(body)
    except ValueError:
        die(f"{path} : corps non JSON")
    if code != status_expected:
        die(f"{path} : HTTP {code} (attendu {status_expected}) {d}")
    if code >= 400:
        for k in ("error", "code", "retryable", "request_id"):
            if k not in d:
                die(f"{path} : erreur sans « {k} » : {d}")
        if d["request_id"] != h.get("x-request-id"):
            die(f"{path} : request_id différent de X-Request-Id")
        return d
    walk(d, token)
    if mp is not None:
        if d.get("mountpoint") != mp or d.get("time_scale") != "UTC" or not d.get("hub_instance_id"):
            die(f"{path} : enveloppe {dict((k, d.get(k)) for k in ('mountpoint', 'time_scale', 'hub_instance_id'))}")
        obs = stamp(d.get("observed_at_utc"), path + " observed_at_utc")
        ttl = d.get("stale_after_s")
        if not isinstance(ttl, int) or not 1 <= ttl <= 3600:
            die(f"{path} : stale_after_s {ttl!r}")
        age = time.time() - obs
        if age < -2 or age >= ttl:
            die(f"{path} : âge {age:.1f} s hors de [−2, {ttl}[")
    return d


def main():
    if len(sys.argv) < 4:
        print(__doc__)
        sys.exit(2)
    base, mp, out = sys.argv[1].rstrip("/"), sys.argv[2], sys.argv[3]
    token = os.environ.get("STATION_TOKEN", "")
    if not re.fullmatch(r"st1\.[A-Za-z0-9_-]{12}\.[A-Za-z0-9_-]{32}", token):
        die("STATION_TOKEN absent ou mal formé")
    os.makedirs(out, exist_ok=True)

    def save(name, d):
        with open(os.path.join(out, name + ".json"), "w") as f:
            json.dump(d, f, indent=1, ensure_ascii=False)

    meta = checked(base, "/meta", None)
    if meta.get("supported") != ["v1"] or meta.get("time_scale") != "UTC":
        die(f"/meta : {meta}")
    save("meta", meta)
    ok(f"découverte : API {meta['api_version']}, instance {meta['hub_instance_id'][:8]}…")

    s1 = checked(base, "/station/status", token, mp)
    save("status", s1)
    g = s1["source"]["generation"]
    if not isinstance(s1.get("seq"), int) or not isinstance(g, int):
        die(f"status : seq/génération {s1.get('seq')!r} {g!r}")
    ok(f"état : fenêtre {s1['seq']}, génération de source {g}, état {s1['state']}, score {s1['health']['score']}")
    last = s1["stream"].get("last_received_utc") or {}
    missing = [t for t in (s1["stream"].get("types") or {}) if t not in last]
    if missing or not all(isinstance(v, str) and v.endswith("Z") for v in last.values()):
        die(f"status : dernière réception par type incomplète {missing} {last}")
    ok(f"dernière réception connue pour {len(last)} types de message")
    # Relecture jusqu'à une nouvelle fenêtre (35 s au plus : une reconnexion du QC décale la
    # fenêtre suivante). Même `seq` ⇒ réponse identique octet pour octet (document 3).
    raw1 = call(base, "/station/status", token)[2]
    same = 0
    t0 = time.time()
    while True:
        time.sleep(5)
        code, _, raw2 = call(base, "/station/status", token)
        s2 = json.loads(raw2)
        if code != 200:
            die(f"status relu : HTTP {code} {s2}")
        if s2["seq"] == json.loads(raw1)["seq"]:
            if raw2 != raw1:
                die(f"status : même fenêtre {s2['seq']} mais contenu différent")
            same += 1
            if time.time() - t0 > 35:
                die(f"status : pas de nouvelle fenêtre en 35 s (seq {s2['seq']})")
            continue
        break
    if s2["seq"] <= s1["seq"] or s2["source"]["generation"] < g:
        die(f"status : seq {s1['seq']} → {s2['seq']}, génération {g} → {s2['source']['generation']}")
    ok(f"état relu : fenêtre {s2['seq']} (+{s2['seq'] - s1['seq']}) après {time.time() - t0:.0f} s ; "
       f"{same} relecture(s) de la même fenêtre, identiques octet pour octet")

    gens = checked(base, "/station/generations?limit=20", token, mp)
    save("generations", gens)
    for g in gens["generations"]:
        if g["kind"] == "source" and g["reason"] == "source_connected" and not isinstance(g.get("caster_session_id"), int):
            die(f"générations : session du caster absente {g}")
        if g["kind"] == "reference" and g.get("bytes") is not None:
            die(f"générations : octets sur une référence {g}")
    cur = [g for g in gens["generations"] if g["kind"] == "source" and g["ended_at_utc"] is None]
    if cur and not (cur[0].get("bytes") or 0) > 0:
        die(f"générations : aucun octet pour la session courante {cur[0]}")
    ok(f"générations : source {gens['source_generation']}, référence {gens['reference_generation']}, {len(gens['generations'])} entrées")

    pc = checked(base, "/station/position-check", token, mp)
    save("position-check", pc)
    ref = pc["reference"]
    if ref.get("reference_generation") != gens["reference_generation"]:
        die(f"position-check : génération de référence {ref} ≠ {gens['reference_generation']}")
    net = pc["methods"]["network"] or {}
    ok(f"contrôle de position : verdict {pc['verdict']}, réseau {net.get('verdict', '—')} "
       f"({net.get('stations_linked', 0)} stations), {len(pc['methods']['rtk_links'])} liaisons RTK")

    hist = checked(base, "/station/position-check/history?hours=168", token, mp)
    save("position-history", hist)
    ok(f"historique : {len(hist['points'])} points horaires")

    adv = checked(base, "/station/stream-advice", token, mp)
    save("stream-advice", adv)
    ok("constats : " + (", ".join(f["code"] for f in adv["findings"]) or "aucun"))

    md = checked(base, "/station/metadata", token, mp)
    save("metadata", md)
    ok(f"métadonnées : 1033 « {md['from_rtcm_1033'].get('antenna') or '—'} », déclarées {'oui' if md['declared'] else 'non'}")

    ev = checked(base, "/station/events?after=0&wait_s=0", token, mp)
    cur = 0
    for e in ev["events"]:
        if e["seq"] != cur + 1:
            die(f"événements : trou {cur} → {e['seq']}")
        stamp(e["at_utc"], "événement")
        cur = e["seq"]
    if ev["next_after"] != cur:
        die(f"événements : next_after {ev['next_after']} ≠ {cur}")
    save("events", ev)
    ok(f"événements : {len(ev['events'])} (dernier {ev['last_seq']}), types {sorted({e['type'] for e in ev['events']})}")
    # Lecture longue sans nouveauté : le hub peut émettre de lui-même pendant l'attente (constats
    # du flux recalculés chaque minute, verdict de position) ; un tel événement doit suivre le
    # curseur, et l'on recommence avec le nouveau curseur.
    after = ev["last_seq"]
    for _ in range(4):
        t0 = time.time()
        ev2 = checked(base, f"/station/events?after={after}&wait_s=3", token, mp)
        waited = time.time() - t0
        if not ev2["events"]:
            break
        seqs = [e["seq"] for e in ev2["events"]]
        if seqs != list(range(after + 1, after + 1 + len(seqs))):
            die(f"lecture longue : événements non contigus après {after} : {seqs}")
        after = seqs[-1]
    if ev2["events"] or not 2.5 <= waited <= 10:
        die(f"lecture longue : {len(ev2['events'])} événements, {waited:.1f} s")
    ok(f"lecture longue sans nouveauté : liste vide après {waited:.1f} s")
    exp = checked(base, f"/station/events?after={ev['last_seq'] + 1000}", token, None, 409)
    ok(f"curseur en avance : HTTP 409 « {exp['code']} »")

    # Erreurs et refus.
    bad = "st1." + "A" * 12 + "." + "B" * 32
    e = checked(base, "/station/status", bad, None, 401)
    ok(f"jeton inconnu : HTTP 401 « {e['code']} »")
    e = checked(base, "/station/status?token=st1.jeton-dans-url", token, None, 401)
    ok(f"jeton dans l'URL : HTTP 401 « {e['code']} »")
    e = checked(base, "/station/status", None, None, 401)
    ok(f"sans jeton : HTTP 401 « {e['code']} »")
    print(f"  —      réponses enregistrées dans {out}/")


if __name__ == "__main__":
    main()
