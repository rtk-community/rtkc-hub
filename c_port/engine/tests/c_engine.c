/* Contrôles propres au C du port de gnss-engine : pointeurs nuls, dimensions incompatibles,
 * matrices vides, sorties qui recouvrent une entrée, préconditions du générateur. */
#include "ge_test/eng.h"
#include "gnss_codec/gc_time.h"
#include "gnss_engine/ge_eph.h"
#include "gnss_engine/ge_frames.h"
#include "gnss_engine/ge_lambda.h"
#include "gnss_engine/ge_motion.h"
#include "gnss_engine/ge_network.h"
#include "gnss_engine/ge_obs.h"
#include "gnss_engine/ge_provider.h"
#include "gnss_engine/ge_sigqc.h"
#include "gnss_engine/ge_series.h"
#include "gnss_engine/ge_rinexqc.h"
#include "gnss_engine/ge_time.h"

#include <math.h>
#include <string.h>

static bool same(const cp_mat *a, const cp_mat *b)
{
    return a->nrows == b->nrows && a->ncols == b->ncols &&
           (a->nrows * a->ncols == 0 || memcmp(a->data, b->data, a->nrows * a->ncols * sizeof(double)) == 0);
}

static void linalg_checks(void)
{
    cp_mat a = {0}, b = {0}, r = {0}, r2 = {0}, e = {0};
    double va[6] = {1, 2, 3, 4, 5, 6.5};
    C_CHECK(cp_mat_from_col_slice(&a, 2, 3, va) == GC_OK, "from_col_slice");
    C_CHECK(cp_mat_from_col_slice(&b, 3, 2, va) == GC_OK, "from_col_slice 2");
    /* nuls */
    C_CHECK(cp_mat_mul(nullptr, &a, &b) == GC_ERR_NULL && cp_mat_mul(&r, nullptr, &b) == GC_ERR_NULL &&
                cp_mat_mul(&r, &a, nullptr) == GC_ERR_NULL,
            "mul nul");
    C_CHECK(cp_mat_from_row_slice(&r, 2, 2, nullptr) == GC_ERR_NULL, "from_row_slice nul");
    C_CHECK(cp_mat_from_fn(&r, 2, 2, nullptr, nullptr) == GC_ERR_NULL, "from_fn nul");
    C_CHECK(cp_cholesky(nullptr, &a) == GC_ERR_NULL && cp_lu_new(nullptr, &a) == GC_ERR_NULL &&
                cp_svd_new(nullptr, &a) == GC_ERR_NULL && cp_mat_try_inverse(&r, nullptr) == GC_ERR_NULL,
            "décompositions nul");
    /* dimensions */
    C_CHECK(cp_mat_mul(&r, &a, &a) == GC_ERR_ARG, "mul dimensions");
    C_CHECK(cp_mat_add(&r, &a, &b) == GC_ERR_ARG, "add dimensions");
    C_CHECK(cp_mat_tr_mul(&r, &a, &b) == GC_ERR_ARG, "tr_mul dimensions");
    C_CHECK(cp_mat_try_inverse(&r, &a) == GC_ERR_ARG, "inverse non carrée");
    C_CHECK(cp_cholesky(&r, &a) == GC_ERR_ARG, "cholesky non carrée");
    C_CHECK(cp_mat_sub(&r, &a, 1, 1, 2, 1) == GC_ERR_ARG, "sous-matrice hors bornes");
    C_CHECK(cp_mat_sub(&r, &a, SIZE_MAX, 0, 2, 1) == GC_ERR_ARG, "sous-matrice débordement");
    C_CHECK(cp_mat_zeros(&r, SIZE_MAX, 3) == GC_ERR_NOMEM, "zeros démesurée");
    /* recouvrement de la sortie et d'une entrée */
    C_CHECK(cp_mat_mul(&r, &a, &b) == GC_OK && cp_mat_copy(&r2, &a) == GC_OK &&
                cp_mat_mul(&r2, &r2, &b) == GC_OK && same(&r, &r2),
            "mul en place");
    C_CHECK(cp_mat_transpose(&r2, &a) == GC_OK && cp_mat_transpose(&r2, &r2) == GC_OK && same(&r2, &a),
            "transposée en place");
    C_CHECK(cp_mat_sub(&r, &a, 0, 1, 2, 2) == GC_OK && r.data[0] == 3 && r.data[3] == 6.5, "sous-matrice");
    /* vides */
    C_CHECK(cp_mat_mul(&r, &e, &e) == GC_OK && r.nrows == 0 && r.ncols == 0, "mul vide");
    C_CHECK(cp_mat_try_inverse(&r, &e) == GC_OK && r.nrows == 0, "inverse vide");
    C_CHECK(cp_cholesky(&r, &e) == GC_OK, "cholesky vide");
    cp_svd s = {0};
    C_CHECK(cp_svd_new(&s, &e) == GC_ERR_ARG, "svd vide");
    cp_lu f = {0};
    C_CHECK(cp_lu_new(&f, &e) == GC_OK && cp_lu_solve(&r, &f, &e) == GC_ERR_ARG, "lu vide");
    cp_lu_free(&f);
    C_CHECK(cp_lu_new(&f, &a) == GC_OK && cp_lu_solve(&r, &f, &b) == GC_ERR_ARG, "lu non carrée");
    cp_lu_free(&f);
    double nanm[4] = {NAN, 1, 1, NAN};
    C_CHECK(cp_mat_from_col_slice(&r2, 2, 2, nanm) == GC_OK && cp_svd_new(&s, &r2) != GC_OK, "svd NaN");
    cp_svd_free(&s);
    C_CHECK(cp_svd_new(&s, &a) == GC_OK && cp_svd_solve(&r, &s, &b, -1.0) == GC_ERR_ARG, "svd eps négatif");
    C_CHECK(cp_svd_solve(&r, &s, &b, 1e-8) == GC_ERR_ARG, "svd dimensions");
    cp_svd_free(&s);
    cp_svd_free(&s); /* double libération sans effet */
    cp_mat_free(&a);
    cp_mat_free(&a);
    cp_mat_free(nullptr);
    cp_mat_free(&b);
    cp_mat_free(&r);
    cp_mat_free(&r2);
    C_CHECK(cp_powi(2.0, 0) == 1.0 && cp_powi(2.0, -2) == 0.25 && cp_signum(-0.0) == -1.0 &&
                isnan(cp_signum(NAN)),
            "powi, signum");
}

