#!/usr/bin/env python3
"""Produit src/frontal_oids.h : noms courts des OID du registre de x509-parser 0.18.1.

x509-parser affiche un nom distinctif (X509Name, Display) avec, pour chaque attribut, son
abréviation (CN, C, L, ST, O, OU, DC, Email), sinon le nom court du registre
`OidRegistry::default().with_all_crypto().with_x509()` (oid-registry 0.8.1 : domaines pkcs1,
x962, kdf, nist-algs, pkcs7, pkcs9, pkcs12, x509, insérés dans cet ordre, le dernier l'emporte),
plus « id-mgf1 » ajouté par x509-parser. La table est indexée par le contenu DER de l'OID.

    python3 -I tools/oid_tables.py ~/.cargo/registry/src/*/oid-registry-0.8.1/assets/oid_db.txt > src/frontal_oids.h
"""
import sys

ORDRE = ['pkcs1', 'x962', 'kdf', 'nist-algs', 'pkcs7', 'pkcs9', 'pkcs12', 'x509']


def der(dotted):
    arcs = [int(x) for x in dotted.split('.')]
    subs = [arcs[0] * 40 + arcs[1]] + arcs[2:]
    out = bytearray()
    for s in subs:
        b = [s & 0x7f]
        s >>= 7
        while s:
            b.append(0x80 | (s & 0x7f))
            s >>= 7
        out += bytes(reversed(b))
    return bytes(out)


def main():
    lignes = [l.rstrip('\n').split('\t') for l in open(sys.argv[1], encoding='utf-8')
              if l.strip() and not l.startswith('#')]
    reg = {}
    for dom in ORDRE:
        for l in lignes:
            if l[0] == dom:
                reg[der(l[2])] = (l[3], l[2])
    reg[der('1.2.840.113549.1.1.8')] = ('id-mgf1', '1.2.840.113549.1.1.8')
    print('/* SPDX-License-Identifier: AGPL-3.0-or-later')
    print(' * Copyright (C) 2024-2026 RTK Community */')
    print('/* Produit par tools/oid_tables.py depuis oid-registry 0.8.1 (assets/oid_db.txt, MIT ou')
    print(' * Apache-2.0) : ne pas éditer. Noms courts du registre de x509-parser 0.18.1. */')
    print('static const struct {\n\tconst char *der; /* contenu DER de l\'OID */\n\tunsigned char n;\n\tconst char *sn;\n} FRONTAL_OIDS[] = {')
    for k in sorted(reg):
        sn, dotted = reg[k]
        esc = ''.join(f'\\x{b:02x}' for b in k)
        print(f'\t{{"{esc}", {len(k)}, "{sn}"}}, /* {dotted} */')
    print('};')


if __name__ == '__main__':
    main()
