# -*- coding: utf-8 -*-
"""VBS RTK Community (mode tuiles de gnss-vrs) : ce que banc.py ne fait pas seul.

  tailles  agrège les voies F0…F18 de banc.py (rover fixe à 0…18 km du centre de sa tuile) en
           une note par taille de tuile : un rover posé au hasard dans une tuile de rayon R est
           à une distance du centre qui suit une loi connue (surface de l'hexagone) ; chaque
           voie Fd reçoit le poids de la tranche de distance qu'elle représente. C'est une
           DÉDUCTION à partir des mesures Fd, pas une mesure de plus.
  roule    un rover qui roule (15 m/s, en ligne droite, une heure notée) à travers un réseau de
           bases à moyenne distance : changements de tuile, refixation, fausses fixations ;
           voies A (base la plus proche, même marge), E (VRS replacé tous les 5 km) et F (tuiles
           de 10, 15 et 20 km, marge 1 km).
  charge   coût du service pour 10, 100 et 1 000 rovers : une station virtuelle par rover
           (mode VRS, E) ou une par tuile occupée (F, avec ou sans contrôle de pente), sur un
           réseau simulé de 25 bases, atmosphère calme et agitée.

Usage :
  python3 tuiles.py tailles --travail DOSSIER_DU_BANC [--voies A,B,C,E]
  python3 tuiles.py roule --travail DOSSIER --outils outils.json [--passages 1,2,3]
  python3 tuiles.py roule --travail DOSSIER --tableau
  python3 tuiles.py charge --travail DOSSIER --outils outils.json [--atmospheres 1,2]
  python3 tuiles.py charge --travail DOSSIER --tableau
"""

import argparse
import json
import math
import os
import resource
import subprocess
import sys

ICI = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, ICI)
import banc  # noqa: E402
import rover  # noqa: E402

TAILLES_KM = [2.0, 3.0, 10.0, 15.0, 20.0]


# ---------------------------------------------------------------------------------------------
# Tailles de tuile


def poids_distance(rayon_km, decalages_km, pas=0.05):
    """Part de la surface d'un hexagone de rayon `rayon_km` (centre-sommet) la plus proche de
    chaque décalage de `decalages_km` (tranches centrées sur les décalages)."""
    a = rayon_km * math.sqrt(3.0) / 2.0
    comptes = [0] * len(decalages_km)
    n = int(rayon_km / pas) + 1
    total = 0
    for i in range(-n, n + 1):
        for j in range(-n, n + 1):
            x, y = i * pas, j * pas
            h = max(abs(x), abs(0.5 * x + math.sqrt(3.0) / 2.0 * y),
                    abs(-0.5 * x + math.sqrt(3.0) / 2.0 * y))
            if h > a:
                continue
            d = math.hypot(x, y)
            k = min(range(len(decalages_km)), key=lambda m: abs(decalages_km[m] - d))
            comptes[k] += 1
            total += 1
    return [c / float(total) for c in comptes]


def lire_bilans(travail):
    bilans = []
    for nom in sorted(os.listdir(travail)):
        chemin = os.path.join(travail, nom, "bilan.json")
        if os.path.exists(chemin):
            with open(chemin) as f:
                bilans.append(json.load(f))
    return bilans


def somme_voie(lots):
    """Totaux d'une voie sur des passages : époques, fixées, fausses, nettes, plan/hauteur
    (moyenne pondérée par les fixées des médianes et 95 %), premières fixations."""
    lots = [x for x in lots if x.get("rover") and x["rover"]["long"]]
    if not lots:
        return None
    ep = sum(x["rover"]["long"]["epoques"] for x in lots)
    fx = sum(x["rover"]["long"]["fixees"] for x in lots)

    def moy(cle):
        v = [(x["rover"]["long"][cle], x["rover"]["long"]["fixees"]) for x in lots
             if x["rover"]["long"][cle] is not None]
        p = sum(w for _, w in v)
        return (sum(a * w for a, w in v) / p) if p else None
    premieres = [t for x in lots for t in x["rover"]["premieres_s"]]
    return {
        "passages": len(lots), "epoques": ep, "fixees": fx,
        "taux": fx / float(ep) if ep else 0.0,
        "fausses": sum(x["rover"]["long"]["fausses"] for x in lots),
        "nettes": sum(x["rover"]["long"].get("fausses_nettes", 0) for x in lots),
        "plan_med": moy("plan_median_mm"), "plan_95": moy("plan_95_mm"),
        "haut_med": moy("haut_median_mm"), "haut_95": moy("haut_95_mm"),
        "premiere_med": banc.mediane(premieres) if premieres else "-",
        "departs": sum(x["rover"]["departs"] for x in lots),
        "sans": sum(x["rover"]["departs_sans_fixation"] for x in lots),
        "servi": (sum(x.get("part_servie", 1.0) for x in lots) / len(lots)),
        "cpu_s": sum((x.get("cout") or {}).get("cpu_s", 0.0) for x in lots) / len(lots),
        "perso": sum(x.get("part_personnelle_fenetre", 0.0) for x in lots) / len(lots),
    }


