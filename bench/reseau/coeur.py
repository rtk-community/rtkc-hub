#!/usr/bin/env python3
"""Banc du cœur réseau hors ligne (chantier C-4, étape 3, docs/rtk-reseau.md).

  coeur.py simule --work DOSSIER [--scenario NOM …]   essai d'acceptation sur le simulateur
  coeur.py cout   --work DOSSIER [--bases 10,30]      coût du calcul à 1 Hz (CPU, mémoire)
  coeur.py reel   --work DOSSIER_DU_JEU_4 [options]   données réelles du banc « lignes de base »
  coeur.py resumer --work DOSSIER                     refait les tableaux du dernier passage « reel »

Le calcul est fait par `gnss-net` (crates/hub/src/bin/gnss_net.rs), qui lit un RINEX par base, les
éphémérides radiodiffusées et les coordonnées publiées, et écrit un bilan JSON. Ce script prépare
ses fichiers, le lance, et range les bilans en tableaux.

« simule » : `gnss-sim network` fabrique chaque réseau avec sa vérité ; réussite si aucun entier
n'est faux, si toutes les fermetures sont nulles et si les corrections sont celles de la vérité.

« reel » : relit le dossier préparé par `bench/mrtklib/jeux/lignes-de-base.sh preparer` (RINEX,
éphémérides, ANTEX, coordonnées publiées) et y fait passer le cœur réseau, par sessions (départs
à froid). Sur des données réelles il n'y a pas de vérité : le juge est la **fermeture des
triangles**, publiée par étage, et la tenue des entiers (relâchés, repris).

Variables d'environnement : GNSS_NET (défaut : gnss-net), GNSS_SIM (gnss-sim), MOTEUR_COMMIT.
Bibliothèque standard seulement.
"""
import argparse
import datetime as dt
import json
import os
import statistics
import subprocess
import sys

GPS_EPOCH = dt.datetime(1980, 1, 6)

# Stations du jeu 4 telles qu'elles ont été trouvées au premier passage (10/11/2026).
STATIONS_JEU_4 = ["TLSE", "TLSG", "TLMF", "MARS", "AXPV", "LROC", "CHIZ", "BRMF", "PUYV", "GRAS"]

# Scénarios de l'essai d'acceptation : (nom, ce que c'est, durée s, cadence s, graine, options de
# `gnss-sim network`). Les mêmes que les essais Rust (crates/gnss-engine/tests/netrtk_sim.rs),
# mais par les fichiers.
CENTRE = ["lat=43.6", "lon=1.4", "h=150"]
SCENARIOS = [
    ("triangle-30", "triangle de 30 km, journée calme", 3600, 30, 11, ["net=triangle:30"]),
    ("maillage-60", "maillage de 60 km (9 bases), journée calme", 3600, 30, 12, ["net=grid:3x3:60"]),
    ("maillage-trous", "maillage irrégulier à trous (pas de 50 km)", 3600, 30, 13, ["net=sparse:4x3:50"]),
    ("ionosphere-agitee", "maillage de 60 km, 40 TECU, forte pente, bosse de 4 TECU et onde", 3600, 30, 14,
     ["net=grid:3x2:60", "iono=40:3:-5:1", "iono_bump=4:-80,0:30:120,0", "iono_wave=1:200:30:30"]),
    ("troposphere-contrastee", "triangle de 30 km, humidité forte et en pente, pression en pente", 3600, 30, 15,
     ["net=triangle:30", "tropo=0.25:40:-30:0.02:21600", "tropo_p=-12:2:0", "tropo_grad=2:-1"]),
    ("sauts-de-cycle", "triangle de 30 km, un saut de cycle par récepteur toutes les 5 min", 3600, 30, 16,
     ["net=triangle:30", "slips=300"]),
    ("triangle-30-1hz", "triangle de 30 km à 1 Hz, un quart d'heure", 900, 1, 21, ["net=triangle:30"]),
]

# Tolérances de l'essai d'acceptation sur les corrections (les mêmes que les essais Rust).
MAX_SIGMA = 4.5
MAX_CHI2 = 1.5
IONO_RMS_M = 0.015
NONDISP_RMS_M = 0.020

# Une session de moins d'époques n'est pas comptée (bout de fichier).
MIN_EPOQUES = 20

# Motifs de refus de la validation (ceux de gnss-net), en clair.
MOTIFS = {"trop_peu": "trop peu de satellites candidats", "taux_de_reussite": "taux de réussite insuffisant",
          "ratio": "ratio insuffisant", "incoherent": "flottant incohérent avec l'entier",
          "recherche_incomplete": "recherche incomplète", "candidat_unique": "un seul candidat",
          "numerique": "covariance non définie"}

# Classes de distance des tableaux (km) : borne haute de chaque classe.
CLASSES_KM = [5, 20, 45, 80, 120, 1e9]


# --------------------------------------------------------------------------------------------
# Lancement des programmes

def lancer(cmd, journal=None):
    """Lance une commande ; rend (code, sortie d'erreur). `journal` : fichier où la garder."""
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if journal:
        with open(journal, "w", encoding="utf-8") as f:
            f.write("$ %s\n%s%s" % (" ".join(cmd), p.stdout, p.stderr))
    return p.returncode, p.stderr


