#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Avis hors ligne sur des fenêtres de contrôle qualité déjà autorisées et comparables."""
import json
import math
import statistics
import sys


def nombre(x):
    return type(x) in (float, int) and math.isfinite(x) and x >= 0


def bandes(f):
    b = f.get("bands")
    if not isinstance(b, dict) or not b:
        return None
    resultat = set()
    for systeme, liste in b.items():
        if not isinstance(systeme, str) or not systeme or not isinstance(liste, list) or not liste:
            return None
        for bande in liste:
            if not isinstance(bande, str) or not bande:
                return None
            resultat.add(f"{systeme}/{bande}")
    return resultat


def preparer(entree):
    ordre = entree["admissibles"]
    if (not isinstance(ordre, list) or not 1 <= len(ordre) <= 128
            or not all(isinstance(n, str) and n for n in ordre)
            or len(set(ordre)) != len(ordre) or entree["actuelle"] not in ordre):
        raise ValueError("liste des bases admissibles incohérente")
    minutes = entree["minutes"]
    if len(minutes) != 12:
        raise ValueError("douze minutes attendues")
    fenetres = []
    for i, minute in enumerate(minutes):
        t = minute["debut_s"]
        if type(t) is not int or t % 60 or t != minutes[0]["debut_s"] + i * 60:
            raise ValueError("minutes non alignées")
        groupe = {}
        for f in minute["qc"]:
            n = f["mountpoint"]
            if n not in ordre:
                continue
            if n in groupe or f.get("window_s") != 60:
                raise ValueError("doublon ou durée incohérente")
            groupe[n] = f
        fenetres.append(groupe)
    return fenetres


def examiner(nom, fenetres):
    historique = [g.get(nom, {}) for g in fenetres]
    avant, fin = historique[:-3], historique[-3:]
    motifs = []
    positions = [f.get("pos_dev_m") for f in fin]
    if all(nombre(x) and x > 0.05 for x in positions):
        motifs.append("position annoncée à vérifier")

    # Une bande doit avoir été présente sur les neuf fenêtres précédentes.
    profils = [bandes(f) for f in historique]
    pertes = []
    if all(profils):
        connues = set.intersection(*profils[:-3])
        pertes = sorted(connues - set.union(*profils[-3:]))
        if pertes:
            motifs.append("bandes absentes sur trois fenêtres")

    # Comparaison relative, pour ne pas imposer une fréquence minimale aux bases lentes.
    reference = [f.get("epochs") for f in avant]
    actuelles = [f.get("epochs") for f in fin]
    cadence_connue = all(type(x) is int and x > 0 for x in reference)
    mesures = all(type(x) is int and x >= 0 for x in actuelles)
    if cadence_connue and mesures and max(actuelles) < statistics.median(reference) / 2:
        motifs.append("baisse persistante des époques")

    # Les témoins doivent être contemporains. Ne pas traiter une latence absente comme zéro.
    ecarts = []
    for groupe, f in zip(fenetres[-3:], fin):
        age = f.get("latency_ms_avg")
        voisins = [autre.get("latency_ms_avg") for n, autre in groupe.items() if n != nom]
        utiles = [a for a in voisins if nombre(a)]
        if nombre(age) and len(utiles) >= 2:
            ecarts.append(age - statistics.median(utiles))
    if len(ecarts) == 3 and min(ecarts) > 2000:
        motifs.append("retard relatif aux voisines")

    complet = (cadence_connue and mesures and all(profils)
               and all(nombre(x) for x in positions) and len(ecarts) == 3)
    stable = (complet and not motifs and min(actuelles) >= statistics.median(reference) / 2
              and all(type(f.get("crc_errors")) is int and f["crc_errors"] == 0 for f in fin)
              and all(f["latency_ms_avg"] <= 2000 for f in fin))
    observes = [p for p in profils if p]
    presence = {b: sum(b in p for p in observes) for b in sorted(set().union(*observes))}
    return dict(motifs=motifs, bandes_perdues=pertes, comparable=complet, stable=stable,
                presence=presence, fenetres_bandes=len(observes),
                profil=sorted(set.intersection(*profils[-3:])) if all(profils[-3:]) else [])


def avis(entree):
    fenetres = preparer(entree)
    noms, actuelle = entree["admissibles"], entree["actuelle"]
    details = {n: examiner(n, fenetres) for n in noms}
    courante = details[actuelle]
    choix = actuelle
    motif = "aucune dégradation persistante" if courante["comparable"] else "information incomplète"
    if courante["motifs"]:
        motif = "dernier recours, aucune alternative démontrée"
        if courante["comparable"]:
            requis = set().union(*(bandes(g[actuelle]) for g in fenetres[-3:]))
            requis.update(courante["bandes_perdues"])
            for n in noms:
                if n != actuelle and details[n]["stable"] and requis.issubset(details[n]["profil"]):
                    choix = n
                    motif = "alternative stable compatible à examiner"
                    break
    return dict(essai="qualite", actuelle=actuelle, suggestion=choix,
                raison=motif, bases=details)


if __name__ == "__main__":
    try:
        print(json.dumps(avis(json.load(sys.stdin)), ensure_ascii=False))
    except (KeyError, ValueError, TypeError, AttributeError, OverflowError) as exc:
        sys.exit(f"Fenêtres non exploitables ({exc})")
