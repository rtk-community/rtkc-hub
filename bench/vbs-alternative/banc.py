# -*- coding: utf-8 -*-
"""Banc de comparaison « station virtuelle à moyenne distance » : mêmes cas, mêmes fichiers,
même rover, cinq façons de lui donner une base.

  A   la vraie base la plus proche, seule ;
  B   vbsd amont (commit épinglé), recette servie ;
  C   vbsd avec les patchs du back-office (PR #256), recette servie, et ses variantes ;
  D0  vbsd amont + le correctif minimal de ce dossier (piste i) ;
  D   vbsd amont + correctif + état du réseau à entiers fixés et refermés (piste ii) ;
  E   gnss-vrs, le service du dépôt (piste iii) ;
  F0, F3… F18  VBS RTK Community (mode tuiles de gnss-vrs) : la station virtuelle de la tuile du
      rover, fabriquée au centre de la tuile, le rover étant à 0, 3… 18 km de ce centre
      (docs/vbs/vbs-rtkc.md ; agrégation par taille de tuile : tuiles.py).

Chaque cas est un petit réseau simulé (`gnss-sim network`) : une cible, la base la plus proche
(« maîtresse ») à la distance voulue, quatre autres bases autour. La cible sert deux fois : ses
mesures sont celles du rover, et sa position est celle où l'on demande la station virtuelle.
Les fichiers passent par `realisme.py` (deux fréquences, multitrajet) avant tout calcul.

Le réseau tourne depuis le début du fichier ; le rover n'est noté qu'après `--chauffe`
secondes, comme un rover qui se connecte à un service déjà en route. La première fixation est
mesurée sur des départs à froid répétés (tranches de `--tranche` secondes).

Usage :
  python3 banc.py --travail DOSSIER --outils outils.json [--cas m23,m28] [--passages 1,2]
                  [--voies A,B,C,D0,D,E] [--duree 4500] [--refaire]
  python3 banc.py --travail DOSSIER --tableau           # tableaux Markdown des résultats

`outils.json` donne les chemins des programmes (voir README.md).
"""

import argparse
import json
import math
import os
import resource
import subprocess
import sys
import time

ICI = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, ICI)
import ddcomp  # noqa: E402
import rover  # noqa: E402

# (classe, nom, distance cible-base la plus proche en km)
CAS = [
    ("courte", "c05", 5.0), ("courte", "c10", 10.0),
    ("moyenne", "m18", 18.0), ("moyenne", "m23", 23.0),
    ("moyenne", "m28", 28.0), ("moyenne", "m33", 33.0),
    ("longue", "l42", 42.0), ("longue", "l50", 50.0), ("longue", "l57", 57.0),
]
# Deux passages : deux tirages de satellites et de bruit, deux états de l'atmosphère.
PASSAGES = {
    1: {"graine": 11, "nom": "calme", "atmosphere": []},
    2: {"graine": 23, "nom": "agitée", "atmosphere": [
        "iono=30:2.0:-3.0:2.0", "iono_wave=0.6:160:20:60",
        "tropo=0.16:25:-15:0.03:7200", "tropo_grad=1.0:-0.6"]},
    3: {"graine": 37, "nom": "agitée, autre tirage", "atmosphere": [
        "iono=30:-2.5:2.0:2.0", "iono_wave=0.6:140:17:200",
        "tropo=0.16:-20:20:0.03:7200", "tropo_grad=-0.8:0.8"]},
}
# Recette servie par vbsd (vbs_session_default_opt), redite pour l'outil hors ligne.
SERVIE = ["--out-elmask", "25", "--if-narrow-lane", "--if-sys", "0.020", "--if-max-frac", "0.12",
          "--if-min-epochs", "120", "--if-max-sigma", "0.08", "--q-ion", "1e-4",
          "--ar-corr-time", "30"]