def ligne_voie(classe, voie, s):
    return "| %s | %s | %d | %.1f %% | %d (%d) | %s / %s | %s / %s | %s s | %d sur %d |" % (
        classe, voie, s["passages"], 100 * s["taux"], s["fausses"], s["nettes"],
        banc.nb(s["plan_med"]), banc.nb(s["plan_95"]), banc.nb(s["haut_med"]),
        banc.nb(s["haut_95"]), s["premiere_med"], s["sans"], s["departs"])


def tailles(travail, voies_ref):
    bilans = lire_bilans(travail)
    if not bilans:
        raise SystemExit("aucun bilan dans " + travail)
    dec = banc.DECALAGES_KM
    print("Poids des décalages par taille de tuile (part de la surface de l'hexagone) :")
    print()
    print("| Rayon de tuile | " + " | ".join("%d km" % d for d in dec) + " | Distance moyenne |")
    print("|---|" + "---|" * (len(dec) + 1))
    poids = {}
    for r in TAILLES_KM:
        w = poids_distance(r, [float(d) for d in dec])
        poids[r] = w
        moyenne = sum(wi * d for wi, d in zip(w, dec))
        print("| %.0f km | " % r + " | ".join("%.3f" % x for x in w) + " | %.1f km |" % moyenne)
    print()
    print("| Classe | Voie | Passages | Fixées | Fausses (nettes) | Plan méd. / 95 % (mm) "
          "| Hauteur méd. / 95 % (mm) | 1re fixation méd. | Départs sans fixation |")
    print("|---|---|---|---|---|---|---|---|---|")
    resume = {}
    for classe in ["courte", "moyenne", "longue"]:
        de_classe = [b for b in bilans if b["classe"] == classe]
        if not de_classe:
            continue
        for voie in voies_ref + ["F%d" % d for d in dec] + ["Fs%d" % d for d in dec]:
            s = somme_voie([b["voies"][voie] for b in de_classe if voie in b.get("voies", {})])
            if s:
                resume[(classe, voie)] = s
                print(ligne_voie(classe, voie, s))
    print()
    print("Par taille de tuile (déduit : moyenne des voies Fd pondérée par la surface) :")
    print()
    print("| Classe | Voie | Rayon | Fixées | Fausses pour 10 000 époques fixées | Plan méd. (mm) "
          "| Hauteur méd. (mm) | Hauteur 95 % (mm) | Part du temps en station personnelle |")
    print("|---|---|---|---|---|---|---|---|---|")
    for classe, prefixe, r in [(c, x, r) for c in ["courte", "moyenne", "longue"]
                               for x in ["F", "Fs"] for r in TAILLES_KM]:
        if True:
            ss = [(poids[r][k], resume.get((classe, prefixe + "%d" % d)))
                  for k, d in enumerate(dec)]
            if any(s is None and w > 0 for w, s in ss):
                continue
            ss = [(w, s) for w, s in ss if s is not None and w > 0]
            if not ss:
                continue
            taux = sum(w * s["taux"] for w, s in ss)
            fausses = sum(w * (1e4 * s["fausses"] / max(1, s["fixees"])) for w, s in ss)

            def pond(cle):
                v = [(w, s[cle]) for w, s in ss if s[cle] is not None]
                p = sum(w for w, _ in v)
                return sum(w * x for w, x in v) / p if p else None
            perso = sum(w * s.get("perso", 0.0) for w, s in ss)
            print("| %s | %s | %.0f km | %.1f %% | %.1f | %s | %s | %s | %.0f %% |" % (
                classe, prefixe, r, 100 * taux, fausses, banc.nb(pond("plan_med")),
                banc.nb(pond("haut_med")), banc.nb(pond("haut_95")), 100 * perso))


