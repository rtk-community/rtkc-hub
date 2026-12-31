#!/usr/bin/env python3
"""Différentiel de gc_decode_full_json (C) contre classify::decode_full_json (oracle Rust,
c_port/oracle) : réponses comparées octet pour octet (texte JSON de serde_json).

Corpus (graine fixe) :
  - trames tirées par le générateur de rtcm-rs (`gen`, tous les messages 1001–1304) ;
  - trames des encodeurs de gnss-codec (`enc` : 1005/1006, 1033, 1230, IGS SSR 4076) ;
  - trames réelles des essais de gnss-codec (ssr.rs) et, avec --fichiers, des enregistrements
    RTCM publics (découpés en trames) ;
  - trames altérées : bits inversés (CRC recalculé ou non), charge tronquée ou allongée,
    numéro de message changé, charge tirée au hasard pour chaque message, en-têtes IGS SSR
    tirés au hasard, trames courtes, octet de tête faux, octets en trop.

    python3 -I c_port/tools/compare_full.py --oracle …/gnss-codec-oracle --c …/gc-full-cli \
        [--n 20000] [--graine 2026] [--fichiers a.rtcm3 …]
"""
import argparse
import random
import re
import subprocess
import sys
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
import corpus_igs_norme as igs  # noqa: E402


def crc24q(d):
    crc = 0
    for b in d:
        crc ^= b << 16
        for _ in range(8):
            crc <<= 1
            if crc & 0x1000000:
                crc ^= 0x1864CFB
    return crc & 0xFFFFFF


def trame(payload):
    p = bytes(payload[:1023])
    t = bytes([0xD3, len(p) >> 8, len(p) & 0xFF]) + p
    c = crc24q(t)
    return t + bytes([c >> 16, (c >> 8) & 0xFF, c & 0xFF])


def preparer_igs(t):
    """Trame comparable et réponse attendue pour les contrôles ajoutés à l'inspecteur C."""
    if len(t) < 8 or int.from_bytes(t[3:5], 'big') >> 4 != 4076:
        return t, t, None
    n = ((t[1] & 3) << 8) | t[2]
    fin = n + 3
    if t[0] != 0xD3:
        return t, t, '{"error":"NotValid"}'
    if len(t) < fin + 3:
        return t, t, '{"error":"Incomplete"}'
    if int.from_bytes(t[fin:fin + 3], 'big') != crc24q(t[:fin]):
        return t, t, '{"error":"NotValid"}'
    p = t[3:fin]
    if n < 6:
        return t, t, '{"Unsupported":4076}'
    # En-tête standard et CRC recalculé après transposition du bit de repère des orbites.
    norme = trame(igs.charge(p))
    version = p[1] >> 1 & 7
    epoque = int.from_bytes(p[2:6], 'big') >> 5 & 0xFFFFF
    attendu = '{"Unsupported":4076}' if version == 7 or epoque > 604799 else None
    return t[:fin + 3], norme, attendu


def decouper(data):
    """Trames RTCM3 valides d'un enregistrement (comme un Framer simple)."""
    out = []
    i = 0
    while i + 6 <= len(data):
        if data[i] != 0xD3:
            i += 1
            continue
        n = ((data[i + 1] & 3) << 8) | data[i + 2]
        if i + n + 6 > len(data):
            break
        t = data[i:i + n + 6]
        if crc24q(t[:n + 3]) == int.from_bytes(t[n + 3:], 'big'):
            out.append(bytes(t))
            i += n + 6
        else:
            i += 1
    return out


def essais_gnss_codec():
    src = (ICI.parent.parent / 'crates' / 'gnss-codec' / 'src' / 'ssr.rs').read_text()
    return [bytes.fromhex(h) for h in re.findall(r'"(d3[0-9a-f]{10,})"', src)]


def demander(prog, lignes):
    r = subprocess.run([prog], input=('\n'.join(lignes) + '\n').encode(), capture_output=True, timeout=3600)
    if r.returncode != 0:
        sys.exit(f'{prog} : code {r.returncode}\n{r.stderr.decode(errors="replace")[-2000:]}')
    return r.stdout.decode().split('\n')[:len(lignes)]


