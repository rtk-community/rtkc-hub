/* Essais propres au C : pointeurs NULL, longueurs nulles, tampons trop petits, valeurs
 * d'énumération invalides, bornes des tampons fixes. Complétés par check_caps, appelé sur chaque
 * encodage réussi du corpus. */
#include "gc_test/harness.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static const uint8_t P1005[] = {0x3E, 0xD0, 0x00};

static void nulls_bits_frame(void)
{
    gc_bitreader r;
    gc_br_init(&r, nullptr, 5);
    uint64_t v = 7;
    C_CHECK(gc_br_remaining(&r) == 0 && !gc_br_u(&r, 1, &v) && v == 7, "BitReader NULL");
    C_CHECK(gc_br_u(&r, 0, &v) && v == 0, "BitReader u(0)");
    /* Longueur dont le nombre de bits déborde : bornée, jamais repliée (pas de lecture). */
    static const uint8_t one = 0;
    gc_br_init(&r, &one, SIZE_MAX / 4);
    C_CHECK(gc_br_remaining(&r) == SIZE_MAX, "BitReader : len * 8 borné");
    gc_bitwriter w;
    gc_bw_init(&w, nullptr, 10);
    gc_bw_u(&w, 0xFFFF, 16);
    C_CHECK(w.overflow && gc_bw_len_bits(&w) == 16, "BitWriter NULL");

    uint8_t buf[GC_MAX_FRAME + 8];
    size_t len = 99;
    gc_frame_error fe;
    C_CHECK(gc_crc24q(nullptr, 10) == 0, "crc NULL");
    C_CHECK(gc_msg_type(nullptr, 4) == 0, "msg_type NULL");
    C_CHECK(gc_try_encode_frame(nullptr, 3, buf, sizeof buf, &len, &fe) == GC_ERR_NULL, "frame NULL");
    C_CHECK(gc_try_encode_frame(nullptr, 0, buf, sizeof buf, &len, &fe) == GC_OK && len == 6,
            "frame vide");
    C_CHECK(gc_try_encode_frame(P1005, 3, nullptr, 4, &len, &fe) == GC_ERR_NULL, "frame sortie NULL");
    C_CHECK(gc_try_encode_frame(P1005, 3, nullptr, 0, &len, &fe) == GC_ERR_BUF && len == 9,
            "frame : longueur nécessaire");
    uint8_t *big = calloc(2000, 1);
    if (!big) exit(2);
    C_CHECK(gc_try_encode_frame(big, 1024, buf, sizeof buf, &len, nullptr) == GC_ERR_DOMAIN,
            "frame trop longue, err NULL");
    C_CHECK(gc_encode_frame(big, 1024, buf, sizeof buf, &len) == GC_OK && len == 0,
            "encode_frame trop longue : vide");
    free(big);
    size_t off = 1, pl = 1;
    gc_frame_payload(nullptr, 10, &off, &pl);
    C_CHECK(off == 0 && pl == 0, "frame_payload NULL");

    gc_framer f;
    gc_framer_init(&f);
    gc_frame fr;
    C_CHECK(gc_framer_push(&f, nullptr, 3) == GC_ERR_NULL, "Framer push NULL");
    C_CHECK(gc_framer_push(&f, nullptr, 0) == GC_OK, "Framer push vide");
    C_CHECK(gc_framer_push(nullptr, P1005, 3) == GC_ERR_NULL, "Framer NULL");
    C_CHECK(gc_framer_next_frame(&f, nullptr) == GC_ERR_NULL, "Framer sortie NULL");
    C_CHECK(gc_framer_next_frame(nullptr, &fr) == GC_ERR_NULL, "Framer NULL 2");
    C_CHECK(gc_framer_next_frame(&f, &fr) == GC_NONE, "Framer vide");
    C_CHECK(gc_framer_pending(nullptr) == 0, "Framer pending NULL");
    gc_framer_free(&f);
    gc_framer_free(&f); /* double libération sans danger */
    gc_framer_free(nullptr);
    gc_framer_init(nullptr);
}