# ---------------------------------------------------------------------------------------------
# Rover qui roule

# Réseau du parcours : 12 bases en grille de 28 km (moyenne distance), rover qui part de
# (-36 km, 9 km) vers l'est à 15 m/s (67 km en 75 min ; la dernière heure est notée).
GRILLE = "grid:4x3:28"
ROVER = "MOBI:-36,9,60:line:15:90:80"
VOIES_ROULE = {
    "A": {"titre": "base la plus proche (même marge de 1 km)"},
    "E": {"titre": "VRS de gnss-vrs, replacé tous les 5 km", "vrs": 5.0},
    "F10": {"titre": "VBS RTK Community, tuiles de 10 km", "taille": 10.0},
    "F15": {"titre": "VBS RTK Community, tuiles de 15 km", "taille": 15.0},
    "F20": {"titre": "VBS RTK Community, tuiles de 20 km", "taille": 20.0},
    "Fs10": {"titre": "tuiles de 10 km sans contrôle de pente", "taille": 10.0,
             "options": ["--ecart-max-m", "aucun"]},
    "Fs15": {"titre": "tuiles de 15 km sans contrôle de pente", "taille": 15.0,
             "options": ["--ecart-max-m", "aucun"]},
    "Fs20": {"titre": "tuiles de 20 km sans contrôle de pente", "taille": 20.0,
             "options": ["--ecart-max-m", "aucun"]},
}


def preparer_roule(outils, travail, passage, duree, refaire):
    reglage = banc.PASSAGES[passage]
    racine = os.path.join(travail, "roule-p%d" % passage)
    brut = os.path.join(racine, "brut")
    pret = os.path.join(racine, "reseau")
    if os.path.exists(os.path.join(pret, "realisme.json")) and not refaire:
        return racine, pret
    os.makedirs(racine, exist_ok=True)
    args = [outils["gnss_sim"], "network", brut, str(duree), "1", str(reglage["graine"]),
            "lat=43.6", "lon=3.9", "h=60", "net=" + GRILLE, "rover=" + ROVER]
    args += reglage["atmosphere"]
    code, sortie, _, _ = banc.lancer(args, os.path.join(racine, "simulation.log"))
    if code != 0:
        raise SystemExit("simulation : " + sortie[-400:])
    nav = os.path.join(brut, "brdc.nav")
    os.replace(nav, nav + ".origine")
    code, sortie, _, _ = banc.lancer([sys.executable, os.path.join(ICI, "nav_galileo.py"),
                                      nav + ".origine", nav, "4200"])
    if code != 0:
        raise SystemExit("nav_galileo : " + sortie)
    code, sortie, _, _ = banc.lancer([sys.executable, os.path.join(ICI, "realisme.py"), brut,
                                      pret, "--famille", "f9p", "--graine",
                                      str(reglage["graine"])])
    if code != 0:
        raise SystemExit("realisme : " + sortie)
    # La vérité (trajectoire du rover) reste ; le reste de la simulation brute est effacé.
    import shutil
    lien = os.path.join(pret, "truth.json")
    if os.path.islink(lien):
        os.remove(lien)
        shutil.move(os.path.join(brut, "truth.json"), lien)
    shutil.rmtree(brut, ignore_errors=True)
    return racine, pret


def trajectoire_vraie(dossier, nom):
    """Positions vraies du rover, par seconde Unix (UTC), lues dans truth.json."""
    with open(os.path.join(dossier, "truth.json")) as f:
        v = json.load(f)
    r = [x for x in v["receivers"] if x["name"] == nom][0]
    debut = 315964800.0 + v["start_gps_week"] * 604800.0 + v["start_gps_tow"] - 18.0
    return {int(round(debut + e["t_s"])): tuple(e["ecef"]) for e in r["epochs"]}


