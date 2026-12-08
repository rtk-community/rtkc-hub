# -*- coding: utf-8 -*-
"""Compare, satellite par satellite et fréquence par fréquence, des observations FABRIQUÉES
pour un point avec les observations VRAIES d'une station placée exactement à ce point.

Principe (réseau simulé par `gnss-sim network`, dont la vérité est dans truth.json) :

    écart(sat, signal) = λ·(φ_fabriquée − φ_vraie) − λ·[(N + w)_maîtresse − (N + w)_cible]

La station virtuelle porte les ambiguïtés entières N et l'enroulement w de la base maîtresse
dont elle est la translation ; la cible porte les siens. La vérité les donne tous : l'écart est
donc connu en mètres, sans arrondi ni « constante d'arc » retirée. On en fait une double
différence (chaque satellite moins le plus haut de sa constellation) : ce qui reste est
exactement ce qu'un rover placé là reçoit comme erreur dans ses doubles différences.

On le sépare en :
  - part ionosphérique sur la première fréquence : (e1 − e2) / (µ2 − 1) ;
  - part géométrique (troposphère, orbite, position) : combinaison sans ionosphère ;
et on donne pour chaque satellite sa moyenne (le biais constant, celui qui empêche une
ambiguïté d'être entière), sa dispersion autour de cette moyenne, et ses sauts.

Le code (pseudo-distance) est comparé de la même façon, sans ambiguïté.

Usage :
  python3 ddcomp.py --sim DOSSIER --fabrique FICHIER.obs [--cible CIBL] [--maitre MAIT]
                    [--json SORTIE.json] [--csv SERIE.csv] [--debut S] [--fin S] [--pas S]
"""

import argparse
import json
import math
import sys

C = 299792458.0
FREQ = {
    ("G", "1"): 1575.42e6, ("G", "2"): 1227.60e6, ("G", "5"): 1176.45e6,
    ("E", "1"): 1575.42e6, ("E", "5"): 1176.45e6, ("E", "7"): 1207.14e6,
    ("E", "6"): 1278.75e6, ("E", "8"): 1191.795e6,
    ("C", "2"): 1561.098e6, ("C", "6"): 1268.52e6, ("C", "7"): 1207.14e6,
}


def lire_rinex(chemin, pas=1):
    """Rend ({seconde_de_semaine_arrondie: {sat: {type: valeur}}}, types par constellation)."""
    types = {}
    epoques = {}
    with open(chemin) as f:
        for ligne in f:
            etiquette = ligne[60:].strip()
            if etiquette == "SYS / # / OBS TYPES":
                s = ligne[0]
                if s != " ":
                    courant = s
                    types[courant] = []
                types[courant].extend(ligne[7:60].split())
            elif etiquette == "END OF HEADER":
                break
        cle = None
        garde = False
        for ligne in f:
            if ligne.startswith(">"):
                p = ligne[1:].split()
                h, m, s = int(p[3]), int(p[4]), float(p[5])
                jour = int(p[2])
                cle = int(round(jour * 86400 + h * 3600 + m * 60 + s))
                garde = (cle % pas) == 0
                if garde:
                    epoques[cle] = {}
                continue
            if not garde or len(ligne) < 3:
                continue
            sat = ligne[:3]
            liste = types.get(sat[0])
            if liste is None:
                continue
            valeurs = {}
            for k, t in enumerate(liste):
                champ = ligne[3 + 16 * k:3 + 16 * k + 14].strip()
                if champ:
                    try:
                        v = float(champ)
                    except ValueError:
                        continue
                    if v != 0.0:
                        valeurs[t] = v
            epoques[cle][sat] = valeurs
    return epoques, types


def signal_voisin(valeurs, lettre, bande):
    """Première mesure de cette bande, quel que soit l'attribut (2W, 2L, 2X…)."""
    for t, v in valeurs.items():
        if t[0] == lettre and t[1] == bande:
            return v
    return None


def centile(v, p):
    if not v:
        return float("nan")
    w = sorted(v)
    k = min(len(w) - 1, max(0, int(round(p * (len(w) - 1)))))
    return w[k]


def lisser(serie, duree_s):
    """Moyenne glissante d'une série [(seconde, valeur)] sur `duree_s`, sans enjamber un trou
    de plus de 30 s. Rend une valeur par fenêtre pleine (au moins la moitié des points)."""
    sortie = []
    debut = 0
    somme = 0.0
    for k, (t, x) in enumerate(serie):
        if k > 0 and t - serie[k - 1][0] > 30.0:
            debut, somme = k, 0.0
        somme += x
        while t - serie[debut][0] >= duree_s:
            somme -= serie[debut][1]
            debut += 1
        n = k - debut + 1
        if n >= 2 and t - serie[debut][0] >= duree_s / 2.0:
            sortie.append(somme / n)
    return sortie


