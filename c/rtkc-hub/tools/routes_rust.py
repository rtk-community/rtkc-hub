#!/usr/bin/env python3
"""Table des routes du hub Rust, lue dans crates/hub/src/api/mod.rs (et service_probe_api.rs).

Produit src/routes_table.c : chaque route Rust y figure avec un gestionnaire C nommé
`mh_h_<module>_<fonction>`, déclaré « faible » : tant qu'il n'est pas écrit, le pointeur est nul
et le hub C répond 501 « route non convertie ». Ainsi le routeur C connaît TOUTES les routes
(mêmes 404, mêmes 405 avec le même en-tête `allow`), et convertir une route revient à écrire
une fonction.

  python3 tools/routes_rust.py ../../crates/hub > src/routes_table.c
  python3 tools/routes_rust.py ../../crates/hub --liste      # tableau Markdown (suivi.md)
"""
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


# Routes propres au hub C (différence voulue, décision du 02/12/2026 : aucune fonction nouvelle
# en Rust). Absentes du hub Rust (404) ; ajoutées à la table du C seulement, jamais à `toutes()`
# (le banc compare les routes du Rust). Gestionnaires écrits dans src/routes_static.c (carte VBS),
# src/routes_caster.c (points de montage virtuels NEAR, NEAR4, VBS du caster) et
# src/routes_maintenance.c (fenêtres de maintenance déclarées, fermées sans MH_MAINTENANCE_DIR),
# src/routes_bascule.c (réglages du contrôle de bascule, fermés sans MH_BASCULE_DIR) et
# src/routes_securite.c (réglage de la politique de sécurité de contenu et relevé des violations),
# src/routes_vbs_vigie.c (vigie du VBS : décisions de vbsd par cellule, distance des rovers au centre, réglage éteint par défaut),
# src/routes_bases_live.c (bases qui diffusent maintenant, d'après le caster),
# src/routes_bases_journal.c (journal des bases et réglages des données des bases) et
# src/routes_rovers_mouvement.c (mouvement et type deviné des rovers, hauteur au-dessus du sol d'après
# les tuiles SRTM ; réglages éteints par défaut) et src/routes_altimetrie.c (réglages du géoïde et du
# relief : altitude des bases au-dessus de la mer, éteinte par défaut ; sources de la hauteur des rovers),
# src/routes_rover_messages.c (retrait d'un message aux rovers, réglage éteint par défaut),
# src/routes_age_corrections.c (âge des corrections vu par les rovers, réglage éteint par défaut).
ROUTES_C_SEUL = [
    ('GET', '/vendor/echarts/{*name}', 'c_seul::vendor_echarts'),
    ('GET', '/geo/{*name}', 'c_seul::geo'),
    ('GET', '/polices/{*name}', 'c_seul::polices'),
    ('GET', '/api/v1/caster/virtual', 'c_seul::caster_virtual'),
    # Rovers simultanés (pages Vigie), calculés de la table traffic : donnees_simultanes.c.
    ('GET', '/api/v1/stats/network/concurrent', 'c_seul::stats_concurrent'),
    ('GET', '/api/v1/stats/network/peaks', 'c_seul::stats_peaks'),
    ('GET', '/api/v1/vbs/vigie/settings', 'c_seul::vbs_vigie_reglage_lire'),
    ('PUT', '/api/v1/vbs/vigie/settings', 'c_seul::vbs_vigie_reglage_regler'),
    ('GET', '/api/v1/vbs/vigie/cells', 'c_seul::vbs_vigie_cellules'),
    ('GET', '/api/v1/vbs/vigie/rovers', 'c_seul::vbs_vigie_rovers'),
    ('GET', '/api/v1/maintenance/windows', 'c_seul::maintenance_list'),
    ('POST', '/api/v1/maintenance/windows', 'c_seul::maintenance_create'),
    ('POST', '/api/v1/maintenance/windows/{id}/cancel', 'c_seul::maintenance_cancel'),
    ('GET', '/api/v1/bascule/controle', 'c_seul::bascule_get'),
    ('PUT', '/api/v1/bascule/controle', 'c_seul::bascule_put'),
    # Débits par lien (pages Vigie), calculés de la table traffic : donnees_flux.c.
    ('GET', '/api/v1/stats/flows', 'c_seul::stats_flows'),
    ('GET', '/api/v1/security/csp', 'c_seul::securite_csp_lire'),
    ('PUT', '/api/v1/security/csp', 'c_seul::securite_csp_regler'),
    ('POST', '/api/v1/security/csp-reports', 'c_seul::securite_csp_rapport'),
    ('GET', '/api/v1/conservation', 'c_seul::conservation_lire'),
    ('PUT', '/api/v1/conservation', 'c_seul::conservation_regler'),
    # src/routes_vbs_journal.c : durée du journal de vbsd (journal.conf lu par son conteneur).
    ('GET', '/api/v1/vbs/journal/settings', 'c_seul::vbs_journal_reglage_lire'),
    ('PUT', '/api/v1/vbs/journal/settings', 'c_seul::vbs_journal_reglage_regler'),
    # src/routes_vbs_zones.c : forme et surface des tuiles de vbsd par zone (zones.txt, --zones).
    ('GET', '/api/v1/vbs/zones/settings', 'c_seul::vbs_zones_reglage_lire'),
    ('PUT', '/api/v1/vbs/zones/settings', 'c_seul::vbs_zones_reglage_regler'),
    ('GET', '/api/v1/roles', 'c_seul::roles'),
    ('POST', '/api/v1/users/{id}/remind', 'c_seul::users_remind'),
    ('GET', '/api/v1/legal', 'c_seul::legal_list'),
    ('PUT', '/api/v1/legal/fields', 'c_seul::legal_fields'),
    ('GET', '/api/v1/legal/{kind}', 'c_seul::legal_get'),
    ('PUT', '/api/v1/legal/{kind}', 'c_seul::legal_put'),
    ('POST', '/api/v1/legal/{kind}/publish', 'c_seul::legal_publish'),
    ('GET', '/api/v1/legal/{kind}/public', 'c_seul::legal_public'),
    ('GET', '/api/v1/bascule/assistant', 'c_seul::secours_lire'),
    ('PUT', '/api/v1/bascule/assistant', 'c_seul::secours_regler'),
    ('GET', '/api/v1/host/scheduled', 'c_seul::planif_lire'),
    ('PUT', '/api/v1/host/scheduled', 'c_seul::planif_regler'),
    ('POST', '/api/v1/host/scheduled', 'c_seul::planif_ajouter'),
    ('DELETE', '/api/v1/host/scheduled/{id}', 'c_seul::planif_retirer'),
    ('GET', '/api/v1/caster/settings', 'c_seul::caster_settings'),
    # Données des maquettes Vigie, chantier B (src/routes_bases_live.c…).
    ('GET', '/api/v1/bases-live', 'c_seul::bases_live'),
    ('GET', '/api/v1/bases-settings', 'c_seul::bases_reglages_lire'),
    ('PUT', '/api/v1/bases-settings', 'c_seul::bases_reglages_regler'),
    ('GET', '/api/v1/bases/{mp}/events', 'c_seul::bases_events'),
    ('GET', '/api/v1/bases-extras', 'c_seul::bases_extras'),
    ('PUT', '/api/v1/bases/{mp}/situation', 'c_seul::bases_situation'),
    ('POST', '/api/v1/bases/{mp}/notify-owner', 'c_seul::bases_notify_owner'),
    ('GET', '/api/v1/bases/{mp}/receivers', 'c_seul::bases_receivers'),
    ('GET', '/api/v1/rovers/motion', 'c_seul::rovers_mouvement'),
    ('GET', '/api/v1/rovers/motion/settings', 'c_seul::rovers_mouvement_reglage_lire'),
    ('PUT', '/api/v1/rovers/motion/settings', 'c_seul::rovers_mouvement_reglage_regler'),
    ('GET', '/api/v1/rovers/kinds/rules', 'c_seul::rovers_types_regles_lire'),
    ('PUT', '/api/v1/rovers/kinds/rules', 'c_seul::rovers_types_regles_regler'),
    ('GET', '/api/v1/rovers/export.csv', 'c_seul::rovers_export_csv'),
    ('GET', '/api/v1/rovers/agl/settings', 'c_seul::rovers_agl_reglage_lire'),
    ('PUT', '/api/v1/rovers/agl/settings', 'c_seul::rovers_agl_reglage_regler'),
    ('GET', '/api/v1/altimetry/settings', 'c_seul::altimetrie_lire'),
    ('PUT', '/api/v1/altimetry/settings', 'c_seul::altimetrie_regler'),
    ('GET', '/api/v1/rover-messages/settings', 'c_seul::rover_messages_reglage_lire'),
    ('PUT', '/api/v1/rover-messages/settings', 'c_seul::rover_messages_reglage_regler'),
    ('GET', '/api/v1/rover-messages/history', 'c_seul::rover_messages_historique'),
    ('DELETE', '/api/v1/rover-messages/{id}', 'c_seul::rover_messages_retirer'),
    ('GET', '/api/v1/stats/corrections-age/settings', 'c_seul::age_corrections_reglage_lire'),
    ('PUT', '/api/v1/stats/corrections-age/settings', 'c_seul::age_corrections_reglage_regler'),
    # Données des pages Vigie : collectes et disponibilité des bases (src/donnees_collectes.c, donnees_dispo.c).
    ('GET', '/api/v1/collectes', 'c_seul::collectes_lire'),
    ('PUT', '/api/v1/collectes/{name}', 'c_seul::collectes_regler'),
    ('GET', '/api/v1/stats/availability', 'c_seul::stats_availability'),
    # Rovers distincts et heures servies (pages Vigie) : donnees_distincts.c.
    ('GET', '/api/v1/stats/rovers/distinct', 'c_seul::stats_rovers_distinct'),
    # Messages RTCM par type (pages Vigie) : donnees_rtcm.c.
    ('GET', '/api/v1/stats/rtcm/counts', 'c_seul::stats_rtcm_counts'),
    # Historique des écarts des sources SSR (page SSR) : donnees_ssr.c.
    ('GET', '/api/v1/ssr/history', 'c_seul::ssr_history'),
]


