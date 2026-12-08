#!/usr/bin/env python3
"""Compare deux solutions de positionnement (gnss-engine et MRTKLIB) à une référence externe.

Entrées :
  --gnss  <csv>   sortie `gnss-ppp post --csv` (colonnes t_gps, x, y, z, fixed…) ou
                  `gnss-ppp ppk --csv` (colonnes unix_s, x_m, y_m, z_m, status…)
  --mrtk  <pos>   sortie `mrtk post -e -t` (temps GPST aaaa/mm/jj hh:mm:ss, x, y, z, Q…)
  --ref   x,y,z   coordonnée de référence ECEF (m), indépendante des deux moteurs
Sortie : résumé JSON (--json) et tableau Markdown (--md) ; code de sortie 1 si un seuil est dépassé.

Bibliothèque standard seulement.
"""
import argparse
import csv
import datetime as dt
import json
import math
import sys

GPS_EPOCH = dt.datetime(1980, 1, 6)
GPS_EPOCH_UNIX = 315964800
LEAP_S = 18  # GPS − UTC depuis 2017
A, F = 6378137.0, 1 / 298.257223563
E2 = F * (2 - F)


def ecef_to_llh(x, y, z):
    lon = math.atan2(y, x)
    p = math.hypot(x, y)
    lat = math.atan2(z, p * (1 - E2))
    for _ in range(10):
        n = A / math.sqrt(1 - E2 * math.sin(lat) ** 2)
        h = p / math.cos(lat) - n
        lat = math.atan2(z, p * (1 - E2 * n / (n + h)))
    return lat, lon, h


def enu(d, lat, lon):
    """Différence ECEF -> (e, n, u) au point (lat, lon)."""
    dx, dy, dz = d
    sl, cl, sp, cp = math.sin(lon), math.cos(lon), math.sin(lat), math.cos(lat)
    e = -sl * dx + cl * dy
    n = -sp * cl * dx - sp * sl * dy + cp * dz
    u = cp * cl * dx + cp * sl * dy + sp * dz
    return e, n, u


def read_gnss(path):
    rows = []
    with open(path, newline="") as f:
        for r in csv.DictReader(f):
            if "unix_s" in r:  # gnss-ppp ppk
                t = float(r["unix_s"]) - GPS_EPOCH_UNIX + LEAP_S
                rows.append((t, float(r["x_m"]), float(r["y_m"]), float(r["z_m"]), r["status"] == "fixed"))
            else:  # gnss-ppp post
                rows.append((float(r["t_gps"]), float(r["x"]), float(r["y"]), float(r["z"]), r["fixed"] == "1"))
    return rows


def read_mrtk(path):
    rows = []
    with open(path) as f:
        for line in f:
            if not line.strip() or line.startswith("%"):
                continue
            p = line.split()
            t = dt.datetime.strptime(p[0] + " " + p[1], "%Y/%m/%d %H:%M:%S.%f")
            rows.append(((t - GPS_EPOCH).total_seconds(), float(p[2]), float(p[3]), float(p[4]), p[5] == "1"))
    return rows


