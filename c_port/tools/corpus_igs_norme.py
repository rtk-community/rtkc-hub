#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Corpus de parité du Rust (oracle, oracle-engine) mis à la norme IGS SSR v1.00, pour les seuls messages 4076.

Le Rust place l'indicateur de repère régional des orbites avant l'IOD SSR ; la norme (tableaux 8 et 12) et le C le
placent après l'identifiant de solution. Ce filtre déplace ce bit, et lui seul, dans chaque charge et chaque trame 4076
du corpus, entrées et réponses, puis refait le CRC. Il n'emploie pas le codec du dépôt.

Le Rust a aussi une autre table des signaux des biais que la norme (IDF024) : elle nomme des indices réservés et décale
2C (GPS), 6A, 6B, 3I, 3Q (GLONASS) et 6A (BeiDou). Les indices et les signaux du corpus sont traduits d'une table à
l'autre ; un cas du moteur qui emploie un signal que la norme ne sait pas écrire est écarté, et compté.

Enfin, le Rust ajoute une demi-seconde à l'époque quand l'intervalle annoncé est l'indice 0 (1 s), où la norme prend
l'époque elle-même : les cas du moteur dont un message SSR, RTCM ou IGS, annonce cet intervalle sont écartés aussi.

De même pour les orbites BeiDou en IGS SSR : la norme (IDF012) désigne l'éphéméride par son heure de référence, le Rust par
l'âge transmis (AODE). Un cas du moteur qui en contient est écarté.

Tout le reste passe tel quel : une autre différence entre le C et le Rust reste un écart. Le nombre de lignes changées
et de cas écartés est écrit sur la sortie d'erreur, par fonction.

    …/gnss-codec-oracle | corpus_igs_norme.py > corpus.txt

--entete : ne corrige que l'en-tête des orbites et n'écarte rien d'autre. Pour l'essai du moteur lié aux conventions du
Rust (engine/tests/rust/conventions.c), qui rejoue ainsi tous les cas.
"""
import collections
import re
import sys

ORBITES = {b + k for b in range(20, 121, 20) for k in (1, 3)}
DEBUT, LARGEUR = 12 + 3 + 8 + 20 + 4 + 1, 4 + 16 + 4    # place de l'indicateur ; IOD, fournisseur, solution


# Tables des signaux par constellation (0 GPS, 1 GLONASS, 2 Galileo, 3 SBAS, 4 QZSS, 5 BeiDou), « -- » : réservé.
NORME = {0: '1C 1P 1W 1S 1L 2C 2D 2S 2L -- 2P 2W -- -- 5I 5Q', 1: '1C 1P 2C 2P 4A 4B 6A 6B 3I 3Q',
         2: '1A 1B 1C -- -- 5I 5Q -- 7I 7Q -- -- -- -- 6A 6B 6C', 3: '1C 5I 5Q',
         4: '1C 1S 1L 2S 2L -- 5I 5Q -- 6S 6L -- -- -- -- -- -- 6E',
         5: '2I 2Q -- 6I 6Q -- 7I 7Q -- 1D 1P -- 5D 5P -- 1A -- -- 6A'}
RUST = {0: '1C 1P 1W 1S 1L 1X 2C 2S 2L 2X 2P 2W -- -- 5I 5Q 5X', 1: '1C 1P 2C 2P 4A 4B 4X 6A 6B 6X 3I 3Q 3X',
        2: '1A 1B 1C 1X 1Z 5I 5Q 5X 7I 7Q 7X 8I 8Q 8X 6A 6B 6C 6X 6Z', 3: '1C 5I 5Q 5X',
        4: '1C 1S 1L 2S 2L 2X 5I 5Q 5X 6S 6L 6X 1X 1Z 5D 5P 5Z 6E 6Z',
        5: '2I 2Q 2X 6I 6Q 6X 7I 7Q 7X 1D 1P 1X 5D 5P 5X 1A 6D 6P 6Z 7D 7P 7Z 8D 8P 8X'}
NORME, RUST = ({c: {i: n for i, n in enumerate(t.split()) if n != '--'} for c, t in x.items()} for x in (NORME, RUST))
CONSTELLATIONS = {20: 0, 40: 1, 60: 2, 80: 4, 100: 5, 120: 3}


class NonTransposable(Exception):
    pass


def crc24q(d):
    r = 0
    for o in d:
        r ^= o << 16
        for _ in range(8):
            r = r << 1 ^ (0x1864CFB if r & 0x800000 else 0)
    return (r & 0xFFFFFF).to_bytes(3, 'big')


def charge(p, retour=False):
    """Charge 4076 d'orbites : l'indicateur passe après les 24 bits suivants (message plus court : inchangé).
    `retour` : de la norme vers la disposition du Rust."""
    n = 8 * len(p)
    if n < DEBUT + 1 + LARGEUR:
        return p
    v = int.from_bytes(p, 'big')
    if v >> n - 12 != 4076 or v >> n - 23 & 255 not in ORBITES:
        return p
    bas = n - DEBUT - 1 - LARGEUR
    champ = v >> bas & (1 << LARGEUR + 1) - 1
    neuf = champ >> 1 | (champ & 1) << LARGEUR if retour else (champ & (1 << LARGEUR) - 1) << 1 | champ >> LARGEUR
    v ^= (champ ^ neuf) << bas
    return v.to_bytes(len(p), 'big')


def biais(p):
    """Charge 4076 de biais de code ou de phase : indices des signaux traduits de la table du Rust à celle de la norme."""
    n = 8 * len(p)
    v = int.from_bytes(p, 'big')
    if n < 23 or v >> n - 12 != 4076:
        return p
    message = v >> n - 23 & 255
    genre, c = message % 20, CONSTELLATIONS.get(message // 20 * 20)
    if genre not in (5, 6) or c is None:
        return p
    i = DEBUT + LARGEUR + (2 if genre == 6 else 0)

    def lire(k):
        nonlocal i
        i += k
        if i > n:
            raise EOFError
        return v >> n - i & (1 << k) - 1
    try:
        for _ in range(lire(6)):
            lire(6)
            nb = lire(5)
            if genre == 6:
                lire(17)
            for _ in range(nb):
                ind = lire(5)
                neuf = indice(NORME, c, RUST[c][ind]) if ind in RUST[c] else ind
                # Biais de phase déplacé : la réponse du Rust porte aussi l'indice lu, sans dire lequel c'est.
                if neuf is None or ind not in RUST[c] and ind in NORME[c] or genre == 6 and neuf != ind:
                    raise NonTransposable
                v ^= (ind ^ neuf) << n - i
                lire(14 if genre == 5 else 27)
    except EOFError:
        pass
    return v.to_bytes(len(p), 'big')


def indice(table, c, nom):
    return next((i for i, x in table.get(c, {}).items() if x == nom), None)


def nom_signal(bande, attribut):
    return bande + chr(int(attribut))


def jetons_signal(c, i):
    """« bande attribut » du signal d'indice i selon la norme, ou « ~ »."""
    x = NORME.get(c, {}).get(i)
    return [x[0], str(ord(x[1]))] if x else ['~']


