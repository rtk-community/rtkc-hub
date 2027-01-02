#!/usr/bin/env python3
"""Compare la table C à la référence publiée du routeur.

Les motifs, méthodes, gestionnaires, limites et l'ordre des routes du Hub
d'origine doivent correspondre. Les routes propres au C restent distinctes.
Le banc utilise aussi toutes() après contrôle des empreintes.

    python3 -I tools/routes_rust.py --reference tests/reference-rust/routes/routes.json --verifier src/routes_table.c
"""
import argparse
import json
import re
import sys
from pathlib import Path


def toutes(fichier):
    return routes(json.loads(Path(fichier).read_text(encoding='utf-8')))


def routes(reference):
    return [(m, [tuple(x) for x in meths]) for m, meths in reference['routes']]


def nom_c(fonction):
    return 'mh_h_' + fonction.replace('::', '_')


LIMITES = {
    '/api/v1/rover/ppk': 'MH_LIMIT_ROVER_PPK',
    '/api/v1/updates/releases/upload': 'MH_LIMIT_RELEASE',
    '/api/v1/receivers/firmwares/upload': 'MH_LIMIT_FIRMWARE',
}


def table_c(chemin):
    """Entrées de src/routes_table.c : [(méthode, motif, gestionnaire, limite, fonction)]."""
    out = []
    for ligne in Path(chemin).read_text(encoding='utf-8').splitlines():
        m = re.match(r'^\t\{"([A-Z]+)", "([^"]*)", (\w+), (\w+), "([^"]+)"\},$', ligne)
        if m:
            out.append(m.groups())
    return out


def attendues(table):
    """Entrées que le routeur Rust impose à la table C, dans l'ordre."""
    out = []
    for motif, meths in table:
        lim = LIMITES.get(motif, '0')
        # pairing_routes() : RequestBodyLimitLayer::new(16 * 1024) sur l'appairage et l'enrôlement.
        if motif.startswith(('/api/v1/pairing', '/api/v1/station-enrollment/')):
            lim = 'MH_LIMIT_PAIRING'
        for mt, f in meths:
            out.append((mt, motif, nom_c(f), lim, f))
    return out


def main():
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import reference_rust
    controle = argparse.ArgumentParser(description=__doc__)
    controle.add_argument('--reference', type=Path, required=True)
    controle.add_argument('--verifier', type=Path)
    controle.add_argument('--liste', action='store_true')
    args = controle.parse_args()
    if not (args.verifier or args.liste):
        controle.error('préciser --verifier ou --liste')
    fichier = reference_rust.charger(args.reference.parent) / args.reference.name
    reference = json.loads(fichier.read_text(encoding='utf-8'))
    table = routes(reference)
    if args.liste:
        for motif, meths in table:
            for mt, f in meths:
                print(f'| `{mt} {motif}` | `{f}` |')
        if args.verifier:
            for mt, motif, _, _, f in table_c(args.verifier):
                if f.startswith('c_seul::'):
                    print(f'| `{mt} {motif}` | aucune (`{f}`, hub C seulement) |')
        return
    # Routes de l'API déclarées sur le routeur extérieur (hors du `nest("/api/v1")`) : chacune a sa
    # propre limite de corps, au-delà de la limite générale. Le routeur C s'y fie pour leur 405 (corps
    # vide, comme axum hors du routeur imbriqué) : une route extérieure sans limite connue arrête tout.
    for motif in reference['exterieur']:
        if motif.startswith('/api/v1/') and motif not in LIMITES:
            sys.exit(f'{motif} : route de l\'API hors du routeur imbriqué sans limite connue (LIMITES)')
    c = table_c(args.verifier)
    rust_c = [e for e in c if not e[4].startswith('c_seul::')]
    seul_c = [e for e in c if e[4].startswith('c_seul::')]
    rust = attendues(table)
    ecarts = []
    motifs_rust = {m for m, _ in table}
    for mt, motif, _, _, f in seul_c:
        if motif in motifs_rust:
            ecarts.append(f'{mt} {motif} ({f}) : route propre au C dont le motif existe maintenant dans le Rust')
    if rust_c != rust:
        for e in sorted(set(rust) - set(rust_c)):
            ecarts.append(f'absente de la table C : {e[0]} {e[1]} ({e[4]}, limite {e[3]})')
        for e in sorted(set(rust_c) - set(rust)):
            ecarts.append(f'absente du routeur Rust : {e[0]} {e[1]} ({e[4]}, limite {e[3]})')
        if not ecarts:
            ecarts.append('mêmes routes que le Rust, mais pas dans le même ordre (en-tête allow)')
    for e in ecarts:
        print('ÉCART', e)
    print(f'routes-check : {len(rust)} routes du routeur Rust, {len(rust_c)} dans la table C, '
          f'{len(seul_c)} propres au C ; {len(ecarts)} écart(s)')
    return 1 if ecarts else 0


if __name__ == '__main__':
    sys.exit(main())
