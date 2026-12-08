# -*- coding: utf-8 -*-
"""Rend un réseau simulé plus proche du parc réel, sans toucher au simulateur.

`gnss-sim network` écrit des mesures à bruit blanc, toutes de la même « marque », à trois
fréquences, sans multitrajet ni antenne. Le parc réel, lui, est fait surtout de récepteurs à
deux fréquences, dont le code porte un multitrajet lent, et d'antennes de modèles différents
dont personne ne connaît la calibration (convention ADVNULLANTENNA). Ce script relit les
fichiers RINEX d'un dossier simulé et en écrit une copie où l'on a :

  1. gardé les seuls signaux de la famille demandée par station
     (`f9p` : GPS L1 C/A + L2C, Galileo E1 + E5b ; `tri` : GPS L1 + L2C + L5, Galileo
     E1 + E5a + E5b) ;
  2. ajouté au code un multitrajet lent : une oscillation de quelques minutes dont l'amplitude
     croît quand le satellite baisse, plus une part quasi constante par station, satellite et
     bande (multitrajet de champ proche, retard de groupe de l'antenne) ;
  3. ajouté à la phase la même oscillation, mille fois plus petite ;
  4. en option, donné à chaque station un centre de phase d'antenne propre à chaque bande
     (décalage vertical), comme des antennes de modèles différents non calibrées ;
  5. en option, un biais de code par famille, satellite et bande (familles mélangées).

Tout est tiré d'une graine : mêmes arguments, mêmes fichiers. La vérité (`truth.json`) reste
celle du simulateur ; ce qui est ajouté ici est une erreur de mesure, pas une vérité.

Les amplitudes par défaut sont des HYPOTHÈSES, réglées pour que l'ionosphère entre deux bases
de même famille, nivelée par le code, se disperse de quelques centimètres par satellite, comme
l'auteur de vbsd le mesure sur son réseau (THEORY.md § 7.4 : 2,4 à 9,4 cm).

Usage :
  python3 realisme.py ENTREE SORTIE [--famille f9p|tri] [--famille-de NOM=f9p …]
        [--code-osc 0.15] [--code-fixe 0.03] [--phase-osc 0.003]
        [--antenne NOM=L1mm:L2mm[:L5mm] …] [--biais-famille 0.0] [--graine 1]
"""

import argparse
import json
import math
import os
import random
import shutil
import sys

GARDE = {
    # famille : {constellation : [(type simulé, type écrit)]}
    "f9p": {"G": [("1C", "1C"), ("2W", "2L")], "E": [("1C", "1C"), ("7Q", "7Q")]},
    "tri": {"G": [("1C", "1C"), ("2W", "2L"), ("5Q", "5Q")],
            "E": [("1C", "1C"), ("5Q", "5Q"), ("7Q", "7Q")]},
    # Parc mêlé (VBS RTK Community) : une famille qui suit le L2 P(Y) et pas le L2C, comme un
    # récepteur de la famille UM980 réglé d'usine, et une qui suit les deux, comme un mosaic.
    "um980": {"G": [("1C", "1C"), ("2W", "2W"), ("5Q", "5Q")],
              "E": [("1C", "1C"), ("5Q", "5Q"), ("7Q", "7Q")]},
    "mosaic": {"G": [("1C", "1C"), ("2W", "2W"), ("2W", "2L"), ("5Q", "5Q")],
               "E": [("1C", "1C"), ("5Q", "5Q"), ("7Q", "7Q")]},
}
# Noms neutres : le moteur du dépôt reconnaît certains modèles réels à leur nom et écarte alors
# leur L2 codé (défaut connu de ces modèles), ce que le simulateur ne reproduit pas.
RECEPTEUR = {"f9p": "SIMULE DEUX FREQ", "tri": "SIMULE TROIS FREQ",
             "um980": "SIMULE FAMILLE U", "mosaic": "SIMULE FAMILLE M"}
