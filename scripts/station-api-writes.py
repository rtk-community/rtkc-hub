#!/usr/bin/env python3
"""Écritures de l'API des stations : idempotence durable et refus, du point de vue d'une station.

    STATION_TOKEN=st1.… python3 scripts/station-api-writes.py check  http://127.0.0.1:18080 MP DOSSIER
    STATION_TOKEN=st1.… python3 scripts/station-api-writes.py lost   http://127.0.0.1:18080 MP DOSSIER
    STATION_TOKEN=st1.… python3 scripts/station-api-writes.py replay http://127.0.0.1:18080 MP DOSSIER

`check` : télémétrie, déclaration de référence et métadonnées acceptées (`accepted: true`), rejeu
identique (`Idempotent-Replayed`), clé réutilisée pour un autre corps (422), If-Match périmé (412),
If-Match absent (428), champ privé (422), huit envois simultanés de la même clé.
`lost` : envoie une télémétrie sans lire la réponse (réponse perdue) et garde clé et corps dans
DOSSIER/lost.json ; l'appelant arrête alors brutalement le hub et le relance.
`replay` : rejoue la même clé et le même corps ; la réponse doit être la réponse enregistrée.
`ack` : télémétrie acceptée normalement, clé et corps gardés dans DOSSIER/ack.json (l'appelant
change ensuite la génération de source, comme une reconnexion de la source).
`after-gen` : rejeu de cette clé avec l'ancien If-Match → réponse enregistrée (pas 412) ; une clé
nouvelle avec l'ancien If-Match → 412 generation_mismatch.
Le jeton (portées telemetry:write, reference:declare, metadata:write) est lu dans l'environnement.
"""
import datetime as dt
import hashlib
import json
import os
import socket
import sys
import threading
import urllib.error
import urllib.parse
import urllib.request
import uuid


def die(msg):
    print("  ÉCHEC  " + msg)
    sys.exit(1)


def ok(msg):
    print("  ok     " + msg)


def now():
    return dt.datetime.now(dt.timezone.utc).strftime("%Y-%m-%dT%H:%M:%S.%f")[:-3] + "Z"


class Hub:
    def __init__(self, base, token):
        self.base, self.token = base.rstrip("/"), token

    def req(self, method, path, body=None, headers=None):
        data = json.dumps(body).encode() if body is not None else None
        r = urllib.request.Request(self.base + "/api/v1" + path, data=data, method=method)
        r.add_header("Authorization", "Bearer " + self.token)
        if data is not None:
            r.add_header("Content-Type", "application/json")
        for k, v in (headers or {}).items():
            r.add_header(k, v)
        try:
            with urllib.request.urlopen(r, timeout=20) as x:
                return x.status, {k.lower(): v for k, v in x.headers.items()}, json.loads(x.read() or b"null")
        except urllib.error.HTTPError as e:
            return e.code, {k.lower(): v for k, v in e.headers.items()}, json.loads(e.read() or b"null")

    def write(self, method, path, body, key, gen):
        return self.req(method, path, body, {"Idempotency-Key": key, "If-Match": f'"{gen}"'})

    def generation(self, mp):
        code, _, d = self.req("GET", "/station/generations?limit=1")
        if code != 200:
            die(f"lecture de la génération : HTTP {code} {d}")
        return d["source_generation"]


def telemetry(mp, key):
    return {"api_version": "1.0", "mountpoint": mp, "sample_id": key, "observed_at_utc": now(),
            "time_scale": "UTC", "host": {"load_1": 0.42, "cpu_temp_c": 51.0},
            "services": {"str2str_ntrip": "running"}}