def segments(etats_csv, voie_a, debut_gps, fin_gps):
    """Tranches consécutives de même référence, dans la fenêtre : (début, fin, clé), clé =
    ('tuile', nom) ou ('base', nom)."""
    lignes = []
    with open(etats_csv) as f:
        next(f)
        for ligne in f:
            p = ligne.rstrip("\n").split(",")
            t = int(p[0])
            if t < debut_gps or t >= fin_gps:
                continue
            if voie_a:
                cle = ("base", p[6])
            elif p[3] == "tuile":
                cle = ("tuile", p[1])
            else:
                cle = ("base", p[5])
            lignes.append((t, cle))
    out = []
    for t, cle in lignes:
        if out and out[-1][2] == cle and out[-1][1] == t:
            out[-1][1] = t + 1
        else:
            out.append([t, t + 1, cle])
    return out


def noter_mobile(csv_chemin, traj, debut_unix, attendues):
    """Bilan d'un passage du rover qui roule, contre sa trajectoire vraie."""
    import csv as csvmod
    lignes = []
    if csv_chemin and os.path.exists(csv_chemin):
        with open(csv_chemin) as f:
            for r in csvmod.DictReader(f):
                t = float(r["unix_s"])
                v = traj.get(int(round(t)))
                if v is None:
                    continue
                lat, lon, _ = rover.geodesique(*v)
                d = (float(r["x_m"]) - v[0], float(r["y_m"]) - v[1], float(r["z_m"]) - v[2])
                e, n, u = rover.enu(d, lat, lon)
                lignes.append((t, r["status"], math.hypot(e, n), u))
    return rover.bilan(lignes, debut_unix, attendues)


def roule_passage(outils, travail, passage, duree, chauffe, refaire):
    racine, dossier = preparer_roule(outils, travail, passage, duree, refaire)
    debut, fin = fenetre_mobile(dossier, chauffe, duree)
    unix = lambda g: g + 315964800.0 - 18.0  # noqa: E731
    traj = trajectoire_vraie(dossier, "MOBI")
    co = banc.coordonnees(dossier)
    bilan_chemin = os.path.join(racine, "bilan.json")
    bilan = {}
    if os.path.exists(bilan_chemin) and not refaire:
        with open(bilan_chemin) as f:
            bilan = json.load(f)
    bilan.update({"passage": passage, "atmosphere": banc.PASSAGES[passage]["nom"]})
    for voie, v in VOIES_ROULE.items():
        if voie in bilan.get("voies", {}) and not refaire:
            continue
        sortie = os.path.join(racine, voie)
        args = [outils["gnss_vrs"], "tuiles", "parcours", "--simule", dossier, "--rover", "MOBI",
                "--sortie", sortie, "--marge-km", "1"]
        if "vrs" in v:
            args += ["--vrs-suivi-km", "%g" % v["vrs"]]
        else:
            args += ["--taille-km", "%g" % v.get("taille", 10.0)]
        args += v.get("options", [])
        code, texte, cpu, _ = banc.lancer(args, sortie + "-parcours.log")
        if code != 0:
            raise SystemExit("parcours %s : %s" % (voie, texte[-400:]))
        centres = {}
        with open(os.path.join(sortie, "tuiles.csv")) as f:
            next(f)
            for ligne in f:
                p = ligne.strip().split(",")
                centres[p[0]] = ",".join(p[2:5])
        tranches = segments(os.path.join(sortie, "etats.csv"), voie == "A", debut, fin)
        par_tranche = []
        lignes = []
        for k, (d, f_, cle) in enumerate(tranches):
            if cle[0] == "tuile":
                base_obs, base_pos = os.path.join(sortie, cle[1] + ".obs"), centres[cle[1]]
            else:
                base_obs, base_pos = os.path.join(dossier, cle[1] + ".obs"), co.get(cle[1])
            csv_chemin = os.path.join(sortie, "seg%d.csv" % k)
            if base_pos is not None and os.path.exists(base_obs):
                banc.lancer([outils["gnss_ppp"], "ppk", "--base-obs", base_obs,
                             "--rover-obs", os.path.join(dossier, "MOBI.obs"),
                             "--nav", os.path.join(dossier, "brdc.nav"), "--base-pos", base_pos,
                             "--start", "%d" % d, "--end", "%d" % (f_ - 1), "--csv",
                             csv_chemin], os.path.join(sortie, "seg%d.log" % k))
            b = noter_mobile(csv_chemin, traj, unix(d), f_ - d)
            par_tranche.append({"debut_s": d - debut, "duree_s": f_ - d, "reference": cle,
                                "premiere_fixation_s": b["premiere_fixation_s"],
                                "taux": b["taux_fixation"], "fausses": b["fausses"]})
            if os.path.exists(csv_chemin):
                import csv as csvmod
                with open(csv_chemin) as fc:
                    for r in csvmod.DictReader(fc):
                        lignes.append(r)
        # Bilan d'ensemble : toutes les tranches mises bout à bout.
        tout = os.path.join(sortie, "tout.csv")
        if lignes:
            with open(tout, "w") as fo:
                cles = list(lignes[0].keys())
                fo.write(",".join(cles) + "\n")
                for r in lignes:
                    fo.write(",".join(r[c] for c in cles) + "\n")
        total = noter_mobile(tout if lignes else None, traj, unix(debut), int(fin - debut))
        refix = [t["premiere_fixation_s"] for t in par_tranche[1:]]
        bilan.setdefault("voies", {})[voie] = {
            "titre": v["titre"], "long": total, "tranches": par_tranche,
            "changements": max(0, len(par_tranche) - 1),
            "refixation_s": refix, "cpu_parcours_s": cpu}
        print("roule p%d %-3s fix %5.1f %%  fausses %-4s plan %s  haut %s/%s  changements %d  "
              "refixation %s" % (passage, voie, 100 * total["taux_fixation"], total["fausses"],
                                 banc.nb(total["plan_median_mm"]), banc.nb(total["haut_median_mm"]),
                                 banc.nb(total["haut_95_mm"]), len(par_tranche) - 1,
                                 [None if x is None else round(x) for x in refix]), flush=True)
        with open(bilan_chemin, "w") as f:
            json.dump(bilan, f, indent=1)
        # Les fichiers de tranche ne servent plus : on garde le bilan.
        for nom in os.listdir(sortie):
            if nom.startswith("seg") or nom == "tout.csv":
                os.remove(os.path.join(sortie, nom))
    return bilan


