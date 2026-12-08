#!/usr/bin/env python3
"""Décompose l'erreur de la correction vue par la sonde réelle (sujet C de la mission « réel, partie 2 »).

  python3 reel/sonde-hauteur.py SONDE.csv ROVER VOIE [DEBUT FIN]

SONDE.csv : sortie de « vp_banc jouer --sonde-reelle » (écart de phase de la correction, satellite par satellite et
bande par bande, pour un rover dont la position est connue). ROVER : rang du rover dans le passage ; VOIE : base, vrs,
vbs ou vbs+ ; DEBUT, FIN : secondes de la fenêtre notée (facultatif).

Pour chaque époque et chaque satellite vu sur deux fréquences, l'écart est séparé en :
  - part **dispersive** (ionosphère, ramenée à la première fréquence) : (r1 − r2) / (γ − 1), γ = (f1 / f2)² ;
  - part **non dispersive** (géométrie et troposphère) : r1 + ionosphère.
Puis la part non dispersive de l'époque est ajustée, par constellation, sur trois formes : une constante (horloge et
satellite de référence), une forme de **troposphère** (1 / sin e : un retard zénithal mal modélisé entre la base et le
rover) et une forme de **hauteur** (sin e : ce qu'un déplacement vertical donnerait). Sortie : les moyennes sur la
fenêtre, et ce qu'il reste après l'ajustement.
"""
import csv, math, sys

F = {("G", 1): 1575.42, ("G", 2): 1227.60, ("E", 1): 1575.42, ("E", 7): 1207.14, ("G", 5): 1176.45, ("E", 5): 1176.45}


def resoudre(a, b):
    n = len(b)
    m = [list(a[i]) + [b[i]] for i in range(n)]
    for c in range(n):
        p = max(range(c, n), key=lambda i: abs(m[i][c]))
        if abs(m[p][c]) < 1e-12:
            return None
        m[c], m[p] = m[p], m[c]
        for i in range(n):
            if i != c:
                f = m[i][c] / m[c][c]
                for j in range(c, n + 1):
                    m[i][j] -= f * m[c][j]
    return [m[i][n] / m[i][i] for i in range(n)]


def main():
    if len(sys.argv) < 4:
        print(__doc__)
        return 2
    fichier, rover, voie = sys.argv[1], sys.argv[2], sys.argv[3]
    debut, fin = (float(sys.argv[4]), float(sys.argv[5])) if len(sys.argv) >= 6 else (0.0, 1e9)
    epoques = {}
    for r in csv.DictReader(open(fichier, encoding="utf-8")):
        if r["rover"] != rover or r["voie"] != voie:
            continue
        t = float(r["t_s"])
        if not debut <= t < fin:
            continue
        epoques.setdefault(t, {}).setdefault(r["sat"], {})[int(r["bande"])] = (float(r["ecart_m"]), float(r["elevation_deg"]))
    # Un seul ajustement pour toute la fenêtre : la troposphère et la forme de hauteur y sont tenues constantes, la
    # constante de chaque constellation est libre à chaque époque (éliminée : chaque colonne et la mesure sont centrées
    # sur leur moyenne pondérée de l'époque).
    a = [[0.0, 0.0], [0.0, 0.0]]
    b = [0.0, 0.0]
    lignes_gardees, iono, nd, n_ep = [], [], [], 0
    for t, sats in sorted(epoques.items()):
        lignes = []
        for sat, bb in sats.items():
            b2 = 2 if sat[0] == "G" else 7
            if 1 not in bb or b2 not in bb:
                continue
            (r1, el), (r2, _) = bb[1], bb[b2]
            if el < 15.0 or abs(r1) > 0.08 or abs(r2) > 0.10:
                continue  # un écart proche du demi-cycle n'est plus lisible sans son entier
            g = (F[(sat[0], 1)] / F[(sat[0], b2)]) ** 2
            i1 = (r1 - r2) / (g - 1.0)
            lignes.append((sat[0], el, r1 + i1, i1))
        vu = False
        for s in set(l[0] for l in lignes):
            ls = [l for l in lignes if l[0] == s]
            if len(ls) < 4:
                continue
            w = [math.sin(math.radians(l[1])) ** 2 for l in ls]
            sw = sum(w)
            cols = [[1.0 / math.sin(math.radians(l[1])) for l in ls], [math.sin(math.radians(l[1])) for l in ls], [l[2] for l in ls]]
            moy_c = [sum(x * y for x, y in zip(c, w)) / sw for c in cols]
            for k, l in enumerate(ls):
                x0, x1, y = cols[0][k] - moy_c[0], cols[1][k] - moy_c[1], cols[2][k] - moy_c[2]
                a[0][0] += w[k] * x0 * x0
                a[0][1] += w[k] * x0 * x1
                a[1][1] += w[k] * x1 * x1
                b[0] += w[k] * x0 * y
                b[1] += w[k] * x1 * y
                lignes_gardees.append((w[k], x0, x1, y))
                iono.append(l[3])
                nd.append(y)
            vu = True
        n_ep += 1 if vu else 0
    a[1][0] = a[0][1]
    x = resoudre(a, b) if n_ep else None
    if x is None:
        print("aucune époque lisible")
        return 1
    # La troposphère seule, et la hauteur seule (les deux formes se ressemblent : chacune peut porter l'autre).
    t_seule = b[0] / a[0][0] if a[0][0] > 0 else float("nan")
    h_seule = b[1] / a[1][1] if a[1][1] > 0 else float("nan")
    eq = lambda v: math.sqrt(sum(z * z for z in v) / len(v))
    reste = [y - x[0] * x0 - x[1] * x1 for _, x0, x1, y in lignes_gardees]
    reste_t = [y - t_seule * x0 for _, x0, x1, y in lignes_gardees]
    print("%d époques, %d mesures ; part non dispersive par satellite : %.1f mm ; ionosphère par satellite : %.1f mm ; "
          "troposphère seule : %+.1f mm au zénith (reste %.1f mm) ; hauteur seule : %+.1f mm ; les deux ensemble : troposphère %+.1f mm, hauteur %+.1f mm (reste %.1f mm)" % (
              n_ep, len(nd), 1e3 * eq(nd), 1e3 * eq(iono), 1e3 * t_seule, 1e3 * eq(reste_t), 1e3 * h_seule, 1e3 * x[0], 1e3 * x[1], 1e3 * eq(reste)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