def gnss_net(args, bilan, journal=None, programme=None):
    """Lance gnss-net, relit son bilan. Rend (bilan ou None, code, erreur)."""
    programme = programme or os.environ.get("GNSS_NET", "gnss-net")
    try:
        code, err = lancer([programme] + args + ["--json", bilan], journal)
    except FileNotFoundError:
        return None, 127, "%s introuvable (variable GNSS_NET)" % programme
    if not os.path.exists(bilan):
        # gnss-net écrit « gnss-net : <raison> » quand il renonce.
        raisons = [l for l in err.splitlines() if l.startswith("gnss-net : ")]
        return None, code, raisons[-1][len("gnss-net : "):] if raisons else (err.strip() or "pas de bilan")[-300:]
    with open(bilan, encoding="utf-8") as f:
        return json.load(f), code, err


# --------------------------------------------------------------------------------------------
# Essai d'acceptation sur le simulateur

def juger(bilan):
    """Verdict d'acceptation d'un bilan avec vérité : liste des raisons d'un refus (vide : accepté)."""
    v = bilan.get("truth")
    if not v:
        return ["pas de vérité dans le bilan"]
    raisons = []
    if v["wl_wrong"] or v["nl_wrong"]:
        raisons.append("entiers faux : %d (voie large), %d (voie étroite)" % (v["wl_wrong"], v["nl_wrong"]))
    f = bilan["closure"]
    if f["wl_failed"] or f["nl_failed"] or f["events"]:
        raisons.append("fermetures non nulles : %d (voie large), %d (voie étroite)" % (f["wl_failed"], f["nl_failed"]))
    if not f["nl_checked"]:
        raisons.append("aucune fermeture contrôlée")
    if v["corrections"] < 500:
        raisons.append("trop peu de corrections comparées (%d)" % v["corrections"])
    if v["iono_max_sigma"] > MAX_SIGMA or v["iono_chi2"] > MAX_CHI2 or v["iono_rms_m"] > IONO_RMS_M:
        raisons.append("ionosphère hors tolérance (%.1f mm, %.1f σ au pire)"
                       % (1e3 * v["iono_rms_m"], v["iono_max_sigma"]))
    if v["nondisp_max_sigma"] > MAX_SIGMA or v["nondisp_chi2"] > MAX_CHI2 or v["nondisp_rms_m"] > NONDISP_RMS_M:
        raisons.append("part non dispersive hors tolérance (%.1f mm, %.1f σ au pire)"
                       % (1e3 * v["nondisp_rms_m"], v["nondisp_max_sigma"]))
    jamais = [l for l in bilan["links"] if l["stats"]["first_nl_s"] is None]
    if jamais:
        raisons.append("%d liaison(s) jamais fixée(s)" % len(jamais))
    return raisons


def ligne_simule(nom, quoi, bilan, raisons):
    """Ligne du tableau d'acceptation."""
    if bilan is None:
        return "| %s | %s | — | — | — | — | — | — | — | — | **échec : %s** |" % (nom, quoi, "; ".join(raisons))
    v, f, c = bilan["truth"], bilan["closure"], bilan["cost"]
    liens = bilan["links"]
    km = [l["km"] for l in liens]
    premiere = [l["stats"]["first_nl_s"] for l in liens if l["stats"]["first_nl_s"] is not None]
    return "| %s | %s | %d / %d / %d | %.0f à %.0f | %d sur %d | %d sur %d | %d sur %d | %.1f (%.0f) | %.1f (%.0f) | %s | %s |" % (
        nom, quoi, c["stations"], c["links"], c["triangles"], min(km), max(km),
        v["wl_wrong"] + v["nl_wrong"], v["wl_checked"] + v["nl_checked"],
        f["wl_failed"], f["wl_checked"], f["nl_failed"], f["nl_checked"],
        1e3 * v["iono_rms_m"], 1e3 * v["iono_truth_rms_m"], 1e3 * v["nondisp_rms_m"], 1e3 * v["nondisp_truth_rms_m"],
        ("%.0f" % (statistics.median(premiere) / 60.0)) if premiere else "jamais",
        "accepté" if not raisons else "**refusé : %s**" % " ; ".join(raisons))


ENTETE_SIMULE = (
    "| Scénario | Réseau | Bases / liaisons / triangles | Liaisons (km) | Entiers faux | "
    "Fermetures non nulles, voie large | voie étroite | Ionosphère : écart (valeur vraie), mm | "
    "Non dispersif : écart (valeur vraie), mm | Première fixation complète (min, médiane) | Verdict |\n"
    "| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |")


