#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Lecteur de QR code du banc : relit le QR code SVG rendu par mfa::setup et rend son contenu.

C'est l'oracle du banc pour les QR codes : au lieu de comparer deux images (impossible, chaque
hub tire son secret au hasard), on LIT le QR code comme le ferait un téléphone, et on compare ce
qu'il contient à l'adresse otpauth de la même réponse. Écrit pour ce banc d'après la norme
ISO/IEC 18004 (QR Code modèle 2), sans rien reprendre du code qui FABRIQUE le QR code (src/qr.c,
crate qrcode du hub Rust) : tables et parcours sont ceux de la norme, écrits ici à part.

Tout est vérifié, rien n'est corrigé : un QR code produit par un programme doit être parfait.
  - dessin : carré, modules entiers, zone calme, repères (trois coins, lignes de synchronisation,
    repères d'alignement, module noir) ;
  - informations de format, en deux exemplaires identiques, code BCH juste ; version (à partir
    de la version 7), en deux exemplaires, code BCH juste ;
  - correction d'erreurs Reed-Solomon de chaque bloc : tous les syndromes nuls (aucun module
    faux) ;
  - contenu : segments numérique, alphanumérique et octets ; fin et remplissage réglementaires.

    lire_svg(svg) -> {'contenu': bytes, 'version': int, 'niveau': 'L'|'M'|'Q'|'H', 'masque': int,
                      'zone_calme': int, 'unite': int, 'cote': int}
    lève Illisible(message) à la moindre anomalie.

    python3 -I banc/qr_lecture.py fichier.svg     # affiche le contenu (essai à la main)
"""
import re
import sys


class Illisible(ValueError):
    """QR code non conforme : le message dit ce qui ne va pas."""


# Mots de correction par bloc et nombre de blocs, par niveau, pour les versions 1 à 40
# (ISO/IEC 18004, tableau 9).
_MOTS_EC = {
    'L': [7, 10, 15, 20, 26, 18, 20, 24, 30, 18, 20, 24, 26, 30, 22, 24, 28, 30, 28, 28,
          28, 28, 30, 30, 26, 28, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30],
    'M': [10, 16, 26, 18, 24, 16, 18, 22, 22, 26, 30, 22, 22, 24, 24, 28, 28, 26, 26, 26,
          26, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28],
    'Q': [13, 22, 18, 26, 18, 24, 18, 22, 20, 24, 28, 26, 24, 20, 30, 24, 28, 28, 26, 30,
          28, 30, 30, 30, 30, 28, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30],
    'H': [17, 28, 22, 16, 22, 28, 26, 26, 24, 28, 24, 28, 22, 24, 24, 30, 28, 28, 26, 28,
          30, 24, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30],
}
_BLOCS = {
    'L': [1, 1, 1, 1, 1, 2, 2, 2, 2, 4, 4, 4, 4, 4, 6, 6, 6, 6, 7, 8,
          8, 9, 9, 10, 12, 12, 12, 13, 14, 15, 16, 17, 18, 19, 19, 20, 21, 22, 24, 25],
    'M': [1, 1, 1, 2, 2, 4, 4, 4, 5, 5, 5, 8, 9, 9, 10, 10, 11, 13, 14, 16,
          17, 17, 18, 20, 21, 23, 25, 26, 28, 29, 31, 33, 35, 37, 38, 40, 43, 45, 47, 49],
    'Q': [1, 1, 2, 2, 4, 4, 6, 6, 8, 8, 8, 10, 12, 16, 12, 17, 16, 18, 21, 20,
          23, 23, 25, 27, 29, 34, 34, 35, 38, 40, 43, 45, 48, 51, 53, 56, 59, 62, 65, 68],
    'H': [1, 1, 2, 4, 4, 4, 5, 6, 8, 8, 11, 11, 16, 16, 18, 16, 19, 21, 25, 25,
          25, 34, 30, 32, 35, 37, 40, 42, 45, 48, 51, 54, 57, 60, 63, 66, 70, 74, 77, 81],
}
# Deux bits de niveau dans les informations de format (ISO/IEC 18004, tableau 12).
_NIVEAUX = {0b01: 'L', 0b00: 'M', 0b11: 'Q', 0b10: 'H'}
_ALNUM = '0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:'

# Corps à 256 éléments de la correction Reed-Solomon : x^8 + x^4 + x^3 + x^2 + 1 (0x11D).
_EXP = [0] * 510
_v = 1
for _i in range(255):
    _EXP[_i] = _EXP[_i + 255] = _v
    _v <<= 1
    if _v & 0x100:
        _v ^= 0x11D
_LOG = [0] * 256
for _i in range(255):
    _LOG[_EXP[_i]] = _i


def _mul(a, b):
    return 0 if a == 0 or b == 0 else _EXP[_LOG[a] + _LOG[b]]


def _syndromes_nuls(bloc, n_ec):
    """Le bloc (données puis correction), vu comme un polynôme, s'annule en α^0 … α^(n_ec-1)."""
    for k in range(n_ec):
        s = 0
        for mot in bloc:
            s = _mul(s, _EXP[k]) ^ mot
        if s:
            return False
    return True


