/* Contrôles propres au C du lot 2c : pointeurs nuls, entrées vides ou invalides (UTF-8),
 * paniques Rust rendues en codes d'erreur, libérations répétées, mémoire partagée du journal
 * d'antenne, troncature des textes, ajout à une chaîne existante. */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ge_test/eng.h"
#include "gnss_engine/ge_atmo.h"
#include "gnss_engine/ge_products.h"
#include "gnss_engine/ge_stream.h"

/* Les nombres D19.12 sont vérifiés sur les colonnes du fichier lui-même. */
static bool nav_champ(const char *texte, const char *sat, unsigned suite, size_t col, const char *champ)
{
    const char *p = strstr(texte, sat);
    while (p && suite--) p = strchr(p + 1, '\n');
    return p && strcspn(p + 1, "\n") >= col + 19 && !memcmp(p + 1 + col, champ, 19);
}

static void nav_champs(void)
{
    ge_nav_store nav;
    ge_nav_store_new(&nav);
    ge_epoch mercredi = ge_epoch_from_unix_utc(1735689600.0, nullptr);
    for (uint8_t i = 1; i <= 3; i++) {
        ge_ephemeris e = {0};
        e.k.sat = gc_sat_new(GC_GALILEO, i);
        e.k.source = i == 2 ? GE_SRC_GAL_FNAV : GE_SRC_GAL_INAV;
        e.k.toe = e.k.toc = mercredi;
        e.k.health = i == 1 ? 16u : i == 2 ? 2u : 0u;
        bool added = false;
        C_CHECK(ge_nav_store_insert(&nav, &e, &added) == GC_OK && added, "navigation Galileo");
    }
    ge_ephemeris e = {.glonass = true};
    e.g.sat = gc_sat_new(GC_GLONASS, 1);
    e.g.toe = mercredi;
    bool added = false;
    C_CHECK(ge_nav_store_insert(&nav, &e, &added) == GC_OK && added, "navigation GLONASS");
    for (int i = 0; i < 3; i++) {
        ge_rinex_version v = (ge_rinex_version)i;
        ge_string s = {0};
        int rc = ge_write_rinex_nav_dated(&nav, v, 0, &s);
        C_CHECK(rc == GC_OK, "écriture du fichier de navigation");
        if (rc != GC_OK) continue;
        C_CHECK(nav_champ(s.s, "\nE01 ", 6, 23, " 1.280000000000D+02"), "Galileo E5b");
        C_CHECK(nav_champ(s.s, "\nE02 ", 6, 23, " 1.600000000000D+01"), "Galileo E5a");
        C_CHECK(nav_champ(s.s, "\nE03 ", 6, 23, " 0.000000000000D+00"), "Galileo sain");
        C_CHECK(nav_champ(s.s, "\nR01 ", 0, 61, " 2.592000000000D+05"), "semaine UTC, mercredi");
        const char *r = strstr(s.s, "\nR01 ");
        unsigned lignes = 0;
        if (r)
            while ((r = strchr(r + 1, '\n')) && !strncmp(r + 1, "    ", 4)) lignes++;
        C_CHECK(lignes == (v == GE_RINEX_V304 ? 3u : 4u), "lignes GLONASS");
        ge_string_free(&s);
    }
    ge_nav_store_free(&nav);
    /* 03:01 à Moscou est 00:01 UTC. Le message diffère du début du quart d'heure. */
    ge_nav_store_new(&nav);
    e.g.tk_slot = 363;
    C_CHECK(ge_nav_store_insert(&nav, &e, &added) == GC_OK && added, "trame GLONASS");
    ge_string s = {0};
    C_CHECK(ge_write_rinex_nav_dated(&nav, GE_RINEX_V304, 0, &s) == GC_OK &&
                nav_champ(s.s, "\nR01 ", 0, 61, " 2.592600000000D+05"), "temps de trame distinct de toe");
    ge_string_free(&s);
    ge_nav_store_free(&nav);
}

