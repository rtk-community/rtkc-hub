#!/usr/bin/env python3
"""Batterie commune du moteur de correction automatique de la position de référence
(src/position_auto.c).

Le fichier tests/donnees/position_auto_cas.json décrit des séries simulées (paliers,
pentes, bruit, trous, valeurs aberrantes) et la décision attendue, ligne d'état comprise.
L'essai C (tests/test_position_auto.c) fabrique les séries à partir de cette description, avec le
même générateur que ce script ; l'empreinte de chaque cas prouve qu'il a fabriqué exactement les
points prévus (au bit près).

Les décisions et lignes d'état attendues ont été écrites par le moteur Rust, retiré ensuite
(décision du propriétaire du 07/12/2026, aucun Rust nouveau) après la preuve de parité au bit
près C/Rust sur 20 005 et 100 005 séries aléatoires, 0 écart (commit 3948dc24). Elles sont
désormais figées : un changement voulu du moteur se fait dans le C et dans ce fichier, à la main.

    python3 -I tools/position_auto_cas.py --verifier   empreintes du fichier à jour (code 1 sinon)
    python3 -I tools/position_auto_cas.py --ecrire     recalcule les empreintes et réécrit le fichier

Générateur (le même en Python et en C), pour l'âge g (heures avant maintenant) :
    niveau = mm + pente_mm_j * ((de - g) / 24)       dernier segment qui couvre a <= g < de
    bruit  = ((u - 0.5) * 3.4641016151377544) * bruit_mm     u tiré de (graine, g, composante)
    valeur = (niveau + bruit) / 1000                  en mètres
Empreinte : FNV-1a 64 bits sur l'heure et les trois réels de chaque point (octets petit-boutistes),
le réseau, l'octet 0xFF, puis le contrôle.
"""
import argparse
import json
import struct
import sys
from pathlib import Path

FICHIER = Path(__file__).resolve().parents[1] / 'tests' / 'donnees' / 'position_auto_cas.json'
M64 = (1 << 64) - 1
HEURES = 336


def tirage(graine, g, k):
    """Réel de [0, 1) tiré de (graine, âge, composante) : splitmix64."""
    z = (graine * 1000003 + g * 7919 + k * 104729 + 0x9E3779B97F4A7C15) & M64
    z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & M64
    z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & M64
    z ^= z >> 31
    return (z >> 11) / 9007199254740992.0


def serie(spec, maintenant_h):
    """Points [h, e, n, u] d'une série décrite par `spec` (None : aucune)."""
    if spec is None:
        return []
    bruit = spec.get('bruit_mm', [0, 0, 0])
    graine = spec.get('graine', 0)
    pts = []
    for g in range(HEURES - 1, -1, -1):
        seg = None
        for s in spec.get('segments', []):
            if s['a'] <= g < s['de']:
                seg = s
        if seg is None or any(t[1] <= g < t[0] for t in spec.get('trous', [])):
            continue
        pente = seg.get('pente_mm_j', [0, 0, 0])
        v = []
        for k in range(3):
            niveau = seg['mm'][k] + pente[k] * ((seg['de'] - g) / 24.0)
            b = ((tirage(graine, g, k) - 0.5) * 3.4641016151377544) * bruit[k]
            v.append((niveau + b) / 1000.0)
        for ab in spec.get('aberrants', []):
            if ab['age'] == g:
                v = [ab['mm'][k] / 1000.0 for k in range(3)]
        h = maintenant_h - g
        if spec.get('doublons'):
            pts.append([h, v[0] + 1.0, v[1] + 1.0, v[2] + 1.0])
        pts.append([h] + v)
    if spec.get('desordre'):
        pts.reverse()
    return pts


def empreinte(reseau, controle):
    h = 0xCBF29CE484222325

    def octets(b):
        nonlocal h
        for o in b:
            h = ((h ^ o) * 0x100000001B3) & M64

    for p in reseau:
        octets(struct.pack('<qddd', *p))
    octets(b'\xff')
    for p in controle:
        octets(struct.pack('<qddd', *p))
    return f'{h:016x}'


def empreinte_du_cas(cas, maintenant_h):
    return empreinte(serie(cas.get('reseau'), maintenant_h), serie(cas.get('controle'), maintenant_h))


def ecrire(doc):
    FICHIER.write_text(json.dumps(doc, ensure_ascii=False, indent=1) + '\n')


def main():
    ap = argparse.ArgumentParser()
    g = ap.add_mutually_exclusive_group(required=True)
    g.add_argument('--verifier', action='store_true')
    g.add_argument('--ecrire', action='store_true')
    a = ap.parse_args()
    doc = json.loads(FICHIER.read_text())
    noms = [c['nom'] for c in doc['cas']]
    if len(set(noms)) != len(noms):
        sys.exit('position_auto_cas : deux cas portent le même nom')
    faux = 0
    for c in doc['cas']:
        e = empreinte_du_cas(c, doc['maintenant_h'])
        if c.get('empreinte') != e:
            faux += 1
            c['empreinte'] = e
    if a.ecrire:
        ecrire(doc)
        print(f'position_auto_cas : {len(doc["cas"])} cas, {faux} empreinte(s) réécrite(s)')
        return
    if faux:
        sys.exit(f'position_auto_cas : {faux} empreinte(s) périmée(s) : tools/position_auto_cas.py --ecrire')
    print(f'position_auto_cas : {len(doc["cas"])} cas, empreintes à jour')


if __name__ == '__main__':
    main()
