#!/usr/bin/env python3
"""Comparaison avec l'oracle Rust (étape 3d) : règles de la surveillance automatique
(watch::diagnose : verdict, confiance, résumé ; Evidence écrite comme serde_json::to_value) et
rapprochement de l'agent réseau (fleet::correlate, describe : modes communs, StationAgents),
contre src/watch.c et src/fleet.c.

  python3 -I tools/compare_watch.py --oracle …/hub-auth-oracle --c build/mh-auth-cli-san [--n 6000]
"""
import argparse
import json
import random
import subprocess
import sys


def opt(r, choix):
    return None if r.random() < 0.3 else r.choice(choix)


def reel(r):
    return r.choice([0.0, -0.0, 0.001, 0.0049, 0.005, 0.01, 0.0125, 0.025, 0.05, 0.0625, 0.1, 0.125, 0.19, 0.2,
                     0.2001, 0.25, 0.5, 0.55, 0.6, 0.7, 0.8, 0.9999, 1.0, 2.5, 3.0, 7.5, 8.0, 12.5, 20.0, 22.0,
                     299.5, 499.5, 500.0, 600.0, 600.5, 1999.5, 2000.0, 2000.5, 3599.0, 3600.0, 86399.0, 86400.0,
                     1e6, 1e-7, 0.30000000000000004, 1 / 3, 2 / 3, 123.4567890123,
                     r.uniform(-1, 1), r.uniform(0, 0.3), r.uniform(0, 3000), r.uniform(0, 200000),
                     -r.uniform(0, 1), r.randint(0, 40) + 0.5, r.randint(0, 40)])


def evidence(r):
    e = {}
    for k in ('ppp_dh_med', 'ppp_du_med', 'ppp_off_ratio', 'ppp_dh_prev', 'pos1005_dev_m', 'latency_ms',
              'latency_ms_24h', 'crc_ratio', 'epoch_gap_ratio', 'sats', 'sats_24h', 'silent_s'):
        v = None if r.random() < 0.35 else reel(r)
        if r.random() < 0.05:
            v = r.randint(0, 3000)  # entier JSON : as_f64
        e[k] = v
    e['ppp_n'] = r.choice([0, 1, 2, 3, 4, 10, 40, -1])
    e['reconnects_1h'] = r.choice([0, 1, 2, 3, 4, 5, 9])
    e['pos_source'] = r.choice(['', 'ppp', 'rtk', 'réseau', 'x'])
    e['state'] = r.choice(['active', 'degraded', 'quarantine'])
    e['origin'] = r.choice(['local', 'proxy', 'é"\\\n'])
    return e


def config(r):
    return {'enabled': True, 'move_warn_m': r.choice([0.05, 0.02, 0.1, 0.5, 0.0]),
            'move_crit_m': r.choice([0.2, 0.1, 0.05, 1.0]), 'sustain_min': r.choice([10, 1, 60]),
            'auto_degrade': r.random() < 0.5, 'auto_quarantine': r.random() < 0.5, 'auto_restore': True,
            'notify_owner': r.random() < 0.5, 'auto_correct': r.random() < 0.5,
            'correct_after_h': r.choice([6.0, 0.5, 24.0])}


FAMILLES = ['signal.cn0', 'signal.sats', 'signal.sys:R', 'signal.sys:G', 'signal.sys:X', 'signal.sys', 'signal.sys:',
            'signal.band:L5', 'signal.band', 'flux.caster', 'flux.caster_refused', 'flux.internet', 'flux.receiver',
            'flux.latency', 'materiel.power', 'materiel.temp', 'materiel.equipment', 'position', 'hub.silent',
            'autre:chose', 'é:è', '', 'x' * 64, 'y' * 65, 'a:b:c', 'signal.sys:é', 'signal.band:',
            'hub.silent:extra']
VERDICTS = ['ok', 'moved', 'network', 'equipment', 'silent', 'unknown']


def flotte(r):
    n = r.choice([0, 1, 2, 3, 5, 10])
    mps = [f'B{k:02d}' for k in range(12)] + ['Zé', 'a', 'A']
    w = []
    for mp in r.sample(mps, min(n, len(mps))):
        ev = r.choice([None, {}, {'sats': reel(r), 'sats_24h': reel(r)}, {'sats': 3, 'sats_24h': 22},
                       {'sats': 10.0, 'sats_24h': 20.0}, {'sats': 'x'}, [1, 2]])
        w.append([mp, r.choice(VERDICTS), ev])
    s = []
    for mp in r.sample(mps, min(r.choice([0, 1, 2, 4, 8]), len(mps))):
        diags = [r.choice([{'class': 'x', 'family': r.choice(FAMILLES), 'level': 'warning', 'n': r.randint(0, 9)},
                           {'family': 3}, 'texte', {'family': r.choice(FAMILLES), 'v': [1.5, None]}, {}])
                 for _ in range(r.choice([0, 1, 2, 3]))]
        a = r.choice([{'v': 1, 'diagnoses': diags, 'learning_ratio': r.choice([0.25, 1, None, 'x', 0.1])},
                      {'diagnoses': diags}, None, {'diagnoses': 'x'}, [diags]])
        s.append([mp, a])
    return {'w': w, 's': s}


def run(binary, lines):
    p = subprocess.run([binary], input=("\n".join(lines) + "\n").encode(), capture_output=True, timeout=3600)
    if p.returncode != 0:
        sys.exit(f"{binary} : code {p.returncode}\n{p.stderr.decode(errors='replace')[-3000:]}")
    return p.stdout.decode().split("\n")[:len(lines)]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--oracle', required=True)
    ap.add_argument('--c', required=True)
    ap.add_argument('--n', type=int, default=6000)
    ap.add_argument('--graine', type=int, default=3)
    a = ap.parse_args()
    r = random.Random(a.graine)
    lignes = []
    for _ in range(a.n):
        v = {'e': evidence(r), 'c': config(r), 's': r.choice([0.0, 300.0, 600.0, 900.0, 3600.0])}
        lignes.append('diag ' + json.dumps(v, ensure_ascii=False).encode().hex())
    for _ in range(a.n):
        lignes.append('fleet ' + json.dumps(flotte(r), ensure_ascii=False).encode().hex())
    o = run(a.oracle, lignes)
    c = run(a.c, lignes)
    ecarts = 0
    verdicts = {}
    communs = 0
    for l, x, y in zip(lignes, o, c):
        if l.startswith('diag'):
            v = x.split(' ')[0]
            verdicts[v] = verdicts.get(v, 0) + 1
        elif x not in ('skip', 'err'):
            communs += json.loads(bytes.fromhex(x))['events'] != []
        if x == 'skip':
            print('cas refusé par l\'oracle :', bytes.fromhex(l.split(' ')[1]).decode()[:200])
            ecarts += 1
            continue
        if x != y:
            ecarts += 1
            if ecarts <= 10:
                print('ÉCART', bytes.fromhex(l.split(' ')[1]).decode()[:600])
                for z in (x, y):
                    parts = z.split(' ')
                    print('  ', ' | '.join(bytes.fromhex(p).decode(errors='replace') if len(p) > 20 else p
                                         for p in parts)[:1200])
    print(f'compare_watch : {len(lignes)} cas ({verdicts} ; {communs} rapprochements avec mode commun), '
          f'{ecarts} écart(s)')
    sys.exit(1 if ecarts else 0)


if __name__ == '__main__':
    main()
