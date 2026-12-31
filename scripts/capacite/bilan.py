#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Bilan d'un palier, selon docs/exploitation/capacite.md."""
import argparse
import json
import math
from pathlib import Path
import sys

import ressources as res

COURTS = ("status", "generations", "fleet-context", "position-check")
USAGERS = ("liste des bases", "alertes", "détail d'une base", "/health")
ATTENTE = "events (attente 30 s)"


def coupures(detail, n):
    """Lire le détail sans jamais recopier un identifiant ou des coordonnées dans le bilan."""
    vus = set()
    longs = inconnus = jamais = 0
    reco = None
    for ligne in detail:
        r = json.loads(ligne)
        identifiant = res.entier(r["id"])
        if identifiant in vus:
            raise ValueError("rover répété")
        vus.add(identifiant)
        if r.get("reconnexion_ms_max") is not None:
            v = nombre(r["reconnexion_ms_max"])
            reco = v if reco is None else max(reco, v)
        if r["premier_rtcm_ms"] is None:
            jamais += 1
            continue
        if "coupures_plus_10s" in r and "coupure_max_ms" in r:
            nb_coupures = res.entier(r["coupures_plus_10s"])
            duree = r["coupure_max_ms"]
            if (isinstance(duree, bool) or not math.isfinite(duree) or duree < 0
                    or (duree > 10000) != (nb_coupures > 0)):
                raise ValueError("durée incohérente")
            longs += int(nb_coupures > 0)
        else:
            inconnus += 1
    if len(vus) != n or not n:
        raise ValueError("effectif incomplet")
    return {"jamais_servis": jamais, "reconnexion_ms_max": reco, "certains": longs, "indetermines": inconnus,
            "plus_de_10s": None if inconnus else longs,
            "moins_de_un_pct": False if 100 * longs >= n else None if inconnus else True}


def verdict(echecs, limites, absents):
    if echecs:
        return 1, "manqué"
    if absents:
        return 4, "non concluant"
    if limites:
        return 3, "limité par le banc"
    return 0, "tenu"


def nombre(x):
    if isinstance(x, bool) or not math.isfinite(x) or x < 0:
        raise ValueError("nombre invalide")
    return x