def simule(work, seulement=None, journal=print):
    """Passe les scénarios ; rend (texte du tableau, nombre de refus)."""
    sim = os.environ.get("GNSS_SIM", "gnss-sim")
    lignes, refus = [ENTETE_SIMULE], 0
    for nom, quoi, duree, pas, graine, options in SCENARIOS:
        if seulement and nom not in seulement:
            continue
        d = os.path.join(work, nom)
        os.makedirs(d, exist_ok=True)
        journal("scénario %s : %s" % (nom, quoi))
        try:
            code, err = lancer([sim, "network", d, str(duree), str(pas), str(graine)] + CENTRE + options
                               + ["rover=ROV1:1,1"], os.path.join(d, "gnss-sim.log"))
        except FileNotFoundError:
            code, err = 127, "%s introuvable (variable GNSS_SIM)" % sim
        if code:
            lignes.append(ligne_simule(nom, quoi, None, ["gnss-sim : %s" % (err.strip().splitlines() or ["?"])[-1]]))
            refus += 1
            continue
        # Le rover du simulateur n'est pas une base : il n'entre pas dans le réseau.
        obs = sorted(f for f in os.listdir(d) if f.endswith(".obs") and not f.startswith("ROV"))
        args = ["--nav", os.path.join(d, "brdc.nav"), "--coords", os.path.join(d, "coordonnees.csv"),
                "--truth", os.path.join(d, "truth.json")]
        for f in obs:
            args += ["--obs", os.path.join(d, f)]
        bilan, code, err = gnss_net(args, os.path.join(d, "bilan.json"), os.path.join(d, "gnss-net.log"))
        raisons = juger(bilan) if bilan else ["gnss-net : %s" % err]
        if bilan and code not in (0, 1):
            raisons.append("gnss-net : code %d" % code)
        refus += bool(raisons)
        lignes.append(ligne_simule(nom, quoi, bilan, raisons))
    return "\n".join(lignes), refus


# --------------------------------------------------------------------------------------------
# Coût du calcul

def cout(work, tailles, duree=900, journal=print):
    """Réseaux réguliers de 40 km à 1 Hz ; rend le tableau du coût."""
    sim = os.environ.get("GNSS_SIM", "gnss-sim")
    lignes = ["| Bases | Liaisons | Triangles | Époques (1 Hz) | ms par époque | µs par liaison et par époque | "
              "Part d'un cœur de cette machine à 1 Hz | Mémoire prise par le calcul (Mo) | "
              "Mémoire du processus, fichiers lus compris (Mo) | Entiers faux |",
              "| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |"]
    for n in tailles:
        # Le maillage le plus carré qui a exactement n bases (10 : 5 × 2 ; 30 : 6 × 5).
        ny = max(d for d in range(1, int(n ** 0.5) + 1) if n % d == 0)
        nx = n // ny
        d = os.path.join(work, "cout-%d" % (nx * ny))
        os.makedirs(d, exist_ok=True)
        journal("coût : %d bases (%d × %d), %d s à 1 Hz" % (nx * ny, nx, ny, duree))
        code, err = lancer([sim, "network", d, str(duree), "1", "41"] + CENTRE + ["net=grid:%dx%d:40" % (nx, ny),
                           "rover=ROV1:1,1"], os.path.join(d, "gnss-sim.log"))
        if code:
            lignes.append("| %d | échec de gnss-sim : %s |" % (nx * ny, err.strip()[-200:]))
            continue
        args = ["--nav", os.path.join(d, "brdc.nav"), "--coords", os.path.join(d, "coordonnees.csv"),
                "--truth", os.path.join(d, "truth.json")]
        for f in sorted(os.listdir(d)):
            if f.endswith(".obs") and not f.startswith("ROV"):
                args += ["--obs", os.path.join(d, f)]
        bilan, code, err = gnss_net(args, os.path.join(d, "bilan.json"), os.path.join(d, "gnss-net.log"))
        if not bilan:
            lignes.append("| %d | échec de gnss-net : %s |" % (nx * ny, err))
            continue
        c, v = bilan["cost"], bilan["truth"]
        lignes.append("| %d | %d | %d | %d | %.2f | %.0f | %.2f %% | %.1f | %.0f | %d sur %d |" % (
            c["stations"], c["links"], c["triangles"], bilan["epochs"], c["ms_per_epoch"], c["us_per_link_epoch"],
            c["core_share_pct"], (c["rss_after_mb"] or 0) - (c["rss_before_mb"] or 0), c["rss_peak_mb"] or 0,
            v["wl_wrong"] + v["nl_wrong"], v["wl_checked"] + v["nl_checked"]))
    return "\n".join(lignes)


# --------------------------------------------------------------------------------------------
# Données réelles : le dossier du jeu 4

def secondes_gps(t):
    return (t - GPS_EPOCH).total_seconds()


def jour_date(jour):
    """« 2026-299 » → date."""
    annee, jjj = jour.split("-")
    return dt.datetime(int(annee), 1, 1) + dt.timedelta(int(jjj) - 1)


def sessions(jour, heures):
    """Tranches du jour (début, fin) en secondes GPS ; une seule si `heures` vaut 24 ou plus."""
    debut = jour_date(jour)
    if heures <= 0 or heures >= 24:
        return [(secondes_gps(debut), secondes_gps(debut) + 86399.0)]
    out, t = [], debut
    while t + dt.timedelta(hours=heures) <= debut + dt.timedelta(days=1):
        out.append((secondes_gps(t), secondes_gps(t + dt.timedelta(hours=heures)) - 1.0))
        t += dt.timedelta(hours=heures)
    return out