def message(m, lu):
    """Message décodé du corpus (en-tête puis corps) : signal de chaque biais IGS SSR. `lu` : réponse de decode_ssr,
    dont le signal attendu vient de la norme ; sinon entrée de encode_ssr_igs, où un signal que les deux tables
    ne placent pas au même indice devient cet indice, sans signal, comme le Rust l'écrit."""
    if len(m) < 16 or m[0] != '1' and lu:
        return m
    j, c = 8, int(m[3])
    j += 1 + 3 + 2
    if m[j] not in ('2', '6') or c not in RUST:
        return m
    phase, out = m[j] == '6', m[:j + 2]
    n, j = int(m[j + 1]), j + 2
    for _ in range(n):
        k = 4 if phase else 2
        nb = int(m[j + k - 1])
        out += m[j:j + k]
        j += k
        for _ in range(nb):
            ind, signal = m[j], [m[j + 1]] if m[j + 1] == '~' else m[j + 1:j + 3]
            j += 1 + len(signal)
            if lu:
                signal = jetons_signal(c, int(ind))
            elif signal != ['~']:
                nom = nom_signal(*signal)
                a, b = indice(RUST, c, nom), indice(NORME, c, nom)
                if a != b:
                    ind, signal = ind if a is None else str(a), ['~']
            fin = 4 if phase else 1
            out += [ind] + signal + m[j:j + fin]
            j += fin
    return out + m[j:]


def trames(d, retour=False, avec_biais=False):
    """Trames 4076 entières d'un flux ; octets hors trame inchangés."""
    out, i = bytearray(d), 0
    while i + 6 <= len(d):
        n = (d[i + 1] & 3) << 8 | d[i + 2]
        fin = i + n + 6
        if d[i] != 0xD3 or fin > len(d) or crc24q(d[i:fin - 3]) != d[fin - 3:fin]:
            i += 1
            continue
        p = charge(d[i + 3:fin - 3], retour)
        if avec_biais:
            p = biais(p)
        out[i + 3:fin - 3] = p
        out[fin - 3:fin] = crc24q(d[i:i + 3] + p)
        i = fin
    return bytes(out)


def jetons(texte, avec_biais=False):
    """Chaque mot « x… » qui commence comme une charge 4076 ou comme une trame."""
    def un(m):
        b = bytes.fromhex(m.group(1))
        if b[0] != 0xFE:
            return 'x' + trames(b, avec_biais=avec_biais).hex()
        return 'x' + (biais(charge(b)) if avec_biais else charge(b)).hex()
    return re.sub(r'(?<!\S)x((?:fe[c]|d3)(?:[0-9a-f])+)(?!\S)', un, texte)


