#!/usr/bin/env python3
"""Bilan des passages du rejeu sur données réelles (fichiers de compteurs écrits par « vp_banc jouer »).

  python3 reel/bilan.py DOSSIER [MOTIF…]            tableaux par voie et par tranche des passages dont le nom
                                                    contient un des motifs (« * » permis) (tous par défaut), puis les passages
                                                    qui ont des fausses fixations ;
  python3 reel/bilan.py --tableau DOSSIER [MOTIF…]   tableau court du rapport : par tranche, époques fixées et fausses
                                                    fixations de chaque voie ;
  python3 reel/bilan.py --comparer REF NOUV [MOTIF…] passage par passage et voie par voie : fausses fixations et
                                                    époques fixées de NOUV contre REF (la règle : aucune fausse
                                                    fixation de plus, passage par passage).
"""
import fnmatch, glob, os, sys

TRANCHES = ["0–5", "5–10", "10–15", "15–20", "20–30", "30–40", "40–50", "50–75", "75–100", "> 100"]
VOIES = ["base", "vrs", "vbs", "vbs+"]
CHAMPS = ["epoques", "sans_correction", "trous", "solutions", "fixees", "fausses", "hors_sigma", "bascules", "departs", "departs_sans_fix"]


def lire(chemin):
    """{(voie, tranche): {champ: valeur, 'h2': somme, 'v2': somme}}"""
    r = {}
    with open(chemin, encoding="utf-8") as f:
        for l in f:
            p = l.split()
            if len(p) < 15 or p[1] not in VOIES:
                continue
            d = {c: int(p[3 + i]) for i, c in enumerate(CHAMPS)}
            d["h2"], d["v2"] = float(p[13]), float(p[14])
            cle = (p[1], int(p[2]))
            if cle in r:
                for c in d:
                    r[cle][c] += d[c]
            else:
                r[cle] = d
    return r


def ajouter(a, b):
    for cle, d in b.items():
        if cle not in a:
            a[cle] = dict(d)
        else:
            for c in d:
                a[cle][c] += d[c]


def par_voie(r):
    t = {}
    for (voie, _), d in r.items():
        if voie not in t:
            t[voie] = dict(d)
        else:
            for c in d:
                t[voie][c] += d[c]
    return t


def ligne(nom, voie, d):
    ep, fx = d["epoques"], d["fixees"]
    rms = "%.1f / %.1f" % (1000 * (d["h2"] / fx) ** 0.5, 1000 * (d["v2"] / fx) ** 0.5) if fx else "–"
    return "| %s | %s | %d | %.1f %% | %d | %s | %d | %d sur %d | %s | %d |" % (
        nom, voie, ep, 100.0 * fx / ep if ep else 0.0, d["fausses"], ("%.1f" % (1e4 * d["fausses"] / fx)) if fx else "–", d["hors_sigma"],
        d["departs_sans_fix"], d["departs"], rms, d["bascules"])


ENTETE = "| %s | Voie | Époques | Fixées | Fausses | Fausses / 10 000 | Hors 3σ | Départs sans fixation | RMS plan / hauteur (mm) | Bascules |\n|---|---|---:|---:|---:|---:|---:|---:|---:|---:|"


def fichiers(dossier, motifs):
    fs = sorted(glob.glob(os.path.join(dossier, "*.txt")))
    return [f for f in fs if not motifs or any(fnmatch.fnmatch(os.path.basename(f), '*' + m + '*') for m in motifs)]


def bilan(dossier, motifs):
    total = {}
    faux = []
    fs = fichiers(dossier, motifs)
    for f in fs:
        r = lire(f)
        ajouter(total, r)
        v = par_voie(r)
        if any(v[x]["fausses"] for x in v):
            faux.append((os.path.basename(f)[:-4], {x: v[x]["fausses"] for x in VOIES if x in v}))
    print("%d passages\n" % len(fs))
    print(ENTETE % "Toutes distances")
    v = par_voie(total)
    for x in VOIES:
        if x in v:
            print(ligne("total", x, v[x]))
    print("\n" + ENTETE % "Tranche (km)")
    for k, nom in enumerate(TRANCHES):
        for x in VOIES:
            if (x, k) in total and total[(x, k)]["epoques"]:
                print(ligne(nom, x, total[(x, k)]))
    print("\nPassages avec des fausses fixations : %d" % len(faux))
    for nom, d in faux:
        print("  %s : %s" % (nom, ", ".join("%s %d" % (x, n) for x, n in d.items() if n)))


