/*
 * Flux RTCM d'essai pour le contrôle croisé : le simulateur du moteur (`ge_sim`) joue un même ciel
 * (même graine du monde : orbites, horloges des satellites, atmosphère, marées) vu par plusieurs
 * récepteurs (graine propre : bruit, biais, ambiguïtés ; horloge propre). Un récepteur peut voir
 * l'antenne déplacée, une bande affaiblie, ou des sauts de cycle qu'il ne signale pas.
 * Rien de réel : aucune donnée enregistrée n'entre dans les essais.
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "c_port/rng.h"
#include "controle_recepteurs/cr_controle.h"
#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_station.h"
#include "gnss_engine/ge_eph.h"
#include "gnss_engine/ge_sim.h"

void cr_octets_liberer(cr_octets *o)
{
    if (!o) return;
    free(o->b);
    memset(o, 0, sizeof *o);
}

static int ajouter(cr_octets *o, const uint8_t *d, size_t n)
{
    if (o->n + n > o->cap) {
        size_t c = o->cap ? o->cap : 4096;
        while (c < o->n + n) c *= 2;
        uint8_t *b = realloc(o->b, c);
        if (!b) return GC_ERR_NOMEM;
        o->b = b;
        o->cap = c;
    }
    memcpy(o->b + o->n, d, n);
    o->n += n;
    return GC_OK;
}

static int trame(cr_octets *o, const uint8_t *p, size_t n)
{
    uint8_t f[GC_MAX_FRAME];
    size_t k = 0;
    if (gc_encode_frame(p, n, f, sizeof f, &k) != GC_OK) return GC_ERR_ARG;
    return ajouter(o, f, k);
}

void cr_fab_config_defaut(cr_fab_config *c, size_t n)
{
    if (!c) return;
    memset(c, 0, sizeof *c);
    c->debut = ge_epoch_from_utc(2026, 10, 31, 10, 0, 0.0);
    c->duree_s = 1200.0;
    c->intervalle_s = 1.0;
    c->graine_monde = 7;
    c->n = n > CR_MAX_RECEPTEURS ? CR_MAX_RECEPTEURS : n;
    for (size_t i = 0; i < CR_MAX_RECEPTEURS; i++) {
        c->r[i].graine = 101 + i;
        c->r[i].horloge_s = 50e-6 + 120e-6 * (double)i;
        c->r[i].station_id = (uint16_t)(1000 + i);
    }
}

static int station(cr_octets *o, const cr_fab_config *c, size_t r, const double pos[3])
{
    gc_station_position sp = {.msg_type = 1006, .station_id = c->r[r].station_id, .gps = true, .glonass = c->glonass,
                              .galileo = true, .x = pos[0], .y = pos[1], .z = pos[2], .has_antenna_height = true,
                              .antenna_height = 0.0};
    uint8_t p[GC_1005_MAX_LEN];
    size_t n = 0;
    int rc = gc_encode_1005(&sp, p, sizeof p, &n);
    if (rc == GC_OK) rc = trame(o, p, n);
    if (rc != GC_OK) return rc;
    gc_receiver_info ri;
    memset(&ri, 0, sizeof ri);
    ri.station_id = c->r[r].station_id;
    gc_rtcm_str_set(&ri.antenna, "SIMULEE", 7);
    char nom[16] = "SIMUL-0";
    nom[6] = (char)('1' + r);
    gc_rtcm_str_set(&ri.receiver, nom, 7);
    gc_rtcm_str_set(&ri.firmware, "0.0", 3);
    uint8_t q[GC_1033_MAX_LEN];
    rc = gc_encode_1033(&ri, q, sizeof q, &n);
    return rc == GC_OK ? trame(o, q, n) : rc;
}

static int ephemerides(cr_octets *o, const ge_sim_world *w, ge_epoch t)
{
    size_t total = 0;
    (void)ge_nav_store_sats(&w->nav, nullptr, 0, &total);
    gc_sat *sats = malloc((total + 1) * sizeof *sats);
    if (!sats) return GC_ERR_NOMEM;
    size_t ns = ge_nav_store_sats(&w->nav, sats, total, &total);
    int rc = GC_OK;
    for (size_t i = 0; i < ns && rc == GC_OK; i++) {
        const ge_ephemeris *e = ge_nav_store_select(&w->nav, sats[i], t);
        if (!e) continue;
        uint8_t p[GE_EPH_RTCM_MAX_LEN];
        size_t n = 0;
        int r = e->glonass ? ge_eph_to_rtcm_glonass(&e->g, p, sizeof p, &n) : ge_eph_to_rtcm(&e->k, p, sizeof p, &n);
        if (r == GC_OK) rc = trame(o, p, n);
    }
    free(sats);
    return rc;
}

/* C/N0 propre au récepteur, sauts non signalés. */
static int retoucher(ge_epoch_obs *ep, const cr_fab_config *c, size_t r, cp_stdrng *rng, double t_s)
{
    for (size_t i = 0; i < ep->n_sats; i++) {
        ge_sat_obs *s = &ep->sats[i];
        for (size_t k = 0; k < s->n_signals; k++) {
            ge_obs_signal *x = &s->signals[k];
            double bruit = 0.0;
            if (cp_rng_normal(rng, 0.0, 0.6, &bruit) != GC_OK) return GC_ERR_ARG;
            if (x->has_cnr) {
                x->cnr += bruit;
                if (c->r[r].bande_affaiblie && x->sig.band == c->r[r].bande_affaiblie) x->cnr -= c->r[r].affaiblissement_db;
                if (x->cnr < 20.0) x->cnr = 20.0;
            }
            for (size_t j = 0; j < c->n_sauts; j++) {
                const cr_fab_saut *sj = &c->sauts[j];
                if (sj->r == r && sj->sat.sys == s->sat.sys && sj->sat.prn == s->sat.prn && t_s >= sj->t_s && x->has_phase)
                    x->phase += (double)sj->cycles;
            }
        }
    }
    return GC_OK;
}

