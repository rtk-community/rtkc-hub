/* Observations virtuelles et trames RTCM 3 : port de crates/gnss-vrs/src/synthese.rs. */
#include "gnss_vrs/gv_synthese.h"

#include <math.h>
#include <stdckdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../engine/src/ge_text.h"
#include "c_port/linalg.h"
#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_rs.h"
#include "gnss_codec/gc_sat.h"
#include "gnss_codec/gc_station.h"
#include "gnss_engine/ge_models.h"
#include "gnss_vrs/gv_tropo.h"

/* Satellites corrigés exigés. */
#define SATELLITES_MIN 7
/* Satellites fermés exigés sur chaque côté du triangle. */
#define FERMES_COTE_MIN 4

void gv_synthese_free(gv_synthese *s)
{
    if (!s) return;
    ge_epoch_obs_free(&s->epoch);
    free(s->rtcm);
    memset(s, 0, sizeof *s);
}

void gv_qualite_free(gv_qualite *q)
{
    if (!q) return;
    ge_string_free(&q->raison);
}

void gv_decision_free(gv_decision *d)
{
    if (!d) return;
    if (d->sert) gv_synthese_free(&d->synthese);
    gv_qualite_free(&d->qualite);
    memset(d, 0, sizeof *d);
}

static int cmp_f64(const void *x, const void *y) { return gc_total_cmp(*(const double *)x, *(const double *)y); }

double gv_horloge_virtuelle(const gv_erreur_point *s, size_t n)
{
    /* Constellations dans l'ordre de première rencontre, avec le nombre de valeurs finies. */
    gc_constellation ordre[GC_N_CONSTELLATIONS];
    size_t compte[GC_N_CONSTELLATIONS] = {0}, no = 0;
    for (size_t i = 0; i < n; i++) {
        if (!isfinite(s[i].nondisp_m)) continue;
        size_t k = 0;
        while (k < no && ordre[k] != s[i].sat.sys) k++;
        if (k == no) {
            if (no == GC_N_CONSTELLATIONS) continue;
            ordre[no++] = s[i].sat.sys;
        }
        compte[k]++;
    }
    if (no == 0) return 0.0;
    size_t choisie = 0;
    for (size_t k = 1; k < no; k++)
        if (compte[k] > compte[choisie]) choisie = k;
    size_t m = compte[choisie];
    double *v = malloc(m * sizeof *v);
    if (!v) return NAN;
    size_t j = 0;
    for (size_t i = 0; i < n; i++)
        if (isfinite(s[i].nondisp_m) && s[i].sat.sys == ordre[choisie]) v[j++] = s[i].nondisp_m;
    qsort(v, m, sizeof *v, cmp_f64);
    double r = m % 2 == 1 ? v[m / 2] : 0.5 * (v[m / 2 - 1] + v[m / 2]);
    free(v);
    return r;
}

int gv_visee(const ge_nav_store *nav, gc_sat sat, ge_epoch t_rx, const double rcv[3], double portee0, double *range,
             double pos[3])
{
    if (!nav || !rcv || !range || !pos) return GC_ERR_NULL;
    if (!isfinite(rcv[0]) || !isfinite(rcv[1]) || !isfinite(rcv[2])) return GC_NONE;
    double tau = (isfinite(portee0) && portee0 > 1.0e6) ? portee0 / GC_C : 2.0e7 / GC_C;
    bool has = false;
    for (int k = 0; k < 8; k++) {
        ge_epoch t_tx = ge_epoch_add_secs(t_rx, -tau);
        const ge_ephemeris *eph = ge_nav_store_select(nav, sat, t_tx);
        if (!eph) return GC_NONE;
        ge_sat_state s = ge_eph_state(eph, t_tx);
        if (!isfinite(s.pos[0]) || !isfinite(s.pos[1]) || !isfinite(s.pos[2])) return GC_NONE;
        double e[3], sr[3];
        double r = ge_geometric_range(rcv, s.pos, e, sr);
        if (!isfinite(r) || r < 1.0e6) return GC_NONE;
        tau = r / GC_C;
        *range = r;
        memcpy(pos, s.pos, sizeof s.pos);
        has = true;
    }
    return has ? GC_OK : GC_NONE;
}