NUMS = [1001, 1002, 1003, 1004, 1005, 1006, 1007, 1008, 1009, 1010, 1011, 1012, 1013, 1014, 1015,
        1016, 1017, 1019, 1020, 1021, 1022, 1023, 1024, 1025, 1026, 1027, 1029, 1030, 1031, 1032,
        1033, 1034, 1035, 1037, 1038, 1039, 1041, 1042, 1044, 1045, 1046, 1057, 1058, 1059, 1060,
        1061, 1062, 1063, 1064, 1065, 1066, 1067, 1068, 1071, 1072, 1073, 1074, 1075, 1076, 1077,
        1081, 1082, 1083, 1084, 1085, 1086, 1087, 1091, 1092, 1093, 1094, 1095, 1096, 1097, 1101,
        1102, 1103, 1104, 1105, 1106, 1107, 1111, 1112, 1113, 1114, 1115, 1116, 1117, 1121, 1122,
        1123, 1124, 1125, 1126, 1127, 1131, 1132, 1133, 1134, 1135, 1136, 1137, 1230, 1300, 1301,
        1302, 1303, 1304]


def alterees(base, rnd, n):
    out = []
    for _ in range(n):
        t = bytearray(rnd.choice(base))
        p = bytearray(t[3:-3])
        k = rnd.randrange(12)
        if k == 0 and p:  # bits inversés, CRC recalculé
            for _ in range(rnd.randint(1, 6)):
                i = rnd.randrange(len(p) * 8)
                p[i // 8] ^= 0x80 >> (i % 8)
            out.append(trame(p))
        elif k == 1:  # charge tronquée
            out.append(trame(p[:rnd.randrange(len(p) + 1)]))
        elif k == 2:  # charge allongée
            out.append(trame(p + bytes(rnd.randrange(256) for _ in range(rnd.randint(1, 40)))))
        elif k == 3 and len(p) >= 2:  # autre numéro de message, même corps
            m = rnd.choice(NUMS + [4076, 4072, 1018, 1028, 0, 4095, 1240, 1264])
            p[0] = m >> 4
            p[1] = ((m & 15) << 4) | (p[1] & 15)
            out.append(trame(p))
        elif k == 4:  # charge au hasard pour un message connu
            m = rnd.choice(NUMS)
            q = bytearray(rnd.randrange(256) for _ in range(rnd.choice([2, 5, 10, 20, 40, 80, 200, 600, 1023])))
            if len(q) < 2:
                q = bytearray(2)
            q[0] = m >> 4
            q[1] = ((m & 15) << 4) | (q[1] & 15)
            out.append(trame(q))
        elif k == 5:  # CRC faux
            t[-1] ^= 1 << rnd.randrange(8)
            out.append(bytes(t))
        elif k == 6:  # trame coupée (longueur annoncée plus grande)
            out.append(bytes(t[:rnd.randrange(len(t))]))
        elif k == 7:  # octets en trop après la trame
            out.append(bytes(t) + bytes(rnd.randrange(256) for _ in range(rnd.randint(1, 8))))
        elif k == 8:  # octet de tête faux
            t[0] = rnd.randrange(256)
            out.append(bytes(t))
        elif k == 9:  # IGS SSR : en-tête au hasard (version, sous-type), reste tiré au hasard
            nb = rnd.randint(2, 30) * 8
            st = rnd.choice([21, 22, 23, 24, 25, 26, 27, 41, 45, 63, 81, 101, 121, 127, 201, 0, 20, 28, 140,
                             rnd.randrange(256)])
            bits = (4076 << (nb - 12)) | (rnd.randrange(8) << (nb - 15)) | ((st << (nb - 23)) if nb >= 23 else 0)
            bits |= rnd.getrandbits(max(nb - 23, 0))
            q = bits.to_bytes(nb // 8, 'big')
            out.append(trame(q) if rnd.random() < 0.8 else bytes([0xD3, 0, len(q)]) + q + b'\0\0\0')
        elif k == 10:  # trames courtes et bords
            out.append(bytes(rnd.randrange(256) for _ in range(rnd.randint(0, 9))))
        else:  # suites de champs plus longs : MSM aux masques pleins
            m = rnd.choice([1074, 1077, 1084, 1087, 1094, 1097, 1124, 1127, 1075, 1085, 1071])
            q = bytearray(rnd.randrange(256) for _ in range(rnd.randrange(20, 1023)))
            q[0] = m >> 4
            q[1] = ((m & 15) << 4) | (q[1] & 15)
            out.append(trame(q))
    return out


def biais_ssr(rnd):
    """1059 / 1065 aux bords de la capacité de rtcm-rs (390 biais : au-delà, le Rust panique)."""
    out = []
    for m, satbits, sigs in ((1059, 6, [0, 1, 2, 5, 6, 7, 8, 9, 10, 11, 14, 15]), (1065, 5, [0, 1, 2, 3])):
        for total in (1, 389, 390, 391, 400):
            bits = [(m, 12), (rnd.getrandbits(20 if m == 1059 else 17), 20 if m == 1059 else 17),
                    (rnd.getrandbits(4), 4), (1, 1), (rnd.getrandbits(4), 4), (rnd.getrandbits(16), 16),
                    (rnd.getrandbits(4), 4)]
            nsat = (total + 30) // 31
            bits.append((nsat, 6))
            reste = total
            for s in range(nsat):
                nb = min(31, reste)
                reste -= nb
                bits += [(s + 1, satbits), (nb, 5)]
                for _ in range(nb):
                    bits += [(rnd.choice(sigs), 5), (rnd.getrandbits(14), 14)]
            if m == 1065:
                bits[1] = (rnd.getrandbits(17), 17)
            v = 0
            nb = 0
            for x, w in bits:
                v = (v << w) | (x & ((1 << w) - 1))
                nb += w
            pad = (-nb) % 8
            q = (v << pad).to_bytes((nb + pad) // 8, 'big')
            if len(q) <= 1023:
                out.append(trame(q))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--oracle', required=True)
    ap.add_argument('--c', required=True)
    ap.add_argument('--n', type=int, default=20000)
    ap.add_argument('--graine', type=int, default=2026)
    ap.add_argument('--fichiers', nargs='*', default=[])
    ap.add_argument('--corpus', nargs='*', default=[], help='dossiers de fuzzing (un fichier = une trame)')
    a = ap.parse_args()
    rnd = random.Random(a.graine)
    familles = {}
    gen = demander(a.oracle, [f'gen {a.graine + i} {a.n // 20}' for i in range(20)])
    familles['générateur de rtcm-rs'] = [bytes.fromhex(h) for l in gen for h in l.split()]
    enc = demander(a.oracle, [f'enc {a.graine + i} {a.n // 40}' for i in range(10)])
    familles['encodeurs de gnss-codec'] = [bytes.fromhex(h) for l in enc for h in l.split()]
    familles['essais de gnss-codec'] = essais_gnss_codec()
    reelles = []
    for f in a.fichiers:
        reelles += decouper(Path(f).read_bytes())
    if reelles:
        familles['enregistrements réels'] = reelles
    familles['biais SSR aux bords de la capacité'] = biais_ssr(rnd)
    base = [t for v in familles.values() for t in v]
    familles['altérées'] = alterees(base, rnd, a.n * 2)
    corpus = []
    for d in a.corpus:
        for f in sorted(Path(d).glob('*')):
            if f.is_file() and f.stat().st_size <= 4096:
                corpus.append(f.read_bytes())
    if corpus:
        familles['corpus de fuzzing'] = corpus
    total = ecarts = paniques = transposees = 0
    for nom, trames in familles.items():
        couples = [preparer_igs(t) for t in trames]
        ro = demander(a.oracle, [f'full {t.hex()}' for t, _, _ in couples])
        transposees += sum(t != c for t, c, _ in couples)
        rc = demander(a.c, [f'full {t.hex()}' for _, t, _ in couples])
        e = 0
        types = {}
        for t, x, y, (_, _, attendu) in zip(trames, ro, rc, couples):
            if attendu is not None:
                x = attendu
            m = re.match(r'\{"(\w+)"', x)
            types[m.group(1) if m else x[:20]] = types.get(m.group(1) if m else x[:20], 0) + 1
            if x == 'panic':
                paniques += 1
            if x != y:
                e += 1
                if e <= 5:
                    print(f'  ÉCART {nom} : {t.hex()}\n    Rust {x[:400]}\n    C    {y[:400]}')
        total += len(trames)
        ecarts += e
        print(f'{nom} : {len(trames)} trames, {e} écart(s) ; {len(types)} formes '
              f'({", ".join(f"{k} {v}" for k, v in sorted(types.items(), key=lambda kv: -kv[1])[:6])}…)')
    print(f'decode_full_json : {total} cas, {ecarts} écart(s), dont {paniques} paniques du Rust reconnues par le C, '
          f'{transposees} trames IGS SSR mises à la norme')
    sys.exit(1 if ecarts else 0)


if __name__ == '__main__':
    main()