static void nulls_text(void)
{
    gc_gga g;
    char out[256];
    size_t len;
    C_CHECK(gc_parse_gga(nullptr, 0, &g) == GC_NONE, "GGA vide");
    C_CHECK(gc_parse_gga(nullptr, 3, &g) == GC_ERR_NULL, "GGA NULL");
    C_CHECK(gc_parse_gga("$GPGGA", 6, nullptr) == GC_ERR_NULL, "GGA sortie NULL");
    C_CHECK(gc_build_gga_full(nullptr, out, sizeof out, &len) == GC_ERR_NULL, "GGA champs NULL");
    C_CHECK(gc_build_gga(1, 2, 3, 4, 5, 6, nullptr, 10, &len) == GC_ERR_NULL, "GGA sortie NULL 2");
    C_CHECK(gc_build_gga(1, 2, 3, 4, 5, 6, nullptr, 0, &len) == GC_ERR_BUF && len > 0,
            "GGA longueur nécessaire");
    C_CHECK(gc_build_gga(1, 2, 3, 4, 5, 6, out, 1, &len) == GC_ERR_BUF && out[0] == 0,
            "GGA tampon d'un octet");

    gc_sat s;
    gc_signal sg;
    C_CHECK(gc_sat_parse(nullptr, 0, &s) == GC_NONE, "Sat vide");
    C_CHECK(gc_sat_parse(nullptr, 2, &s) == GC_ERR_NULL, "Sat NULL");
    C_CHECK(gc_sat_parse("G05", 3, nullptr) == GC_ERR_NULL, "Sat sortie NULL");
    C_CHECK(gc_signal_parse(nullptr, 0, &sg) == GC_NONE, "Signal vide");
    C_CHECK(gc_signal_parse(nullptr, 1, &sg) == GC_ERR_NULL, "Signal NULL");
    C_CHECK(gc_sat_parse("G\xff", 2, &s) == GC_NONE, "Sat UTF-8 invalide");
    C_CHECK(gc_signal_parse("1\xc3", 2, &sg) == GC_NONE, "Signal UTF-8 tronqué");
    C_CHECK(gc_sat_format(gc_sat_new(GC_GPS, 5), nullptr, 0) == 3, "Sat format taille");
    C_CHECK(gc_signal_format(gc_signal_new(1, 0x1F600), nullptr, 0) == 5, "Signal format taille");
    C_CHECK(gc_sys_letter((gc_constellation)42) == 0, "lettre invalide");
    double fq;
    C_CHECK(gc_frequency(GC_GPS, 1, false, 0, nullptr) == GC_ERR_NULL, "fréquence NULL");
    C_CHECK(gc_wavelength(GC_GPS, 1, false, 0, nullptr) == GC_ERR_NULL, "longueur d'onde NULL");
    C_CHECK(gc_frequency((gc_constellation)42, 1, false, 0, &fq) == GC_NONE, "fréquence invalide");

    /* Rust : utilitaires de compatibilité. */
    char t[8];
    C_CHECK(gc_fmt_fixed(t, sizeof t, 123456.789, 3, 0, false) == 10 && strcmp(t, "123456.") == 0,
            "fmt_fixed tronqué");
    C_CHECK(gc_fmt_fixed(nullptr, 0, -1.5, 1, 6, true) == 6, "fmt_fixed taille");
    C_CHECK(gc_fmt_fixed(t, sizeof t, -1.5, 1, 6, true) == 6 && strcmp(t, "-001.5") == 0,
            "fmt_fixed signe puis zéros");
    C_CHECK(gc_fmt_display(t, sizeof t, 0.1) == 3 && strcmp(t, "0.1") == 0, "fmt_display 0.1");
    C_CHECK(gc_fmt_display(t, 2, 1e20) == 21 && strcmp(t, "1") == 0, "fmt_display tronqué");
    char big[400];
    gc_fmt_display(big, sizeof big, 5e-324);
    C_CHECK(strncmp(big, "0.000", 5) == 0 && big[strlen(big) - 1] == '5', "fmt_display 5e-324");
    gc_fmt_display(big, sizeof big, 1.7976931348623157e308);
    C_CHECK(strlen(big) == 309 && big[0] == '1', "fmt_display f64::MAX");
    uint8_t bad[3] = {0xE0, 0x80, 0x41};
    char lossy[16];
    size_t ll;
    C_CHECK(gc_utf8_lossy(bad, 3, lossy, 4, &ll) == GC_ERR_BUF && ll == 7, "lossy petit tampon");
    C_CHECK(gc_utf8_lossy(bad, 3, lossy, sizeof lossy, &ll) == GC_OK && ll == 7 &&
                memcmp(lossy, "\xEF\xBF\xBD\xEF\xBF\xBD" "A", 7) == 0,
            "lossy E0 80");
    C_CHECK(gc_utf8_lossy(nullptr, 1, lossy, 4, &ll) == GC_ERR_NULL, "lossy NULL");
    double d;
    C_CHECK(!gc_parse_f64("0x10", 4, &d) && !gc_parse_f64(" 1", 2, &d) && !gc_parse_f64(nullptr, 0, &d),
            "parse_f64 grammaire");
    C_CHECK(gc_parse_f64("-NaN", 4, &d) && isnan(d) && signbit(d), "parse_f64 -NaN");
    uint8_t u8;
    C_CHECK(gc_parse_u8("+255", 4, &u8) && u8 == 255 && !gc_parse_u8("-0", 2, &u8) &&
                !gc_parse_u8("256", 3, &u8),
            "parse_u8");
    C_CHECK(gc_f64_as_i64(NAN) == 0 && gc_f64_as_i64(1e300) == INT64_MAX &&
                gc_f64_as_i64(-1e300) == INT64_MIN && gc_f64_as_u32(-5.0) == 0 &&
                gc_f64_as_u8(300.0) == 255 && gc_f64_as_u16(-0.5) == 0 &&
                gc_f64_as_u64(INFINITY) == UINT64_MAX,
            "conversions saturantes");
    C_CHECK(gc_wrap_add(INT64_MAX, 1) == INT64_MIN && gc_wrap_mul(INT64_MIN, -1) == INT64_MIN,
            "arithmétique à repli");
    C_CHECK(gc_div_euclid(-7, 2) == -4 && gc_rem_euclid(-7, 2) == 1 &&
                gc_rem_euclid(INT64_MIN, 7) >= 0,
            "division euclidienne");
    C_CHECK(gc_total_cmp(-0.0, 0.0) < 0 && gc_total_cmp(NAN, INFINITY) > 0 &&
                gc_total_cmp(-NAN, -INFINITY) < 0,
            "total_cmp");
    for (int code = -6; code <= 1; code++) C_CHECK(gc_strerror(code) != nullptr, "strerror");
}