def check(hub, mp):
    gen = hub.generation(mp)
    k = str(uuid.uuid4())
    t = telemetry(mp, k)
    c1, h1, d1 = hub.write("POST", "/station/telemetry", t, k, gen)
    c2, h2, d2 = hub.write("POST", "/station/telemetry", t, k, gen)
    if c1 != 202 or d1.get("accepted") is not True or "idempotent-replayed" in h1:
        die(f"télémétrie : HTTP {c1} {d1}")
    if c2 != 202 or h2.get("idempotent-replayed") != "true" or d2 != d1:
        die(f"rejeu de la télémétrie : HTTP {c2} {h2.get('idempotent-replayed')} {d2}")
    ok("télémétrie acceptée (accepted: true), rejeu identique marqué Idempotent-Replayed")
    # Consultation sans effet de l'opération enregistrée.
    h = hashlib.sha256(json.dumps(t).encode()).hexdigest()
    lid = str(uuid.uuid4())
    c, _, o = hub.req("GET", f"/station/operations/{k}?kind=telemetry&body_sha256={h}&lookup_id={lid}")
    if (c != 200 or o.get("result") != d1 or o.get("kind") != "telemetry" or o.get("state") != "committed"
            or o.get("key") != k or o.get("lookup_id") != lid or o.get("source_generation") != gen
            or o.get("status_code") != 202):
        die(f"consultation de l'opération : HTTP {c} {o}")
    # Requête exacte du client : génération d'origine et instance connues.
    inst = o["hub_instance_id"]
    q = f"kind=telemetry&body_sha256={h}&source_generation={gen}&hub_instance_id={inst}&lookup_id={lid}"
    c, _, o2 = hub.req("GET", f"/station/operations/{k}?{q}")
    if c != 200 or o2.get("result") != d1:
        die(f"consultation (forme du client) : HTTP {c} {o2}")
    c, _, o2 = hub.req("GET", f"/station/operations/{k}?hub_instance_id={uuid.uuid4()}")
    if c != 409 or o2.get("code") != "instance_mismatch":
        die(f"consultation, autre instance : HTTP {c} {o2}")
    c, _, o2 = hub.req("GET", f"/station/operations/{k}?source_generation={gen + 7}")
    if c != 409 or o2.get("code") != "operation_mismatch":
        die(f"consultation, autre génération : HTTP {c} {o2}")
    for bad in [f"/station/operations/{k}?source_generation=abc", "/station/generations?limit=abc",
                "/station/events?after=-x"]:
        c, hh, o2 = hub.req("GET", bad)
        if c != 400 or o2.get("code") != "invalid_query" or not hh.get("content-type", "").startswith("application/json"):
            die(f"paramètre mal formé {bad} : HTTP {c} {o2}")
    ok("consultation : forme du client acceptée ; autre instance ou génération 409 ; "
       "paramètre mal formé : 400 invalid_query en JSON")
    c, _, o = hub.req("GET", f"/station/operations/{k}?kind=telemetry&body_sha256={'0' * 64}")
    if c != 409 or o.get("code") != "operation_mismatch":
        die(f"consultation avec un autre corps : HTTP {c} {o}")
    c, _, o = hub.req("GET", f"/station/operations/{uuid.uuid4()}")
    if c != 404 or o.get("code") != "operation_unknown":
        die(f"consultation d'une opération inconnue : HTTP {c} {o}")
    ok("consultation sans effet (operations:read) : opération enregistrée à la génération "
       f"{gen} (200), autre corps 409, inconnue 404 operation_unknown")
    c, _, d = hub.write("POST", "/station/telemetry", dict(t, host={"load_1": 9.9}), k, gen)
    if c != 422 or d.get("code") != "idempotency_key_reused":
        die(f"clé réutilisée : HTTP {c} {d}")
    ok("même clé, autre corps : 422 idempotency_key_reused")
    k2 = str(uuid.uuid4())
    c, _, d = hub.write("POST", "/station/telemetry", telemetry(mp, k2), k2, gen + 1000)
    if c != 412 or d.get("code") != "generation_mismatch":
        die(f"If-Match périmé : HTTP {c} {d}")
    c, _, d = hub.req("POST", "/station/telemetry", telemetry(mp, k2), {"Idempotency-Key": k2})
    if c != 428 or d.get("code") != "if_match_required":
        die(f"If-Match absent : HTTP {c} {d}")
    ok("If-Match périmé : 412 generation_mismatch ; absent : 428 if_match_required")
    k3 = str(uuid.uuid4())
    priv = dict(telemetry(mp, k3), network={"ip_public_seen": "203.0.113.7"})
    c, _, d = hub.write("POST", "/station/telemetry", priv, k3, gen)
    if c != 422 or d.get("code") != "private_field_refused":
        die(f"champ privé : HTTP {c} {d}")
    ok("adresse IP publique refusée : 422 private_field_refused")
    # Huit envois simultanés de la même clé : réponses identiques.
    k4 = str(uuid.uuid4())
    t4 = telemetry(mp, k4)
    out = []
    th = [threading.Thread(target=lambda: out.append(hub.write("POST", "/station/telemetry", t4, k4, gen)))
          for _ in range(8)]
    [x.start() for x in th]
    [x.join() for x in th]
    if any(c != 202 for c, _, _ in out) or len({json.dumps(d, sort_keys=True) for _, _, d in out}) != 1:
        die(f"envois simultanés : {[c for c, _, _ in out]}")
    fresh = sum(1 for _, h, _ in out if "idempotent-replayed" not in h)
    if fresh != 1:
        die(f"envois simultanés : {fresh} réponses non rejouées (attendu 1)")
    ok("huit envois simultanés de la même clé : un seul traité, sept rejoués")
    # Déclaration de changement de référence : enregistrée, jamais appliquée.
    k5 = str(uuid.uuid4())
    rc = {"mountpoint": mp, "effective_at_utc": now(), "reason": "new_survey", "comment": "essai automatique"}
    c, h, d = hub.write("POST", "/station/reference-change", rc, k5, gen)
    if c != 202 or d.get("accepted") is not True or d.get("applied") is not False:
        die(f"déclaration de référence : HTTP {c} {d}")
    c, h, d2 = hub.write("POST", "/station/reference-change", rc, k5, gen)
    if h.get("idempotent-replayed") != "true" or d2 != d:
        die("rejeu de la déclaration")
    ok(f"déclaration de changement de référence enregistrée (n° {d['declaration_id']}), non appliquée")
    # Métadonnées : révision +1 par clé nouvelle, inchangée au rejeu.
    k6 = str(uuid.uuid4())
    md = {"api_version": "1.0", "mountpoint": mp, "generation": gen, "time_scale": "UTC",
          "antenna": {"igs_type": "TWIVC6050", "radome": "NONE", "arp_height_m": 0.065},
          "receiver": {"model": "simulateur", "msm_level": 7, "rate_hz": 1}}
    c, _, a = hub.write("PUT", "/station/metadata", md, k6, gen)
    c2, _, b = hub.write("PUT", "/station/metadata", md, k6, gen)
    c3, _, e = hub.write("PUT", "/station/metadata", md, str(uuid.uuid4()), gen)
    if c != 200 or a.get("accepted") is not True or b != a or e.get("revision") != a.get("revision") + 1:
        die(f"métadonnées : {c} {a} / {b} / {e}")
    code, _, g = hub.req("GET", "/station/metadata")
    if g.get("declared", {}).get("revision") != e["revision"]:
        die(f"relecture des métadonnées : {g.get('declared')}")
    ok(f"métadonnées déclarées (révision {a['revision']} → {e['revision']}), rejeu sans nouvelle révision, relues")
    if os.environ.get("STATION_ANTEX_EXPECTED") == "1":
        bad = dict(md, antenna={"igs_type": "TWIVC605X", "radome": "NONE", "arp_height_m": 0.065})
        c, _, d = hub.write("PUT", "/station/metadata", bad, str(uuid.uuid4()), gen)
        if c != 422 or d.get("code") != "antenna_unknown" or "TWIVC6050" not in d.get("error", ""):
            die(f"type d'antenne inconnu de l'ANTEX : HTTP {c} {d}")
        ok("type d'antenne absent de l'ANTEX refusé (422 antenna_unknown, types proches proposés)")


