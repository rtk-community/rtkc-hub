# -*- coding: utf-8 -*-
"""Bilan d'une répétition du temps réel, comparé au banc hors ligne.

Usage : python bench/vrs/repetition/bilan.py DOSSIER_SORTIE [HORS_LIGNE.json]

DOSSIER_SORTIE est celui qu'écrit lancer.sh (pilote.json, reseau.csv, mobile.csv,
mobile-tuile.csv, charge.csv, et reprises.csv, rejoue.csv après une coupure de la machine).
HORS_LIGNE.json est la sortie `--json` de `gnss-vrs preuve`
sur le même jour et le même créneau. Écrit du Markdown sur la sortie standard.
"""
import csv
import json
import math
import os
import sys

SEUIL_PLAN_MM = 50.0
SEUIL_HAUT_MM = 100.0
SERVICES = ("db", "caster", "backoffice", "rejeu", "reseau", "mobile", "mobile-tuile")


def lire_csv(chemin):
    if not os.path.isfile(chemin):
        return []
    with open(chemin, encoding="utf-8", newline="") as f:
        return list(csv.DictReader(f))


def nombre(v):
    try:
        return float(v)
    except (TypeError, ValueError):
        return None


def centile(valeurs, p):
    v = sorted(x for x in valeurs if x is not None)
    if not v:
        return None
    return v[min(len(v) - 1, int(round(p / 100.0 * (len(v) - 1))))]


def fr(v, decimales=1, unite=""):
    if v is None:
        return "—"
    return ("%.*f" % (decimales, v)).replace(".", ",") + unite


def voie(lignes, nom):
    """Compte une voie du rover avec les règles du banc hors ligne."""
    c = {"epoques": 0, "calculees": 0, "sans": 0, "repli": 0, "fixees": 0, "justes": 0, "fausses": 0,
         "plan": 0.0, "haut": 0.0, "premiere": None, "delais": [], "ecart_reference_m": None}
    debut = None
    for l in lignes:
        if l["voie"] != nom:
            continue
        sod = int(l["sod"])
        debut = sod if debut is None else debut
        c["epoques"] += 1
        etat = l["etat"]
        if etat in ("sans", "sans_position"):
            c["sans"] += 1
            continue
        if etat == "repli":
            c["repli"] += 1
            continue
        c["calculees"] += 1
        d = nombre(l["delai_s"])
        if d is not None:
            c["delais"].append(d)
        e = nombre(l["ecart_reference_m"])
        if e is not None:
            c["ecart_reference_m"] = e
        if etat != "fixe":
            continue
        c["fixees"] += 1
        plan, haut = nombre(l["plan_mm"]), nombre(l["haut_mm"])
        if plan > SEUIL_PLAN_MM or abs(haut) > SEUIL_HAUT_MM:
            c["fausses"] += 1
        else:
            c["justes"] += 1
            c["plan"] += plan
            c["haut"] += haut
        if c["premiere"] is None:
            c["premiere"] = sod - debut
    if c["justes"]:
        c["plan"] /= c["justes"]
        c["haut"] /= c["justes"]
    else:
        c["plan"] = c["haut"] = None
    return c


def heure(texte):
    """Heure UTC « 2026-11-13T19:29:20Z » en secondes Unix, None si illisible."""
    import calendar
    import time
    try:
        return calendar.timegm(time.strptime(texte, "%Y-%m-%dT%H:%M:%SZ"))
    except (TypeError, ValueError):
        return None


def duree(secondes):
    if secondes is None:
        return "—"
    secondes = int(round(secondes))
    if secondes < 120:
        return "%d s" % secondes
    if secondes < 7200:
        return "%d min" % round(secondes / 60.0)
    return "%s h" % fr(secondes / 3600.0, 1)


