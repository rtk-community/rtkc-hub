#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Lecture des ressources du banc sur l'hôte du moteur Docker. Aucun réglage ici."""
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import time

HUB = ("db", "caster", "backoffice", "qc")
SIM = ("sources", "rovers")
ERREURS = (OSError, ValueError, KeyError, IndexError, TypeError, ArithmeticError, AttributeError, subprocess.SubprocessError)


def lire(f):
    return f.read_text(encoding="utf-8").strip()


def entier(x):
    if not re.fullmatch(r"[0-9]+", str(x)):
        raise ValueError("compteur invalide")
    return int(x)


def champs(f):
    return dict(l.split() for l in lire(f).splitlines())


def cpus(s):
    resultat = set()
    for intervalle in s.split(","):
        a, _, b = intervalle.partition("-")
        debut, fin = entier(a), entier(b or a)
        if fin < debut or fin > 1048575 or intervalle.endswith("-"):
            raise ValueError("ensemble CPU invalide")
        resultat.update(range(debut, fin + 1))
    return resultat


def decodage(s):
    return re.sub(r"\\([0-7]{3})", lambda m: chr(int(m[1], 8)), s)


def montages(proc):
    """Les contrôleurs v1 peuvent partager un montage, y compris en mode hybride."""
    resultat = {}
    for ligne in lire(proc / "self/mountinfo").splitlines():
        avant, apres = ligne.split(" - ", 1)
        type_fs, _, options = apres.split()[:3]
        if type_fs not in ("cgroup", "cgroup2"):
            continue
        racine, point = map(decodage, avant.split()[3:5])
        for cle in ([""] if type_fs == "cgroup2" else options.split(",")):
            if cle in ("", "cpu", "cpuacct", "memory", "cpuset", "pids"):
                if cle not in resultat or racine == "/":
                    resultat[cle] = (racine, Path(point))
    return resultat


def chemins(proc, pid):
    table = montages(proc)
    chemins_pid = {}
    for ligne in lire(proc / str(pid) / "cgroup").splitlines():
        _, noms, chemin = ligne.split(":", 2)
        for nom in noms.split(","):
            chemins_pid[nom] = chemin
    resultat = {}
    for nom in ("cpu", "cpuacct", "memory", "cpuset", "pids"):
        cle = nom if nom in chemins_pid else ""
        if cle not in chemins_pid or cle not in table:
            if nom == "pids":
                continue
            raise ValueError("contrôleur " + nom + " indisponible")
        racine, point = table[cle]
        chemin = Path(chemins_pid[cle])
        if racine != "/" or ".." in chemin.parts or not chemin.is_absolute():
            raise ValueError("parent masqué ou chemin ambigu")
        resultat[nom] = (1 if cle else 2, point, point / chemin.relative_to("/"))
    return resultat


def chaine(hierarchie, generateur=False):
    version, racine, feuille = hierarchie
    if feuille == racine and not generateur:
        raise ValueError("groupe de service non identifié")
    while feuille != racine:
        yield version, feuille
        feuille = feuille.parent