VOIES = {
    "A": {"titre": "base la plus proche seule"},
    "B": {"titre": "vbsd amont", "outil": "vbsd_amont", "options": SERVIE},
    "C": {"titre": "vbsd + patchs #256", "outil": "vbsd_variante", "options": SERVIE},
    "C2": {"titre": "vbsd + patchs #256, --dd-datum --iono-gate 0.15", "outil": "vbsd_variante",
           "options": SERVIE + ["--dd-datum", "--iono-gate", "0.15"]},
    "C3": {"titre": "vbsd + patchs #256, --nondisp", "outil": "vbsd_variante",
           "options": SERVIE + ["--nondisp"]},
    "C4": {"titre": "vbsd + patchs #256, --out-elmask 15", "outil": "vbsd_variante",
           "options": ["--out-elmask", "15"] + SERVIE[2:]},
    # Recette de la famille à trois fréquences (SPEC.md § 4) : correction ionosphérique sur
    # Galileo (et BeiDou) seulement.
    "Bu": {"titre": "vbsd amont, recette trois fréquences (--iono-sys EC)",
           "outil": "vbsd_amont", "options": SERVIE + ["--iono-sys", "EC"]},
    "Cu": {"titre": "vbsd + patchs #256, recette trois fréquences (--iono-sys EC)",
           "outil": "vbsd_variante", "options": SERVIE + ["--iono-sys", "EC"]},
    "D0": {"titre": "vbsd + correctif minimal", "outil": "vbsd_alt", "options": SERVIE},
    "D": {"titre": "vbsd + état réseau à entiers fixés", "outil": "vbsd_alt",
          "options": ["--out-elmask", "15"], "etat": True},
    "D25": {"titre": "vbsd + état réseau, masque 25°", "outil": "vbsd_alt",
            "options": ["--out-elmask", "25"], "etat": True},
    "Dp": {"titre": "vbsd + état réseau, plan au lieu de la collocation", "outil": "vbsd_alt",
           "options": ["--out-elmask", "15", "--plane-fit"], "etat": True},
    "Dp10": {"titre": "vbsd + état réseau, plan, masque 10°", "outil": "vbsd_alt",
             "options": ["--out-elmask", "10", "--plane-fit"], "etat": True},
    "E": {"titre": "gnss-vrs"},
}
# VBS RTK Community : rover à d km du centre de sa tuile. Le pavage est posé pour que le centre
# soit à d km du rover, vers un sommet (azimut multiple de 60°, tourné à chaque passage) ;
# rayon de 20 km, pour que le rover reste dans la tuile jusqu'à 18 km.
# Hauteur de la station virtuelle : celle du sol au centre de la tuile, comme la donnerait un
# modèle numérique de terrain ; le terrain simulé est plat, à 60 m (la hauteur du rover).
# Variante « Fb » : la hauteur interpolée des trois bases du triangle (pas de modèle de terrain),
# qui place la station virtuelle jusqu'à quelques centaines de mètres au-dessus du rover.
DECALAGES_KM = [0, 1, 2, 3, 6, 9, 12, 15, 18]
for _d in DECALAGES_KM:
    VOIES["F%d" % _d] = {"titre": "VBS RTK Community, rover à %d km du centre de sa tuile" % _d,
                         "tuiles": float(_d), "hauteur": "60"}
    # Sans le contrôle de pente : le flux de la tuile à toute distance (premier passage).
    VOIES["Fs%d" % _d] = {"titre": "VBS RTK Community sans contrôle de pente, rover à %d km" % _d,
                          "tuiles": float(_d), "hauteur": "60",
                          "options": ["--ecart-max-m", "aucun"]}
for _d in (0, 9):
    VOIES["Fb%d" % _d] = {"titre": "VBS RTK Community, rover à %d km, hauteur des bases" % _d,
                          "tuiles": float(_d), "hauteur": "bases",
                          "options": ["--ecart-max-m", "aucun"]}
AZIMUT_TUILE = {1: 0.0, 2: 120.0, 3: 240.0}
BASES = ["MAIT", "AUX1", "AUX2", "AUX3", "AUX4"]


def antenne(ecart_mm):
    """Antenne non calibrée dont les centres de phase L1 et L2 diffèrent de `ecart_mm`.

    Convention du réseau (ADVNULLANTENNA, hauteur 0) : la position déclarée d'une base est
    celle que donne un calcul sans modèle d'antenne, donc le centre de phase de la combinaison
    sans ionosphère. Vus de ce point, L1 est décalé de 1,546 fois l'écart et L2 de 2,546 fois.
    """
    return "%.1f:%.1f" % (1.546 * ecart_mm, 2.546 * ecart_mm)


# Couches de réalisme (arguments de realisme.py). « base » : deux fréquences, multitrajet
# modéré, une seule famille, antennes identiques. Les autres ajoutent UNE difficulté du parc.
VARIANTES = {
    "base": [],
    "antennes": ["--antenne", "MAIT=" + antenne(18), "--antenne", "AUX1=" + antenne(-12),
                 "--antenne", "AUX2=" + antenne(25), "--antenne", "AUX3=" + antenne(-20),
                 "--antenne", "AUX4=" + antenne(8), "--antenne", "CIBL=" + antenne(-15)],
    "multitrajet": ["--code-osc", "0.40", "--code-fixe", "0.10", "--phase-osc", "0.005"],
    # Les trois ingrédients de « multitrajet », un par un, pour savoir lequel compte.
    "code-fixe": ["--code-fixe", "0.10"],
    "code-osc": ["--code-osc", "0.40"],
    "phase-osc": ["--phase-osc", "0.005"],
    "familles": ["--famille-de", "AUX1=tri", "--famille-de", "AUX3=tri",
                 "--biais-famille", "0.15"],
    # Toutes les bases et le rover à trois fréquences : la famille que vbsd accepte de servir.
    "tri": ["--famille", "tri"],
    # Parc mêlé, sans cloisonner les familles (VBS RTK Community) : maîtresse et rover de la famille
    # F9P, deux bases de la famille UM980 (L2 P(Y) seul), une de la famille mosaic (L2 P(Y) et
    # L2C), un biais de code par famille.
    "parc": ["--famille-de", "AUX1=um980", "--famille-de", "AUX2=mosaic",
             "--famille-de", "AUX3=um980", "--biais-famille", "0.15"],
}


