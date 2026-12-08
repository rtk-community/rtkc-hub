#!/usr/bin/env python3
"""Fausses fixations par épisodes, intervalles de confiance par jour et puissance du banc.

  python3 reel/episodes.py ROVER1 [--rover2 ROVER2] --passages LISTE [--motif M]… [--graine G] [--tirages N]
                           [--liste] [--puissance] [--voies base,vrs,vbs+] [--sans-rover NOM]…

ROVER1 : dossier d'une campagne (reel/campagne.sh) : un tableau « AAAA-MM-JJ-hHH-ÉTIQUETTE.txt » par passage et,
à côté, la liste « .fausses » des époques fixées fausses des deux rovers d'évaluation. ROVER2 : dossier des
tableaux du second rover (mêmes noms). LISTE : le fichier des passages (étiquette, bases, rovers), pour nommer
les rovers.

Un **épisode** est une suite d'époques fixées fausses d'un même rover sur une même voie, sans interruption de
plus de 60 secondes. Les intervalles de confiance sont à 95 %, par **bootstrap sur les jours** : les jours sont
tirés avec remise et tous les passages d'un jour vont ensemble.

Sorties (Markdown) : par rover d'évaluation et par tranche de distance, les époques fixées et les fausses
fixations (époques et épisodes) de chaque voie, puis les écarts « VBS+ moins VRS » et « VBS+ moins base seule »
avec leur intervalle ; --liste : tous les épisodes ; --puissance : ce que le nombre de jours permet d'établir.

--sans-rover NOM retire un rover des comptes (vérité douteuse, par exemple). Les tableaux étant rangés par tranche de
distance, le rover doit être seul dans sa tranche pour ses passages : sinon l'outil refuse.
"""
import fnmatch, glob, math, os, random, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from bilan import lire, TRANCHES, VOIES  # noqa: E402

TROU_S = 60


def passages_de(liste):
    """étiquette -> noms des rovers"""
    r = {}
    for l in open(liste, encoding="utf-8"):
        l = l.split("#")[0].split()
        if len(l) >= 3:
            r[l[0]] = l[2].split(",")
    return r


def decouper(nom):
    """« 2026-11-14-h04-gal-nord » -> (jour, heure, étiquette)"""
    return nom[:10], nom[11:14], nom[15:]


def episodes_du_fichier(chemin):
    """[(évaluateur, rover, tranche, voie, début, fin, époques, plan max, hauteur max)]"""
    suites = {}
    if not os.path.exists(chemin):
        return None
    for i, l in enumerate(open(chemin, encoding="utf-8")):
        if i == 0:
            continue
        c = l.strip().split(",")
        if len(c) < 8:
            continue
        cle = (int(c[0]), int(c[2]), int(c[3]), c[4])
        t = int(c[1])
        plan, haut = math.hypot(float(c[5]), float(c[6])), abs(float(c[7]))
        s = suites.setdefault(cle, [])
        if s and t - s[-1][1] <= TROU_S:
            s[-1][1] = t
            s[-1][2] += 1
            s[-1][3] = max(s[-1][3], plan)
            s[-1][4] = max(s[-1][4], haut)
        else:
            s.append([t, t, 1, plan, haut])
    res = []
    for (ev, rover, tranche, voie), s in suites.items():
        for debut, fin, n, plan, haut in s:
            res.append((ev, rover, tranche, voie, debut, fin, n, plan, haut))
    return res


def tranche_du_rover(dossier1, noms_rovers, nom):
    """{étiquette: (rang du rover, tranche)} pour un rover à retirer ; sa tranche est lue dans les listes « .fausses »."""
    res = {}
    for etiq, rovers in noms_rovers.items():
        if nom not in rovers:
            continue
        rang, tranches, autres = rovers.index(nom), set(), set()
        for f in glob.glob(os.path.join(dossier1, "*-%s.fausses" % etiq)):
            for i, l in enumerate(open(f, encoding="utf-8")):
                c = l.split(",")
                if i == 0 or len(c) < 5:
                    continue
                (tranches if int(c[2]) == rang else autres).add(int(c[3]))
        if len(tranches) != 1 or tranches & autres:
            raise SystemExit("rover %s, passage %s : tranche introuvable ou partagée (%s, autres %s)" % (nom, etiq, sorted(tranches), sorted(autres)))
        res[etiq] = (rang, tranches.pop())
    return res