def capacite(groupes, autorises, generateur=False):
    """La première entrée est la feuille. Une borne partagée ne garantit pas sa disponibilité."""
    limites = {"cpu": [], "memoire": [], "cpuset": []}
    ensemble = set(autorises)
    for v, d in chaine(groupes["cpu"], generateur):
        if (generateur and v == 2 and not (d / "cpu.max").exists()
                and "cpu" not in lire(d.parent / "cgroup.subtree_control").split()):
            continue
        if v == 2:
            q, p = lire(d / "cpu.max").split()
        else:
            q, p = lire(d / "cpu.cfs_quota_us"), lire(d / "cpu.cfs_period_us")
        periode = entier(p)
        if not periode or q == "0":
            raise ValueError("quota inconnu")
        limites["cpu"].append(None if q == ("max" if v == 2 else "-1") else entier(q) / periode)
    for v, d in chaine(groupes["memory"], generateur):
        if (generateur and v == 2 and not (d / "memory.max").exists()
                and "memory" not in lire(d.parent / "cgroup.subtree_control").split()):
            continue
        if v == 1 and (d / "memory.use_hierarchy").exists() and lire(d / "memory.use_hierarchy") != "1":
            raise ValueError("hiérarchie mémoire inactive")
        x = lire(d / ("memory.max" if v == 2 else "memory.limit_in_bytes"))
        page = os.sysconf("SC_PAGE_SIZE")
        illimite = "max" if v == 2 else str(sys.maxsize // page * page)
        limites["memoire"].append(None if x == illimite else entier(x))
    v, racine, feuille = groupes["cpuset"]
    if feuille == racine:
        ensemble &= cpus(lire(racine / ("cpuset.cpus.effective" if v == 2 else "cpuset.cpus")))
    for v, d in (() if feuille == racine else chaine(groupes["cpuset"])):
        fichier = d / ("cpuset.cpus.effective" if v == 2 else "cpuset.effective_cpus")
        # En v2 un contrôleur non délégué à la feuille reste borné par
        # l'ancêtre actif et par sched_getaffinity.
        if v == 2 and not fichier.exists() and "cpuset" not in lire(d.parent / "cgroup.subtree_control").split():
            continue
        if v == 1 and not fichier.exists():
            fichier = d / "cpuset.cpus"
        ids = cpus(lire(fichier))
        limites["cpuset"].append(sorted(ids))
        ensemble &= ids
    if not ensemble:
        raise ValueError("aucun processeur accessible")
    return {"versions": {k: v[0] for k, v in groupes.items()}, "limites": limites,
            "processeurs": sorted(ensemble),
            "coeurs": min([len(ensemble)] + [q for q in limites["cpu"] if q is not None]),
            "plafond_octets": min((m for m in limites["memoire"] if m is not None), default=None)}


def cpu_ns(groupe):
    version, _, f = groupe
    if version == 1:
        return entier(lire(f / "cpuacct.usage"))
    return entier(champs(f / "cpu.stat")["usage_usec"]) * 1000


def bridage(version, d):
    stats = champs(d / "cpu.stat")
    return {"periodes": entier(stats["nr_throttled"]),
            "duree_ns": (entier(stats["throttled_usec"]) * 1000 if version == 2
                         else entier(stats["throttled_time"]))}


def memoire(groupe):
    v, _, d = groupe
    stats = champs(d / "memory.stat")
    total = entier(lire(d / ("memory.current" if v == 2 else "memory.usage_in_bytes")))
    genre = "anon" if v == 2 else "rss"
    try:
        pic = entier(lire(d / ("memory.peak" if v == 2 else "memory.max_usage_in_bytes")))
    except (OSError, ValueError):
        pic = None  # Facultatif, distinct du maximum de fenêtre échantillonné.
    return {"pic_depuis_creation_octets": pic, "memoire_octets": total, "propre_octets": entier(stats[genre]), "composante": genre}


def processus(proc, pid, hz):
    p = proc / str(pid)
    # Le nom parenthésé peut contenir des espaces et même une parenthèse.
    champs_stat = lire(p / "stat").rsplit(")", 1)[1].split()
    if champs_stat[0] in ("X", "Z"):
        raise ValueError("processus terminé")
    debut = entier(champs_stat[19])
    t = entier(champs_stat[11]) + entier(champs_stat[12])
    return {"identite": [pid, debut], "cpu_ns": t * 10**9 // hz,
            "memoire_octets": entier(champs_stat[21]) * os.sysconf("SC_PAGE_SIZE")}


def machine(proc, ensemble=None):
    occupe = total = 0
    vus = set()
    for ligne in lire(proc / "stat").splitlines():
        nom, *valeurs = ligne.split()
        if not nom.startswith("cpu"):
            continue
        if ensemble is None:
            if nom != "cpu":
                continue
        elif nom == "cpu" or int(nom[3:]) not in ensemble:
            continue
        vus.add(nom)
        u, n, s, repos, io, irq, soft = map(entier, valeurs[:7])
        occupe += u + n + s + irq + soft
        total += u + n + s + irq + soft + repos + io
    if len(vus) != (1 if ensemble is None else len(ensemble)):
        raise ValueError("processeurs manquants")
    return [occupe, total]


def conteneurs(ids):
    fmt = "{{.State.Pid}} {{.RestartCount}} {{.State.OOMKilled}} {{.State.Status}}"
    sorties = subprocess.check_output(["docker", "inspect", "-f", fmt, *ids], text=True, timeout=5)
    lignes = sorties.splitlines()
    if len(lignes) != len(ids):
        raise ValueError("inventaire incomplet")
    return [l.split() for l in lignes]


def facultatif(fn):
    try:
        return fn()
    except ERREURS:
        return None


def memoire_hote(proc):
    champs_kio = {}
    for ligne in lire(proc / "meminfo").splitlines():
        cle, _, reste = ligne.partition(":")
        if cle in ("MemTotal", "MemAvailable", "SwapFree"):
            v, unite = reste.split()
            if unite != "kB":
                raise ValueError("unité mémoire")
            champs_kio[cle] = entier(v) * 1024
    return {k: champs_kio.get(k) for k in ("MemTotal", "MemAvailable", "SwapFree")}


def complement(g, parent=False):
    v, _, d = g["memory"]
    if parent:
        d = d.parent
    def valeur(f):
        x = lire(f)
        return x if x == "max" else entier(x)
    def taches():
        f = g["pids"][2]
        if parent:
            f = f.parent
            if f.name != d.name:
                raise ValueError("groupe de tâches distinct")
        return entier(lire(f / "pids.current"))
    return {"memoire_octets": facultatif(lambda: entier(lire(d / ("memory.current" if v == 2 else "memory.usage_in_bytes")))),
            "memory.high": facultatif(lambda: valeur(d / "memory.high")) if v == 2 else None,
            "evenements": facultatif(lambda: {k: entier(x) for k, x in champs(d / "memory.events").items()}
                                     if v == 2 else {"failcnt": entier(lire(d / "memory.failcnt"))}),
            "taches": facultatif(taches)}


def echantillon(ids, pids, parent, proc=Path("/proc")):
    debut = time.monotonic_ns()
    etat = {"utc_ns": time.time_ns(), "services": {}, "indisponibles": []}
    erreurs = etat["indisponibles"]

    def obtenir(nom, fn):
        try:
            return fn()
        except ERREURS as e:
            erreurs.append(nom + " (" + type(e).__name__ + ")")
            return None

    hz = os.sysconf("SC_CLK_TCK")
    ensemble = os.sched_getaffinity(0)
    etat["machine"] = obtenir("CPU hôte", lambda: machine(proc))
    etat["affinite"] = sorted(ensemble)
    etat["allocation"] = obtenir("CPU alloué", lambda: machine(proc, ensemble))
    etat["memoire_hote"] = facultatif(lambda: memoire_hote(proc))
    conteneurs_cpu = set()
    noms = HUB + (SIM if pids else ())
    for nom in noms:
        item = etat["services"][nom] = {}
        # Une inspection indépendante conserve la preuve d'un arrêt même si un autre service manque.
        try:
            pid, nb, oom, statut = conteneurs([ids[nom]])[0]
            item.update(redemarrages=entier(nb), arret_memoire=oom, etat=statut)
            if oom not in ("true", "false") or not entier(pid):
                raise ValueError("état inconnu")
            pid = int(pid)
            g = chemins(proc, pid)
            identite = processus(proc, pid, hz)["identite"]
            item["identite"] = identite + [g["cpu"][2].stat().st_ino, g["memory"][2].stat().st_ino]
            item["capacite"] = obtenir(nom + " limites", lambda: capacite(g, os.sched_getaffinity(pid)))
            if item["capacite"]:
                conteneurs_cpu.update(item["capacite"]["processeurs"])
            item["complements"] = complement(g)
            item["mono_ns"] = time.monotonic_ns()
            item["cpu_ns"] = obtenir(nom + " CPU", lambda: cpu_ns(g["cpuacct"]))
            item.update(obtenir(nom + " mémoire", lambda: memoire(g["memory"])) or {})
            if nom in HUB:
                for cle in ("cpu", "memory"):
                    if g[cle][2].parent.name != parent:
                        raise ValueError("mauvais groupe parent")
                if nom == HUB[0]:
                    etat["groupe_commun"] = complement(g, True)
                    etat["bridage"] = obtenir("bridage Hub", lambda: bridage(g["cpu"][0], g["cpu"][2].parent))
            elif g["cpu"][2].parent.name == parent:
                raise ValueError("simulateur dans le groupe du Hub")
        except ERREURS as e:
            erreurs.append(nom + " (" + type(e).__name__ + ")")
    etat["cpus_conteneurs"] = sorted(conteneurs_cpu)
    etat["conteneurs"] = obtenir("CPU conteneurs", lambda: machine(proc, conteneurs_cpu)) if conteneurs_cpu else None
    for i, pid in enumerate(pids):
        nom = "usagers" if i == len(pids) - 1 else "stations-" + str(i)
        def generateur():
            t = time.monotonic_ns()
            item = processus(proc, pid, hz)
            item["mono_ns"] = t
            item["capacite"] = capacite(chemins(proc, pid), os.sched_getaffinity(pid), generateur=True)
            return item
        etat["services"][nom] = obtenir(nom, generateur)
    etat["mono_ns"] = (debut + time.monotonic_ns()) // 2
    return etat


def ecart(x, y):
    d = entier(y) - entier(x)
    if d < 0:
        raise ValueError("compteur réinitialisé")
    return d


def serie(points):
    if len(points) < 2:
        raise ValueError("bornes absentes")
    temps = [p["mono_ns"] for p in points]
    intervalles = [ecart(x, y) for x, y in zip(temps, temps[1:])]
    if not all(intervalles):
        raise ValueError("intervalle nul")
    return intervalles


def reguliere(points, secondes):
    intervalles = serie(points)
    if sum(intervalles) < (secondes - 2) * 10**9 or sum(intervalles) > (secondes + 2) * 10**9:
        raise ValueError("durée totale")
    for i, ns in enumerate(intervalles):
        attendu = min(5, secondes - i * 5)
        if attendu <= 0 or abs(ns - attendu * 10**9) > 10**9:
            raise ValueError("intervalle")
    return True


def moyenne(points, nom):
    lignes = [p["services"][nom] for p in points]
    if not all(lignes):
        raise ValueError("processus absent")
    for cle in ("identite", "capacite"):
        if not lignes[0][cle] or any(x[cle] != lignes[0][cle] for x in lignes):
            raise ValueError("identité ou enveloppe modifiée")
    intervalles = serie(lignes)
    duree = sum(intervalles)
    cpu = [ecart(a["cpu_ns"], b["cpu_ns"]) for a, b in zip(lignes, lignes[1:])]
    ram = [entier(x["memoire_octets"]) for x in lignes]
    capacite_cpu = lignes[0]["capacite"]["coeurs"]
    if capacite_cpu <= 0:
        raise ValueError("enveloppe CPU invalide")
    pct = 100 * sum(cpu) / duree
    fin = lignes[-1]
    pic = fin.get("pic_depuis_creation_octets")
    return {"temps_cpu_ns": sum(cpu), "duree_ns": duree, "coeur_pct": pct,
            "etat": fin.get("etat", "actif"), "redemarrages": fin.get("redemarrages"),
            "arret_memoire": fin.get("arret_memoire"),
            "memoire_max_avec_cache_mo": None if pic is None else entier(pic) >> 20,
            "source_memoire": fin.get("composante", "RSS du processus, pages partagées possibles"), "enveloppe_pct": pct / capacite_cpu,
            "coeur_pct_max_intervalle": max(100 * c / t for c, t in zip(cpu, intervalles)),
            "memoire_moyenne_octets": sum(t * (a + b) for a, b, t in zip(ram, ram[1:], intervalles)) // (2 * duree),
            "memoire_max_echantillon_octets": max(ram), "memoire_fin_octets": ram[-1],
            "memoire_propre_mo": entier(lignes[-1]["propre_octets"]) >> 20 if nom in HUB + SIM else ram[-1] >> 20,
            "capacite": lignes[0]["capacite"]}


def occupation(points, cle):
    couples = [p[cle] for p in points]
    busy = total = 0
    for a, b in zip(couples, couples[1:]):
        x, y = ecart(a[0], b[0]), ecart(a[1], b[1])
        if y == 0 or x > y:
            raise ValueError("occupation invalide")
        busy += x
        total += y
    return round(100 * busy / total, 1)


def synthese(points, n, manques, echecs):
    """Séparer les échecs établis de la qualité des mesures."""
    def mesure(cle, fn):
        try:
            return fn()
        except ERREURS as e:
            manques.append(cle + " (" + type(e).__name__ + ")")
            return None

    services = {}
    tranches = 4 if n >= 5000 else 2 if n >= 1000 else 1
    generateurs = ["stations-" + str(i) for i in range(tranches)] + ["usagers"] if n else []
    attendus = list(HUB) + (list(SIM) if n else []) + generateurs
    for p in points:
        mesure("horodatage UTC", lambda: entier(p["utc_ns"]))
        manques.extend(p.get("indisponibles", []))
        for nom in HUB + (SIM if n else ()):
            info = p.get("services", {}).get(nom) or {}
            if not isinstance(info, dict):
                manques.append(nom + " état invalide")
                continue
            if not all(k in info for k in ("arret_memoire", "redemarrages", "etat", "propre_octets")):
                manques.append(nom + " état ou mémoire")
            if info.get("arret_memoire") not in ("true", "false") or not info.get("etat"):
                manques.append(nom + " état inconnu")
            redemarrages = mesure(nom + " redémarrages", lambda: entier(info["redemarrages"]))
            if (info.get("arret_memoire") == "true" or redemarrages
                    or (info.get("etat") and info["etat"] != "running")):
                (echecs if nom in HUB else manques).append(nom + " arrêté ou redémarré")
    # memory.events est cumulatif. Une valeur héritée ne prouve rien.
    for nom in (*HUB, "groupe_commun"):
        precedent = None
        for p in points:
            def compteur():
                x = p.get(nom) if nom == "groupe_commun" else (p["services"].get(nom) or {}).get("complements")
                v = ((x or {}).get("evenements") or {}).get("oom_kill")
                return entier(v) if v is not None else None
            courant = mesure(nom + " oom_kill", compteur)
            if courant is None:
                continue
            if precedent is not None:
                if courant > precedent:
                    echecs.append(nom + " : hausse de oom_kill")
                if courant < precedent:
                    manques.append(nom + " : compteur oom_kill réinitialisé")
            precedent = courant
    for nom in attendus:
        services[nom] = mesure(nom, lambda: moyenne(points, nom))
    def bride(cle):
        s = [p["bridage"][cle] for p in points]
        return sum(ecart(x, y) for x, y in zip(s, s[1:]))
    if len(points) < 2 or not points[0].get("affinite") or any(p.get("affinite") != points[0].get("affinite") for p in points):
        manques.append("bornes ou affinité")
    if any(p.get("cpus_conteneurs") != points[0].get("cpus_conteneurs") for p in points):
        manques.append("processeurs des conteneurs modifiés")
    return {"services": services,
            "conteneurs_occupee_pct": (mesure("CPU conteneurs", lambda: occupation(points, "conteneurs"))
                                        if points and points[0].get("cpus_conteneurs") else None),
            "machine_occupee_pct": mesure("charge hôte", lambda: occupation(points, "machine")),
            "allocation_occupee_pct": mesure("charge allouée", lambda: occupation(points, "allocation")),
            "generateur_coeur_pct_max": (round(max(services[k]["coeur_pct"] for k in generateurs), 1)
                                         if generateurs and all(services[k] for k in generateurs) else None),
            "hub_coeur_pct": (sum(services[k]["coeur_pct"] for k in HUB) if all(services[k] for k in HUB) else None),
            "hub_etranglements_processeur": mesure("bridage", lambda: bride("periodes")) if len(points) > 1 else None,
            "hub_bridage_ns": mesure("temps bridé", lambda: bride("duree_ns")) if len(points) > 1 else None}


if __name__ == "__main__":
    parent, *arguments = sys.argv[1:]
    ids, pids = {}, []
    for arg in arguments:
        if "=" in arg:
            cle, valeur = arg.split("=", 1)
            ids[cle] = valeur
        else:
            pids.append(int(arg))
    print(json.dumps(echantillon(ids, pids, parent)))
