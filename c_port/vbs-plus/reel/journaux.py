#!/usr/bin/env python3
"""Dépouille les journaux des passages du rejeu sur données réelles (fichiers .journal de reel/campagne.sh).

  python3 reel/journaux.py DOSSIER [MOTIF…]

Compte, sur les passages dont le nom contient un des motifs (« * » permis) : les bases écartées par la veille (par cause), les
signaux mis en quarantaine (par cause), les sauts de cycle réparés et laissés marqués, les ruptures voulues, les
époques-rover servies par chaque régime de secours du VBS+, et les époques en mode dégradé pour courbure.
"""
import collections, fnmatch, glob, os, re, sys

def depouiller(dossier, motifs):
    fs = sorted(glob.glob(os.path.join(dossier, "*.journal")))
    fs = [f for f in fs if not motifs or any(fnmatch.fnmatch(os.path.basename(f), '*' + m + '*') for m in motifs)]
    ecartees, quarantaines = collections.Counter(), collections.Counter()
    c = collections.Counter()
    heures = 0.0
    par_passage = []
    for f in fs:
        n_ecart = 0
        for l in open(f, encoding="utf-8", errors="replace"):
            m = re.search(r"veille, base \d+ : base écartée \(([^;)]*)", l)
            if m:
                ecartees[m.group(1).strip()] += 1
                n_ecart += 1
                continue
            m = re.search(r"veille, base \d+, \S+ bande \d+ : (quarantaine|saut réparé|saut marqué|libéré) \(([^,)]*)", l)
            if m:
                if m.group(1) == "quarantaine":
                    quarantaines[m.group(2)] += 1
                c[m.group(1)] += 1
                continue
            if "veille, base" in l and "revenue" in l:
                c["base revenue"] += 1
            m = re.search(r"continuité \(niveau commun\) : (\d+) ruptures voulues", l)
            if m:
                c["ruptures voulues"] += int(m.group(1))
                for cle, motif in (("plan des bases restantes", r"(\d+) époques-rover servies par le plan"), ("proximité", r"(\d+) époques-rover servies en proximité"),
                                   ("bord (plan en extrapolation)", r"(\d+) au bord"), ("sans phase (base seule trop loin)", r"(\d+) sans phase")):
                    m2 = re.search(motif, l)
                    if m2:
                        c["époques-rover : " + cle] += int(m2.group(1))
            m = re.search(r"époques en mode dégradé \(courbure\) : (\d+)", l)
            if m:
                c["époques-rover en mode dégradé (courbure)"] += int(m.group(1))
            m = re.search(r"sortie RTCM : (\d+) époques émises", l)
            if m:
                c["époques-rover émises"] += int(m.group(1))
            m = re.search(r"niveau de protection \(.*?\) : (\d+) époques, (\d+) fixées ; rayon utilisable \(sans alerte\) à (\d+) époques ; erreur vraie au-delà du rayon à (\d+) époques, dont (\d+) sans alerte ; erreur au-delà de la limite sans alerte à (\d+) époques en (\d+) fois, la plus longue de (\d+) s", l)
            if m:
                for cle, v in zip(("époques", "fixées", "rayon utilisable", "erreur au-delà du rayon", "erreur au-delà du rayon, sans alerte", "époques trompeuses", "épisodes trompeurs"), m.groups()):
                    c["protection : " + cle] += int(v)
                c["protection : plus long épisode trompeur (s)"] = max(c["protection : plus long épisode trompeur (s)"], int(m.group(8)))
            m = re.search(r"sauts de cycle des bases : (\d+) réparés, (\d+) laissés marqués", l)
            if m:
                c["sauts réparés (bilan)"] += int(m.group(1))
                c["sauts laissés marqués (bilan)"] += int(m.group(2))
        par_passage.append((os.path.basename(f)[:-8], n_ecart))
    print("%d passages" % len(fs))
    print("bases écartées par la veille : %d (%s)" % (sum(ecartees.values()), ", ".join("%s %d" % kv for kv in ecartees.most_common()) or "aucune"))
    sans = sum(1 for _, n in par_passage if n == 0)
    print("  passages sans aucune base écartée : %d sur %d" % (sans, len(par_passage)))
    print("signaux mis en quarantaine : %d (%s)" % (sum(quarantaines.values()), ", ".join("%s %d" % kv for kv in quarantaines.most_common())))
    for k in sorted(c):
        print("%s : %d" % (k, c[k]))

if __name__ == "__main__":
    if len(sys.argv) < 2:
        print(__doc__)
        sys.exit(2)
    depouiller(sys.argv[1], sys.argv[2:])