def charger(dossier1, dossier2, motifs, sans=None):
    """jours -> {'t': {évaluateur: {(voie, tranche): [époques, fixées, fausses]}}, 'e': [épisodes avec passage]}"""
    jours = {}
    sans_liste = 0
    for f in sorted(glob.glob(os.path.join(dossier1, "*.txt"))):
        nom = os.path.basename(f)[:-4]
        jour, heure, etiq = decouper(nom)
        if motifs and not any(fnmatch.fnmatch(nom, m) or m in nom for m in motifs):
            continue
        j = jours.setdefault(jour, {"t": {1: {}, 2: {}}, "e": [], "passages": 0})
        j["passages"] += 1
        for ev, chemin in ((1, f), (2, os.path.join(dossier2, nom + ".txt") if dossier2 else None)):
            if not chemin or not os.path.exists(chemin):
                continue
            for (voie, tr), d in lire(chemin).items():
                if sans and etiq in sans and sans[etiq][1] == tr:
                    continue
                c = j["t"][ev].setdefault((voie, tr), [0, 0, 0])
                c[0] += d["epoques"]
                c[1] += d["fixees"]
                c[2] += d["fausses"]
        ep = episodes_du_fichier(f[:-4] + ".fausses")
        if ep is None:
            sans_liste += 1
        else:
            for e in ep:
                if sans and etiq in sans and sans[etiq][0] == e[1]:
                    continue
                j["e"].append((heure, etiq) + e)
    return jours, sans_liste


def somme(jours, tirage, ev, voie, tranches):
    """(époques, fixées, époques fausses, épisodes) sur les jours tirés"""
    ep = fx = fa = es = 0
    for jour in tirage:
        j = jours[jour]
        for tr in tranches:
            c = j["t"][ev].get((voie, tr))
            if c:
                ep += c[0]
                fx += c[1]
                fa += c[2]
        es += sum(1 for e in j["e"] if e[2] == ev and e[5] == voie and e[4] in tranches)
    return ep, fx, fa, es


def ecarts(jours, tirage, ev, a, b, tranches):
    """(écart de taux d'époques fixées en points, écart d'épisodes par 100 heures-rover) de la voie a moins la voie b"""
    ea, fa, _, sa = somme(jours, tirage, ev, a, tranches)
    eb, fb, _, sb = somme(jours, tirage, ev, b, tranches)
    if ea == 0 or eb == 0:
        return None
    return 100.0 * (fa / ea - fb / eb), 100.0 * 3600.0 * (sa / ea - sb / eb)


def intervalle(jours, ev, a, b, tranches, tirages, alea):
    noms = sorted(jours)
    v = ecarts(jours, noms, ev, a, b, tranches)
    if v is None:
        return None
    tf, te = [], []
    for _ in range(tirages):
        t = [alea.choice(noms) for _ in noms]
        w = ecarts(jours, t, ev, a, b, tranches)
        if w is not None:
            tf.append(w[0])
            te.append(w[1])
    tf.sort()
    te.sort()

    def centiles(x):
        if not x:
            return (float("nan"), float("nan"))
        return x[int(0.025 * (len(x) - 1))], x[int(math.ceil(0.975 * (len(x) - 1)))]

    return v, centiles(tf), centiles(te)


def fr(x, d=1):
    return ("%+.*f" % (d, x)).replace(".", ",")


def groupe(tr, presentes):
    """Tranches d'une ligne : une tranche, « jusqu'à 50 km » (là où le VBS+ sert en phase) ou toutes."""
    if tr == "tout":
        return presentes
    if tr == "50":
        return [t for t in presentes if t <= 6]
    return [tr]


def nom_groupe(tr):
    return "toutes" if tr == "tout" else ("jusqu'à 50" if tr == "50" else TRANCHES[tr])