static void nulls_station_crs_eph(void)
{
    uint8_t buf[256];
    size_t len;
    gc_station_position p;
    memset(&p, 0, sizeof p);
    C_CHECK(gc_decode_1005(nullptr, 0, &p) == GC_NONE, "1005 vide");
    C_CHECK(gc_decode_1005(nullptr, 4, &p) == GC_ERR_NULL, "1005 NULL");
    C_CHECK(gc_decode_1005(P1005, 3, nullptr) == GC_ERR_NULL, "1005 sortie NULL");
    C_CHECK(gc_encode_1005(nullptr, buf, sizeof buf, &len) == GC_ERR_NULL, "enc 1005 NULL");
    C_CHECK(gc_encode_1005(&p, nullptr, 5, &len) == GC_ERR_NULL, "enc 1005 sortie NULL");
    C_CHECK(gc_rewrite_1005(nullptr, 5, 0, 0, 0, buf, sizeof buf, &len) == GC_ERR_NULL, "rewrite NULL");
    gc_receiver_info *ri = calloc(1, sizeof *ri);
    if (!ri) exit(2);
    C_CHECK(gc_decode_1033(nullptr, 2, ri) == GC_ERR_NULL, "1033 NULL");
    C_CHECK(gc_encode_1033(nullptr, buf, sizeof buf, &len) == GC_ERR_NULL, "enc 1033 NULL");
    char longs[1000];
    memset(longs, 'a', sizeof longs);
    gc_rtcm_str_set(&ri->antenna, longs, sizeof longs);
    C_CHECK(ri->antenna.len == GC_RTCM_STR_CAP - 1 && ri->antenna.s[GC_RTCM_STR_CAP - 1] == 0,
            "rtcm_str tronquée");
    gc_rtcm_str_set(&ri->firmware, nullptr, 5);
    C_CHECK(ri->firmware.len == 0, "rtcm_str NULL");
    gc_rtcm_str_set(nullptr, "a", 1);
    C_CHECK(gc_encode_1033(ri, buf, sizeof buf, &len) == GC_OK && buf[3] == 31,
            "1033 : 31 octets au plus");
    free(ri);
    gc_glonass_bias gb;
    C_CHECK(gc_decode_1230(nullptr, 1, &gb) == GC_ERR_NULL, "1230 NULL");
    C_CHECK(gc_encode_1230(nullptr, buf, sizeof buf, &len) == GC_ERR_NULL, "enc 1230 NULL");
    gc_msm_header h;
    C_CHECK(gc_decode_msm_header(nullptr, 1, &h) == GC_ERR_NULL, "MSM NULL");
    C_CHECK(gc_decode_msm_header(nullptr, 0, nullptr) == GC_ERR_NULL, "MSM sortie NULL");
    const char *bands[32];
    size_t nb;
    C_CHECK(gc_msm_bands(nullptr, bands, &nb) == GC_ERR_NULL, "bands NULL");
    C_CHECK(gc_msm_kind(1077, nullptr, nullptr) == GC_OK, "msm_kind sorties NULL");
    C_CHECK(gc_constellation_code((gc_constellation)9) == nullptr, "code invalide");
    C_CHECK(gc_signal_band((gc_constellation)9, 2) == nullptr, "bande invalide");
    C_CHECK(gc_family_name((gc_family)99) == nullptr && gc_ssr_kind_name((gc_ssr_kind)99) == nullptr,
            "noms invalides");
    gc_eph_id id;
    C_CHECK(gc_ephemeris_id(nullptr, 2, &id) == GC_ERR_NULL, "éphéméride NULL");
    gc_announced_crs a;
    C_CHECK(gc_decode_crs(nullptr, 2, &a) == GC_ERR_NULL, "CRS NULL");
    C_CHECK(gc_encode_service_crs(nullptr, 0, 1, buf, sizeof buf, &len) == GC_OK && len == 5,
            "1300 nom vide");
    C_CHECK(gc_encode_service_crs(nullptr, 3, 1, buf, sizeof buf, &len) == GC_ERR_NULL, "1300 NULL");
    C_CHECK(gc_crs_family_of(nullptr, 5) == GC_CRS_UNKNOWN, "crs_family NULL");
}

