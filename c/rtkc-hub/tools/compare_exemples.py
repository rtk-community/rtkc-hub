#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Exemple `ssr_corpus` de gnss-codec (Rust : le vrai exemple, construit par
`cargo build --release -p gnss-codec --example ssr_corpus`) contre exemples/ssr_corpus.c (C),
au bit près. Graine fixe.

Enregistrements RTCM : ceux du vrai gnss-sim (`files`, lieux, durées, cadences et graines tirés :
éphémérides, SSR IGS orbite + horloge, biais de code et de phase, MSM7), entiers ou abîmés
(octets changés, morceaux coupés, recopiés ou retirés, octets quelconques insérés, préambules
isolés, longueurs fausses), vides, ou faits d'octets tirés ; lus par morceaux de tailles tirées
(1, 2, 7, 1 023, défaut, 0, nombres mal écrits). Fichier absent, dossier, argument manquant :
panique du Rust (code 101) et message comparés, numéro du fil retiré.

    python3 -I tools/compare_exemples.py --gnss-sim …/hub-gnss-oracle --oracle …/examples/ssr_corpus \\
      --c build/ex-ssr-corpus-san

Sortie du Rust (étape 6) : avec --gel, les jeux viennent de mh-gnss-sim (port C de gnss-sim, au
bit près : make compare-gnss-sim) et le côté Rust de chaque cas (code, sortie, erreurs) vient du
gel (tools/rust_fige.py) : enregistré avec l'exemple Rust (RUST_FIGE_ENREGISTRER=1), rejoué sans
lui. Le dossier temporaire du passage est remplacé par « <racine> » des deux côtés.
"""
import argparse
import random
import re
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from rust_fige import Gel, cle_de, forme  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'c_port' / 'tools'))
import corpus_igs_norme as igs  # noqa: E402

GRAINE = 20261218
FIL = re.compile(rb"thread 'main' \(\d+\)")


def norm(b):
    return FIL.sub(b"thread 'main' (N)", b)


def jeux(gnss_sim, racine, rnd, n):
    out = []
    for k in range(n):
        d = racine / f'jeu{k}'
        args = [str(gnss_sim), 'files', str(d), str(rnd.choice([60, 120, 300, 600])),
                str(rnd.choice([10, 15, 30])), str(rnd.randint(0, 50)),
                f'lat={rnd.uniform(-60, 60):.4f}', f'lon={rnd.uniform(-170, 170):.4f}']
        subprocess.run(args, check=True, capture_output=True, timeout=600)
        out.append((d / 'sim.rtcm').read_bytes())
    return out


def abimer(b, rnd):
    b = bytearray(b)
    for _ in range(rnd.randint(1, 12)):
        if not b:
            break
        r = rnd.random()
        i = rnd.randrange(len(b))
        if r < 0.3:
            b[i] ^= 1 << rnd.randrange(8)
        elif r < 0.45:
            del b[i:i + rnd.randint(1, 200)]
        elif r < 0.6:
            j = rnd.randrange(len(b))
            b[i:i] = b[j:j + rnd.randint(1, 300)]
        elif r < 0.75:
            b[i:i] = bytes(rnd.randrange(256) for _ in range(rnd.randint(1, 40)))
        elif r < 0.85:
            b[i:i] = bytes([0xD3, rnd.randrange(4), rnd.randrange(256)])
        else:
            b = b[:i]
    return bytes(b)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--gnss-sim', required=True, help='oracle-gnss (lancé sous le nom gnss-sim)')
    ap.add_argument('--oracle', required=True, help='exemple ssr_corpus du Rust')
    ap.add_argument('--c', required=True)
    ap.add_argument('--cas', type=int, default=1000)
    ap.add_argument('--jeux', type=int, default=6)
    ap.add_argument('--valgrind', action='store_true')
    ap.add_argument('--gel', help='cible du gel du côté Rust (tools/rust_fige.py)')
    a = ap.parse_args()
    gel = Gel(a.gel) if a.gel else None
    vg = ['valgrind', '--leak-check=full', '--errors-for-leak-kinds=all', '--error-exitcode=99', '-q'] if a.valgrind else []
    rnd = random.Random(GRAINE)
    cas = ecarts = paniques = octets = transposes = 0
    with tempfile.TemporaryDirectory(prefix='cmp-exemples-') as t:
        racine = Path(t)
        sim = racine / 'gnss-sim'
        # mh-gnss-sim (C) répond aussi au nom gnss-sim : il lit argv[1] (files/network).
        sim.symlink_to(Path(a.gnss_sim).resolve())
        base = jeux(sim, racine, rnd, a.jeux)
        # Le Rust place autrement un bit de l'en-tête des orbites IGS SSR (c_port/tools/corpus_igs_norme.py) : chaque
        # entrée est tirée dans sa disposition, puis donnée au C dans celle de la norme ; les sorties doivent être
        # les mêmes. Le simulateur du gel est le port C, qui suit la norme.
        if a.gel:
            base = [igs.trames(b, retour=True) for b in base]
        f = racine / 'entree.rtcm'

        rac = str(racine).encode()

        def releve(p):
            return [p.returncode, p.stdout.replace(rac, b'<racine>'), norm(p.stderr).replace(rac, b'<racine>')]

        def lancer(args):
            nonlocal cas, ecarts, paniques, transposes
            cas += 1
            rust = lambda: releve(subprocess.run([a.oracle] + args, capture_output=True, timeout=600))  # noqa: E731
            avant = f.read_bytes() if f.is_file() else b''
            if avant != igs.trames(avant):
                f.write_bytes(igs.trames(avant))
                transposes += 1
            c = releve(subprocess.run(vg + [a.c] + args, capture_output=True, timeout=600))
            if f.is_file():
                f.write_bytes(avant)
            if gel:
                arg_n = [x.replace(str(racine), '<racine>') for x in args]
                entree = f.read_bytes() if f.is_file() else b''
                r, c = gel.rust(cle_de(cas, arg_n, entree), rust), forme(c)
            else:
                r = rust()
            if r != c:
                ecarts += 1
                if ecarts <= 20:
                    print(f'ÉCART {args[1:]} : codes {r[0]}/{c[0]}\n'
                          f'  Rust : {r[1][-500:]!r} {r[2][-300:]!r}\n'
                          f'  C    : {c[1][-500:]!r} {c[2][-300:]!r}')
            paniques += r[0] == 101

        lancer([])
        lancer([str(racine / 'absent.rtcm')])
        lancer([str(racine)])
        lancer([str(racine / 'jeu0' / 'sim.rtcm' / 'x')])
        while cas < a.cas:
            r = rnd.random()
            if r < 0.25:
                b = rnd.choice(base)
            elif r < 0.9:
                b = abimer(rnd.choice(base), rnd)
            elif r < 0.95:
                b = bytes(rnd.randrange(256) for _ in range(rnd.randint(0, 3000)))
            else:
                b = b''
            f.write_bytes(b)
            octets += len(b)
            morceau = rnd.choice([None, None, '1', '2', '7', '1023', '4096', '65536', '0', 'abc', '-1', '+3', ''])
            lancer([str(f)] + ([morceau] if morceau is not None else []))
            if cas % 200 == 0:
                print(f'{cas} cas, {ecarts} écarts', flush=True)
    defauts = gel.fin() if gel else []
    for x in defauts:
        print('DÉFAUT ' + x)
    print(f'TOTAL : {cas} cas ({octets} octets lus, {paniques} paniques du Rust, {transposes} entrées IGS SSR '
          f'transposées), {ecarts} écarts')
    return 1 if ecarts or defauts else 0


if __name__ == '__main__':
    sys.exit(main())