static void models_checks(void)
{
    double *p = nullptr;
    C_CHECK(ge_legendre_normalized(3, 0.5, nullptr) == GC_ERR_NULL, "legendre : sortie nulle");
    C_CHECK(ge_legendre_normalized(SIZE_MAX, 0.5, &p) == GC_ERR_NOMEM && !p, "legendre : taille démesurée");
    double v;
    gc_vtec empty = {0};
    C_CHECK(ge_vtec_eval(nullptr, 0, 0, 0, &v) == GC_ERR_NULL, "vtec_eval : modèle nul");
    C_CHECK(ge_vtec_eval(&empty, 0, 0, 0, &v) == GC_NONE, "vtec_eval : sans couche");
    ge_antenna_model a, b;
    C_CHECK(ge_antenna_model_init(&a) == GC_OK, "antenne : init");
    C_CHECK(ge_antenna_model_clone(nullptr, &a) == GC_ERR_NULL, "antenne : clone nul");
    C_CHECK(ge_antenna_set_pco(&a, (ge_ant_key){'G', 1}, nullptr) == GC_ERR_NULL, "antenne : pco nul");
    double pco[3] = {0.001, 0.002, 0.09};
    C_CHECK(ge_antenna_set_pco(&a, (ge_ant_key){'G', 1}, pco) == GC_OK, "antenne : pco");
    C_CHECK(ge_antenna_model_clone(&b, &a) == GC_OK && b.log == a.log && a.log->refs == 2, "antenne : journal partagé");
    (void)ge_antenna_receiver_correction(&b, GC_GALILEO, 5, 1.0, 0.8);
    ge_antenna_fallback f[70];
    C_CHECK(ge_antenna_fallbacks_used(&a, f) == 1 && f[0].sys == 'E' && f[0].used_sys == 'G', "antenne : repli vu par la copie");
    ge_antenna_model_free(&b);
    C_CHECK(a.log && a.log->refs == 1, "antenne : référence rendue");
    ge_antenna_model_free(&a);
    ge_antenna_model_free(&a);
    C_CHECK(ge_antenna_receiver_correction(nullptr, GC_GPS, 1, 0, 1) == 0.0, "antenne : modèle nul");
    ge_blq q;
    C_CHECK(ge_parse_blq(nullptr, 4, &q) == GC_ERR_NULL, "blq : texte nul");
    C_CHECK(ge_parse_blq("", 0, nullptr) == GC_ERR_NULL, "blq : sortie nulle");
    C_CHECK(ge_parse_blq("", 0, &q) == GC_OK && q.n_stations == 0 && q.n_rejets == 0, "blq : vide");
    ge_blq_free(&q);
    static const char bad[] = "\xff\xfe nom\n 1 2 3 4 5 6 7 8 9 10 11\n";
    C_CHECK(ge_parse_blq(bad, sizeof bad - 1, &q) == GC_OK && q.n_rejets == 1, "blq : UTF-8 invalide");
    C_CHECK(ge_blq_station(&q, "\xff", 1) == nullptr && ge_blq_station(nullptr, "x", 1) == nullptr, "blq : requêtes");
    ge_blq_free(&q);
    ge_blq_free(&q);
}

