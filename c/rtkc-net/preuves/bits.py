"""Compare au bit près deux sorties « bits » (oracle Rust, mnet-etat --bits).

python3 -I preuves/bits.py ORACLE.txt C.txt [nom]

Clé : (seconde GPS, maîtresse, base, satellite). Valeurs comparées par ligne commune :
sauts, ferme, wl, n1 (entiers) et six réels (élévation, iono, non dispersif, tropo, deux
sigmas) en bits. Seule tolérance admise : deux NaN. Affiche une ligne de bilan ; code 1 si
une valeur diffère ou si une ligne manque d'un côté.
"""
import struct
import sys

CHAMPS = ["sauts", "ferme", "wl", "n1", "el", "iono", "nondisp", "tropo", "sig_iono", "sig_nondisp"]


def lire(chemin):
    out = {}
    with open(chemin, encoding="ascii") as f:
        for l in f:
            c = l.split()
            if len(c) != 14:
                continue
            out[(c[0], c[1], c[2], c[4])] = [c[3], c[5], c[6], c[7]] + c[8:14]
    return out


def reel(h):
    return struct.unpack(">d", bytes.fromhex(h))[0]


def ulp(a, b):
    def ordre(h):
        u = int(h, 16)
        return u if u < 1 << 63 else (1 << 63) - u
    return abs(ordre(a) - ordre(b))


def main():
    a, b = lire(sys.argv[1]), lire(sys.argv[2])
    nom = sys.argv[3] if len(sys.argv) > 3 else ""
    communs = [k for k in a if k in b]
    seul_a = len(a) - len(communs)
    seul_b = sum(1 for k in b if k not in a)
    valeurs = 0
    ecarts = {c: 0 for c in CHAMPS}
    pire = {c: 0 for c in CHAMPS[4:]}
    pire_m = {c: 0.0 for c in CHAMPS[4:]}
    exemple = None
    for k in communs:
        x, y = a[k], b[k]
        for i, c in enumerate(CHAMPS):
            valeurs += 1
            if x[i] == y[i]:
                continue
            if i >= 4 and reel(x[i]) != reel(x[i]) and reel(y[i]) != reel(y[i]):
                continue  # deux NaN
            ecarts[c] += 1
            if exemple is None:
                exemple = (k, c, x[i], y[i])
            if i >= 4:
                pire[c] = max(pire[c], ulp(x[i], y[i]))
                pire_m[c] = max(pire_m[c], abs(reel(x[i]) - reel(y[i])))
    total = sum(ecarts.values())
    detail = " ".join(f"{c}:{n}" for c, n in ecarts.items() if n)
    ulps = " ".join(f"{c}≤{pire[c]}ulp/{pire_m[c]:.2g}" for c in pire if pire[c])
    print(f"{nom:22s} lignes oracle {len(a):7d} C {len(b):7d} communes {len(communs):7d} "
          f"seul_oracle {seul_a} seul_C {seul_b} valeurs {valeurs:8d} écarts {total} {detail} {ulps}")
    if exemple:
        print(f"  exemple : {exemple}")
    sys.exit(0 if total == 0 and seul_a == 0 and seul_b == 0 else 1)


main()
