#!/usr/bin/env python3
"""Pages HTML produites par `format!` dans le hub Rust, recopiées dans src/pages_rust.h :
le gabarit (chaîne brute r#"…"#) est coupé à chaque {argument}, `{{` et `}}` rendus en `{` et `}`.
Le texte des morceaux est exactement celui que le Rust écrit autour des valeurs.

    python3 -I tools/pages_rust.py ../../crates/hub/src > src/pages_rust.h
    make pages-check     # src/pages_rust.h doit être celui que produit ce script
"""
import re
import sys
from pathlib import Path

# nom C, fichier (sous crates/hub/src), rang de la chaîne brute r#"…"# dans le fichier
PAGES = [
    ('PAGE_PRIVACY', 'api/privacy.rs', 0),
    ('PAGE_HELP', 'api/help.rs', 0),
]


def morceaux(gabarit):
    """[(texte, argument suivant ou None)] : `{{`/`}}` décodés, `{nom}` coupé."""
    out = []
    cur = []
    i = 0
    while i < len(gabarit):
        c = gabarit[i]
        if gabarit.startswith('{{', i) or gabarit.startswith('}}', i):
            cur.append(c)
            i += 2
            continue
        if c == '{':
            j = gabarit.index('}', i)
            out.append((''.join(cur), gabarit[i + 1:j]))
            cur = []
            i = j + 1
            continue
        if c == '}':
            sys.exit('accolade fermante seule dans le gabarit')
        cur.append(c)
        i += 1
    out.append((''.join(cur), None))
    return out


def litteral(s):
    lignes = s.split('\n')
    out = []
    for k, p in enumerate(lignes):
        esc = p.replace('\\', '\\\\').replace('"', '\\"').replace('\t', '\\t')
        dernier = k == len(lignes) - 1
        out.append(f'\t"{esc}{"" if dernier else chr(92) + "n"}"')
    return ' \\\n'.join(out)


def main():
    racine = Path(sys.argv[1])
    print('/* Produit par tools/pages_rust.py depuis le hub Rust : gabarits des pages HTML (format!),')
    print(' * coupés à chaque argument. Ne pas modifier à la main. */')
    print('#ifndef MH_PAGES_RUST_H\n#define MH_PAGES_RUST_H\n')
    for nom, fichier, rang in PAGES:
        src = (racine / fichier).read_text()
        brutes = re.findall(r'r#"(.*?)"#', src, re.S)
        parts = morceaux(brutes[rang])
        print(f'/* {fichier} : chaîne brute {rang}, arguments : '
              f'{", ".join(a for _, a in parts if a)} */')
        for k, (texte, arg) in enumerate(parts):
            suffixe = f' /* puis {{{arg}}} */' if arg else ''
            print(f'#define {nom}_{k}{suffixe} \\\n{litteral(texte)}\n')
        print(f'#define {nom}_N {len(parts)}\n')
    print('#endif')


if __name__ == '__main__':
    main()
