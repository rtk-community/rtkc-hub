#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Choix des voisines du contrôle RTK : jamais une base du même site, sauf si l'administrateur l'impose.

Usage : tools/base_jetable.sh python3 -I tools/essai_voisines_rtk.py --c build/mh-service-san \
           --hubctl build/mh-hubctl-san
"""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import compare_ginan_sync as cs  # noqa: E402
from rust_fige import migrer_c  # noqa: E402

X, Y, Z = 4201000.0, 177000.0, 4779000.0


def cibles(programme, url):
    """{base: ([références dans l'ordre])} rendu par la vraie requête du service."""
    demande = json.dumps({'url': url, 'ref_frame': None, 'ops': [{'op': 'targets'}]}).encode().hex()
    r = subprocess.run([programme, 'oracle'], input=f'rtk_db {demande}\n', capture_output=True, text=True, timeout=60, check=True)
    mots = r.stdout.split()
    assert mots[:1] == ['ok'] and len(mots) == 2, r.stdout[:300] + r.stderr[:300]
    texte = bytes.fromhex(mots[1]).decode()
    assert texte.startswith('ok '), texte[:200]
    vues = {}
    for ligne in texte[3:].split(';'):
        champs = ligne.split(' ')
        base, reference = bytes.fromhex(champs[0]).decode(), champs[5]
        vues.setdefault(base, [])
        if reference != '~':
            vues[base].append(bytes.fromhex(reference).decode())
    return vues


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--c', required=True)
    p.add_argument('--hubctl', required=True)
    a = p.parse_args()
    url = os.environ['MH_PUB_DB_URL']
    migrer_c(url, a.hubctl)
    echecs = 0

    def cas(quoi, bases, attendu, impose=None):
        nonlocal echecs
        q = ['SET client_min_messages = warning;', 'TRUNCATE bases CASCADE;', 'DELETE FROM ssr_config;',
             "INSERT INTO ssr_config (id, output_password, eph_password, rtk_max_km, rtk_neighbours) VALUES (1,'x','y',60,2);"]
        for nom, d in bases.items():
            q.append('INSERT INTO bases (mountpoint, origin, state, rtk_enabled, rtk_reference, last_seen_at, ref_x, ref_y, ref_z)'
                     f" VALUES ('{nom}', 'local', 'active', {str(nom == 'A').lower()},"
                     f" {cs.lit(impose if nom == 'A' else None)}, now(), {X}, {Y + d}, {Z});")
        cs.psql(url, '\n'.join(q))
        vu = cibles(a.c, url)
        bon = vu == {'A': attendu}
        echecs += not bon
        print(('ok    ' if bon else 'ÉCHEC ') + quoi + ('' if bon else f' : {vu}'), flush=True)

    cas('même antenne : aucune voisine', {'A': 0, 'B': 0, 'C': 0.1}, [])
    cas('même antenne écartée, les vraies voisines prennent sa place', {'A': 0, 'B': 0, 'C': 5000, 'D': 9000}, ['C', 'D'])
    cas('49,9 m : même site', {'A': 0, 'B': 49.9}, [])
    cas('50,1 m : voisine', {'A': 0, 'B': 50.1}, ['B'])
    cas('au-delà du rayon : pas de voisine', {'A': 0, 'B': 61000}, [])
    cas('voisine imposée à la main, même à 0 m', {'A': 0, 'B': 0, 'C': 5000}, ['B', 'C'], impose='B')
    print(f'6 cas, {echecs} échec(s)')
    return 1 if echecs else 0


if __name__ == '__main__':
    sys.exit(main())