C = 299792458.0
FREQ = {("G", "1"): 1575.42e6, ("G", "2"): 1227.60e6, ("G", "5"): 1176.45e6,
        ("E", "1"): 1575.42e6, ("E", "5"): 1176.45e6, ("E", "7"): 1207.14e6}


class Tirages:
    """Paramètres du multitrajet, tirés une fois par (station, satellite, bande)."""

    def __init__(self, graine):
        self.graine = graine
        self.memo = {}

    def de(self, station, sat, bande):
        cle = (station, sat, bande)
        if cle not in self.memo:
            # Graine dérivée du nom : indépendante de l'ordre de lecture des fichiers.
            r = random.Random("%s/%s/%s/%d" % (station, sat, bande, self.graine))
            self.memo[cle] = {
                "periode": r.uniform(240.0, 900.0),
                "periode2": r.uniform(90.0, 240.0),
                "phase": r.uniform(0.0, 2 * math.pi),
                "phase2": r.uniform(0.0, 2 * math.pi),
                "fixe": r.gauss(0.0, 1.0),
            }
        return self.memo[cle]

    def famille(self, famille, sat, bande):
        cle = ("famille", famille, sat, bande)
        if cle not in self.memo:
            r = random.Random("famille/%s/%s/%s/%d" % (famille, sat, bande, self.graine))
            self.memo[cle] = r.gauss(0.0, 1.0)
        return self.memo[cle]


def elevations(verite, station):
    """[{sat: (élévation rad)}] par époque."""
    for r in verite["receivers"]:
        if r["name"] == station:
            return [{s["sat"]: math.radians(s["el_deg"]) for s in e["sats"]} for e in r["epochs"]]
    raise SystemExit("truth.json : station %s absente" % station)


def traiter(entree, sortie, station, famille, verite, a, tirages):
    garde = GARDE[famille]
    els = elevations(verite, station)
    antenne = a.antennes.get(station)
    types = {}
    lignes_sortie = []
    with open(os.path.join(entree, station + ".obs")) as f:
        lignes = f.readlines()
    i = 0
    courant = None
    while i < len(lignes):
        ligne = lignes[i]
        etiquette = ligne[60:].strip()
        i += 1
        if etiquette == "SYS / # / OBS TYPES":
            if ligne[0] != " ":
                courant = ligne[0]
                types[courant] = []
            types[courant].extend(ligne[7:60].split())
            continue
        if etiquette == "REC # / TYPE / VERS":
            lignes_sortie.append("%-20s%-20s%-20s%s\n" % ("", RECEPTEUR[famille], "",
                                                          "REC # / TYPE / VERS"))
            continue
        if etiquette == "END OF HEADER":
            for lettre, liste in garde.items():
                if lettre not in types:
                    continue
                noms = []
                for _, ecrit in liste:
                    noms += ["C" + ecrit, "L" + ecrit]
                lignes_sortie.append("%s  %3d %-53s%s\n" % (
                    lettre, len(noms), " ".join(noms), "SYS / # / OBS TYPES"))
            lignes_sortie.append(ligne)
            break
        lignes_sortie.append(ligne)
    k = -1
    pas = verite["interval_s"]
    bloc = []
    entete_epoque = None

    def vider():
        if entete_epoque is None:
            return
        p = entete_epoque.split()
        lignes_sortie.append("%s%3d\n" % (entete_epoque[:32], len(bloc)))
        lignes_sortie.extend(bloc)

    while i < len(lignes):
        ligne = lignes[i]
        i += 1
        if ligne.startswith(">"):
            vider()
            bloc = []
            entete_epoque = ligne.rstrip("\n")
            k += 1
            continue
        sat = ligne[:3]
        lettre = sat[0]
        if lettre not in garde or lettre not in types:
            continue
        el = els[k].get(sat) if k < len(els) else None
        if el is None:
            continue
        t = k * pas
        s_el = max(math.sin(el), 0.15)
        champs = {}
        for j, nom in enumerate(types[lettre]):
            txt = ligne[3 + 16 * j:3 + 16 * j + 14].strip()
            if txt:
                champs[nom] = float(txt)
        texte = sat
        vide = True
        for simule, ecrit in garde[lettre]:
            code = champs.get("C" + simule)
            phase = champs.get("L" + simule)
            bande = simule[0]
            if code is None or phase is None:
                texte += " " * 32
                continue
            tir = tirages.de(station, sat, bande)
            osc = (math.sin(2 * math.pi * t / tir["periode"] + tir["phase"])
                   + 0.5 * math.sin(2 * math.pi * t / tir["periode2"] + tir["phase2"]))
            lam = C / FREQ[(lettre, bande)]
            d_code = a.code_osc / s_el * osc + a.code_fixe * tir["fixe"]
            d_phase = min(a.phase_osc / s_el, 0.008) * math.cos(
                2 * math.pi * t / tir["periode"] + tir["phase"])
            if a.biais_famille > 0.0:
                d_code += a.biais_famille * tirages.famille(famille, sat, bande)
            if antenne is not None:
                # Centre de phase au-dessus du point de référence : la distance mesurée raccourcit.
                haut = antenne.get(bande, antenne.get("1", 0.0))
                d_code -= haut * math.sin(el)
                d_phase -= haut * math.sin(el)
            texte += "%14.3f  %14.3f  " % (code + d_code, phase + d_phase / lam)
            vide = False
        if not vide:
            bloc.append(texte.rstrip() + "\n")
    vider()
    with open(os.path.join(sortie, station + ".obs"), "w") as f:
        f.writelines(lignes_sortie)


