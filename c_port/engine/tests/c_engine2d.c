/* Contrôles propres au C du lot 2d : pointeurs nuls, entrées vides ou tronquées, dimensions
 * incohérentes, libérations répétées, textes d'erreur, tampons de sortie, écrivain qui échoue. */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ge_test/eng.h"
#include "gnss_engine/ge_baseline.h"
#include "gnss_engine/ge_crinex.h"
#include "gnss_engine/ge_frames_rtcm.h"
#include "gnss_engine/ge_hybrid.h"
#include "gnss_engine/ge_netrtk.h"
#include "gnss_engine/ge_sbf.h"
#include "gnss_engine/ge_simnet.h"

static int failing_sink(void *ctx, const char *p, size_t n)
{
    (void)ctx;
    (void)p;
    (void)n;
    return -1;
}

static void crinex_checks(void)
{
    ge_string s = {0};
    ge_crx_error e = {0};
    C_CHECK(ge_crx_compress(nullptr, 3, "", 0, "", 0, &s, &e) == GC_ERR_NULL, "crinex : texte nul");
    C_CHECK(ge_crx_compress("", 0, "", 0, "", 0, nullptr, &e) == GC_ERR_NULL, "crinex : sortie nulle");
    C_CHECK(ge_crx_compress("", 0, "", 0, "", 0, &s, &e) == GC_ERR_DOMAIN && e.line == 0, "crinex : texte vide");
    char buf[8];
    size_t n = ge_crx_error_format(&e, buf, sizeof buf);
    C_CHECK(n > sizeof buf && buf[sizeof buf - 1] == 0, "crinex : troncature du texte d'erreur");
    ge_crx_error_free(&e);
    ge_crx_error_free(&e);
    C_CHECK(ge_crx_decompress(nullptr, 1, &s, &e) == GC_ERR_NULL, "crinex : décompression nulle");
    C_CHECK(ge_crx_decompress("\xff\xfe\n\n\n", 5, &s, &e) == GC_ERR_DOMAIN, "crinex : UTF-8 invalide");
    ge_crx_error_free(&e);
    ge_crx_compressor *c = nullptr;
    C_CHECK(ge_crx_compressor_new(nullptr, 2, "", 0, &c) == GC_ERR_NULL && !c, "crinex : programme nul");
    C_CHECK(ge_crx_compressor_new("p", 1, "d", 1, &c) == GC_OK, "crinex : compresseur");
    C_CHECK(ge_crx_compressor_push_line(c, nullptr, 4, &e) == GC_ERR_NULL, "crinex : ligne nulle");
    C_CHECK(ge_crx_compressor_take(c, nullptr) == GC_ERR_NULL, "crinex : take nul");
    C_CHECK(ge_crx_compressor_finish(c, &s, &e) == GC_ERR_DOMAIN, "crinex : finish sans en-tête");
    ge_crx_error_free(&e);
    ge_crx_compressor_free(c);
    ge_crx_compressor_free(nullptr);
    ge_crx_writer *w;
    C_CHECK(ge_crx_writer_new(nullptr, nullptr, "", 0, "", 0, &w) == GC_ERR_NULL, "crinex : écrivain sans fonction");
    C_CHECK(ge_crx_writer_new(failing_sink, nullptr, "", 0, "", 0, &w) == GC_OK, "crinex : écrivain");
    const char *hdr = "     3.05           OBSERVATION DATA    M                   RINEX VERSION / TYPE\n";
    C_CHECK(ge_crx_writer_write(w, hdr, strlen(hdr), &e) == GC_ERR_ARG, "crinex : écrivain intérieur en échec");
    ge_crx_writer_free(w);
    ge_crx_writer_free(nullptr);
}