def stations_du_jour(work, prep, jour, seulement=None):
    """Stations utilisables d'un jour préparé par le jeu 4 : {code: {"obs": chemin, "xyz": (x, y, z)}}
    et la liste de celles qui ont été écartées, avec la raison.

    Les chemins de preparation.json sont ceux de la machine (ou du conteneur) qui a préparé : on
    reprend donc la disposition du dossier (donnees/<jour>/<STATION>.rnx), pas ces chemins."""
    out, ecartees = {}, []
    for sta, info in sorted(prep["jours"][jour]["stations"].items()):
        code = sta[:4].upper()
        if seulement and code not in seulement:
            continue
        obs = os.path.join(work, "donnees", jour, "%s.rnx" % sta.upper())
        if not os.path.exists(obs):
            ecartees.append((code, "RINEX absent (%s)" % obs))
        elif "publiee" not in info:
            ecartees.append((code, "absente des coordonnées publiées"))
        else:
            out[code] = {"obs": obs, "xyz": tuple(info["publiee"]["xyz"]), "station": sta}
    return out, ecartees


def reel(work, jours=None, seulement=None, heures=2.0, max_km=150.0, elev=10.0, systemes="G,E",
         sessions_max=None, journal=print, code_l2=None):
    """Passe le cœur réseau sur le dossier du jeu 4. Rend le résultat (aussi écrit dans
    work/reseau/resultat.json et resultat.md)."""
    chemin = os.path.join(work, "preparation.json")
    if not os.path.exists(chemin):
        raise SystemExit("%s introuvable : lancer d'abord « bench/mrtklib/jeux/lignes-de-base.sh preparer » "
                         "(voir bench/reseau/README.md)" % chemin)
    with open(chemin, encoding="utf-8") as f:
        prep = json.load(f)
    atx = os.path.join(work, "donnees", "antennes.atx")
    sortie = os.path.join(work, "reseau")
    res = {"format": "banc-reseau/1", "commit": os.environ.get("MOTEUR_COMMIT", "inconnu"),
           "reglages": {"session_h": heures, "max_km": max_km, "elev": elev, "systemes": systemes},
           "passages": [], "ecartees": [], "erreurs": [], "sessions_sans_mesures": 0}
    for jour in jours or sorted(prep["jours"]):
        if jour not in prep["jours"]:
            res["erreurs"].append("jour %s absent de la préparation" % jour)
            continue
        stations, ecartees = stations_du_jour(work, prep, jour, seulement)
        res["ecartees"] += [(jour, c, r) for c, r in ecartees]
        nav = os.path.join(work, "donnees", jour, "brdc.rnx")
        if len(stations) < 2 or not os.path.exists(nav):
            res["erreurs"].append("jour %s : %d station(s) utilisable(s)%s" % (
                jour, len(stations), "" if os.path.exists(nav) else ", éphémérides absentes"))
            continue
        d = os.path.join(sortie, jour)
        os.makedirs(d, exist_ok=True)
        coords = os.path.join(d, "coordonnees.csv")
        with open(coords, "w", encoding="utf-8") as f:
            f.write("station,x,y,z\n")
            for code, s in stations.items():
                f.write("%s,%.4f,%.4f,%.4f\n" % ((code,) + s["xyz"]))
        tranches = sessions(jour, heures)
        for n, (debut, fin) in enumerate(tranches[:sessions_max] if sessions_max else tranches):
            args = ["--nav", nav, "--coords", coords, "--max-km", "%g" % max_km, "--elev", "%g" % elev,
                    "--systems", systemes, "--start", "%.0f" % debut, "--end", "%.0f" % fin]
            if os.path.exists(atx):
                args += ["--atx", atx]
            if code_l2:
                args += ["--l2", code_l2]
            for s in stations.values():
                args += ["--obs", s["obs"]]
            nom = "s%02d" % n
            journal("jour %s, session %s : %d stations" % (jour, nom, len(stations)))
            bilan, code, err = gnss_net(args, os.path.join(d, nom + ".json"), os.path.join(d, nom + ".log"))
            if bilan and bilan["epochs"] < MIN_EPOQUES:
                bilan, err = None, "moins de deux bases utilisables (%d époques)" % bilan["epochs"]
            if not bilan:
                # Tranche du jour sans mesures (fichiers plus courts que le jour) : pas une erreur.
                if "moins de deux bases utilisables" in err:
                    res["sessions_sans_mesures"] += 1
                else:
                    res["erreurs"].append("jour %s, session %s : %s" % (jour, nom, err))
                continue
            res["passages"].append({"jour": jour, "session": nom, "bilan": bilan})
    res["resume"] = resumer(res["passages"])
    os.makedirs(sortie, exist_ok=True)
    with open(os.path.join(sortie, "resultat.json"), "w", encoding="utf-8") as f:
        json.dump(res, f, ensure_ascii=False)
    with open(os.path.join(sortie, "resultat.md"), "w", encoding="utf-8") as f:
        f.write(resultat_md(res))
    return res


def _mediane(v):
    v = [x for x in v if x is not None]
    return statistics.median(v) if v else None