def lost(hub, mp, out):
    gen = hub.generation(mp)
    k = str(uuid.uuid4())
    body = json.dumps(telemetry(mp, k)).encode()
    u = urllib.parse.urlsplit(hub.base)
    s = socket.create_connection((u.hostname, u.port or 80))
    head = (f"POST /api/v1/station/telemetry HTTP/1.1\r\nHost: {u.hostname}\r\n"
            f"Authorization: Bearer {hub.token}\r\nIdempotency-Key: {k}\r\nIf-Match: \"{gen}\"\r\n"
            f"Content-Type: application/json\r\nContent-Length: {len(body)}\r\nConnection: close\r\n\r\n")
    s.sendall(head.encode() + body)
    s.shutdown(socket.SHUT_WR)
    s.close()  # réponse jamais lue
    with open(os.path.join(out, "lost.json"), "w") as f:
        json.dump({"key": k, "gen": gen, "body": body.decode()}, f)
    ok(f"télémétrie envoyée sans lire la réponse (clé {k[:8]}…)")


def replay(hub, mp, out):
    with open(os.path.join(out, "lost.json")) as f:
        L = json.load(f)
    c, h, d = hub.write("POST", "/station/telemetry", json.loads(L["body"]), L["key"], L["gen"])
    if c != 202 or d.get("accepted") is not True:
        die(f"rejeu après redémarrage : HTTP {c} {d}")
    print(f"  —      rejeu après redémarrage : HTTP {c}, Idempotent-Replayed={h.get('idempotent-replayed', 'non')}")
    print(L["key"])