static void frames_checks(void)
{
    ge_string err = {0};
    ge_grille_reguliere g;
    double v[4] = {1, 2, 3, 4};
    C_CHECK(ge_grille_new(45, 2, 0.1, 0.1, 2, 2, nullptr, 4, &g, &err) == GC_ERR_NULL, "grille : valeurs nulles");
    C_CHECK(ge_grille_new(45, 2, 0.1, 0.1, 2, 2, v, 4, &g, &err) == GC_OK, "grille : construction");
    double nn;
    C_CHECK(ge_grille_ondulation(&g, 44.95, 2.05, &nn) == GC_OK && fabs(nn - 2.5) < 1e-9, "grille : centre");
    ge_grille_free(&g);
    ge_grille_free(&g);
    C_CHECK(ge_grille_ondulation(&g, 0, 0, &nn) == GC_ERR_NULL, "grille : libérée");
    C_CHECK(ge_grille_new(45, 2, 0.1, 0.1, SIZE_MAX, SIZE_MAX, v, 4, &g, &err) == GC_ERR_DOMAIN, "grille : dimensions démesurées");
    C_CHECK(ge_grille_parse_mgrd(nullptr, 0, &g, &err) == GC_ERR_DOMAIN, "grille : MGRD vide");
    C_CHECK(ge_grille_parse_texte("1 2 3\n\xff 2 3", 12, &g, &err) == GC_ERR_DOMAIN, "grille : texte invalide");
    C_CHECK(ge_grille_charger(nullptr, &g, &err) == GC_ERR_NULL, "grille : chemin nul");
    ge_string_free(&err);
    ge_projection_france p;
    C_CHECK(ge_projection_france_parse(nullptr, 1, &p) == GC_ERR_NULL, "projection : nulle");
    C_CHECK(ge_convention_rotation_parse("x", 1, nullptr) == GC_ERR_NULL, "convention : sortie nulle");
    C_CHECK(ge_residus_1023(nullptr, 0, 0, 0, 0, 0, 0, nullptr, nullptr) == GC_ERR_NULL, "1023 : grille nulle");
    double dh;
    C_CHECK(ge_dh_interpole(nullptr, 0, 0, &dh) == GC_ERR_NULL, "1023 : message nul");
    ge_erreur_grille eg = {.kind = GE_GRILLE_HORS_GRILLE, .lat = NAN, .lon = INFINITY};
    char t[128];
    ge_erreur_grille_format(&eg, t, sizeof t);
    C_CHECK(strstr(t, "(NaN, inf)") != nullptr, "1023 : texte NaN/inf");
}

static void hybrid_checks(void)
{
    ge_hy_policy p;
    ge_hy_policy_default(&p);
    ge_coupler c;
    ge_coupler_new(&c, &p);
    ge_hy_output o;
    ge_hy_refusal r;
    C_CHECK(ge_coupler_step(nullptr, (ge_epoch){0, 0}, nullptr, nullptr, nullptr, &o, &r) == GC_ERR_NULL, "hybrid : nul");
    C_CHECK(ge_coupler_step(&c, (ge_epoch){0, 0}, nullptr, nullptr, nullptr, &o, &r) == GC_ERR_DOMAIN &&
                r.kind == GE_HY_NO_BRANCH,
            "hybrid : aucune branche");
    C_CHECK(ge_sigma_hu(nullptr, nullptr, nullptr, nullptr) == GC_ERR_NULL, "hybrid : sigma nul");
    char t[256];
    ge_hy_refusal_format(&(ge_hy_refusal){.kind = GE_HY_POINT_UNKNOWN, .from = GE_HY_POINT_MARKER, .to = GE_HY_POINT_APC_L1}, t,
                         sizeof t);
    C_CHECK(strcmp(t, "excentrements inconnus pour passer de Marker à ApcL1") == 0, "hybrid : texte Debug");
}

static void simnet_checks(void)
{
    ge_network_truth t;
    ge_string err = {0};
    C_CHECK(ge_network_truth_from_json(nullptr, 2, &t, &err) == GC_ERR_NULL, "simnet : JSON nul");
    C_CHECK(ge_network_truth_from_json((const uint8_t *)"[[[[", 4, &t, &err) == GC_ERR_DOMAIN && err.len > 0,
            "simnet : JSON tronqué");
    /* imbrication profonde d'un champ inconnu : itératif, sans débordement de pile */
    size_t n = 200000;
    char *deep = malloc(n * 2 + 32);
    if (deep) {
        size_t k = 0;
        k += (size_t)sprintf(deep, "{\"zz\":");
        for (size_t i = 0; i < n; i++) deep[k++] = '[';
        for (size_t i = 0; i < n; i++) deep[k++] = ']';
        deep[k++] = '}';
        C_CHECK(ge_network_truth_from_json((const uint8_t *)deep, k, &t, &err) == GC_ERR_DOMAIN, "simnet : imbrication profonde");
        free(deep);
    }
    ge_string_free(&err);
    ge_network_truth_free(nullptr);
    double *pts;
    size_t np;
    C_CHECK(ge_simnet_grid(SIZE_MAX, 3, 1.0, &pts, &np) == GC_ERR_NOMEM, "simnet : maillage démesuré");
    C_CHECK(ge_simnet_triangle(1.0, nullptr, &np) == GC_ERR_NULL, "simnet : sortie nulle");
    double w[3];
    double a[2] = {0, 0};
    C_CHECK(ge_simnet_plane_weights(a, a, a, a, w) == GC_NONE, "simnet : points confondus");
    ge_network_run r = {0};
    ge_network_run_free(&r);
    ge_network_run_free(&r);
}