def resume(valeurs):
    """Statistiques d'une liste d'écarts (m)."""
    n = len(valeurs)
    if n == 0:
        return None
    moy = sum(valeurs) / n
    eq = math.sqrt(sum(x * x for x in valeurs) / n)
    return {
        "n": n,
        "moyenne_mm": 1000 * moy,
        "eq_mm": 1000 * eq,
        "abs95_mm": 1000 * centile([abs(x) for x in valeurs], 0.95),
        "max_mm": 1000 * max(abs(x) for x in valeurs),
    }


def comparer(sim, fabrique, cible="CIBL", maitre="MAIT", debut=None, fin=None, pas=1,
             serie=None):
    with open(sim + "/truth.json") as f:
        verite = json.load(f)
    recepteurs = {r["name"]: r for r in verite["receivers"]}
    if cible not in recepteurs or maitre not in recepteurs:
        raise SystemExit("truth.json : %s ou %s absent" % (cible, maitre))
    t0 = verite["start_gps_tow"]
    jour0 = None
    fab, _ = lire_rinex(fabrique, pas)
    vrai, _ = lire_rinex(sim + "/" + cible + ".obs", pas)
    if not fab:
        raise SystemExit("%s : aucune époque" % fabrique)
    # Les clés de RINEX sont « jour du mois × 86400 + seconde du jour » : on cale la vérité dessus
    # par l'ordre des époques de la cible (mêmes instants, même pas).
    cles_vraies = sorted(vrai)
    epoques_cible = recepteurs[cible]["epochs"]
    epoques_maitre = recepteurs[maitre]["epochs"]
    pas_verite = verite["interval_s"]
    premiere = cles_vraies[0]
    del jour0, t0

    def indice(cle):
        return int(round((cle - premiere) / pas_verite)) + indice0

    def verite_a(liste, cle):
        k = indice(cle)
        if 0 <= k < len(liste):
            return {s["sat"]: s for s in liste[k]["sats"]}
        return {}

    def vitesse_radiale(cle, sat):
        """Variation de la distance cible-satellite (m/s), par différence des époques voisines."""
        k = indice(cle)
        avant = apres = None
        ka = kb = k
        if k - 1 >= 0:
            avant = next((s["range_m"] for s in epoques_cible[k - 1]["sats"] if s["sat"] == sat), None)
            ka = k - 1
        if k + 1 < len(epoques_cible):
            apres = next((s["range_m"] for s in epoques_cible[k + 1]["sats"] if s["sat"] == sat), None)
            kb = k + 1
        ici = next((s["range_m"] for s in epoques_cible[k]["sats"] if s["sat"] == sat), None)
        if avant is None:
            avant, ka = ici, k
        if apres is None:
            apres, kb = ici, k
        if avant is None or apres is None or kb == ka:
            return 0.0
        return (apres - avant) / ((kb - ka) * pas_verite)

    # Indice de la première époque gardée dans la vérité (pas > 1 : la première clé gardée
    # n'est pas forcément la première époque du fichier).
    tous, _ = (vrai, None)
    indice0 = 0
    if pas > 1:
        # première époque du fichier complet : relue sans filtre, à moindre coût (en-tête + 1)
        with open(sim + "/" + cible + ".obs") as f:
            for ligne in f:
                if ligne.startswith(">"):
                    p = ligne[1:].split()
                    brut = int(round(int(p[2]) * 86400 + int(p[3]) * 3600 + int(p[4]) * 60
                                     + float(p[5])))
                    indice0 = int(round((premiere - brut) / pas_verite))
                    break

    par_sat = {}      # (sat, signal) -> [(cle, écart DD phase m)]
    par_sat_code = {}
    iono = {}         # sat -> [(cle, m sur L1)]
    geom = {}         # sat -> [(cle, m)]
    n_epoques = 0
    sats_par_epoque = []
    for cle in sorted(fab):
        rel = cle - premiere
        if debut is not None and rel < debut:
            continue
        if fin is not None and rel >= fin:
            continue
        if cle not in vrai:
            continue
        vc = verite_a(epoques_cible, cle)
        vm = verite_a(epoques_maitre, cle)
        k_ici = indice(cle)
        # Les deux récepteurs ne mesurent pas au même instant vrai : la station virtuelle garde
        # l'horloge de la maîtresse, la cible a la sienne. L'écart d'instant fois la vitesse
        # radiale du satellite est une différence réelle entre les deux mesures, qu'un rover
        # traite (il date chaque récepteur) : on la retire, ce n'est pas une erreur de fabrique.
        d_horloge = (epoques_cible[k_ici]["clock_s"] - epoques_maitre[k_ici]["clock_s"]
                     if 0 <= k_ici < len(epoques_cible) else 0.0)
        simples = {}   # sat -> {bande: (phase m, code m)}
        for sat, mes in fab[cle].items():
            autre = vrai[cle].get(sat)
            if autre is None or sat not in vc or sat not in vm:
                continue
            instant = vitesse_radiale(cle, sat) * d_horloge
            bandes = {}
            for t, v in mes.items():
                if t[0] != "L":
                    continue
                bande = t[1]
                f = FREQ.get((sat[0], bande))
                if f is None:
                    continue
                phi_v = signal_voisin(autre, "L", bande)
                if phi_v is None:
                    continue
                lam = C / f
                # Ambiguïtés : la clé de la vérité est le signal simulé de cette bande.
                def amb(d):
                    for k2, n in d["amb"].items():
                        if k2[0] == bande:
                            return n
                    return None
                nm, nc = amb(vm[sat]), amb(vc[sat])
                if nm is None or nc is None:
                    continue
                e_phase = lam * (v - phi_v) - lam * (
                    (nm + vm[sat]["windup_cycles"]) - (nc + vc[sat]["windup_cycles"])) - instant
                code_f = signal_voisin(mes, "C", bande)
                code_v = signal_voisin(autre, "C", bande)
                e_code = (code_f - code_v - instant) if (code_f and code_v) else None
                bandes[bande] = (e_phase, e_code)
            if bandes:
                simples[sat] = bandes
        if not simples:
            continue
        n_epoques += 1
        sats_par_epoque.append(len(simples))
        for lettre in "GEC":
            ici = [s for s in simples if s[0] == lettre]
            if len(ici) < 2:
                continue
            ref = max(ici, key=lambda s: vc[s]["el_deg"])
            for sat in ici:
                if sat == ref:
                    continue
                dd = {}
                for bande, (ep, ec) in simples[sat].items():
                    if bande not in simples[ref]:
                        continue
                    rp, rc = simples[ref][bande]
                    dd[bande] = ep - rp
                    par_sat.setdefault((sat, bande), []).append((cle, ep - rp))
                    if ec is not None and rc is not None:
                        par_sat_code.setdefault((sat, bande), []).append((cle, ec - rc))
                    if serie is not None:
                        serie.write("%d,%s,%s,%s,%.2f,%.5f\n" % (
                            rel, sat, ref, bande, vc[sat]["el_deg"], ep - rp))
                b = sorted(dd)
                if len(b) >= 2 and b[0] == "1":
                    f1 = FREQ[(lettre, "1")]
                    f2 = FREQ[(lettre, b[1])]
                    mu2 = (f1 / f2) ** 2
                    i1 = (dd["1"] - dd[b[1]]) / (mu2 - 1.0)
                    g = (mu2 * dd["1"] - dd[b[1]]) / (mu2 - 1.0)
                    iono.setdefault(sat, []).append((cle, i1))
                    geom.setdefault(sat, []).append((cle, g))

    def bilan(series, seuil_saut):
        """Tout mis ensemble, puis par satellite : biais constant et dispersion autour."""
        tout = [x for s in series.values() for _, x in s]
        biais, disp, sauts = [], [], 0
        for s in series.values():
            if len(s) < 30:
                continue
            v = [x for _, x in s]
            m = sum(v) / len(v)
            biais.append(m)
            disp.append(math.sqrt(sum((x - m) ** 2 for x in v) / len(v)))
            for (c0, a), (c1, b2) in zip(s, s[1:]):
                if c1 - c0 <= 3 * pas and abs(b2 - a) > seuil_saut:
                    sauts += 1
        r = resume(tout) or {}
        # Erreur lente : moyenne glissante d'une minute, qui efface le bruit de la phase et
        # garde ce qu'un rover ne peut pas moyenner (biais, dérive, marche).
        lisse = []
        for s in series.values():
            lisse.extend(lisser(s, 60.0))
        r["lisse_eq_mm"] = 1000 * math.sqrt(sum(x * x for x in lisse) / len(lisse)) if lisse else float("nan")
        r["lisse_abs95_mm"] = 1000 * centile([abs(x) for x in lisse], 0.95)
        r["lisse_max_mm"] = 1000 * max([abs(x) for x in lisse], default=float("nan"))
        r["biais_par_satellite_abs_median_mm"] = 1000 * centile([abs(x) for x in biais], 0.5)
        r["biais_par_satellite_abs_max_mm"] = 1000 * max([abs(x) for x in biais], default=float("nan"))
        r["dispersion_par_satellite_median_mm"] = 1000 * centile(disp, 0.5)
        r["sauts"] = sauts
        r["satellites"] = len(biais)
        return r

    resultat = {
        "epoques": n_epoques,
        "satellites_par_epoque": (sum(sats_par_epoque) / len(sats_par_epoque)) if sats_par_epoque else 0,
        "phase": {},
        "code": {},
    }
    # Par constellation et bande.
    for (lettre, bande) in sorted({(s[0], b) for (s, b) in par_sat}):
        sous = {k: v for k, v in par_sat.items() if k[0][0] == lettre and k[1] == bande}
        r = bilan(sous, 0.02)
        lam = C / FREQ[(lettre, bande)]
        tout = [x for s in sous.values() for _, x in s]
        r["part_au_dela_quart_de_cycle"] = (
            sum(1 for x in tout if abs(x) > lam / 4) / len(tout)) if tout else float("nan")
        resultat["phase"][lettre + bande] = r
        sousc = {k: v for k, v in par_sat_code.items() if k[0][0] == lettre and k[1] == bande}
        if sousc:
            resultat["code"][lettre + bande] = bilan(sousc, 5.0)
    for lettre in "GEC":
        si = {k: v for k, v in iono.items() if k[0] == lettre}
        sg = {k: v for k, v in geom.items() if k[0] == lettre}
        if si:
            resultat.setdefault("ionosphere_L1", {})[lettre] = bilan(si, 0.02)
            resultat.setdefault("geometrie", {})[lettre] = bilan(sg, 0.03)
    return resultat