def nom_c(fonction):
    return 'mh_h_' + fonction.replace('::', '_')


LIMITES = {
    '/api/v1/rover/ppk': 'MH_LIMIT_ROVER_PPK',
    '/api/v1/updates/releases/upload': 'MH_LIMIT_RELEASE',
    '/api/v1/receivers/firmwares/upload': 'MH_LIMIT_FIRMWARE',
}


def main():
    racine = Path(sys.argv[1])
    table = toutes(racine)
    if '--liste' in sys.argv:
        for motif, meths in table:
            for mt, f in meths:
                print(f'| `{mt} {motif}` | `{f}` |')
        for mt, motif, f in ROUTES_C_SEUL:
            print(f'| `{mt} {motif}` | aucune (`{f}`, hub C seulement) |')
        return
    motifs_rust = {m for m, _ in table}
    for _, motif, _ in ROUTES_C_SEUL:
        if motif in motifs_rust:
            sys.exit(f'{motif} : route propre au C qui existe maintenant dans le Rust (retirer de ROUTES_C_SEUL)')
    # Routes de l'API déclarées sur le routeur extérieur (hors du `nest("/api/v1")`) : chacune a sa
    # propre limite de corps, au-delà de la limite générale. Le routeur C s'y fie pour leur 405 (corps
    # vide, comme axum hors du routeur imbriqué) : une route extérieure sans limite connue arrête tout.
    api_mod = (racine / 'src/api/mod.rs').read_text()
    exterieur = api_mod[api_mod.index('Router::new()\n        .nest('):]
    for motif, _ in chaines_route(exterieur, ''):
        if motif.startswith('/api/v1/') and motif not in LIMITES:
            sys.exit(f'{motif} : route de l\'API hors du routeur imbriqué sans limite connue (LIMITES)')
    fonctions = sorted({f for _, meths in table for _, f in meths} | {f for _, _, f in ROUTES_C_SEUL})
    print('/* Produit par tools/routes_rust.py depuis crates/hub/src/api/mod.rs : NE PAS MODIFIER À LA MAIN.')
    print(f' * {sum(len(m) for _, m in table)} routes, {len(table)} motifs ; puis {len(ROUTES_C_SEUL)} routes propres au hub C')
    print(' * (ROUTES_C_SEUL : différence voulue, absentes du hub Rust). */')
    print('#include "routes.h"\n')
    for f in fonctions:
        print(f'void {nom_c(f)}(mh_ctx *c) __attribute__((weak));')
    print('\nconst mh_route mh_routes[] = {')
    for motif, meths in table:
        lim = LIMITES.get(motif, '0')
        # pairing_routes() : RequestBodyLimitLayer::new(16 * 1024) sur l'appairage et l'enrôlement.
        if motif.startswith(('/api/v1/pairing', '/api/v1/station-enrollment/')):
            lim = 'MH_LIMIT_PAIRING'
        for mt, f in meths:
            print(f'\t{{"{mt}", "{motif}", {nom_c(f)}, {lim}, "{f}"}},')
    print('\t/* Propres au hub C (ROUTES_C_SEUL de tools/routes_rust.py) : absentes du hub Rust. */')
    for mt, motif, f in ROUTES_C_SEUL:
        print(f'\t{{"{mt}", "{motif}", {nom_c(f)}, 0, "{f}"}},')
    print('\t{nullptr, nullptr, nullptr, 0, nullptr},')
    print('};')


if __name__ == '__main__':
    main()
