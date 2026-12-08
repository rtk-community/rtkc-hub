#!/usr/bin/env python3
"""Comparaison de l'évaluation des rovers (crates/hub/src/rovers.rs, oracle Rust) et de
src/rovers.c : pistes GGA tirées au hasard (statique, piéton, engin agricole, véhicule, drone,
GGA figée, sauts, trous, dates qui reculent, champs absents), compteurs du caster, classement à
chaque tour, état complet de la piste (réels comparés au bit), signalements (message et détails
JSON au caractère près), logiciel d'après le User-Agent, heure UTC de la GGA.

  python3 -I tools/compare_rovers.py --oracle …/hub-auth-oracle --c build/mh-auth-cli-san [--n 400]

Seul écart admis : parse_utc sur un texte dont l'octet 2 ou 4 coupe un caractère UTF-8 (le Rust
panique, le C répond « pas d'heure »).
"""
import argparse
import math
import random
import struct
import subprocess
import sys


def fb(v):
    return '-' if v is None else struct.pack('>d', v).hex()


def hx(s):
    return s.encode().hex()


def run(binary, lines):
    p = subprocess.run([binary], input=("\n".join(lines) + "\n").encode(), capture_output=True, timeout=3600)
    if p.returncode != 0:
        sys.exit(f"{binary} : code {p.returncode}\n{p.stderr.decode(errors='replace')[-3000:]}")
    return p.stdout.decode().split("\n")[:-1]


LAT0, LON0 = 45.0, 4.0


def at(t_s, east, north):
    lat = LAT0 + north / 111_195.0
    lon = LON0 + east / (111_195.0 * math.cos(math.radians(LAT0)))
    return lat, lon


def f32(x):
    """Position publiée par le caster en flottant 32 bits."""
    return struct.unpack('f', struct.pack('f', x))[0]


