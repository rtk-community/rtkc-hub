#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Générateur de charge de la mesure de capacité (docs/exploitation/capacite.md).

  charge.py bases    --hub http://127.0.0.1:18080 --jeton-admin F --n 100 --sortie bases.json
  charge.py stations --station 127.0.0.1:18443 --ca ca.pem --bases bases.json --tranche 0/2
                     --mise-en-route 120 --mesure 300 --sortie stations-0.json
  charge.py usagers  --hub http://127.0.0.1:18080 --jeton-admin F --bases bases.json --n 5
                     --mise-en-route 120 --mesure 300 --sortie usagers.json
  charge.py resume   stations-*.json usagers.json

« bases » crée N bases (contrôle qualité activé, jeton de Station) et écrit leurs secrets dans
--sortie (mode 600 : mots de passe de source et jetons, à ne jamais copier ailleurs).
« stations » joue l'API des Stations au rythme d'une vraie Station (crates/station-core/src/
hub.rs) : état toutes les 10 s, générations 60 s, contexte de flotte 120 s, contrôle de position
300 s, attente d'événements de 30 s en boucle ; une connexion TLS neuve par appel.
« usagers » joue des utilisateurs du back-office : liste des bases, alertes, détail d'une base,
/health, 2 s de pause.
Seuls les appels partis pendant la fenêtre de mesure sont comptés. Bibliothèque standard
seulement. Boucle locale seulement.
"""
import argparse
import asyncio
import json
import os
import random
import ssl
import sys
import time
import urllib.parse


def local(adresse):
    if "127.0.0.1" not in adresse:
        sys.exit("essais sur 127.0.0.1 seulement")


async def appel(hote, port, chemin, jeton, ctx, delai, methode="GET", corps=None):
    """Un appel HTTP/1.1 sur une connexion neuve. Rend (code, secondes) ; code 0 = pas de réponse."""
    t0 = time.monotonic()
    w = None
    try:
        r, w = await asyncio.wait_for(asyncio.open_connection(hote, port, ssl=ctx), delai)
        tete = f"{methode} {chemin} HTTP/1.1\r\nHost: {hote}\r\nConnection: close\r\n"
        if jeton:
            tete += f"Authorization: Bearer {jeton}\r\n"
        donnees = b""
        if corps is not None:
            donnees = json.dumps(corps).encode()
            tete += f"Content-Type: application/json\r\nContent-Length: {len(donnees)}\r\n"
        w.write(tete.encode() + b"\r\n" + donnees)
        await w.drain()
        brut = await asyncio.wait_for(r.read(-1), delai)
        ligne = brut.split(b"\r\n", 1)[0].split()
        code = int(ligne[1]) if len(ligne) >= 2 and ligne[1].isdigit() else 0
        return code, time.monotonic() - t0, brut
    except (OSError, asyncio.TimeoutError, ssl.SSLError, ValueError):
        return 0, time.monotonic() - t0, b""
    finally:
        if w is not None:
            w.close()


def corps_json(brut):
    try:
        tete, _, corps = brut.partition(b"\r\n\r\n")
        if b"chunked" in tete.lower():
            morceaux, reste = [], corps
            while reste:
                taille, _, reste = reste.partition(b"\r\n")
                n = int(taille.split(b";")[0] or b"0", 16)
                if n == 0:
                    break
                morceaux.append(reste[:n])
                reste = reste[n + 2:]
            corps = b"".join(morceaux)
        return json.loads(corps)
    except (ValueError, IndexError):
        return None


class Releve:
    """Temps de réponse par route, pour les appels partis dans la fenêtre de mesure."""

    def __init__(self, debut, fin):
        self.debut, self.fin, self.t, self.codes = debut, fin, {}, {}

    def note(self, route, parti, code, duree):
        if not self.debut <= parti < self.fin:
            return
        self.t.setdefault(route, []).append(duree)
        c = self.codes.setdefault(route, {})
        c[str(code)] = c.get(str(code), 0) + 1

    def ecrire(self, chemin):
        with open(chemin, "w", encoding="ascii") as f:
            json.dump({"temps": self.t, "codes": self.codes}, f)


def hote_port(url):
    u = urllib.parse.urlsplit(url if "//" in url else "//" + url)
    return u.hostname, u.port


async def creer_bases(a):
    local(a.hub)
    hote, port = hote_port(a.hub)
    jeton = open(a.jeton_admin, encoding="ascii").read().strip()
    bases, verrou, erreurs = [], asyncio.Semaphore(a.ensemble), []
    t0 = time.monotonic()

    async def une(i):
        mp = f"C{i:05d}"
        lat, lon = 42.5 + (i % 100) * 0.07, -1.0 + (i // 100) * 0.07
        async with verrou:
            code, _, brut = await appel(hote, port, "/api/v1/bases", jeton, None, 120, "POST",
                                        {"mountpoint": mp, "lat": round(lat, 4), "lon": round(lon, 4)})
            d = corps_json(brut)
            if code not in (200, 201) or not d:
                erreurs.append((mp, code))
                return
            await appel(hote, port, f"/api/v1/bases/{mp}", jeton, None, 120, "PATCH", {"qc_enabled": True})
            code, _, brut = await appel(hote, port, f"/api/v1/bases/{mp}/station-tokens", jeton, None, 120, "POST",
                                        {"scopes": ["status:read", "telemetry:write", "operations:read"], "expires_days": 2})
            j = corps_json(brut)
            if code not in (200, 201) or not j:
                erreurs.append((mp, code))
                return
            bases.append({"mp": mp, "lat": round(lat, 4), "lon": round(lon, 4),
                          "source": d["source_credentials"]["password"], "jeton": j["token"]})

    await asyncio.gather(*(une(i) for i in range(1, a.n + 1)))
    bases.sort(key=lambda b: b["mp"])
    fd = os.open(a.sortie, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    with os.fdopen(fd, "w", encoding="ascii") as f:
        json.dump(bases, f)
    print(json.dumps({"bases_creees": len(bases), "erreurs": len(erreurs), "duree_s": round(time.monotonic() - t0, 1),
                      "premieres_erreurs": erreurs[:5]}))
    return 0 if len(bases) == a.n else 1


async def jouer_stations(a):
    local(a.station)
    hote, port = hote_port(a.station)
    ctx = ssl.create_default_context(cafile=a.ca)
    i, k = (int(x) for x in a.tranche.split("/"))
    bases = [b for n, b in enumerate(json.load(open(a.bases, encoding="ascii"))) if n % k == i]
    depart = time.monotonic()
    releve = Releve(depart + a.mise_en_route, depart + a.mise_en_route + a.mesure)
    fin = releve.fin

    async def periodique(b, route, chemin, periode):
        await asyncio.sleep(random.random() * min(periode, a.mise_en_route or periode))
        while time.monotonic() < fin:
            parti = time.monotonic()
            code, duree, _ = await appel(hote, port, chemin, b["jeton"], ctx, 30)
            releve.note(route, parti, code, duree)
            await asyncio.sleep(max(0.0, periode - (time.monotonic() - parti)))

    async def evenements(b):
        await asyncio.sleep(random.random() * 30)
        apres = 0
        while time.monotonic() < fin:
            parti = time.monotonic()
            code, duree, brut = await appel(hote, port, f"/api/v1/station/events?after={apres}&wait_s=30", b["jeton"], ctx, 45)
            releve.note("events (attente 30 s)", parti, code, duree)
            d = corps_json(brut) if code == 200 else None
            if isinstance(d, dict) and isinstance(d.get("next_after"), int):
                apres = d["next_after"]
            if code != 200:
                await asyncio.sleep(5)

    taches = []
    for b in bases:
        taches += [periodique(b, "status", "/api/v1/station/status", 10),
                   periodique(b, "generations", "/api/v1/station/generations", 60),
                   periodique(b, "fleet-context", "/api/v1/station/fleet-context", 120),
                   periodique(b, "position-check", "/api/v1/station/position-check", 300),
                   evenements(b)]
    await asyncio.gather(*taches)
    releve.ecrire(a.sortie)
    return 0


async def jouer_usagers(a):
    local(a.hub)
    hote, port = hote_port(a.hub)
    jeton = open(a.jeton_admin, encoding="ascii").read().strip()
    noms = [b["mp"] for b in json.load(open(a.bases, encoding="ascii"))]
    depart = time.monotonic()
    releve = Releve(depart + a.mise_en_route, depart + a.mise_en_route + a.mesure)

    async def usager():
        await asyncio.sleep(random.random() * 2)
        while time.monotonic() < releve.fin:
            for route, chemin, j in (("liste des bases", "/api/v1/bases", jeton), ("alertes", "/api/v1/alerts", jeton),
                                     ("détail d'une base", f"/api/v1/bases/{random.choice(noms)}", jeton),
                                     ("/health", "/health", None)):
                parti = time.monotonic()
                code, duree, _ = await appel(hote, port, chemin, j, None, 30)
                releve.note(route, parti, code, duree)
            await asyncio.sleep(2)

    await asyncio.gather(*(usager() for _ in range(a.n)))
    releve.ecrire(a.sortie)
    return 0


def centile(v, p):
    if not v:
        return None
    v = sorted(v)
    return v[min(len(v) - 1, int(round(p / 100 * (len(v) - 1))))]


def resume(a):
    temps, codes = {}, {}
    for f in a.fichiers:
        d = json.load(open(f, encoding="ascii"))
        for r, v in d["temps"].items():
            temps.setdefault(r, []).extend(v)
        for r, c in d["codes"].items():
            for code, n in c.items():
                codes.setdefault(r, {})[code] = codes.setdefault(r, {}).get(code, 0) + n
    sortie = {}
    for r in sorted(temps):
        n = len(temps[r])
        bons = sum(k for c, k in codes[r].items() if c.startswith("2"))
        refus = codes[r].get("429", 0)
        sortie[r] = {"appels": n, "p50_ms": round(centile(temps[r], 50) * 1000), "p95_ms": round(centile(temps[r], 95) * 1000),
                     "p99_ms": round(centile(temps[r], 99) * 1000), "erreurs": n - bons - refus, "refus_429": refus,
                     "erreurs_pct": round(100 * (n - bons - refus) / n, 3), "codes": codes[r]}
    print(json.dumps(sortie, ensure_ascii=False, indent=1))
    return 0


def main():
    p = argparse.ArgumentParser()
    s = p.add_subparsers(dest="cmd", required=True)
    b = s.add_parser("bases")
    b.add_argument("--hub", required=True); b.add_argument("--jeton-admin", required=True)
    b.add_argument("--n", type=int, required=True); b.add_argument("--sortie", required=True)
    b.add_argument("--ensemble", type=int, default=4)
    st = s.add_parser("stations")
    st.add_argument("--station", required=True); st.add_argument("--ca", required=True)
    st.add_argument("--bases", required=True); st.add_argument("--tranche", default="0/1")
    u = s.add_parser("usagers")
    u.add_argument("--hub", required=True); u.add_argument("--jeton-admin", required=True)
    u.add_argument("--bases", required=True); u.add_argument("--n", type=int, required=True)
    for x in (st, u):
        x.add_argument("--mise-en-route", type=float, default=120); x.add_argument("--mesure", type=float, default=300)
        x.add_argument("--sortie", required=True)
    r = s.add_parser("resume")
    r.add_argument("fichiers", nargs="+")
    a = p.parse_args()
    if a.cmd == "resume":
        return resume(a)
    rc = asyncio.run({"bases": creer_bases, "stations": jouer_stations, "usagers": jouer_usagers}[a.cmd](a))
    # Le dernier relevé du pilote peut arriver après la dernière réponse HTTP.
    # Laisser le processus mesurable sans émettre d'appel supplémentaire.
    fin = os.environ.get("CAPACITE_FIN")
    if fin and a.cmd in ("usagers", "stations"):
        limite = time.monotonic() + 120
        while not os.path.exists(fin) and time.monotonic() < limite:
            time.sleep(0.25)
    return rc


if __name__ == "__main__":
    sys.exit(main())
