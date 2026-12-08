#!/usr/bin/env python3
"""Lecture de la vérité d'un réseau simulé (`gnss-sim network`, chantier C-4, étape 2).

  verite.py DOSSIER [--triangle B001,B002,B003] [--max-plan-mm X]

Résume, à partir du seul fichier truth.json, ce que le simulateur a mis dans les mesures :

- les récepteurs (rôle, place dans le réseau) ;
- entre deux bases : leur distance et ce qui diffère entre elles. En double différence (entre
  récepteurs et entre satellites, ce que voit un calcul RTK) : l'ionosphère sur L1 et l'effet de
  l'erreur d'orbite. Au zénith : l'écart d'humidité et de part « sèche » (le retard oblique de
  la troposphère dépend surtout de l'élévation, que tout moteur modélise : sa double différence
  brute ne dirait rien) ;
- pour chaque rover : l'écart entre son ionosphère vraie et celle que donne le plan passant par
  trois bases (les trois plus proches, ou celles de --triangle), satellite par satellite.

Avec --max-plan-mm, le code de sortie vaut 1 si cet écart dépasse le seuil pour un rover : c'est
l'essai « champ plan retrouvé » refait depuis le fichier, sans aucun code du simulateur.

Bibliothèque standard seulement.
"""
import argparse
import itertools
import json
import math
import os
import sys

# Retard ionosphérique d'un TECU sur L1 (m) : 40,3e16 / f².
K_L1 = 40.3e16 / 1575.42e6 ** 2
A_WGS84 = 6378137.0
E2_WGS84 = 6.69437999014e-3


def charger(dossier):
    """Le fichier de vérité d'un dossier écrit par `gnss-sim network`."""
    with open(os.path.join(dossier, "truth.json"), encoding="utf-8") as f:
        verite = json.load(f)
    if not str(verite.get("format", "")).startswith("gnss-sim-network/"):
        raise ValueError("truth.json : format inconnu (%r)" % verite.get("format"))
    return verite


def ecef_vers_lat_lon(xyz):
    """Latitude et longitude géodésiques (radians) d'un point ECEF (WGS 84)."""
    x, y, z = xyz
    p = math.hypot(x, y)
    lat = math.atan2(z, p * (1 - E2_WGS84))
    for _ in range(6):
        n = A_WGS84 / math.sqrt(1 - E2_WGS84 * math.sin(lat) ** 2)
        lat = math.atan2(z + E2_WGS84 * n * math.sin(lat), p)
    return lat, math.atan2(y, x)


def plan_km(verite, xyz):
    """Coordonnées planes du réseau (est, nord, km) : la formule écrite dans truth.json."""
    lat0 = math.radians(verite["center"]["lat_deg"])
    lon0 = math.radians(verite["center"]["lon_deg"])
    r = verite["plane_radius_km"]
    lat, lon = ecef_vers_lat_lon(xyz)
    dlon = (lon - lon0 + math.pi) % (2 * math.pi) - math.pi
    return r * math.cos(lat0) * dlon, r * (lat - lat0)


def poids_du_plan(a, b, c, p):
    """Poids (somme 1) du plan passant par a, b, c, évalué en p ; None si a, b, c sont alignés."""
    ux, uy, vx, vy = b[0] - a[0], b[1] - a[1], c[0] - a[0], c[1] - a[1]
    det = ux * vy - uy * vx
    if abs(det) < 1e-12 * math.hypot(ux, uy) * math.hypot(vx, vy) or det == 0:
        return None
    px, py = p[0] - a[0], p[1] - a[1]
    wb = (px * vy - py * vx) / det
    wc = (ux * py - uy * px) / det
    return 1 - wb - wc, wb, wc


def distance_km(a, b):
    return math.dist(a["ecef"], b["ecef"]) / 1000.0


