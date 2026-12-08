#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Contre-épreuve de tools/routes_coherence.py : la vraie table passe, chaque défaut introduit
dans une copie est relevé (un contrôle qui ne voit rien ne prouve rien).

  python3 -I tools/essai_routes_coherence.py src/routes_table.c
"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import routes_coherence as rc  # noqa: E402


def premiere_entree(texte, motif=None):
    for ligne in texte.splitlines():
        if rc.ENTREE.match(ligne) and (motif is None or f'"{motif}"' in ligne):
            return ligne
    raise SystemExit(f'aucune entrée {motif or ""} dans la table')


def main():
    texte = Path(sys.argv[1]).read_text(encoding='utf-8')
    passes, echecs = 0, []
    _, ecarts = rc.verifier(texte, 8)
    if ecarts:
        echecs.append(f'la vraie table devrait passer : {ecarts[:3]}')
    else:
        passes += 1
    e0 = premiere_entree(texte)
    m = rc.ENTREE.match(e0)
    mt, motif, fn, lim, nom = m.groups()
    pairing = premiere_entree(texte, '/api/v1/pairing')
    fin = '\t{nullptr, nullptr, nullptr, 0, nullptr},'
    cas = [
        ('route en double', texte.replace(fin, e0 + '\n' + fin)),
        ('méthode inconnue', texte.replace(e0, e0.replace(f'"{mt}"', '"FETCH"', 1))),
        ('gestionnaire qui ne suit pas le nom', texte.replace(e0, e0.replace(f'"{nom}"', '"autre::nom"'))),
        ('limite inconnue', texte.replace(e0, e0.replace(f', {lim}, ', ', 12345, '))),
        ('motif sans « / »', texte.replace(e0, e0.replace(f'"{motif}"', '"' + motif.lstrip('/') + '"', 1))),
        ('attrape-tout au milieu', texte.replace(fin, '\t{"GET", "/x/{*a}/b", mh_h_c_seul_x, 0, "c_seul::x"},\n' + fin)
         .replace('const mh_route mh_routes[]', 'void mh_h_c_seul_x(mh_ctx *c) __attribute__((weak));\n\nconst mh_route mh_routes[]')),
        ('conflit de motifs', texte.replace(fin, '\t{"GET", "/api/v1/bases/{autre}", mh_h_c_seul_x, 0, "c_seul::x"},\n' + fin)
         .replace('const mh_route mh_routes[]', 'void mh_h_c_seul_x(mh_ctx *c) __attribute__((weak));\n\nconst mh_route mh_routes[]')),
        ('route sans déclaration faible', texte.replace(fin, '\t{"GET", "/zz", mh_h_c_seul_zz, 0, "c_seul::zz"},\n' + fin)),
        ('déclaration sans route', texte.replace('const mh_route mh_routes[]', 'void mh_h_c_seul_orphelin(mh_ctx *c) __attribute__((weak));\n\nconst mh_route mh_routes[]')),
        ('entrée mal formée', texte.replace(fin, '\t{"GET", "/zz", mh_h_c_seul_zz},\n' + fin)),
        ('table sans fin', texte.replace(fin, '')),
    ]
    cas.append(('appairage sans MH_LIMIT_PAIRING', texte.replace(pairing, pairing.replace('MH_LIMIT_PAIRING', '0'))))
    for nom_cas, t in cas:
        if t == texte:
            echecs.append(f'{nom_cas} : la copie n\'a pas changé (cas mal écrit)')
            continue
        _, e = rc.verifier(t, 8)
        if e:
            passes += 1
            print(f'  ok    {nom_cas} : relevé ({e[0]})')
        else:
            echecs.append(f'{nom_cas} : non relevé')
    for e in echecs:
        print('  ÉCHEC', e)
    print(f'essai_routes_coherence : {passes} vérifications, {len(echecs)} échec(s)')
    return 1 if echecs else 0


if __name__ == '__main__':
    sys.exit(main())
