/* Contrôles propres au C du lot 3 : surveillance des bases (pointeurs nuls, entrées vides,
 * bases inconnues, liaisons de très grand numéro, libérations), déplacement d'une base du cœur,
 * configuration de surveillance du cœur. */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ge_test/eng.h"
#include "gnss_engine/ge_bases.h"
#include "gnss_engine/ge_netrtk.h"

static void bases_checks(void)
{
    ge_reglages_bases r;
    ge_reglages_bases_default(&r);
    ge_reglages_bases_default(nullptr);
    C_CHECK(r.liaisons_min == 3 && r.saut_m == 0.10 && r.rapide_s == 5, "bases : réglages par défaut");
    ge_surveillance_bases *s = nullptr;
    C_CHECK(ge_surveillance_bases_new(nullptr, 3, &r) == GC_ERR_NULL, "bases : sortie nulle");
    C_CHECK(ge_surveillance_bases_new(&s, 3, nullptr) == GC_ERR_NULL && !s, "bases : réglages nuls");
    C_CHECK(ge_surveillance_bases_new(&s, 0, &r) == GC_OK && s, "bases : aucune base");
    C_CHECK(!ge_surveillance_bases_ecartee(s, 0) && !ge_surveillance_bases_ecartee(nullptr, 0), "bases : base inconnue");
    C_CHECK(!ge_surveillance_bases_zone_ecartee(s, nullptr, 3), "bases : zone nulle");
    C_CHECK(ge_surveillance_bases_reglages(nullptr) == nullptr && ge_surveillance_bases_reglages(s)->liaisons_min == 3,
            "bases : réglages lus");
    ge_evenement_base *ev = (ge_evenement_base *)1;
    size_t n = 7;
    ge_epoch t = ge_epoch_new(1000, 0.0);
    C_CHECK(ge_surveillance_bases_avancer(nullptr, t, nullptr, 0, nullptr, 0, &ev, &n) == GC_ERR_NULL, "bases : avancer nul");
    C_CHECK(ge_surveillance_bases_avancer(s, t, nullptr, 2, nullptr, 0, &ev, &n) == GC_ERR_NULL, "bases : variations nulles");
    C_CHECK(ge_surveillance_bases_avancer(s, t, nullptr, 0, nullptr, 0, &ev, &n) == GC_OK && n == 0, "bases : époque vide");
    free(ev);
    /* Liaisons de très grand numéro, extrémités hors des repères, variations None. */
    ge_variation v[3] = {{.lien = SIZE_MAX, .a = 0, .b = 1, .has_d = true, .d_m = {0.3, 0.0, 0.0}},
                         {.lien = 5, .a = 99, .b = 98, .has_d = false},
                         {.lien = 0, .a = 1, .b = 0, .has_d = true, .d_m = {NAN, INFINITY, -0.0}}};
    double rep[2][3] = {{4.2e6, 3.0e5, 4.7e6}, {4.2e6, 3.1e5, 4.7e6}};
    for (int k = 0; k < 400; k++) {
        ge_epoch tk = ge_epoch_new(1000 + k, 0.5);
        int rc = ge_surveillance_bases_avancer(s, tk, v, 3, (const double (*)[3])rep, 2, &ev, &n);
        if (rc != GC_OK) {
            C_CHECK(rc == GC_OK, "bases : avancer sur entrées extrêmes");
            break;
        }
        free(ev);
    }
    c_ok();
    ge_surveillance_bases_position_appliquee(s, 0, t);
    ge_surveillance_bases_position_appliquee(s, 999, t);
    ge_surveillance_bases_position_appliquee(nullptr, 0, t);
    C_CHECK(ge_surveillance_bases_ecartee(s, 0), "bases : position appliquée, base au calme");
    ge_net_core core = {0};
    ge_net_epoch ep = {0};
    ge_nav_store nav;
    ge_nav_store_new(&nav);
    ge_variation *vv = nullptr;
    C_CHECK(ge_surveillance_bases_variations(s, nullptr, &ep, &nav, t, &vv, &n) == GC_ERR_NULL, "bases : cœur nul");
    C_CHECK(ge_surveillance_bases_variations(s, &core, &ep, &nav, t, &vv, &n) == GC_OK && n == 0, "bases : époque vide");
    free(vv);
    C_CHECK(ge_surveillance_bases_noter(s, &core, &ep, nullptr, t, &ev, &n) == GC_ERR_NULL, "bases : noter sans éphémérides");
    C_CHECK(ge_surveillance_bases_noter(s, &core, &ep, &nav, t, &ev, &n) == GC_OK && n == 0, "bases : noter à vide");
    free(ev);
    ge_nav_store_free(&nav);
    ge_surveillance_bases_free(s);
    ge_surveillance_bases_free(nullptr);
}

static void core_checks(void)
{
    ge_net_config cfg;
    ge_net_config_default(&cfg);
    C_CHECK(cfg.n_surveillance_only == 0 && cfg.n_surveillance_links == 0 && !cfg.surveillance_links,
            "cœur : surveillance vide par défaut");
    ge_net_station st[4];
    memset(st, 0, sizeof st);
    const char *names[4] = {"A", "B", "C", "LOIN"};
    const double pos[4][3] = {{4.6e6, 3.6e5, 4.4e6}, {4.61e6, 3.65e5, 4.39e6}, {4.6e6, 3.7e5, 4.4e6}, {4.5e6, 3.0e5, 4.5e6}};
    for (int i = 0; i < 4; i++) {
        st[i].name = names[i];
        st[i].name_len = strlen(names[i]);
        memcpy(st[i].marker, pos[i], sizeof pos[i]);
    }
    const ge_name seuls[2] = {{"LOIN", 4}, {"", 0}};
    const ge_name_pair liens[4] = {{{"A", 1}, {"LOIN", 4}}, {{"LOIN", 4}, {"A", 1}}, {{"A", 1}, {"A", 1}}, {{"zz", 2}, {"B", 1}}};
    cfg.surveillance_only = seuls;
    cfg.n_surveillance_only = 2;
    cfg.surveillance_links = liens;
    cfg.n_surveillance_links = 4;
    ge_net_core c;
    C_CHECK(ge_net_core_new(&c, &cfg, st, 4) == GC_OK, "cœur : surveillance");
    size_t ns = 0;
    for (size_t i = 0; i < c.n_links; i++) ns += c.links[i].surveillance_only;
    C_CHECK(ns == 1 && c.links[c.n_links - 1].surveillance_only && c.links[c.n_links - 1].a == 0 && c.links[c.n_links - 1].b == 3,
            "cœur : une seule liaison de surveillance, en dernier");
    C_CHECK(c.n_triangles == 1, "cœur : LOIN hors du maillage");
    double m[3] = {1.0, 2.0, 3.0};
    C_CHECK(ge_net_core_move_station(nullptr, 0, m) == GC_ERR_NULL, "cœur : déplacer, cœur nul");
    C_CHECK(ge_net_core_move_station(&c, 0, nullptr) == GC_ERR_NULL, "cœur : déplacer, position nulle");
    C_CHECK(ge_net_core_move_station(&c, 4, m) == GC_NONE, "cœur : déplacer une base inconnue");
    c.links[0].stats.wl_fixed = 7;
    C_CHECK(ge_net_core_move_station(&c, 0, m) == GC_OK && c.stations[0].marker[2] == 3.0 && c.links[0].stats.wl_fixed == 7,
            "cœur : déplacer garde les compteurs");
    ge_net_core_free(&c);
}

void run_c_specific_3(void)
{
    bases_checks();
    core_checks();
}