def stats(rows, ref, tail_s, tol_h, tol_v):
    lat, lon, _ = ecef_to_llh(*ref)
    if not rows:
        return None
    t0, t_end = rows[0][0], rows[-1][0]
    errs = [(t, *enu((x - ref[0], y - ref[1], z - ref[2]), lat, lon), fx) for t, x, y, z, fx in rows]
    # Convergence : premier instant après lequel |horizontal| < tol_h et |vertical| < tol_v jusqu'à la fin.
    conv = None
    for t, e, n, u, _ in reversed(errs):
        if math.hypot(e, n) < tol_h and abs(u) < tol_v:
            conv = t
        else:
            break
    tail = [r for r in rows if r[0] >= t_end - tail_s]
    mean = tuple(sum(r[i] for r in tail) / len(tail) for i in (1, 2, 3))
    # Fausses fixations : époques déclarées fixées à plus de 5 cm en plan ou 10 cm en hauteur de la
    # moyenne finale (indépendant de la référence externe et de l'antenne).
    false_fix = 0
    for t, x, y, z, fx in rows:
        if fx:
            fe, fn, fu = enu((x - mean[0], y - mean[1], z - mean[2]), lat, lon)
            if math.hypot(fe, fn) > 0.05 or abs(fu) > 0.10:
                false_fix += 1
    e, n, u = enu((mean[0] - ref[0], mean[1] - ref[1], mean[2] - ref[2]), lat, lon)
    return {
        "epochs": len(rows),
        "duration_s": t_end - t0,
        "fix_rate": sum(1 for r in rows if r[4]) / len(rows),
        "false_fixes": false_fix,
        "first_fix_s": next((r[0] - t0 for r in rows if r[4]), None),
        "convergence_s": None if conv is None else conv - t0,
        "tail_mean_ecef": mean,
        "tail_vs_ref_enu_m": [e, n, u],
        "tail_vs_ref_h_m": math.hypot(e, n),
        "tail_vs_ref_v_m": abs(u),
    }