def resumer(passages):
    """Regroupe les bilans des sessions : par liaison, par triangle, par classe de distance."""
    liens, triangles, plans, sans_majorite, trop_peu = {}, {}, {}, {}, {}
    codes_l2, bases_l2 = set(), set()
    cout_ms, notes, antennes = [], [], set()
    for p in passages:
        b = p["bilan"]
        cout_ms.append(b["cost"]["us_per_link_epoch"])
        antennes.add(bool(b.get("antennas_applied")))
        for n in b.get("notes", []):
            if n not in notes:
                notes.append(n)
        for l in b["links"]:
            s = l["stats"]
            e = liens.setdefault((l["a"], l["b"]), {
                "a": l["a"], "b": l["b"], "km": l["km"], "dh_m": l["dh_m"], "signaux": l["signals"],
                "en_triangle": l["in_triangle"], "sessions": 0, "sat_epoques": 0, "large": 0, "etroite": 0,
                "fermes": 0, "premiere_large": [], "premiere_etroite": [], "jamais_etroite": 0, "sauts": 0,
                "large_relaches": 0, "etroite_relaches": 0, "reprises_fermeture": 0, "refus": {}})
            e["sessions"] += 1
            e["sat_epoques"] += s["sat_epochs"]
            e["large"] += s["wl_sat_epochs"]
            e["etroite"] += s["nl_sat_epochs"]
            e["fermes"] += s["closed_sat_epochs"]
            e["premiere_large"].append(s["first_wl_s"])
            e["premiere_etroite"].append(s["first_nl_s"])
            e["jamais_etroite"] += s["first_nl_s"] is None
            e["sauts"] += s["slips"]
            e["large_relaches"] += s["wl_released"]
            e["etroite_relaches"] += s["nl_released"]
            e["reprises_fermeture"] += s["closure_resets"]
            for k, v in s.get("nl_refusals", {}).items():
                e["refus"][k] = e["refus"].get(k, 0) + v
            if l["signals"] and l["signals"] not in e["signaux"]:
                e["signaux"] = (e["signaux"] + " ; " + l["signals"]).strip(" ;")
        # Code GPS L2 du réseau (absent des bilans d'avant le 13/11/2026 ; None : pas de code commun).
        # Version fine : bases dont le code n'est pas celui du réseau.
        for nom, code in (b.get("l2_stations") or {}).items():
            bases_l2.add("%s %s" % (nom, {"W": "L2W", "C": "L2C"}.get(code, "aucun")))
        if "l2_plan" in b:
            codes_l2.add({"W": "L2W", "C": "L2C"}.get(b["l2_plan"], "aucun commun"))
        for sysc, paire in (b.get("band_plan") or {}).items():
            plans.setdefault(sysc, set()).add("%s %d+%d" % (sysc, paire[0], paire[1]))
        for t in b["triangles"]:
            e = triangles.setdefault(tuple(t["stations"]), {
                "stations": t["stations"], "km": t["km"], "sessions": 0, "large_controles": 0,
                "large_non_fermes": 0, "etroite_controles": 0, "etroite_non_fermes": 0,
                "large_non_comparables": 0, "etroite_non_comparables": 0,
                "large_sans_majorite": 0, "etroite_sans_majorite": 0,
                "large_trop_peu": 0, "etroite_trop_peu": 0})
            e["sessions"] += 1
            # Absents des bilans d'avant le 12/11/2026 : zéro.
            e["large_non_comparables"] += t.get("wl_incomparable", 0)
            e["etroite_non_comparables"] += t.get("nl_incomparable", 0)
            # « Sans majorité » (absents des bilans d'avant le 13/11/2026 : zéro), aussi par constellation.
            e["large_sans_majorite"] += t.get("wl_no_majority", 0)
            e["etroite_sans_majorite"] += t.get("nl_no_majority", 0)
            for sysc, (large, etroite) in (t.get("no_majority") or {}).items():
                v = sans_majorite.setdefault(sysc, [0, 0])
                v[0] += large
                v[1] += etroite
            # « Trop peu de satellites » : groupes de moins de trois (même règle pour les anciens bilans).
            e["large_trop_peu"] += t.get("wl_too_few", 0)
            e["etroite_trop_peu"] += t.get("nl_too_few", 0)
            for sysc, (large, etroite) in (t.get("too_few") or {}).items():
                v = trop_peu.setdefault(sysc, [0, 0])
                v[0] += large
                v[1] += etroite
            e["large_controles"] += t["wl_checked"]
            e["large_non_fermes"] += t["wl_failed"]
            e["etroite_controles"] += t["nl_checked"]
            e["etroite_non_fermes"] += t["nl_failed"]
    pc = lambda a, b: 100.0 * a / b if b else None
    for e in liens.values():
        e["large_pct"] = pc(e["large"], e["sat_epoques"])
        e["etroite_pct"] = pc(e["etroite"], e["sat_epoques"])
        e["fermes_pct"] = pc(e["fermes"], e["sat_epoques"])
        e["premiere_large_s"] = _mediane(e.pop("premiere_large"))
        e["premiere_etroite_s"] = _mediane(e.pop("premiere_etroite"))
    for e in triangles.values():
        e["large_fermes_pct"] = pc(e["large_controles"] - e["large_non_fermes"], e["large_controles"])
        e["etroite_fermes_pct"] = pc(e["etroite_controles"] - e["etroite_non_fermes"], e["etroite_controles"])
    classes = []
    bas = 0
    for haut in CLASSES_KM:
        dedans = [e for e in liens.values() if bas <= e["km"] < haut]
        if dedans:
            tot = lambda k: sum(e[k] for e in dedans)
            classes.append({"de_km": bas, "a_km": None if haut > 1e6 else haut, "liaisons": len(dedans),
                            "large_pct": pc(tot("large"), tot("sat_epoques")),
                            "etroite_pct": pc(tot("etroite"), tot("sat_epoques")),
                            "premiere_etroite_s": _mediane([e["premiere_etroite_s"] for e in dedans]),
                            "sessions_jamais_fixees": tot("jamais_etroite"), "sessions": tot("sessions"),
                            "etroite_relaches": tot("etroite_relaches")})
        bas = haut
    tt = lambda k: sum(e[k] for e in triangles.values())
    return {
        "liaisons": sorted(liens.values(), key=lambda e: e["km"]),
        "triangles": sorted(triangles.values(), key=lambda e: max(e["km"])),
        "classes": classes,
        "fermeture": {"large_controles": tt("large_controles"), "large_non_fermes": tt("large_non_fermes"),
                      "large_fermes_pct": pc(tt("large_controles") - tt("large_non_fermes"), tt("large_controles")),
                      "etroite_controles": tt("etroite_controles"), "etroite_non_fermes": tt("etroite_non_fermes"),
                      "etroite_fermes_pct": pc(tt("etroite_controles") - tt("etroite_non_fermes"),
                                               tt("etroite_controles")),
                      "large_non_comparables": tt("large_non_comparables"),
                      "etroite_non_comparables": tt("etroite_non_comparables"),
                      "large_sans_majorite": tt("large_sans_majorite"),
                      "etroite_sans_majorite": tt("etroite_sans_majorite"),
                      # Par constellation : {"G": [voie large, voie étroite]}.
                      "sans_majorite": dict(sorted(sans_majorite.items())),
                      "large_trop_peu": tt("large_trop_peu"),
                      "etroite_trop_peu": tt("etroite_trop_peu"),
                      "trop_peu": dict(sorted(trop_peu.items()))},
        "paires_du_reseau": sorted(x for v in plans.values() for x in v),
        "code_l2_du_reseau": sorted(codes_l2),
        "bases_autre_code_l2": sorted(bases_l2),
        "us_par_liaison_epoque": _mediane(cout_ms),
        "antennes_appliquees": sorted(antennes),
        "notes": notes,
    }


