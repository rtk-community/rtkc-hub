# SPDX-License-Identifier: AGPL-3.0-or-later
"""Chemins par lesquels les oracles Rust (c_port/oracle-station*) lisent la Station Rust de
référence et ses fichiers d'essai. Variante « oracle/ » du dépôt Station.

  python3 -I chemins_oracles.py reecrire <dossier exporté>
      Variante « oracle » seulement, dans la copie exportée (jamais dans le hub) : la Station Rust
      est sous oracle/. Réécrit les seuls chemins qui la visent :
        - Cargo.toml des oracles : path = "../../crates/…"       → "../../oracle/crates/…" ;
        - sources .rs : chaîne "../…/crates/…" (include_str!, build.rs)
                                                                → "../…/oracle/crates/…" ;
        - sources .rs : chaîne "crates/…" (chemin depuis la racine du dépôt, m_toml.rs)
                                                                → "oracle/crates/…".
      Toute autre ligne reste identique ; chaque ligne changée est affichée. Code 1 si une ligne
      changée n'est pas une simple ligne de chemin.

  python3 -I chemins_oracles.py controle <dossier exporté>
      Les deux variantes. Garde : chaque chemin lu par un oracle doit exister dans l'export, sinon
      code 1 avec le fichier, la ligne et le chemin (m_toml.rs saute en silence un fichier absent :
      l'essai perdrait des cas sans le dire). Chemins contrôlés : `path = "…"` des Cargo.toml (depuis
      le dossier de l'oracle), include_str!/include_bytes! (depuis le fichier source), chaînes
      "crates/…", "oracle/…", "deploy/…", "espace-rover/…" des sources (depuis la racine),
      #[path = "…"] (depuis le fichier source), chaînes "../…/crates/…" et semblables hors
      include_* (depuis le dossier de l'oracle, dossier courant de build.rs ; jusqu'au dossier
      seulement si le nom est calculé, « {f} »). Variante « oracle » (oracle/ présent) : aucune
      chaîne ne doit plus viser crates/ sans passer par oracle/ (réécriture manquée).
"""
import glob
import os
import re
import sys

RACINE_REL = r'(?:crates|oracle|deploy|espace-rover)/[^"]*'
#  Chaîne qui remonte de dossier en dossier vers un dossier de la racine (build.rs, ou chemin
#  lu depuis le dossier de l'oracle).
REMONTE = r'(?:\.\./)+(?:crates|oracle|deploy|espace-rover)/[^"]*'


def fichiers(racine):
    for o in sorted(glob.glob(os.path.join(racine, 'c_port/oracle-station*'))):
        yield os.path.join(o, 'Cargo.toml'), 'toml'
        for r in sorted(glob.glob(os.path.join(o, '**/*.rs'), recursive=True)):
            yield r, 'rs'


def reecrire(racine):
    regles = {
        'toml': [(r'(\bpath\s*=\s*")\.\./\.\./crates/', r'\1../../oracle/crates/')],
        'rs': [(r'("(?:\.\./)+)crates/', r'\1oracle/crates/'),
               (r'"crates/', r'"oracle/crates/')],
    }
    n = 0
    for f, sorte in fichiers(racine):
        avant = open(f, encoding='utf-8').read().split('\n')
        apres = []
        for k, l in enumerate(avant, 1):
            m = l
            for a, b in regles[sorte]:
                m = re.sub(a, b, m)
            if m != l:
                # Seule différence permise : « oracle/ » inséré devant « crates/ ».
                if m.replace('oracle/crates/', 'crates/') != l:
                    print('ligne changée autrement que par son chemin : %s:%d' % (f, k))
                    return 1
                print('%s:%d : %s' % (os.path.relpath(f, racine), k, m.strip()))
                n += 1
            apres.append(m)
        if apres != avant:
            with open(f, 'w', encoding='utf-8', newline='\n') as g:
                g.write('\n'.join(apres))
    print('chemins des oracles réécrits vers oracle/ : %d lignes' % n)
    return 0


def controle(racine):
    vus, manquants, nonreecrits = 0, [], []
    oracle = os.path.isfile(os.path.join(racine, 'oracle/Cargo.toml'))
    for f, sorte in fichiers(racine):
        base = os.path.dirname(f)
        for k, l in enumerate(open(f, encoding='utf-8'), 1):
            if sorte == 'toml':
                chemins = [(c, base) for c in re.findall(r'\bpath\s*=\s*"([^"]+)"', l)]
            else:
                code = l.split('//', 1)[0]
                chemins = [(c, base) for c in re.findall(r'include_(?:str|bytes)!\("([^"]+)"\)', code)]
                chemins += [(c, racine) for c in re.findall(r'"(%s)"' % RACINE_REL, code)]
                chemins += [(c, base) for c in re.findall(r'#\[path\s*=\s*"([^"]+)"\]', code)]
                hors_include = re.sub(r'include_(?:str|bytes)!\("[^"]*"\)', '', code)
                paquet = os.path.dirname(f.split('/src/')[0] + '/') if '/src/' in f else base
                chemins += [(c, paquet) for c in re.findall(r'"(%s)"' % REMONTE, hors_include)]
                if oracle and re.search(r'"(?:\.\./)*crates/', code):
                    nonreecrits.append('%s:%d : %s' % (os.path.relpath(f, racine), k, l.strip()))
            for c, depuis in chemins:
                if '{' in c:  # nom calculé : le dossier doit exister
                    c = os.path.dirname(c.split('{', 1)[0])
                vus += 1
                if not os.path.exists(os.path.normpath(os.path.join(depuis, c))):
                    manquants.append('%s:%d : %s' % (os.path.relpath(f, racine), k, c))
    for m in manquants:
        print('chemin lu par un oracle introuvable : %s' % m)
    for m in nonreecrits:
        print('chemin vers crates/ non réécrit vers oracle/ : %s' % m)
    if manquants or nonreecrits:
        return 1
    if vus == 0:
        print('aucun chemin trouvé : le contrôle ne prouve rien')
        return 1
    print('chemins lus par les oracles : %d, tous présents' % vus)
    return 0


def main():
    if len(sys.argv) == 3 and sys.argv[1] == 'reecrire':
        return reecrire(sys.argv[2])
    if len(sys.argv) == 3 and sys.argv[1] == 'controle':
        return controle(sys.argv[2])
    raise SystemExit(__doc__)


if __name__ == '__main__':
    sys.exit(main())
