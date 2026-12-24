#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Préparer les séries A à E hors ligne. Aucune commande de charge."""
import argparse
import json
from pathlib import Path

PROFILS = ("pi4-simule", "pi4", "pi5", "petit", "intermediaire", "grand")
COURTE = (100, 200, 300, 400, 500)
A = (100, 500, 1000, 5000, 10000)
B = (1, 10, 50, 100, 200, 300, 400, 500, 1000, 2000, 5000, 10000)
ACTIVITES = {
    "sondes": "sondes", "transformation": "flux", "ppp": "bases", "ssr": "flux",
    "moteur_optionnel": "instances", "decipede": "appareils_simules",
    "creation": "bases_par_minute", "sauvegarde": "sauvegardes", "vigie": "consultations_par_minute",
}


def entier(v, mini=1, maxi=10**9):
    if type(v) is not int or not mini <= v <= maxi:
        raise ValueError("entier hors limites")
    return v


def preuve(lignes, ordre):
    """Ne considérer que le préfixe continu prouvé. Aucune reprise après un arrêt."""
    if not isinstance(lignes, list) or len(lignes) > len(ordre):
        raise ValueError("série impossible")
    dernier, arret = None, None
    for attendu, ligne in zip(ordre, lignes):
        if arret is not None:
            raise ValueError("résultat après arrêt")
        if not isinstance(ligne, dict) or set(ligne) != {"n", "code", "complet", "critere_ecrit"}:
            raise ValueError("preuve incomplète")
        if entier(ligne["n"], 0) != attendu:
            raise ValueError("palier absent, déplacé ou répété")
        code = entier(ligne["code"], 0, 4)
        if type(ligne["complet"]) is not bool or type(ligne["critere_ecrit"]) not in (bool, type(None)):
            raise ValueError("indicateur invalide")
        if code or not ligne["complet"] or ligne["critere_ecrit"] is not True:
            arret = {"n": attendu, "code": code, "preuve_incomplete": not ligne["complet"],
                     "critere_ecrit": ligne["critere_ecrit"]}
        else:
            dernier = attendu
    return {"dernier_valide": dernier, "arret": arret, "fin": bool(arret) or len(lignes) == len(ordre)}


def point(n):
    return {"stations": n, "sources": n, "hz_par_source": 1 if n else 0, "rovers": n,
            "usagers": max(5, n // 100) if n else 0, "chauffe_s": 120, "mesure_s": 300,
            "pas_ressources_s": 5, "condition": "précédent tenu, complet et conforme au texte"}


def plan(params):
    if not isinstance(params, dict) or set(params) - {
            "profil", "graine", "paires", "repos", "avant", "apres", "b2_b3", "progression",
            "lecteur_ms", "volumes", "courts_valides", "purge_min_utc", "sauvegarde_min_utc"}:
        raise ValueError("paramètres non reconnus")
    profil = params.get("profil", "petit")
    if profil not in PROFILS:
        raise ValueError("profil inconnu")
    for cle in ("b2_b3", "courts_valides"):
        if type(params.get(cle, False)) is not bool:
            raise ValueError("confirmation invalide")
    paires = entier(params.get("paires", 3), 3, 100)
    graine = entier(params.get("graine", 1), 0)
    repos = preuve(params.get("repos", []), (0,))
    avant = preuve(params.get("avant", []), COURTE)
    apres = preuve(params.get("apres", []), COURTE)
    b = preuve(params.get("progression", []), B)
    if params.get("avant") and repos["dernier_valide"] != 0:
        raise ValueError("repos à valider avant la campagne courte")
    if params.get("apres") and not (avant["fin"] and params.get("b2_b3")):
        raise ValueError("corrections et campagne avant requises")
    if params.get("progression") and not apres["fin"]:
        raise ValueError("campagnes courtes requises")
    n = b["dernier_valide"] if b["fin"] else None
    series = {}
    resultat = {"mode": "préparation hors ligne", "profil": profil, "graine": graine,
                "ordre_paires": [["avant", "après"] if i % 2 == 0 else ["après", "avant"] for i in range(paires)],
                "repos": point(0), "courtes": {"profil": "petit", "avant": list(map(point, COURTE)),
                "apres": list(map(point, COURTE)), "commun_max": min(avant["dernier_valide"] or 0,
                apres["dernier_valide"] or 0) or None}, "preuves": {"repos": repos, "avant": avant,
                "apres": apres, "B": b}, "series": series}
    for k, ordre in (("A", A), ("B", B)):
        series[k] = {"etat": "non jouée", "points": list(map(point, ordre)),
                     "campagnes_courtes_terminees": apres["fin"], "arret_au_premier_ecart": True}
    cadence = entier(params["lecteur_ms"]) if "lecteur_ms" in params else None
    if cadence is not None and cadence <= 1000:
        raise ValueError("lecture lente attendue au-delà de la seconde")
    series["C"] = {"etat": "non jouée", "reference": point(n) if n else None,
                   "variantes": ["uniforme", "montage_unique", "uniforme_lecteurs_lents"],
                   "lecteurs_lents": max(1, n // 20) if n else None, "intervalle_lecture_ms": cadence}
    volumes = params.get("volumes", {})
    if not isinstance(volumes, dict) or set(volumes) - ACTIVITES.keys():
        raise ValueError("activité non reconnue")
    series["D"] = {"etat": "non jouée", "reference": point(n) if n else None,
                   "variantes_separees": [{"activite": k, "unite": unite,
                   "volume": entier(volumes[k]) if k in volumes else None} for k, unite in ACTIVITES.items()]}
    stable = n if params.get("courts_valides") else None
    series["E"] = {"etat": "non jouée", "stations": stable, "mesure_s": 86400, "repos_s": 1800,
                   "pas_ressources_s": 5, **{k: entier(params[k], 0, 1439) if k in params else None
                   for k in ("purge_min_utc", "sauvegarde_min_utc")}}
    return resultat


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("parametres", nargs="?", type=Path, help="fichier JSON de préparation sans identifiants")
    args = parser.parse_args()
    try:
        params = json.loads(args.parametres.read_text("utf8")) if args.parametres else {}
        print(json.dumps(plan(params), indent=2, ensure_ascii=False))
    except (ValueError, OSError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
