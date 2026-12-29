#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Exemples de diagnostic du moteur (crates/gnss-engine/examples) : le vrai exemple Rust contre son
port C (exemples/*.c), au bit près. Graine fixe.

- diag_ar : PPP sur des jeux RINEX, SP3, CLK et BIA du vrai `gnss-sim files` (durées, cadences,
  graines, positions tirées) et des ANTEX tirés ; réglages par l'environnement (SYS, BANDS2, TOL,
  MAXVAR, MINARC, ANT, NOPB, NOAR, justes ou fautifs) et pas d'affichage (justes, nul, fautifs,
  très grands) ; fichiers absents, vides, échangés ou abîmés ; arguments manquants.
- diag_base_nulle : paires RTCM 3 du vrai `gnss-sim files` (même graine, récepteurs différents ;
  lignes de base nulles ou courtes, VRAI donné), position x,y,z (juste, décalée, fautive) et
  instant unix ; réglages par l'environnement (SYS, Q, N, DEBUT, AMB, T_REF, REPRISE, VRAI, MINARC,
  MAXVAR, RATIO, PMIN, RAPPORT, CORR, SIGMA_CODE, ZTD_MIN, justes ou fautifs) ; fichiers absents,
  vides ou d'un autre format ; arguments manquants. Avec AMB, le Rust parcourt une HashMap avant un
  tri stable : à égalité d'élévation, son ordre change d'un lancement à l'autre. Le Rust est donc
  lancé deux fois avec AMB ; si ses deux sorties diffèrent, le cas est compté « non comparable »
  (jamais compté juste) ; sinon le C doit donner les mêmes octets.

Comparés : sortie standard, sortie d'erreur (numéro du fil de la panique masqué) et code de sortie.

    python3 -I tools/compare_diag.py --gnss-sim …/hub-gnss-oracle --ar-rust …/diag_ar \\
      --ar-c build/ex-diag-ar-san --bn-rust …/diag_base_nulle --bn-c build/ex-diag-base-nulle-san

Sortie du Rust (étape 6) : avec --gel, les jeux viennent de mh-gnss-sim (port C de gnss-sim, au
bit près : make compare-gnss-sim) et le côté Rust de chaque cas (code, sortie, erreurs ; les deux
lancements avec AMB) vient du gel (tools/rust_fige.py) : enregistré avec les exemples Rust
(RUST_FIGE_ENREGISTRER=1), rejoué sans eux. La clé d'un cas porte ses arguments, son
environnement et l'empreinte des fichiers qu'il cite ; le dossier temporaire du passage est
remplacé par « <racine> » des deux côtés.
"""
import argparse
import concurrent.futures
import os
import random
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
import compare_ginan as cgi  # noqa: E402
from compare_gnss_sim import entrees_du_releve  # noqa: E402
from rust_fige import Gel, cle_de, forme, taille  # noqa: E402

VARS = ('SYS', 'BANDS2', 'TOL', 'MAXVAR', 'MINARC', 'ANT', 'NOPB', 'NOAR', 'RUST_BACKTRACE', 'Q', 'N',
        'DEBUT', 'AMB', 'T_REF', 'REPRISE', 'VRAI', 'RATIO', 'PMIN', 'RAPPORT', 'CORR', 'SIGMA_CODE',
        'ZTD_MIN')
DEPART = 1793440800  # début des simulations `files` (2026-10-31 10:00 UTC)
PANIQUE = re.compile(r"thread 'main' \(\d+\) panicked")


def lancer(prog, args, env_plus, vg, delai):
    env = {k: v for k, v in os.environ.items()
           if k not in VARS}
    env.update(env_plus)
    try:
        p = subprocess.run(vg + [prog] + args, capture_output=True, env=env, timeout=delai)
    except subprocess.TimeoutExpired:
        return ('trop long', b'', b'')
    err = PANIQUE.sub("thread 'main' (N) panicked", p.stderr.decode('utf-8', 'surrogateescape'))
    if vg:
        err = '\n'.join(x for x in err.split('\n') if not re.match(r'^==\d+== ', x))
    return (p.returncode, p.stdout, err)


def jeux(gs, racine, rnd, n):
    """Jeux du vrai gnss-sim files : (dossier, nombre d'époques)."""
    out = []
    for k in range(n):
        d = racine / f'jeu{k}'
        duree = rnd.choice([600, 1200, 1800, 3600])
        inter = rnd.choice([1, 5, 10, 30])
        graine = rnd.randint(1, 50)
        opts = []
        if rnd.random() < 0.5:
            opts += [f'lat={rnd.uniform(-60, 60):.4f}', f'lon={rnd.uniform(-170, 170):.4f}']
        subprocess.run([str(gs), 'files', str(d), str(duree), str(inter), str(graine)] + opts,
                       check=True, capture_output=True)
        out.append(d)
    return out


def tirer_env(rnd, atx_noms):
    env = {}
    if rnd.random() < 0.3:
        env['SYS'] = rnd.choice(['G', 'E', 'GE', 'R', ''])
    if rnd.random() < 0.3:
        env['BANDS2'] = rnd.choice(['1', ''])
    for k, f in (('TOL', lambda: rnd.choice(['0.2', '0.35', '1', '0'])),
                 ('MAXVAR', lambda: rnd.choice(['0.5', '1', '4', '1e-3'])),
                 ('MINARC', lambda: rnd.choice(['0', '3', '10', '2.7', '-4', '1e12']))):
        if rnd.random() < 0.25:
            env[k] = f()
    if rnd.random() < 0.08:
        env[rnd.choice(['TOL', 'MAXVAR', 'MINARC'])] = rnd.choice(['x', '', '1,5', 'nan'])
    if rnd.random() < 0.3:
        env['ANT'] = rnd.choice(atx_noms + ['INCONNUE', ''])
    if rnd.random() < 0.2:
        env['NOPB'] = '1'
    if rnd.random() < 0.2:
        env['NOAR'] = '1'
    return env


def cas_ar(rnd, js, atx, atx_noms, vide):
    j = rnd.choice(js)
    f = [str(j / 'sim.obs'), str(j / 'sim.nav'), str(j / 'sim.sp3'), str(j / 'sim.clk'), str(j / 'sim.bia'),
         rnd.choice(atx)]
    k = rnd.random()
    if k < 0.08:  # fichier absent, vide, échangé ou abîmé
        i = rnd.randrange(6)
        f[i] = rnd.choice([str(vide), str(j / 'absent'), str(j / 'sim.rtcm'), str(j / 'truth.json'), f[(i + 1) % 6]])
    args = f
    k = rnd.random()
    if k < 0.75:
        args.append(rnd.choice(['1', '2', '3', '5', '7', '10', '30', '1000']))
    elif k < 0.85:
        args.append(rnd.choice(['0', '', 'x', '-1', '+4', '18446744073709551616', '99999999999999999999x', ' 3']))
    elif k < 0.9:
        args = args[:rnd.randrange(7)]
    return args, tirer_env(rnd, atx_noms)


def paires(gs, racine, rnd, n):
    """Paires (base, rover, ecef base, ecef rover) du vrai gnss-sim files."""
    import json
    out = []
    for k in range(n):
        duree = rnd.choice([300, 600, 1200, 1800, 2400])
        inter = rnd.choice([1, 1, 2, 5, 30])
        graine = rnd.randint(1, 50)
        lat, lon = rnd.uniform(-60, 60), rnd.uniform(-170, 170)
        dl = 0.0 if rnd.random() < 0.5 else rnd.uniform(-0.01, 0.01)
        d = []
        for j, (la, rs) in enumerate(((lat, rnd.randint(1, 99)), (lat + dl, rnd.randint(100, 199)))):
            dd = racine / f'paire{k}-{j}'
            subprocess.run([str(gs), 'files', str(dd), str(duree), str(inter), str(graine),
                            f'lat={la:.6f}', f'lon={lon:.6f}', f'rcv_seed={rs}'], check=True, capture_output=True)
            d.append(dd)
        e = [json.loads((x / 'truth.json').read_text())['ecef'] for x in d]
        out.append((d[0], d[1], e[0], e[1]))
    return out


def pos(e):
    return ','.join(repr(float(x)) for x in e)


def cas_bn(rnd, ps, vide):
    b, r, eb, er = rnd.choice(ps)
    f = [str(b / 'sim.rtcm'), str(r / 'sim.rtcm')]
    if rnd.random() < 0.1:
        f = f[::-1]
    if rnd.random() < 0.06:
        f[rnd.randrange(2)] = rnd.choice([str(vide), str(b / 'absent'), str(b / 'sim.obs'), str(b / 'truth.json')])
    k = rnd.random()
    if k < 0.75:
        x = pos(eb)
    elif k < 0.88:
        x = pos([v + rnd.uniform(-3, 3) for v in eb])
    else:
        x = rnd.choice(['1,2', '1,2,3,4', 'a,b,c', '', ' 4e6 , 3e5 ,4e6', '1,,3', 'nan,0,0', ','])
    k = rnd.random()
    if k < 0.85:
        u = str(DEPART + rnd.choice([0, 0, 0, 600, -86400, 7 * 86400]))
    else:
        u = rnd.choice(['x', '', '1.5e9', 'inf', '-0', str(DEPART) + '.25', 'NaN'])
    args = f + [x, u]
    if rnd.random() < 0.05:
        args = args[:rnd.randrange(5)]
    env = {}
    if eb != er and rnd.random() < 0.8:
        env['VRAI'] = pos(er)
    elif rnd.random() < 0.05:
        env['VRAI'] = rnd.choice(['1,2', pos(eb), 'x'])
    if rnd.random() < 0.3:
        env['SYS'] = rnd.choice(['G', 'E', 'GE', 'R', 'GRE', ''])
    choix = {'Q': ['0', '1e-4', '0.01', '1'], 'N': ['0', '5', '40', '1e9', '-3'], 'DEBUT': ['0', '10', '100', '5000'],
             'T_REF': ['0', '30', '200', '1800', '1e9'], 'REPRISE': ['0', '1', '20', '60', '300'],
             'MINARC': ['0', '3', '10'], 'MAXVAR': ['0.5', '1', '4'], 'RATIO': ['1', '3', '1e12'],
             'PMIN': ['0', '0.9', '0.999'], 'RAPPORT': ['0', '1', '1e12'], 'CORR': ['1', '30', '600'],
             'SIGMA_CODE': ['0.1', '0.3', '3'], 'ZTD_MIN': ['0', '0.01', '0.05']}
    for c, v in choix.items():
        if rnd.random() < 0.15:
            env[c] = rnd.choice(v)
    if rnd.random() < 0.2:
        env['AMB'] = rnd.choice(['1', ''])
    if rnd.random() < 0.08:
        env[rnd.choice(list(choix))] = rnd.choice(['x', '', '1,5', 'nan', 'inf', '-inf'])
    return args, env


def ecart(nom, args, env, r, k):
    print(f'ÉCART {nom} {args} {env}')
    for q, x, y in (('code', r[0], k[0]), ('sortie', r[1], k[1]), ('erreur', r[2], k[2])):
        if x != y:
            if isinstance(x, bytes):
                o = next((i for i in range(min(len(x), len(y))) if x[i] != y[i]), min(len(x), len(y)))
                print(f'   {q} à l\'octet {o} : Rust {x[max(0, o - 60):o + 100]!r}')
                print(f'   {" " * len(q)}              C    {y[max(0, o - 60):o + 100]!r}')
            else:
                print(f'   {q} : Rust {str(x)[:500]!r} / C {str(y)[:500]!r}')
    sys.stdout.flush()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--gnss-sim', required=True)
    ap.add_argument('--ar-rust')
    ap.add_argument('--ar-c')
    ap.add_argument('--bn-rust')
    ap.add_argument('--bn-c')
    ap.add_argument('--cas', type=int, default=600)
    ap.add_argument('--cas-bn', type=int, default=400)
    ap.add_argument('--jeux', type=int, default=8)
    ap.add_argument('--paires', type=int, default=6)
    ap.add_argument('--graine', type=int, default=20261214)
    ap.add_argument('--jobs', type=int, default=4)
    ap.add_argument('--valgrind', action='store_true')
    ap.add_argument('--gel', help='cible du gel du côté Rust (tools/rust_fige.py)')
    a = ap.parse_args()
    gel = Gel(a.gel) if a.gel else None
    vg = ['valgrind', '--leak-check=full', '--errors-for-leak-kinds=all', '--error-exitcode=99', '-q'] if a.valgrind else []
    rnd = random.Random(a.graine)
    total = 0
    with tempfile.TemporaryDirectory(prefix='cmp-diag-') as t:
        racine = Path(t)
        gs = racine / 'gnss-sim'
        gs.symlink_to(Path(a.gnss_sim).resolve())
        vide = racine / 'vide'
        vide.write_bytes(b'')
        rac = str(racine)

        def norm_r(r):
            # Dossier du passage retiré des sorties (messages qui citent un fichier).
            if not isinstance(r[1], bytes):
                return list(r)
            return [r[0], r[1].replace(rac.encode(), b'<racine>'), r[2].replace(rac, '<racine>')]

        def cle(nom, i, args, env):
            entrees = [Path(x).read_bytes() if Path(x).is_file() else None for x in args]
            return cle_de(nom, i, [x.replace(rac, '<racine>') for x in args],
                          {k: v.replace(rac, '<racine>') for k, v in sorted(env.items())}, entrees)
        if a.ar_rust and a.ar_c:
            js = jeux(gs, racine, rnd, a.jeux)
            if gel and not gel.enregistrer:
                entrees_du_releve(sorted(racine.glob('jeu*')))   # au nom du logiciel près
            (racine / 'atx').mkdir()
            atx = cgi.fichiers_antex(racine / 'atx', rnd)
            noms = ['TRM59800.00     NONE', 'LEIAR20         LEIM', 'HXCGNSS_A       NONE', 'TRM57971.00     NONE']
            cas = [cas_ar(rnd, js, atx, noms, vide) for _ in range(a.cas)]
            echecs, lignes, octets, codes = 0, 0, 0, {}

            def un(ic):
                i, (args, env) = ic
                k = norm_r(lancer(a.ar_c, args, env, vg, 3000))
                calcul = lambda: norm_r(lancer(a.ar_rust, args, env, [], 600))  # noqa: E731
                if gel:
                    return (args, env), gel.rust(cle('ar', i, args, env), calcul), forme(k)
                return (args, env), calcul(), k
            with concurrent.futures.ThreadPoolExecutor(max_workers=a.jobs) as ex:
                for (args, env), r, k in ex.map(un, enumerate(cas)):
                    codes[r[0]] = codes.get(r[0], 0) + 1
                    lignes += r[1].count(b'\n') if isinstance(r[1], bytes) else 0
                    octets += taille(r[1]) if isinstance(r[1], bytes) else 0
                    if r != k or (a.valgrind and k[0] == 99):
                        echecs += 1
                        ecart('diag_ar', args, env, r, k)
            print(f'diag_ar : {len(cas)} lancements ({", ".join(f"code {c} : {n}" for c, n in sorted(codes.items(), key=str))}), '
                  f'{lignes} lignes ({octets} octets) de sortie, {echecs} écart(s)')
            total += echecs
        if a.bn_rust and a.bn_c:
            ps = paires(gs, racine, rnd, a.paires)
            cas = [cas_bn(rnd, ps, vide) for _ in range(a.cas_bn)]
            echecs, lignes, octets, codes, nc, amb = 0, 0, 0, {}, 0, 0

            def un2(ic):
                i, (args, env) = ic

                def calcul():
                    r = norm_r(lancer(a.bn_rust, args, env, [], 600))
                    return [r, norm_r(lancer(a.bn_rust, args, env, [], 600)) if 'AMB' in env else r]
                k = norm_r(lancer(a.bn_c, args, env, vg, 3000))
                if gel:
                    r, r2 = gel.rust(cle('bn', i, args, env), calcul)
                    return (args, env), r, r2, forme(k)
                r, r2 = calcul()
                return (args, env), r, r2, k
            with concurrent.futures.ThreadPoolExecutor(max_workers=a.jobs) as ex:
                for (args, env), r, r2, k in ex.map(un2, enumerate(cas)):
                    codes[r[0]] = codes.get(r[0], 0) + 1
                    lignes += r[1].count(b'\n') if isinstance(r[1], bytes) else 0
                    octets += taille(r[1]) if isinstance(r[1], bytes) else 0
                    amb += 'AMB' in env
                    if a.valgrind and k[0] == 99:
                        echecs += 1
                        ecart('diag_base_nulle (valgrind)', args, env, r, k)
                    elif r != r2:
                        nc += 1
                        print(f'NON COMPARABLE diag_base_nulle {args} {env} : deux lancements du Rust diffèrent')
                    elif r != k:
                        echecs += 1
                        ecart('diag_base_nulle', args, env, r, k)
            print(f'diag_base_nulle : {len(cas)} lancements ({", ".join(f"code {c} : {n}" for c, n in sorted(codes.items(), key=str))}), '
                  f'{lignes} lignes ({octets} octets) de sortie, {amb} avec AMB, {nc} non comparable(s), {echecs} écart(s)')
            total += echecs
    defauts = gel.fin() if gel else []
    for x in defauts:
        print('DÉFAUT ' + x)
    return 1 if total or defauts else 0


if __name__ == '__main__':
    sys.exit(main())
