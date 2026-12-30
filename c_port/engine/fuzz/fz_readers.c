/* Cibles libFuzzer des lecteurs de fichiers du lot 2c (products, tides), du distributeur RTCM
 * (stream), du lot 2d (crinex, sbf, ubx), puis des décodeurs de gnss-codec (charge utile RTCM,
 * messages de transformation, GGA) et du contrôle RINEX. FZ_CIBLE choisit le lecteur (voir le Makefile, cible `fuzz`) ; chaque entrée est
 * lue, ses résultats parcourus (écriture ou requêtes), puis tout est libéré : ASan et UBSan
 * signalent la moindre lecture hors tampon, fuite ou opération indéfinie. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_bits.h"
#include "gnss_codec/gc_crs.h"
#include "gnss_codec/gc_eph.h"
#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_msm.h"
#include "gnss_codec/gc_nmea.h"
#include "gnss_codec/gc_ssr.h"
#include "gnss_codec/gc_station.h"
#include "gnss_codec/gc_transfo.h"
#include "gnss_engine/ge_crinex.h"
#include "gnss_engine/ge_sbf.h"
#include "gnss_engine/ge_products.h"
#include "gnss_engine/ge_rinexqc.h"
#include "gnss_engine/ge_stream.h"
#include "gnss_engine/ge_tides.h"
#include "gnss_engine/ge_ubx.h"

#ifndef FZ_CIBLE
#define FZ_CIBLE 0
#endif

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static int fz_sink(void *ctx, const char *p, size_t n)
{
    (void)ctx;
    volatile char x = 0;
    for (size_t i = 0; i < n; i++) x ^= p[i];
    return 0;
}

/* Flux RTCM donné au distributeur, comme le font le hub et la Station. */
static void fz_feeder(const uint8_t *d, size_t n)
{
    ge_feeder f;
    ge_feeder_new(&f);
    ge_epoch_obs *e = nullptr;
    size_t ne = 0;
    (void)ge_feeder_push(&f, d, n, (ge_epoch){1400000000, 0.0}, &e, &ne);
    for (size_t i = 0; i < ne; i++) ge_epoch_obs_free(&e[i]);
    free(e);
    ge_feeder_free(&f);
}

/* Chaque décodeur de gnss-codec sur une charge utile, sans rien supposer de son type. */
static void fz_decode_all(const uint8_t *p, size_t n)
{
    (void)gc_msg_type(p, n);
    gc_msm_header h;
    (void)gc_decode_msm_header(p, n, &h);
    gc_ssr_message m;
    if (gc_decode_ssr(p, n, &m) == GC_OK) gc_ssr_message_free(&m);
    gc_igs_ssr_header ih;
    (void)gc_decode_igs_ssr_header(p, n, &ih);
    gc_station_position sp;
    (void)gc_decode_1005(p, n, &sp);
    gc_receiver_info ri;
    (void)gc_decode_1033(p, n, &ri);
    gc_glonass_bias gb;
    (void)gc_decode_1230(p, n, &gb);
    gc_announced_crs crs;
    (void)gc_decode_crs(p, n, &crs);
    gc_transfo_message t;
    (void)gc_decode_transfo(p, n, &t, nullptr);
    gc_eph_id id;
    (void)gc_ephemeris_id(p, n, &id);
}

/* Égalité champ par champ de deux messages de transformation (NaN impossible : champs entiers
 * multipliés par une résolution). */
