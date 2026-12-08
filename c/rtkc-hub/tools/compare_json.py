#!/usr/bin/env python3
"""Comparaison de l'écriture JSON du hub C (src/json.c) avec serde_json (oracle Rust) : un même
texte JSON est relu puis écrit par les deux ; sorties identiques octet pour octet attendues.

  python3 -I tools/compare_json.py --oracle …/hub-auth-oracle --c build/mh-auth-cli-san [--n 20000]

Familles : réels de toutes grandeurs (écriture de PostgreSQL en extra_float_digits=2 comme les
sorties de json_agg, et écritures quelconques), entiers, chaînes avec contrôles et Unicode, objets
à clés non triées, imbrication. Hors comparaison (familles où jansson et serde_json ne lisent pas
pareil, sans objet pour les réponses du hub) : entiers au-delà de 64 bits, clés en double.
"""
import argparse
import collections
import json
import random
import struct
import subprocess
import sys


def run(binary, lines):
    data = ("\n".join(lines) + "\n").encode()
    p = subprocess.run([binary], input=data, capture_output=True, timeout=3600)
    if p.returncode != 0:
        sys.exit(f"{binary} : code {p.returncode}")
    return p.stdout.decode().split("\n")[:-1]


def reel(r):
    k = r.random()
    if k < 0.3:
        return repr(struct.unpack('<d', r.randbytes(8))[0])
    if k < 0.6:
        return repr(round(r.uniform(-180, 180), r.randint(0, 12)))
    if k < 0.8:
        return f"{r.uniform(-1, 1) * 10 ** r.randint(-30, 30):.{r.randint(1, 17)}g}"
    return r.choice(["0.0", "-0.0", "1e21", "1e20", "123456789012345680000", "1e-7", "0.0001", "0.00001",
                     "1.5", "100", "100.0", "1e16", "1e15", "9007199254740993", "5e-324", "1.7976931348623157e308",
                     "48.8566", "2.3522", "0.1", "0.30000000000000004", "87.50", "1E5", "-1.25e-5"])


def chaine(r):
    return "".join(chr(r.choice([r.randint(0, 0x1f), r.randint(0x20, 0x7f), 0x22, 0x5c, 0x2f, 0xe9, 0x2028, 0x1f600]))
                   for _ in range(r.randint(0, 12)))


def valeur(r, d=0):
    k = r.random()
    if d < 3 and k < 0.2:
        return {chaine(r) if r.random() < 0.3 else r.choice("zyxabcé") + str(r.randint(0, 99)): valeur(r, d + 1)
                for _ in range(r.randint(0, 6))}
    if d < 3 and k < 0.35:
        return [valeur(r, d + 1) for _ in range(r.randint(0, 5))]
    if k < 0.6:
        return ("REEL", reel(r))
    if k < 0.75:
        return r.randint(-2 ** 63, 2 ** 63 - 1)
    if k < 0.9:
        return chaine(r)
    return r.choice([True, False, None])


def texte(v):
    if isinstance(v, tuple):
        return v[1]
    if isinstance(v, dict):
        return "{" + ",".join(json.dumps(k) + ":" + texte(x) for k, x in v.items()) + "}"
    if isinstance(v, list):
        return "[" + ",".join(texte(x) for x in v) + "]"
    return json.dumps(v)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--oracle", required=True)
    ap.add_argument("--c", required=True)
    ap.add_argument("--n", type=int, default=20000)
    ap.add_argument("--seed", type=int, default=1)
    a = ap.parse_args()
    r = random.Random(a.seed)
    cas = [("réel", reel(r)) for _ in range(a.n)] + [("valeur", texte(valeur(r))) for _ in range(a.n // 2)]
    # Puissances de deux (l'écart au flottant suivant y double : plus court choisi entre deux
    # voisins, relevé par decode_full_json, 2^-24 → 5.960464477539063e-8) et réels f32 écrits en
    # f64 (serde_json : f32 as f64).
    cas += [("2^k", repr(s * 2.0 ** k)) for k in range(-1074, 1024) for s in (1, -1)]
    cas += [("f32", repr(struct.unpack('<f', r.randbytes(4))[0])) for _ in range(a.n // 2)]
    cas = [(f, t) for f, t in cas if t not in ("nan", "inf", "-inf")]
    lines = [f"json {t.encode('utf-8', 'surrogatepass').hex()}" for _, t in cas]
    ro, co = run(a.oracle, lines), run(a.c, lines)
    st = collections.defaultdict(collections.Counter)
    fails = 0
    for (fam, t), x, y in zip(cas, ro, co):
        v = "identique" if x == y else "ÉCART"
        st[fam][v] += 1
        if v == "ÉCART":
            fails += 1
            if fails <= 8:
                dx = bytes.fromhex(x).decode(errors='replace') if x not in ('err', 'skip') else x
                dy = bytes.fromhex(y).decode(errors='replace') if y not in ('err', 'skip') else y
                print(f"[ÉCART] {fam}: {t[:80]!r}\n  rust={dx[:120]!r}\n  c   ={dy[:120]!r}")
    for fam, c in sorted(st.items()):
        print(f"{fam:10} {sum(c.values()):7} cas, {c['identique']:7} identiques, {c['ÉCART']} écarts")
    sys.exit(1 if fails else 0)


if __name__ == "__main__":
    main()