static double ecart_enroulement(const double mr[3], const ge_geodetic *mg, const double ms[3], const double pr[3],
                                const ge_geodetic *pg, const double ps[3], const double sun[3])
{
    double w_m = ge_phase_windup(mr, mg, ms, sun, false, 0.0);
    double w_v = ge_phase_windup(pr, pg, ps, sun, false, 0.0);
    double d = w_v - w_m;
    return isfinite(d) ? d - round(d) : 0.0;
}

typedef struct {
    double iono_l1_m, nondisp_m, d_rho_m, d_vent_cycles, f1_hz, antenne_m;
} decalage_t;

/* `decaler` : vrai si le signal est gardé. */
static bool decaler(gc_sat sat, bool has_glo, int8_t glo, const ge_obs_signal *sig, const decalage_t *d,
                    ge_obs_signal *out)
{
    double f;
    if (gc_frequency(sat.sys, sig->sig.band, has_glo, glo, &f) != GC_OK) return false;
    if (f <= 0.0 || d->f1_hz <= 0.0) return false;
    double d_iono = d->iono_l1_m * cp_powi(d->f1_hz / f, 2);
    if (!isfinite(d_iono) || !isfinite(d->nondisp_m)) return false;
    *out = *sig;
    out->has_code = false;
    out->has_phase = false;
    if (sig->has_code) {
        double c = sig->code + d->d_rho_m + d_iono + d->nondisp_m - d->antenne_m;
        if (isfinite(c)) {
            out->has_code = true;
            out->code = c;
        }
    }
    if (sig->has_phase) {
        double p = sig->phase + (d->d_rho_m - d_iono + d->nondisp_m - d->antenne_m) * f / GC_C + d->d_vent_cycles;
        if (isfinite(p)) {
            out->has_phase = true;
            out->phase = p;
        }
    }
    if (!out->has_code) out->code = 0.0;
    if (!out->has_phase) out->phase = 0.0;
    return out->has_code || out->has_phase;
}

static double sigma_tropo(const ge_net_core *core, const gv_resultat *champ, const double point[3])
{
    if (!champ->has_triangle) return 0.0;
    double dist[3], den;
    if (gv_tropo_geometrie(core, champ->triangle, champ->poids, point, dist, &den) != GC_OK) return 0.0;
    return gv_tropo_incertitude(dist, champ->poids, den);
}

static bool demande_ok(const ge_net_core *core, const gv_demande *d)
{
    if (d->n_coords != core->n_stations || d->n_bases != core->n_stations) return false;
    return isfinite(d->position[0]) && isfinite(d->position[1]) && isfinite(d->position[2]);
}