static bool fz_transfo_eq(const gc_transfo_message *a, const gc_transfo_message *b)
{
    if (a->kind != b->kind) return false;
#define FZ_E(m, c) (a->u.m.c == b->u.m.c)
    switch (a->kind) {
    case GC_TRANSFO_HELMERT:
        return a->u.helmert.source_name_len == b->u.helmert.source_name_len &&
               memcmp(a->u.helmert.source_name, b->u.helmert.source_name, a->u.helmert.source_name_len) == 0 &&
               a->u.helmert.target_name_len == b->u.helmert.target_name_len &&
               memcmp(a->u.helmert.target_name, b->u.helmert.target_name, a->u.helmert.target_name_len) == 0 &&
               FZ_E(helmert, system_id) && FZ_E(helmert, utilized_msgs) && FZ_E(helmert, plate_number) &&
               FZ_E(helmert, computation) && FZ_E(helmert, height_indicator) && FZ_E(helmert, validity_lat_deg) &&
               FZ_E(helmert, validity_lon_deg) && FZ_E(helmert, validity_dlat_deg) &&
               FZ_E(helmert, validity_dlon_deg) && FZ_E(helmert, dx_m) && FZ_E(helmert, dy_m) &&
               FZ_E(helmert, dz_m) && FZ_E(helmert, r1_arcsec) && FZ_E(helmert, r2_arcsec) &&
               FZ_E(helmert, r3_arcsec) && FZ_E(helmert, ds_ppm) && FZ_E(helmert, has_source_a_m) &&
               FZ_E(helmert, has_source_b_m) && FZ_E(helmert, has_target_a_m) && FZ_E(helmert, has_target_b_m) &&
               (!a->u.helmert.has_source_a_m || FZ_E(helmert, source_a_m)) &&
               (!a->u.helmert.has_source_b_m || FZ_E(helmert, source_b_m)) &&
               (!a->u.helmert.has_target_a_m || FZ_E(helmert, target_a_m)) &&
               (!a->u.helmert.has_target_b_m || FZ_E(helmert, target_b_m)) && FZ_E(helmert, hor_quality) &&
               FZ_E(helmert, ver_quality);
    case GC_TRANSFO_RESIDUALS:
        for (size_t i = 0; i < GC_POINTS_GRILLE; i++)
            if (!FZ_E(residuals, points[i].dlat_arcsec) || !FZ_E(residuals, points[i].dlon_arcsec) ||
                !FZ_E(residuals, points[i].dh_m))
                return false;
        return FZ_E(residuals, system_id) && FZ_E(residuals, horizontal_shift) && FZ_E(residuals, vertical_shift) &&
               FZ_E(residuals, origin_lat_deg) && FZ_E(residuals, origin_lon_deg) &&
               FZ_E(residuals, spacing_lat_deg) && FZ_E(residuals, spacing_lon_deg) &&
               FZ_E(residuals, mean_dlat_arcsec) && FZ_E(residuals, mean_dlon_arcsec) && FZ_E(residuals, mean_dh_m) &&
               FZ_E(residuals, hor_interp) && FZ_E(residuals, ver_interp) && FZ_E(residuals, hor_quality) &&
               FZ_E(residuals, ver_quality) && FZ_E(residuals, mjd);
    case GC_TRANSFO_PROJECTION:
        return FZ_E(projection, system_id) && FZ_E(projection, projection_type) && FZ_E(projection, lat_origin_deg) &&
               FZ_E(projection, lon_origin_deg) && FZ_E(projection, scale_ppm) && FZ_E(projection, false_easting_m) &&
               FZ_E(projection, false_northing_m);
    case GC_TRANSFO_LCC2SP:
        return FZ_E(lcc2sp, system_id) && FZ_E(lcc2sp, projection_type) && FZ_E(lcc2sp, lat_false_origin_deg) &&
               FZ_E(lcc2sp, lon_false_origin_deg) && FZ_E(lcc2sp, lat_sp1_deg) && FZ_E(lcc2sp, lat_sp2_deg) &&
               FZ_E(lcc2sp, easting_false_origin_m) && FZ_E(lcc2sp, northing_false_origin_m);
    case GC_TRANSFO_OBLIQUE_MERCATOR:
        return FZ_E(oblique_mercator, system_id) && FZ_E(oblique_mercator, projection_type) &&
               FZ_E(oblique_mercator, rectification) && FZ_E(oblique_mercator, lat_center_deg) &&
               FZ_E(oblique_mercator, lon_center_deg) && FZ_E(oblique_mercator, azimuth_deg) &&
               FZ_E(oblique_mercator, diff_arsg_deg) && FZ_E(oblique_mercator, scale_ppm) &&
               FZ_E(oblique_mercator, easting_center_m) && FZ_E(oblique_mercator, northing_center_m);
    }
#undef FZ_E
    return false;
}