static void products_checks(void)
{
    ge_rinex_obs r;
    ge_string err = {0}, s = {0};
    C_CHECK(ge_parse_rinex_obs(nullptr, 3, &r, &err) == GC_ERR_NULL, "rinex obs : texte nul");
    C_CHECK(ge_parse_rinex_obs("", 0, &r, &err) == GC_OK && r.n_epochs == 0, "rinex obs : vide");
    ge_rinex_obs_free(&r);
    ge_rinex_obs_free(&r);
    static const char inv[] = "     3.04\xff          OBSERVATION DATA    M                   RINEX VERSION / TYPE\n"
                              "G  1 C1\xc3                                                     SYS / # / OBS TYPES\n"
                              "                                                            END OF HEADER\n"
                              "> 2026 \xff 01 00 00  0.0000000  0  1\nG01  2.3\xe9\n";
    C_CHECK(ge_parse_rinex_obs(inv, sizeof inv - 1, &r, &err) == GC_OK, "rinex obs : UTF-8 invalide lu sans erreur");
    ge_rinex_obs_free(&r);
    static const char v2[] = "     2.11           OBSERVATION DATA    M                   RINEX VERSION / TYPE\n";
    C_CHECK(ge_parse_rinex_obs(v2, sizeof v2 - 1, &r, &err) == GC_ERR_DOMAIN && err.len > 0, "rinex obs : version 2");
    ge_string_free(&err);
    ge_nav_store nav;
    ge_nav_store_new(&nav);
    size_t n;
    C_CHECK(ge_parse_rinex_nav("", 0, nullptr, &n, &err) == GC_ERR_NULL, "rinex nav : magasin nul");
    C_CHECK(ge_parse_rinex_nav("", 0, &nav, &n, &err) == GC_OK && n == 0, "rinex nav : vide");
    C_CHECK(ge_write_rinex_nav_dated(&nav, GE_RINEX_V402, 0.0, &s) == GC_OK && s.len > 0, "rinex nav : écriture vide");
    ge_string_free(&s);
    C_CHECK(ge_write_rinex_nav(&nav, &s) == GC_OK && s.len > 0, "rinex nav : écriture datée par l'horloge");
    ge_string_free(&s);
    ge_nav_store_free(&nav);
    ge_sp3 sp;
    C_CHECK(ge_parse_sp3("", 0, &sp, &err) == GC_OK && sp.n_sats == 0, "sp3 : vide");
    ge_sp3_free(&sp);
    ge_sp3_free(&sp);
    C_CHECK(ge_parse_sp3("x", 1, &sp, &err) == GC_ERR_DOMAIN, "sp3 : pas un SP3");
    ge_string_free(&err);
    C_CHECK(ge_write_sp3(nullptr, 0, 900.0, &s) == GC_OK && s.len == 0, "sp3 : écriture sans époque");
    C_CHECK(ge_write_sp3(nullptr, 1, 900.0, &s) == GC_ERR_NULL, "sp3 : époques nulles");
    ge_clock_file ck;
    C_CHECK(ge_parse_clk(nullptr, 1, &ck) == GC_ERR_NULL, "clk : texte nul");
    ge_bias_file bf;
    C_CHECK(ge_parse_bia(nullptr, 1, &bf) == GC_ERR_NULL, "bia : texte nul");
    double v;
    C_CHECK(ge_bias_osb_ns(nullptr, (gc_sat){GC_GPS, 1}, (gc_signal){1, 'C'}, (ge_epoch){0, 0}, &v) == GC_ERR_NULL,
            "bia : fichier nul");
    ge_antex at;
    C_CHECK(ge_parse_antex(nullptr, 2, &at) == GC_ERR_NULL, "antex : texte nul");
    C_CHECK(ge_parse_antex("", 0, &at) == GC_OK && at.n_receivers == 0, "antex : vide");
    C_CHECK(ge_antex_receiver(&at, nullptr, 3, "", 0) == nullptr, "antex : type nul");
    ge_antex_free(&at);
    ge_antex_free(&at);
    /* Horloge d'un seul point : `clamp(1, 0)` panique en Rust ; ici, pas d'horloge. */
    static const char sp3t[] = "#dP2026 11 20  0  0  0.00000000       2 ORBIT IGS20 FIT  HUB\n"
                               "*  2026 11 20  0  0  0.00000000\nPG01  10000.000000  10000.000000  20000.000000    100.000000\n"
                               "*  2026 11 20  0 15  0.00000000\nPG01  10001.000000  10001.000000  20001.000000    100.100000\n";
    static const char clkt[] = "                                                            END OF HEADER\n"
                               "AS G01  2026 11 20 00 00  0.000000  1   1.0E-4\n";
    C_CHECK(ge_parse_sp3(sp3t, sizeof sp3t - 1, &sp, &err) == GC_OK && ge_parse_clk(clkt, sizeof clkt - 1, &ck) == GC_OK,
            "précis : lecture");
    ge_precise_provider pp = {&sp, &ck, nullptr, nullptr, nullptr, 10};
    ge_sat_provider p = ge_precise_provider_as(&pp);
    ge_sat_state st;
    C_CHECK(sp.n_sats == 1 && sp.sats[0].n == 2, "précis : deux points");
    ge_epoch t = sp.n_sats ? sp.sats[0].v[0].t : (ge_epoch){0, 0.0};
    C_CHECK(ge_provider_sat_state(&p, (gc_sat){GC_GPS, 1}, ge_epoch_add_secs(t, 60.0), &st) == GC_OK,
            "précis : horloge d'un point ignorée (repli SP3)");
    C_CHECK(strcmp(ge_provider_name(&p), "pr\xc3\xa9" "cis (SP3/CLK)") == 0, "précis : nom");
    ge_sp3_free(&sp);
    ge_clock_file_free(&ck);
    /* Ajout à une chaîne existante. */
    ge_rinex_obs_header h;
    memset(&h, 0, sizeof h);
    C_CHECK(ge_rinex_obs_header_add_type(&h, GC_GPS, "C1C", 3) == GC_OK, "rinex : type");
    ge_epoch_obs e;
    memset(&e, 0, sizeof e);
    s.s = malloc(4);
    memcpy(s.s, "abc", 4);
    s.len = 3;
    C_CHECK(ge_rinex_obs_epoch(&h, &e, &s) == GC_OK && s.len > 3 && memcmp(s.s, "abc>", 4) == 0, "rinex : ajout");
    ge_string_free(&s);
    ge_rinex_obs_header_free(&h);
    ge_rinex_obs_header_free(&h);
}