static void time_checks(void)
{
    int64_t now = gc_now_unix_ms(), lat;
    C_CHECK(now > INT64_C(1700000000000), "now_unix_ms");
    C_CHECK(gc_current_gps_utc_leap_s() == GC_GPS_UTC_LEAP_S, "saut courant");
    C_CHECK(gc_set_signal_leaps(nullptr, 2) == GC_ERR_NULL, "sauts NULL");
    gc_msm_epoch e;
    memset(&e, 0, sizeof e);
    C_CHECK(gc_latency_ms(nullptr, 0, &lat) == GC_ERR_NULL && gc_latency_ms(&e, 0, nullptr) == GC_ERR_NULL,
            "latence NULL");
    e.kind = (gc_epoch_kind)9;
    C_CHECK(gc_latency_ms(&e, 0, &lat) == GC_ERR_ARG, "latence type invalide");
}

static void transfo_checks(void)
{
    uint8_t buf[GC_TRANSFO_MAX_LEN];
    size_t len;
    gc_transfo_error e;
    gc_helmert1021 *m = calloc(1, sizeof *m);
    if (!m) exit(2);
    C_CHECK(gc_encode_1021(nullptr, buf, sizeof buf, &len, &e) == GC_ERR_NULL, "1021 NULL");
    C_CHECK(gc_encode_1021(m, nullptr, 4, &len, &e) == GC_ERR_NULL, "1021 sortie NULL");
    /* Nom plus long que la structure ou UTF-8 invalide : NomInvalide, sans lecture au-delà. */
    m->source_name_len = 100000;
    C_CHECK(gc_encode_1021(m, buf, sizeof buf, &len, &e) == GC_ERR_DOMAIN &&
                e.kind == GC_TRANSFO_NOM_INVALIDE,
            "nom trop long");
    memcpy(m->source_name, "\xC3", 1);
    m->source_name_len = 1;
    C_CHECK(gc_encode_1021(m, buf, sizeof buf, &len, nullptr) == GC_ERR_DOMAIN, "nom UTF-8 invalide");
    /* Nom de 31 caractères ÿ (62 octets) : valide, la charge la plus longue tient. */
    for (int k = 0; k < 31; k++) memcpy(m->source_name + 2 * k, "\xC3\xBF", 2);
    m->source_name_len = 62;
    memcpy(m->target_name, m->source_name, 62);
    m->target_name_len = 62;
    m->has_source_a_m = m->has_source_b_m = m->has_target_a_m = m->has_target_b_m = true;
    m->source_a_m = m->target_a_m = 6378137.0;
    m->source_b_m = m->target_b_m = 6356752.314;
    C_CHECK(gc_encode_1021(m, buf, sizeof buf, &len, &e) == GC_OK && len == 114,
            "1021 le plus long : 114 octets");
    gc_helmert1021 *d = calloc(1, sizeof *d);
    if (!d) exit(2);
    C_CHECK(gc_decode_1021(buf, len, d, &e) == GC_OK && d->source_name_len == 62 &&
                memcmp(d->source_name, m->source_name, 62) == 0,
            "1021 relu");
    free(d);
    free(m);
    char msg[8];
    e.kind = GC_TRANSFO_TRONQUE;
    C_CHECK(gc_transfo_error_format(&e, msg, sizeof msg) > 7 && msg[7] == 0, "erreur tronquée");
    C_CHECK(gc_transfo_error_format(nullptr, msg, sizeof msg) == 0, "erreur NULL");
    gc_transfo_message tm;
    C_CHECK(gc_decode_transfo(nullptr, 2, &tm, &e) == GC_ERR_NULL, "decode_transfo NULL");
    C_CHECK(gc_decode_transfo(nullptr, 0, &tm, nullptr) == GC_ERR_DOMAIN, "decode_transfo vide");
    gc_residuals1023 r;
    C_CHECK(gc_decode_1023(P1005, 3, &r, nullptr) == GC_ERR_DOMAIN, "1023 err NULL");
}