int cr_fabriquer(const cr_fab_config *c, cr_octets out[CR_MAX_RECEPTEURS])
{
    if (!c || !out) return GC_ERR_NULL;
    if (c->n < CR_MIN_RECEPTEURS || c->n > CR_MAX_RECEPTEURS || !(c->intervalle_s > 0.0) || !(c->duree_s > 0.0) ||
        c->n_sauts > sizeof c->sauts / sizeof c->sauts[0])
        return GC_ERR_ARG;
    for (size_t r = 0; r < CR_MAX_RECEPTEURS; r++) memset(&out[r], 0, sizeof out[r]);
    int rc = GC_OK;
    for (size_t r = 0; r < c->n && rc == GC_OK; r++) {
        if (!c->r[r].graine) {
            rc = GC_ERR_ARG;
            break;
        }
        ge_sim_config cfg;
        ge_sim_config_default(&cfg);
        cfg.start = c->debut;
        cfg.duration_s = c->duree_s;
        cfg.interval_s = c->intervalle_s;
        cfg.seed = c->graine_monde;
        cfg.receiver_seed = c->r[r].graine;
        cfg.clk_rcv_s = c->r[r].horloge_s;
        memcpy(cfg.arp_offset_enu, c->r[r].decalage_enu, sizeof cfg.arp_offset_enu);
        if (c->glonass) {
            cfg.systems[cfg.n_systems++] = GC_GLONASS;
            cfg.signals[cfg.n_signals++] = (ge_sim_signals){GC_GLONASS, {{1, 'C'}, {2, 'C'}}, 2};
        }
        ge_sim_world w;
        rc = ge_sim_world_new(&w, &cfg);
        if (rc != GC_OK) break;
        double pos[3];
        ge_geodetic_to_ecef(cfg.marker, pos);
        cp_stdrng rng;
        cp_stdrng_seed_from_u64(&rng, c->r[r].graine * UINT64_C(7919) + 13);
        ge_msm7_encoder enc;
        ge_msm7_encoder_init(&enc);
        size_t n_ep = (size_t)floor(c->duree_s / c->intervalle_s + 1e-9);
        for (size_t k = 0; k < n_ep && rc == GC_OK; k++) {
            double t_s = (double)k * c->intervalle_s;
            ge_epoch t = ge_epoch_add_secs(c->debut, t_s);
            if (fmod(t_s, 30.0) < c->intervalle_s * 0.5) rc = station(&out[r], c, r, pos);
            if (rc == GC_OK && fmod(t_s, 60.0) < c->intervalle_s * 0.5) rc = ephemerides(&out[r], &w, t);
            if (rc != GC_OK) break;
            ge_epoch_obs ep = {0};
            int g = ge_sim_next_epoch(&w, t, &ep, nullptr);
            if (g == GC_ERR_NOMEM) rc = g;
            if (g != GC_OK) {
                ge_epoch_obs_free(&ep);
                continue;
            }
            rc = retoucher(&ep, c, r, &rng, t_s);
            ge_payloads pl = {0};
            if (rc == GC_OK) rc = ge_msm7_encode(&enc, &ep, c->r[r].station_id, &pl);
            for (size_t j = 0; j < pl.n && rc == GC_OK; j++) rc = trame(&out[r], pl.items[j].data, pl.items[j].len);
            ge_payloads_free(&pl);
            ge_epoch_obs_free(&ep);
        }
        ge_msm7_encoder_free(&enc);
        ge_sim_world_free(&w);
    }
    if (rc != GC_OK)
        for (size_t r = 0; r < CR_MAX_RECEPTEURS; r++) cr_octets_liberer(&out[r]);
    return rc;
}