def piste(r):
    kind = r.choice(['statique', 'pieton', 'agricole', 'vehicule', 'drone', 'figee', 'sauts', 'hasard', 'identique'])
    n = r.randint(0, 160)
    t = r.randint(0, 10**12)
    started = t - r.randint(0, 100_000)
    pts = []
    x = y = 0.0
    alt = r.uniform(-50, 2000)
    q0 = r.choice([1, 2, 4, 5, 4, 4, 0, 6])
    utc0 = r.uniform(0, 86000)
    for i in range(n):
        dt = r.choice([1000, 2000, 5000, 5000, 5000, 10000]) if r.random() > 0.03 else r.choice([0, -3000, 70_000, 700_000])
        t += dt
        if kind == 'statique':
            x, y = r.uniform(-0.3, 0.3), r.uniform(-0.3, 0.3)
        elif kind == 'pieton':
            x += 1.2 * dt / 1000 + r.uniform(-0.2, 0.2)
        elif kind == 'agricole':
            x += (1 if (i // 20) % 2 == 0 else -1) * 2.5 * dt / 1000
            if i % 20 == 0:
                y += 6
        elif kind == 'vehicule':
            x += 15 * dt / 1000
        elif kind == 'drone':
            x += dt / 1000
            alt += 2 * dt / 1000
        elif kind == 'sauts':
            if r.random() < 0.1:
                x += r.choice([50_000, -80_000, 2000])
        elif kind == 'hasard':
            x += r.uniform(-30, 30)
            y += r.uniform(-30, 30)
            alt += r.uniform(-5, 5)
        lat, lon = at(t / 1000, x, y)
        if kind != 'identique':
            lat, lon = f32(lat), f32(lon)
        else:
            lat, lon = 45.5, 4.25
        q = q0 if r.random() > 0.15 else r.choice([1, 2, 4, 5, 0, 7, -1])
        utc = None if r.random() < 0.1 else (utc0 if kind == 'figee' else (utc0 + t / 1000) % 86400)
        pts.append((t, lat, lon, None if r.random() < 0.1 else alt + r.uniform(-0.05, 0.05), q,
                    None if r.random() < 0.2 else r.randint(0, 40), None if r.random() < 0.2 else r.uniform(0.4, 9),
                    None if r.random() < 0.3 else r.uniform(0, 30), utc))
    return started, pts, r.choice([None, 'agricole', 'drone'])


def textes_utc(r):
    v = ['123519.00', '1235', '993519', '000000', '235960.99', '235961', '-10000', '+1+1+1', '12a519',
         'inf000', '1e1000', '12345', '123456', 'é23456', '1é3456', '12€456', '1234€6', '123456é', '12 34 56',
         'NaN000', '0x1000', '1_2345']
    for _ in range(300):
        v.append(''.join(r.choice('0123456789.+-eE é') for _ in range(r.randint(0, 12))))
    return v


def agents(r):
    v = [None, '', '   ', 'NTRIP AgOpenGPS/5.8', 'NTRIP RTKLIB/demo5', 'NTRIP JaneClient/2.1', 'Ntrip x', 'NTRIP ',
         'NTRIP /1.0', 'Mission Planner', 'PX4 autopilot', 'emlid reach', 'REACHVIEW', 'u-blox', 'BKG Ntrip Client',
         'bnc', 'RtkcHub/1.0', 'NTRIP ' + 'é' * 60, 'x' * 100, ' NTRIP Foo/1 ', 'NTRIP\tFoo',
         'ntrip Foo/1', 'Truc Machin/1', '/x', 'ÀGOPENGPS', 'AgOpenGPS', 'agio']
    for _ in range(200):
        v.append(''.join(r.choice(['a', 'B', ' ', '/', 'NTRIP ', 'rtk', 'lib', 'é', ' ', '😀', 'Ntrip ']) for _ in range(r.randint(1, 30))))
    return v


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--oracle', required=True)
    ap.add_argument('--c', required=True)
    ap.add_argument('--n', type=int, default=400)
    ap.add_argument('--seed', type=int, default=1)
    a = ap.parse_args()
    r = random.Random(a.seed)
    lines = []
    for ua in agents(r):
        lines.append('rvsoft ' + ('-' if ua is None else hx(ua)))
    for u in textes_utc(r):
        lines.append('rvutc ' + hx(u))
    for _ in range(a.n):
        started, pts, hint = piste(r)
        lines.append(f'rvnew {started}')
        now = started
        cnt = bad = 0
        for (t, lat, lon, alt, q, ns, hd, da, utc) in pts:
            now = max(now, t) + r.randint(0, 3000)
            if r.random() < 0.2:
                bad += r.randint(0, 6)
            cnt += 1
            lines.append(f'rvcount {now} {cnt} {bad}')
            lines.append(f'rvpush {t} {fb(lat)} {fb(lon)} {fb(alt)} {q} {"-" if ns is None else ns} {fb(hd)} {fb(da)} {fb(utc)}')
            if r.random() < 0.5:
                lines.append(f'rvclass {now} {hint or "-"}')
            if r.random() < 0.15:
                lines.append('rvstate')
            if r.random() < 0.15:
                d = r.choice([None, r.uniform(0, 120), 50.0, 50.000001])
                lines.append(f'rvflags {now} {r.choice("01")} {fb(d)} {r.choice([50.0, 20.0, 0.0])!r}')
        lines.append(f'rvclass {now + 5000} {hint or "-"}')
        lines.append('rvstate')
        lines.append(f'rvflags {now + r.randint(0, 100_000)} {r.choice("01")} {fb(r.uniform(0, 200))} 50.0')
        # session sans GGA : gga_absente
        lines.append(f'rvnew {now}')
        lines.append(f'rvcount {now + 31_000} 0 {r.randint(0, 9)}')
        lines.append(f'rvflags {now + r.randint(0, 60_000)} 1 - 50.0')
        lines.append('rvstate')
    ro = run(a.oracle, lines)
    co = run(a.c, lines)
    if len(ro) != len(co):
        sys.exit(f'nombre de réponses : {len(ro)} (Rust) ≠ {len(co)} (C)')
    ecarts = admis = 0
    par = {}
    for l, x, y in zip(lines, ro, co):
        cmd = l.split(' ', 1)[0]
        par[cmd] = par.get(cmd, 0) + 1
        if x == y:
            continue
        if cmd == 'rvutc' and x == 'panic' and y == '-':
            admis += 1
            continue
        ecarts += 1
        if ecarts <= 10:
            print(f'ÉCART {l[:200]}\n  Rust : {x[:600]}\n  C    : {y[:600]}')
    print(f'compare_rovers : {len(lines)} cas ({", ".join(f"{k} {v}" for k, v in sorted(par.items()))}), '
          f'{ecarts} écart(s), {admis} cas admis (panique du Rust)')
    sys.exit(1 if ecarts else 0)


if __name__ == '__main__':
    main()
