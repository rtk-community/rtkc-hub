#!/usr/bin/env python3
"""Biais de hauteur de la voie « base seule », par couple rover – base (sujet C de la mission « réel, partie 2 »).

  python3 reel/hauteur-bilan.py DOSSIER_DONNEES DOSSIER_RESULTATS [--seuil-n N]

DOSSIER_RESULTATS : passages joués avec « --erreurs1 F.e1 --erreurs2 F.e2 --erreurs-base-seule --journal » (F.journal).
Pour chaque rover et chaque passage, la base seule est la base la plus proche du rover : elle est retrouvée par les
coordonnées publiées du jour. Sortie (Markdown) :
  - un tableau par couple rover – base : distance, écart d'altitude (rover moins base), antennes, et pour chacun des
    deux rovers d'évaluation la part d'époques fixées, l'erreur moyenne en hauteur des époques fixées et sa dispersion
    d'un passage à l'autre ;
  - la droite « erreur de hauteur en fonction de l'écart d'altitude », pour chaque rover d'évaluation ;
  - la moyenne par couple de modèles d'antenne (mêmes modèles ou non).
"""
import csv, glob, math, os, re, sys


def geodesique(x, y, z):
    a, f = 6378137.0, 1.0 / 298.257223563
    e2 = f * (2 - f)
    lon = math.atan2(y, x)
    p = math.hypot(x, y)
    lat = math.atan2(z, p * (1 - e2))
    h = 0.0
    for _ in range(6):
        n = a / math.sqrt(1 - e2 * math.sin(lat) ** 2)
        h = p / math.cos(lat) - n
        lat = math.atan2(z, p * (1 - e2 * n / (n + h)))
    return lat, lon, h


def coordonnees(dossier, jour):
    """{station: (x, y, z)} du jour (AAAA-MM-JJ), complément compris."""
    a, m, j = (int(v) for v in jour.split("-"))
    jours_mois = [31, 29 if a % 4 == 0 else 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31]
    doy = sum(jours_mois[:m - 1]) + j
    res = {}
    for f in (os.path.join(dossier, "coord", "complement.CRD"), os.path.join(dossier, "coord", "IGS14_%04d-%03d.CRD" % (a, doy))):
        if not os.path.exists(f):
            continue
        for l in open(f, encoding="utf-8", errors="replace"):
            m2 = re.match(r"\s*\d+\s+(\S{4})\s+\S+\s+(-?\d+\.\d+)\s+(-?\d+\.\d+)\s+(-?\d+\.\d+)", l)
            if m2:
                res[m2.group(1)] = tuple(float(m2.group(k)) for k in (2, 3, 4))
    return res


def entete(journal):
    """([bases], [rovers], {station: (récepteur, antenne)}) d'après le journal."""
    bases, rovers, mat = [], [], {}
    for l in open(journal, encoding="utf-8", errors="replace"):
        m = re.match(r"\s+(base|rover)\s+(\S+) : .*?récepteur ([^,]*), antenne ([^,(]*)", l)
        if m:
            (bases if m.group(1) == "base" else rovers).append(m.group(2))
            mat[m.group(2)] = (m.group(3).strip(), " ".join(m.group(4).split()))
    return bases, rovers, mat