def disposition(d_km, indice):
    """La cible au centre ; la maîtresse à d_km ; quatre autres bases plus loin, autour."""
    tour = 20.0 + 37.0 * indice
    plancher = [16.0, 21.0, 26.0, 30.0]
    facteur = [1.25, 1.4, 1.7, 1.9]
    azimut = [120.0, 235.0, 305.0, 65.0]
    hauteur = [310.0, 35.0, 520.0, 95.0]

    def point(d, az):
        a = math.radians(az + tour)
        return d * math.sin(a), d * math.cos(a)

    bases = [("MAIT",) + point(d_km, 0.0) + (140.0,)]
    for k in range(4):
        bases.append(("AUX%d" % (k + 1),) + point(max(facteur[k] * d_km, plancher[k]), azimut[k])
                     + (hauteur[k],))
    return bases


def lancer(args, journal=None, entree=None):
    """Lance un programme ; rend (code, sortie, secondes de processeur, mémoire maximale en Mo)."""
    avant = resource.getrusage(resource.RUSAGE_CHILDREN)
    t0 = time.time()
    p = subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                       input=entree)
    apres = resource.getrusage(resource.RUSAGE_CHILDREN)
    cpu = (apres.ru_utime - avant.ru_utime) + (apres.ru_stime - avant.ru_stime)
    if journal:
        with open(journal, "w") as f:
            f.write(" ".join(args) + "\n" + p.stdout)
    return p.returncode, p.stdout, cpu, time.time() - t0


def memoire_max(args):
    """Mémoire résidente maximale (Mo) d'une commande, par /usr/bin/time si présent."""
    if not os.path.exists("/usr/bin/time"):
        return None
    p = subprocess.run(["/usr/bin/time", "-f", "%M"] + args, stdout=subprocess.DEVNULL,
                       stderr=subprocess.PIPE, text=True)
    try:
        return int(p.stderr.strip().splitlines()[-1]) / 1024.0
    except (ValueError, IndexError):
        return None


def coordonnees(dossier):
    c = {}
    with open(os.path.join(dossier, "coordonnees.csv")) as f:
        next(f)
        for ligne in f:
            p = ligne.strip().split(",")
            if len(p) == 4:
                c[p[0]] = ",".join(p[1:])
    return c


def preparer(outils, travail, nom, d_km, indice, passage, duree, refaire, variante="base"):
    """Simule le cas et applique la couche de réalisme. Rend le dossier prêt."""
    reglage = PASSAGES[passage]
    racine = os.path.join(travail, "%s-p%d" % (nom, passage))
    brut = os.path.join(racine, "brut")
    pret = os.path.join(racine, "reseau")
    if os.path.exists(os.path.join(pret, "CIBL.obs")) and not refaire:
        return pret
    os.makedirs(racine, exist_ok=True)
    args = [outils["gnss_sim"], "network", brut, str(duree), "1", str(reglage["graine"]),
            "lat=43.6", "lon=3.9", "h=60"]
    for b, e, n, h in disposition(d_km, indice):
        args.append("base=%s:%.3f,%.3f,%.0f" % (b, e, n, h))
    args.append("rover=CIBL:0,0,60")
    args += reglage["atmosphere"]
    code, sortie, _, _ = lancer(args, os.path.join(racine, "simulation.log"))
    if code != 0:
        raise SystemExit("simulation %s : %s" % (nom, sortie[-400:]))
    # MRTKLIB refuse une éphéméride Galileo datée après la mesure : voir nav_galileo.py.
    # Recul de 70 min : le toe passe juste avant le début du fichier (10 min) et reste à moins
    # de deux heures de sa fin, âge au-delà duquel le moteur en Rust écarte l'éphéméride.
    if duree > 6000:
        raise SystemExit("durée limitée à 6000 s : une seule éphéméride Galileo par satellite")
    nav = os.path.join(brut, "brdc.nav")
    os.replace(nav, nav + ".origine")
    code, sortie, _, _ = lancer([sys.executable, os.path.join(ICI, "nav_galileo.py"),
                                 nav + ".origine", nav, "4200"])
    if code != 0:
        raise SystemExit("nav_galileo : " + sortie)
    code, sortie, _, _ = lancer([sys.executable, os.path.join(ICI, "realisme.py"), brut, pret,
                                 "--famille", "f9p", "--graine", str(reglage["graine"])]
                                + VARIANTES[variante])
    if code != 0:
        raise SystemExit("realisme : " + sortie)
    return pret


def fenetre_gps(dossier, chauffe, duree):
    """Secondes GPS (depuis le 6/1/1980) du début du fichier de la cible, du début et de la fin
    de la fenêtre du rover."""
    import datetime
    with open(os.path.join(dossier, "CIBL.obs")) as f:
        for ligne in f:
            if ligne.startswith(">"):
                p = ligne[1:].split()
                break
        else:
            raise SystemExit(dossier + " : CIBL.obs sans époque")
    seconde = float(p[5])
    instant = datetime.datetime(int(p[0]), int(p[1]), int(p[2]), int(p[3]), int(p[4]),
                                int(seconde))
    t0 = (instant - datetime.datetime(1980, 1, 6)).total_seconds() + (seconde - int(seconde))
    return t0, t0 + chauffe, t0 + duree