def tableau(dossier, motifs):
    tot = {}
    fs = fichiers(dossier, motifs)
    for f in fs:
        ajouter(tot, lire(f))
    print("%d passages\n" % len(fs))
    print("| Tranche | Époques par voie | Base seule | VRS | VBS | **VBS+** | VBS+ : écart-type plan / hauteur |\n|---|---:|---:|---:|---:|---:|---:|")

    def c(d):
        return "%.1f %% / %d" % (100.0 * d["fixees"] / d["epoques"], d["fausses"]) if d["epoques"] else "–"

    def rms(d):
        return "%.0f / %.0f mm" % (1000 * (d["h2"] / d["fixees"]) ** 0.5, 1000 * (d["v2"] / d["fixees"]) ** 0.5) if d["fixees"] else "–"

    for k, nom in enumerate(TRANCHES):
        if ("base", k) not in tot or not tot[("base", k)]["epoques"]:
            continue
        print("| %s km | %d | %s | %s | %s | **%s** | %s |" % (nom, tot[("base", k)]["epoques"], c(tot[("base", k)]), c(tot[("vrs", k)]), c(tot[("vbs", k)]),
                                                              c(tot[("vbs+", k)]), rms(tot[("vbs+", k)])))
    v = par_voie(tot)
    if v:
        print("| **toutes** | %d | %s | %s | %s | **%s** | %s |" % (v["base"]["epoques"], c(v["base"]), c(v["vrs"]), c(v["vbs"]), c(v["vbs+"]), rms(v["vbs+"])))


def comparer(ref, nouv, motifs):
    plus, moins = {x: [] for x in VOIES}, {x: [] for x in VOIES}
    ta, tb = {}, {}
    n = 0
    for f in fichiers(nouv, motifs):
        g = os.path.join(ref, os.path.basename(f))
        if not os.path.exists(g):
            continue
        n += 1
        a, b = par_voie(lire(g)), par_voie(lire(f))
        for x in VOIES:
            if x not in a or x not in b:
                continue
            for t, s in ((ta, a), (tb, b)):
                t.setdefault(x, {"fixees": 0, "fausses": 0, "epoques": 0})
                for c in t[x]:
                    t[x][c] += s[x][c]
            d = b[x]["fausses"] - a[x]["fausses"]
            if d > 0:
                plus[x].append((os.path.basename(f)[:-4], a[x]["fausses"], b[x]["fausses"]))
            elif d < 0:
                moins[x].append((os.path.basename(f)[:-4], a[x]["fausses"], b[x]["fausses"]))
    print("%d passages communs" % n)
    for x in VOIES:
        if x not in ta:
            continue
        ep = ta[x]["epoques"] or 1
        print("%-5s époques fixées %.2f %% -> %.2f %% ; fausses fixations %d -> %d ; passages avec plus : %d, avec moins : %d" % (
            x, 100.0 * ta[x]["fixees"] / ep, 100.0 * tb[x]["fixees"] / ep, ta[x]["fausses"], tb[x]["fausses"], len(plus[x]), len(moins[x])))
        for p in plus[x]:
            print("      plus  : %s %d -> %d" % p)
        for p in moins[x]:
            print("      moins : %s %d -> %d" % p)


if __name__ == "__main__":
    a = sys.argv[1:]
    if len(a) >= 2 and a[0] == "--tableau":
        tableau(a[1], a[2:])
    elif len(a) >= 3 and a[0] == "--comparer":
        comparer(a[1], a[2], a[3:])
    elif len(a) >= 1 and not a[0].startswith("-"):
        bilan(a[0], a[1:])
    else:
        print(__doc__)
        sys.exit(2)