def fenetre_mobile(dossier, chauffe, duree):
    """Secondes GPS du début et de la fin de la fenêtre notée, d'après MOBI.obs."""
    import datetime
    with open(os.path.join(dossier, "MOBI.obs")) as f:
        for ligne in f:
            if ligne.startswith(">"):
                p = ligne[1:].split()
                break
        else:
            raise SystemExit(dossier + " : MOBI.obs sans époque")
    instant = datetime.datetime(int(p[0]), int(p[1]), int(p[2]), int(p[3]), int(p[4]),
                                int(float(p[5])))
    t0 = (instant - datetime.datetime(1980, 1, 6)).total_seconds()
    return int(t0 + chauffe), int(t0 + duree)


def roule_tableau(travail):
    bilans = []
    for nom in sorted(os.listdir(travail)):
        chemin = os.path.join(travail, nom, "bilan.json")
        if nom.startswith("roule-") and os.path.exists(chemin):
            with open(chemin) as f:
                bilans.append(json.load(f))
    print("| Voie | Passages | Fixées | Fausses (nettes) | Plan méd. / 95 % | Hauteur méd. / 95 % "
          "| Changements par heure | Refixation après changement (méd. ; max) |")
    print("|---|---|---|---|---|---|---|---|")
    for voie, v in VOIES_ROULE.items():
        lots = [b["voies"][voie] for b in bilans if voie in b.get("voies", {})]
        if not lots:
            continue
        ep = sum(x["long"]["epoques"] for x in lots)
        fx = sum(x["long"]["fixees"] for x in lots)

        def moy(cle):
            w = [(x["long"][cle], x["long"]["fixees"]) for x in lots if x["long"][cle] is not None]
            p = sum(b for _, b in w)
            return sum(a * b for a, b in w) / p if p else None
        refix = [t for x in lots for t in x["refixation_s"]]
        jamais = sum(1 for t in refix if t is None)
        connus = sorted(t for t in refix if t is not None)
        print("| %s %s | %d | %.1f %% | %d (%d) | %s / %s | %s / %s | %.1f | %s ; %s%s |" % (
            voie, v["titre"], len(lots), 100.0 * fx / ep if ep else 0.0,
            sum(x["long"]["fausses"] for x in lots),
            sum(x["long"].get("fausses_nettes", 0) for x in lots),
            banc.nb(moy("plan_median_mm")), banc.nb(moy("plan_95_mm")),
            banc.nb(moy("haut_median_mm")), banc.nb(moy("haut_95_mm")),
            sum(x["changements"] for x in lots) / float(len(lots)),
            "%.0f s" % connus[len(connus) // 2] if connus else "-",
            "%.0f s" % connus[-1] if connus else "-",
            (" ; %d sans refixation" % jamais) if jamais else ""))


# ---------------------------------------------------------------------------------------------
# Charge


# Cas de la mesure de charge : (mode, rayon de tuile en km, écart maximal ou « aucun »).
CAS_CHARGE = [("vrs", None, None), ("tuiles", 10.0, "aucun"), ("tuiles", 15.0, "aucun"),
              ("tuiles", 20.0, "aucun"), ("tuiles", 10.0, "0.02"), ("tuiles", 3.0, "0.02")]


def reseau_charge(outils, travail, passage):
    """Réseau de 25 bases (grille 5 × 5 de 28 km), 25 min à 1 Hz, atmosphère du passage."""
    reseau = os.path.join(travail, "charge-reseau-p%d" % passage)
    if os.path.exists(os.path.join(reseau, "realisme.json")):
        return reseau
    brut = reseau + "-brut"
    reglage = banc.PASSAGES[passage]
    code, sortie, _, _ = banc.lancer(
        [outils["gnss_sim"], "network", brut, "1500", "1", str(reglage["graine"]),
         "lat=43.6", "lon=3.9", "h=60", "net=grid:5x5:28"] + reglage["atmosphere"])
    if code != 0:
        raise SystemExit("simulation : " + sortie[-400:])
    nav = os.path.join(brut, "brdc.nav")
    os.replace(nav, nav + ".origine")
    banc.lancer([sys.executable, os.path.join(ICI, "nav_galileo.py"), nav + ".origine", nav,
                 "4200"])
    banc.lancer([sys.executable, os.path.join(ICI, "realisme.py"), brut, reseau,
                 "--famille", "f9p", "--graine", str(reglage["graine"])])
    import shutil
    lien = os.path.join(reseau, "truth.json")
    if os.path.islink(lien):
        os.remove(lien)
    shutil.rmtree(brut, ignore_errors=True)
    return reseau


def charge(outils, travail, rovers_liste, passages):
    """Coût du service : 300 époques mesurées après 15 min de chauffe, une mesure par
    processus (mémoire maximale propre à chaque cas)."""
    resultats = []
    chemin = os.path.join(travail, "charge.json")
    if os.path.exists(chemin):
        with open(chemin) as f:
            resultats = json.load(f)
    faits = {(r["passage"], r["rovers"], r["mode"], r["taille_km"], r["ecart"]) for r in resultats}
    for passage in passages:
        reseau = reseau_charge(outils, travail, passage)
        for n in rovers_liste:
            for mode, taille, ecart in CAS_CHARGE:
                if (passage, n, mode, taille, ecart) in faits:
                    continue
                args = [outils["gnss_vrs"], "tuiles", "charge", "--simule", reseau, "--rovers",
                        str(n), "--mode", mode, "--chauffe-s", "900", "--epoques", "300",
                        "--taille-km", "%g" % (taille or 10.0),
                        "--ecart-max-m", ecart or "aucun"]
                avant = resource.getrusage(resource.RUSAGE_CHILDREN)
                p = subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                   text=True)
                apres = resource.getrusage(resource.RUSAGE_CHILDREN)
                r = {"passage": passage, "rovers": n, "mode": mode, "taille_km": taille,
                     "ecart": ecart, "cpu_s": (apres.ru_utime - avant.ru_utime)
                     + (apres.ru_stime - avant.ru_stime)}
                for ligne in p.stdout.splitlines():
                    if "tuiles occupées" in ligne:
                        r["tuiles"] = int(ligne.split("km, ")[1].split()[0])
                    if "cœur" in ligne:
                        m = ligne.split(";")
                        r["coeur_ms"] = float(m[0].split("cœur")[1].split("ms")[0])
                        r["fabrication_ms"] = float(m[1].split("fabrication")[1].split("ms")[0])
                        r["syntheses"] = float(m[2].split("synthèses")[0])
                        r["servis"] = float(m[3].split("rovers")[0])
                        r["octets"] = float(m[4].split("octets")[0])
                    if "personnelles" in ligne:
                        r["personnelles"] = float(ligne.split(":")[1].split()[0])
                    if "mémoire maximale" in ligne:
                        r["memoire_mo"] = float(ligne.split("maximale")[1].split("Mo")[0])
                r["sortie"] = p.stdout[-800:]
                resultats.append(r)
                print(json.dumps({k: v for k, v in r.items() if k != "sortie"}), flush=True)
                with open(chemin, "w") as f:
                    json.dump(resultats, f, indent=1)
    return resultats