def tableau(jours, ev, voies, tirages, alea):
    noms = sorted(jours)
    print("| Tranche (km) | Voie | Époques | Fixées | Fausses (époques) | Fausses (épisodes) |")
    print("|---|---|---:|---:|---:|---:|")
    presentes = [tr for tr in range(len(TRANCHES)) if any(somme(jours, noms, ev, v, [tr])[0] for v in voies)]
    for tr in presentes + ["50", "tout"]:
        trs = groupe(tr, presentes)
        for v in voies:
            ep, fx, fa, es = somme(jours, noms, ev, v, trs)
            if ep == 0:
                continue
            print("| %s | %s | %d | %s %% | %d | %d |" % (nom_groupe(tr), v, ep, ("%.1f" % (100.0 * fx / ep)).replace(".", ","), fa, es))
    print()
    for a, b in (("vbs+", "vrs"), ("vbs+", "base")):
        if a not in voies or b not in voies:
            continue
        print("Écart « %s moins %s », intervalle à 95 %% par bootstrap sur %d jours :" % (a, b, len(noms)))
        print()
        print("| Tranche (km) | Époques fixées (points) | Intervalle | Épisodes de fausse fixation par 100 heures-rover | Intervalle | Verdict sur les épisodes |")
        print("|---|---:|---|---:|---|---|")
        for tr in presentes + ["50", "tout"]:
            trs = groupe(tr, presentes)
            r = intervalle(jours, ev, a, b, trs, tirages, alea)
            if r is None:
                continue
            (df, de), (f0, f1), (e0, e1) = r
            verdict = "non établi" if e0 <= 0.0 <= e1 else ("plus d'épisodes : établi" if e0 > 0.0 else "moins d'épisodes : établi")
            if len(noms) < 2:
                verdict = "un seul jour : rien d'établi"
            print("| %s | %s | %s à %s | %s | %s à %s | %s |" % (nom_groupe(tr), fr(df), fr(f0), fr(f1), fr(de, 2), fr(e0, 2), fr(e1, 2), verdict))
        print()


def liste(jours, noms_rovers, ev):
    print("| Jour | Fenêtre | Passage | Rover | Tranche (km) | Voie | Début (s) | Durée (s) | Époques | Erreur max plan / hauteur (cm) | Au même moment, aussi en |")
    print("|---|---|---|---|---|---|---:|---:|---:|---:|---|")
    n = 0
    for jour in sorted(jours):
        for e in sorted(jours[jour]["e"]):
            heure, etiq, evx, rover, tranche, voie, debut, fin, nb, plan, haut = e
            if evx != ev:
                continue
            rv = noms_rovers.get(etiq, [])
            nom = rv[rover] if rover < len(rv) else "rover %d" % rover
            # Les autres voies où le même rover se trompe au même moment (à une minute près) : l'erreur n'est alors pas
            # propre à la voie.
            aussi = sorted(set(o[5] for o in jours[jour]["e"] if o[0] == heure and o[1] == etiq and o[2] == ev and o[3] == rover and o[5] != voie
                               and o[6] <= fin + TROU_S and o[7] >= debut - TROU_S))
            print("| %s | %s | %s | %s | %s | %s | %d | %d | %d | %.1f / %.1f | %s |" % (jour, heure, etiq, nom, TRANCHES[tranche], voie, debut, fin - debut + 1, nb, 100 * plan, 100 * haut,
                                                                              ", ".join(aussi) if aussi else "–"))
            n += 1
    print()
    print("%d épisodes." % n)
    print()