/* `composer` : GC_OK, GC_NONE, GC_ERR_NOMEM. */
static int composer(const ge_net_core *core, const ge_net_epoch *epoch, const gv_demande *d, gv_synthese *out)
{
    memset(out, 0, sizeof *out);
    if (!demande_ok(core, d)) return GC_NONE;
    gv_resultat champ;
    int rc = gv_interpoler(core, epoch, d->est_m, d->nord_m, d->coords, d->n_coords, d->methode, &champ);
    if (rc != GC_OK) return rc;
    rc = GC_NONE;
    if (!champ.has_ancrage) goto fin;
    size_t ancrage = champ.ancrage;
    if (ancrage >= d->n_bases || !d->bases[ancrage] || ancrage >= core->n_stations) goto fin;
    const ge_epoch_obs *maitre = d->bases[ancrage];
    const double *maitre_ecef = core->stations[ancrage].marker;
    double sigma_iono = 0.0, sigma_nondisp = 0.0;
    double sun[3], moon[3];
    ge_sun_moon_ecef(maitre->t, sun, moon);
    ge_geodetic geo_m = ge_geodetic_from_ecef(maitre_ecef);
    ge_geodetic geo_v = ge_geodetic_from_ecef(d->position);
    double horloge_m = gv_horloge_virtuelle(champ.satellites, champ.n_satellites);
    const ge_antenna_model *antenne = core->stations[ancrage].antenna;
    ge_epoch_obs v = {.t = maitre->t, .station_id = d->station_id};
    for (size_t q = 0; q < champ.n_satellites; q++) {
        const gv_erreur_point *corr = &champ.satellites[q];
        const ge_sat_obs *src = ge_epoch_obs_sat(maitre, corr->sat);
        if (!src) continue;
        double f1;
        if (gc_frequency(corr->sat.sys, 1, src->has_glo_channel, src->glo_channel, &f1) != GC_OK) continue;
        const ge_obs_signal *s0 = nullptr;
        for (size_t k = 0; k < src->n_signals && !s0; k++)
            if (src->signals[k].has_code) s0 = &src->signals[k];
        if (!s0) continue;
        double rho_m, pos_m[3], rho_v, pos_v[3];
        if (gv_visee(d->nav, corr->sat, maitre->t, maitre_ecef, s0->code, &rho_m, pos_m) != GC_OK) continue;
        if (gv_visee(d->nav, corr->sat, maitre->t, d->position, rho_m, &rho_v, pos_v) != GC_OK) continue;
        double d_rho = rho_v - rho_m;
        double d_tropo = champ.has_triangle
                             ? gv_tropo_ecart_altitude(core, champ.triangle, champ.poids, pos_v, d->position, maitre->t)
                             : 0.0;
        double d_vent = ecart_enroulement(maitre_ecef, &geo_m, pos_m, d->position, &geo_v, pos_v, sun);
        if (!isfinite(d_rho)) continue;
        double az_m, el_m;
        ge_azimuth_elevation(&geo_m, maitre_ecef, pos_m, &az_m, &el_m);
        ge_sat_obs so = {.sat = corr->sat, .has_glo_channel = src->has_glo_channel, .glo_channel = src->glo_channel};
        for (size_t k = 0; k < src->n_signals; k++) {
            const ge_obs_signal *sig = &src->signals[k];
            if (!ge_msm_signal_ok(corr->sat.sys, sig->sig)) continue;
            double antenne_m = 0.0;
            if (antenne && isfinite(el_m) && el_m > 0.0) {
                double x = ge_antenna_receiver_correction(antenne, corr->sat.sys, sig->sig.band, az_m, el_m);
                if (isfinite(x)) antenne_m = x;
            }
            decalage_t dc = {corr->iono_m, corr->nondisp_m - horloge_m + d_tropo, d_rho, d_vent, f1, antenne_m};
            ge_obs_signal o;
            if (!decaler(corr->sat, src->has_glo_channel, src->glo_channel, sig, &dc, &o)) continue;
            if (ge_sat_obs_push(&so, &o) != GC_OK) {
                ge_sat_obs_free(&so);
                ge_epoch_obs_free(&v);
                rc = GC_ERR_NOMEM;
                goto fin;
            }
        }
        if (so.n_signals == 0) {
            ge_sat_obs_free(&so);
            continue;
        }
        sigma_iono = fmax(sigma_iono, corr->sigma_iono_m);
        sigma_nondisp = fmax(sigma_nondisp, corr->sigma_nondisp_m);
        int pr = ge_epoch_obs_push(&v, &so);
        ge_sat_obs_free(&so);
        if (pr != GC_OK) {
            ge_epoch_obs_free(&v);
            rc = GC_ERR_NOMEM;
            goto fin;
        }
    }
    if (v.n_sats == 0) {
        ge_epoch_obs_free(&v);
        goto fin;
    }
    out->epoch = v;
    out->ancrage = ancrage;
    out->has_triangle = champ.has_triangle;
    out->triangle = champ.triangle;
    out->interieur = champ.interieur;
    out->n_sat = v.n_sats;
    /* La correction d'antenne de l'ancre a été retirée des observations dès que son modèle est connu. */
    out->antenne_neutralisee = antenne != nullptr;
    out->fermes_min = 0;
    out->sigma_iono_m = sigma_iono;
    out->sigma_nondisp_m = sigma_nondisp;
    out->sigma_tropo_m = sigma_tropo(core, &champ, d->position);
    rc = GC_OK;
fin:
    gv_resultat_free(&champ);
    return rc;
}