def afficher(r, titre):
    print("## %s" % titre)
    print("époques comparées : %d ; satellites par époque : %.1f" % (
        r["epoques"], r["satellites_par_epoque"]))
    print("| grandeur | n | moyenne | éq. | 95 % | max | lissé 1 min : éq. / 95 % / max "
          "| biais par satellite (médiane / max) | dispersion par satellite | sauts | > ¼ cycle |")
    print("|---|---|---|---|---|---|---|---|---|---|---|")

    def ligne(nom, s):
        quart = s.get("part_au_dela_quart_de_cycle")
        print("| %s | %d | %.1f | %.1f | %.1f | %.1f | %.1f / %.1f / %.1f | %.1f / %.1f | %.1f | %d | %s |" % (
            nom, s.get("n", 0), s.get("moyenne_mm", float("nan")), s.get("eq_mm", float("nan")),
            s.get("abs95_mm", float("nan")), s.get("max_mm", float("nan")),
            s.get("lisse_eq_mm", float("nan")), s.get("lisse_abs95_mm", float("nan")),
            s.get("lisse_max_mm", float("nan")),
            s["biais_par_satellite_abs_median_mm"], s["biais_par_satellite_abs_max_mm"],
            s["dispersion_par_satellite_median_mm"], s["sauts"],
            ("%.1f %%" % (100 * quart)) if quart is not None else "-"))
    for k, s in r["phase"].items():
        ligne("phase %s (mm)" % k, s)
    for k, s in r.get("ionosphere_L1", {}).items():
        ligne("ionosphère sur L1, %s (mm)" % k, s)
    for k, s in r.get("geometrie", {}).items():
        ligne("géométrie sans ionosphère, %s (mm)" % k, s)
    for k, s in r["code"].items():
        ligne("code %s (mm)" % k, s)


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--sim", required=True)
    p.add_argument("--fabrique", required=True)
    p.add_argument("--cible", default="CIBL")
    p.add_argument("--maitre", default="MAIT")
    p.add_argument("--json")
    p.add_argument("--csv")
    p.add_argument("--debut", type=float)
    p.add_argument("--fin", type=float)
    p.add_argument("--pas", type=int, default=1)
    p.add_argument("--titre", default="")
    a = p.parse_args()
    serie = open(a.csv, "w") if a.csv else None
    if serie:
        serie.write("t_s,sat,ref,bande,elevation_deg,ecart_dd_phase_m\n")
    r = comparer(a.sim, a.fabrique, a.cible, a.maitre, a.debut, a.fin, a.pas, serie)
    if serie:
        serie.close()
    afficher(r, a.titre or a.fabrique)
    if a.json:
        with open(a.json, "w") as f:
            json.dump(r, f, indent=1)
    return 0


if __name__ == "__main__":
    sys.exit(main())