/* Message phase-bias le plus long : 63 satellites × 31 biais. */
static void ssr_bounds(void)
{
    gc_ssr_message m;
    memset(&m, 0, sizeof m);
    m.header.format.igs = true;
    m.header.format.version = 1;
    m.header.constellation = GC_GPS;
    m.body.kind = GC_SSR_PHASE_BIAS;
    m.body.n = 63;
    m.body.v.phase_bias = calloc(63, sizeof *m.body.v.phase_bias);
    gc_phase_bias *bias = calloc(63 * 31, sizeof *bias);
    if (!m.body.v.phase_bias || !bias) exit(2);
    for (size_t k = 0; k < 63; k++) {
        m.body.v.phase_bias[k].prn = (uint8_t)(k + 1);
        m.body.v.phase_bias[k].biases = bias + 31 * k;
        m.body.v.phase_bias[k].n_biases = 31;
    }
    uint8_t *buf = malloc(GC_SSR_MAX_LEN);
    if (!buf) exit(2);
    size_t len;
    gc_ssr_encode_error e;
    C_CHECK(gc_encode_ssr_igs(&m, buf, GC_SSR_MAX_LEN, &len, &e) == GC_OK && len <= GC_SSR_MAX_LEN &&
                len > 8000,
            "SSR : majorant GC_SSR_MAX_LEN");
    gc_ssr_encoded enc;
    C_CHECK(gc_encode_ssr_igs_split(&m, &enc) == GC_OK && enc.n_payloads > 7 && enc.n_skipped == 0,
            "SSR découpé : charges multiples");
    gc_ssr_encoded_free(&enc);
    gc_ssr_encoded_free(&enc);
    /* Tableaux absents : erreur, jamais de lecture d'un pointeur NULL. */
    m.body.v.phase_bias[3].biases = nullptr;
    C_CHECK(gc_encode_ssr_igs(&m, buf, GC_SSR_MAX_LEN, &len, &e) == GC_ERR_NULL, "biais NULL");
    gc_phase_bias_entry *keep = m.body.v.phase_bias;
    m.body.v.phase_bias = nullptr;
    C_CHECK(gc_encode_ssr_rtcm(&m, buf, GC_SSR_MAX_LEN, &len, &e) == GC_ERR_NULL, "corps NULL");
    C_CHECK(gc_encode_ssr_rtcm_split(&m, &enc) == GC_ERR_NULL, "découpé corps NULL");
    m.body.v.phase_bias = keep;
    free(bias);
    free(m.body.v.phase_bias);

    /* VTEC le plus long : 4 couches de degré et d'ordre 16. */
    gc_ssr_message v;
    memset(&v, 0, sizeof v);
    v.header.constellation = GC_CONST_NONE;
    v.body.kind = GC_SSR_VTEC;
    gc_vtec_layer layers[4];
    memset(layers, 0, sizeof layers);
    for (int l = 0; l < 4; l++) {
        layers[l].degree = 16;
        layers[l].order = 16;
    }
    v.body.vtec.layers = layers;
    v.body.vtec.n_layers = 4;
    C_CHECK(gc_encode_ssr_rtcm(&v, buf, GC_SSR_MAX_LEN, &len, &e) == GC_OK && len == 2329,
            "VTEC le plus long");
    v.body.vtec.layers = nullptr;
    C_CHECK(gc_encode_ssr_rtcm(&v, buf, GC_SSR_MAX_LEN, &len, &e) == GC_ERR_NULL, "VTEC NULL");
    free(buf);
}