def calcul(d, n, mesure, machine, usagers, compteurs, detail):
    echecs, limites, absents = [], [], []
    b = {"stations": n, "machine": machine, "mesure_s": mesure, "usagers": usagers}

    def lu(cle, fn):
        try:
            return fn()
        except res.ERREURS as e:
            absents.append(cle + " (" + type(e).__name__ + ")")
            return None

    def texte(nom):
        return (d / nom).read_text(encoding="utf-8")

    def objet(nom):
        v = json.loads(texte(nom))
        if not isinstance(v, dict):
            raise ValueError("objet attendu")
        return v

    # Les contrôles sont indépendants. Une lacune ne doit masquer aucun échec déjà observable.
    points = []
    for ligne in (lu("ressources", lambda: texte("ressources.jsonl")) or "").splitlines():
        p = lu("échantillon", lambda: json.loads(ligne))
        if isinstance(p, dict) and isinstance(p.get("services"), dict):
            points.append(p)
        else:
            absents.append("échantillon")
    b.update(res.synthese(points, n, absents, echecs))
    b["revision"] = compteurs.get("revision")
    lu("cadence du relevé", lambda: res.reguliere(points, mesure))
    for nom in b["services"]:
        lu("cadence " + nom, lambda: res.reguliere([p["services"][nom] for p in points], mesure))
    if len(points) != (mesure + 4) // 5 + 1:
        absents.append("série incomplète")
    cles = ["machine_occupee_pct", "generateur_coeur_pct_max"]
    if n and b["services"]["rovers"]:
        b["rovers_coeur_pct"] = b["services"]["rovers"]["coeur_pct"]
        cles.append("rovers_coeur_pct")
    if n and points and points[0].get("cpus_conteneurs"):
        def cpus(noms):
            return set().union(*(points[0]["services"][k]["capacite"]["processeurs"] for k in noms))
        if lu("processeurs partagés", lambda: cpus(res.HUB) & cpus(res.SIM)):
            cles.append("conteneurs_occupee_pct")
    for cle in cles:
        if b[cle] is not None and b[cle] >= 85:
            limites.append(f"{cle} à {b[cle]} %")

    for cle in ("qc", "connexions", "taille0", "taille1", "flux", "processus_sources"):
        if not n and cle == "processus_sources":
            continue
        b[cle] = lu(cle, lambda: res.entier(compteurs[cle]))
    if (d / "defauts-banc.txt").exists():
        absents.append("générateur arrêté en erreur")
    if n and b["processus_sources"] != n:
        absents.append("effectif des sources")
    if (d / "bornes-sql.txt").exists():
        bornes = lu("bornes SQL", lambda: [res.entier(x) for x in texte("bornes-sql.txt").split()])
        b["bornes_sql_s"] = bornes
        if not bornes or len(bornes) != 2 or bornes[1] <= bornes[0] or abs(bornes[1] - bornes[0] - mesure) > 2:
            absents.append("horloge SQL incohérente")
        else:
            mesure = b["mesure_s"] = bornes[1] - bornes[0]
    b["postgresql_connexions_max"] = b["connexions"]
    b["flux_annonces_par_le_caster"] = b["flux"]
    if b["flux"] is not None and b["flux"] < n:
        echecs.append(f"caster : {b['flux']} flux annoncés sur {n}")
    if b["taille0"] is not None and b["taille1"] is not None:
        delta = b["taille1"] - b["taille0"]
        b["base"] = {"croissance_mo": round(delta / 1e6, 2), "taille_fin_mo": round(b["taille1"] / 1e6, 1),
                     "par_jour_go": round(delta * 86400 / mesure / 1e9, 2)}
        def tables(nom):
            lignes = dict(l.split() for l in texte(nom).splitlines() if l.strip())
            if not lignes:
                raise ValueError("aucune table")
            return {k: res.entier(v) for k, v in lignes.items()}
        t0 = lu("tables initiales", lambda: tables("tables-0.txt"))
        t1 = lu("tables finales", lambda: tables("tables-1.txt"))
        if t0 and t1:
            croissance = sorted(((v - t0.get(k, 0), k) for k, v in t1.items()), reverse=True)[:5]
            b["base"]["tables_par_jour_go"] = {k: round(v * 86400 / mesure / 1e9, 3) for v, k in croissance if v > 0}

    attendues = n * mesure // 10
    qc = b["qc"]
    b["qc"] = {"fenetres_ecrites": qc, "attendues": attendues,
               "pct": round(100 * qc / attendues, 1) if attendues and qc is not None else None}
    if qc is not None and qc < 0.95 * attendues:
        echecs.append(f"contrôle qualité : {qc} fenêtres sur {attendues}")
    b["alertes"] = {}
    for ligne in (lu("alertes", lambda: texte("alertes.txt")) or "").splitlines():
        if not ligne.strip():
            continue
        try:
            cle, niveau, occurrences = ligne.split()
            b["alertes"][cle] = res.entier(occurrences)
            if cle.startswith(("base:silent", "qc:unreachable", "caster:down", "hub:")):
                echecs.append(f"fausse alerte sous charge : {occurrences} × {cle} ({niveau})")
        except ValueError:
            absents.append("alerte invalide")
    journaux = lu("journaux", lambda: dict(l.split() for l in texte("journaux.txt").splitlines() if l.strip()))
    b["journaux_lignes_erreur"] = {k: lu("journal " + k, lambda: res.entier(journaux[k])) for k in res.HUB}

    if n:
        b["creation_des_bases_s"] = lu("création", lambda: nombre(objet("creation.json")["duree_s"]))
        rapport = lu("flotte", lambda: objet("rapport-flotte.json")["global"])
        r = b["rovers"] = {}
        for cle in ("rovers", "connexion_ms", "premier_rtcm_ms", "age_correction_ms", "erreurs", "reconnexions"):
            r[cle if cle != "rovers" else "lances"] = lu(cle, lambda: rapport[cle])
        if r["lances"] != n:
            absents.append("effectif de la flotte")
        age = lu("âge p99", lambda: r["age_correction_ms"]["p99"])
        if r["age_correction_ms"] is not None and age is None:
            # L'absence explicite de toute correction reste un échec historique.
            if "p99" in r["age_correction_ms"]:
                echecs.append("rovers : âge p99 absent")
        elif age is not None:
            valeur = lu("âge", lambda: nombre(age))
            if valeur is not None and valeur > 3000:
                echecs.append("rovers : âge p99 supérieur à 3 000 ms")
        def defauts():
            return (sum(res.entier(rapport[k]) for k in ("jamais_connectes", "sans_rtcm", "interrompus"))
                    + sum(res.entier(v) for v in rapport["erreurs"].values()))
        nb = r["en_defaut"] = lu("défauts rovers", defauts)
        lances = lu("rovers lancés", lambda: res.entier(r["lances"]))
        r["critere_script"] = None if nb is None or lances is None else nb <= 0.01 * lances
        if r["critere_script"] is False:
            echecs.append(f"rovers : {nb} défauts sur {n} (> 1 %)")
        def individuel():
            with detail.open(encoding="utf8") as f:
                return coupures(f, n)
        c = b["coupures"] = lu("coupures", individuel)
        if c and c["indetermines"]:
            absents.append("durée de coupure inconnue")
        if c and c["moins_de_un_pct"] is False:
            echecs.append(f"rovers : au moins {c['certains']} sur {n} coupés plus de 10 s (≥ 1 %)")
        b["divergence_rovers"] = (c["moins_de_un_pct"] != r["critere_script"]
                                   if c and not c["indetermines"] and nb is not None else None)
        temps = b["temps"] = lu("routes", lambda: objet("temps.json"))
        for route in USAGERS + COURTS + (ATTENTE,):
            t = lu(route, lambda: temps[route])
            if lu(route + " appels", lambda: res.entier(t["appels"])) == 0:
                echecs.append(route + " : aucun appel mesuré")
            for cle, seuil in (("p95_ms", 1000), ("p99_ms", 3000), ("erreurs_pct", 0.1)):
                x = lu(route + " " + cle, lambda: nombre(t[cle]))
                if x is None:
                    continue
                if ((cle == "erreurs_pct" and x >= seuil) or (cle == "p95_ms" and route != ATTENTE and x > seuil)
                        or (cle == "p99_ms" and route in USAGERS and x > seuil)):
                    echecs.append(f"{route} : {cle} = {x}")
    else:
        b["sans_objet"] = ["rovers", "coupures", "temps", "qc.pct", "generateur_coeur_pct_max"]
        if b["flux"] or qc:
            echecs.append("Hub vide : activité inattendue")
    b["portee"] = {"hub_coeur_pct": "somme des quatre services du Hub, hors simulateurs",
                   "memoire_max_avec_cache_mo": "pic du groupe depuis sa création, en Mio",
                   "machine_occupee_pct": "hôte des générateurs locaux, tous processeurs"}
    b["complements"] = [{k: p.get(k) for k in ("utc_ns", "memoire_hote", "groupe_commun")} for p in points]
    b["manques"], b["banc"] = sorted(set(echecs)), limites
    b["indisponibles"] = sorted(set(absents))
    b["qualite"] = "non concluant" if absents else "complet"
    code, b["verdict"] = verdict(echecs, limites, absents)
    return code, b