def flux(texte):
    """st_feed : le flux est coupé n'importe où ; il est recollé, corrigé, puis recoupé aux mêmes endroits. None si le
    cas n'est pas transposable : une trame corrigée est coupée, et sa fin porte par hasard un octet D3 de plus, que
    le lecteur, remis à zéro à cette coupure, prend pour un début de trame."""
    m = list(re.finditer(r'(?<!\S)x([0-9a-f]*)(?!\S)', texte))
    avant = b''.join(bytes.fromhex(x.group(1)) for x in m)
    d = trames(avant)
    out, i, fin, remis = [], 0, 0, False
    for x in m:
        n = len(x.group(1)) // 2
        if remis and avant[i:i + 1] != b'\xd3' and any(a != 0xD3 == b for a, b in zip(avant[i:i + 100], d[i:i + 100])):
            return None
        remis = texte[x.end():].split()[2] == '1'
        out += [texte[fin:x.start()], 'x', d[i:i + n].hex()]
        i, fin = i + n, x.end()
    return ''.join(out) + texte[fin:]


CODEC = ('decode_ssr', 'decode_igs_ssr_header', 'encode_ssr_igs', 'encode_ssr_igs_split')
MOTEUR = ('ssr_stream', 'cb_combine', 'st_feed', 'sim_world')


def annonce_une_seconde(texte):
    """Une charge SSR du texte (RTCM 1057 à 1068 et 1240 à 1263, ou 4076) annonce-t-elle l'intervalle d'indice 0 ?"""
    for m in re.finditer(r'(?<!\S)x((?:[0-9a-f]{2}){8,})(?!\S)', texte):
        v = int(m.group(1)[:16], 16)
        t = v >> 52
        if t == 4076:
            debut = 43
        elif 1057 <= t <= 1068 or 1240 <= t <= 1263:
            debut = 29 if 1063 <= t <= 1068 else 32
        else:
            continue
        if not v >> 60 - debut & 15:
            return True
    return False


def orbite_beidou(texte):
    """Une charge IGS SSR d'orbites BeiDou (101 ou 103) dans le texte."""
    return any(int(m.group(1), 16) >> 1 & 255 in (101, 103) for m in re.finditer(r'(?<!\S)x(fec[0-9a-f]{3})', texte))


def transposer(nom, entree, sortie, entete):
    if entete and nom != 'st_feed':
        return (jetons(entree), jetons(sortie)) if nom in CODEC + MOTEUR else (entree, sortie)
    if nom == 'igs_signal':
        c, i = (int(x) for x in entree.split())
        return entree, ' '.join(jetons_signal(c, i))
    if nom == 'igs_signal_indicator':
        c, bande, attribut = entree.split()
        i = indice(NORME, int(c), nom_signal(bande, attribut))
        return entree, '~' if i is None else str(i)
    if nom.startswith('encode_ssr_igs'):
        entree = ' '.join(message(entree.split(), False))
    if nom == 'decode_ssr':
        sortie = ' '.join(message(sortie.split(), True))
    if nom in CODEC:
        return jetons(entree), jetons(sortie)
    if nom == 'st_feed':
        entree = flux(entree)
        if entree is None:
            raise NonTransposable
        return entree, sortie
    if nom in MOTEUR:
        texte = entree + ' ' + sortie
        if orbite_beidou(texte) or (nom != 'ssr_stream' or entree.startswith('1 ')) and annonce_une_seconde(texte):
            raise NonTransposable
        return jetons(entree, True), jetons(sortie, True)
    return entree, sortie


def main():
    change, ecartes, total = collections.Counter(), collections.Counter(), 0
    contrats = collections.Counter()
    livraison = '--livraison' in sys.argv[1:]
    entete = '--entete' in sys.argv[1:]
    if livraison:
        from pathlib import Path
        sys.path.insert(0, str(Path(__file__).resolve().parent))
        from contrats_c import attendu, couverture
        corpus = sys.argv[sys.argv.index('--livraison') + 1]
    for ligne in sys.stdin:
        nom, sep, reste = ligne.rstrip('\n').partition('\t')
        entree, sep2, sortie = reste.partition('\t')
        if sep2:
            try:
                e, s = transposer(nom, entree, sortie, entete)
            except NonTransposable:
                ecartes[nom] += 1
                continue
            change[nom] += (e, s) != (entree, sortie)
            if livraison:
                resultat = attendu(nom, e, s)
                if resultat != s:
                    contrats[nom] += 1
                s = resultat
            ligne = nom + sep + e + sep2 + s + '\n'
        total += 1
        sys.stdout.write(ligne)
    if livraison:
        couverture(corpus, entete, total, ecartes, contrats)
        print(f'Contrats du C : {sum(contrats.values())} cas vérifiés avec les règles actuelles, '
              f'{dict(contrats)}', file=sys.stderr)
    for quoi, n in (('lignes mises à la norme IGS SSR', change), ('cas non transposables écartés', ecartes)):
        print(f'corpus : {sum(n.values())} {quoi} (' + ', '.join(f'{k} {v}' for k, v in sorted(n.items()) if v)
              + f') sur {total}', file=sys.stderr)


if __name__ == '__main__':
    main()