static int fz_transfo_encode(const gc_transfo_message *m, uint8_t *out, size_t cap, size_t *n)
{
    switch (m->kind) {
    case GC_TRANSFO_HELMERT: return gc_encode_1021(&m->u.helmert, out, cap, n, nullptr);
    case GC_TRANSFO_RESIDUALS: return gc_encode_1023(&m->u.residuals, out, cap, n, nullptr);
    case GC_TRANSFO_PROJECTION: return gc_encode_1025(&m->u.projection, out, cap, n, nullptr);
    case GC_TRANSFO_LCC2SP: return gc_encode_1026(&m->u.lcc2sp, out, cap, n, nullptr);
    case GC_TRANSFO_OBLIQUE_MERCATOR: return gc_encode_1027(&m->u.oblique_mercator, out, cap, n, nullptr);
    }
    return GC_ERR_DOMAIN;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    const char *t = (const char *)data;
    ge_string err = {0}, s = {0};
    switch (FZ_CIBLE) {
    case 0: {
        ge_rinex_obs r;
        if (ge_parse_rinex_obs(t, size, &r, &err) == GC_OK) {
            if (ge_write_rinex_obs_dated(&r.header, r.epochs, r.n_epochs, 0.0, &s) == GC_OK) ge_string_free(&s);
            ge_rinex_obs_free(&r);
        }
        break;
    }
    case 1: {
        ge_nav_store nav;
        ge_nav_store_new(&nav);
        size_t n;
        if (ge_parse_rinex_nav(t, size, &nav, &n, &err) == GC_OK &&
            ge_write_rinex_nav_dated(&nav, GE_RINEX_V402, 0.0, &s) == GC_OK)
            ge_string_free(&s);
        ge_nav_store_free(&nav);
        break;
    }
    case 2: {
        ge_sp3 sp;
        ge_clock_file clk;
        if (ge_parse_sp3(t, size, &sp, &err) == GC_OK) {
            if (ge_parse_clk(t, size, &clk) == GC_OK) {
                ge_precise_provider pp = {&sp, &clk, nullptr, nullptr, nullptr, 7};
                ge_sat_provider p = ge_precise_provider_as(&pp);
                for (size_t i = 0; i < sp.n_sats; i++) {
                    ge_sat_state st;
                    ge_epoch e = sp.sats[i].n ? sp.sats[i].v[sp.sats[i].n / 2].t : (ge_epoch){0, 0.0};
                    (void)ge_provider_sat_state(&p, sp.sats[i].sat, ge_epoch_add_secs(e, 7.5), &st);
                }
                ge_clock_file_free(&clk);
            }
            ge_sp3_free(&sp);
        }
        break;
    }
    case 3: {
        ge_bias_file b;
        if (ge_parse_bia(t, size, &b) == GC_OK) {
            for (size_t i = 0; i < b.n; i++) {
                double v;
                if (b.osb[i].n) (void)ge_bias_osb_ns(&b, b.osb[i].sat, b.osb[i].sig, b.osb[i].v[0].start, &v);
            }
            ge_bias_file_free(&b);
        }
        break;
    }
    case 4: {
        ge_antex a;
        if (ge_parse_antex(t, size, &a) == GC_OK) {
            ge_strings names;
            if (ge_antex_receiver_names(&a, &names) == GC_OK) ge_strings_free(&names);
            for (size_t i = 0; i < a.n_receivers; i++) {
                const ge_antenna_model *m = &a.receivers[i].model;
                (void)ge_antenna_receiver_correction(m, GC_GALILEO, 5, 1.0, 0.7);
                ge_antenna_match how;
                (void)ge_antex_receiver_or_no_radome(&a, m->name.s, m->name.len, "", 0, &how);
            }
            const double sat[3] = {26560e3, 1e6, -2e6}, rcv[3] = {4.6e6, 0.4e6, 4.4e6};
            for (size_t i = 0; i < a.n_sats; i++)
                for (uint8_t b = 1; a.sats[i].n && b < 9; b++) {
                    double v;
                    (void)ge_antex_satellite_variation(&a, a.sats[i].sat, b, a.sats[i].v[0].from, sat, rcv, &v);
                }
            ge_antex_free(&a);
        }
        break;
    }
    case 5: {
        ge_blq b;
        if (ge_parse_blq(t, size, &b) == GC_OK) {
            for (size_t i = 0; i < b.n_stations; i++) {
                (void)ge_blq_station(&b, b.stations[i].station.s, b.stations[i].station.len);
                /* Recherche par code et par marqueur long (#174). */
                size_t n4 = b.stations[i].station.len < 4 ? b.stations[i].station.len : 4;
                (void)ge_blq_station(&b, b.stations[i].station.s, n4);
            }
            (void)ge_blq_station(&b, t, size < 16 ? size : 16);
            ge_blq_free(&b);
        }
        break;
    }
    case 7: {
        /* CRINEX (lot 2d) : décompression de l'entrée, puis compression de l'entrée et
         * relecture de ce qui en sort (aller-retour), et écrivain par morceaux. */
        ge_crx_error ce = {0};
        if (ge_crx_decompress_limited(t, size, 1u << 22, &s, &ce) == GC_OK) ge_string_free(&s);
        ge_crx_error_free(&ce);
        if (ge_crx_compress(t, size, "fz", 2, "d", 1, &s, &ce) == GC_OK) {
            ge_string back = {0};
            if (ge_crx_decompress(s.s, s.len, &back, &ce) == GC_OK) ge_string_free(&back);
            ge_string_free(&s);
        }
        ge_crx_error_free(&ce);
        ge_crx_writer *w;
        if (ge_crx_writer_new(fz_sink, nullptr, "fz", 2, "d", 1, &w) == GC_OK) {
            size_t half = size / 2;
            if (ge_crx_writer_write(w, data, half, &ce) == GC_OK && ge_crx_writer_write(w, data + half, size - half, &ce) == GC_OK)
                (void)ge_crx_writer_finish(w, &ce);
            ge_crx_error_free(&ce);
            ge_crx_writer_free(w);
        }
        break;
    }
    case 8: {
        /* SBF (lot 2d) : convertisseur sur l'entrée en deux morceaux, puis réencodage de ce
         * qui en sort. */
        ge_sbf_converter c;
        ge_sbf_converter_new(&c, 1);
        ge_leap_source ls;
        ge_leap_source_init(&ls);
        c.nav.leap = &ls;
        size_t half = size / 3;
        for (int k = 0; k < 2; k++) {
            ge_rx_output o;
            if (ge_sbf_converter_push(&c, data + (k ? half : 0), k ? size - half : half, &o) != GC_OK) continue;
            for (size_t i = 0; i < o.n_epochs; i++) {
                ge_bytes b;
                if (ge_sbf_encode_meas_epoch(&o.epochs[i], &b) == GC_OK) ge_bytes_free(&b);
            }
            for (size_t i = 0; i < o.n_ephs; i++) {
                ge_bytes *v;
                size_t n;
                if (ge_sbf_encode_raw_nav(&o.ephs[i], o.ephs[i].glonass ? o.ephs[i].g.toe : o.ephs[i].k.toe, &v, &n) == GC_OK)
                    ge_bytes_list_free(v, n);
            }
            ge_rx_output_free(&o);
        }
        ge_sbf_converter_free(&c);
        /* Bloc à CRC valide : identifiant, révision et corps arbitraires. */
        ge_bytes bloc;
        if (size >= 3 && ge_sbf_block((uint16_t)((data[0] | data[1] << 8) & 0x1fff), data[2] & 7, data + 3, size - 3, &bloc) == GC_OK) {
            ge_sbf_converter_new(&c, 1);
            ge_rx_output o;
            if (ge_sbf_converter_push(&c, bloc.b, bloc.n, &o) == GC_OK) ge_rx_output_free(&o);
            ge_sbf_converter_free(&c);
            ge_bytes_free(&bloc);
        }
        double a, b, h;
        (void)ge_sbf_parse_pvt_geodetic(data, size, &a, &b, &h);
        break;
    }
    case 9: {
        /* UBX (lot 2d). */
        ge_ubx_converter c;
        ge_ubx_converter_new(&c, 1);
        ge_leap_source ls;
        ge_leap_source_init(&ls);
        c.nav.leap = &ls;
        c.has_time_hint = true;
        c.time_hint = (ge_epoch){1400000000, 0.0};
        size_t half = size / 3;
        for (int k = 0; k < 2; k++) {
            ge_rx_output o;
            if (ge_ubx_converter_push(&c, data + (k ? half : 0), k ? size - half : half, &o) != GC_OK) continue;
            for (size_t i = 0; i < o.n_epochs; i++) {
                uint8_t *f;
                size_t n;
                if (ge_ubx_encode_rawx(&o.epochs[i], &f, &n) == GC_OK) free(f);
            }
            for (size_t i = 0; i < o.n_ephs; i++) {
                ge_bytes *v;
                size_t n;
                if (ge_ubx_encode_sfrbx(&o.ephs[i], c.time_hint, &v, &n) == GC_OK) ge_bytes_list_free(v, n);
            }
            ge_rx_output_free(&o);
        }
        ge_ubx_converter_free(&c);
        /* Trame à somme de contrôle valide : classe, identifiant et charge utile arbitraires. */
        uint8_t *trame;
        size_t nt;
        if (size >= 2 && ge_ubx_frame(data[0], data[1], data + 2, size - 2, &trame, &nt) == GC_OK) {
            ge_ubx_converter_new(&c, 1);
            ge_rx_output o;
            if (ge_ubx_converter_push(&c, trame, nt, &o) == GC_OK) ge_rx_output_free(&o);
            ge_ubx_converter_free(&c);
            free(trame);
        }
        double a, b, h;
        (void)ge_ubx_parse_nav_pvt(data, size, &a, &b, &h);
        break;
    }
    case 10: {
        /* Charge utile RTCM quelconque : chaque décodeur, puis le distributeur sur la trame à CRC
         * valide (le CRC 24 bits n'est pas à deviner). */
        size_t n = size > GC_MAX_PAYLOAD ? GC_MAX_PAYLOAD : size;
        fz_decode_all(data, n);
        uint8_t trame[GC_MAX_FRAME];
        size_t nt = 0;
        if (gc_encode_frame(data, n, trame, sizeof trame, &nt) != GC_OK) abort();
        fz_feeder(trame, nt);
        break;
    }
    case 11: {
        /* 1021, 1023, 1025, 1026, 1027 : le premier octet choisit le numéro. Un message décodé puis
         * réencodé doit se relire à l'identique. Une valeur décodable peut sortir de l'étendue
         * admise à l'écriture (latitude > 90°) : refus. */
        static const uint16_t types[] = {1021, 1023, 1025, 1026, 1027};
        if (size < 1) break;
        uint8_t p[GC_MAX_PAYLOAD + 2], q[GC_TRANSFO_MAX_LEN];
        gc_bitwriter w;
        gc_bw_init(&w, p, sizeof p);
        gc_bw_u(&w, types[data[0] % 5], 12);
        for (size_t i = 1; i < size && i <= GC_MAX_PAYLOAD; i++) gc_bw_u(&w, data[i], 8);
        gc_transfo_message m, r;
        if (gc_decode_transfo(p, gc_bw_len_bytes(&w), &m, nullptr) != GC_OK) break;
        size_t n = 0;
        int rc = fz_transfo_encode(&m, q, sizeof q, &n);
        if (rc == GC_ERR_DOMAIN) break;
        if (rc != GC_OK || gc_decode_transfo(q, n, &r, nullptr) != GC_OK || !fz_transfo_eq(&m, &r)) abort();
        break;
    }
    case 12: {
        gc_gga g;
        (void)gc_parse_gga(t, size, &g);
        break;
    }
    case 13: {
        ge_obs_report r;
        if (ge_check_obs(t, size, &r) == GC_OK) ge_obs_report_free(&r);
        break;
    }
    default: {
        /* Flux RTCM brut : tramage en deux poussées et décodage de chaque trame retenue, puis
         * distributeur sur le flux entier. */
        gc_framer f;
        gc_framer_init(&f);
        gc_frame fr;
        if (gc_framer_push(&f, data, size / 2) == GC_OK && gc_framer_push(&f, data + size / 2, size - size / 2) == GC_OK)
            while (gc_framer_next_frame(&f, &fr) == GC_OK) fz_decode_all(fr.raw + 3, fr.len - 6);
        gc_framer_free(&f);
        fz_feeder(data, size);
        break;
    }
    }
    ge_string_free(&err);
    return 0;
}