def main():
    p = argparse.ArgumentParser(description=__doc__, epilog=(
        "Sorties : 0 tenu, 1 manqué, 2 erreur d'usage, 3 limité par le banc, 4 non concluant."))
    for o in ("n", "mesure", "usagers"):
        p.add_argument("--" + o, type=int, required=True)
    for o in ("qc", "connexions", "taille0", "taille1", "flux", "processus-sources"):
        p.add_argument("--" + o)
    p.add_argument("--revision", help="commit du dépôt utilisé pour la construction")
    p.add_argument("--machine", required=True)
    p.add_argument("--dossier", type=Path, required=True)
    p.add_argument("--detail", type=Path)
    a = p.parse_args()
    if a.mesure <= 0 or a.n < 0:
        p.error("durée positive et effectif non négatif requis")
    d = a.dossier
    code, b = calcul(d, a.n, a.mesure, a.machine, a.usagers, vars(a), a.detail or d / "detail.jsonl")
    (d / "bilan.json").write_text(json.dumps(b, ensure_ascii=False, indent=1, allow_nan=False) + "\n", encoding="utf-8")
    print(f"Palier {a.n} Stations, {a.machine} : {b['verdict']} · qualité : {b['qualite']}")
    def fmt(x):
        return "indisponible" if x is None else str(x)
    for k, s in b["services"].items():
        if s:
            print(f"  {k} : {s['coeur_pct']:.2f} % d'un cœur, pic échantillonné "
                  f"{s['memoire_max_echantillon_octets'] / 2**20:.1f} Mio")
        else:
            print(f"  {k} : indisponible")
    print(f"  CPU Hub (%) : {fmt(b['hub_coeur_pct'])}, connexions : {fmt(b['connexions'])}")
    print("  CPU des conteneurs, processeurs accessibles (%) :", fmt(b["conteneurs_occupee_pct"]))
    print("  Mémoire et tâches (dernier relevé) :", json.dumps(
        b["complements"][-1] if b["complements"] else None, ensure_ascii=False).replace("null", "indisponible"))
    if a.n:
        print(f"  fenêtres QC (%) : {fmt(b['qc']['pct'])}, création (s) : {fmt(b['creation_des_bases_s'])}")
        print(f"  défauts historiques : {fmt(b['rovers']['en_defaut'])}, "
              f"rovers coupés plus de 10 s : {fmt((b['coupures'] or {}).get('plus_de_10s'))}")
        for route, t in (b["temps"] or {}).items():
            if isinstance(t, dict):
                valeurs = [fmt(t.get(k)) for k in ("p50_ms", "p95_ms", "p99_ms", "refus_429")]
                print(f"  {route} (p50/p95/p99 ms, refus 429) : " + " / ".join(valeurs))
        respect = (b["coupures"] or {}).get("moins_de_un_pct")
        print("  Critère écrit (< 1 %) :", {True: "tenu", False: "manqué", None: "indisponible"}[respect])
        if b["divergence_rovers"]:
            if b["rovers"]["en_defaut"] * 100 == a.n == b["coupures"]["plus_de_10s"] * 100:
                print("  Écart de critères : l’ancien total acceptait exactement 1 %, le protocole exige moins de 1 %.")
            else:
                print("  Écart entre défauts historiques et coupures longues par rover.")
    for cle in ("manques", "banc", "indisponibles"):
        for cause in b[cle]:
            print(" ", cle, ":", cause)
    return code


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Exception as exc:
        # Un défaut du programme ne constitue jamais une preuve contre le Hub.
        print("Bilan indisponible, non concluant (" + type(exc).__name__ + ")", file=sys.stderr)
        sys.exit(4)
