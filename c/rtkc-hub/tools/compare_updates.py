#!/usr/bin/env python3
"""Comparaison avec l'oracle Rust (étape 3c) :
  - dates de chrono lues par serde (DateTime<Utc> : parse_rfc3339_relaxed) et écrites
    (serde AutoSi, to_rfc3339 Secs, format("%d/%m %H:%M")) : src/chrono.c ;
  - updates::version_ok, updates::assign (plan par lots, aléa par station), updates::sign
    (JSON canonique signé en Ed25519, ring contre OpenSSL) : src/updates.c.

  python3 -I tools/compare_updates.py --oracle …/hub-auth-oracle --c build/mh-auth-cli-san [--n 3000]

Le plan est lu par l'oracle comme un Plan seul (serde_json::from_str) et par le C depuis les
paires d'un objet (flatten de NewRollout) : seuls les messages sont comparés, sans la position
(« at line … column … »), qui n'existe pas dans le flatten.
"""
import argparse
import json
import random
import re
import subprocess
import sys


def hx(s):
    return s.encode().hex()


def run(binary, lines):
    p = subprocess.run([binary], input=("\n".join(lines) + "\n").encode(), capture_output=True, timeout=3600)
    if p.returncode != 0:
        sys.exit(f"{binary} : code {p.returncode}\n{p.stderr.decode(errors='replace')[-3000:]}")
    return p.stdout.decode().split("\n")[:-1]


BLANCS = [' ', '\t', ' ', ' ', '\n', '']


def date(r):
    y = r.choice([r.randint(1970, 2100), r.randint(0, 9999), r.randint(-300000, 300000), 262142, -262143, 262143])
    mo, d = r.randint(0, 13), r.randint(0, 32)
    h, mi, s = r.randint(0, 25), r.randint(0, 61), r.randint(0, 61)
    if r.random() < 0.7:
        mo, d, h, mi, s = r.randint(1, 12), r.randint(1, 28), r.randint(0, 23), r.randint(0, 59), r.randint(0, 59)
    ys = (f'{y:04d}' if 0 <= y <= 9999 and r.random() < 0.8 else
          r.choice([f'+{y}', f'{y}', f'+{y:06d}']) if y >= 0 else f'{y}')
    sep = r.choice(['T', 'T', 't', ' ', 'x', ''])
    frac = r.choice(['', '', '.5', '.123', '.123456', '.123456789', '.1234567891234', '.', '.000', '.999999999'])
    tz = r.choice(['Z', 'Z', 'z', '+00:00', '+02:00', '-05:30', '+0200', '+02', '+24:00', '+23:59', 'UTC', 'utc',
                   '−01:00', '+01 30', '+01:', '+1:00', '+99:00', '+05:70', '', 'GMT'])
    b = lambda: r.choice(BLANCS) if r.random() < 0.15 else ''
    t = f'{b()}{ys}{b()}-{b()}{mo:02d}{b()}-{b()}{d:02d}{sep}{b()}{h:02d}{b()}:{b()}{mi:02d}{b()}:{b()}{s:02d}{frac}{b()}{tz}{b()}'
    if r.random() < 0.1:
        k = r.randint(0, len(t))
        t = t[:k] + r.choice(['', 'é', 'x', '-', ':', '0', '9']) + t[k + 1:]
    if r.random() < 0.05:
        t = t[:r.randint(0, len(t))]
    return t


def version(r):
    parts = [str(r.randint(0, 10 ** r.randint(1, 7))) for _ in range(r.choice([2, 3, 3, 3, 4]))]
    v = '.'.join(parts)
    if r.random() < 0.3:
        v += '-' + r.choice(['rc1', 'beta.2', 'é', '', 'x y', 'a' * r.randint(1, 50)])
    if r.random() < 0.1:
        v = r.choice(['v', ' ', '']) + v + r.choice([' ', '', '.'])
    return v


