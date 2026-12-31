#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Modèle discret hors ligne. Une seconde simulée par pas, aucun trafic émis."""
import argparse
import collections
import json
import random


def etat(i, seconde):
    if 10 <= seconde < 22 and i % 10 == 0:
        return "silence"
    if 24 <= seconde < 36 and i % 10 == 1:
        return "rejeu"
    if 38 <= seconde < 50 and i % 10 == 2:
        return "retard"
    if 52 <= seconde < 64 and i % 10 == 3 and seconde % 2 == 0:
        return "silence"
    if 65 <= seconde < 68:
        return "rejeu"
    return "frais"


def selection(principale, secours, actuelle, etats, serie):
    """Les deux candidates sont réputées autorisées. Conserver le dernier recours."""
    if actuelle == secours and serie[principale] >= 3:
        return principale
    if etats[actuelle] == "frais":
        return actuelle
    autre = principale if actuelle == secours else secours
    return autre if etats[autre] == "frais" else actuelle


def simuler(bases=1000, rovers=10000, budget=250, dispersion=10, graine=42):
    if not (2 <= bases <= 1000 and 1 <= rovers <= 10000 and 1 <= budget <= 10000
            and 0 <= dispersion <= 60):
        raise ValueError("taille ou cadence hors du domaine du modèle")
    alea = random.Random(graine)
    # Une perte du processus commun à t=75 rend toutes les sessions indisponibles.
    # Les clients se représentent une fois après un délai aléatoire. Le serveur
    # de secours accepte au plus 'budget' clients par seconde, en ordre d’arrivée.
    vagues = collections.defaultdict(list)
    for r in range(rovers):
        vagues[75 + alea.randint(0, dispersion)].append(r)
    file = collections.deque()
    actives = [True] * rovers
    principales = [r % bases for r in range(rovers)]
    choix = principales.copy()
    serie = [0] * bases
    coupure = [0] * rovers
    pires = [0] * rovers
    comptes = collections.Counter()
    bascules = pic_file = pic_admis = repris = 0
    # Même fenêtre pour comparer les délais de dispersion de 0 à 60 secondes.
    secondes = 75 + 60 + (rovers + budget - 1) // budget + 5
    for t in range(secondes):
        etats = [etat(i, t) for i in range(bases)]
        for i, e in enumerate(etats):
            serie[i] = serie[i] + 1 if e == "frais" else 0
        if t == 75:
            actives = [False] * rovers
        file.extend(vagues.get(t, ()))
        admis = min(len(file), budget)
        pic_admis = max(pic_admis, admis)
        for _ in range(admis):
            actives[file.popleft()] = True
        repris += admis
        pic_file = max(pic_file, len(file))
        for r, primaire in enumerate(principales):
            if actives[r]:
                autre = (primaire + 1) % bases
                nouvelle = selection(primaire, autre, choix[r], etats, serie)
                bascules += nouvelle != choix[r]
                choix[r] = nouvelle
                service = etats[nouvelle]
            else:
                service = "deconnecte"
            comptes[service] += 1
            coupure[r] = 0 if service == "frais" else coupure[r] + 1
            pires[r] = max(pires[r], coupure[r])
    if sum(comptes.values()) != secondes * rovers or repris != rovers or not all(actives):
        raise RuntimeError("comptage incomplet")
    return dict(essai="modele", bases=bases, rovers=rovers, secondes=secondes, graine=graine,
                dispersion_s=dispersion, budget_par_s=budget, pic_demandes=max(map(len, vagues.values())),
                pic_admis=pic_admis, pic_file_restante=pic_file, reprises=repris,
                bascules=bascules, secondes_rover=dict(comptes), pire_trou_s=max(pires))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bases", type=int, default=1000)
    parser.add_argument("--rovers", type=int, default=10000)
    parser.add_argument("--budget", type=int, default=250)
    parser.add_argument("--dispersion", type=int, default=10)
    parser.add_argument("--graine", type=int, default=42)
    args = parser.parse_args()
    try:
        print(json.dumps(simuler(**vars(args)), sort_keys=True))
    except ValueError as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