static void combine_stream_checks(void)
{
    ge_combine_config cfg;
    ge_combine_config_default(&cfg);
    ge_nav_store nav;
    ge_nav_store_new(&nav);
    ge_combine_result r;
    C_CHECK(ge_combine((ge_epoch){0, 0}, nullptr, nullptr, 0, &cfg, &r) == GC_ERR_NULL, "combine : magasin nul");
    ge_provider_input bad = {"x", 1, nullptr, 1.0};
    C_CHECK(ge_combine((ge_epoch){0, 0}, &nav, &bad, 1, &cfg, &r) == GC_ERR_NULL, "combine : fournisseur nul");
    C_CHECK(ge_combine((ge_epoch){0, 0}, &nav, nullptr, 0, &cfg, &r) == GC_OK && r.n_sats == 0, "combine : vide");
    ge_combine_result_free(&r);
    ge_combine_result_free(&r);
    ge_code_biases cb;
    ge_phase_entries pe;
    C_CHECK(ge_combine_biases((ge_epoch){0, 0}, nullptr, 0, &cfg, 1.0, &cb, &pe) == GC_OK && cb.n == 0 && pe.n == 0,
            "combine_biases : vide");
    ge_ssr_messages m;
    C_CHECK(ge_combine_to_messages(nullptr, &nav, &cb, &pe, &cfg, 0, &m) == GC_ERR_NULL, "to_messages : résultat nul");
    ge_code_biases_free(&cb);
    ge_phase_entries_free(&pe);
    ge_nav_store_free(&nav);
    ge_feeder f;
    ge_feeder_new(&f);
    ge_epoch_obs *eo;
    size_t n;
    C_CHECK(ge_feeder_push(&f, nullptr, 4, (ge_epoch){0, 0}, &eo, &n) == GC_ERR_NULL, "feeder : octets nuls");
    C_CHECK(ge_feeder_push(&f, nullptr, 0, (ge_epoch){0, 0}, &eo, &n) == GC_OK && n == 0, "feeder : rien");
    free(eo);
    ge_string s;
    C_CHECK(ge_feeder_summary(&f, &s) == GC_OK && s.len > 0, "feeder : résumé");
    free(s.s);
    ge_feeder_free(&f);
    ge_feeder_free(&f);
}