static void ssr_nulls(void)
{
    gc_ssr_message m;
    gc_ssr_body b;
    uint8_t buf[64];
    size_t len;
    uint16_t t;
    uint8_t u;
    gc_signal s;
    gc_ssr_encode_error e;
    C_CHECK(gc_decode_ssr(nullptr, 3, &m) == GC_ERR_NULL && gc_decode_ssr(nullptr, 0, nullptr) == GC_ERR_NULL,
            "decode_ssr NULL");
    C_CHECK(gc_decode_ssr(nullptr, 0, &m) == GC_NONE, "decode_ssr vide");
    C_CHECK(gc_encode_ssr_rtcm(nullptr, buf, sizeof buf, &len, &e) == GC_ERR_NULL, "enc SSR NULL");
    C_CHECK(gc_encode_ssr_igs_split(nullptr, nullptr) == GC_ERR_NULL, "split NULL");
    C_CHECK(gc_rtcm_ssr_msg(GC_GPS, GC_SSR_ORBIT, nullptr) == GC_ERR_NULL, "rtcm_ssr_msg NULL");
    C_CHECK(gc_rtcm_ssr_msg((gc_constellation)42, GC_SSR_ORBIT, &t) == GC_ERR_ARG, "rtcm_ssr_msg invalide");
    C_CHECK(gc_igs_ssr_subtype((gc_constellation)42, GC_SSR_ORBIT, &u) == GC_ERR_ARG, "subtype invalide");
    C_CHECK(gc_igs_ssr_subtype(GC_GPS, (gc_ssr_kind)42, &u) == GC_ERR_ARG, "subtype type invalide");
    C_CHECK(gc_rtcm_signal((gc_constellation)42, 0, &s) == GC_ERR_ARG &&
                gc_igs_signal((gc_constellation)-7, 0, &s) == GC_ERR_ARG &&
                gc_rtcm_signal_indicator((gc_constellation)42, s, &u) == GC_ERR_ARG,
            "tables invalides");
    C_CHECK(gc_rtcm_ssr_kind(1057, nullptr, nullptr) == GC_OK && gc_igs_ssr_kind(21, nullptr, nullptr) == GC_OK,
            "kind sorties NULL");
    gc_igs_ssr_header ih;
    C_CHECK(gc_decode_igs_ssr_header(nullptr, 1, &ih) == GC_ERR_NULL, "en-tête IGS NULL");
    C_CHECK(gc_ssr_body_prn_at(nullptr, 0, &u) == GC_ERR_NULL, "prn_at NULL");
    C_CHECK(gc_ssr_body_n_satellites(nullptr) == 0, "n_satellites NULL");
    memset(&b, 0, sizeof b);
    b.kind = GC_SSR_CLOCK;
    gc_ssr_body sel;
    C_CHECK(gc_ssr_body_select(&b, nullptr, 0, &sel) == GC_OK && sel.n == 0, "select vide");
    gc_ssr_body_free(&sel);
    C_CHECK(gc_ssr_body_select(&b, nullptr, 2, &sel) == GC_ERR_NULL, "select NULL");
    b.kind = (gc_ssr_kind)42;
    C_CHECK(gc_ssr_body_select(&b, nullptr, 0, &sel) == GC_ERR_ARG, "select type invalide");
    gc_ssr_body_free(nullptr);
    gc_ssr_message_free(nullptr);
    gc_ssr_encoded_free(nullptr);
    C_CHECK(gc_ssr_encoded_frames(nullptr, buf, 1, &len) == GC_ERR_NULL, "frames NULL");
    C_CHECK(gc_ssr_encoded_n_problems(nullptr) == 0 && gc_ssr_encoded_problem(nullptr, 0) == nullptr,
            "problems NULL");
    C_CHECK(gc_ssr_encode_error_satellite(nullptr, &u) == GC_ERR_NULL, "satellite NULL");
    C_CHECK(gc_ssr_encode_error_format(nullptr, (char *)buf, sizeof buf) == 0, "format NULL");
    C_CHECK(gc_ssr_header_update_interval_s(nullptr) == 0.0, "intervalle NULL");
}

