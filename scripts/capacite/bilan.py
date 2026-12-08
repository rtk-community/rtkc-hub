#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Bilan d'un palier de la mesure de capacité : applique les seuils gelés du protocole
(docs/exploitation/capacite.md) aux relevés du dossier, écrit bilan.json et une ligne de tableau.

Sortie : 0 palier tenu ; 1 palier manqué ; 3 palier limité par le banc (ne compte pas).
"""
import argparse
import json
import os
import sys

COURTS = ("status", "generations", "fleet-context", "position-check")
USAGERS = ("liste des bases", "alertes", "détail d'une base", "/health")


def lire(chemin, defaut=None):
    try:
        with open(chemin, encoding="utf-8") as f:
            return f.read()
    except OSError:
        return defaut


def main():
    p = argparse.ArgumentParser()
    for o in ("n", "mesure", "qc", "connexions", "taille0", "taille1", "etranglements", "flux", "processus-sources", "usagers"):
        p.add_argument("--" + o, type=int, required=True)
    p.add_argument("--machine", required=True)
    p.add_argument("--dossier", required=True)
    a = p.parse_args()
    d = a.dossier
    manques, banc, b = [], [], {"stations": a.n, "machine": a.machine, "mesure_s": a.mesure, "usagers": a.usagers}

    # 1. Rovers (rapport de gnss-sim flotte : tout le palier, montée en charge comprise).
    f = json.loads(lire(os.path.join(d, "rapport-flotte.json"), "{}")).get("global")
    if not f:
        manques.append("rovers : pas de rapport de la flotte")
    else:
        en_defaut = f["jamais_connectes"] + f["sans_rtcm"] + f["interrompus"] + sum(f.get("erreurs", {}).values())
        b["rovers"] = {"lances": f["rovers"], "connexion_ms": f["connexion_ms"], "premier_rtcm_ms": f["premier_rtcm_ms"],
                       "age_correction_ms": f["age_correction_ms"], "en_defaut": en_defaut, "erreurs": f.get("erreurs", {}),
                       "reconnexions": f["reconnexions"]}
        age = f["age_correction_ms"]["p99"]
        if age is None or age > 3000:
            manques.append(f"rovers : âge des corrections p99 = {age} ms (> 3 000)")
        if en_defaut > 0.01 * f["rovers"]:
            manques.append(f"rovers : {en_defaut} rover(s) sur {f['rovers']} jamais servis, coupés ou en erreur (> 1 %)")

    # 2 et 3. Back-office et API des Stations.
    temps = json.loads(lire(os.path.join(d, "temps.json"), "{}"))
    b["temps"] = temps
    for route in USAGERS:
        t = temps.get(route)
        if not t:
            manques.append(f"back-office : aucun appel mesuré sur « {route} »"); continue
        if t["p95_ms"] > 1000 or t["p99_ms"] > 3000:
            manques.append(f"back-office « {route} » : p95 {t['p95_ms']} ms, p99 {t['p99_ms']} ms (seuils 1 000 et 3 000)")
        if t["erreurs_pct"] >= 0.1:
            manques.append(f"back-office « {route} » : {t['erreurs_pct']} % d'erreurs {t['codes']}")
    for route in COURTS + ("events (attente 30 s)",):
        t = temps.get(route)
        if not t:
            manques.append(f"API des Stations : aucun appel mesuré sur « {route} »"); continue
        if route in COURTS and t["p95_ms"] > 1000:
            manques.append(f"API des Stations « {route} » : p95 {t['p95_ms']} ms (> 1 000)")
        if t["erreurs_pct"] >= 0.1:
            manques.append(f"API des Stations « {route} » : {t['erreurs_pct']} % d'erreurs {t['codes']}")

    # 4. Contrôle qualité.
    attendues = a.n * a.mesure // 10
    b["qc"] = {"fenetres_ecrites": a.qc, "attendues": attendues, "pct": round(100 * a.qc / max(1, attendues), 1)}
    if a.qc < 0.95 * attendues:
        manques.append(f"contrôle qualité : {a.qc} fenêtres écrites sur {attendues} attendues ({b['qc']['pct']} %, seuil 95 %)")

    # 5. Santé : services, alertes.
    services = {}
    for ligne in (lire(os.path.join(d, "services.txt"), "") or "").splitlines():
        c = ligne.split()
        services[c[0]] = {"coeur_pct": int(c[1]), "memoire_max_avec_cache_mo": int(c[2]), "memoire_propre_mo": int(c[3]),
                          "redemarrages": c[4], "arret_memoire": c[5], "etat": c[6]}
        if c[0] in ("db", "caster", "backoffice", "qc") and (c[4] != "0" or c[5] != "false" or c[6] != "running"):
            manques.append(f"service {c[0]} : {c[4]} redémarrage(s), arrêt mémoire {c[5]}, état {c[6]}")
    b["services"] = services
    b["hub_coeur_pct"] = sum(v["coeur_pct"] for k, v in services.items() if k in ("db", "caster", "backoffice", "qc"))
    b["hub_etranglements_processeur"] = a.etranglements
    alertes = [l.split() for l in (lire(os.path.join(d, "alertes.txt"), "") or "").splitlines() if l.strip()]
    b["alertes"] = {c[0]: int(c[2]) for c in alertes}
    for c in alertes:
        if c[0].startswith(("base:silent", "qc:unreachable", "caster:down", "hub:")):
            manques.append(f"fausse alerte sous charge : {c[2]} × {c[0]} ({c[1]})")
    b["journaux_lignes_erreur"] = dict(l.split() for l in (lire(os.path.join(d, "journaux.txt"), "") or "").splitlines() if l.strip())
    b["postgresql_connexions_max"] = a.connexions
    b["flux_annonces_par_le_caster"] = a.flux
    if a.flux < a.n:
        manques.append(f"caster : {a.flux} flux annoncés sur {a.n} Stations à la fin de la mesure")

    # Base de données : croissance.
    b["base"] = {"croissance_mo": round((a.taille1 - a.taille0) / 1e6, 2),
                 "par_jour_go": round((a.taille1 - a.taille0) * 86400 / a.mesure / 1e9, 2), "taille_fin_mo": round(a.taille1 / 1e6, 1)}
    t0 = dict(l.split() for l in (lire(os.path.join(d, "tables-0.txt"), "") or "").splitlines() if l.strip())
    t1 = dict(l.split() for l in (lire(os.path.join(d, "tables-1.txt"), "") or "").splitlines() if l.strip())
    croissance = sorted(((int(t1[k]) - int(t0.get(k, 0)), k) for k in t1), reverse=True)[:5]
    b["base"]["tables_par_jour_go"] = {k: round(v * 86400 / a.mesure / 1e9, 3) for v, k in croissance if v > 0}

    # 6. Le banc lui-même : machine entière et chaque processus du générateur.
    try:
        o0, t0m = (int(x) for x in lire(os.path.join(d, "machine-0.txt")).split())
        o1, t1m = (int(x) for x in lire(os.path.join(d, "machine-1.txt")).split())
        b["machine_occupee_pct"] = round(100 * (o1 - o0) / max(1, t1m - t0m), 1)
        g0 = [int(x) for x in lire(os.path.join(d, "generateur-0.txt")).split()]
        g1 = [int(x) for x in lire(os.path.join(d, "generateur-1.txt")).split()]
        b["generateur_coeur_pct_max"] = max(round((y - x) / a.mesure, 1) for x, y in zip(g0, g1))
    except (OSError, ValueError, AttributeError):
        banc.append("charge du banc non relevée")
    if b.get("machine_occupee_pct", 0) >= 85:
        banc.append(f"machine d'essai occupée à {b['machine_occupee_pct']} %")
    if b.get("generateur_coeur_pct_max", 0) >= 85:
        banc.append(f"un processus du générateur occupe {b['generateur_coeur_pct_max']} % d'un cœur")
    creation = json.loads(lire(os.path.join(d, "creation.json"), "{}") or "{}")
    b["creation_des_bases_s"] = creation.get("duree_s")

    b["manques"], b["banc"] = manques, banc
    b["verdict"] = "limité par le banc" if banc else ("manqué" if manques else "tenu")
    with open(os.path.join(d, "bilan.json"), "w", encoding="utf-8") as f:
        json.dump(b, f, ensure_ascii=False, indent=1)

    r = b.get("rovers", {})
    pire = lambda routes, cle: max((temps[x][cle] for x in routes if x in temps), default=None)
    print(f"\n== Palier {a.n} Stations, machine « {a.machine} » : {b['verdict'].upper()}")
    print(f"  création des bases : {b['creation_des_bases_s']} s")
    print(f"  rovers : âge des corrections p50/p95/p99 = {r.get('age_correction_ms', {}).get('p50')}/{r.get('age_correction_ms', {}).get('p95')}/{r.get('age_correction_ms', {}).get('p99')} ms ; en défaut : {r.get('en_defaut')}")
    print(f"  back-office : pire p50/p95/p99 = {pire(USAGERS, 'p50_ms')}/{pire(USAGERS, 'p95_ms')}/{pire(USAGERS, 'p99_ms')} ms")
    print(f"  API des Stations (appels courts) : pire p50/p95/p99 = {pire(COURTS, 'p50_ms')}/{pire(COURTS, 'p95_ms')}/{pire(COURTS, 'p99_ms')} ms")
    print(f"  contrôle qualité : {b['qc']['pct']} % des fenêtres")
    print("  services (% d'un cœur ; mémoire propre, et maximum cache compris, en Mo) : "
          + " ; ".join(f"{k} {v['coeur_pct']} %, {v['memoire_propre_mo']} ({v['memoire_max_avec_cache_mo']}) Mo" for k, v in services.items()))
    print(f"  hub entier : {b['hub_coeur_pct']} % d'un cœur ; freiné par sa limite {a.etranglements} fois ; connexions PostgreSQL max : {a.connexions}")
    print(f"  base : +{b['base']['croissance_mo']} Mo pendant la mesure, soit {b['base']['par_jour_go']} Go par jour ; {b['base']['tables_par_jour_go']}")
    print(f"  banc : machine occupée à {b.get('machine_occupee_pct')} % ; générateur {b.get('generateur_coeur_pct_max')} % d'un cœur au plus")
    for m in manques:
        print(f"  MANQUE   {m}")
    for m in banc:
        print(f"  BANC     {m}")
    return 3 if banc else (1 if manques else 0)


if __name__ == "__main__":
    sys.exit(main())