def doubles_differences(a, b, champ):
    """Doubles différences d'un champ de la vérité (« stec_tecu », « orbit_m ») entre les
    récepteurs a et b, par époque et par constellation : le satellite le plus haut vu de a sert de
    référence."""
    valeurs = []
    for ea, eb in zip(a["epochs"], b["epochs"]):
        chez_b = {s["sat"]: s for s in eb["sats"]}
        for lettre in sorted({s["sat"][0] for s in ea["sats"]}):
            communs = [s for s in ea["sats"] if s["sat"][0] == lettre and s["sat"] in chez_b]
            if len(communs) < 2:
                continue
            ref = max(communs, key=lambda s: s["el_deg"])
            for s in communs:
                if s is not ref:
                    valeurs.append((chez_b[s["sat"]][champ] - chez_b[ref["sat"]][champ])
                                   - (s[champ] - ref[champ]))
    return valeurs


def eqm_max(valeurs):
    """(écart quadratique moyen, plus grande valeur absolue) ; (None, None) sans valeur."""
    if not valeurs:
        return None, None
    return math.sqrt(sum(v * v for v in valeurs) / len(valeurs)), max(abs(v) for v in valeurs)


def ecart_au_plan(verite, bases, rover):
    """Écarts (m sur L1) entre l'ionosphère oblique vraie du rover et celle du plan des trois
    bases, pour chaque satellite vu des quatre récepteurs, à chaque époque."""
    ecarts = []
    for k, er in enumerate(rover["epochs"]):
        if any(k >= len(b["epochs"]) for b in bases):
            break
        eb = [b["epochs"][k] for b in bases]
        w = poids_du_plan(*(plan_km(verite, e["ecef"]) for e in eb), plan_km(verite, er["ecef"]))
        if w is None:
            continue
        vus = [{s["sat"]: s["stec_tecu"] for s in e["sats"]} for e in eb]
        for s in er["sats"]:
            if all(s["sat"] in v for v in vus):
                plan = sum(wi * v[s["sat"]] for wi, v in zip(w, vus))
                ecarts.append(K_L1 * (s["stec_tecu"] - plan))
    return ecarts


def trois_plus_proches(verite, bases, rover):
    """Les trois bases non alignées les plus proches du point de départ du rover, ou None."""
    p = (rover["east_km"], rover["north_km"])
    proches = sorted(bases, key=lambda b: math.hypot(b["east_km"] - p[0], b["north_km"] - p[1]))
    for trio in itertools.combinations(proches, 3):
        if poids_du_plan(*((b["east_km"], b["north_km"]) for b in trio), p) is not None:
            return list(trio)
    return None


def ecart_zenith(a, b, champ):
    """Écart moyen b − a d'un retard zénithal (« zwd_m », « zhd_m »), en m ; None sans époque."""
    d = [eb[champ] - ea[champ] for ea, eb in zip(a["epochs"], b["epochs"])]
    return sum(d) / len(d) if d else None


def mm(v, chiffres=1):
    """Mètres → millimètres, arrondis ; jamais « -0.0 »."""
    return "—" if v is None else "%.*f" % (chiffres, round(1e3 * v, chiffres) + 0.0)