def _trop_peu(f, etage):
    """Cellule « trop peu de satellites » d'un étage, comme [_sans_majorite]."""
    total = f.get("etroite_trop_peu" if etage else "large_trop_peu", 0)
    detail = ", ".join("%s %d" % (sysc, v[etage]) for sysc, v in sorted((f.get("trop_peu") or {}).items()))
    return "%d : %s" % (total, detail) if detail else "%d" % total


def _sans_majorite(f, etage):
    """Cellule « sans majorité » d'un étage (0 : voie large, 1 : voie étroite) : total, puis le
    détail par constellation (« 698 : G 698, E 0 »). Bilans d'avant le 13/11/2026 : 0."""
    total = f.get("etroite_sans_majorite" if etage else "large_sans_majorite", 0)
    detail = ", ".join("%s %d" % (sysc, v[etage]) for sysc, v in sorted((f.get("sans_majorite") or {}).items()))
    return "%d : %s" % (total, detail) if detail else "%d" % total


def _pc(v, chiffres=1):
    return "—" if v is None else ("%.*f %%" % (chiffres, v)).replace(".", ",")


def _minutes(v):
    return "jamais" if v is None else ("%.1f" % (v / 60.0)).replace(".", ",")


def resultat_md(res):
    """Tableaux du passage sur données réelles."""
    r, g = res["resume"], res["reglages"]
    f = r["fermeture"]
    out = ["# Cœur réseau sur données réelles (chantier C-4, étape 3)", "",
           "Commit du moteur : `%s`. %d session(s) de %g h, liaisons jusqu'à %g km, masque %g°, constellations %s."
           % (res["commit"], len(res["passages"]), g["session_h"], g["max_km"], g["elev"], g["systemes"]),
           "Chaque session part à froid. Il n'y a pas de vérité : le juge est la fermeture des triangles.", ""]
    if not res["passages"]:
        out += ["**Aucune session calculée.**", ""]
    out += ["## Fermeture des triangles, par étage", "",
            "Une fermeture se contrôle par satellite et par époque, quand les trois côtés du triangle ont "
            "fixé ce satellite. « Non fermés » : la somme des entiers autour du triangle n'est pas celle "
            "des autres satellites, donc un entier au moins est faux ; ses corrections sont alors retirées.", "",
            "« Non comparables » : les trois côtés ont un entier, mais formés de paires de fréquences "
            "différentes (Galileo E1 + E5a sur l'un, E1 + E5b sur l'autre), ou une base y entre par deux "
            "signaux différents (GPS L2W d'un côté, L2C de l'autre) ; leur somme n'a pas de sens, "
            "ils ne sont ni contrôlés ni additionnés. Paire de fréquences du réseau, par constellation : "
            + (", ".join(r.get("paires_du_reseau") or []) or "aucune commune (chaque liaison prend la sienne)")
            + "." + (" Code GPS L2 du réseau : %s." % ", ".join(r["code_l2_du_reseau"])
                     if r.get("code_l2_du_reseau") else "")
            + (" Bases sur un autre code, celui qu'elles suivent sur le plus de satellites : %s."
               % ", ".join(r["bases_autre_code_l2"]) if r.get("bases_autre_code_l2") else ""), "",
            "« Sans majorité » : les trois côtés ont un entier et la même paire de fréquences, mais dans "
            "la constellation aucune somme n'est majoritaire (au moins trois satellites, tous en désaccord) : "
            "on ne sait pas lequel est faux. Tout le groupe est mis en doute, repris, et ses corrections "
            "retirées ; il n'entre ni dans les contrôles ni dans les non fermés. Compté ici, par constellation.", "",
            "« Trop peu de satellites » : les trois côtés ont un entier et la même paire de fréquences, "
            "mais la constellation n'a qu'un ou deux satellites dans ce cas : pas de majorité possible. "
            "Ils ne sont ni contrôlés ni repris, et leurs corrections ne sont pas certifiées. "
            "Compté ici, par constellation.", "",
            "| Étage | Contrôles | Non fermés | Part qui ferme | Non comparables | Sans majorité (par constellation) "
            "| Trop peu de satellites (par constellation) |",
            "| --- | --- | --- | --- | --- | --- | --- |",
            "| Voie large | %d | %d | %s | %d | %s | %s |" % (
                f["large_controles"], f["large_non_fermes"], _pc(f["large_fermes_pct"], 3),
                f.get("large_non_comparables", 0), _sans_majorite(f, 0), _trop_peu(f, 0)),
            "| Voie étroite | %d | %d | %s | %d | %s | %s |" % (
                f["etroite_controles"], f["etroite_non_fermes"], _pc(f["etroite_fermes_pct"], 3),
                f.get("etroite_non_comparables", 0), _sans_majorite(f, 1), _trop_peu(f, 1)), ""]
    if r["triangles"]:
        out += ["| Triangle | Côtés (km) | Sessions | Voie large : contrôles | non fermés | non comparables "
                "| Voie étroite : contrôles | non fermés | non comparables "
                "| Sans majorité : voie large | voie étroite | Trop peu de satellites : voie large | voie étroite |",
                "| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |"]
        for t in r["triangles"]:
            out.append("| %s | %s | %d | %d | %d | %d | %d | %d | %d | %d | %d | %d | %d |" % (
                "-".join(t["stations"]), " / ".join("%.0f" % k for k in t["km"]), t["sessions"],
                t["large_controles"], t["large_non_fermes"], t.get("large_non_comparables", 0),
                t["etroite_controles"], t["etroite_non_fermes"], t.get("etroite_non_comparables", 0),
                t.get("large_sans_majorite", 0), t.get("etroite_sans_majorite", 0),
                t.get("large_trop_peu", 0), t.get("etroite_trop_peu", 0)))
        out.append("")
    else:
        out += ["Aucun triangle dans ce réseau : rien n'a pu être contrôlé par fermeture.", ""]
    out += ["## Par liaison", "",
            "Parts en satellites × époques (au-dessus du masque, deux fréquences aux deux bouts). "
            "« Relâchés » : entiers maintenus puis abandonnés par la surveillance (un entier faux, ou une "
            "mesure abîmée). « Reprises » : satellites repris après une fermeture non nulle.", "",
            "| Liaison | km | Dénivelé (m) | Signaux | Dans un triangle | Sessions | Voie large | Voie étroite | "
            "Fermés | 1re voie large (min) | 1re voie étroite (min) | Sessions jamais fixées | Sauts | "
            "Relâchés (large / étroite) | Reprises |",
            "| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |"]
    for e in r["liaisons"]:
        out.append("| %s-%s | %.1f | %.0f | %s | %s | %d | %s | %s | %s | %s | %s | %d | %d | %d / %d | %d |" % (
            e["a"], e["b"], e["km"], e["dh_m"], e["signaux"] or "aucun", "oui" if e["en_triangle"] else "non",
            e["sessions"], _pc(e["large_pct"]), _pc(e["etroite_pct"]), _pc(e["fermes_pct"]),
            _minutes(e["premiere_large_s"]), _minutes(e["premiere_etroite_s"]), e["jamais_etroite"], e["sauts"],
            e["large_relaches"], e["etroite_relaches"], e["reprises_fermeture"]))
    refus = [(e, e["refus"]) for e in r["liaisons"] if e["refus"]]
    if refus:
        out += ["", "Refus de la validation de la voie étroite (nombre d'époques, par motif ; un refus n'est pas "
                "une erreur, c'est le contrôle qui attend d'être sûr) :", ""]
        for e, motifs in refus:
            out.append("- %s-%s : %s" % (e["a"], e["b"], ", ".join(
                "%s %d" % (MOTIFS.get(k, k), v) for k, v in sorted(motifs.items(), key=lambda kv: -kv[1]))))
    out += ["", "## Par distance", "",
            "| Liaisons de | Nombre | Voie large | Voie étroite | 1re voie étroite (min, médiane) | "
            "Sessions jamais fixées | Entiers de voie étroite relâchés |", "| --- | --- | --- | --- | --- | --- | --- |"]
    for c in r["classes"]:
        out.append("| %s | %d | %s | %s | %s | %d sur %d | %d |" % (
            ("%g à %g km" % (c["de_km"], c["a_km"])) if c["a_km"] else "plus de %g km" % c["de_km"],
            c["liaisons"], _pc(c["large_pct"]), _pc(c["etroite_pct"]), _minutes(c["premiere_etroite_s"]),
            c["sessions_jamais_fixees"], c["sessions"], c["etroite_relaches"]))
    out += ["", "## À savoir", ""]
    if r["us_par_liaison_epoque"] is not None:
        out.append("- Coût : %.0f µs par liaison et par époque sur cette machine (médiane des sessions)."
                   % r["us_par_liaison_epoque"])
    if r["antennes_appliquees"] == [True]:
        out.append("- Calibrations d'antennes (ANTEX) appliquées à toutes les stations.")
    else:
        out.append("- **Calibrations d'antennes non appliquées** (ANTEX absent, ou une antenne inconnue) : "
                   "entre antennes différentes, la voie étroite en souffre.")
    for n in r["notes"]:
        out.append("- %s" % n)
    if res.get("sessions_sans_mesures"):
        out.append("- %d session(s) sans mesures (fichiers plus courts que le jour)." % res["sessions_sans_mesures"])
    for jour, code, raison in res["ecartees"]:
        out.append("- %s, %s : %s." % (jour, code, raison))
    for e in res["erreurs"]:
        out.append("- **Erreur** : %s." % e)
    return "\n".join(out) + "\n"