def charge_tableau(travail):
    with open(os.path.join(travail, "charge.json")) as f:
        resultats = json.load(f)
    print("| Atmosphère | Rovers | Service | Tuiles occupées | Synthèses par époque "
          "| dont personnelles | Cœur (ms/époque) | Fabrication (ms/époque) | Total (ms/époque) "
          "| Mémoire max. (Mo) | Octets remis par époque |")
    print("|---|---|---|---|---|---|---|---|---|---|---|")
    for r in resultats:
        if r["mode"] == "vrs":
            service = "E, une station par rover"
        else:
            service = "F, tuiles de %g km, %s" % (
                r["taille_km"], "sans contrôle de pente" if r["ecart"] == "aucun"
                else "contrôle de pente %s m" % r["ecart"])
        print("| %s | %d | %s | %s | %.1f | %s | %.2f | %.2f | %.2f | %.0f | %.0f |" % (
            banc.PASSAGES[r["passage"]]["nom"], r["rovers"], service,
            r.get("tuiles", "-") if r["mode"] != "vrs" else "-", r.get("syntheses", 0.0),
            "%.1f" % r["personnelles"] if "personnelles" in r else "-",
            r.get("coeur_ms", 0.0), r.get("fabrication_ms", 0.0),
            r.get("coeur_ms", 0.0) + r.get("fabrication_ms", 0.0), r.get("memoire_mo", 0.0),
            r.get("octets", 0.0)))