def noter_rover(outils, dossier, base_obs, base_pos, sortie, debut, fin, tranche, vrai):
    """Un passage long (fixation, précision) puis des départs à froid (première fixation)."""
    def ppk(d, f, nom):
        csv = sortie + nom + ".csv"
        lancer([outils["gnss_ppp"], "ppk", "--base-obs", base_obs,
                "--rover-obs", os.path.join(dossier, "CIBL.obs"),
                "--nav", os.path.join(dossier, "brdc.nav"), "--base-pos", base_pos,
                "--start", "%.0f" % d, "--end", "%.0f" % (f - 1), "--csv", csv],
               sortie + nom + ".log")
        if not os.path.exists(csv):
            return None
        # Temps Unix de la fenêtre : le CSV date en UTC, la fenêtre est en temps GPS.
        return csv

    v = tuple(float(x) for x in vrai.split(","))
    # Le CSV date en temps Unix (UTC) ; la fenêtre est en secondes GPS.
    unix = lambda g: g + 315964800.0 - 18.0  # noqa: E731
    csv = ppk(debut, fin, "long")
    long_ = (rover.noter(csv, v, debut=unix(debut), attendues=int(round(fin - debut)))
             if csv else None)
    premieres = []
    jamais = 0
    t = debut
    k = 0
    while t + tranche <= fin + 1e-6:
        csv = ppk(t, t + tranche, "froid%d" % k)
        r = rover.noter(csv, v, debut=unix(t), attendues=int(round(tranche))) if csv else None
        if r is None or r["premiere_fixation_s"] is None:
            jamais += 1
        else:
            premieres.append(r["premiere_fixation_s"])
        t += tranche
        k += 1
    resultat = {"long": long_, "premieres_s": premieres, "departs": k,
                "departs_sans_fixation": jamais}
    if outils.get("mrtk"):
        resultat["mrtklib"] = second_rover(outils, dossier, base_obs, base_pos, sortie, debut,
                                           fin, v)
    return resultat


def lire_etats(chemin):
    """États par seconde GPS d'une voie F (`gnss-vrs tuiles fabrique --etats`)."""
    etats = {}
    with open(chemin) as f:
        next(f)
        for ligne in f:
            p = ligne.strip().split(",")
            etats[int(p[0])] = p[1]
    return etats


def tranches_de(etats, d, f):
    """Tranches [début, fin) de même état dans [d, f)."""
    out = []
    for t in range(int(d), int(f)):
        e = etats.get(t, "repli")
        if out and out[-1][2] == e and out[-1][1] == t:
            out[-1][1] = t + 1
        else:
            out.append([t, t + 1, e])
    return out


def ppk_tranches(outils, dossier, refs, tranches, csv_sortie, journal):
    """Un passage du rover par tranche (le filtre repart), les CSV mis bout à bout."""
    lignes, entete = [], None
    for k, (d, f, e) in enumerate(tranches):
        obs, pos = refs[e]
        csv = csv_sortie + ".t%d" % k
        lancer([outils["gnss_ppp"], "ppk", "--base-obs", obs,
                "--rover-obs", os.path.join(dossier, "CIBL.obs"),
                "--nav", os.path.join(dossier, "brdc.nav"), "--base-pos", pos,
                "--start", "%d" % d, "--end", "%d" % (f - 1), "--csv", csv], journal)
        if os.path.exists(csv):
            with open(csv) as fc:
                tete = fc.readline()
                entete = entete or tete
                lignes.extend(fc.readlines())
            os.remove(csv)
    if entete is None:
        return None
    with open(csv_sortie, "w") as fo:
        fo.write(entete)
        fo.writelines(lignes)
    return csv_sortie


def noter_rover_tranches(outils, dossier, refs, etats_csv, sortie, debut, fin, tranche, vrai):
    """Comme `noter_rover`, quand la référence change en cours de route (voies F)."""
    etats = lire_etats(etats_csv)
    v = tuple(float(x) for x in vrai.split(","))
    unix = lambda g: g + 315964800.0 - 18.0  # noqa: E731
    csv = ppk_tranches(outils, dossier, refs, tranches_de(etats, debut, fin), sortie + "long.csv",
                       sortie + "long.log")
    long_ = (rover.noter(csv, v, debut=unix(debut), attendues=int(round(fin - debut)))
             if csv else None)
    premieres, jamais, t, k = [], 0, debut, 0
    while t + tranche <= fin + 1e-6:
        csv = ppk_tranches(outils, dossier, refs, tranches_de(etats, t, t + tranche),
                           sortie + "froid%d.csv" % k, sortie + "froid%d.log" % k)
        r = rover.noter(csv, v, debut=unix(t), attendues=int(round(tranche))) if csv else None
        if r is None or r["premiere_fixation_s"] is None:
            jamais += 1
        else:
            premieres.append(r["premiere_fixation_s"])
        t += tranche
        k += 1
    dans = [etats.get(x, "repli") for x in range(int(debut), int(fin))]
    return {"long": long_, "premieres_s": premieres, "departs": k, "departs_sans_fixation": jamais,
            "changements": len(tranches_de(etats, debut, fin)) - 1,
            "part_personnelle": dans.count("perso") / float(max(1, len(dans)))}