# --------------------------------------------------------------------------------------------

def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="commande", required=True)
    s = sub.add_parser("simule", help="essai d'acceptation sur le simulateur")
    s.add_argument("--work", required=True)
    s.add_argument("--scenario", action="append", help="nom de scénario, répétable (défaut : tous)")
    c = sub.add_parser("cout", help="coût du calcul à 1 Hz")
    c.add_argument("--work", required=True)
    c.add_argument("--bases", default="10,30", help="tailles de réseau (défaut : 10,30)")
    c.add_argument("--duree", type=int, default=900, help="durée simulée en secondes (défaut 900)")
    for nom in ("reel", "resumer"):
        r = sub.add_parser(nom, help="données réelles du jeu 4" if nom == "reel" else "refait les tableaux")
        r.add_argument("--work", default=os.environ.get("WORK") or os.path.join(os.getcwd(), "resultats", "lignes-de-base"),
                       help="dossier du jeu 4 (celui de lignes-de-base.sh)")
        if nom == "reel":
            r.add_argument("--jour", action="append", help="AAAA-JJJ, répétable (défaut : tous les jours préparés)")
            r.add_argument("--stations", help="codes séparés par des virgules (défaut : toutes celles du dossier)")
            r.add_argument("--session-h", type=float, default=2.0, help="durée d'une session (défaut 2 ; 24 : le jour entier)")
            r.add_argument("--sessions-max", type=int, help="ne calculer que les N premières sessions (essai rapide)")
            r.add_argument("--max-km", type=float, default=150.0, help="longueur maximale d'une liaison (défaut 150)")
            r.add_argument("--elev", type=float, default=10.0)
            r.add_argument("--systemes", default="G,E")
            r.add_argument("--code-l2", choices=["declare", "suivi"],
                           help="règle du code GPS L2 : un code déclaré pour le réseau, ou par base "
                                "d'après les satellites suivis (défaut : celle du moteur)")
    a = ap.parse_args(argv)
    if a.commande == "simule":
        os.makedirs(a.work, exist_ok=True)
        tableau, refus = simule(a.work, a.scenario, journal=lambda m: print(m, file=sys.stderr))
        with open(os.path.join(a.work, "acceptation.md"), "w", encoding="utf-8") as f:
            f.write(tableau + "\n")
        print(tableau)
        print("essai simulé : %s" % ("réussi" if not refus else "ÉCHEC (%d scénario(s))" % refus))
        return 1 if refus else 0
    if a.commande == "cout":
        os.makedirs(a.work, exist_ok=True)
        tableau = cout(a.work, [int(x) for x in a.bases.split(",")], a.duree, journal=lambda m: print(m, file=sys.stderr))
        with open(os.path.join(a.work, "cout.md"), "w", encoding="utf-8") as f:
            f.write(tableau + "\n")
        print(tableau)
        return 0
    if a.commande == "resumer":
        chemin = os.path.join(a.work, "reseau", "resultat.json")
        with open(chemin, encoding="utf-8") as f:
            res = json.load(f)
        res["resume"] = resumer(res["passages"])
        texte = resultat_md(res)
        with open(os.path.join(a.work, "reseau", "resultat.md"), "w", encoding="utf-8") as f:
            f.write(texte)
        print(texte)
        return 0
    seulement = [s.strip().upper()[:4] for s in a.stations.split(",")] if a.stations else None
    res = reel(a.work, a.jour, seulement, a.session_h, a.max_km, a.elev, a.systemes, a.sessions_max,
               journal=lambda m: print(m, file=sys.stderr), code_l2=a.code_l2)
    print(resultat_md(res))
    print("résultat : %s" % os.path.join(a.work, "reseau", "resultat.md"), file=sys.stderr)
    return 0 if res["passages"] else 1


if __name__ == "__main__":
    sys.exit(main())
