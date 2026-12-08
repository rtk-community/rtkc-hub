#!/usr/bin/env python3
"""Table des routes du hub Rust, lue dans crates/hub/src/api/mod.rs (et service_probe_api.rs).

Banc de parité seulement, tant que le hub Rust existe (sortie du Rust, étape 1 :
docs/hub-c/sortie-du-rust.md). src/routes_table.c est désormais une source C éditée à la main ;
cet outil vérifie que ses routes qui ne sont pas « c_seul:: » sont exactement celles du routeur
Rust (mêmes motifs, méthodes, gestionnaires `mh_h_<module>_<fonction>`, limites de corps, même
ordre, donc mêmes 404 et mêmes 405 avec le même en-tête `allow`), et qu'aucune route propre au C
n'a de motif dans le Rust. Le banc (banc/banc.py) lit aussi `toutes()`.

  python3 tools/routes_rust.py ../../crates/hub --verifier src/routes_table.c
  python3 tools/routes_rust.py ../../crates/hub --liste [--verifier src/routes_table.c]   # suivi.md

Sortie du Rust, étape 4 : le routeur Rust est figé dans tests/reference-rust/routes/routes.json
(`--figer FICHIER`, une dernière fois avec le Rust) ; à la place du dossier CRATES_HUB, on donne
alors `--reference FICHIER` (le jeu est vérifié par tools/reference_rust.py avant d'être lu).
"""
import json
import re
import sys
from pathlib import Path

METHODES = ['get', 'post', 'put', 'patch', 'delete']


def chaines_route(texte, prefixe):
    """Rend [(motif, [(méthode, module::fonction)])] dans l'ordre d'apparition."""
    out = []
    for m in re.finditer(r'\.route\(\s*"([^"]+)"\s*,', texte):
        motif = m.group(1)
        # Expression jusqu'à la parenthèse fermante de .route(
        i, prof = m.end(), 1
        while prof and i < len(texte):
            if texte[i] == '(':
                prof += 1
            elif texte[i] == ')':
                prof -= 1
            i += 1
        expr = texte[m.end():i - 1]
        meths = []
        for mm in re.finditer(r'(?:^|[\s.])(' + '|'.join(METHODES) + r')\(\s*([A-Za-z0-9_:]+)', expr):
            meths.append((mm.group(1).upper(), mm.group(2)))
        if meths:
            out.append((prefixe + motif, meths))
    return out


def toutes(racine):
    if Path(racine).is_file():
        return [(m, [tuple(x) for x in meths]) for m, meths in json.loads(Path(racine).read_text())['routes']]
    api = (racine / 'src/api/mod.rs').read_text()
    sonde = (racine / 'src/service_probe_api.rs').read_text()
    # Fonctions-routeurs de mod.rs : rover_routes(), pairing_routes(), router()
    routes = []
    corps_router = api[api.index('pub fn router('):]
    nested_end = corps_router.index('Router::new()\n        .nest(')
    api_part = corps_router[:nested_end]
    top_part = corps_router[nested_end:]
    rover = api[api.index('fn rover_routes()'):api.index('fn pairing_routes()')]
    pairing = api[api.index('fn pairing_routes()'):api.index('async fn garde_navigateur')]
    for nom, txt, pre in [('auth/api', api_part, '/api/v1'), ('rover', rover, '/api/v1'),
                          ('pairing', pairing, '/api/v1'),
                          ('sonde', sonde[sonde.index('pub fn routes'):], '/api/v1'),
                          ('racine', top_part, '')]:
        for motif, meths in chaines_route(txt, pre):
            routes.append((nom, motif, [(mt, f if '::' in f else ('service_probe_api::' + f if nom == 'sonde' else f)) for mt, f in meths]))
    # Ordre d'axum pour `allow` : par motif, méthodes dans l'ordre d'ajout ; motifs fusionnés.
    par_motif = {}
    ordre = []
    for nom, motif, meths in routes:
        if motif not in par_motif:
            par_motif[motif] = []
            ordre.append(motif)
        par_motif[motif] += meths
    return [(m, par_motif[m]) for m in ordre]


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


def attendues(racine, table):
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


def exterieur(racine):
    """Motifs des routes déclarées sur le routeur extérieur (hors du `nest("/api/v1")`)."""
    if Path(racine).is_file():
        return json.loads(Path(racine).read_text())['exterieur']
    api_mod = (racine / 'src/api/mod.rs').read_text()
    return [m for m, _ in chaines_route(api_mod[api_mod.index('Router::new()\n        .nest('):], '')]


def main():
    if sys.argv[1] == '--reference':
        sys.path.insert(0, str(Path(__file__).resolve().parent))
        import reference_rust
        racine = reference_rust.charger(Path(sys.argv[2]).parent) / Path(sys.argv[2]).name
        del sys.argv[1]
    else:
        racine = Path(sys.argv[1])
    if '--figer' in sys.argv:
        f = Path(sys.argv[sys.argv.index('--figer') + 1])
        f.parent.mkdir(parents=True, exist_ok=True)
        f.write_text(json.dumps({'routes': toutes(racine), 'exterieur': exterieur(racine)}, ensure_ascii=False, indent=0) + '\n')
        return 0
    table = toutes(racine)
    if '--liste' in sys.argv:
        for motif, meths in table:
            for mt, f in meths:
                print(f'| `{mt} {motif}` | `{f}` |')
        if '--verifier' in sys.argv:
            for mt, motif, _, _, f in table_c(sys.argv[sys.argv.index('--verifier') + 1]):
                if f.startswith('c_seul::'):
                    print(f'| `{mt} {motif}` | aucune (`{f}`, hub C seulement) |')
        return
    if '--verifier' not in sys.argv:
        sys.exit('usage : routes_rust.py CRATES_HUB --verifier src/routes_table.c [--liste]')
    # Routes de l'API déclarées sur le routeur extérieur (hors du `nest("/api/v1")`) : chacune a sa
    # propre limite de corps, au-delà de la limite générale. Le routeur C s'y fie pour leur 405 (corps
    # vide, comme axum hors du routeur imbriqué) : une route extérieure sans limite connue arrête tout.
    for motif in exterieur(racine):
        if motif.startswith('/api/v1/') and motif not in LIMITES:
            sys.exit(f'{motif} : route de l\'API hors du routeur imbriqué sans limite connue (LIMITES)')
    c = table_c(sys.argv[sys.argv.index('--verifier') + 1])
    rust_c = [e for e in c if not e[4].startswith('c_seul::')]
    seul_c = [e for e in c if e[4].startswith('c_seul::')]
    rust = attendues(racine, table)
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
