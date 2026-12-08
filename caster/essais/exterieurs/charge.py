#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
"""Charge et endurance du caster, vu de l'extérieur (127.0.0.1), avec le générateur chargeur.c.

    python3 charge.py paliers [--pi4]            # 100, 1 000, 5 000, 10 000 rovers
    python3 charge.py endurance --heures 24 [--pi4]
    python3 charge.py rapport                    # réécrit charge.md d'après resultats/

--pi4 : le caster est bridé par des cgroups (processeur et mémoire) pour ressembler à un
Raspberry Pi 4. C'est une SIMULATION sur un processeur x86, pas une mesure sur un Pi.
Les résultats (CSV et JSON) vont dans resultats/ ; rien d'autre n'est écrit hors du dossier de
travail temporaire.
"""
import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time

import commun

CHARGEUR = os.path.join(commun.ICI, ".outils", "chargeur")
RESULTATS = os.path.join(commun.ICI, "resultats")
PALIERS = [(100, 50), (1000, 100), (5000, 250), (10000, 500)]

# Simulation d'un Raspberry Pi 4 : voir charge.md § « Simulation ».
PI4_PART_COEUR = 0.25      # part d'un cœur de cette machine laissée au caster (un seul fil)
PI4_PERIODE_US = 10000     # période courte : le bridage ne crée pas de pauses de 100 ms
PI4_MEMOIRE = 1 << 30      # 1 Gio
CGROUP = "essais-ext-pi4"