static void compat_checks(void)
{
    size_t r;
    C_CHECK(ckd_add(&r, SIZE_MAX, (size_t)1) && !ckd_add(&r, (size_t)2, (size_t)3) && r == 5,
            "ckd_add");
    C_CHECK(ckd_sub(&r, (size_t)1, (size_t)2) && !ckd_sub(&r, (size_t)3, (size_t)2) && r == 1,
            "ckd_sub");
    C_CHECK(ckd_mul(&r, SIZE_MAX / 2 + 1, (size_t)2) && !ckd_mul(&r, (size_t)6, (size_t)7) &&
                r == 42,
            "ckd_mul");
    C_CHECK(strcmp(CP_CKD_IMPL, "stdckdint.h") == 0, "ckd_* de <stdckdint.h>");
    unsigned char z[16];
    memset(z, 0x5A, sizeof z);
    cp_memzero_secure(z, sizeof z);
    bool all0 = true;
    for (size_t k = 0; k < sizeof z; k++) all0 = all0 && z[k] == 0;
    C_CHECK(all0, "cp_memzero_secure");
    cp_memzero_secure(nullptr, 4);
}

void run_c_specific(void)
{
    nulls_bits_frame();
    nulls_text();
    nulls_station_crs_eph();
    time_checks();
    transfo_checks();
    ssr_bounds();
    ssr_nulls();
    compat_checks();
}