def main():
    p = argparse.ArgumentParser()
    p.add_argument("entree")
    p.add_argument("sortie")
    p.add_argument("--famille", default="f9p", choices=sorted(GARDE))
    p.add_argument("--famille-de", action="append", default=[])
    p.add_argument("--code-osc", type=float, default=0.15)
    p.add_argument("--code-fixe", type=float, default=0.03)
    p.add_argument("--phase-osc", type=float, default=0.003)
    p.add_argument("--antenne", action="append", default=[])
    p.add_argument("--biais-famille", type=float, default=0.0)
    p.add_argument("--graine", type=int, default=1)
    a = p.parse_args()
    a.antennes = {}
    for item in a.antenne:
        nom, valeurs = item.split("=")
        v = [float(x) / 1000.0 for x in valeurs.split(":")]
        a.antennes[nom] = {"1": v[0], "2": v[1], "7": v[1], "5": v[2] if len(v) > 2 else v[1]}
    familles = dict(x.split("=") for x in a.famille_de)
    os.makedirs(a.sortie, exist_ok=True)
    with open(os.path.join(a.entree, "truth.json")) as f:
        verite = json.load(f)
    tirages = Tirages(a.graine)
    for r in verite["receivers"]:
        nom = r["name"]
        traiter(a.entree, a.sortie, nom, familles.get(nom, a.famille), verite, a, tirages)
    for nom in ("brdc.nav", "coordonnees.csv"):
        shutil.copy(os.path.join(a.entree, nom), os.path.join(a.sortie, nom))
    lien = os.path.join(a.sortie, "truth.json")
    if not os.path.exists(lien):
        os.symlink(os.path.abspath(os.path.join(a.entree, "truth.json")), lien)
    with open(os.path.join(a.sortie, "realisme.json"), "w") as f:
        json.dump({"famille": a.famille, "familles": familles, "code_osc_m": a.code_osc,
                   "code_fixe_m": a.code_fixe, "phase_osc_m": a.phase_osc,
                   "antennes_m": a.antennes, "biais_famille_m": a.biais_famille,
                   "graine": a.graine}, f, indent=1)
    return 0


if __name__ == "__main__":
    sys.exit(main())
