#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Préparer les séries A à E hors ligne. Aucune commande de charge."""
import argparse
import json
import re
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


def sans_doublons(paires):
    objet = dict(paires)
    if len(objet) != len(paires):
        raise ValueError("clé JSON répétée")
    return objet


def preuve(lignes, ordre):
    """Ne considérer que le préfixe continu prouvé. Aucune reprise après un arrêt."""
    if not isinstance(lignes, list) or len(lignes) > len(ordre):
        raise ValueError("série impossible")
    dernier, arret = None, None
    joues = []
    origine = None
    for attendu, ligne in zip(ordre, lignes):
        if arret is not None:
            raise ValueError("résultat après arrêt")
        if not isinstance(ligne, dict) or set(ligne) != {"n", "code", "complet", "critere_ecrit", "machine", "revision"}:
            raise ValueError("preuve incomplète")
        identite = (ligne["machine"], ligne["revision"])
        if (identite[0] not in PROFILS or not isinstance(identite[1], str)
                or not re.fullmatch(r"[a-f0-9]{7,40}", identite[1]) or (origine and origine != identite)):
            raise ValueError("machine ou révision incohérente")
        origine = identite
        if entier(ligne["n"], 0) != attendu:
            raise ValueError("palier absent, déplacé ou répété")
        code = entier(ligne["code"], 0, 4)
        if type(ligne["complet"]) is not bool or type(ligne["critere_ecrit"]) not in (bool, type(None)):
            raise ValueError("indicateur invalide")
        if code == 4 and ligne["complet"]:
            raise ValueError("code 4 incompatible avec une preuve complète")
        if code in (0, 1) and ligne["complet"] and ligne["critere_ecrit"] is not None:
            joues.append(attendu)
        if code or not ligne["complet"] or ligne["critere_ecrit"] is not True:
            arret = {"n": attendu, "code": code, "preuve_incomplete": not ligne["complet"],
                     "critere_ecrit": ligne["critere_ecrit"]}
        else:
            dernier = attendu
    fin = (arret["code"] == 1 and not arret["preuve_incomplete"] and arret["critere_ecrit"] is not None
           if arret else len(lignes) == len(ordre))
    return {"dernier_valide": dernier, "arret": arret, "fin": fin, "joues": joues,
            "machine": origine[0] if origine else None, "revision": origine[1] if origine else None}


def courtes(lignes, paires):
    if not isinstance(lignes, list) or len(lignes) > paires:
        raise ValueError("nombre de répétitions")
    passages = [preuve(serie, COURTE) for serie in lignes]
    if (any(p["machine"] != "petit" for p in passages)
            or len({p["revision"] for p in passages}) > 1 or any(not p["fin"] for p in passages[:-1])):
        raise ValueError("profil, révision ou ordre des passages")
    return {"passages": passages, "fin": len(passages) == paires and all(p["fin"] for p in passages)}



def point(n):
    return {"stations": n, "sources": n, "hz_par_source": 1 if n else 0, "rovers": n,
            "usagers": max(5, n // 100) if n else 0, "chauffe_s": 120, "mesure_s": 300,
            "pas_ressources_s": 5, "condition": "précédent tenu, complet et conforme au texte"}


def plan(params):
    if not isinstance(params, dict) or set(params) - {
            "profil", "graine", "paires", "repos", "avant", "apres", "corrections_presentes", "progression",
            "lecteur_ms", "volumes", "courts_valides", "c_valide", "d_valide", "purge_min_utc", "sauvegarde_min_utc"}:
        raise ValueError("paramètres non reconnus")
    profil = params.get("profil", "petit")
    if profil not in PROFILS:
        raise ValueError("profil inconnu")
    for cle in ("corrections_presentes", "courts_valides", "c_valide", "d_valide"):
        if type(params.get(cle, False)) is not bool:
            raise ValueError("confirmation invalide")
    paires = entier(params.get("paires", 3), 3, 100)
    graine = entier(params.get("graine", 1), 0)
    repos = preuve(params.get("repos", []), (0,))
    avant = courtes(params.get("avant", []), paires)
    apres = courtes(params.get("apres", []), paires)
    b = preuve(params.get("progression", []), B)
    if params.get("avant") and repos["dernier_valide"] != 0:
        raise ValueError("repos à valider avant la campagne courte")
    if params.get("apres") and not (avant["fin"] and params.get("corrections_presentes")):
        raise ValueError("corrections et campagne avant requises")
    if apres["passages"] and avant["passages"][0]["revision"] == apres["passages"][0]["revision"]:
        raise ValueError("révisions avant et après identiques")
    if b["machine"] and b["machine"] != profil:
        raise ValueError("profil B incohérent")
    if params.get("progression") and not apres["fin"]:
        raise ValueError("campagnes courtes requises")
    n = b["dernier_valide"] if b["fin"] or b["arret"] else None
    communs = [sorted(set(a["joues"]) & set(z["joues"]))
               for a, z in zip(avant["passages"], apres["passages"])]
    series = {}
    resultat = {"mode": "préparation hors ligne", "profil": profil, "graine": graine,
                "ordre_paires": [["avant", "après"] if i % 2 == 0 else ["après", "avant"] for i in range(paires)],
                "repos": point(0), "courtes": {"profil": "petit", "avant": list(map(point, COURTE)),
                "apres": list(map(point, COURTE)), "paliers_communs_par_paire": communs}, "preuves": {"repos": repos, "avant": avant,
                "apres": apres, "B": b}, "series": series}
    for k, ordre in (("A", A), ("B", B)):
        series[k] = {"etat": "non jouée", "points": list(map(point, ordre)),
                     "campagnes_courtes_terminees": apres["fin"], "arret_au_premier_ecart": True}
    cadence = entier(params["lecteur_ms"]) if "lecteur_ms" in params else 2000
    if not 1000 < cadence <= 5000:
        raise ValueError("intervalle de lecture lente de 1 001 à 5 000 ms")
    series["C"] = {"etat": "non jouée", "reference": point(n) if n else None,
                   "variantes": ["uniforme", "montage_unique", "uniforme_lecteurs_lents"],
                   "lecteurs_lents": max(1, n // 20) if n else None, "intervalle_lecture_ms": cadence}
    volumes = params.get("volumes", {})
    if not isinstance(volumes, dict) or set(volumes) - ACTIVITES.keys():
        raise ValueError("activité non reconnue")
    series["D"] = {"etat": "non jouée", "reference": point(n) if n else None,
                   "variantes_separees": [{"activite": k, "unite": unite,
                   "volume": entier(volumes[k]) if k in volumes else None} for k, unite in ACTIVITES.items()]}
    manquants = [k.upper() for k in ("c", "d") if not params.get(k + "_valide")]
    stable = n if params.get("courts_valides") and not manquants and b["fin"] else None
    series["E"] = {"etat": "non jouée", "stations": stable, "mesure_s": 86400, "validations_manquantes": manquants, "repos_s": 1800,
                   "pas_ressources_s": 5, **{k: entier(params[k], 0, 1439) if k in params else None
                   for k in ("purge_min_utc", "sauvegarde_min_utc")}}
    return resultat


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("parametres", nargs="?", type=Path, help="fichier JSON de préparation sans identifiants")
    args = parser.parse_args()
    try:
        params = json.loads(args.parametres.read_text("utf8"), object_pairs_hook=sans_doublons) if args.parametres else {}
        print(json.dumps(plan(params), indent=2, ensure_ascii=False))
    except (ValueError, OSError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