/* `ecrire_rtcm` : GC_OK, GC_NONE (1005 impossible), GC_ERR_NOMEM. */
static int ecrire_rtcm(const gv_demande *d, const ge_epoch_obs *epoch, ge_msm7_encoder *enc, uint8_t **out, size_t *len)
{
    *out = nullptr;
    *len = 0;
    bool h = d->has_hauteur && isfinite(d->hauteur_antenne_m) && d->hauteur_antenne_m >= 0.0;
    gc_station_position pos = {.msg_type = h ? 1006 : 1005,
                               .station_id = d->station_id,
                               .itrf_year = 0,
                               .gps = true,
                               .glonass = false,
                               .galileo = true,
                               .non_physical = true,
                               .single_oscillator = true,
                               .quarter_cycle = 0,
                               .x = d->position[0],
                               .y = d->position[1],
                               .z = d->position[2],
                               .has_antenna_height = h,
                               .antenna_height = h ? d->hauteur_antenne_m : 0.0};
    uint8_t charge[32];
    size_t cl;
    if (gc_encode_1005(&pos, charge, sizeof charge, &cl) != GC_OK) return GC_NONE;
    ge_payloads pl = {0};
    int rc = ge_msm7_encode(enc, epoch, d->station_id, &pl);
    if (rc != GC_OK) return rc;
    size_t cap = cl + 6;
    for (size_t i = 0; i < pl.n; i++)
        if (ckd_add(&cap, cap, pl.items[i].len + 6)) {
            ge_payloads_free(&pl);
            return GC_ERR_NOMEM;
        }
    uint8_t *buf = malloc(cap);
    if (!buf) {
        ge_payloads_free(&pl);
        return GC_ERR_NOMEM;
    }
    size_t n = 0, w;
    gc_frame_error fe;
    if (gc_try_encode_frame(charge, cl, buf, cap, &w, &fe) != GC_OK) {
        free(buf);
        ge_payloads_free(&pl);
        return GC_NONE;
    }
    n = w;
    for (size_t i = 0; i < pl.n; i++)
        if (gc_try_encode_frame(pl.items[i].data, pl.items[i].len, buf + n, cap - n, &w, &fe) == GC_OK) n += w;
    ge_payloads_free(&pl);
    *out = buf;
    *len = n;
    return GC_OK;
}

int gv_synthetiser(const ge_net_core *core, const ge_net_epoch *epoch, const gv_demande *d, ge_msm7_encoder *enc,
                   gv_synthese *out)
{
    if (!core || !epoch || !d || !enc || !out || !d->nav || (!d->coords && d->n_coords) || (!d->bases && d->n_bases))
        return GC_ERR_NULL;
    int rc = composer(core, epoch, d, out);
    if (rc != GC_OK) return rc;
    rc = ecrire_rtcm(d, &out->epoch, enc, &out->rtcm, &out->rtcm_len);
    if (rc != GC_OK) gv_synthese_free(out);
    return rc;
}

static size_t fermes_min(const ge_net_core *core, const ge_net_epoch *epoch, size_t triangle)
{
    if (triangle >= core->n_triangles) return 0;
    const ge_triangle *tri = &core->triangles[triangle];
    size_t m = SIZE_MAX;
    for (int z = 0; z < 3; z++) {
        size_t c = 0;
        for (size_t i = 0; i < epoch->n_links; i++)
            if (epoch->links[i].link == tri->link[z]) {
                for (size_t k = 0; k < epoch->links[i].n_corr; k++) c += epoch->links[i].sats[k].closed;
                break;
            }
        if (c < m) m = c;
    }
    return m;
}

