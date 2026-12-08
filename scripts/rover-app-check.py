#!/usr/bin/env python3
"""Essai des applications de flotte (contrat des rovers R2, R11), sans dépendance externe.

    ADMIN_JWT=… python3 scripts/rover-app-check.py http://127.0.0.1:18080

1. un opérateur crée une application (quota 12/min, 2 appareils au plus) : jeton ra1 rendu une fois ;
2. l'application enregistre un appareil ; le jeton de l'appareil lit sa session (200) ;
3. l'application ne voit que ses appareils et ne révoque pas ceux d'un autre (404) ;
4. plafond d'appareils : 422 too_many_devices ;
5. jeton d'application refusé sur une route d'appareil (403 wrong_audience) et dans l'URL (401) ;
6. quota de l'application : 429 quota_exceeded au-delà de 12 requêtes par minute ;
7. révocation de l'application avec ses appareils : jetons refusés (401 token_revoked).
Aucun secret n'est affiché. Code de sortie 0 si tout est conforme.
"""
import json
import os
import sys
import time
import urllib.error
import urllib.request


def raw(method, url, token=None, body=None):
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


def call(method, url, token=None, body=None):
    """Comme raw, mais attend une fois si le quota par adresse (essais précédents) est épuisé."""
    st, h, d = raw(method, url, token, body)
    if st == 429 and "adresse" in json.dumps(d, ensure_ascii=False):
        time.sleep(int(h.get("Retry-After", h.get("retry-after", "5"))) + 1)
        st, h, d = raw(method, url, token, body)
    return st, h, d


def fail(msg):
    print("ÉCHEC", msg)
    sys.exit(1)


def main():
    base = sys.argv[1].rstrip("/")
    admin = os.environ["ADMIN_JWT"]
    api = base + "/api/v1"

    st, _, a = call("POST", api + "/rover-apps", admin, {"name": "essai flotte", "quota_per_min": 12, "max_devices": 2})
    if st != 201 or not a["token"].startswith("ra1."):
        fail(f"création de l'application : {st} {a}")
    app, app_id = a["token"], a["id"]
    st, _, lst = call("GET", api + "/rover-apps", admin)
    if st != 200 or "token" in json.dumps(lst) or not any(x["id"] == app_id for x in lst["apps"]):
        fail("liste des applications (secret présent ou application absente)")

    # Un appareil d'un compte du hub, que l'application ne doit ni voir ni révoquer.
    st, _, other = call("POST", api + "/rover/devices", admin, {"name": "appareil du compte"})
    if st != 201:
        fail(f"appareil du compte : {st}")

    st, _, d1 = call("POST", api + "/rover/devices", app, {"name": "drone 1"})
    if st != 201 or not d1["token"].startswith("rv1."):
        fail(f"appareil créé par l'application : {st} {d1}")
    st, _, s = call("GET", api + "/rover/session", d1["token"])
    if st != 200:
        fail(f"session lue par l'appareil de l'application : {st} {s}")
    st, _, mine = call("GET", api + "/rover/devices", app)
    ids = [x["id"] for x in (mine or {}).get("devices", [])]
    if st != 200 or ids != [d1["id"]] or mine["devices"][0]["app_id"] != app_id:
        fail(f"l'application voit autre chose que ses appareils : {st} {ids}")
    st, _, e = call("DELETE", api + f"/rover/devices/{other['id']}", app)
    if st != 404:
        fail(f"l'application a révoqué un appareil d'un compte : {st}")
    st, _, d2 = call("POST", api + "/rover/devices", app, {"name": "drone 2"})
    st3, _, e = call("POST", api + "/rover/devices", app, {"name": "drone 3"})
    if st != 201 or st3 != 422 or e.get("code") != "too_many_devices":
        fail(f"plafond d'appareils : {st} puis {st3} {e}")

    st, _, e = call("GET", api + "/rover/session", app)
    if st != 403 or e.get("code") != "wrong_audience":
        fail(f"jeton d'application accepté sur une route d'appareil : {st} {e}")
    st, _, e = call("GET", api + f"/rover/devices?token={app}")
    if st != 401 or e.get("code") != "token_in_url":
        fail(f"jeton d'application dans l'URL : {st} {e}")

    # Quota propre à l'application : seau de 12 jetons rechargé à 12/min (1 toutes les 5 s). Des
    # requêtes envoyées l'une après l'autre ne le vident jamais si chacune prend plus de 5 s (jeton
    # vérifié par argon2 : c'est le cas sur un exécuteur de CI chargé, échecs du 11/11). On envoie
    # donc une rafale simultanée de 30 requêtes : au moins 13 arrivent dans la même seconde.
    # Le quota par adresse (60/min, compté avant celui de l'application) peut être presque vide
    # après les essais précédents, venus de la même adresse : sur une machine rapide, la rafale
    # butait sur lui (« pour cette adresse ») avant d'atteindre celui de l'application. Ces refus
    # ne disent rien du quota de l'application : ignorés, et la rafale est refaite une fois, après
    # 31 s (le seau de l'adresse a alors au moins 31 jetons, 13 suffisent).
    from concurrent.futures import ThreadPoolExecutor
    got = None
    for essai in range(2):
        with ThreadPoolExecutor(max_workers=30) as pool:
            replies = list(pool.map(lambda _: raw("GET", api + "/rover/devices", app), range(30)))
        par_adresse = 0
        for i, (st, h, e) in enumerate(replies):
            if st != 429:
                continue
            if e.get("code") == "quota_exceeded" and "adresse" in e.get("error", ""):
                par_adresse += 1
                continue
            if e.get("code") != "quota_exceeded" or "application" not in e.get("error", ""):
                fail(f"429 inattendu : {e}")
            got = (i, h.get("Retry-After") or h.get("retry-after"))
            break
        if got or not par_adresse:
            break
        time.sleep(31)
    if not got:
        fail("aucun 429 au-delà du quota de l'application")

    st, _, r = call("DELETE", api + f"/rover-apps/{app_id}?with_devices=true", admin)
    if st != 200 or r.get("devices_revoked") != 2:
        fail(f"révocation de l'application : {st} {r}")
    st, _, e = call("GET", api + "/rover/session", d1["token"])
    if st != 401 or e.get("code") != "token_revoked":
        fail(f"appareil d'une application révoquée encore accepté : {st} {e}")
    st, _, e = call("GET", api + "/rover/devices", app)
    if st != 401 or e.get("code") != "token_revoked":
        fail(f"application révoquée encore acceptée : {st} {e}")
    call("DELETE", api + f"/rover/devices/{other['id']}", admin)
    print(f"application de flotte : appareils propres seulement, plafond 2, 403 sur route d'appareil, "
          f"429 après {got[0] + 5} requêtes (Retry-After {got[1]} s), révocation avec ses appareils")


if __name__ == "__main__":
    main()