static void rng_checks(void)
{
    cp_stdrng r, r0;
    cp_stdrng_seed_from_u64(&r, 42);
    r0 = r;
    double d;
    int32_t i;
    uint64_t u;
    bool b;
    size_t k;
    C_CHECK(cp_rng_range_f64(&r, 1.0, 1.0, &d) == GC_ERR_ARG, "range f64 vide");
    C_CHECK(cp_rng_range_f64(&r, NAN, 1.0, &d) == GC_ERR_ARG, "range f64 NaN");
    C_CHECK(cp_rng_range_f64(&r, -INFINITY, 1.0, &d) == GC_ERR_ARG, "range f64 infinie");
    C_CHECK(cp_rng_range_incl_f64(&r, 2.0, 1.0, &d) == GC_ERR_ARG, "range incl f64 vide");
    C_CHECK(cp_rng_range_i32(&r, 3, 3, &i) == GC_ERR_ARG, "range i32 vide");
    C_CHECK(cp_rng_range_u64(&r, 3, 2, &u) == GC_ERR_ARG, "range u64 vide");
    C_CHECK(cp_rng_gen_bool(&r, 1.5, &b) == GC_ERR_ARG && cp_rng_gen_bool(&r, NAN, &b) == GC_ERR_ARG,
            "gen_bool hors [0, 1]");
    C_CHECK(cp_rng_normal(&r, 0.0, INFINITY, &d) == GC_ERR_ARG, "normal écart infini");
    C_CHECK(cp_rng_choose_index(&r, 0, &k) == GC_NONE, "choose vide");
    C_CHECK(cp_rng_range_f64(nullptr, 0, 1, &d) == GC_ERR_NULL && cp_rng_range_f64(&r, 0, 1, nullptr) == GC_ERR_NULL,
            "range nul");
    C_CHECK(memcmp(&r, &r0, sizeof r) == 0, "aucun tirage sur précondition violée");
    C_CHECK(cp_rng_gen_bool(&r, 1.0, &b) == GC_OK && b && memcmp(&r, &r0, sizeof r) == 0, "gen_bool(1) sans tirage");
    cp_stdrng_seed_from_u64(nullptr, 1);
    cp_stdrng_from_seed(nullptr, nullptr);
}