/* Quatre premiers caractères d'un nom. */
static ge_sv court(const char *s, size_t n) { return ge_sv_take_chars(ge_sv_of(s ? s : "", s ? n : 0), 4); }

static int raison_l2(const ge_net_core *core, size_t triangle, ge_string *out)
{
    *out = (ge_string){0};
    if (triangle >= core->n_triangles) return GC_OK;
    const ge_triangle *tri = &core->triangles[triangle];
    gv_cote_l2 cotes[3];
    ge_ds noms[3] = {{0}, {0}, {0}};
    size_t nc = 0;
    int rc = GC_OK;
    for (int z = 0; z < 3; z++) {
        size_t idx = tri->link[z];
        if (idx >= core->n_links) continue;
        const ge_net_link *l = &core->links[idx];
        ge_sv a = l->a < core->n_stations ? court(core->stations[l->a].name, core->stations[l->a].name_len) : ge_sv_of("?", 1);
        ge_sv b = l->b < core->n_stations ? court(core->stations[l->b].name, core->stations[l->b].name_len) : ge_sv_of("?", 1);
        ge_ds_sv(&noms[nc], a);
        ge_ds_ch(&noms[nc], '-');
        ge_ds_sv(&noms[nc], b);
        ge_string sig;
        if (ge_net_link_signals(l, &sig) != GC_OK) {
            rc = GC_ERR_NOMEM;
            nc++;
            break;
        }
        cotes[nc].code = gv_lire_l2(sig.s, sig.len);
        ge_string_free(&sig);
        if (noms[nc].oom) {
            rc = GC_ERR_NOMEM;
            nc++;
            break;
        }
        cotes[nc].nom = noms[nc].s ? noms[nc].s : "";
        cotes[nc].nom_len = noms[nc].len;
        nc++;
    }
    if (rc == GC_OK) rc = gv_raison_codes(cotes, nc, out);
    for (size_t i = 0; i < 3; i++) ge_ds_free(&noms[i]);
    return rc;
}

static int set_raison(ge_string *r, const char *txt)
{
    size_t n = strlen(txt);
    char *s = malloc(n + 1);
    if (!s) return GC_ERR_NOMEM;
    memcpy(s, txt, n + 1);
    ge_string_free(r);
    r->s = s;
    r->len = n;
    return GC_OK;
}