def hms(sod):
    v = nombre(sod)
    if v is None:
        return "—"
    v = int(v)
    return "%d h %02d min %02d s" % (v // 3600, v % 3600 // 60, v % 60)


def coupures(dossier):
    """Coupures de la machine : une ligne par reprise, à part des mesures."""
    reprises = lire_csv(os.path.join(dossier, "reprises.csv"))
    if not reprises:
        return
    rejoue = lire_csv(os.path.join(dossier, "rejoue.csv"))
    print("**Coupures de la machine (Docker, Windows, courant) : %d**\n" % len(reprises))
    print("| Reprise | Dernier point écrit avant la coupure | Redémarrage constaté | Arrêt | Point de reprise (heure des données) | Rejoué depuis le début | Rattrapage fini | Temps perdu en tout | Lignes rejouées : identiques / différentes |")
    print("|---|---|---|---|---|---|---|---|---|")
    for r in reprises:
        les = [x for x in rejoue if x["generation"] == r["generation"]]
        fins = [heure(x["fin_utc"]) for x in les if heure(x["fin_utc"]) is not None]
        fin = max(fins) if fins and len(les) >= 2 else None
        avant = heure(r["dernier_point_utc"])
        perdu = fin - avant if fin is not None and avant is not None else None
        comptes = ", ".join("%s %s / %s" % (x["role"], x["identiques"], x["differentes"]) for x in les) or "—"
        print("| %s | %s | %s | %s | %s | %s | %s | %s | %s |" % (
            r["generation"], r["dernier_point_utc"] or "—", r["constatee_utc"], duree(nombre(r["arret_s"])),
            hms(r["reprise_sod"]), duree(nombre(r["rejoue_s"])),
            ("%s (%s après le redémarrage)" % (les[0]["fin_utc"], duree(fin - heure(r["constatee_utc"])))
             if fin is not None and heure(r["constatee_utc"]) is not None else "non terminé"),
            duree(perdu), comptes))
    print()
    print("Le « temps perdu » va du dernier point écrit avant la coupure à la fin du rattrapage : "
          "c'est le retard pris par le passage. Les lignes rejouées ne sont pas réécrites dans les "
          "journaux ; elles sont recalculées pour retrouver l'état, puis comparées aux lignes d'origine.\n")


def temoin(dossier):
    """Station témoin : ses époques, ses fixations fausses, ses alertes (retraits et retours)."""
    lignes = lire_csv(os.path.join(dossier, "temoin.csv"))
    alertes = lire_csv(os.path.join(dossier, "alertes.csv"))
    if not lignes and not alertes:
        return
    fixes = [l for l in lignes if l["fixe"] == "1"]
    fausses = sum(1 for l in fixes if l["fausse"] == "1")
    pendant = sum(1 for l in lignes if l["retiree"] == "1")
    haut = [nombre(l["haut_mm"]) for l in fixes]
    plan = [math.hypot(nombre(l["est_mm"]), nombre(l["nord_mm"])) for l in fixes]
    print("**Station témoin**\n")
    print("| Époques calculées | Fixées | Fausses | Pendant un retrait | Plan / hauteur (moyennes) |")
    print("|---|---|---|---|---|")
    print("| %d | %d | %d | %d | %s / %s mm |" % (
        len(lignes), len(fixes), fausses, pendant,
        fr(sum(plan) / len(plan) if plan else None, 0),
        fr(sum(haut) / len(haut) if haut else None, 0)))
    print()
    if alertes:
        print("| Heure des données | Alerte | Zone | Raison |")
        print("|---|---|---|---|")
        for a in alertes:
            print("| %s | %s | %s | %s |" % (hms(a["sod"]), a["evenement"], a["zone"], a["raison"]))
        print()
    else:
        print("Aucune alerte.\n")


def ligne_voie(titre, c):
    n = c["epoques"]
    return "| %s | %d | %d | %d | %d | %d (%s %%) | %d | %s | %s / %s mm | %s / %s / %s s |" % (
        titre, n, c["calculees"], c["sans"], c["repli"], c["fixees"],
        fr(100.0 * c["fixees"] / n if n else None, 0), c["fausses"],
        fr(c["premiere"], 0, " s"), fr(c["plan"], 0), fr(c["haut"], 0),
        fr(centile(c["delais"], 50), 2), fr(centile(c["delais"], 95), 2), fr(centile(c["delais"], 100), 2))


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    dossier = sys.argv[1]
    with open(os.path.join(dossier, "pilote.json"), encoding="utf-8") as f:
        pilote = json.load(f)
    cible = pilote["cible"]
    reseau = lire_csv(os.path.join(dossier, "reseau.csv"))
    mobile = lire_csv(os.path.join(dossier, "mobile.csv"))
    tuile = lire_csv(os.path.join(dossier, "mobile-tuile.csv"))
    charge = lire_csv(os.path.join(dossier, "charge.csv"))

    print("### %s — rover à %s, base la plus proche %s à %s km\n" % (
        os.path.basename(os.path.normpath(dossier)), cible, pilote["base_proche"],
        fr(pilote["distance_proche_km"], 1)))

    # Le service, époque par époque (la sonde juge à la position de la cible, rover ou non).
    motifs = {}
    for l in reseau:
        motifs[l["sonde"]] = motifs.get(l["sonde"], 0) + 1
    n = len(reseau)
    regime = [l for l in reseau if nombre(l["attente_ms"]) is not None and nombre(l["delai_s"]) < 25.0]
    print("**Service (cœur réseau et décision), %d époques calculées**\n" % n)
    print("| Décision à la position du rover | Époques |")
    print("|---|---|")
    for m, titre in (("SERT", "servie"), ("PEU", "refusée : trop peu de satellites"),
                     ("OUVERT", "refusée : triangle non fermé"), ("HORS", "refusée : hors du réseau"),
                     ("VIDE", "refusée : rien en mémoire")):
        if motifs.get(m):
            print("| %s | %d |" % (titre, motifs[m]))
    print()
    print("| Mesure du service | Médiane | 95 % | Maximum |")
    print("|---|---|---|---|")
    for cle, titre, dec, unite in (
            ("delai_s", "Délai entre l'époque GNSS et la fin du calcul", 3, " s"),
            ("attente_ms", "dont attente des bases", 0, " ms"),
            ("calcul_ms", "dont calcul du cœur réseau", 1, " ms")):
        v = [nombre(l[cle]) for l in regime]
        print("| %s | %s | %s | %s |" % (titre, fr(centile(v, 50), dec, unite), fr(centile(v, 95), dec, unite),
                                       fr(centile(v, 100), dec, unite)))
    bases = [int(l["bases"]) for l in reseau]
    if bases:
        print("\nBases présentes par époque : de %d à %d. Fermetures en échec : %d." % (
            min(bases), max(bases), sum(int(l["echecs"]) for l in reseau)))
    print()

    print("**Rover**\n")
    print("| Voie | Époques | Calculées | Sans correction à temps | Repli sur la base proche | Fixées | Fausses | 1re fixation | Plan / hauteur | Délai médian / 95 % / max |")
    print("|---|---|---|---|---|---|---|---|---|---|")
    v_vrs = voie(mobile, "vrs")
    print(ligne_voie("Station virtuelle, à la position du rover", v_vrs))
    if tuile:
        v_t = voie(tuile, "vrs")
        titre = "Station virtuelle, à la tuile"
        if v_t["ecart_reference_m"] is not None:
            titre += " (à %s m du rover)" % fr(v_t["ecart_reference_m"], 0)
        print(ligne_voie(titre, v_t))
    print(ligne_voie("Base réelle la plus proche (%s)" % pilote["base_proche"], voie(mobile, "proche")))
    print()

    if len(sys.argv) > 2:
        with open(sys.argv[2], encoding="utf-8") as f:
            hors = json.load(f)
        for h in hors["cibles"]:
            if not h["cible"].startswith(cible):
                continue
            e = h["epoques"]
            print("**Hors ligne, même créneau (`gnss-vrs preuve`)**\n")
            print("| | Époques | Servies | Refusées (peu / ouvert / hors) | Fixées | Fausses | 1re fixation | Plan / hauteur |")
            print("|---|---|---|---|---|---|---|---|")
            print("| Station virtuelle | %d | %d | %d / %d / %d | %d (%s %%) | %d | %s | %s / %s mm |" % (
                e, h["servies"], h["peu"], h["ouvert"], h["hors"], h["vrs_fixes"],
                fr(100.0 * h["vrs_fixes"] / e, 0), h["vrs_fausses"], fr(h.get("vrs_premiere_s"), 0, " s"),
                fr(h.get("vrs_plan_mm"), 0), fr(h.get("vrs_haut_mm"), 0)))
            print("| Base la plus proche | %d | — | — | %d (%s %%) | %d | %s | %s / %s mm |" % (
                e, h["base_fixes"], fr(100.0 * h["base_fixes"] / e, 0), h["base_fausses"],
                fr(h.get("base_premiere_s"), 0, " s"), fr(h.get("base_plan_mm"), 0), fr(h.get("base_haut_mm"), 0)))
            print()

    temoin(dossier)
    coupures(dossier)

    if charge:
        par = {}
        projet = "rep-" + os.path.basename(os.path.normpath(dossier)) + "-"
        for l in charge:
            if not l["conteneur"].startswith(projet):
                continue
            nom = l["conteneur"][len(projet):].rsplit("-", 1)[0]
            if nom not in SERVICES:
                continue
            cpu = nombre(l["processeur_pct"].rstrip("%"))
            mem = l["memoire"].split("/")[0].strip()
            mo = nombre(mem.replace("MiB", "").replace("GiB", "")) or 0.0
            if "GiB" in mem:
                mo *= 1024.0
            par.setdefault(nom, {"cpu": [], "mem": []})
            par[nom]["cpu"].append(cpu)
            par[nom]["mem"].append(mo)
        print("**Charge des conteneurs (relevé toutes les 30 s)**\n")
        print("| Conteneur | Processeur moyen | Processeur maximum | Mémoire au début | Mémoire maximum |")
        print("|---|---|---|---|---|")
        for nom in sorted(par):
            cpu = [x for x in par[nom]["cpu"] if x is not None]
            mem = par[nom]["mem"]
            print("| %s | %s %% | %s %% | %s Mo | %s Mo |" % (
                nom, fr(sum(cpu) / len(cpu) if cpu else None, 2), fr(max(cpu) if cpu else None, 2),
                fr(mem[0], 0), fr(max(mem), 0)))
        print()
    return 0


if __name__ == "__main__":
    sys.exit(main())