def _bch(valeur, n_bits, generateur, n_controle):
    """Reste de la division de valeur·x^n_controle par le polynôme générateur."""
    r = valeur << n_controle
    for i in range(n_bits + n_controle - 1, n_controle - 1, -1):
        if r >> i & 1:
            r ^= generateur << (i - n_controle)
    return r


def modules_du_svg(svg):
    """Grille des modules (liste de lignes de 0/1, zone calme comprise), unité et côté en points.
    Le SVG attendu est celui de mfa::qr_svg : un fond blanc, puis un seul chemin noir fait d'un
    carré par module foncé (« M x y h u v u H x V y »)."""
    if isinstance(svg, bytes):
        try:
            svg = svg.decode('ascii')
        except UnicodeDecodeError:
            raise Illisible('SVG : caractères hors ASCII') from None
    m = re.fullmatch(
        r'<\?xml version="1\.0" standalone="yes"\?><svg xmlns="http://www\.w3\.org/2000/svg" version="1\.1"'
        r' width="(\d+)" height="(\d+)" viewBox="0 0 (\d+) (\d+)" shape-rendering="crispEdges">'
        r'<rect x="0" y="0" width="(\d+)" height="(\d+)" fill="#ffffff"/>'
        r'<path fill="#000000" d="([^"]*)"/></svg>', svg)
    if not m:
        raise Illisible('SVG : forme inattendue (fond blanc puis un chemin noir attendus)')
    dims = {int(x) for x in m.groups()[:6]}
    if len(dims) != 1:
        raise Illisible('SVG : largeur, hauteur, cadre et fond de tailles différentes')
    cote = dims.pop()
    chemin = m.group(7)
    carres = re.findall(r'M(\d+) (\d+)h(\d+)v(\d+)H(\d+)V(\d+)', chemin)
    if not carres or ''.join('M%s %sh%sv%sH%sV%s' % c for c in carres) != chemin:
        raise Illisible('SVG : chemin qui n\'est pas une suite de carrés')
    unite = int(carres[0][2])
    if unite < 1 or cote % unite:
        raise Illisible('SVG : la taille n\'est pas un nombre entier de modules')
    n = cote // unite
    grille = [[0] * n for _ in range(n)]
    for x, y, h, v, x2, y2 in carres:
        x, y, h, v, x2, y2 = int(x), int(y), int(h), int(v), int(x2), int(y2)
        if h != unite or v != unite or x2 != x or y2 != y or x % unite or y % unite:
            raise Illisible('SVG : carré qui n\'est pas un module entier')
        cx, cy = x // unite, y // unite
        if cx >= n or cy >= n:
            raise Illisible('SVG : module hors de l\'image')
        if grille[cy][cx]:
            raise Illisible('SVG : module dessiné deux fois')
        grille[cy][cx] = 1
    return grille, unite, cote