def second_rover(outils, dossier, base_obs, base_pos, sortie, debut, fin, vrai):
    """Contre-épreuve : le même passage long par le moteur RTK de MRTKLIB (cinématique, deux
    fréquences, GPS et Galileo, entiers résolus en continu, réglages de rover-mrtklib.toml)."""
    import datetime
    origine = datetime.datetime(1980, 1, 6)

    def civil(g):
        t = origine + datetime.timedelta(seconds=g)
        return [t.strftime("%Y/%m/%d"), t.strftime("%H:%M:%S")]
    pos = sortie + "mrtklib.pos"
    if os.path.exists(pos):
        os.remove(pos)
    args = ([outils["mrtk"], "post", "-k", os.path.join(ICI, "rover-mrtklib.toml"), "-ts"]
            + civil(debut) + ["-te"] + civil(fin - 1) + ["-r"] + base_pos.split(",")
            + ["-e", "-t", "-o", pos, os.path.join(dossier, "CIBL.obs"), base_obs,
               os.path.join(dossier, "brdc.nav")])
    subprocess.run(args, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if not os.path.exists(pos):
        return None
    return rover.noter_pos(pos, vrai, debut, int(round(fin - debut)))


def passer(outils, travail, classe, nom, d_km, indice, passage, voies, a):
    dossier = preparer(outils, travail, nom, d_km, indice, passage, a.duree, a.refaire,
                       a.variante)
    racine = os.path.dirname(dossier)
    co = coordonnees(dossier)
    t0, debut, fin = fenetre_gps(dossier, a.chauffe, a.duree)
    bilan_chemin = os.path.join(racine, "bilan.json")
    bilan = {}
    if os.path.exists(bilan_chemin) and not a.refaire:
        with open(bilan_chemin) as f:
            bilan = json.load(f)
    bilan.update({"classe": classe, "cas": nom, "km": d_km, "passage": passage,
                  "atmosphere": PASSAGES[passage]["nom"], "variante": a.variante})
    etat = os.path.join(racine, "etat-reseau.csv")
    for voie in voies:
        if voie in bilan.get("voies", {}) and not a.refaire_voies:
            # Contre-épreuve ajoutée après coup : le second rover sur les fichiers déjà fabriqués.
            fait = bilan["voies"][voie]
            longue = os.path.join(racine, voie + "-long.csv")
            if a.completer and fait.get("rover") and os.path.exists(longue):
                # Le passage long est renoté depuis son fichier (critères ajoutés depuis).
                fait["rover"]["long"] = rover.noter(
                    longue, tuple(float(x) for x in co["CIBL"].split(",")),
                    debut=debut + 315964800.0 - 18.0, attendues=int(round(fin - debut)))
            pos2 = os.path.join(racine, voie + "-mrtklib.pos")
            if a.completer and fait.get("rover") and os.path.exists(pos2):
                fait["rover"]["mrtklib"] = rover.noter_pos(
                    pos2, tuple(float(x) for x in co["CIBL"].split(",")), debut,
                    int(round(fin - debut)))
            if (a.completer and outils.get("mrtk") and fait.get("rover")
                    and "mrtklib" not in fait["rover"]):
                if voie == "A":
                    obs, pos = os.path.join(dossier, "MAIT.obs"), co["MAIT"]
                elif voie == "E":
                    obs, pos = os.path.join(racine, "E-vrs.obs"), co["CIBL"]
                else:
                    obs, pos = os.path.join(racine, voie + "-vbs.obs"), co["CIBL"]
                if os.path.exists(obs):
                    fait["rover"]["mrtklib"] = second_rover(
                        outils, dossier, obs, pos, os.path.join(racine, voie + "-"), debut, fin,
                        tuple(float(x) for x in co["CIBL"].split(",")))
            if a.completer:
                with open(bilan_chemin, "w") as f:
                    json.dump(bilan, f, indent=1)
            continue
        sortie = os.path.join(racine, voie + "-")
        r = {"titre": VOIES[voie]["titre"]}
        base_obs, base_pos = None, co["CIBL"]
        if voie == "A":
            base_obs, base_pos = os.path.join(dossier, "MAIT.obs"), co["MAIT"]
        elif voie == "E" or VOIES[voie].get("etat"):
            # Le cœur réseau : la station virtuelle de gnss-vrs et l'état du réseau en un passage.
            args = [outils["gnss_vrs"], "repetition", "fabrique", "--simule", dossier,
                    "--cible", "CIBL", "--sortie", os.path.join(racine, "E-vrs.obs"),
                    "--etat", etat, "--maitre", "MAIT"]
            if voie == "E" or not os.path.exists(etat):
                code, texte, cpu, _ = lancer(args, os.path.join(racine, "E-fabrique.log"))
                coeur = {"cpu_s": cpu, "memoire_mo": memoire_max(args) if a.memoire else None}
                for ligne in texte.splitlines():
                    if "calcul" in ligne and "ms par époque" in ligne:
                        coeur["calcul_ms_par_epoque"] = float(
                            ligne.split("calcul")[1].split("ms")[0].replace(",", "."))
                bilan["coeur_reseau"] = coeur
            if voie == "E":
                base_obs = os.path.join(racine, "E-vrs.obs")
                r["cout"] = bilan.get("coeur_reseau")
        if VOIES[voie].get("tuiles") is not None:
            base_obs = sortie + "vbs.obs"
            args = [outils["gnss_vrs"], "tuiles", "fabrique", "--simule", dossier,
                    "--cible", "CIBL", "--taille-km", "20",
                    "--decalage-km", "%g" % VOIES[voie]["tuiles"],
                    "--azimut-deg", "%g" % AZIMUT_TUILE.get(passage, 0.0),
                    "--hauteur", VOIES[voie]["hauteur"], "--sortie", base_obs,
                    "--sortie-perso", sortie + "perso.obs", "--etats", sortie + "etats.csv"]
            args += VOIES[voie].get("options", [])
            for vieux in (base_obs, sortie + "perso.obs"):
                if os.path.exists(vieux):
                    os.remove(vieux)
            code, texte, cpu, _ = lancer(args, sortie + "fabrique.log")
            r["cout"] = {"cpu_s": cpu, "memoire_mo": memoire_max(args) if a.memoire else None}
            for ligne in texte.splitlines():
                if ligne.startswith("centre : "):
                    base_pos = ligne.split(":", 1)[1].strip()
                if ligne.startswith("personnelle : "):
                    r["personnelle"] = ligne.split(":", 1)[1].strip()
                if "en station personnelle" in ligne:
                    r["epoques_personnelles"] = int(ligne.split(":")[1].split()[0])
                if "calcul" in ligne and "ms par époque" in ligne:
                    r["cout"]["calcul_ms_par_epoque"] = float(
                        ligne.split("calcul")[1].split("ms")[0].replace(",", "."))
                if "servies (" in ligne:
                    r["part_servie"] = float(ligne.split("servies (")[1].split("%")[0]) / 100.0
                if "en repli, règle" in ligne:
                    r.setdefault("repli", {})[ligne.rsplit(" ", 1)[1]] = int(
                        ligne.split(":")[1].split()[0])
            r["centre"] = base_pos
            r["decalage_km"] = VOIES[voie]["tuiles"]
        elif voie not in ("A", "E"):
            v = VOIES[voie]
            base_obs = sortie + "vbs.obs"
            args = [outils[v["outil"]], "--nav", os.path.join(dossier, "brdc.nav"),
                    "--mode", "emit", "--vbs", co["CIBL"], "--interval", "1", "--out", base_obs]
            for b in BASES:
                args += ["--base", "%s,%s" % (os.path.join(dossier, b + ".obs"), co[b])]
            args += v["options"]
            if v.get("etat"):
                args += ["--net-state", etat]
            if os.path.exists(base_obs):
                os.remove(base_obs)
            code, texte, cpu, _ = lancer(args, sortie + "pipeline.log")
            r["cout"] = {"cpu_s": cpu, "memoire_mo": memoire_max(args) if a.memoire else None}
            if v.get("etat"):
                r["cout"]["coeur_reseau"] = bilan.get("coeur_reseau")
            for ligne in texte.splitlines():
                if "produced a VBS" in ligne:
                    r["epoques_servies"] = int(ligne.split(":")[1].split("produced")[0])
                if "lock resets" in ligne:
                    r["verrous"] = ligne.split(":", 1)[1].strip()
        hybride = VOIES[voie].get("tuiles") is not None and r.get("personnelle")
        if not hybride and (base_obs is None or not os.path.exists(base_obs)
                            or os.path.getsize(base_obs) < 2000):
            r["erreur"] = "aucune observation fabriquée"
            bilan.setdefault("voies", {})[voie] = r
            continue
        # La comparaison aux observations vraies de la cible n'a de sens qu'au point de la cible :
        # pas pour une tuile dont le centre est ailleurs.
        if voie != "A" and VOIES[voie].get("tuiles") is None:
            try:
                r["fabrique"] = ddcomp.comparer(dossier, base_obs, pas=5, debut=a.chauffe)
                complet = ddcomp.lire_rinex(base_obs, 1)[0]
                cles = sorted(complet)
                r["premiere_epoque_servie_s"] = None
                if cles:
                    cible = sorted(ddcomp.lire_rinex(os.path.join(dossier, "CIBL.obs"), 60)[0])
                    with open(os.path.join(dossier, "CIBL.obs")) as f:
                        for ligne in f:
                            if ligne.startswith(">"):
                                p = ligne[1:].split()
                                origine = int(round(int(p[2]) * 86400 + int(p[3]) * 3600
                                                    + int(p[4]) * 60 + float(p[5])))
                                break
                    r["premiere_epoque_servie_s"] = cles[0] - origine
                    del cible
                    dans = [c for c in cles if a.chauffe <= c - origine < a.duree]
                    r["part_servie_fenetre"] = len(dans) / float(a.duree - a.chauffe)
            except SystemExit as e:
                r["fabrique"] = {"erreur": str(e)}
        if hybride:
            # Le rover passe de la tuile à sa station personnelle (et retour) : une référence par
            # tranche, le filtre du rover repart à chaque changement.
            refs = {"tuile": (base_obs, base_pos),
                    "perso": (sortie + "perso.obs", r["personnelle"]),
                    "repli": (os.path.join(dossier, "MAIT.obs"), co["MAIT"])}
            r["rover"] = noter_rover_tranches(outils, dossier, refs, sortie + "etats.csv", sortie,
                                              debut, fin, a.tranche, co["CIBL"])
            r["part_personnelle_fenetre"] = r["rover"].pop("part_personnelle")
        else:
            r["rover"] = noter_rover(outils, dossier, base_obs, base_pos, sortie, debut, fin,
                                     a.tranche, co["CIBL"])
        bilan.setdefault("voies", {})[voie] = r
        lg = r["rover"]["long"] or {}
        print("%s p%d %-3s fix %5.1f %%  fausses %-4s plan %s/%s  haut %s/%s  1re %s" % (
            nom, passage, voie, 100 * lg.get("taux_fixation", 0.0), lg.get("fausses", "-"),
            nb(lg.get("plan_median_mm")), nb(lg.get("plan_95_mm")), nb(lg.get("haut_median_mm")),
            nb(lg.get("haut_95_mm")), mediane(r["rover"]["premieres_s"])), flush=True)
        with open(bilan_chemin, "w") as f:
            json.dump(bilan, f, indent=1)
    with open(bilan_chemin, "w") as f:
        json.dump(bilan, f, indent=1)
    return bilan


def nb(x, f="%.1f"):
    return "-" if x is None else f % x


def mediane(v):
    if not v:
        return "-"
    w = sorted(v)
    return "%.0f" % w[len(w) // 2]


def tableau(travail, voies):
    """Tableaux Markdown : par classe de distance et par voie, tous passages confondus."""
    bilans = []
    for nom in sorted(os.listdir(travail)):
        chemin = os.path.join(travail, nom, "bilan.json")
        if os.path.exists(chemin):
            with open(chemin) as f:
                bilans.append(json.load(f))
    if not bilans:
        raise SystemExit("aucun bilan dans " + travail)
    classes = ["courte", "moyenne", "longue"]
    print("| Classe | Voie | Passages | Époques | Fixées | Fausses | dont nettes "
          "| Plan méd./95 % (mm) | Hauteur méd./95 % (mm) | 1re fixation méd. (s) "
          "| Départs sans fixation | Second rover : fixées (fausses ; nettes) |")
    print("|---|---|---|---|---|---|---|---|---|---|---|---|")
    for classe in classes:
        for voie in voies:
            lots = [b["voies"][voie] for b in bilans
                    if b["classe"] == classe and voie in b.get("voies", {})]
            lots = [x for x in lots if x.get("rover") and x["rover"]["long"]]
            if not lots:
                continue
            ep = sum(x["rover"]["long"]["epoques"] for x in lots)
            fx = sum(x["rover"]["long"]["fixees"] for x in lots)
            fa = sum(x["rover"]["long"]["fausses"] for x in lots)
            fn = sum(x["rover"]["long"].get("fausses_nettes", 0) for x in lots)
            m2 = [x["rover"]["mrtklib"] for x in lots if x["rover"].get("mrtklib")]
            second = "-"
            if m2:
                e2 = sum(m["epoques"] for m in m2)
                second = "%.1f %% (%d ; %d)" % (
                    100.0 * sum(m["fixees"] for m in m2) / e2 if e2 else 0.0,
                    sum(m["fausses"] for m in m2), sum(m.get("fausses_nettes", 0) for m in m2))

            def moy(cle):
                v = [(x["rover"]["long"][cle], x["rover"]["long"]["fixees"]) for x in lots
                     if x["rover"]["long"][cle] is not None]
                p = sum(w for _, w in v)
                return (sum(a * w for a, w in v) / p) if p else None
            premieres = [t for x in lots for t in x["rover"]["premieres_s"]]
            departs = sum(x["rover"]["departs"] for x in lots)
            sans = sum(x["rover"]["departs_sans_fixation"] for x in lots)
            print("| %s | %s | %d | %d | %.1f %% | %d | %d | %s / %s | %s / %s | %s | %d sur %d "
                  "| %s |" % (
                      classe, voie, len(lots), ep, 100.0 * fx / ep if ep else 0.0, fa, fn,
                      nb(moy("plan_median_mm")), nb(moy("plan_95_mm")),
                      nb(moy("haut_median_mm")), nb(moy("haut_95_mm")),
                      mediane(premieres), sans, departs, second))
    print()
    print("| Cas | km | Passage | " + " | ".join(voies) + " |")
    print("|---|---|---|" + "---|" * len(voies))
    for b in sorted(bilans, key=lambda x: (x["km"], x["passage"])):
        cases = []
        for voie in voies:
            x = b.get("voies", {}).get(voie)
            if not x or not x.get("rover") or not x["rover"]["long"]:
                cases.append("-")
                continue
            lg = x["rover"]["long"]
            cases.append("%.0f %% (%d)" % (100 * lg["taux_fixation"], lg["fausses"]))
        print("| %s | %.0f | %d (%s) | %s |" % (b["cas"], b["km"], b["passage"],
                                                b["atmosphere"], " | ".join(cases)))
    print()
    print("Qualité des observations fabriquées, fenêtre du rover (mm) : biais constant par "
          "satellite, médiane et maximum sur les satellites.")
    print("| Classe | Voie | Phase L1 : biais méd. / max | Phase L2 ou E5b : biais méd. / max "
          "| Ionosphère sur L1 : biais méd. / max | Géométrie : biais méd. / max "
          "| Satellites par époque | Part de la fenêtre servie | Première époque servie (s) |")
    print("|---|---|---|---|---|---|---|---|---|")
    for classe in classes:
        for voie in voies:
            if voie == "A":
                continue
            lots = [b["voies"][voie] for b in bilans
                    if b["classe"] == classe and voie in b.get("voies", {})]
            lots = [x for x in lots if x.get("fabrique") and "ionosphere_L1" in x["fabrique"]]
            if not lots:
                continue

            def rassemble(groupe, cle, f, garde=lambda k: True):
                v = [s[cle] for x in lots for k, s in x["fabrique"][groupe].items()
                     if garde(k) and s.get(cle) is not None and not math.isnan(s[cle])]
                return f(v) if v else None
            med = lambda v: sorted(v)[len(v) // 2]  # noqa: E731
            l1 = lambda k: k.endswith("1")  # noqa: E731
            l2 = lambda k: not k.endswith("1")  # noqa: E731
            print("| %s | %s | %s / %s | %s / %s | %s / %s | %s / %s | %.1f | %.0f %% | %s |" % (
                classe, voie,
                nb(rassemble("phase", "biais_par_satellite_abs_median_mm", med, l1)),
                nb(rassemble("phase", "biais_par_satellite_abs_max_mm", max, l1)),
                nb(rassemble("phase", "biais_par_satellite_abs_median_mm", med, l2)),
                nb(rassemble("phase", "biais_par_satellite_abs_max_mm", max, l2)),
                nb(rassemble("ionosphere_L1", "biais_par_satellite_abs_median_mm", med)),
                nb(rassemble("ionosphere_L1", "biais_par_satellite_abs_max_mm", max)),
                nb(rassemble("geometrie", "biais_par_satellite_abs_median_mm", med)),
                nb(rassemble("geometrie", "biais_par_satellite_abs_max_mm", max)),
                sum(x["fabrique"]["satellites_par_epoque"] for x in lots) / len(lots),
                100 * sum(x.get("part_servie_fenetre", 0.0) for x in lots) / len(lots),
                mediane([x["premiere_epoque_servie_s"] for x in lots
                         if x.get("premiere_epoque_servie_s") is not None])))


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--travail", required=True)
    p.add_argument("--outils")
    p.add_argument("--cas")
    p.add_argument("--passages", default="1,2")
    p.add_argument("--voies", default="A,B,C,D0,D,E")
    p.add_argument("--duree", type=int, default=4500)
    p.add_argument("--chauffe", type=int, default=900)
    p.add_argument("--tranche", type=int, default=600)
    p.add_argument("--refaire", action="store_true")
    p.add_argument("--refaire-voies", action="store_true")
    p.add_argument("--memoire", action="store_true")
    p.add_argument("--completer", action="store_true",
                   help="ajoute le second rover (MRTKLIB) aux voies déjà calculées")
    p.add_argument("--variante", default="base", choices=sorted(VARIANTES),
                   help="couche de réalisme ; un dossier de travail par variante")
    p.add_argument("--tableau", action="store_true")
    a = p.parse_args()
    voies = a.voies.split(",")
    for v in voies:
        if v not in VOIES:
            raise SystemExit("voie inconnue : " + v)
    if a.tableau:
        tableau(a.travail, voies)
        return 0
    if not a.outils:
        raise SystemExit("--outils outils.json")
    with open(a.outils) as f:
        outils = json.load(f)
    choisis = a.cas.split(",") if a.cas else [c[1] for c in CAS]
    for indice, (classe, nom, d) in enumerate(CAS):
        if nom not in choisis:
            continue
        for passage in [int(x) for x in a.passages.split(",")]:
            passer(outils, a.travail, classe, nom, d, indice, passage, voies, a)
    return 0


if __name__ == "__main__":
    sys.exit(main())