static void baseline_netrtk_checks(void)
{
    ge_baseline_config cfg;
    ge_baseline_config_default(&cfg);
    ge_baseline b;
    double ref[3] = {4.2e6, 1.7e5, 4.78e6};
    C_CHECK(ge_baseline_new(nullptr, &cfg, ref) == GC_ERR_NULL, "baseline : nul");
    C_CHECK(ge_baseline_new(&b, &cfg, ref) == GC_OK, "baseline : création");
    ge_ppp_solution s;
    ge_ppp_error e;
    ge_nav_store nav;
    ge_nav_store_new(&nav);
    ge_epoch_obs o = {0};
    C_CHECK(ge_baseline_push_rover(&b, &o, &nav, &s, &e) == GC_NONE, "baseline : sans référence");
    C_CHECK(ge_baseline_push_reference(&b, &o) == GC_OK, "baseline : référence vide");
    C_CHECK(ge_baseline_push_rover(&b, &o, &nav, &s, &e) == GC_ERR_DOMAIN && e.kind == GE_PPP_NOT_ENOUGH_SATS,
            "baseline : époques vides");
    ge_string codes;
    C_CHECK(ge_baseline_signal_codes(&b, &codes) == GC_OK && codes.len == 0, "baseline : codes vides");
    ge_string_free(&codes);
    ge_baseline_free(&b);
    ge_baseline_free(&b);
    ge_nav_store_free(&nav);
    C_CHECK(ge_l2w_unreliable(nullptr, 3) == false, "baseline : récepteur nul");

    cp_mat q = {0};
    ge_integer_fix f;
    ge_ar_refusal r;
    ge_ar_config ac;
    ge_ar_config_default(&ac);
    double a[2] = {0.1, 0.2};
    C_CHECK(cp_mat_zeros(&q, 3, 3) == GC_OK && ge_validate_integers(a, 2, &q, &ac, 1, &f, &r) == GC_ERR_ARG,
            "netrtk : dimensions incohérentes");
    cp_mat_free(&q);
    C_CHECK(ge_validate_integers(nullptr, 0, &q, &ac, 1, &f, &r) == GC_ERR_DOMAIN && r.kind == GE_AR_TOO_FEW_CANDIDATES,
            "netrtk : aucun flottant");
    size_t *t, nt;
    C_CHECK(ge_delaunay(nullptr, 0, &t, &nt) == GC_OK && nt == 0, "netrtk : delaunay vide");
    ge_net_config nc;
    ge_net_config_default(&nc);
    ge_net_core core;
    C_CHECK(ge_net_core_new(&core, &nc, nullptr, 0) == GC_OK && core.n_links == 0, "netrtk : réseau vide");
    ge_net_epoch ne;
    C_CHECK(ge_net_core_process(&core, (ge_epoch){0, 0}, nullptr, 0, &nav, &ne) == GC_OK && ne.n_links == 0,
            "netrtk : époque vide");
    ge_net_epoch_free(&ne);
    ge_net_epoch_free(&ne);
    C_CHECK(!ge_net_core_inject_integer_error(&core, 5, (gc_sat){GC_GPS, 1}, GE_STAGE_WIDE_LANE, 1), "netrtk : liaison absente");
    ge_net_core_free(&core);
    ge_net_core_free(&core);
}

static void rx_checks(void)
{
    ge_ubx_converter u;
    ge_ubx_converter_new(&u, 1);
    ge_rx_output o;
    C_CHECK(ge_ubx_converter_push(&u, nullptr, 3, &o) == GC_ERR_NULL, "ubx : données nulles");
    /* 1 Mo de bruit : le tampon reste borné */
    size_t n = 1 << 20;
    uint8_t *junk = malloc(n);
    if (junk) {
        for (size_t i = 0; i < n; i++) junk[i] = (uint8_t)(i * 7 + 3);
        C_CHECK(ge_ubx_converter_push(&u, junk, n, &o) == GC_OK && u.deframer.buf.n <= 4 * GE_UBX_MAX_PAYLOAD,
                "ubx : mémoire bornée");
        ge_rx_output_free(&o);
        ge_sbf_converter s;
        ge_sbf_converter_new(&s, 1);
        C_CHECK(ge_sbf_converter_push(&s, junk, n, &o) == GC_OK && s.deframer.buf.n <= 4 * (size_t)GE_SBF_MAX_BLOCK,
                "sbf : mémoire bornée");
        ge_rx_output_free(&o);
        ge_sbf_converter_free(&s);
        free(junk);
    }
    ge_ubx_converter_free(&u);
    ge_rx_output_free(nullptr);
    uint8_t b[2] = {0xFF, 0x00};
    C_CHECK(ge_getbitu(b, 2, 4, 8) == 0xF0 && ge_getbitu(b, 2, 12, 8) == 0x00, "ubx : bits hors tampon nuls");
    ge_setbitu(b, 2, 12, 8, 0xFF);
    C_CHECK(b[1] == 0x0F, "ubx : écriture hors tampon ignorée");
    ge_rx_health h;
    C_CHECK(ge_rx_health_from_sbf(nullptr, 0, &h) == GC_NONE && ge_rx_health_from_ubx_mon_rf(b, 2, &h) == GC_NONE,
            "rxhealth : charges courtes");
}

void run_c_specific_2d(void)
{
    crinex_checks();
    frames_checks();
    hybrid_checks();
    simnet_checks();
    baseline_netrtk_checks();
    rx_checks();
}