def plan(r):
    nb = r.choice([0, 1, 2, 3, 4])
    batches = []
    t0 = r.randint(1_700_000_000, 1_900_000_000)
    for i in range(nb):
        t0 += r.choice([0, 3600, 86400, -60]) if i else 0
        b = {'at_utc': f'{__import__("datetime").datetime.fromtimestamp(t0, __import__("datetime").timezone.utc):%Y-%m-%dT%H:%M:%S}'
                       + r.choice(['Z', '.5Z', '.123456789Z', '+02:00'])}
        if r.random() < 0.6:
            b['share'] = r.choice([0.05, 0.3, 0.5, 1, 1.0, 0, -0.1, 1.5, 0.999])
        if r.random() < 0.3:
            b['min'] = r.choice([0, 1, 2, 5, 100, -1, 1.5])
        if r.random() < 0.3:
            b['mountpoints'] = r.sample([f'CT{k:02d}' for k in range(12)] + ['ZZ'], r.randint(0, 4))
        if r.random() < 0.05:
            b['at_utc'] = r.choice([5, None, 'pas une date', '2026-13-01T00:00:00Z'])
        if r.random() < 0.03:
            del b['at_utc']
        batches.append(b if r.random() > 0.03 else [b.get('at_utc', 'x')])
    p = {'batches': batches}
    if r.random() < 0.5:
        p['window_min'] = r.choice([1, 60, 120, 10080, 10081, 0, -5, 1.5])
    if r.random() < 0.5:
        p['jitter_min'] = r.choice([0, 15, 1440, 1441, -1, 7])
    if r.random() < 0.03:
        del p['batches']
    if r.random() < 0.03:
        p['batches'] = r.choice([5, 'x', None, {}])
    return p


def sans_position(t):
    return re.sub(r' at line \d+ column \d+$', '', t)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--oracle', required=True)
    ap.add_argument('--c', required=True)
    ap.add_argument('--n', type=int, default=3000)
    ap.add_argument('--graine', type=int, default=20261120)
    a = ap.parse_args()
    r = random.Random(a.graine)
    lignes = []
    for _ in range(a.n):
        lignes.append('chrono ' + hx(date(r)))
    for t in ['2026-11-20T10:00:00Z', '2026-11-20T23:59:60Z', '2026-11-20T23:59:60.5+01:00', '1969-12-31T23:59:59.999Z',
              '+262142-12-31T23:59:59Z', '-262143-01-01T00:00:00Z', '+262143-01-01T00:00:00Z', '0000-01-01T00:00:00Z',
              '2024-02-29T00:00:00Z', '2023-02-29T00:00:00Z', ' 2026-01-01T00:00:00Z ', '2026-01-01T00:00:00 Z',
              '2026-01-01T00:00:00UTCx', '', 'Z', '2026', '2026-01-01', '2026-01-01T', '2026-01-01T00:00']:
        lignes.append('chrono ' + hx(t))
    for _ in range(a.n // 2):
        lignes.append('verok ' + hx(version(r)))
    for _ in range(a.n // 2):
        mps = r.sample([f'CT{k:02d}' for k in range(12)] + ['AB', 'é', 'CT01'], r.randint(0, 14))
        lignes.append(f'assign {hx(json.dumps(plan(r)))} {hx(chr(10).join(mps))} {r.randint(0, 2**64 - 1)}')
    for _ in range(a.n // 6):
        m = {'edition': 'station', 'version': version(r), 'size': r.randint(0, 2**40), 'sha256': '%064x' % r.getrandbits(256),
             'published_at_utc': '2026-11-20T10:00:00Z', 'hub_instance_id': 'h', 'z': [1, {'b': 'é', 'a': None}],
             'f': r.choice([1.5, 0.1, 1e300, -0.0])}
        lignes.append(f'sign {"%064x" % r.getrandbits(256)} {hx(json.dumps(m, ensure_ascii=False))}')
    o, c = run(a.oracle, lignes), run(a.c, lignes)
    if len(o) != len(c):
        sys.exit(f'réponses : {len(o)} de l\'oracle, {len(c)} du C')
    ecarts = 0
    for ligne, x, y in zip(lignes, o, c):
        if x.startswith('plan ') and y.startswith('plan '):
            x = 'plan ' + sans_position(bytes.fromhex(x[5:]).decode()) if x != 'plan -' else x
            y = 'plan ' + bytes.fromhex(y[5:]).decode() if y != 'plan -' else y
        if x != y:
            ecarts += 1
            if ecarts <= 20:
                cmd = ligne.split(' ')
                print(f'ÉCART {cmd[0]} {bytes.fromhex(cmd[1]).decode(errors="replace")!r}\n  oracle : {x[:300]}\n  C      : {y[:300]}')
    print(f'compare_updates : {len(lignes)} cas, {ecarts} écarts')
    return 1 if ecarts else 0


if __name__ == '__main__':
    sys.exit(main())