def _positions_alignement(version, taille):
    """Lignes et colonnes des centres des repères d'alignement (ISO/IEC 18004, annexe E) :
    6 d'un côté, taille - 7 de l'autre, et des positions paires régulièrement espacées entre."""
    if version == 1:
        return []
    n = version // 7 + 2
    pas = (version * 8 + n * 3 + 5) // (n * 4 - 4) * 2
    return [6] + sorted(taille - 7 - i * pas for i in range(n - 1))


def _nb_modules_de_donnees(version):
    """Modules restant pour les mots de code, une fois retirés repères, format et version."""
    r = (16 * version + 128) * version + 64
    if version >= 2:
        n = version // 7 + 2
        r -= (25 * n - 10) * n - 55
        if version >= 7:
            r -= 36
    return r


_MASQUES = (
    lambda x, y: (x + y) % 2 == 0,
    lambda x, y: y % 2 == 0,
    lambda x, y: x % 3 == 0,
    lambda x, y: (x + y) % 3 == 0,
    lambda x, y: (x // 3 + y // 2) % 2 == 0,
    lambda x, y: x * y % 2 + x * y % 3 == 0,
    lambda x, y: (x * y % 2 + x * y % 3) % 2 == 0,
    lambda x, y: ((x + y) % 2 + x * y % 3) % 2 == 0,
)


class _Bits:
    def __init__(self, octets):
        self.o, self.i = octets, 0

    def reste(self):
        return len(self.o) * 8 - self.i

    def lire(self, n):
        if n > self.reste():
            raise Illisible('contenu : segment coupé avant sa fin')
        v = 0
        for _ in range(n):
            v = v << 1 | (self.o[self.i >> 3] >> (7 - (self.i & 7)) & 1)
            self.i += 1
        return v


def _contenu(donnees, version):
    """Segments (ISO/IEC 18004, 7.4) : mode sur 4 bits, longueur, données ; puis fin et
    remplissage par 0xEC, 0x11 en alternance."""
    b = _Bits(donnees)
    out = bytearray()
    rang = 0 if version <= 9 else 1 if version <= 26 else 2
    while True:
        if b.reste() < 4:
            # moins de 4 bits : la fin peut être abrégée, les bits restants sont nuls
            if b.reste() and b.lire(b.reste()):
                raise Illisible('contenu : bits non nuls après la fin')
            return bytes(out)
        mode = b.lire(4)
        if mode == 0:
            break
        if mode == 0b0001:
            n = b.lire((10, 12, 14)[rang])
            while n >= 3:
                v = b.lire(10)
                if v > 999:
                    raise Illisible('contenu : groupe numérique hors bornes')
                out += b'%03d' % v
                n -= 3
            if n:
                v = b.lire(7 if n == 2 else 4)
                if v > (99 if n == 2 else 9):
                    raise Illisible('contenu : groupe numérique hors bornes')
                out += (b'%02d' if n == 2 else b'%d') % v
        elif mode == 0b0010:
            n = b.lire((9, 11, 13)[rang])
            while n >= 2:
                v = b.lire(11)
                if v >= 45 * 45:
                    raise Illisible('contenu : paire alphanumérique hors bornes')
                out += (_ALNUM[v // 45] + _ALNUM[v % 45]).encode()
                n -= 2
            if n:
                v = b.lire(6)
                if v >= 45:
                    raise Illisible('contenu : caractère alphanumérique hors bornes')
                out += _ALNUM[v].encode()
        elif mode == 0b0100:
            n = b.lire((8, 16, 16)[rang])
            for _ in range(n):
                out.append(b.lire(8))
        else:
            raise Illisible(f'contenu : mode {mode:04b} non pris en charge par le banc')
    # après la fin : zéros jusqu'à l'octet, puis remplissage réglementaire
    if b.i & 7 and b.lire(8 - (b.i & 7)):
        raise Illisible('contenu : bits non nuls après la fin')
    attendu = 0xEC
    while b.reste():
        if b.lire(8) != attendu:
            raise Illisible('contenu : remplissage non réglementaire')
        attendu ^= 0xEC ^ 0x11
    return bytes(out)


def lire_modules(grille):
    """Lit une grille carrée de modules, zone calme comprise (au moins 4 modules clairs)."""
    n = len(grille)
    if any(len(l) != n for l in grille):
        raise Illisible('dessin : grille non carrée')
    fonce = [(x, y) for y in range(n) for x in range(n) if grille[y][x]]
    if not fonce:
        raise Illisible('dessin : aucun module foncé')
    x0, y0 = min(x for x, _ in fonce), min(y for _, y in fonce)
    x1, y1 = max(x for x, _ in fonce), max(y for _, y in fonce)
    taille = x1 - x0 + 1
    # les trois coins portent un repère : le dessin touche ses quatre bords
    if y1 - y0 + 1 != taille:
        raise Illisible('dessin : symbole non carré')
    zone = x0
    if not (x0 == y0 == n - 1 - x1 == n - 1 - y1):
        raise Illisible('dessin : zone calme inégale autour du symbole')
    if zone < 4:
        raise Illisible(f'dessin : zone calme de {zone} module(s), 4 au moins attendus')
    if taille < 21 or taille > 177 or (taille - 17) % 4:
        raise Illisible(f'dessin : {taille} modules de côté, taille inconnue')
    version = (taille - 17) // 4

    def m(x, y):
        return grille[y0 + y][x0 + x]

    reserve = [[False] * taille for _ in range(taille)]

    def attendu(x, y, v, quoi):
        if m(x, y) != v:
            raise Illisible(f'dessin : {quoi} abîmé (module {x},{y})')
        reserve[y][x] = True

    # repères des trois coins (7 × 7, anneau clair, cœur 3 × 3) et leur séparateur clair
    for cx, cy in ((3, 3), (taille - 4, 3), (3, taille - 4)):
        for dy in range(-4, 5):
            for dx in range(-4, 5):
                x, y = cx + dx, cy + dy
                if 0 <= x < taille and 0 <= y < taille:
                    d = max(abs(dx), abs(dy))
                    attendu(x, y, 1 if d != 2 and d != 4 else 0, 'repère de coin')
    # repères d'alignement (5 × 5), sauf sur les trois coins
    pos = _positions_alignement(version, taille)
    for cy in pos:
        for cx in pos:
            if (cx, cy) in ((6, 6), (6, taille - 7), (taille - 7, 6)):
                continue
            for dy in range(-2, 3):
                for dx in range(-2, 3):
                    attendu(cx + dx, cy + dy, 1 if max(abs(dx), abs(dy)) != 1 else 0, 'repère d\'alignement')
    # lignes de synchronisation (ligne 6 et colonne 6, un module sur deux)
    for i in range(8, taille - 8):
        if not reserve[6][i]:
            attendu(i, 6, 1 - i % 2, 'ligne de synchronisation')
        if not reserve[i][6]:
            attendu(6, i, 1 - i % 2, 'ligne de synchronisation')
    attendu(8, taille - 8, 1, 'module noir')

    # informations de format : 15 bits, deux exemplaires (ISO/IEC 18004, 7.9)
    ex1 = [(8, i) for i in range(6)] + [(8, 7), (8, 8), (7, 8)] + [(14 - i, 8) for i in range(9, 15)]
    ex2 = [(taille - 1 - i, 8) for i in range(8)] + [(8, taille - 15 + i) for i in range(8, 15)]
    f1 = sum(m(x, y) << i for i, (x, y) in enumerate(ex1))
    f2 = sum(m(x, y) << i for i, (x, y) in enumerate(ex2))
    for x, y in ex1 + ex2:
        reserve[y][x] = True
    if f1 != f2:
        raise Illisible('format : les deux exemplaires diffèrent')
    f = f1 ^ 0x5412
    if _bch(f >> 10, 5, 0x537, 10) != f & 0x3FF:
        raise Illisible('format : code de contrôle faux')
    niveau, masque = _NIVEAUX[f >> 13], f >> 10 & 7

    # version (à partir de 7) : 18 bits, deux exemplaires (ISO/IEC 18004, 7.10)
    if version >= 7:
        v1 = v2 = 0
        for i in range(18):
            a, b = taille - 11 + i % 3, i // 3
            v1 |= m(a, b) << i
            v2 |= m(b, a) << i
            reserve[b][a] = reserve[a][b] = True
        if v1 != v2:
            raise Illisible('version : les deux exemplaires diffèrent')
        if v1 >> 12 != version or _bch(v1 >> 12, 6, 0x1F25, 12) != v1 & 0xFFF:
            raise Illisible('version : ne correspond pas à la taille, ou code de contrôle faux')

    # mots de code : deux colonnes à la fois, de droite à gauche, en montant puis en descendant
    bits = []
    droite = taille - 1
    monte = True
    while droite >= 1:
        if droite == 6:
            droite = 5
        for k in range(taille):
            y = taille - 1 - k if monte else k
            for x in (droite, droite - 1):
                if not reserve[y][x]:
                    bits.append(m(x, y) ^ (1 if _MASQUES[masque](x, y) else 0))
        monte = not monte
        droite -= 2
    if len(bits) != _nb_modules_de_donnees(version):
        raise Illisible('dessin : nombre de modules de données inattendu')
    n_mots = len(bits) // 8
    if any(bits[n_mots * 8:]):
        raise Illisible('contenu : bits de reste non nuls')
    mots = [sum(bits[i * 8 + j] << (7 - j) for j in range(8)) for i in range(n_mots)]

    # blocs entrelacés : les blocs courts d'abord, les longs ont un mot de données de plus
    n_blocs, n_ec = _BLOCS[niveau][version - 1], _MOTS_EC[niveau][version - 1]
    n_courts = n_blocs - n_mots % n_blocs
    long_court = n_mots // n_blocs - n_ec  # mots de données d'un bloc court
    blocs = [[] for _ in range(n_blocs)]
    i = 0
    for col in range(long_court + 1):
        for b in range(n_blocs):
            if col == long_court and b < n_courts:
                continue
            blocs[b].append(mots[i])
            i += 1
    donnees = [list(b) for b in blocs]
    for col in range(n_ec):
        for b in range(n_blocs):
            blocs[b].append(mots[i])
            i += 1
    if i != n_mots:
        raise Illisible('contenu : découpage en blocs inattendu')
    for k, b in enumerate(blocs):
        if not _syndromes_nuls(b, n_ec):
            raise Illisible(f'correction d\'erreurs : bloc {k + 1} sur {n_blocs} faux (module erroné)')
    octets = bytes(x for d in donnees for x in d)
    return {'contenu': _contenu(octets, version), 'version': version, 'niveau': niveau, 'masque': masque,
            'zone_calme': zone}


def lire_svg(svg):
    grille, unite, cote = modules_du_svg(svg)
    r = lire_modules(grille)
    r['unite'], r['cote'] = unite, cote
    return r


if __name__ == '__main__':
    with open(sys.argv[1], 'rb') as fic:
        try:
            res = lire_svg(fic.read())
        except Illisible as e:
            sys.exit(f'illisible : {e}')
    print(f"version {res['version']}, niveau {res['niveau']}, masque {res['masque']}, zone calme "
          f"{res['zone_calme']}, {res['cote']} points de côté")
    print(res['contenu'].decode('utf-8', 'replace'))