int gv_juger(const ge_net_core *core, const ge_net_epoch *epoch, const gv_demande *d, gv_decision *out)
{
    if (!core || !epoch || !d || !out || !d->nav || (!d->coords && d->n_coords) || (!d->bases && d->n_bases))
        return GC_ERR_NULL;
    memset(out, 0, sizeof *out);
    if (!demande_ok(core, d)) return GC_NONE;
    gv_resultat champ;
    int rc = gv_interpoler(core, epoch, d->est_m, d->nord_m, d->coords, d->n_coords, d->methode, &champ);
    if (rc != GC_OK) return rc;
    bool ferme = false;
    if (champ.has_triangle) {
        ferme = true;
        for (size_t i = 0; i < epoch->n_failures; i++)
            if (epoch->failures[i].triangle == champ.triangle) ferme = false;
    }
    double si = 0.0, sn = 0.0;
    for (size_t i = 0; i < champ.n_satellites; i++) {
        si = fmax(si, champ.satellites[i].sigma_iono_m);
        sn = fmax(sn, champ.satellites[i].sigma_nondisp_m);
    }
    gv_qualite q = {.interieur = champ.interieur,
                    .ferme = ferme,
                    .n_sat = champ.n_satellites,
                    .fermes_min = champ.has_triangle ? fermes_min(core, epoch, champ.triangle) : 0,
                    .sigma_iono_m = si,
                    .sigma_nondisp_m = sn,
                    .sigma_tropo_m = sigma_tropo(core, &champ, d->position),
                    .has_ancrage = champ.has_ancrage,
                    .ancrage = champ.ancrage,
                    .has_triangle = champ.has_triangle,
                    .triangle = champ.triangle};
    if (!champ.interieur || !ferme) {
        out->sert = false;
        out->motif = !champ.interieur ? GV_HORS_DU_RESEAU : GV_TRIANGLE_OUVERT;
        out->qualite = q;
        gv_resultat_free(&champ);
        return GC_OK;
    }
    gv_synthese faite;
    rc = composer(core, epoch, d, &faite);
    if (rc < 0) {
        gv_resultat_free(&champ);
        return rc;
    }
    bool has_faite = rc == GC_OK;
    size_t n_sat = has_faite ? faite.n_sat : 0;
    q.n_sat = n_sat;
    if (has_faite) {
        faite.fermes_min = q.fermes_min;
        q.sigma_iono_m = faite.sigma_iono_m;
        q.sigma_nondisp_m = faite.sigma_nondisp_m;
    }
    if (n_sat < SATELLITES_MIN || q.fermes_min < FERMES_COTE_MIN) {
        if (has_faite) gv_synthese_free(&faite);
        rc = GC_OK;
        if (champ.has_triangle) rc = raison_l2(core, champ.triangle, &q.raison);
        if (rc == GC_OK && q.raison.len == 0) {
            char buf[128];
            snprintf(buf, sizeof buf, "%zu satellites corrigés, minimum %zu fermés par côté", n_sat, q.fermes_min);
            rc = set_raison(&q.raison, buf);
        }
        gv_resultat_free(&champ);
        if (rc != GC_OK) {
            gv_qualite_free(&q);
            return rc;
        }
        out->sert = false;
        out->motif = GV_TROP_PEU_DE_SATELLITES;
        out->qualite = q;
        return GC_OK;
    }
    gv_resultat_free(&champ);
    gv_qualite_free(&q);
    if (!has_faite) return GC_NONE;
    out->sert = true;
    out->synthese = faite;
    return GC_OK;
}

int gv_servir(const ge_net_core *core, const ge_net_epoch *epoch, const gv_demande *d, ge_msm7_encoder *enc,
              gv_decision *out)
{
    if (!enc) return GC_ERR_NULL;
    int rc = gv_juger(core, epoch, d, out);
    if (rc != GC_OK || !out->sert) return rc;
    rc = ecrire_rtcm(d, &out->synthese.epoch, enc, &out->synthese.rtcm, &out->synthese.rtcm_len);
    if (rc != GC_OK) gv_decision_free(out);
    return rc;
}

int gv_decision_qualite(const gv_decision *d, gv_qualite *out)
{
    if (!d || !out) return GC_ERR_NULL;
    memset(out, 0, sizeof *out);
    if (d->sert) {
        const gv_synthese *s = &d->synthese;
        *out = (gv_qualite){.interieur = s->interieur,
                            .ferme = true,
                            .n_sat = s->n_sat,
                            .fermes_min = s->fermes_min,
                            .sigma_iono_m = s->sigma_iono_m,
                            .sigma_nondisp_m = s->sigma_nondisp_m,
                            .sigma_tropo_m = s->sigma_tropo_m,
                            .has_ancrage = true,
                            .ancrage = s->ancrage,
                            .has_triangle = s->has_triangle,
                            .triangle = s->triangle};
        return GC_OK;
    }
    *out = d->qualite;
    out->raison = (ge_string){0};
    if (d->qualite.raison.len) {
        char *s = malloc(d->qualite.raison.len + 1);
        if (!s) return GC_ERR_NOMEM;
        memcpy(s, d->qualite.raison.s, d->qualite.raison.len);
        s[d->qualite.raison.len] = 0;
        out->raison.s = s;
        out->raison.len = d->qualite.raison.len;
    }
    return GC_OK;
}