def ack(hub, mp, out):
    gen = hub.generation(mp)
    k = str(uuid.uuid4())
    t = telemetry(mp, k)
    c, _, d = hub.write("POST", "/station/telemetry", t, k, gen)
    if c != 202 or d.get("accepted") is not True:
        die(f"télémétrie : HTTP {c} {d}")
    with open(os.path.join(out, "ack.json"), "w") as f:
        json.dump({"key": k, "gen": gen, "body": t, "response": d}, f)
    ok(f"télémétrie acceptée à la génération {gen} (acquittement supposé perdu)")


def after_gen(hub, mp, out):
    with open(os.path.join(out, "ack.json")) as f:
        A = json.load(f)
    now_gen = hub.generation(mp)
    if now_gen == A["gen"]:
        die("la génération de source n'a pas changé : essai sans objet")
    c, h, d = hub.write("POST", "/station/telemetry", A["body"], A["key"], A["gen"])
    if c != 202 or h.get("idempotent-replayed") != "true" or d != A["response"]:
        die(f"rejeu d'un acquittement perdu après changement de génération : HTTP {c} {d}")
    ok(f"génération {A['gen']} → {now_gen} : rejeu de la clé acceptée → réponse enregistrée (pas 412)")
    h = hashlib.sha256(json.dumps(A["body"]).encode()).hexdigest()
    c, _, o = hub.req("GET", f"/station/operations/{A['key']}?kind=telemetry&body_sha256={h}")
    if c != 200 or o.get("result") != A["response"] or o.get("source_generation") != A["gen"]:
        die(f"consultation après changement de génération : HTTP {c} {o}")
    ok(f"consultation sans effet après changement de génération : réponse enregistrée, "
       f"source_generation {A['gen']} d'origine")
    k = str(uuid.uuid4())
    c, _, d = hub.write("POST", "/station/telemetry", telemetry(mp, k), k, A["gen"])
    if c != 412 or d.get("code") != "generation_mismatch":
        die(f"clé nouvelle avec l'ancienne génération : HTTP {c} {d}")
    ok("clé nouvelle avec l'ancienne génération : 412 generation_mismatch")


def main():
    if len(sys.argv) < 5:
        print(__doc__)
        sys.exit(2)
    mode, base, mp, out = sys.argv[1:5]
    os.makedirs(out, exist_ok=True)
    hub = Hub(base, os.environ.get("STATION_TOKEN", ""))
    {"check": lambda: check(hub, mp), "lost": lambda: lost(hub, mp, out),
     "replay": lambda: replay(hub, mp, out), "ack": lambda: ack(hub, mp, out),
     "after-gen": lambda: after_gen(hub, mp, out)}[mode]()


if __name__ == "__main__":
    main()
