# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
"""Comparateur de provenance : quelle part d'un code C se retrouve dans un autre ?

Notice complète : outils/provenance.md. Lancer avec « python3 -I ». Bibliothèque standard seule.

RÈGLE : l'outil lit deux dossiers et n'écrit que des noms de fichiers, des numéros de ligne
du côté « nouveau », des nombres et des pourcentages. Il n'écrit jamais un mot du code lu :
ni texte, ni nom de fonction, ni extrait, ni message d'erreur qui en contienne.

Méthode (version 3 ; la 2 calibrait le seuil fonction sur les fonctions une à une) :
- normalisation : commentaires et espaces retirés ; nombres → N, chaînes → S, caractères → C ;
  mots-clés du C et symboles gardés ; identifiants renommés **dans chaque fenêtre**, par ordre
  d'apparition (premier nom → a, deuxième nom distinct → b…) : renommer ne cache rien, mais la
  structure (quel nom revient où) compte ;
- découpage en unités : chaque définition de fonction, plus le « reste » du fichier
  (déclarations, types, directives du préprocesseur) ;
- empreintes : fenêtres glissantes de 12 mots dans chaque unité, empreinte de 64 bits ;
- part d'une unité U du nouveau = meilleure part de ses empreintes retrouvée dans **une même
  unité** de l'ancien ;
- part d'un fichier du nouveau = moyenne des parts de ses unités, pondérée par leur nombre
  d'empreintes ;
- fonctions « évaluées » : au moins 20 empreintes ; on écrit leur part une à une.
"""
import argparse, collections, hashlib, math, os, re, sys

K = 12
MIN_FONCTION = 20
VERSION = 'provenance v3'

MOTS_CLES = frozenset("""auto break case char const continue default do double else enum extern
float for goto if inline int long register restrict return short signed sizeof static struct
switch typedef union unsigned void volatile while _Alignas _Alignof _Atomic _BitInt _Bool
_Complex _Decimal128 _Decimal32 _Decimal64 _Generic _Imaginary _Noreturn _Static_assert
_Thread_local alignas alignof bool constexpr false nullptr static_assert thread_local true
typeof typeof_unqual""".split())

LEXEME = re.compile(r'''
 (?P<nl>\n)
|(?P<ws>[ \t\r\f\v]+|\\\n)
|(?P<lc>//[^\n]*)
|(?P<bc>/\*.*?\*/)
|(?P<str>(?:u8|[uUL])?"(?:\\.|[^"\\\n])*")
|(?P<chr>(?:u8|[uUL])?'(?:\\.|[^'\\\n])*')
|(?P<num>\.?[0-9](?:[eEpP][+-]|[0-9a-zA-Z_.'])*)
|(?P<id>[A-Za-z_][A-Za-z0-9_]*)
|(?P<pp>\#\#|\#)
|(?P<op>\.\.\.|<<=|>>=|->|\+\+|--|<<|>>|<=|>=|==|!=|&&|\|\||[-+*/%&|^]=|::|[][(){}.&*+\-~!/%<>^|?:;=,])
|(?P<autre>.)
''', re.S | re.X)

# Un mot normalisé : (genre, valeur). genre 'i' = identifiant (valeur gardée en mémoire seulement
# pour le renommage par fenêtre ; jamais écrite) ; 'm' = mot fixe (mot-clé, symbole, N, S, C).

def lexemes(texte):
    """Rend (mots hors préprocesseur avec leur ligne, mots des directives du préprocesseur)."""
    code, pp = [], []
    ligne, debut_ligne, dans_pp = 1, True, False
    for m in LEXEME.finditer(texte):
        g = m.lastgroup
        v = m.group()
        if g == 'nl':
            ligne += 1
            debut_ligne, dans_pp = True, False
            continue
        if g in ('ws', 'lc', 'bc'):
            ligne += v.count('\n')
            continue
        if g == 'pp' and debut_ligne:
            dans_pp = True
        debut_ligne = False
        if g == 'str': mot = ('m', 'S')
        elif g == 'chr': mot = ('m', 'C')
        elif g == 'num': mot = ('m', 'N')
        elif g == 'id': mot = ('m', v) if v in MOTS_CLES else ('i', v)
        elif g in ('pp', 'op'): mot = ('m', v)
        else: mot = ('m', '?')
        (pp if dans_pp else code).append((mot, ligne))
    return code, pp