def main():
    a = sys.argv[1:]
    seuil_n = 300
    if "--seuil-n" in a:
        i = a.index("--seuil-n")
        seuil_n = int(a[i + 1])
        del a[i:i + 2]
    if len(a) != 2:
        print(__doc__)
        return 2
    donnees, resultats = a
    couples = {}  # (rover, base) -> dict
    for journal in sorted(glob.glob(os.path.join(resultats, "*.journal"))):
        nom = os.path.basename(journal)[:-8]
        jour = nom[:10]
        bases, rovers, mat = entete(journal)
        if not rovers:
            continue
        xyz = coordonnees(donnees, jour)
        for ev in (1, 2):
            f = os.path.join(resultats, nom + ".e%d" % ev)
            if not os.path.exists(f):
                continue
            acc = {}
            for r in csv.DictReader(open(f, encoding="utf-8")):
                if r["voie"] != "base":
                    continue
                c = acc.setdefault(int(r["rover"]), [0, 0, 0.0, 0.0])
                c[0] += 1
                if r["fixe"] == "1":
                    u = float(r["err_u"])
                    if abs(u) < 1.0 and math.hypot(float(r["err_e"]), float(r["err_n"])) < 0.05:  # entiers justes en plan
                        c[1] += 1
                        c[2] += u
                        c[3] += u * u
            for ir, c in acc.items():
                if ir >= len(rovers) or rovers[ir] not in xyz:
                    continue
                rv = rovers[ir]
                # La base seule : la plus proche du rover.
                d, base = min((math.dist(xyz[rv], xyz[b]), b) for b in bases if b in xyz)
                hr, hb = geodesique(*xyz[rv])[2], geodesique(*xyz[base])[2]
                k = couples.setdefault((rv, base), {"d": d / 1000.0, "dh": hr - hb, "ant": (mat.get(rv, ("", ""))[1], mat.get(base, ("", ""))[1]), 1: [], 2: []})
                k[ev].append(c)
    print("| Rover | Base | Distance (km) | Altitude rover − base (m) | Antenne du rover | Antenne de la base | Rover 1 : fixées | hauteur moyenne (cm) | d'un passage à l'autre (cm) | Rover 2 : fixées | hauteur moyenne (cm) | d'un passage à l'autre (cm) |")
    print("|---|---|---:|---:|---|---|---:|---:|---:|---:|---:|---:|")
    points = {1: [], 2: []}
    par_antenne = {1: {}, 2: {}}
    for (rv, base), k in sorted(couples.items(), key=lambda x: x[1]["d"]):
        cols = []
        for ev in (1, 2):
            ep = sum(c[0] for c in k[ev])
            fx = sum(c[1] for c in k[ev])
            if fx < seuil_n:
                cols += ["%.0f %%" % (100.0 * fx / ep) if ep else "–", "–", "–"]
                continue
            moy = sum(c[2] for c in k[ev]) / fx
            par_passage = [c[2] / c[1] for c in k[ev] if c[1] >= 60]
            disp = math.sqrt(sum((x - moy) ** 2 for x in par_passage) / len(par_passage)) if len(par_passage) > 1 else float("nan")
            cols += ["%.0f %%" % (100.0 * fx / ep), "%+.1f" % (100 * moy), "%.1f" % (100 * disp)]
            points[ev].append((k["dh"], moy, fx, k["d"]))
            g = par_antenne[ev].setdefault("mêmes modèles" if k["ant"][0] == k["ant"][1] else "modèles différents", [])
            g.append((moy, k["dh"]))
        print("| %s | %s | %.1f | %+.0f | %s | %s | %s |" % (rv, base, k["d"], k["dh"], k["ant"][0], k["ant"][1], " | ".join(cols)))
    print()
    for ev in (1, 2):
        p = points[ev]
        if len(p) < 3:
            continue
        n = len(p)
        mx, my = sum(x[0] for x in p) / n, sum(x[1] for x in p) / n
        sxx = sum((x[0] - mx) ** 2 for x in p)
        sxy = sum((x[0] - mx) * (x[1] - my) for x in p)
        pente = sxy / sxx if sxx > 0 else float("nan")
        res = [x[1] - (my + pente * (x[0] - mx)) for x in p]
        corr = sxy / math.sqrt(sxx * sum((x[1] - my) ** 2 for x in p)) if sxx > 0 and any(x[1] != my for x in p) else float("nan")
        print("Rover d'évaluation n° %d, %d couples : hauteur = %+.1f cm %+.2f cm par 100 m d'écart d'altitude (corrélation %.2f) ; écart-type des couples %.1f cm, %.1f cm une fois la droite retirée." % (
            ev, n, 100 * (my - pente * mx), 100 * pente * 100, corr, 100 * math.sqrt(sum((x[1] - my) ** 2 for x in p) / n), 100 * math.sqrt(sum(r * r for r in res) / n)))
        for nom, g in sorted(par_antenne[ev].items()):
            # Une fois l'effet de l'altitude retiré.
            r2 = [m - (my + pente * (dh - mx)) for m, dh in g]
            print("  %s : %d couples, hauteur moyenne %+.1f cm (écart-type %.1f cm) ; altitude retirée : %+.1f cm (écart-type %.1f cm)" % (
                nom, len(g), 100 * sum(m for m, _ in g) / len(g), 100 * math.sqrt(sum((m - sum(x for x, _ in g) / len(g)) ** 2 for m, _ in g) / len(g)),
                100 * sum(r2) / len(r2), 100 * math.sqrt(sum((x - sum(r2) / len(r2)) ** 2 for x in r2) / len(r2))))
    return 0


if __name__ == "__main__":
    sys.exit(main())
