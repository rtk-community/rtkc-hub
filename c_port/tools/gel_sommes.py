#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Sommes de contrôle d'un corpus de parité (format `nom<TAB>entrée<TAB>sortie`, une ligne par cas).

    python3 -I tools/gel_sommes.py <corpus> > <sommes.tsv>
    python3 -I tools/gel_sommes.py --verifier <sommes.tsv> <corpus>

Écrit, par fonction (dans l'ordre de première apparition) : nom, nombre de cas, SHA-256 de la
colonne des entrées et SHA-256 de la colonne des sorties (chaque champ suivi de « \\n », lignes
dans l'ordre du corpus) ; puis une ligne « * » : nombre de cas, octets et SHA-256 du fichier
entier. Les sorties de l'oracle Rust d'aujourd'hui sont ainsi figées dans quelques kilo-octets :
un corpus refait plus tard (générateur C, sorties calculées par le C) doit retrouver les mêmes
sommes, fonction par fonction, au bit près.

--blocs <fichier> (avec l'une ou l'autre forme) : écrit aussi, par fonction et par bloc de 256 cas
consécutifs, les 16 premiers chiffres hexadécimaux du SHA-256 des entrées et des sorties du bloc ;
avec --verifier, le fichier de blocs figé désigne le premier bloc en écart de chaque fonction
(mise au point d'un générateur sans l'oracle Rust).

--verifier : recalcule les sommes du corpus et les compare au fichier figé ; écrit chaque
fonction qui diffère (entrées ou sorties, nombre de cas) et sort en 1 au moindre écart.

--partiel (avant --verifier) : ne compare que les fonctions présentes dans le corpus refait, sans
la ligne du fichier entier (corpus refait en partie, essais de falsification).

--sorties-seules a,b (avant --verifier) : pour les fonctions nommées, seuls le nombre de cas et les
sorties sont comparés (entrées propres au passage : clés tirées au hasard par la Station, que le
générateur C ne peut pas refaire) ; la ligne du fichier entier n'est alors pas comparée.
"""
import hashlib
import sys


BLOC = 256


def sommes(chemin, blocs=None):
    par_nom = {}
    ordre = []
    total = hashlib.sha256()
    n = 0
    octets = 0
    with open(chemin, 'rb') as f:
        for ligne in f:
            total.update(ligne)
            octets += len(ligne)
            corps = ligne[:-1] if ligne.endswith(b'\n') else ligne
            if not corps:
                continue
            parts = corps.split(b'\t', 2)
            if len(parts) != 3:
                raise SystemExit(f'{chemin} : ligne {n + 1} mal formée')
            nom, entree, sortie = parts
            e = par_nom.get(nom)
            if e is None:
                e = par_nom[nom] = [0, hashlib.sha256(), hashlib.sha256(), hashlib.sha256(), hashlib.sha256()]
                ordre.append(nom)
            if blocs is not None and e[0] % BLOC == 0 and e[0]:
                blocs.append(f'{nom.decode()}\t{e[0] // BLOC - 1}\t{e[3].hexdigest()[:16]}\t{e[4].hexdigest()[:16]}')
                e[3], e[4] = hashlib.sha256(), hashlib.sha256()
            e[0] += 1
            e[1].update(entree + b'\n')
            e[2].update(sortie + b'\n')
            e[3].update(entree + b'\n')
            e[4].update(sortie + b'\n')
            n += 1
    if blocs is not None:
        for k in ordre:
            e = par_nom[k]
            blocs.append(f'{k.decode()}\t{(e[0] - 1) // BLOC}\t{e[3].hexdigest()[:16]}\t{e[4].hexdigest()[:16]}')
        blocs.sort(key=lambda l: (ordre.index(l.split('\t')[0].encode()), int(l.split('\t')[1])))
    lignes = [f'{k.decode()}\t{par_nom[k][0]}\t{par_nom[k][1].hexdigest()}\t{par_nom[k][2].hexdigest()}'
              for k in ordre]
    lignes.append(f'*\t{n}\t{octets}\t{total.hexdigest()}')
    return lignes


def lire(chemin):
    with open(chemin, encoding='utf-8') as f:
        return [l.rstrip('\n') for l in f if l.strip() and not l.startswith('#')]


def main():
    a = sys.argv[1:]
    fblocs = None
    partiel = False
    seules = set()
    if a and a[0] == '--partiel':
        partiel, a = True, a[1:]
    if len(a) >= 2 and a[0] == '--sorties-seules':
        seules, a = {x for x in a[1].split(',') if x}, a[2:]
    if len(a) >= 2 and a[0] == '--blocs':
        fblocs, a = a[1], a[2:]
    if len(a) == 1:
        blocs = [] if fblocs else None
        print('\n'.join(sommes(a[0], blocs)))
        if fblocs:
            with open(fblocs, 'w', encoding='utf-8') as f:
                f.write('\n'.join(blocs) + '\n')
        return 0
    if len(a) == 3 and a[0] == '--verifier':
        fige = lire(a[1])
        blocs = [] if fblocs else None
        refait = sommes(a[2], blocs)
        if fblocs:
            bf = {tuple(l.split('\t')[:2]): l for l in lire(fblocs)}
            premier = {}
            for l in blocs:
                cle = tuple(l.split('\t')[:2])
                if bf.get(cle) != l and cle[0] not in premier:
                    premier[cle[0]] = (cle[1], bf.get(cle), l)
            for nom, (b, x, y) in premier.items():
                print(f'premier bloc en écart de {nom} : n° {b} (cas {int(b) * BLOC} à {int(b) * BLOC + BLOC - 1})'
                      f'\n  figé   : {x}\n  refait : {y}')
        f = {l.split('\t')[0]: l for l in fige}
        r = {l.split('\t')[0]: l for l in refait}
        ecarts = 0
        noms = [k for k in r if k != '*'] if partiel else list(f) + [k for k in r if k not in f]
        def comparable(nom, l):
            if l is None or nom not in seules:
                return l
            c = l.split('\t')
            return '\t'.join(c[:2] + ['(entrées propres au passage)'] + c[3:])
        for nom in noms:
            if nom == '*':
                continue
            if comparable(nom, f.get(nom)) != comparable(nom, r.get(nom)):
                ecarts += 1
                if ecarts <= 40:
                    print(f'ÉCART {nom}\n  figé   : {f.get(nom, "absent")}\n  refait : {r.get(nom, "absent")}')
        if not partiel and not seules and f.get('*') != r.get('*'):
            print(f'fichier entier : figé {f.get("*")} ; refait {r.get("*")}')
        if partiel:
            f = {k: f[k] for k in r if k in f}
            f['*'] = ''
        nf = sum(int(l.split('\t')[1]) for k, l in f.items() if k != '*')
        print(f'gel : {len(f) - 1} fonctions, {nf} cas figés ; {ecarts} fonction(s) en écart')
        print('GEL : IDENTIQUE' if ecarts == 0 else 'GEL : ÉCHEC')
        return 0 if ecarts == 0 else 1
    print(__doc__, file=sys.stderr)
    return 2


if __name__ == '__main__':
    sys.exit(main())
