# SPDX-License-Identifier: AGPL-3.0-or-later
"""Initialise le seul Hub fictif puis émet des relevés publics en lecture seule."""
import json
import math
import os
import secrets
import time
from datetime import datetime, timezone
from http.client import HTTPConnection, HTTPException
from pathlib import Path

DOSSIER = Path("/fictif")
BANC = ["FICTIF-R1", "FICTIF-R2", "FICTIF-R3"]
BASES = BANC + ["FICTIF-A", "FICTIF-B", "FICTIF-C"]
NOMBRE = int(os.getenv("DEMO_BASES", "6"))
ROVERS = int(os.getenv("DEMO_ROVERS", "3"))
if not (6 <= NOMBRE <= 50 and 0 <= ROVERS <= 200):
    raise ValueError("Taille de démonstration hors limites")
BASES += [f"FICTIF-{i:02d}" for i in range(7, NOMBRE + 1)]


def preparer():
    os.umask(0o077)
    os.chdir(DOSSIER)
    Path("gen").mkdir()
    admin, mapi = secrets.token_hex(24), secrets.token_hex(24)
    Path("gen/source.auth").write_text(f"admin:admin:{mapi}\n")
    Path("host.auth").write_text("# fictif\n")
    for fichier in ["bloc", "gen/blocklist"]:
        Path(fichier).write_text("127.0.0.1 -1\n")
    for fichier in ["entete", "gen/sourcetable.dat"]:
        Path(fichier).write_text("CAS;127.0.0.1;2101;FICTIF;FICTIF;0;FRA;43.95;4.81;0.0.0.0;0;FICTIF\n")
    Path("caster.yaml").write_text("""listen:
  - port: 2101
    ip: 127.0.0.1
host_auth_file: /fictif/host.auth
blocklist_file: /fictif/gen/blocklist
source_auth_file: /fictif/gen/source.auth
sourcetable_file: /fictif/gen/sourcetable.dat
access_log: /dev/null
log: /dev/stderr
log_level: WARNING
admin_user: admin
""")
    Path("config").write_text(f"export MAPI_PASSWORD={mapi} ADMIN_PASSWORD={admin} JWT_SECRET={secrets.token_hex(48)}\n")
    return admin


def api(route, jeton=None, corps=None):
    # Pas de mandataire, de résolution réseau ni de redirection.
    connexion = HTTPConnection("127.0.0.1", 8080, timeout=4)
    entetes = {"Content-Type": "application/json"}
    if jeton:
        entetes["Authorization"] = "Bearer " + jeton
    try:
        connexion.request("POST" if corps else "GET", "/api/v1/" + route,
                          json.dumps(corps) if corps else None, entetes)
        reponse = connexion.getresponse()
        if reponse.status == 401:
            raise PermissionError("Session du Hub fictif expirée")
        if reponse.status // 100 != 2:
            raise RuntimeError(f"{route} : HTTP {reponse.status}")
        return json.load(reponse)
    finally:
        connexion.close()


def peupler(admin):
    for _ in range(120):
        try:
            jeton = api("auth/login", corps={"username": "admin", "password": admin})["token"]
            break
        except (OSError, HTTPException):
            time.sleep(1)
    else:
        raise RuntimeError("Démarrage du Hub fictif trop long")
    latitudes = [43.95] * 3 + [43.96, 43.97, 43.98] + [44 + i / 100 for i in range(NOMBRE - 6)]
    for mp, latitude in zip(BASES, latitudes, strict=True):
        base = api("bases", jeton, {"mountpoint": mp, "lat": latitude, "lon": 4.81})
        Path(mp).write_text(base["source_credentials"]["password"])
    api("benches", jeton, {"name": "FICTIF", "description": "Trois récepteurs fictifs, une antenne",
                           "mountpoints": BANC})
    # La simulation lit ces deux fichiers seulement après le signal de disponibilité.
    Path("sources").write_text("".join(f"{mp} {lat:.2f}\n" for mp, lat in zip(BASES, latitudes, strict=True)))
    Path("nombre-rovers").write_text(str(ROVERS))
    Path("banc").touch()
    return jeton


def positions(bancs):
    banc = next(b for b in bancs if b["name"] == "FICTIF")
    if set(banc["mountpoints"]) != set(BANC):
        raise ValueError("Membres du banc inattendus")
    comparaison = banc.get("comparison")
    if not comparaison:
        return {}
    date = datetime.fromisoformat(comparaison["at"])
    if not 0 <= (datetime.now(timezone.utc) - date).total_seconds() < 65:
        return {}
    resultat = {}
    for membre in comparaison["members"]:
        mp = membre["mountpoint"]
        xy = [membre.get(k) for k in ("east_m", "north_m")]
        if mp in BANC and all(isinstance(v, (float, int)) and math.isfinite(v) for v in xy):
            resultat[mp] = xy
    return resultat


def releve(jeton, precedents, derniers):
    statut = api("caster/status", jeton)
    if not statut["up"]:
        raise ValueError("Caster fictif indisponible")
    locaux = ((statut.get("livesources") or {}).get("LOCAL") or {}).get("livesources") or {}
    compteurs = {s["mountpoint"]: s["npackets"] for s in locaux.values()
                 if s["state"] == "RUNNING" and s["mountpoint"] in BASES}
    instant = time.monotonic()
    for mp, nombre in compteurs.items():
        if mp in precedents and nombre > precedents[mp]:
            derniers[mp] = instant
    precedents.clear()
    precedents.update(compteurs)
    ages = {mp: int(instant - derniers[mp]) if mp in derniers else None for mp in BASES}
    # Un rover ne compte que si sa dernière lecture terminée a reçu des octets.
    rovers = []
    for i in range(1, ROVERS + 1):
        fichier = Path(f"rover{i}")
        if fichier.exists() and 0 <= time.time() - fichier.stat().st_mtime < 10:
            rovers.append(int(fichier.read_text()))
        else:
            rovers.append(None)
    banc = positions(api("benches?detail=true", jeton))
    return {"ages": ages, "rovers": rovers, "banc": banc}


if __name__ == "__main__":
    admin = preparer()
    token = peupler(admin)
    compteurs, derniers = {}, {}
    while True:
        try:
            if not token:
                token = api("auth/login", corps={"username": "admin", "password": admin})["token"]
            etat = releve(token, compteurs, derniers)
        except PermissionError:
            token = None
            etat = None
        except (OSError, HTTPException, RuntimeError, ValueError):
            etat = None
        print("FICTIF " + json.dumps(etat, allow_nan=False))
        time.sleep(2)
