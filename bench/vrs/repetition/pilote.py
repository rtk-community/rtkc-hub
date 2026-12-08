# -*- coding: utf-8 -*-
"""Pilote de la répétition : déclare les bases au hub local et fixe l'horloge simulée.

Tourne dans le réseau Docker interne de la répétition. Lit /partage/positions (une ligne
« NOM lat lon alt » par station), crée au back-office toutes les stations sauf la cible, et
écrit dans /partage : bases, publiees, mdp, proche, sonde, decalage, depart.

Station témoin (TEMOIN, facultatif) : retirée des bases du cœur, publiée sur le caster comme les
autres. Dans le banc elle est souvent la cible, où se trouve aussi le rover : elle est déclarée au
hub à une position lointaine pour que le caster ne la serve jamais comme « base la plus proche »
(le service, lui, lit sa vraie position dans son flux, 1005). En exploitation, la base témoin
reste une base ordinaire pour ses usagers.
"""
import json
import math
import os
import sys
import time
import urllib.request
from datetime import date, datetime, timedelta, timezone

HUB = "http://backoffice:8080"
SECONDES_INTERCALAIRES = 18  # temps GPS - UTC, inchangé depuis 2017


def appel(chemin, corps=None, jeton=None):
    donnees = json.dumps(corps).encode() if corps is not None else None
    req = urllib.request.Request(HUB + chemin, data=donnees)
    if corps is not None:
        req.add_header("content-type", "application/json")
    if jeton:
        req.add_header("authorization", "Bearer " + jeton)
    with urllib.request.urlopen(req, timeout=20) as rep:
        texte = rep.read().decode()
    return json.loads(texte) if texte else None


def attendre_hub():
    for _ in range(120):
        try:
            urllib.request.urlopen(HUB + "/health", timeout=3).read()
            return
        except Exception:
            time.sleep(1)
    sys.exit("pilote : le back-office ne répond pas")


def distance_km(a, b):
    lat1, lon1, lat2, lon2 = map(math.radians, (a[0], a[1], b[0], b[1]))
    h = math.sin((lat2 - lat1) / 2) ** 2 + math.cos(lat1) * math.cos(lat2) * math.sin((lon2 - lon1) / 2) ** 2
    return 2 * 6371.0 * math.asin(math.sqrt(h))


def ecrire(nom, texte):
    with open("/partage/" + nom + ".tmp", "w", encoding="utf-8") as f:
        f.write(texte)
    os.replace("/partage/" + nom + ".tmp", "/partage/" + nom)


def main():
    cible = os.environ["CIBLE"]
    marge = float(os.environ.get("MARGE_S", "45"))
    stations = {}
    with open("/partage/positions", encoding="utf-8") as f:
        for ligne in f:
            p = ligne.split()
            if len(p) == 4:
                stations[p[0]] = (float(p[1]), float(p[2]), float(p[3]))
    if cible not in stations:
        sys.exit("pilote : cible %s absente des positions" % cible)
    temoin = os.environ.get("TEMOIN", "").strip()
    if temoin and temoin not in stations:
        sys.exit("pilote : témoin %s absent des positions" % temoin)
    bases = [n for n in stations if n not in (cible, temoin)]
    publiees = bases + ([temoin] if temoin else [])

    attendre_hub()
    jeton = appel("/api/v1/auth/login", {"username": "admin", "password": "repetition-admin"})["token"]
    mdp = {}
    for nom in publiees:
        lat, lon, _ = stations[nom] if nom != temoin else (0.0, 0.0, 0.0)
        rep = appel("/api/v1/bases", {"mountpoint": nom, "lat": round(lat, 5), "lon": round(lon, 5)}, jeton)
        mdp[nom] = rep["source_credentials"]["password"]
    time.sleep(3)  # le caster recharge ses fichiers

    proche = min(bases, key=lambda n: distance_km(stations[n], stations[cible]))
    km = distance_km(stations[proche], stations[cible])
    annee, jjj = os.environ["JOUR"].split("-")
    jour = date(int(annee), 1, 1) + timedelta(days=int(jjj) - 1)
    minuit = datetime.combine(jour, datetime.min.time(), timezone.utc)
    debut_unix = minuit.timestamp() + float(os.environ["DEBUT_H"]) * 3600.0 - SECONDES_INTERCALAIRES
    depart = time.time() + marge
    decalage = depart - debut_unix

    ecrire("bases", ",".join(bases))
    ecrire("publiees", ",".join(publiees))
    ecrire("mdp", ",".join("%s=%s" % (n, mdp[n]) for n in publiees))
    ecrire("proche", proche)
    ecrire("sonde", "%.8f,%.8f,%.4f" % stations[cible])
    ecrire("decalage", "%.3f" % decalage)
    ecrire("depart", "%.3f" % depart)
    resume = {
        "cible": cible,
        "position_cible": stations[cible],
        "bases": bases,
        "base_proche": proche,
        "temoin": temoin or None,
        "distance_proche_km": round(km, 2),
        "jour": os.environ["JOUR"],
        "debut_h": float(os.environ["DEBUT_H"]),
        "decalage_s": decalage,
        "depart_utc": datetime.fromtimestamp(depart, timezone.utc).isoformat(),
    }
    with open("/sortie/pilote.json", "w", encoding="utf-8") as f:
        json.dump(resume, f, ensure_ascii=False, indent=2)
    print("pilote : %d bases déclarées, cible %s, base proche %s à %.1f km" % (len(bases), cible, proche, km))


if __name__ == "__main__":
    main()