static void sim_ppp_checks(void)
{
    ge_sim_config c;
    ge_sim_config_default(&c);
    ge_sim_world w;
    C_CHECK(ge_sim_world_new(nullptr, &c) == GC_ERR_NULL, "sim : monde nul");
    c.sat_code_bias_m = -1.0; /* gen_range(1.0..=-1.0) : panique en Rust */
    C_CHECK(ge_sim_world_new(&w, &c) == GC_ERR_ARG, "sim : amplitude négative refusée");
    ge_sim_world_free(&w);
    ge_sim_config_default(&c);
    c.duration_s = 0.0;
    c.systems[0] = GC_GPS;
    c.n_systems = 1;
    C_CHECK(ge_sim_world_new(&w, &c) == GC_OK, "sim : monde d'une époque");
    ge_epoch_obs *eps;
    size_t n;
    C_CHECK(ge_sim_generate(&w, &eps, nullptr, &n) == GC_OK && n == 1, "sim : une époque");
    ge_ppp_config pc;
    ge_ppp_config_default(&pc);
    ge_ppp ppp;
    C_CHECK(ge_ppp_new(nullptr, &pc) == GC_ERR_NULL, "ppp : filtre nul");
    C_CHECK(ge_ppp_new(&ppp, &pc) == GC_OK, "ppp : création");
    ge_sat_provider prov = ge_sim_provider(&w);
    ge_ppp_solution sol;
    ge_ppp_error err;
    ge_epoch_obs empty;
    memset(&empty, 0, sizeof empty);
    C_CHECK(ge_ppp_process(&ppp, &empty, &prov, &sol, &err) == GC_ERR_DOMAIN && err.kind == GE_PPP_NOT_ENOUGH_SATS &&
                strcmp(err.msg, "pas assez de satellites utilisables (0)") == 0,
            "ppp : époque vide");
    C_CHECK(ge_ppp_process(&ppp, nullptr, &prov, &sol, &err) == GC_ERR_NULL, "ppp : époque nulle");
    C_CHECK(ge_ppp_process(&ppp, &eps[0], &prov, &sol, &err) == GC_OK, "ppp : première époque");
    ge_ppp_solution cl;
    C_CHECK(ge_ppp_solution_clone(&cl, &sol) == GC_OK && cl.n_sats == sol.n_sats, "ppp : copie de solution");
    ge_ppp_solution_free(&cl);
    ge_ppp_solution_free(&sol);
    ge_ppp_solution_free(&sol);
    C_CHECK(ge_ppp_reset(&ppp) == GC_OK && ppp.n_keys == 0, "ppp : reset");
    ge_ppp_free(&ppp);
    ge_ppp_free(&ppp);
    ge_epoch_obs_free(&eps[0]);
    free(eps);
    ge_sim_world_free(&w);
    ge_sim_world_free(&w);
    ge_regional_model rm;
    C_CHECK(ge_atmo_fit(nullptr, 0, 5.0, &rm) == GC_NONE, "atmo : aucune station");
    C_CHECK(ge_atmo_fit(nullptr, 2, 5.0, &rm) == GC_ERR_NULL, "atmo : stations nulles");
    ge_ar_result ar;
    C_CHECK(ge_ar_resolve(nullptr, &pc.ar, nullptr, 0, nullptr, 0, &ar) == GC_ERR_NULL, "ar : filtre nul");
    ge_ar_refusal rf = {.kind = GE_AR_RATIO, .ratio = 1.25, .threshold = 3.0};
    char b[8];
    size_t len = ge_ar_refusal_format(&rf, b, sizeof b);
    C_CHECK(len == strlen("ratio 1,2 < 3,0") && strcmp(b, "ratio 1") == 0, "ar : texte tronqué");
}

void run_c_specific_2c(void)
{
    nav_champs();
    models_checks();
    run_c_blq_onsala();
    products_checks();
    combine_stream_checks();
    sim_ppp_checks();
}