def unites(texte):
    """Découpe en unités : [(ligne, est_fonction, [mots])]. La dernière est le « reste »."""
    code, pp = lexemes(texte)
    res, reste = [], [m for m, _ in pp]
    i, n, debut = 0, len(code), 0
    while i < n:
        mot = code[i][0]
        if mot == ('m', ';') or mot == ('m', '}'):
            reste.extend(m for m, _ in code[debut:i + 1])
            i += 1
            debut = i
            continue
        if mot == ('m', '{'):
            fonction = i > 0 and code[i - 1][0] == ('m', ')')
            prof, j = 0, i
            while j < n:
                if code[j][0] == ('m', '{'): prof += 1
                elif code[j][0] == ('m', '}'):
                    prof -= 1
                    if prof == 0: break
                j += 1
            if fonction:
                res.append((code[debut][1], True, [m for m, _ in code[debut:j + 1]]))
            else:
                reste.extend(m for m, _ in code[debut:j + 1])
            i = j + 1
            debut = i
            continue
        i += 1
    reste.extend(m for m, _ in code[debut:])
    res.append((0, False, reste))
    return res

def empreintes(mots):
    vues = set()
    for d in range(len(mots) - K + 1):
        noms, parts = {}, []
        for genre, v in mots[d:d + K]:
            if genre == 'i':
                parts.append('\x01%d' % noms.setdefault(v, len(noms)))
            else:
                parts.append(v)
        vues.add(hashlib.blake2b('\x1f'.join(parts).encode(), digest_size=8).digest())
    return vues

def fichiers_c(racine):
    res = []
    for d, sous, fs in os.walk(racine):
        sous.sort()
        for f in fs:
            if f.endswith(('.c', '.h')):
                res.append(os.path.relpath(os.path.join(d, f), racine))
    return sorted(res)

def lire(racine, rel):
    """Rend [(ligne, est_fonction, empreintes)] ou le nom de l'erreur (jamais son texte)."""
    try:
        with open(os.path.join(racine, rel), 'rb') as f:
            texte = f.read().decode('utf-8', 'replace')
        return [(l, fn, empreintes(m)) for l, fn, m in unites(texte)]
    except Exception as e:  # le texte d'une exception peut contenir du code : jamais écrit
        return type(e).__name__

def comparer(nouveau, ancien, sortie, seuils):
    if not os.path.isdir(nouveau) or not os.path.isdir(ancien):
        print('dossier introuvable', file=sys.stderr)
        return 2
    anciens = fichiers_c(ancien)
    unites_anciennes = []  # (fichier, taille)
    index = collections.defaultdict(list)
    illisibles = 0
    for rel in anciens:
        u = lire(ancien, rel)
        if isinstance(u, str):
            illisibles += 1
            continue
        for _, _, e in u:
            if not e: continue
            num = len(unites_anciennes)
            unites_anciennes.append(rel)
            for h in e:
                index[h].append(num)
    lignes_f, lignes_u = [], []
    nouveaux = fichiers_c(nouveau)
    for rel in nouveaux:
        u = lire(nouveau, rel)
        if isinstance(u, str):
            lignes_f.append([rel, '', '', '', 0, 'non évaluable (fichier illisible : %s)' % u])
            continue
        poids_total, somme, par_fichier, meilleure_f, nb_f = 0, 0.0, collections.Counter(), None, 0
        for ligne, fonction, e in u:
            if not e: continue
            compte = collections.Counter()
            for h in e:
                for num in index.get(h, ()):
                    compte[num] += 1
            if compte:
                num, nb = max(compte.items(), key=lambda kv: (kv[1], -kv[0]))
                part, fich = 100.0 * nb / len(e), unites_anciennes[num]
            else:
                part, fich, nb = 0.0, '', 0
            poids_total += len(e)
            somme += part * len(e)
            if fich: par_fichier[fich] += nb
            if fonction and len(e) >= MIN_FONCTION:
                nb_f += 1
                lignes_u.append([rel, ligne, fich, part, len(e)])
                meilleure_f = part if meilleure_f is None else max(meilleure_f, part)
        if poids_total == 0:
            lignes_f.append([rel, '', '', '', 0, 'non évaluable (moins de %d mots)' % K])
            continue
        part_f = somme / poids_total
        meilleur = max(par_fichier.items(), key=lambda kv: (kv[1], kv[0]))[0] if par_fichier else ''
        verdict = ''
        if seuils:
            haut = part_f > seuils[0] or (meilleure_f is not None and meilleure_f > seuils[1])
            verdict = 'à examiner' if haut else 'tenu'
        lignes_f.append([rel, meilleur, part_f, meilleure_f, nb_f, verdict])
    with open(sortie, 'w') as f:
        f.write('# %s ; fenêtre %d ; fonction évaluée si >= %d empreintes ; nouveau %d fichiers ; '
                'ancien %d fichiers (%d illisibles)\n' % (VERSION, K, MIN_FONCTION, len(nouveaux),
                                                        len(anciens), illisibles))
        fmt = lambda x: '' if x == '' or x is None else '%.2f' % x
        for r in lignes_f:
            f.write('fichier\t%s\t%s\t%s\t%s\t%d\t%s\n' % (r[0], r[1], fmt(r[2]), fmt(r[3]), r[4], r[5]))
        for r in lignes_u:
            f.write('fonction\t%s\t%d\t%s\t%.2f\t%d\n' % (r[0], r[1], r[2], r[3], r[4]))
    nev = sum(1 for r in lignes_f if r[5].startswith('non évaluable'))
    print('%s : nouveau %d fichiers (%d non évaluables), %d fonctions évaluées ; ancien %d fichiers '
          '(%d illisibles) ; résultats : %s' % (VERSION, len(nouveaux), nev, len(lignes_u),
                                                 len(anciens), illisibles, sortie))
    if seuils:
        ex = sum(1 for r in lignes_f if r[5] in ('à examiner',) or r[5].startswith('non évaluable'))
        print('seuils %.2f %% (fichier) et %.2f %% (fonction) : %d fichier(s) à examiner ou non '
              'évaluable(s)' % (seuils[0], seuils[1], ex))
    return 0