static void module_checks(void)
{
    /* time : NULL, sources indépendantes */
    ge_leap_source_init(nullptr);
    C_CHECK(!ge_leap_observe(nullptr, nullptr), "observe nul");
    ge_leap_status_get(nullptr, nullptr);
    char buf[8];
    size_t n = ge_epoch_format(ge_epoch_new(0, 0.5), buf, sizeof buf);
    C_CHECK(n == 24 && strlen(buf) == 7, "format tronqué comme snprintf");
    /* motion */
    ge_track tr;
    ge_track_init(&tr, 0);
    C_CHECK(tr.window_ms == 10000 && strcmp(ge_track_state(&tr, 0), "waiting") == 0, "piste vide : waiting");
    C_CHECK(ge_track_push(nullptr, 0, nullptr, nullptr) == GC_ERR_NULL, "push nul");
    C_CHECK(ge_track_fix(&tr, 0) == nullptr && ge_track_epoch(&tr, 5) == nullptr, "accès hors file");
    double p[3] = {0.0, 0.0, 0.0};
    bool j;
    C_CHECK(ge_track_push(&tr, 1, p, &j) == GC_OK && !j && tr.fix_len == 1, "push");
    ge_track_free(&tr);
    ge_track_free(&tr);
    C_CHECK(tr.fix_len == 0 && tr.window_ms == 10000, "libération");
    ge_culprit_kind kind;
    C_CHECK(ge_culprit(nullptr, 1, "a", 1, "b", 1, 0, p, 0, &kind) == GC_ERR_NULL, "culprit nul");
    C_CHECK(ge_culprit(nullptr, 0, nullptr, 0, nullptr, 0, 0, p, 0, &kind) == GC_OK && kind == GE_CULPRIT_EITHER,
            "culprit vide");
    C_CHECK(ge_median(nullptr, 3) == 0.0, "médiane nulle");
    /* frames */
    ge_ref_frame f;
    C_CHECK(ge_ref_frame_parse(nullptr, 3, &f) == GC_ERR_NULL && ge_ref_frame_parse("x", 1, nullptr) == GC_ERR_NULL,
            "parse nul");
    C_CHECK(ge_ref_frame_parse(nullptr, 0, &f) == GC_NONE, "parse vide");
    C_CHECK(ge_ref_frame_name((ge_ref_frame)7) == nullptr, "nom hors énumération");
    /* lambda */
    ge_decorrelated dc = {0};
    cp_mat q = {0};
    double a1[1] = {0.3};
    C_CHECK(ge_decorrelate(nullptr, a1, 1, &q) == GC_ERR_NULL && ge_decorrelate(&dc, nullptr, 1, &q) == GC_ERR_NULL,
            "decorrelate nul");
    C_CHECK(cp_mat_identity(&q, 1, 1) == GC_OK && ge_decorrelate(&dc, a1, 1, &q) == GC_OK, "decorrelate 1×1");
    cp_mat r = {0};
    C_CHECK(ge_decorrelated_rows_of(&dc, 2, &r) == GC_ERR_ARG, "rows_of hors bornes");
    ge_lambda_search ls = {0};
    C_CHECK(ge_decorrelated_search(&dc, 0, 1, GE_MAX_SEARCH_ITER, &ls) == GC_OK && ls.n_cands == 1 && ls.complete,
            "search 1×1");
    ge_lambda_search_free(&ls);
    ge_lambda_search_free(&ls);
    ge_decorrelated_free(&dc);
    ge_decorrelated_free(&dc);
    cp_mat_free(&q);
    C_CHECK(isnan(ge_decorrelated_success_rate(nullptr, 0)), "success_rate nul");
    /* rinexqc */
    ge_obs_report rep = {0};
    C_CHECK(ge_check_obs(nullptr, 5, &rep) == GC_ERR_NULL && ge_check_obs("x", 1, nullptr) == GC_ERR_NULL,
            "check_obs nul");
    C_CHECK(ge_check_obs(nullptr, 0, &rep) == GC_OK && !rep.conform && rep.errors == 1, "check_obs vide");
    ge_obs_report_free(&rep);
    ge_obs_report_free(&rep);
    /* eph */
    ge_nav_store st;
    ge_nav_store_new(&st);
    bool added;
    C_CHECK(ge_nav_store_insert(&st, nullptr, &added) == GC_ERR_NULL && !added, "insert nul");
    C_CHECK(ge_nav_store_merge(&st, nullptr) == GC_ERR_NULL, "merge nul");
    int8_t ch;
    C_CHECK(ge_nav_store_glo_channel(&st, gc_sat_new(GC_GLONASS, 1), &ch) == GC_NONE, "canal absent");
    C_CHECK(ge_nav_store_select(nullptr, gc_sat_new(GC_GPS, 1), ge_epoch_new(0, 0)) == nullptr, "select nul");
    size_t total = 9;
    C_CHECK(ge_nav_store_sats(&st, nullptr, 0, &total) == 0 && total == 0, "sats vide");
    ge_nav_store_free(&st);
    ge_nav_store_free(&st);
    /* eph, partie RTCM */
    ge_ephemeris ee;
    ge_kepler_eph kk = {0};
    ge_glo_eph gg = {0};
    uint8_t pl[GE_EPH_RTCM_MAX_LEN];
    size_t pn = 0;
    C_CHECK(ge_eph_from_rtcm(nullptr, 3, ge_epoch_new(0, 0), &ee) == GC_ERR_NULL &&
                ge_eph_from_rtcm(pl, sizeof pl, ge_epoch_new(0, 0), nullptr) == GC_ERR_NULL,
            "from_rtcm nul");
    C_CHECK(ge_eph_from_rtcm(nullptr, 0, ge_epoch_new(0, 0), &ee) == GC_NONE, "from_rtcm vide");
    kk.sat = gc_sat_new(GC_GPS, 3);
    gg.sat = gc_sat_new(GC_GLONASS, 3);
    gg.toe = ge_epoch_from_gps_civil(2026, 11, 20, 0, 0, 0.0);
    C_CHECK(ge_eph_to_rtcm(nullptr, pl, sizeof pl, &pn) == GC_ERR_NULL &&
                ge_eph_to_rtcm(&kk, nullptr, 8, &pn) == GC_ERR_NULL &&
                ge_eph_to_rtcm_glonass(nullptr, pl, sizeof pl, &pn) == GC_ERR_NULL &&
                ge_eph_to_rtcm_glonass(&gg, nullptr, 8, &pn) == GC_ERR_NULL,
            "to_rtcm nul");
    C_CHECK(ge_eph_to_rtcm(&kk, pl, sizeof pl, nullptr) == GC_OK, "to_rtcm sans longueur");
    pn = 0;
    C_CHECK(ge_eph_to_rtcm(&kk, nullptr, 0, &pn) == GC_ERR_BUF && pn == 61, "to_rtcm longueur 1019");
    kk.sat.sys = GC_BEIDOU;
    C_CHECK(ge_eph_to_rtcm(&kk, nullptr, 0, &pn) == GC_ERR_BUF && pn == GE_EPH_RTCM_MAX_LEN,
            "to_rtcm longueur 1042 = majorant");
    kk.sat.sys = GC_QZSS;
    C_CHECK(ge_eph_to_rtcm(&kk, nullptr, 0, &pn) == GC_NONE, "to_rtcm QZSS : None avant le tampon");
    C_CHECK(ge_eph_to_rtcm_glonass(&gg, nullptr, 0, &pn) == GC_ERR_BUF && pn == 45, "to_rtcm_glonass longueur");
    C_CHECK(ge_eph_to_rtcm_glonass(&gg, pl, sizeof pl, &pn) == GC_OK &&
                ge_eph_from_rtcm(pl, pn, gg.toe, &ee) == GC_OK && ee.glonass && ee.g.sat.prn == 3,
            "aller-retour 1020");
    gg.channel = -8;
    C_CHECK(ge_eph_to_rtcm_glonass(&gg, pl, sizeof pl, &pn) == GC_NONE, "canal < -7 refusé");
    /* intégration GLONASS bornée (écart voulu, GE_GLO_MAX_SPAN) : avant, un instant très loin de tb
     * (mesure abîmée) faisait tourner la boucle sans fin */
    {
        ge_glo_eph go = {0};
        go.sat = gc_sat_new(GC_GLONASS, 3);
        go.toe = gg.toe;
        go.pos[0] = 25.5e6;
        go.vel[1] = 3.9e3;
        double xg[6];
        bool fini = true, nan = true, nan2 = true;
        ge_glo_integrate(&go, ge_epoch_add_secs(go.toe, GE_GLO_MAX_SPAN), xg);
        for (int i = 0; i < 6; i++) fini = fini && isfinite(xg[i]);
        ge_glo_integrate(&go, ge_epoch_add_secs(go.toe, GE_GLO_MAX_SPAN + 60.0), xg);
        for (int i = 0; i < 6; i++) nan = nan && isnan(xg[i]);
        ge_glo_integrate(&go, ge_epoch_add_secs(go.toe, -1e12), xg);
        for (int i = 0; i < 6; i++) nan2 = nan2 && isnan(xg[i]);
        C_CHECK(fini, "glo : 30 jours intégrés");
        C_CHECK(nan && nan2, "glo : au-delà de 30 jours, NaN sans intégrer");
        ge_sat_state sg = ge_glo_state(&go, ge_epoch_add_secs(go.toe, 1e12));
        C_CHECK(isnan(sg.pos[0]) && isnan(sg.vel[2]), "glo : état NaN au-delà de 30 jours");
        bool tb = true;
        ge_glo_integrate(&go, ge_epoch_add_secs(go.toe, NAN), xg);
        for (int i = 0; i < 3; i++) tb = tb && xg[i] == go.pos[i] && xg[3 + i] == go.vel[i];
        C_CHECK(tb, "glo : instant NaN, état à tb comme en Rust");
    }
    /* series, network */
    ge_series_config scfg;
    ge_series_config_default(&scfg);
    ge_series_analysis sa;
    C_CHECK(ge_series_analyse(nullptr, 3, &scfg, &sa) == GC_ERR_NULL &&
                ge_series_analyse(nullptr, 0, nullptr, &sa) == GC_ERR_NULL &&
                ge_series_analyse(nullptr, 0, &scfg, nullptr) == GC_ERR_NULL,
            "series nul");
    C_CHECK(ge_series_analyse(nullptr, 0, &scfg, &sa) == GC_NONE && sa.steps == nullptr, "series vide");
    ge_daily_point dp[12];
    for (int i = 0; i < 12; i++)
        dp[i] = (ge_daily_point){58000.5 + i, {0.001 * i, -0.002 * i, (i % 3) * 0.001}, {0.001, 0.001, 0.003}};
    scfg.max_steps = SIZE_MAX; /* aucune allocation proportionnelle à max_steps */
    scfg.min_side = 2;
    C_CHECK(ge_series_analyse(dp, 12, &scfg, &sa) == GC_OK && sa.n == 12, "series max_steps démesuré");
    ge_series_analysis_free(&sa);
    ge_series_analysis_free(&sa);
    ge_network_config ncfg;
    ge_network_config_default(&ncfg);
    ge_network_result nr;
    C_CHECK(ge_network_adjust(3, nullptr, 2, &ncfg, &nr) == GC_ERR_NULL &&
                ge_network_adjust(3, nullptr, 0, nullptr, &nr) == GC_ERR_NULL &&
                ge_network_adjust(3, nullptr, 0, &ncfg, nullptr) == GC_ERR_NULL,
            "network nul");
    C_CHECK(ge_network_adjust(0, nullptr, 0, &ncfg, &nr) == GC_OK && nr.n_stations == 0 && nr.iterations == 1,
            "network vide");
    ge_network_result_free(&nr);
    ge_network_result_free(&nr);
    /* obs */
    ge_msm_block mb;
    uint8_t pay[4] = {0x43, 0x50, 0, 0}; /* 1077, tronqué */
    C_CHECK(ge_msm_from_rtcm(nullptr, 4, ge_epoch_new(0, 0), nullptr, 0, &mb) == GC_ERR_NULL &&
                ge_msm_from_rtcm(pay, 4, ge_epoch_new(0, 0), nullptr, 3, &mb) == GC_ERR_NULL &&
                ge_msm_from_rtcm(pay, 4, ge_epoch_new(0, 0), nullptr, 0, nullptr) == GC_ERR_NULL,
            "msm nul");
    C_CHECK(ge_msm_from_rtcm(pay, 4, ge_epoch_new(0, 0), nullptr, 0, &mb) == GC_NONE && mb.e.sats == nullptr,
            "msm tronqué");
    C_CHECK(ge_msm_from_rtcm(nullptr, 0, ge_epoch_new(0, 0), nullptr, 0, &mb) == GC_NONE, "msm vide");
    ge_epoch_assembler as;
    ge_epoch_assembler_init(&as);
    ge_epoch_obs eo;
    bool has_eo = true;
    C_CHECK(!ge_epoch_assembler_pop(&as, &eo) && !ge_epoch_assembler_flush(&as, &eo), "assembleur vide");
    C_CHECK(ge_epoch_assembler_push(&as, nullptr, &eo, &has_eo) == GC_ERR_NULL, "assembleur nul");
    memset(&mb, 0, sizeof mb);
    mb.e.station_id = 7;
    C_CHECK(ge_epoch_assembler_push(&as, &mb, &eo, &has_eo) == GC_OK && has_eo && eo.station_id == 7 &&
                eo.n_sats == 0,
            "assembleur bloc vide");
    ge_epoch_obs_free(&eo);
    ge_epoch_obs_free(&eo);
    ge_epoch_assembler_free(&as);
    ge_epoch_assembler_free(&as);
    ge_payloads pls;
    ge_msm7_encoder me;
    ge_msm7_encoder_init(&me);
    C_CHECK(ge_msm7_encode(&me, nullptr, 1, &pls) == GC_ERR_NULL && ge_msm7_encode(nullptr, &eo, 1, &pls) == GC_ERR_NULL,
            "msm7 nul");
    memset(&eo, 0, sizeof eo);
    C_CHECK(ge_msm7_encode(&me, &eo, 1, &pls) == GC_OK && pls.n == 0, "msm7 époque vide");
    int64_t cyc;
    C_CHECK(ge_msm7_phase_offset_cycles(&me, gc_sat_new(GC_GPS, 1), gc_signal_new(1, 'C'), &cyc) == GC_NONE,
            "décalage absent");
    ge_payloads_free(&pls);
    ge_payloads_free(&pls);
    ge_msm7_encoder_free(&me);
    ge_msm7_encoder_free(&me);
    C_CHECK(ge_lock_10bit_from_ms(UINT64_MAX) == 704 && ge_lock_ms_4bit(255) == (uint64_t)32 << 14, "verrouillage bornes");
    /* sigqc */
    ge_signal_qc qc;
    ge_signal_qc_init(&qc);
    ge_sigqc_window qw;
    C_CHECK(ge_signal_qc_push(nullptr, &eo) == GC_ERR_NULL && ge_signal_qc_push(&qc, nullptr) == GC_ERR_NULL &&
                ge_signal_qc_close(&qc, nullptr, nullptr, nullptr) == GC_ERR_NULL,
            "sigqc nul");
    C_CHECK(ge_signal_qc_close(&qc, nullptr, nullptr, &qw) == GC_OK && qw.epochs == 0 && !qw.has_slips_per_1000 &&
                !qw.has_completeness && !qw.has_igs_ok && qw.n_mp_rms_m == 0,
            "sigqc fenêtre vide");
    ge_sigqc_window_free(&qw);
    ge_sigqc_window_free(&qw);
    ge_signal_qc_free(&qc);
    /* ssr, provider */
    ge_ssr_store ss;
    ge_ssr_store_init(&ss, nullptr);
    C_CHECK(ss.opts.half_interval && ss.opts.max_age_bias_s == 1800.0, "ssr options par défaut");
    size_t nu = 9;
    gc_ssr_message sm;
    memset(&sm, 0, sizeof sm);
    C_CHECK(ge_ssr_ingest(nullptr, &sm, ge_epoch_new(0, 0), &nu) == GC_ERR_NULL &&
                ge_ssr_ingest(&ss, nullptr, ge_epoch_new(0, 0), &nu) == GC_ERR_NULL,
            "ssr nul");
    double dv;
    ge_sat_state sst;
    ge_nav_store nv;
    ge_nav_store_new(&nv);
    C_CHECK(ge_ssr_code_bias(&ss, gc_sat_new(GC_GPS, 1), gc_signal_new(1, 'C'), ge_epoch_new(0, 0), &dv) == GC_NONE &&
                ge_ssr_precise_state(&ss, &nv, gc_sat_new(GC_GPS, 1), ge_epoch_new(0, 0), &sst) == GC_NONE &&
                ge_ssr_precise_state(&ss, nullptr, gc_sat_new(GC_GPS, 1), ge_epoch_new(0, 0), &sst) == GC_ERR_NULL,
            "ssr magasin vide");
    ge_sat_provider sp = {GE_PROVIDER_SSR, &nv, GE_BIAS_NONE, nullptr, true, nullptr, nullptr, nullptr};
    C_CHECK(ge_provider_sat_state(&sp, gc_sat_new(GC_GPS, 1), ge_epoch_new(0, 0), &sst) == GC_ERR_NULL,
            "fournisseur SSR sans magasin");
    sp.ssr = &ss;
    C_CHECK(ge_provider_sat_state(&sp, gc_sat_new(GC_GPS, 1), ge_epoch_new(0, 0), &sst) == GC_NONE &&
                strcmp(ge_provider_name(&sp), "SSR") == 0 && ge_provider_name(nullptr) == nullptr,
            "fournisseur SSR vide");
    ge_nav_store_free(&nv);
    ge_ssr_store_free(&ss);
    ge_ssr_store_free(&ss);
    /* source globale recopiée vers gnss-codec (en dernier : état du processus) */
    ge_leap_observation o = {0};
    o.origin = GE_LEAP_UBX_RAWX;
    o.validated = true;
    o.at = ge_epoch_from_gps_civil(2028, 1, 1, 0, 0, 0.0);
    o.current_s = 19;
    int64_t before = gc_gps_utc_leap_s((o.at.sec + GE_GPS_EPOCH_UNIX + 3600) * 1000);
    C_CHECK(ge_leap_observe(ge_leap_global(), &o), "observe globale");
    int64_t after = gc_gps_utc_leap_s((o.at.sec + GE_GPS_EPOCH_UNIX + 3600) * 1000);
    C_CHECK(before == 18 && after == 19 && ge_leap_seconds(o.at.sec + 10) == 19, "saut recopié vers gnss-codec");
    int rc = gc_set_signal_leaps(nullptr, 0);
    C_CHECK(rc == GC_OK, "remise à zéro de la table gnss-codec");
}

void run_c_specific(void)
{
    linalg_checks();
    rng_checks();
    module_checks();
    run_c_specific_2c();
    run_c_specific_2d();
    run_c_specific_3();
    run_c_ppp_cinematique();
}