def resume_md(verite, triangle=None):
    """Résumé en Markdown, et le pire écart au plan (m) par rover."""
    recs = verite["receivers"]
    bases = [r for r in recs if r["role"] == "base"]
    rovers = [r for r in recs if r["role"] == "rover"]
    iono = verite["atmosphere"]["iono"]
    md = ["# Réseau simulé", ""]
    md.append("- Début %s, %g s à %g s d'intervalle, graine %d ; %d bases, %d rovers." % (
        verite["start_utc"], verite["duration_s"], verite["interval_s"], verite["seed"],
        len(bases), len(rovers)))
    md.append("- Ionosphère : %g TECU au centre, pentes %+g (est) et %+g (nord) TECU/100 km, "
              "dérive %+g TECU/h%s%s, rayons « %s »." % (
                  iono["vtec_tecu"], iono["grad_east"], iono["grad_north"], iono["drift_tecu_h"],
                  ", bosse" if iono.get("bump") else "", ", onde" if iono.get("wave") else "",
                  iono["rays"]))
    md.append("- Erreurs d'orbite : %s ; bruit : %g m (code), %g m (phase)." % (
        "oui" if verite["orbit_errors"] else "non", verite["noise_code_m"], verite["noise_phase_m"]))
    md += ["", "| Récepteur | Rôle | Est (km) | Nord (km) | Hauteur (m) | Époques |", "|---|---|---|---|---|---|"]
    for r in recs:
        md.append("| %s | %s%s | %.3f | %.3f | %.1f | %d |" % (
            r["name"], r["role"], " mobile" if r["moving"] else "", r["east_km"], r["north_km"],
            r["h_m"], len(r["epochs"])))
    if len(bases) >= 2:
        md += ["", "## Entre bases (mm)", "",
               "Ionosphère et orbite : doubles différences vraies, moyenne quadratique / maximum. "
               "Humidité et part sèche : écart moyen des retards au zénith (seconde base moins première).", "",
               "| Paire | km | Ionosphère sur L1 | Orbite | Humidité au zénith | Part sèche au zénith |",
               "|---|---|---|---|---|---|"]
        for a, b in itertools.combinations(bases, 2):
            cellules = []
            for champ, k in (("stec_tecu", K_L1), ("orbit_m", 1.0)):
                eqm, pire = eqm_max([k * v for v in doubles_differences(a, b, champ)])
                cellules.append("%s / %s" % (mm(eqm), mm(pire)))
            cellules += [mm(ecart_zenith(a, b, "zwd_m")), mm(ecart_zenith(a, b, "zhd_m"))]
            md.append("| %s-%s | %.1f | %s |" % (a["name"], b["name"], distance_km(a, b), " | ".join(cellules)))
    pires = {}
    if rovers and len(bases) >= 3:
        md += ["", "## Rovers : ionosphère vraie contre le plan de trois bases (mm sur L1)", "",
               "| Rover | Bases | Satellites comparés | Moyenne quadratique | Maximum |", "|---|---|---|---|---|"]
        for r in rovers:
            trio = [b for b in bases if b["name"] in triangle] if triangle else trois_plus_proches(verite, bases, r)
            if not trio or len(trio) != 3:
                md.append("| %s | — | 0 | — | — |" % r["name"])
                continue
            ecarts = ecart_au_plan(verite, trio, r)
            eqm, pire = eqm_max(ecarts)
            if pire is not None:
                pires[r["name"]] = pire
            md.append("| %s | %s | %d | %s | %s |" % (
                r["name"], " ".join(b["name"] for b in trio), len(ecarts), mm(eqm, 3), mm(pire, 3)))
    return "\n".join(md) + "\n", pires


def main(argv=None):
    ap = argparse.ArgumentParser(description="Résumé de la vérité d'un réseau simulé (gnss-sim network).")
    ap.add_argument("dossier", help="dossier écrit par gnss-sim network (contient truth.json)")
    ap.add_argument("--triangle", help="trois bases pour le plan, séparées par des virgules "
                                       "(défaut : les trois plus proches de chaque rover)")
    ap.add_argument("--max-plan-mm", type=float,
                    help="échec (code 1) si l'écart au plan d'un rover dépasse ce seuil, en mm sur L1")
    a = ap.parse_args(argv)
    verite = charger(a.dossier)
    triangle = [n.strip() for n in a.triangle.split(",")] if a.triangle else None
    if triangle:
        connus = {r["name"] for r in verite["receivers"] if r["role"] == "base"}
        if len(triangle) != 3 or not set(triangle) <= connus:
            print("--triangle : trois bases du réseau attendues (%s)" % ", ".join(sorted(connus)), file=sys.stderr)
            return 2
    md, pires = resume_md(verite, triangle)
    print(md, end="")
    if a.max_plan_mm is not None:
        if not pires:
            print("aucun rover comparable à un plan de trois bases", file=sys.stderr)
            return 1
        trop = {n: p for n, p in pires.items() if 1e3 * p > a.max_plan_mm}
        for n, p in sorted(trop.items()):
            print("ÉCHEC : %s s'écarte du plan de %.3f mm (seuil %g mm)" % (n, 1e3 * p, a.max_plan_mm), file=sys.stderr)
        print("champ plan : %s" % ("échec" if trop else "retrouvé"))
        return 1 if trop else 0
    return 0


if __name__ == "__main__":
    sys.exit(main())
