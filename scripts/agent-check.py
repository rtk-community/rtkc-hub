#!/usr/bin/env python3
"""Essai des comptes IA (agents comme un agent) : lecture, propositions validées par un opérateur.

    ADMIN_JWT=… python3 scripts/agent-check.py http://127.0.0.1:18080 SIM1

1. un administrateur crée un agent : jeton ai1 rendu une fois ;
2. l'agent lit (bases, vue d'ensemble) mais ne peut rien changer (403), ni lire les traces d'un
   rover, ni passer son jeton dans l'URL (401) ;
3. il propose : changement d'état de la base, note d'analyse ; genre inconnu refusé (400) ;
4. il ne peut pas approuver lui-même (403) ; l'administrateur approuve : la base change d'état au
   nom de l'opérateur, motif « agent:<n°> » ; la note est marquée lue ;
5. révocation : le jeton est refusé ; le compte fantôme ne peut pas se connecter par mot de passe.
Aucun secret n'est affiché. Code de sortie 0 si tout est conforme.
"""
import json
import os
import sys
import urllib.error
import urllib.request


def call(method, url, token=None, body=None):
    data = json.dumps(body).encode() if body is not None else None
    r = urllib.request.Request(url, data=data, method=method)
    if token:
        r.add_header("Authorization", "Bearer " + token)
    if data is not None:
        r.add_header("Content-Type", "application/json")
    try:
        with urllib.request.urlopen(r, timeout=30) as resp:
            return resp.status, json.loads(resp.read() or b"null")
    except urllib.error.HTTPError as e:
        return e.code, json.loads(e.read() or b"null")


def fail(msg):
    print("ÉCHEC", msg)
    sys.exit(1)


def main():
    api = sys.argv[1].rstrip("/") + "/api/v1"
    mp = sys.argv[2]
    admin = os.environ["ADMIN_JWT"]

    st, a = call("POST", api + "/agents", admin, {"name": "un agent essai", "missions": "revue des flux", "expires_days": 7})
    if st != 200 or not a["token"].startswith("ai1."):
        fail(f"création de l'agent : {st} {a}")
    tok, agent_id = a["token"], a["id"]
    st, lst = call("GET", api + "/agents", admin)
    if st != 200 or "token" in json.dumps(lst) or not any(x["id"] == agent_id for x in lst["agents"]):
        fail("liste des agents (secret présent ou agent absent)")
    st, users = call("GET", api + "/users", admin)
    if any(u["username"].startswith("ia-") for u in users):
        fail("compte fantôme de l'agent dans la liste des utilisateurs")

    st, b = call("GET", api + "/bases", tok)
    if st != 200:
        fail(f"lecture des bases par l'agent : {st}")
    st, br = call("GET", api + "/agent/brief", tok)
    if st != 200 or not any(x["mountpoint"] == mp for x in br["bases"]):
        fail(f"vue d'ensemble : {st} {str(br)[:200]}")
    txt = json.dumps(br)
    if "ref_x" in txt or '"lat"' in txt or '"ip"' in txt:
        fail("la vue d'ensemble contient une position ou une adresse")
    for method, path, want in [("POST", f"/bases/{mp}/state", 403), ("GET", "/rovers/1", 403),
                               ("GET", "/moderation/flags", 403), ("DELETE", f"/agents/{agent_id}", 403)]:
        st, e = call(method, api + path, tok, {"state": "degraded"} if method == "POST" else None)
        if st != want:
            fail(f"agent : {method} {path} → {st} (attendu {want})")
    st, _ = call("GET", api + f"/bases?token={tok}")
    if st != 401:
        fail(f"jeton d'agent dans l'URL accepté : {st}")

    st, e = call("POST", api + "/agent/proposals", tok, {"kind": "supprimer_tout", "title": "x", "rationale": "y"})
    if st != 400:
        fail(f"genre de proposition inconnu accepté : {st}")
    st, p1 = call("POST", api + "/agent/proposals", tok, {
        "kind": "set_state", "mountpoint": mp, "params": {"state": "degraded"},
        "title": f"{mp} : flux à surveiller", "rationale": "essai : époques irrégulières depuis 10 min",
        "evidence": {"jitter_s": 0.4}})
    st2, p2 = call("POST", api + "/agent/proposals", tok, {
        "kind": "note", "title": "Revue du réseau", "rationale": "aucun écart notable"})
    if st != 200 or st2 != 200:
        fail(f"propositions : {st} {p1} / {st2} {p2}")
    st, lst = call("GET", api + "/agent/proposals", admin)
    if st != 200 or lst["pending"] < 2:
        fail(f"propositions en attente : {st} {lst}")
    st, al = call("GET", api + "/alerts?open=true", admin)
    keys = json.dumps(al)
    if f"agent:proposal:{p1['id']}" not in keys:
        fail("pas d'alerte d'information pour la proposition")
    st, _ = call("POST", api + f"/agent/proposals/{p1['id']}/approve", tok)
    if st != 403:
        fail(f"un agent a approuvé sa propre proposition : {st}")

    st, r = call("POST", api + f"/agent/proposals/{p1['id']}/approve", admin)
    if st != 200 or r["status"] != "approved":
        fail(f"approbation : {st} {r}")
    st, base = call("GET", api + f"/bases/{mp}", admin)
    if base.get("state") != "degraded":
        fail(f"état de {mp} après approbation : {base.get('state')}")
    st, r2 = call("POST", api + f"/agent/proposals/{p1['id']}/approve", admin)
    if st != 409:
        fail(f"proposition approuvée deux fois : {st}")
    st, r = call("POST", api + f"/agent/proposals/{p2['id']}/approve", admin)
    if st != 200 or r["status"] != "noted":
        fail(f"note : {st} {r}")
    call("POST", api + f"/bases/{mp}/state", admin, {"state": "active"})

    st, _ = call("DELETE", api + f"/agents/{agent_id}", admin)
    st2, _ = call("GET", api + "/bases", tok)
    if st != 200 or st2 != 401:
        fail(f"révocation : {st} puis {st2}")
    st, _ = call("POST", api + "/auth/login", None, {"username": f"ia-{agent_id.lower()}", "password": "!"})
    if st != 401:
        fail(f"connexion par mot de passe du compte fantôme : {st}")
    print(f"agent IA : lecture et vue d'ensemble sans position, écriture refusée (403), proposition approuvée "
          f"par l'opérateur ({mp} dégradée, motif agent:{p1['id']}), note lue, révocation effective")


if __name__ == "__main__":
    main()