def main():
    p = argparse.ArgumentParser()
    p.add_argument("commande", choices=["tailles", "roule", "charge"])
    p.add_argument("--travail", required=True)
    p.add_argument("--outils")
    p.add_argument("--voies", default="A,B,C,E")
    p.add_argument("--passages", default="1,2,3")
    p.add_argument("--duree", type=int, default=4500)
    p.add_argument("--chauffe", type=int, default=900)
    p.add_argument("--rovers", default="10,100,1000")
    p.add_argument("--atmospheres", default="1,2", help="passages dont on prend l'atmosphère")
    p.add_argument("--refaire", action="store_true")
    p.add_argument("--tableau", action="store_true")
    a = p.parse_args()
    if a.commande == "tailles":
        tailles(a.travail, a.voies.split(","))
        return 0
    if a.commande == "roule" and a.tableau:
        roule_tableau(a.travail)
        return 0
    if a.commande == "charge" and a.tableau:
        charge_tableau(a.travail)
        return 0
    if not a.outils:
        raise SystemExit("--outils outils.json")
    with open(a.outils) as f:
        outils = json.load(f)
    if a.commande == "roule":
        for passage in [int(x) for x in a.passages.split(",")]:
            roule_passage(outils, a.travail, passage, a.duree, a.chauffe, a.refaire)
    else:
        charge(outils, a.travail, [int(x) for x in a.rovers.split(",")],
               [int(x) for x in a.atmospheres.split(",")])
    return 0


if __name__ == "__main__":
    sys.exit(main())