def empty_md(label, g, m, tail_s):
    """Tableau Markdown quand un des deux moteurs n'a produit aucune position."""
    def col(s, f):
        return "aucune solution" if s is None else f(s)

    lines = [
        "### %s" % (label or "comparaison"),
        "",
        "| | gnss-engine | MRTKLIB |",
        "|---|---|---|",
        "| Époques | %s | %s |" % (col(g, lambda s: "%d" % s["epochs"]), col(m, lambda s: "%d" % s["epochs"])),
        "| Taux de fixation | %s | %s |" % (col(g, lambda s: "%.0f %%" % (100 * s["fix_rate"])),
                                           col(m, lambda s: "%.0f %%" % (100 * s["fix_rate"]))),
        "| Écart à la référence E / N / U (mm), %g min finales | %s | %s |" % (
            tail_s / 60,
            col(g, lambda s: " / ".join("%.1f" % (v * 1000) for v in s["tail_vs_ref_enu_m"])),
            col(m, lambda s: " / ".join("%.1f" % (v * 1000) for v in s["tail_vs_ref_enu_m"]))),
        "",
        "Comparaison impossible : %s n'a produit aucune position." % (
            "les deux moteurs" if g is None and m is None else ("gnss-engine" if g is None else "MRTKLIB")),
        "",
    ]
    return "\n".join(lines)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--gnss", required=True)
    ap.add_argument("--mrtk", required=True)
    ap.add_argument("--ref", required=True, help="x,y,z ECEF (m)")
    ap.add_argument("--label", default="")
    ap.add_argument("--tail", type=float, default=1800, help="fenêtre finale moyennée (s)")
    ap.add_argument("--conv-h", type=float, default=0.10, help="seuil horizontal de convergence (m)")
    ap.add_argument("--conv-v", type=float, default=0.10, help="seuil vertical de convergence (m)")
    ap.add_argument("--max-ref-h", type=float, default=0.02)
    ap.add_argument("--max-ref-v", type=float, default=0.04)
    ap.add_argument("--max-engine-diff", type=float, default=0.01, help="écart 3D maximal entre moteurs (m)")
    ap.add_argument("--max-fix-gap", type=float, default=0.10,
                    help="taux de fixation de gnss-engine au moins égal à celui de MRTKLIB moins cette valeur")
    ap.add_argument("--json")
    ap.add_argument("--md")
    a = ap.parse_args()

    ref = tuple(float(v) for v in a.ref.split(","))
    g = stats(read_gnss(a.gnss), ref, a.tail, a.conv_h, a.conv_v)
    m = stats(read_mrtk(a.mrtk), ref, a.tail, a.conv_h, a.conv_v)
    if g is None or m is None:
        print("solution vide : gnss=%s mrtk=%s" % (g is not None, m is not None), file=sys.stderr)
        # Le cas reste visible dans les résultats (un moteur sans aucune position est un résultat) ;
        # pas de JSON : historique.py attend les deux moteurs.
        if a.md:
            with open(a.md, "w") as f:
                f.write(empty_md(a.label, g, m, a.tail))
        return 2
    lat, lon, _ = ecef_to_llh(*ref)
    d = enu(tuple(gv - mv for gv, mv in zip(g["tail_mean_ecef"], m["tail_mean_ecef"])), lat, lon)
    diff3d = math.sqrt(sum(v * v for v in d))

    checks = {
        "gnss_engine_h": g["tail_vs_ref_h_m"] <= a.max_ref_h,
        "gnss_engine_v": g["tail_vs_ref_v_m"] <= a.max_ref_v,
        "mrtklib_h": m["tail_vs_ref_h_m"] <= a.max_ref_h,
        "mrtklib_v": m["tail_vs_ref_v_m"] <= a.max_ref_v,
        "engines_agree": diff3d <= a.max_engine_diff,
        "gnss_engine_fixes": g["fix_rate"] >= m["fix_rate"] - a.max_fix_gap,
        "gnss_engine_no_false_fix": g["false_fixes"] == 0,
    }
    out = {
        "label": a.label,
        "reference_ecef": ref,
        "thresholds": {"ref_h": a.max_ref_h, "ref_v": a.max_ref_v, "engine_diff_3d": a.max_engine_diff, "fix_gap": a.max_fix_gap,
                       "convergence_h": a.conv_h, "convergence_v": a.conv_v, "tail_s": a.tail},
        "gnss_engine": g,
        "mrtklib": m,
        "engine_diff_enu_m": d,
        "engine_diff_3d_m": diff3d,
        "checks": checks,
        "pass": all(checks.values()),
    }
    if a.json:
        with open(a.json, "w") as f:
            json.dump(out, f, indent=2)

    def mm(v):
        return "%.1f" % (v * 1000)

    def ffix(s):
        return "—" if s["first_fix_s"] is None else "%.0f min" % (s["first_fix_s"] / 60)

    def conv(s):
        return "—" if s["convergence_s"] is None else "%.0f min" % (s["convergence_s"] / 60)

    lines = [
        "### %s" % (a.label or "comparaison"),
        "",
        "| | gnss-engine | MRTKLIB |",
        "|---|---|---|",
        "| Époques | %d | %d |" % (g["epochs"], m["epochs"]),
        "| Taux de fixation | %.0f %% | %.0f %% |" % (100 * g["fix_rate"], 100 * m["fix_rate"]),
        "| Première fixation | %s | %s |" % (ffix(g), ffix(m)),
        "| Fausses fixations (> 5 cm H ou 10 cm V) | %d | %d |" % (g["false_fixes"], m["false_fixes"]),
        "| Convergence (< %g m H, < %g m V) | %s | %s |" % (a.conv_h, a.conv_v, conv(g), conv(m)),
        "| Écart à la référence E / N / U (mm), %g min finales | %s / %s / %s | %s / %s / %s |"
        % ((a.tail / 60,) + tuple(mm(v) for v in g["tail_vs_ref_enu_m"]) + tuple(mm(v) for v in m["tail_vs_ref_enu_m"])),
        "",
        "Écart entre les moteurs (gnss-engine − MRTKLIB) : E %s, N %s, U %s mm, soit %s mm en 3D (seuil %s mm)."
        % (mm(d[0]), mm(d[1]), mm(d[2]), mm(diff3d), mm(a.max_engine_diff)),
        "",
        "Contrôles : " + ", ".join("%s %s" % (k, "✅" if v else "❌") for k, v in checks.items()),
        "",
    ]
    md = "\n".join(lines)
    if a.md:
        with open(a.md, "w") as f:
            f.write(md)
    print(md)
    return 0 if out["pass"] else 1


if __name__ == "__main__":
    sys.exit(main())