def position_base(i, nombre):
    """Même grille que chargeur.c : 41°–51° N, 5° O–8° E."""
    cote = 1
    while cote * cote < nombre:
        cote += 1
    return 41.0 + 10.0 * (i // cote) / cote, -5.0 + 13.0 * (i % cote) / cote


def preparer(port, sources, dossier):
    bases = []
    for i in range(sources):
        lat, lon = position_base(i, sources)
        bases.append(("B%04d" % (i + 1), i, lat, lon))
    # idle_max_delay : un rover NEAR ne reçoit rien avant sa première GGA ; défauts gardés partout ailleurs.
    return commun.Caster(port, bases=bases, tls=False, dossier=dossier)


def brider(pid):
    """Place le caster (par son PID) dans des cgroups v1 processeur et mémoire. Rend un texte."""
    cpu = os.path.join("/sys/fs/cgroup/cpu", CGROUP)
    mem = os.path.join("/sys/fs/cgroup/memory", CGROUP)
    for d in (cpu, mem):
        os.makedirs(d, exist_ok=True)
    with open(os.path.join(cpu, "cpu.cfs_period_us"), "w") as f:
        f.write(str(PI4_PERIODE_US))
    with open(os.path.join(cpu, "cpu.cfs_quota_us"), "w") as f:
        f.write(str(int(PI4_PERIODE_US * PI4_PART_COEUR)))
    with open(os.path.join(mem, "memory.limit_in_bytes"), "w") as f:
        f.write(str(PI4_MEMOIRE))
    for d in (cpu, mem):
        with open(os.path.join(d, "cgroup.procs"), "w") as f:
            f.write(str(pid))
    return "processeur : %d %% d'un cœur ; mémoire : %d Mio" % (PI4_PART_COEUR * 100, PI4_MEMOIRE >> 20)


def etranglements():
    try:
        with open(os.path.join("/sys/fs/cgroup/cpu", CGROUP, "cpu.stat")) as f:
            return dict(l.split() for l in f)
    except OSError:
        return {}


def fils(pid):
    try:
        with open("/proc/%d/status" % pid) as f:
            for ligne in f:
                if ligne.startswith("Threads:"):
                    return int(ligne.split()[1])
    except OSError:
        pass
    return 0


def lancer_chargeur(caster, sources, rovers, duree, montee, csv, session=0, rapport=5, near=20, ntrip2=30,
                    attendre=True, journal=None):
    commande = [CHARGEUR, "--port", str(caster.port), "--sources", str(sources), "--rovers", str(rovers),
                "--duree", str(duree), "--montee", str(montee), "--near", str(near), "--ntrip2", str(ntrip2),
                "--session", str(session), "--rapport", str(rapport), "--pid", str(caster.pid()), "--csv", csv]
    if not attendre:
        return subprocess.Popen(commande, stdout=journal, stderr=journal, stdin=subprocess.DEVNULL,
                                start_new_session=True)
    r = subprocess.run(commande, capture_output=True, text=True)
    bilan = {}
    for ligne in r.stdout.splitlines():
        if ligne.startswith("BILAN "):
            for mot in ligne.split()[1:]:
                cle, _, valeur = mot.partition("=")
                bilan[cle] = float(valeur)
    if not bilan:
        raise RuntimeError("chargeur sans bilan : " + (r.stderr or r.stdout)[-400:])
    if "lots_sautes" not in bilan:
        raise RuntimeError("générateur trop ancien : make -C essais/exterieurs chargeur")
    return bilan


def lire_csv(chemin):
    lignes = []
    with open(chemin) as f:
        colonnes = f.readline().strip().split(";")
        for ligne in f:
            valeurs = ligne.strip().split(";")
            if len(valeurs) == len(colonnes):
                lignes.append(dict(zip(colonnes, (float(v) for v in valeurs))))
    return lignes


def palier(port, rovers, sources, pi4, duree=120):
    """Un palier : montée, puis `duree` secondes de mesure. Rend un dictionnaire de chiffres."""
    travail = tempfile.mkdtemp(prefix="essais-charge-")
    caster = preparer(port, sources, os.path.join(travail, "caster")).lancer()
    nom = "palier-%d%s" % (rovers, "-pi4" if pi4 else "")
    csv = os.path.join(RESULTATS, nom + ".csv")
    try:
        bride = brider(caster.pid()) if pi4 else ""
        avant = etranglements() if pi4 else {}
        rss_vide = commun.rss_ko(caster.pid())
        montee = max(5, rovers // 250)
        bilan = lancer_chargeur(caster, sources, rovers, montee + 10 + duree, montee, csv)
        mesures = [l for l in lire_csv(csv) if l["t_s"] > montee + 10]
        vivant = caster.vivant()
        apres = etranglements() if pi4 else {}
        res = {
            "nom": nom, "rovers": rovers, "sources": sources, "pi4": pi4, "bride": bride, "duree_s": duree,
            "caster_vivant": vivant, "fils_caster": fils(caster.pid()),
            "rovers_servis_min": min(l["servis"] for l in mesures), "rovers_ouverts_min": min(l["rovers"] for l in mesures), "sources_min": min(l["sources"] for l in mesures),
            # Centiles sur le régime établi : le pire des relevés de 5 s (prudent), et leur médiane.
            "p50_ms": sorted(l["p50_ms"] for l in mesures)[len(mesures) // 2],
            "p95_ms": sorted(l["p95_ms"] for l in mesures)[len(mesures) // 2],
            "p99_ms": sorted(l["p99_ms"] for l in mesures)[len(mesures) // 2],
            "p99_pire_ms": max(l["p99_ms"] for l in mesures), "max_ms": max(l["max_ms"] for l in mesures),
            "perdues": sum(l["perdues"] for l in mesures), "coupures": sum(l["coupures"] for l in mesures),
            "refus": sum(l["refus"] for l in mesures), "crc_faux": sum(l["crc_faux"] for l in mesures),
            "trames_horodatees": sum(l["trames"] for l in mesures),
            "trames_horodatees_total": bilan["horodatages"],  # montée comprise, comme les pertes du tableau
            "refus_montee": bilan["refus"] - sum(l["refus"] for l in mesures),
            "coupures_montee": bilan["coupures"] - sum(l["coupures"] for l in mesures),
            "perdues_montee": bilan["perdues"] - sum(l["perdues"] for l in mesures),
            "crc_faux_montee": bilan["crc_faux"] - sum(l["crc_faux"] for l in mesures),
            # Montée comprise : lots qu'une source n'a pas pu envoyer, numéros d'ordre en désordre.
            "lots_sautes": bilan["lots_sautes"], "lots_retardes": bilan["source_bloquee"],
            "desordre": bilan["desordre"],
            "cpu_caster_pc": sum(l["cpu_caster_pc"] for l in mesures) / len(mesures),
            "cpu_caster_max_pc": max(l["cpu_caster_pc"] for l in mesures),
            "cpu_chargeur_pc": sum(l["cpu_chargeur_pc"] for l in mesures) / len(mesures),
            "rss_vide_ko": rss_vide, "rss_max_ko": max(l["rss_caster_ko"] for l in mesures),
            "rss_fin_ko": mesures[-1]["rss_caster_ko"],
        }
        if pi4:
            res["etranglements"] = int(apres.get("nr_throttled", 0)) - int(avant.get("nr_throttled", 0))
            res["periodes"] = int(apres.get("nr_periods", 0)) - int(avant.get("nr_periods", 0))
        res["code_arret"] = caster.arreter()
        journal = caster.lire("caster.log")
        res["journal_lignes"] = journal.count("\n")
        return res
    finally:
        caster.arreter()
        shutil.rmtree(travail, ignore_errors=True)


def commande_paliers(a):
    os.makedirs(RESULTATS, exist_ok=True)
    commun.lever_limite_fichiers()
    sortie = os.path.join(RESULTATS, "paliers%s.json" % ("-pi4" if a.pi4 else ""))
    resultats = []
    for rovers, sources in PALIERS:
        if a.seulement and rovers != a.seulement:
            continue
        res = palier(a.port, rovers, sources, a.pi4, a.duree)
        resultats.append(res)
        print(json.dumps(res, ensure_ascii=False))
        sys.stdout.flush()
        with open(sortie, "w") as f:
            json.dump({"date": time.strftime("%d/%m/%Y"), "commit": commit(), "machine": machine(),
                       "paliers": resultats}, f, indent=1, ensure_ascii=False)
        time.sleep(3)
    # Un palier est mauvais si un rover n'est pas servi, ou si une trame est perdue, abîmée, coupée, en
    # désordre ou jamais envoyée, pendant la mesure comme pendant la montée (le moment le plus chargé).
    # (Le journal du caster ne porte pas de niveau d'erreur : il n'entre pas dans ce verdict.)
    mauvais = [r["nom"] for r in resultats
               if not r["caster_vivant"] or r["rovers_servis_min"] < r["rovers"] or r["perdues"] or r["coupures"]
               or r["refus"] or r["crc_faux"] or r["code_arret"] != 0 or r["refus_montee"] or r["coupures_montee"]
               or r["perdues_montee"] or r["crc_faux_montee"] or r["lots_sautes"] or r["desordre"]]
    if mauvais:
        print("PALIERS MAUVAIS : " + ", ".join(mauvais))
    return 1 if mauvais else 0


def commande_endurance(a):
    """Lance le caster et le chargeur détachés (ils survivent à ce script), écrit leurs PID, et rend la main."""
    os.makedirs(RESULTATS, exist_ok=True)
    commun.lever_limite_fichiers()
    travail = tempfile.mkdtemp(prefix="essais-endurance-")
    caster = preparer(a.port, a.sources, os.path.join(travail, "caster")).lancer()
    nom = "endurance%s" % ("-pi4" if a.pi4 else "")
    bride = brider(caster.pid()) if a.pi4 else ""
    csv = os.path.join(RESULTATS, nom + ".csv")
    journal = open(os.path.join(travail, "chargeur.txt"), "ab")
    duree = int(a.heures * 3600)
    proc = lancer_chargeur(caster, a.sources, a.rovers, duree, 20, csv, session=a.session, rapport=60,
                           attendre=False, journal=journal)
    etat = {"nom": nom, "debut": time.time(), "debut_texte": time.strftime("%d/%m/%Y %H:%M:%S"),
            "duree_s": duree, "rovers": a.rovers, "sources": a.sources, "session_s": a.session, "pi4": a.pi4,
            "bride": bride, "pid_caster": caster.pid(), "pid_chargeur": proc.pid, "travail": travail,
            "csv": csv, "commit": commit(), "machine": machine(), "rss_vide_ko": commun.rss_ko(caster.pid()),
            # Identité des deux processus, pour les reconnaître plus tard même si leur numéro est repris.
            "programme_caster": os.path.basename(commun.BINAIRE), "lance_caster": lancement(caster.pid()),
            "lance_chargeur": lancement(proc.pid)}
    with open(os.path.join(RESULTATS, nom + ".etat.json"), "w") as f:
        json.dump(etat, f, indent=1, ensure_ascii=False)
    print(json.dumps(etat, ensure_ascii=False))
    return 0


def fr(x, d=0):
    """Nombre à la française : virgule décimale, espace fine entre les milliers."""
    if d > 0:
        t = ("%." + str(d) + "f") % x
    else:
        t = "%d" % round(x)
    entier, _, dec = t.partition(".")
    signe = "-" if entier.startswith("-") else ""
    entier = entier.lstrip("-")
    groupes = []
    while len(entier) > 3:
        groupes.insert(0, entier[-3:])
        entier = entier[:-3]
    groupes.insert(0, entier)
    return signe + "\u202f".join(groupes) + ("," + dec if dec else "")


def non_mesure(p, cle):
    """Valeur d'un relevé, ou un tiret s'il date d'avant que le générateur la mesure."""
    return "%d" % p[cle] if cle in p else "—"


def tableau_paliers(t, donnees):
    t.append("| Rovers | Sources | Rovers servis | Délai 50 % | 95 % | 99 % | Pire 99 % sur 5 s | Pire délai | "
             "Trames perdues | CRC faux | Lots non envoyés | Coupures | Refus | Processeur du caster | "
             "Mémoire du caster |")
    t.append("|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|")
    for p in donnees["paliers"]:
        t.append("| %s | %d | %s | %s ms | %s ms | %s ms | %s ms | %s ms | %d sur %s | %d | %s | %d | %d | %s %% d'un cœur | "
                 "%s Mo |" % (
                     fr(p["rovers"]), p["sources"], fr(p["rovers_servis_min"]), fr(p["p50_ms"], 2), fr(p["p95_ms"], 2),
                     fr(p["p99_ms"], 2), fr(p["p99_pire_ms"], 2), fr(p["max_ms"], 1),
                     p["perdues"] + p.get("perdues_montee", 0), fr(p.get("trames_horodatees_total", p["trames_horodatees"])),
                     p["crc_faux"] + p.get("crc_faux_montee", 0), non_mesure(p, "lots_sautes"),
                     p["coupures"] + p["coupures_montee"], p["refus"] + p["refus_montee"], fr(p["cpu_caster_pc"], 1),
                     fr(p["rss_max_ko"] / 1024.0, 1)))
    t.append("")
    t.append("Trames perdues, CRC faux, coupures et refus : montée comprise. Délais : médiane des centiles de chaque "
             "relevé de 5 s du régime établi (le « 99 % » n'est donc pas le 99 % exact de toute la mesure) ; la colonne "
             "« Pire 99 % sur 5 s » donne le plus mauvais de ces relevés. « — » : non mesuré par ce relevé, plus "
             "ancien que la mesure.\n")


def pente_ko_par_heure(lignes):
    """Droite des moindres carrés de la mémoire (ko) en fonction du temps (h)."""
    n = len(lignes)
    if n < 3:
        return 0.0
    xs = [l["t_s"] / 3600.0 for l in lignes]
    ys = [l["rss_caster_ko"] for l in lignes]
    mx, my = sum(xs) / n, sum(ys) / n
    den = sum((x - mx) ** 2 for x in xs)
    return sum((x - mx) * (y - my) for x, y in zip(xs, ys)) / den if den else 0.0


def demarrage_machine():
    """Heure (secondes depuis 1970) du dernier démarrage de la machine, lue dans /proc/stat."""
    with open("/proc/stat") as f:
        for ligne in f:
            if ligne.startswith("btime "):
                return float(ligne.split()[1])
    return 0.0


def lancement(pid):
    """Champ 22 de /proc/<pid>/stat (le 20e après le nom) : heure de lancement du processus, en tops
    d'horloge depuis le démarrage de la machine ; None si le processus n'existe pas."""
    try:
        with open("/proc/%d/stat" % pid) as f:
            return int(f.read().rsplit(")", 1)[1].split()[19])
    except (OSError, IndexError, ValueError):
        return None


def processus_de_l_essai(etat, quoi):
    """Vrai si le processus `quoi` ("caster" ou "chargeur") de l'essai existe encore. Un numéro de
    processus seul ne suffit pas : il peut avoir été repris par un autre programme, ou par un autre
    caster lancé plus tard, après un redémarrage ou dans le même."""
    pid = etat["pid_" + quoi]
    lance = lancement(pid)
    if lance is None:
        return False
    if "lance_" + quoi in etat:  # identité gardée au lancement : comparaison exacte
        return lance == etat["lance_" + quoi]
    # Ancien état, sans identité : nom du programme, et lancement juste avant le départ.
    try:
        with open("/proc/%d/cmdline" % pid, "rb") as f:
            commande = f.read().split(b"\0")[0]
    except OSError:
        return False
    a_la_seconde = demarrage_machine() + lance / os.sysconf("SC_CLK_TCK")
    programme = etat.get("programme_" + quoi, quoi)
    return (os.path.basename(commande) == programme.encode()
            and etat["debut"] - 600 <= a_la_seconde <= etat["debut"] + 2)


def essai_en_cours(etat):
    """Vrai si le caster et le générateur de l'essai tournent encore."""
    return processus_de_l_essai(etat, "caster") and processus_de_l_essai(etat, "chargeur")


def cause_arret(etat, dernier_releve):
    """Pourquoi un essai s'est arrêté avant la fin, autant qu'on puisse le dire après coup.
    `dernier_releve` : heure (secondes depuis 1970) du dernier relevé écrit."""
    demarrage = demarrage_machine()
    if demarrage > etat["debut"]:
        if demarrage - dernier_releve < 180:
            return "la machine d'essai a redémarré pendant l'essai (voir le § 1)"
        return ("cause inconnue : la machine a redémarré depuis, mais plus de 3 min après le dernier relevé ; "
                "voir le journal dans `%s`" % etat["travail"])
    if not processus_de_l_essai(etat, "caster"):
        return "le caster s'est arrêté (journal dans le dossier de travail `%s`)" % etat["travail"]
    return "le générateur de charge s'est arrêté (son journal : `chargeur.txt` dans `%s`)" % etat["travail"]


def cause_arret_retenue(etat, etat_chemin, lignes):
    """Cause de l'arrêt, écrite dans l'état de l'essai la première fois qu'elle est sûre : un rapport
    refait après un autre redémarrage ne doit pas l'oublier."""
    if "arret" in etat:
        return etat["arret"]
    cause = cause_arret(etat, etat["debut"] + lignes[-1]["t_s"])
    if not cause.startswith("cause inconnue"):
        etat["arret"] = cause
        with open(etat_chemin, "w") as f:
            json.dump(etat, f, indent=1, ensure_ascii=False)
    return cause


def memoire_heure(g):
    """Mémoire du caster au dernier relevé de l'heure où il vivait (« — » s'il n'a vécu à aucun)."""
    vivants = [x for x in g if x.get("caster_vivant", 1)]
    return fr(vivants[-1]["rss_caster_ko"] / 1024.0, 2) + " Mo" if vivants else "—"


def tableau_endurance(t, nom):
    etat_chemin = os.path.join(RESULTATS, nom + ".etat.json")
    if not os.path.exists(etat_chemin):
        t.append("Pas encore lancée.\n")
        return None
    with open(etat_chemin) as f:
        etat = json.load(f)
    chemin_csv = os.path.join(RESULTATS, os.path.basename(etat["csv"]))
    lignes = lire_csv(chemin_csv) if os.path.exists(chemin_csv) else []
    if not lignes:
        t.append("Lancée le %s, pas encore de relevé.\n" % etat["debut_texte"])
        return None
    fini = lignes[-1]["t_s"] >= etat["duree_s"] - 90
    heures = lignes[-1]["t_s"] / 3600.0
    t.append("Départ : %s (UTC). %s rovers, %d sources, session moyenne de %d s (un rover part, un autre arrive, "
             "sans arrêt). %s Relevé toutes les minutes ; une ligne par heure ci-dessous.\n" % (
                 etat["debut_texte"], fr(etat["rovers"]), etat["sources"], etat["session_s"],
                 ("Caster bridé (%s) : simulation." % etat["bride"]) if etat["pi4"] else "Caster non bridé."))
    en_cours = essai_en_cours(etat)
    if not fini and en_cours:
        t.append("**Essai en cours : %s h faites sur %d.** Chiffres provisoires.\n" % (fr(heures, 1),
                                                                                       etat["duree_s"] // 3600))
    elif not fini:
        t.append("**Essai arrêté au bout de %s h sur les %d prévues** : %s. Les chiffres ci-dessous couvrent toute "
                 "la durée faite.\n" % (fr(heures, 1), etat["duree_s"] // 3600, cause_arret_retenue(etat, etat_chemin, lignes)))
    t.append("| Heure | Rovers ouverts | Connexions depuis le départ | Mémoire du caster | Processeur | Délai 50 % | "
             "95 % | 99 % | Pire 99 % sur 1 min | Trames perdues | Coupures | Refus | CRC faux |")
    t.append("|---|---|---|---|---|---|---|---|---|---|---|---|---|")
    cumul = 0
    par_heure = {}
    for l in lignes:
        cumul += l["connexions"]
        l["cumul"] = cumul
        par_heure.setdefault(int((l["t_s"] - 1) // 3600), []).append(l)
    for h in sorted(par_heure):
        g = par_heure[h]
        med = lambda cle: sorted(x[cle] for x in g)[len(g) // 2]  # noqa: E731
        t.append("| %d | %s | %s | %s | %s %% | %s ms | %s ms | %s ms | %s ms | %d | %d | %d | %d |" % (
            h + 1, fr(g[-1]["rovers"]), fr(g[-1]["cumul"]), memoire_heure(g),
            fr(sum(x["cpu_caster_pc"] for x in g) / len(g), 1), fr(med("p50_ms"), 2), fr(med("p95_ms"), 2),
            fr(med("p99_ms"), 2), fr(max(x["p99_ms"] for x in g), 2), sum(x["perdues"] for x in g),
            sum(x["coupures"] for x in g), sum(x["refus"] for x in g), sum(x["crc_faux"] for x in g)))
    t.append("")
    # Mémoire : seulement les relevés où le caster vivait (les anciens relevés n'ont pas la colonne).
    vivants = [l for l in lignes if l.get("caster_vivant", 1)] or lignes
    apres = [l for l in vivants if l["t_s"] > 3600]
    resume = {
        "fini": fini, "heures": heures, "connexions": cumul, "rss_debut_ko": vivants[0]["rss_caster_ko"],
        "rss_1h_ko": [l for l in vivants if l["t_s"] <= 3600 or l is vivants[0]][-1]["rss_caster_ko"],
        "rss_fin_ko": vivants[-1]["rss_caster_ko"],
        "rss_max_ko": max(l["rss_caster_ko"] for l in vivants),
        "pente_ko_h": pente_ko_par_heure(apres), "perdues": sum(l["perdues"] for l in lignes),
        "coupures": sum(l["coupures"] for l in lignes), "refus": sum(l["refus"] for l in lignes),
        "crc_faux": sum(l["crc_faux"] for l in lignes), "p99_pire_ms": max(l["p99_ms"] for l in lignes),
        "caster_vivant": en_cours,
    }
    if "lots_sautes" in lignes[0]:
        resume["lots_sautes"] = sum(l["lots_sautes"] for l in lignes)
        resume["desordre"] = sum(l["desordre"] for l in lignes)
        en_plus = " ; %d lot non envoyé, %d numéro en désordre" % (resume["lots_sautes"], resume["desordre"])
    else:
        en_plus = " (lots non envoyés et désordre : non mesurés par ce relevé, plus ancien que la mesure)"
    t.append("Bilan : %s h, %s connexions de rovers ; mémoire %s Mo à la première minute, %s Mo après 1 h, %s Mo à "
             "la fin, maximum %s Mo ; pente après la première heure : %s ko par heure ; %d trame perdue, %d coupure, "
             "%d refus, %d CRC faux%s.\n"
             % (fr(heures, 1), fr(cumul), fr(resume["rss_debut_ko"] / 1024.0, 2), fr(resume["rss_1h_ko"] / 1024.0, 2),
                fr(resume["rss_fin_ko"] / 1024.0, 2), fr(resume["rss_max_ko"] / 1024.0, 2), fr(resume["pente_ko_h"], 1),
                resume["perdues"], resume["coupures"], resume["refus"], resume["crc_faux"], en_plus))
    return resume


def commande_rapport(a):
    t = []
    with open(os.path.join(commun.ICI, "charge.entete.md")) as f:
        t.append(f.read().rstrip() + "\n")
    t.append("## 2. Paliers, caster non bridé\n")
    chemin = os.path.join(RESULTATS, "paliers.json")
    if os.path.exists(chemin):
        with open(chemin) as f:
            normal = json.load(f)
        t.append("Relevé du %s, commit `%s`, machine : %s. Chaque palier : montée, 10 s d'attente, puis %d s de "
                 "mesure.\n" % (normal["date"], normal["commit"], normal["machine"], normal["paliers"][0]["duree_s"]))
        tableau_paliers(t, normal)
    else:
        t.append("Pas encore de relevé (`make -C essais/exterieurs charge`).\n")
    chemin = os.path.join(RESULTATS, "paliers-pi4.json")
    t.append("## 3. Paliers, caster bridé comme un Raspberry Pi 4 (simulation)\n")
    if os.path.exists(chemin):
        with open(chemin) as f:
            pi = json.load(f)
        t.append("Bridage : %s. Relevé du %s.\n" % (pi["paliers"][0]["bride"], pi["date"]))
        tableau_paliers(t, pi)
        t.append("Le bridage a retenu le caster pendant " + " ; ".join(
            "%d période(s) de 10 ms sur %s à %s rovers" % (p["etranglements"], fr(p["periodes"]), fr(p["rovers"]))
            for p in pi["paliers"]) + ".\n")
    else:
        t.append("Pas encore de relevé (`make -C essais/exterieurs charge-pi4`).\n")
    t.append("## 4. Endurance à 1 000 rovers (24 h prévues), caster non bridé\n")
    tableau_endurance(t, "endurance")
    t.append("## 5. Endurance à 1 000 rovers (24 h prévues), caster bridé (simulation)\n")
    tableau_endurance(t, "endurance-pi4")
    with open(os.path.join(commun.ICI, "charge.md"), "w") as f:
        f.write("\n".join(t))
    return 0


def commit():
    r = subprocess.run(["git", "-C", commun.RACINE, "log", "-1", "--format=%h", "--", "src", "Makefile", "proto"], capture_output=True, text=True)
    return os.environ.get("CASTER_COMMIT") or r.stdout.strip()


def machine():
    modele = "?"
    with open("/proc/cpuinfo") as f:
        for ligne in f:
            if ligne.startswith("model name"):
                modele = ligne.split(":", 1)[1].strip()
                break
    with open("/proc/meminfo") as f:
        memoire = int(f.readline().split()[1]) // 1024
    return "%s, %d cœurs, %d Mio" % (modele, os.cpu_count(), memoire)


def main():
    ap = argparse.ArgumentParser()
    sous = ap.add_subparsers(dest="commande", required=True)
    p = sous.add_parser("paliers")
    p.add_argument("--port", type=int, default=25300)
    p.add_argument("--pi4", action="store_true")
    p.add_argument("--duree", type=int, default=120)
    p.add_argument("--seulement", type=int)
    e = sous.add_parser("endurance")
    e.add_argument("--port", type=int, default=25320)
    e.add_argument("--heures", type=float, default=24.0)
    e.add_argument("--rovers", type=int, default=1000)
    e.add_argument("--sources", type=int, default=100)
    e.add_argument("--session", type=int, default=120, help="durée moyenne d'une session de rover, en secondes")
    e.add_argument("--pi4", action="store_true")
    sous.add_parser("rapport")
    a = ap.parse_args()
    if a.commande == "rapport":
        return commande_rapport(a)
    if not os.access(CHARGEUR, os.X_OK):
        raise SystemExit("chargeur absent : make -C essais/exterieurs chargeur")
    return commande_paliers(a) if a.commande == "paliers" else commande_endurance(a)


if __name__ == "__main__":
    sys.exit(main())
