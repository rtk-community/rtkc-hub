#!/usr/bin/env python3
"""Résumé d'une ligne de base nulle : écart à zéro des deux moteurs, par paire et par système.

  base_nulle_resume.py DOSSIER_PAIRE REF_X,REF_Y,REF_Z    → resume.json dans DOSSIER_PAIRE
  base_nulle_resume.py --tableau DOSSIER_ESSAI            → tableau Markdown de toutes les paires

Pour chaque moteur (gnss.csv de `gnss-ppp ppk`, mrtk.pos de MRTKLIB) : taux de fixation, première
fixation, fausses fixations (> 5 cm H ou 10 cm V de zéro, époques fixées), écart moyen et maximal à
zéro en E/N/U (mm) sur les époques fixées. La référence est la position de la base : sur une ligne
de base nulle, le rover doit la retrouver exactement.

Bibliothèque standard seulement.
"""
import json
import math
import os
import sys

from compare import ecef_to_llh, enu, read_gnss, read_mrtk


def resume(rows, ref):
    if not rows:
        return None
    lat, lon, _ = ecef_to_llh(*ref)
    t0 = rows[0][0]
    fixes = [(t, enu((x - ref[0], y - ref[1], z - ref[2]), lat, lon)) for t, x, y, z, fx in rows if fx]
    out = {
        "epochs": len(rows),
        "fix_rate": len(fixes) / len(rows),
        "first_fix_s": (fixes[0][0] - t0) if fixes else None,
        "false_fixes": sum(1 for _, (e, n, u) in fixes if math.hypot(e, n) > 0.05 or abs(u) > 0.10),
    }
    if fixes:
        for k, nom in enumerate("enu"):
            vals = [d[k] for _, d in fixes]
            out["mean_%s_m" % nom] = sum(vals) / len(vals)
            out["max_abs_%s_m" % nom] = max(abs(v) for v in vals)
    return out


def paire(dossier, ref):
    ref = tuple(float(v) for v in ref.split(","))
    g = os.path.join(dossier, "gnss.csv")
    m = os.path.join(dossier, "mrtk.pos")
    res = {
        "reference_ecef": ref,
        "gnss_engine": resume(read_gnss(g) if os.path.exists(g) else [], ref),
        "mrtklib": resume(read_mrtk(m) if os.path.exists(m) else [], ref),
    }
    with open(os.path.join(dossier, "resume.json"), "w", encoding="utf-8") as f:
        json.dump(res, f, indent=2)
    return res


def cellules(s):
    if s is None:
        return ["aucune solution"] + ["—"] * 4

    def mm(k):
        return "%.1f" % (s[k] * 1000) if k in s else "—"

    ff = "—" if s["first_fix_s"] is None else "%.0f min" % (s["first_fix_s"] / 60)
    return [
        "%.0f %%" % (100 * s["fix_rate"]),
        ff,
        "%d" % s["false_fixes"],
        "%s / %s / %s" % (mm("mean_e_m"), mm("mean_n_m"), mm("mean_u_m")),
        "%s / %s / %s" % (mm("max_abs_e_m"), mm("max_abs_n_m"), mm("max_abs_u_m")),
    ]


def tableau(essai):
    lignes = [
        "| Paire | Systèmes | Moteur | Fixation | Première fixation | Fausses fixations "
        "| Écart moyen E / N / U (mm) | Écart max E / N / U (mm) |",
        "|---|---|---|---|---|---|---|---|",
    ]
    for sysdir in sorted(d for d in os.listdir(essai) if d.startswith("systemes-")):
        systeme = sysdir[len("systemes-"):].replace("_", ",")
        for p in sorted(os.listdir(os.path.join(essai, sysdir))):
            f = os.path.join(essai, sysdir, p, "resume.json")
            if not os.path.exists(f):
                continue
            r = json.load(open(f, encoding="utf-8"))
            nom = p.replace("-", " → ", 1)
            for moteur, cle in (("gnss-engine", "gnss_engine"), ("MRTKLIB", "mrtklib")):
                lignes.append("| %s | %s | %s | %s |" % (nom, systeme, moteur, " | ".join(cellules(r[cle]))))
    return "\n".join(lignes) + "\n"


def main(argv):
    if len(argv) == 3 and argv[1] == "--tableau":
        print(tableau(argv[2]), end="")
        return 0
    if len(argv) == 3:
        print(json.dumps(paire(argv[1], argv[2]), indent=2))
        return 0
    print(__doc__.strip().splitlines()[2].strip(), file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