def puissance(jours, ev, a, b):
    """Ce que les jours disponibles permettent d'établir sur l'écart du nombre d'épisodes entre deux voies."""
    noms = sorted(jours)
    tr = list(range(len(TRANCHES)))
    xa = [somme(jours, [j], ev, a, tr)[3] for j in noms]
    xb = [somme(jours, [j], ev, b, tr)[3] for j in noms]
    n = len(noms)
    if n < 2:
        print("Un seul jour : aucune dispersion mesurable.")
        return
    ma, mb = sum(xa) / n, sum(xb) / n

    def var(x):
        m = sum(x) / len(x)
        return sum((v - m) ** 2 for v in x) / (len(x) - 1)

    d = [p - q for p, q in zip(xa, xb)]
    sd = math.sqrt(var(d))
    z = 1.959964 + 0.841621  # 95 % bilatéral, puissance 80 %
    print("- Épisodes par jour : %s %s (moyenne %.1f, variance / moyenne %.1f) ; %s %s (moyenne %.1f, variance / moyenne %.1f)." % (
        a, xa, ma, var(xa) / ma if ma > 0 else float("nan"), b, xb, mb, var(xb) / mb if mb > 0 else float("nan")))
    ref = mb if mb > 0 else ma
    if ref <= 0:
        print("- Aucun épisode sur ces jours : le banc ne peut rien dire d'un écart relatif.")
        return
    cible = 0.2 * ref
    print("- Écart par jour (%s moins %s) : %s ; moyenne %+.1f, écart-type %.1f." % (a, b, d, sum(d) / n, sd))
    if sd > 0:
        print("- Pour établir un écart de 20 %% (%.1f épisode par jour) à 95 %% avec une puissance de 80 %% : **%d jours** (appariés, dispersion observée)." % (cible, math.ceil((z * sd / cible) ** 2)))
        print("- Plus petit écart établi avec ces %d jours : %.1f épisodes par jour, soit %.0f %% du nombre de la voie %s." % (n, z * sd / math.sqrt(n), 100.0 * z * sd / math.sqrt(n) / ref, b))
    phi = max(1.0, (var(xa) / ma if ma > 0 else 1.0), (var(xb) / mb if mb > 0 else 1.0))
    print("- Même calcul sans appariement (comptes indépendants, dispersion %.1f fois celle de Poisson) : %d jours." % (phi, math.ceil(z * z * phi * (ma + mb) / (cible * cible))))


def main():
    a = sys.argv[1:]
    opts = {"--rover2": None, "--passages": None, "--graine": "20261123", "--tirages": "10000", "--voies": "base,vrs,vbs+"}
    motifs, drapeaux, sans_noms = [], set(), []
    reste = []
    i = 0
    while i < len(a):
        if a[i] in opts:
            opts[a[i]] = a[i + 1]
            i += 2
        elif a[i] == "--motif":
            motifs.append(a[i + 1])
            i += 2
        elif a[i] == "--sans-rover":
            sans_noms.append(a[i + 1])
            i += 2
        elif a[i] in ("--liste", "--puissance"):
            drapeaux.add(a[i])
            i += 1
        else:
            reste.append(a[i])
            i += 1
    if len(reste) != 1:
        print(__doc__)
        return 2
    voies = opts["--voies"].split(",")
    noms_rovers = passages_de(opts["--passages"]) if opts["--passages"] else {}
    sans = {}
    for nom in sans_noms:
        sans.update(tranche_du_rover(reste[0], noms_rovers, nom))
    jours, sans_liste = charger(reste[0], opts["--rover2"], motifs, sans)
    if not jours:
        print("aucun passage")
        return 1
    if sans_noms:
        print("Rovers retirés des comptes : %s." % ", ".join(sans_noms))
    alea = random.Random(int(opts["--graine"]))
    print("%d jours (%s), %d passages%s ; graine %s, %s tirages." % (
        len(jours), ", ".join(sorted(jours)), sum(j["passages"] for j in jours.values()),
        " ; %d passages sans liste de fausses fixations" % sans_liste if sans_liste else "", opts["--graine"], opts["--tirages"]))
    print()
    for ev in (1, 2):
        if ev == 2 and not opts["--rover2"]:
            continue
        print("### Rover d'évaluation n° %d" % ev)
        print()
        tableau(jours, ev, voies, int(opts["--tirages"]), alea)
        if "--liste" in drapeaux:
            liste(jours, noms_rovers, ev)
        if "--puissance" in drapeaux:
            for x, y in (("vbs+", "vrs"), ("vbs+", "base")):
                puissance(jours, ev, x, y)
            print()
    return 0


if __name__ == "__main__":
    sys.exit(main())
