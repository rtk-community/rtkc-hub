/* Cibles libFuzzer des lecteurs de fichiers du lot 2c (products, tides), du distributeur RTCM
 * (stream) et du lot 2d (crinex, sbf, ubx). FZ_CIBLE choisit le lecteur (voir le Makefile, cible `fuzz`) ; chaque entrée est
 * lue, ses résultats parcourus (écriture ou requêtes), puis tout est libéré : ASan et UBSan
 * signalent la moindre lecture hors tampon, fuite ou opération indéfinie. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_engine/ge_crinex.h"
#include "gnss_engine/ge_sbf.h"
#include "gnss_engine/ge_products.h"
#include "gnss_engine/ge_stream.h"
#include "gnss_engine/ge_tides.h"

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
        double a, b, h;
        (void)ge_ubx_parse_nav_pvt(data, size, &a, &b, &h);
        break;
    }
    default: {
        ge_feeder f;
        ge_feeder_new(&f);
        ge_epoch_obs *e = nullptr;
        size_t n = 0;
        (void)ge_feeder_push(&f, data, size, (ge_epoch){1400000000, 0.0}, &e, &n);
        for (size_t i = 0; i < n; i++) ge_epoch_obs_free(&e[i]);
        free(e);
        ge_feeder_free(&f);
        break;
    }
    }
    ge_string_free(&err);
    return 0;
}