def centile95(valeurs):
    v = sorted(valeurs)
    return v[math.ceil(0.95 * len(v)) - 1] if v else float('nan')

def calibrer(fichiers):
    # « fichiers » : part de chaque fichier (seuil FICHIER de --seuils) ;
    # « meilleure fonction par fichier » : meilleure fonction évaluée de chaque fichier, la
    # grandeur que le verdict compare au seuil FONCTION ;
    # « fonctions une à une » : pour information.
    pf, pm, pu = [], [], []
    for chemin in fichiers:
        with open(chemin) as f:
            for l in f:
                c = l.rstrip('\n').split('\t')
                if c[0] == 'fichier' and c[3]:
                    pf.append(float(c[3]))
                    if c[4]:
                        pm.append(float(c[4]))
                elif c[0] == 'fonction':
                    pu.append(float(c[4]))
    for nom, v in (('fichiers', pf), ('meilleure fonction par fichier', pm),
                   ('fonctions une à une (pour information)', pu)):
        if not v:
            print('%s : aucune mesure' % nom)
            continue
        p = centile95(v)
        print('%s : %d mesures ; médiane %.2f %% ; 95e centile %.2f %% ; maximum %.2f %% ; '
              'seuil (centile + 10 points) %.2f %%' % (nom, len(v), sorted(v)[len(v) // 2], p,
                                                       max(v), p + 10))
    return 0

def main():
    a = argparse.ArgumentParser(description='Comparateur de provenance (voir outils/provenance.md).')
    a.add_argument('--calibre', nargs='+', metavar='RESULTATS',
                   help='calcule bruit de fond et seuils depuis des fichiers de résultats')
    a.add_argument('--seuils', nargs=2, type=float, metavar=('FICHIER', 'FONCTION'),
                   help='seuils en %% pour écrire les verdicts')
    a.add_argument('dossiers', nargs='*', metavar='NOUVEAU ANCIEN SORTIE')
    o = a.parse_args()
    try:
        if o.calibre:
            return calibrer(o.calibre)
        if len(o.dossiers) != 3:
            a.error('il faut trois chemins : NOUVEAU ANCIEN SORTIE')
        return comparer(o.dossiers[0], o.dossiers[1], o.dossiers[2], o.seuils)
    except Exception as e:  # jamais le texte de l'erreur : il pourrait contenir du code
        print('échec : %s' % type(e).__name__, file=sys.stderr)
        return 3

if __name__ == '__main__':
    sys.exit(main())
