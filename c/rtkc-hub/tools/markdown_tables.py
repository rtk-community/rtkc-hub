#!/usr/bin/env python3
"""Tables du rendu Markdown (src/md_tables.h), tirées des sources de pulldown-cmark 0.12.2 (la
version du Cargo.lock racine) et de la table de repliement de casse d'unicase 2.10.0 :

  - entités HTML5 (src/entities.rs : ENTITIES), triées comme dans le Rust (recherche dichotomique
    sur les octets du nom) ;
  - ponctuation CommonMark (src/puncttable.rs : PUNCT_MASKS_ASCII, PUNCT_TAB, PUNCT_MASKS) ;
  - repliement de casse d'UniCase (comparaison des étiquettes de liens) : sortie de
    `hub-markdown-oracle fold` (oracle-markdown/).

    python3 -I tools/markdown_tables.py ~/.cargo/registry/src/*/pulldown-cmark-0.12.2/src FOLD \\
        > src/md_tables.h
"""
import re
import sys
from pathlib import Path


def c_str(b):
    out = []
    for x in b:
        if 0x20 <= x < 0x7f and x not in (0x22, 0x5c, 0x3f):
            out.append(chr(x))
        else:
            out.append('\\%03o' % x)
    return '"' + ''.join(out) + '"'


def rust_str(s):
    """Littéral Rust "…" fait de \\u{XXXX} et de caractères ASCII → octets UTF-8."""
    r = []
    i = 0
    while i < len(s):
        if s.startswith('\\u{', i):
            j = s.index('}', i)
            r.append(chr(int(s[i + 3:j], 16)))
            i = j + 1
        elif s[i] == '\\':
            r.append({'n': '\n', '"': '"', '\\': '\\', 't': '\t'}[s[i + 1]])
            i += 2
        else:
            r.append(s[i])
            i += 1
    return ''.join(r).encode()


def array(src, name):
    m = re.search(r'const ' + name + r': \[u16; (\d+)\] = \[(.*?)\];', src, re.S)
    vals = [int(v, 0) for v in re.findall(r'(0x[0-9a-fA-F]+|\d+),', m.group(2))]
    assert len(vals) == int(m.group(1)), name
    return vals


def main():
    src = Path(sys.argv[1])
    ent = (src / 'entities.rs').read_text()
    pairs = re.findall(r'\(b"([A-Za-z0-9]+)", "((?:[^"\\]|\\.)*)"\)', ent)
    n_decl = int(re.search(r'ENTITIES: \[\(&\[u8\], &str\); (\d+)\]', ent).group(1))
    assert len(pairs) == n_decl
    names = [p[0].encode() for p in pairs]
    assert names == sorted(names), 'entités non triées'
    punct = (src / 'puncttable.rs').read_text()
    ascii_ = array(punct, 'PUNCT_MASKS_ASCII')
    tab = array(punct, 'PUNCT_TAB')
    masks = array(punct, 'PUNCT_MASKS')
    folds = []
    for line in Path(sys.argv[2]).read_text().splitlines():
        v = [int(x, 16) for x in line.split()]
        assert 2 <= len(v) <= 4
        folds.append(v + [0] * (4 - len(v)))
    assert folds == sorted(folds)

    p = print
    p('/* SPDX-License-Identifier: AGPL-3.0-or-later')
    p(' * Copyright (C) 2024-2026 RTK Community */')
    p('/* Produit par tools/markdown_tables.py : tables de pulldown-cmark 0.12.2 (licence MIT,')
    p(' * src/entities.rs et src/puncttable.rs) et repliement de casse d\'unicase 2.10.0 (licence MIT ou')
    p(' * Apache-2.0). Ne pas modifier à la main. */')
    p('#ifndef MH_MD_TABLES_H\n#define MH_MD_TABLES_H\n')
    p('#include <stdint.h>\n')
    p('typedef struct {\n\tconst char *name;\n\tconst char *value;\n} md_entity;\n')
    p(f'#define MD_N_ENTITIES {len(pairs)}')
    p('static const md_entity md_entities[MD_N_ENTITIES] = {')
    for name, val in pairs:
        p(f'\t{{"{name}", {c_str(rust_str(val))}}},')
    p('};\n')
    p('static const uint16_t md_punct_ascii[8] = {')
    p('\t' + ', '.join('0x%04x' % v for v in ascii_))
    p('};\n')
    p(f'#define MD_N_PUNCT {len(tab)}')
    p('static const uint16_t md_punct_tab[MD_N_PUNCT] = {')
    for i in range(0, len(tab), 12):
        p('\t' + ', '.join('0x%04x' % v for v in tab[i:i + 12]) + ',')
    p('};\n')
    p('static const uint16_t md_punct_masks[MD_N_PUNCT] = {')
    for i in range(0, len(masks), 12):
        p('\t' + ', '.join('0x%04x' % v for v in masks[i:i + 12]) + ',')
    p('};\n')
    p('/* Caractère, puis son repliement (1 à 3 caractères, 0 au-delà), trié par caractère. */')
    p(f'#define MD_N_FOLD {len(folds)}')
    p('static const uint32_t md_fold[MD_N_FOLD][4] = {')
    for f in folds:
        p('\t{' + ', '.join('0x%x' % v for v in f) + '},')
    p('};\n')
    p('#endif')


if __name__ == '__main__':
    main()
