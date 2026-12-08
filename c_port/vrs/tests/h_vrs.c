/* Parité du port de gnss-vrs (lot 3) : géométrie, champ, synthèse (RTCM d'une station
 * virtuelle) sur les scènes de essais_obs.rs et leurs variantes. */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gc_test/harness.h"
#include "gnss_engine/ge_netrtk.h"
#include "gnss_engine/ge_simnet.h"
#include "gnss_vrs/gv_biais_site.h"
#include "gnss_vrs/gv_champ.h"
#include "gnss_vrs/gv_geometrie.h"
#include "gnss_vrs/gv_pavage.h"
#include "gnss_vrs/gv_synthese.h"
#include "gnss_vrs/gv_temoin.h"
#include "gnss_codec/gc_frame.h"
#include "gnss_vrs/gv_humide.h"
#include "gnss_vrs/gv_tuiles.h"
#include "gnss_vrs/gv_service.h"
#include "gnss_vrs/gv_etat.h"

/* h_etat.c (lot B) */
bool h_etat_out_sessions(sb_t *o, gv_etat_reseau *e);
#include "../src/gv_outils.h"
#include "../src/gv_preuve.h"

static bool h_poids(tr_t *in, sb_t *out)
{
    double p[4][2];
    for (int k = 0; k < 4; k++) {
        p[k][0] = tr_f(in);
        p[k][1] = tr_f(in);
    }
    double w[3];
    if (gv_poids_barycentriques(p[0], p[1], p[2], p[3], w) == GC_OK) {
        for (int z = 0; z < 3; z++) sb_fc(out, w[z]);
        sb_b(out, gv_dans_le_triangle(w));
    } else {
        sb_none(out);
    }
    double w2[3] = {tr_f(in), tr_f(in), tr_f(in)};
    sb_b(out, gv_dans_le_triangle(w2));
    return !in->err;
}

static bool h_surface(tr_t *in, sb_t *out)
{
    double ancre[2] = {tr_f(in), tr_f(in)};
    size_t n = (size_t)tr_u(in);
    if (in->err || n > 1000) return false;
    double (*m)[4] = case_alloc((n + 1) * sizeof *m);
    for (size_t i = 0; i < n; i++)
        for (int z = 0; z < 4; z++) m[i][z] = tr_f(in);
    double q[2] = {tr_f(in), tr_f(in)};
    gv_ajustement a;
    if (gv_surface_ancree(ancre, (const double (*)[4])m, n, &a) == GC_OK) {
        double v, s;
        gv_ajustement_predire(&a, q[0], q[1], &v, &s);
        sb_fc(out, a.pente_est);
        sb_fc(out, a.pente_nord);
        sb_fc(out, v);
        sb_fc(out, s);
    } else {
        sb_none(out);
    }
    return !in->err;
}

static bool h_plan(tr_t *in, sb_t *out)
{
    size_t n = (size_t)tr_u(in);
    if (in->err || n > 1000) return false;
    double (*ms)[3] = case_alloc((n + 1) * sizeof *ms);
    for (size_t i = 0; i < n; i++)
        for (int z = 0; z < 3; z++) ms[i][z] = tr_f(in);
    ge_geodetic q = {tr_f(in), tr_f(in), tr_f(in)};
    gv_plan p;
    if (gv_plan_du_reseau((const double (*)[3])ms, n, &p) == GC_OK) {
        double *c = case_alloc((2 * n + 1) * sizeof *c);
        gv_coordonnees(&p, (const double (*)[3])ms, n, c);
        for (size_t i = 0; i < 2 * n; i++) sb_fc(out, c[i]);
        double e, no;
        gv_plan_projeter_geo(&p, &q, &e, &no);
        sb_fc(out, e);
        sb_fc(out, no);
    } else {
        sb_none(out);
    }
    return !in->err;
}

/* ---- Scènes ------------------------------------------------------------------------------- */
typedef struct {
    double duree_s, pas_s;
    uint64_t graine;
    double bruit_code, bruit_phase;
    bool horloges_nulles, has_hb;
    double hb[3];
    bool marees, vent, antenne_bases;
} banc_t;

/* sb_of écrit les flottants bit pour bit ; les calculés passent par sb_fc. */
static void sb_ofc(sb_t *o, bool has, double v)
{
    if (has)
        sb_fc(o, v);
    else
        sb_none(o);
}

static void epoch_obs_out_c(sb_t *o, const ge_epoch_obs *e)
{
    sb_i(o, e->t.sec);
    sb_f(o, e->t.frac);
    sb_u(o, e->station_id);
    sb_u(o, e->n_sats);
    for (size_t i = 0; i < e->n_sats; i++) {
        const ge_sat_obs *s = &e->sats[i];
        sb_u(o, s->sat.sys);
        sb_u(o, s->sat.prn);
        if (s->has_glo_channel)
            sb_i(o, s->glo_channel);
        else
            sb_none(o);
        sb_u(o, s->n_signals);
        for (size_t k = 0; k < s->n_signals; k++) {
            const ge_obs_signal *x = &s->signals[k];
            sb_u(o, x->sig.band);
            sb_u(o, x->sig.attr);
            sb_ofc(o, x->has_code, x->code);
            sb_ofc(o, x->has_phase, x->phase);
            sb_ofc(o, x->has_doppler, x->doppler);
            sb_ofc(o, x->has_cnr, x->cnr);
            sb_ou(o, x->has_lock, x->lock_ms);
            sb_b(o, x->slip);
            sb_b(o, x->half_cycle);
        }
    }
}

static void resultat_out(sb_t *o, const gv_resultat *r)
{
    sb_u(o, r->methode);
    sb_ou(o, r->has_ancrage, r->ancrage);
    sb_ou(o, r->has_triangle, r->triangle);
    for (int z = 0; z < 3; z++) sb_fc(o, r->poids[z]);
    sb_b(o, r->interieur);
    sb_u(o, r->n_satellites);
    for (size_t i = 0; i < r->n_satellites; i++) {
        const gv_erreur_point *s = &r->satellites[i];
        sb_u(o, s->sat.sys);
        sb_u(o, s->sat.prn);
        sb_fc(o, s->iono_m);
        sb_fc(o, s->nondisp_m);
        sb_fc(o, s->sigma_iono_m);
        sb_fc(o, s->sigma_nondisp_m);
    }
}

static void synthese_out(sb_t *o, const gv_synthese *s)
{
    epoch_obs_out_c(o, &s->epoch);
    sb_u(o, s->ancrage);
    sb_ou(o, s->has_triangle, s->triangle);
    sb_b(o, s->interieur);
    sb_u(o, s->n_sat);
    sb_u(o, s->fermes_min);
    sb_fc(o, s->sigma_iono_m);
    sb_fc(o, s->sigma_nondisp_m);
    sb_fc(o, s->sigma_tropo_m);
    sb_x(o, s->rtcm, s->rtcm_len);
}

static bool decision_out(sb_t *o, int rc, gv_decision *d)
{
    if (rc < 0) return false;
    if (rc == GC_NONE) {
        sb_none(o);
        return true;
    }
    if (d->sert) {
        sb_u(o, 0);
        synthese_out(o, &d->synthese);
    } else {
        sb_u(o, 1);
        sb_u(o, d->motif);
    }
    gv_qualite q;
    if (gv_decision_qualite(d, &q) != GC_OK) return false;
    sb_b(o, q.interieur);
    sb_b(o, q.ferme);
    sb_u(o, q.n_sat);
    sb_u(o, q.fermes_min);
    sb_fc(o, q.sigma_iono_m);
    sb_fc(o, q.sigma_nondisp_m);
    sb_fc(o, q.sigma_tropo_m);
    sb_x(o, q.raison.s ? q.raison.s : "", q.raison.len);
    sb_ou(o, q.has_ancrage, q.ancrage);
    sb_ou(o, q.has_triangle, q.triangle);
    gv_qualite_free(&q);
    gv_decision_free(d);
    return true;
}

/* `porter_antenne` de essais_obs.rs. */
static void porter_antenne(ge_epoch_obs *obs, size_t n, const double marqueur[3], const ge_nav_store *nav,
                           const ge_antenna_model *a)
{
    ge_geodetic geo = ge_geodetic_from_ecef(marqueur);
    for (size_t k = 0; k < n; k++) {
        ge_epoch_obs *e = &obs[k];
        for (size_t i = 0; i < e->n_sats; i++) {
            ge_sat_obs *so = &e->sats[i];
            const ge_ephemeris *eph = ge_nav_store_select(nav, so->sat, e->t);
            if (!eph) continue;
            ge_sat_state st = ge_eph_state(eph, ge_epoch_add_secs(e->t, -0.075));
            double az, el;
            ge_azimuth_elevation(&geo, marqueur, st.pos, &az, &el);
            for (size_t q = 0; q < so->n_signals; q++) {
                ge_obs_signal *sig = &so->signals[q];
                double f;
                if (gc_frequency(so->sat.sys, sig->sig.band, so->has_glo_channel, so->glo_channel, &f) != GC_OK) continue;
                double d = ge_antenna_receiver_correction(a, so->sat.sys, sig->sig.band, az, el);
                if (sig->has_code) sig->code += d;
                if (sig->has_phase) sig->phase += d * f / GC_C;
            }
        }
    }
}

static const ge_epoch_obs *obs_a(const ge_receiver_run *r, ge_epoch t)
{
    for (size_t k = 0; k < r->n; k++)
        if (fabs(ge_epoch_diff(r->obs[k].t, t)) < 1e-3) return &r->obs[k];
    return nullptr;
}

static bool temoin_loop(tr_t *in, sb_t *out, ge_network_run *run, ge_net_core *core, ge_net_epoch *eps, size_t n,
                        const double coords[6]);

static bool tuiles_loop(tr_t *in, sb_t *out, ge_network_run *run, ge_net_core *core, ge_net_epoch *eps, size_t n,
                        const double coords[6]);

static bool scene_run(tr_t *in, sb_t *out, int mode)
{
    banc_t b = {0};
    b.duree_s = tr_f(in);
    b.pas_s = tr_f(in);
    b.graine = tr_u(in);
    b.bruit_code = tr_f(in);
    b.bruit_phase = tr_f(in);
    b.horloges_nulles = tr_b(in);
    if (!tr_none(in)) {
        b.has_hb = true;
        for (int z = 0; z < 3; z++) b.hb[z] = tr_f(in);
    }
    b.marees = tr_b(in);
    b.vent = tr_b(in);
    b.antenne_bases = tr_b(in);
    if (in->err) return false;

    /* f64::to_radians : x · (π/180) en une multiplication. */
    ge_geodetic centre = {43.6 * 0.017453292519943295, 1.4 * 0.017453292519943295, 150.0};
    ge_sim_config world;
    ge_sim_config_default(&world);
    world.duration_s = b.duree_s;
    world.interval_s = b.pas_s;
    world.seed = b.graine;
    world.noise_code = b.bruit_code;
    world.noise_phase = b.bruit_phase;
    world.tides = b.marees;
    world.windup = b.vent;
    world.clk_rcv_s = b.horloges_nulles ? 0.0 : 50e-6;
    world.clk_rcv_drift = b.horloges_nulles ? 0.0 : 2e-9;
    ge_simnet_config cfg;
    ge_simnet_config_new(&cfg, centre, &world);
    cfg.atmosphere.iono.rays = GE_IONO_RAYS_PARALLEL;
    cfg.atmosphere.iono.has_bump = false;
    cfg.atmosphere.iono.has_wave = false;
    ge_atmosphere atmo = cfg.atmosphere;
    double *tri;
    size_t nt;
    if (ge_simnet_triangle(30.0 * sqrt(3.0), &tri, &nt) != GC_OK || nt != 3) return false;
    ge_net_receiver rs[5];
    memset(rs, 0, sizeof rs);
    bool ok = true;
    const char *noms[3] = {"B001", "B002", "B003"};
    for (int k = 0; k < 3 && ok; k++)
        ok = ge_net_receiver_base(noms[k], 4, ge_atmosphere_geodetic_at(&atmo, tri[2 * k], tri[2 * k + 1], 150.0), &rs[k]) == GC_OK;
    free(tri);
    ge_motion stat = {.kind = GE_MOTION_STATIC};
    ok = ok && ge_net_receiver_rover("ROV1", 4, ge_atmosphere_geodetic_at(&atmo, 3.0, -2.0, 150.0), stat, &rs[3]) == GC_OK;
    ok = ok && ge_net_receiver_base("PRES", 4, ge_atmosphere_geodetic_at(&atmo, 3.0 + 1.0, -2.0, 150.0), &rs[4]) == GC_OK;
    if (b.horloges_nulles)
        for (int k = 0; k < 5; k++) {
            rs[k].has_clock_s = true;
            rs[k].clock_s = 0.0;
        }
    if (b.has_hb)
        for (int k = 0; k < 3; k++) {
            rs[k].has_clock_s = true;
            rs[k].clock_s = b.hb[k];
        }
    cfg.receivers = rs;
    cfg.n_receivers = 5;
    ge_network_run run = {0};
    bool have_run = false;
    if (ok) {
        ok = ge_simnet_simulate(&cfg, &run) == GC_OK && run.n_receivers == 5;
        have_run = true;
    }
    ge_antenna_model ant;
    bool have_ant = false;
    if (ok && b.antenne_bases) {
        ok = ge_antenna_model_init(&ant) == GC_OK;
        have_ant = ok;
        if (ok) {
            const char *nm = "ESSAI DECALEE";
            ant.name.s = malloc(strlen(nm) + 1);
            ok = ant.name.s != nullptr;
            if (ok) {
                memcpy(ant.name.s, nm, strlen(nm) + 1);
                ant.name.len = strlen(nm);
            }
            ant.zen[0] = 0.0;
            ant.zen[1] = 90.0;
            ant.zen[2] = 5.0;
            const double p1[3] = {0.0, 0.0, 0.10}, p2[3] = {0.0, 0.0, 0.12};
            ok = ok && ge_antenna_set_pco(&ant, (ge_ant_key){'G', 1}, p1) == GC_OK &&
                 ge_antenna_set_pco(&ant, (ge_ant_key){'G', 2}, p2) == GC_OK &&
                 ge_antenna_set_pco(&ant, (ge_ant_key){'G', 5}, p2) == GC_OK;
        }
        for (int k = 0; ok && k < 3; k++) {
            double m[3];
            ge_geodetic_to_ecef(rs[k].marker, m);
            porter_antenne(run.receivers[k].obs, run.receivers[k].n, m, &run.nav, &ant);
        }
    }
    ge_net_station st[3];
    for (int k = 0; k < 3; k++) {
        double m[3];
        ge_geodetic_to_ecef(rs[k].marker, m);
        ge_net_station_new(&st[k], noms[k], 4, m);
        st[k].antenna = have_ant ? &ant : nullptr;
    }
    ge_net_config ncfg;
    ge_net_config_default(&ncfg);
    ge_net_core core;
    bool have_core = false;
    size_t n = 0;
    ge_net_epoch *eps = nullptr;
    if (ok) {
        ok = ge_net_core_new(&core, &ncfg, st, 3) == GC_OK;
        have_core = ok;
    }
    if (ok) {
        n = SIZE_MAX;
        for (size_t r = 0; r < 5; r++)
            if (run.receivers[r].n < n) n = run.receivers[r].n;
        eps = calloc(n ? n : 1, sizeof *eps);
        ok = eps != nullptr;
    }
    size_t done = 0;
    for (size_t k = 0; ok && k < n; k++) {
        ge_epoch t = run.receivers[0].truth[k].t;
        const ge_epoch_obs *obs[3];
        for (int r = 0; r < 3; r++) obs[r] = obs_a(&run.receivers[r], t);
        ok = ge_net_core_process(&core, t, obs, 3, &run.nav, &eps[k]) == GC_OK;
        if (ok) done++;
    }
    double coords[6] = {0}, rover_ecef[3] = {0}, rover_est = 0.0, rover_nord = 0.0;
    if (ok) {
        double mk[3][3];
        for (int k = 0; k < 3; k++) memcpy(mk[k], core.stations[k].marker, sizeof mk[k]);
        gv_plan plan;
        ok = gv_plan_du_reseau((const double (*)[3])mk, 3, &plan) == GC_OK;
        gv_coordonnees(&plan, (const double (*)[3])mk, 3, coords);
        ge_geodetic_to_ecef(run.receivers[3].receiver.marker, rover_ecef);
        gv_plan_projeter(&plan, rover_ecef, &rover_est, &rover_nord);
    }
    if (ok) {
        sb_u(out, n);
        sb_fc(out, rover_est);
        sb_fc(out, rover_nord);
        for (int z = 0; z < 6; z++) sb_fc(out, coords[z]);
    }
    if (ok && mode == 1) {
        ok = temoin_loop(in, out, &run, &core, eps, n, coords);
        n = 0;
    }
    if (ok && mode == 2) {
        ok = tuiles_loop(in, out, &run, &core, eps, n, coords);
        n = 0;
    }
    ge_msm7_encoder enc_sert, enc_haut, enc_mc;
    ge_msm7_encoder_init(&enc_sert);
    ge_msm7_encoder_init(&enc_haut);
    ge_msm7_encoder_init(&enc_mc);
    for (size_t k = 0; ok && k < n; k++) {
        const ge_net_epoch *ep = &eps[k];
        ge_epoch t = run.receivers[0].truth[k].t;
        const ge_epoch_obs *bases[3];
        for (int r = 0; r < 3; r++) bases[r] = obs_a(&run.receivers[r], t);
        gv_demande dem = {.nav = &run.nav,
                          .coords = coords,
                          .n_coords = 3,
                          .est_m = rover_est,
                          .nord_m = rover_nord,
                          .bases = bases,
                          .n_bases = 3,
                          .station_id = 2101,
                          .methode = GV_LINEAIRE};
        memcpy(dem.position, rover_ecef, sizeof rover_ecef);
        gv_resultat r;
        for (int m = 0; m < 2 && ok; m++) {
            ok = gv_interpoler(&core, ep, rover_est, rover_nord, coords, 3, m ? GV_MOINDRES_CARRES : GV_LINEAIRE, &r) == GC_OK;
            if (ok) resultat_out(out, &r);
            gv_resultat_free(&r);
        }
        gv_erreur_triangle *et;
        size_t ne;
        if (ok) ok = gv_erreurs_triangle(&core, ep, 0, &et, &ne) == GC_OK;
        if (ok) {
            sb_u(out, ne);
            for (size_t i = 0; i < ne; i++) {
                sb_u(out, et[i].sat.sys);
                sb_u(out, et[i].sat.prn);
                for (int z = 0; z < 3; z++) {
                    sb_u(out, et[i].sommets[z].station);
                    sb_fc(out, et[i].sommets[z].iono_m);
                    sb_fc(out, et[i].sommets[z].nondisp_m);
                    sb_fc(out, et[i].sommets[z].sigma_iono_m);
                    sb_fc(out, et[i].sommets[z].sigma_nondisp_m);
                }
                sb_fc(out, et[i].fermeture_iono_m);
                sb_fc(out, et[i].fermeture_nondisp_m);
            }
            free(et);
        }
        gv_decision d;
        if (ok) ok = decision_out(out, gv_servir(&core, ep, &dem, &enc_sert, &d), &d);
        /* Un autre point, 1006 avec hauteur d'antenne. */
        if (ok) {
            ge_geodetic geo = ge_geodetic_from_ecef(rover_ecef);
            const double enu[3] = {-4000.0, 6000.0, 35.0};
            double dd[3];
            ge_geodetic_from_enu(&geo, enu, dd);
            gv_demande d2 = dem;
            d2.est_m = rover_est - 4000.0;
            d2.nord_m = rover_nord + 6000.0;
            for (int z = 0; z < 3; z++) d2.position[z] = rover_ecef[z] + dd[z];
            d2.has_hauteur = k % 3 != 2;
            d2.hauteur_antenne_m = k % 3 == 0 ? 1.5 : -1.0;
            gv_synthese s;
            int rc = gv_synthetiser(&core, ep, &d2, &enc_haut, &s);
            if (rc == GC_OK) {
                synthese_out(out, &s);
                gv_synthese_free(&s);
            } else if (rc == GC_NONE) {
                sb_none(out);
            } else {
                ok = false;
            }
        }
        if (ok) {
            gv_demande d3 = dem;
            d3.est_m = rover_est + 80000.0;
            ok = decision_out(out, gv_juger(&core, ep, &d3, &d), &d);
        }
        if (ok) {
            gv_demande d4 = dem;
            d4.methode = GV_MOINDRES_CARRES;
            ok = decision_out(out, gv_servir(&core, ep, &d4, &enc_mc, &d), &d);
        }
    }
    ge_msm7_encoder_free(&enc_sert);
    ge_msm7_encoder_free(&enc_haut);
    ge_msm7_encoder_free(&enc_mc);
    for (size_t k = 0; k < done; k++) ge_net_epoch_free(&eps[k]);
    free(eps);
    if (have_core) ge_net_core_free(&core);
    if (have_ant) ge_antenna_model_free(&ant);
    if (have_run) ge_network_run_free(&run);
    for (int k = 0; k < 5; k++) ge_net_receiver_free(&rs[k]);
    return ok && !in->err;
}

static bool h_tuile(tr_t *in, sb_t *out)
{
    gv_tuile a = {(int32_t)tr_i(in), (int32_t)tr_i(in)}, b = {(int32_t)tr_i(in), (int32_t)tr_i(in)};
    gv_tuile v[6];
    gv_tuile_voisines(a, v);
    for (int k = 0; k < 6; k++) {
        sb_i(out, v[k].q);
        sb_i(out, v[k].r);
    }
    sb_i(out, gv_tuile_pas_vers(a, b));
    sb_u(out, gv_tuile_identifiant(a));
    char nom[32];
    size_t n = gv_tuile_nom(a, nom, sizeof nom);
    sb_x(out, nom, n);
    sb_i(out, gv_tuile_cmp(a, b));
    return !in->err;
}

static bool h_pavage(tr_t *in, sb_t *out)
{
    ge_geodetic o = {tr_f(in), tr_f(in), tr_f(in)};
    double rayon = tr_f(in);
    gv_pavage p;
    if (gv_pavage_nouveau(o, rayon, &p) != GC_OK) {
        sb_none(out);
        return !in->err;
    }
    sb_fc(out, p.rayon_m);
    sb_fc(out, gv_pavage_apotheme_m(&p));
    sb_fc(out, gv_pavage_surface_m2(&p));
    size_t n = (size_t)tr_u(in);
    double marge = tr_f(in);
    if (in->err || n > 1000) return false;
    gv_affectation aff = {0};
    for (size_t k = 0; k < n; k++) {
        double x[3] = {tr_f(in), tr_f(in), tr_f(in)};
        double e, nn;
        gv_pavage_plan(&p, x, &e, &nn);
        sb_fc(out, e);
        sb_fc(out, nn);
        gv_tuile t = gv_pavage_tuile(&p, x);
        sb_i(out, t.q);
        sb_i(out, t.r);
        double ce, cn;
        gv_pavage_centre_plan(&p, t, &ce, &cn);
        sb_fc(out, ce);
        sb_fc(out, cn);
        double c[3];
        gv_pavage_centre(&p, t, 50.0, c);
        for (int z = 0; z < 3; z++) sb_fc(out, c[z]);
        double sp[6][2], sg[6][2];
        gv_pavage_sommets_plan(&p, t, sp);
        gv_pavage_sommets(&p, t, sg);
        for (int z = 0; z < 6; z++) {
            sb_fc(out, sp[z][0]);
            sb_fc(out, sp[z][1]);
        }
        for (int z = 0; z < 6; z++) {
            sb_fc(out, sg[z][0]);
            sb_fc(out, sg[z][1]);
        }
        sb_fc(out, gv_pavage_norme_hex(&p, t, e, nn));
        sb_b(out, gv_pavage_dans(&p, t, e, nn, marge));
        sb_fc(out, gv_pavage_distance_centre_m(&p, t, x));
        gv_tuile a, b;
        if (gv_affectation_suivre(&aff, &p, e, nn, marge, &a, &b)) {
            sb_i(out, a.q);
            sb_i(out, a.r);
            sb_i(out, b.q);
            sb_i(out, b.r);
        } else {
            sb_none(out);
        }
        sb_u(out, aff.changements);
    }
    return !in->err;
}

/* ---- Biais connu du site -------------------------------------------------------------------- */
static void etat_site_out(sb_t *o, const gv_etat_site *e)
{
    sb_u(o, e->kind);
    if (e->kind == GV_SITE_CONNU) {
        for (int z = 0; z < 3; z++) sb_fc(o, e->enu_m[z]);
        sb_u(o, e->cases);
        sb_u(o, e->jours);
        sb_i(o, e->premier);
        sb_i(o, e->dernier);
    } else if (e->kind == GV_SITE_APPRENTISSAGE) {
        sb_u(o, e->jours);
        sb_u(o, e->requis);
    } else {
        for (int z = 0; z < 3; z++) sb_fc(o, e->enu_m[z]);
    }
    sb_b(o, gv_etat_site_connu(e));
    ge_string t;
    if (gv_etat_site_texte(e, &t) == GC_OK) {
        sb_x(o, t.s ? t.s : "", t.len);
        ge_string_free(&t);
    }
}

static void jour_site_out(sb_t *o, const gv_jour_site *j)
{
    sb_i(o, j->jour);
    sb_u(o, j->epoques);
    for (int z = 0; z < 3; z++) sb_fc(o, j->enu_m[z]);
    sb_b(o, j->appris);
    sb_u(o, j->n_carte);
    for (size_t k = 0; k < j->n_carte; k++) {
        sb_i(o, j->carte[k].c.az);
        sb_i(o, j->carte[k].c.el);
        sb_fc(o, j->carte[k].m);
        sb_u(o, j->carte[k].n);
    }
}

static bool ecrire_out(sb_t *o, const gv_jour_site *h, size_t n)
{
    ge_string s;
    if (gv_ecrire_historique(h, n, &s) != GC_OK) return false;
    sb_x(o, s.s ? s.s : "", s.len);
    ge_string_free(&s);
    return true;
}

static bool h_site_csv(tr_t *in, sb_t *out)
{
    size_t n;
    const char *csv = (const char *)tr_x(in, &n);
    gv_jour_site *h;
    size_t nh;
    if (gv_lire_historique(csv, n, &h, &nh) != GC_OK) return false;
    sb_u(out, nh);
    for (size_t i = 0; i < nh; i++) jour_site_out(out, &h[i]);
    bool ok = ecrire_out(out, h, nh);
    gv_jours_free(h, nh);
    size_t ns;
    const char *s = (const char *)tr_x(in, &ns);
    int64_t j;
    bool hj = gv_lire_jour(s, ns, &j) == GC_OK;
    sb_ou(out, hj, (uint64_t)j);
    int64_t d = tr_i(in);
    ge_string a;
    if (gv_aaaa_jjj(d, &a) != GC_OK) return false;
    sb_x(out, a.s ? a.s : "", a.len);
    ge_string_free(&a);
    sb_i(out, gv_jour_de(ge_epoch_new(tr_i(in), 0.0)));
    return ok && !in->err;
}

static void fermeture_out(sb_t *o, bool has, gv_fermeture *f)
{
    if (!has) {
        sb_none(o);
        return;
    }
    jour_site_out(o, &f->jour);
    if (f->has_reste)
        for (int z = 0; z < 3; z++) sb_fc(o, f->reste_m[z]);
    else
        sb_none(o);
    if (f->has_changement)
        sb_x(o, f->changement.s ? f->changement.s : "", f->changement.len);
    else
        sb_none(o);
    etat_site_out(o, &f->etat);
    gv_fermeture_free(f);
}

static bool h_site(tr_t *in, sb_t *out)
{
    gv_reglages_site r;
    r.jours = (size_t)tr_u(in);
    r.min_jours = (size_t)tr_u(in);
    r.min_epoques = (size_t)tr_u(in);
    r.case_az_deg = tr_f(in);
    r.case_el_deg = tr_f(in);
    r.min_case = (size_t)tr_u(in);
    r.max_plan_m = tr_f(in);
    r.max_haut_m = tr_f(in);
    r.saut_plan_m = tr_f(in);
    r.saut_haut_m = tr_f(in);
    size_t n;
    const char *csv = (const char *)tr_x(in, &n);
    if (in->err) return false;
    gv_jour_site *h;
    size_t nh;
    if (gv_lire_historique(csv, n, &h, &nh) != GC_OK) return false;
    gv_biais_site *b;
    int rc = gv_biais_site_new(&r, h, nh, &b);
    gv_jours_free(h, nh);
    if (rc != GC_OK) return false;
    gv_etat_site e = gv_biais_site_etat(b);
    etat_site_out(out, &e);
    size_t nep = (size_t)tr_u(in);
    int64_t pas = tr_i(in), t0 = tr_i(in);
    (void)tr_b(in);
    bool ok = !in->err;
    gv_mesure_site *ms = case_alloc(16 * sizeof *ms);
    for (size_t k = 0; ok && k < nep; k++) {
        ge_epoch t = ge_epoch_new(t0 + (int64_t)k * pas, 0.0);
        size_t nm = (size_t)tr_u(in);
        if (in->err || nm > 16) {
            ok = false;
            break;
        }
        for (size_t q = 0; q < nm; q++) {
            ms[q].systeme = (uint32_t)tr_u(in);
            ms[q].az_deg = tr_f(in);
            ms[q].el_deg = tr_f(in);
            ms[q].e_m = tr_f(in);
            sb_fc(out, gv_biais_site_corriger(b, &ms[q]));
            gv_case c = gv_biais_site_case(b, ms[q].az_deg, ms[q].el_deg);
            sb_i(out, c.az);
            sb_i(out, c.el);
        }
        double brut[3] = {tr_f(in), tr_f(in), tr_f(in)}, reste[3] = {tr_f(in), tr_f(in), tr_f(in)};
        bool has;
        gv_fermeture f;
        if (gv_biais_site_noter(b, t, ms, nm, brut, reste, &has, &f) != GC_OK) {
            ok = false;
            break;
        }
        fermeture_out(out, has, &f);
    }
    for (int z = 0; ok && z < 2; z++) {
        bool has;
        gv_fermeture f;
        ok = gv_biais_site_fermer(b, &has, &f) == GC_OK;
        if (ok) fermeture_out(out, has, &f);
    }
    if (ok) {
        e = gv_biais_site_etat(b);
        etat_site_out(out, &e);
        size_t nn;
        const gv_jour_site *hh = gv_biais_site_historique(b, &nn);
        ok = ecrire_out(out, hh, nn);
    }
    gv_biais_site_free(b);
    return ok && !in->err;
}

static bool h_scene(tr_t *in, sb_t *out) { return scene_run(in, out, 0); }
static bool h_temoin(tr_t *in, sb_t *out) { return scene_run(in, out, 1); }
static bool h_tuiles(tr_t *in, sb_t *out) { return scene_run(in, out, 2); }

/* ---- Garde et témoin ------------------------------------------------------------------------ */
static bool tr_reglages_temoin(tr_t *in, gv_reglages_temoin *r)
{
    r->seuil_plan_m = tr_f(in);
    r->seuil_haut_m = tr_f(in);
    r->fenetre = (size_t)tr_u(in);
    r->depassements = (size_t)tr_u(in);
    r->biais_n = (size_t)tr_u(in);
    r->biais_plan_m = tr_f(in);
    r->biais_haut_m = tr_f(in);
    r->retour_s = tr_f(in);
    r->justes_retour = (size_t)tr_u(in);
    r->relance_s = tr_f(in);
    r->biais_sans_filtre_n = (size_t)tr_u(in);
    return !in->err;
}

static void evenement_temoin_out(sb_t *o, bool has, gv_evenement_temoin *e)
{
    if (!has) {
        sb_none(o);
        return;
    }
    sb_u(o, e->kind);
    sb_i(o, e->t.sec);
    sb_f(o, e->t.frac);
    sb_u(o, e->zone);
    if (e->kind == GV_RETRAIT) sb_x(o, e->raison.s ? e->raison.s : "", e->raison.len);
    gv_evenement_temoin_free(e);
}

static bool h_garde(tr_t *in, sb_t *out)
{
    gv_reglages_temoin r;
    if (!tr_reglages_temoin(in, &r)) return false;
    gv_garde *g;
    if (gv_garde_new(&r, &g) != GC_OK) return false;
    size_t n = (size_t)tr_u(in);
    bool ok = !in->err;
    for (size_t k = 0; ok && k < n; k++) {
        int64_t t = tr_i(in);
        size_t zone = (size_t)tr_u(in);
        uint64_t mode = tr_u(in);
        gv_constat c = {ge_epoch_new(t, 0.0), tr_b(in), 0, 0, 0};
        c.est_m = tr_f(in);
        c.nord_m = tr_f(in);
        c.haut_m = tr_f(in);
        double m[3];
        bool hm = !tr_none(in);
        if (hm)
            for (int z = 0; z < 3; z++) m[z] = tr_f(in);
        if (in->err) {
            ok = false;
            break;
        }
        sb_fc(out, gv_constat_plan_m(&c));
        sb_b(out, gv_constat_fausse(&c, &r));
        bool has;
        gv_evenement_temoin ev;
        int rc = mode == 0 ? gv_garde_noter(g, zone, &c, &has, &ev)
                           : gv_garde_noter_sans_filtre(g, zone, &c, hm ? m : nullptr, &has, &ev);
        if (rc != GC_OK) {
            ok = false;
            break;
        }
        evenement_temoin_out(out, has, &ev);
        sb_b(out, gv_garde_retiree(g, zone));
        sb_b(out, gv_garde_prendre_relance(g, zone));
        sb_b(out, gv_garde_prendre_relance(g, zone));
    }
    if (ok) sb_b(out, gv_garde_retiree(g, 7));
    gv_garde_free(g);
    return ok && !in->err;
}

static void info_set(gc_receiver_info *i, const char *ant, const char *rcv)
{
    memset(i, 0, sizeof *i);
    i->station_id = 7;
    gc_rtcm_str_set(&i->antenna, ant, strlen(ant));
    gc_rtcm_str_set(&i->receiver, rcv, strlen(rcv));
    gc_rtcm_str_set(&i->firmware, "1.0", 3);
    gc_rtcm_str_set(&i->receiver_serial, "X", 1);
}

static const char ANTEX_ESSAI[] =
    "     1.4            M                                       ANTEX VERSION / SYST\n"
    "                                                            END OF HEADER\n"
    "                                                            START OF ANTENNA\n"
    "TRM59800.00     NONE                                        TYPE / SERIAL NO\n"
    "     0.0                                                    DAZI\n"
    "     0.0  90.0   5.0                                        ZEN1 / ZEN2 / DZEN\n"
    "   G01                                                      START OF FREQUENCY\n"
    "      1.20     -0.80     66.40                              NORTH / EAST / UP\n"
    "   NOAZI    0.00   -0.20   -0.70   -1.30   -1.90   -2.40   -2.70   -2.80   -2.60   -2.20   -1.50   -0.70    0.20    "
    "1.10    1.90    2.50    2.80    2.70    2.20\n"
    "   G01                                                      END OF FREQUENCY\n"
    "   G02                                                      START OF FREQUENCY\n"
    "      0.40      1.10     57.70                              NORTH / EAST / UP\n"
    "   NOAZI    0.00   -0.10   -0.30   -0.60   -0.90   -1.20   -1.40   -1.50   -1.40   -1.10   -0.60    0.00    0.70    "
    "1.40    2.00    2.40    2.50    2.30    1.80\n"
    "   G02                                                      END OF FREQUENCY\n"
    "                                                            END OF ANTENNA\n";

static bool temoin_loop(tr_t *in, sb_t *out, ge_network_run *run, ge_net_core *core, ge_net_epoch *eps, size_t n,
                        const double coords[6])
{
    gv_reglages_temoin r;
    if (!tr_reglages_temoin(in, &r)) return false;
    bool arp = tr_b(in);
    uint64_t mat = tr_u(in), ajout = tr_u(in);
    bool sans_filtre = tr_b(in), deplace = tr_b(in);
    if (in->err) return false;
    ge_antex atx;
    if (ge_parse_antex(ANTEX_ESSAI, sizeof ANTEX_ESSAI - 1, &atx) != GC_OK) return false;
    double mk[3][3];
    for (int k = 0; k < 3; k++) memcpy(mk[k], core->stations[k].marker, sizeof mk[k]);
    gv_plan plan;
    if (gv_plan_du_reseau((const double (*)[3])mk, 3, &plan) != GC_OK) {
        ge_antex_free(&atx);
        return false;
    }
    double pres[3], pe, pn;
    ge_geodetic_to_ecef(run->receivers[4].receiver.marker, pres);
    gv_plan_projeter(&plan, pres, &pe, &pn);
    gv_temoin *tem;
    gv_garde *garde;
    if (gv_temoin_new("PRES", 4, &tem) != GC_OK) {
        ge_antex_free(&atx);
        return false;
    }
    if (gv_garde_new(&r, &garde) != GC_OK) {
        gv_temoin_free(tem);
        ge_antex_free(&atx);
        return false;
    }
    if (arp) gv_temoin_set_arp(tem, pres);
    gc_receiver_info info;
    if (mat == 1) {
        info_set(&info, "TRM59800.00     NONE", "SEPT POLARX5");
        gv_temoin_set_materiel(tem, &info);
    } else if (mat == 2) {
        info_set(&info, "TRM59800.00     SCIS", "TRIMBLE NETR9");
        gv_temoin_set_materiel(tem, &info);
    }
    ge_msm7_encoder enc;
    ge_msm7_encoder_init(&enc);
    bool ok = true;
    for (size_t kk = 0; ok && kk < n; kk++) {
        ge_epoch t = run->receivers[0].truth[kk].t;
        const ge_epoch_obs *bases[3];
        for (int q = 0; q < 3; q++) bases[q] = obs_a(&run->receivers[q], t);
        gv_demande dem = {.nav = &run->nav,
                          .coords = coords,
                          .n_coords = 3,
                          .est_m = pe,
                          .nord_m = pn,
                          .bases = bases,
                          .n_bases = 3,
                          .station_id = 2102,
                          .methode = GV_LINEAIRE};
        memcpy(dem.position, pres, sizeof pres);
        gv_decision d;
        int rc = gv_servir(core, &eps[kk], &dem, &enc, &d);
        if (rc < 0) {
            ok = false;
            break;
        }
        uint8_t *rtcm = nullptr;
        size_t rl = 0;
        bool hz = false;
        size_t zone = 0;
        if (rc == GC_OK && d.sert) {
            size_t extra = 1100;
            rtcm = malloc(d.synthese.rtcm_len + extra);
            ok = rtcm != nullptr;
            if (ok) {
                memcpy(rtcm, d.synthese.rtcm, d.synthese.rtcm_len);
                rl = d.synthese.rtcm_len;
                hz = d.synthese.has_triangle;
                zone = d.synthese.triangle;
            }
            if (ok && ajout) {
                gc_receiver_info a;
                if (ajout == 1)
                    info_set(&a, "ADVNULLANTENNA      NONE", "RTKC VRS");
                else
                    info_set(&a, "TRM59800.00     NONE", "TRIMBLE NETR9");
                uint8_t pl[1024];
                size_t pn2, w;
                gc_frame_error fe;
                ok = gc_encode_1033(&a, pl, sizeof pl, &pn2) == GC_OK &&
                     gc_try_encode_frame(pl, pn2, rtcm + rl, extra, &w, &fe) == GC_OK;
                if (ok) rl += w;
            }
        }
        if (rc == GC_OK) gv_decision_free(&d);
        const ge_epoch_obs *src = obs_a(&run->receivers[4], t);
        ge_epoch_obs obs = {0};
        bool hobs = false;
        if (ok && src) {
            obs = (ge_epoch_obs){.t = src->t, .station_id = src->station_id};
            for (size_t i = 0; ok && i < src->n_sats; i++) ok = ge_epoch_obs_push(&obs, &src->sats[i]) == GC_OK;
            hobs = true;
            if (deplace && kk >= n / 2) {
                const double dd[3] = {0.02, -0.01, 0.07};
                gv_deplacer_antenne_enu(&obs, pres, dd, &run->nav);
            }
        }
        uint64_t ordre = tr_u(in);
        if (ok && ordre != 3) {
            if (ordre == 0) ok = gv_temoin_virtuelle(tem, t, rtcm, rl, hz, zone) == GC_OK;
            if (ok && hobs) ok = gv_temoin_mesure(tem, &obs) == GC_OK;
            if (ok && ordre != 0) ok = gv_temoin_virtuelle(tem, t, rtcm, rl, hz, zone) == GC_OK;
        }
        if (hobs) ge_epoch_obs_free(&obs);
        free(rtcm);
        if (!ok) break;
        sb_b(out, gv_temoin_mesure_a(tem, t) != nullptr);
        sb_u(out, gv_temoin_mesures_en_attente(tem));
        sb_b(out, gv_temoin_filtre_en_place(tem));
        gv_constat *cs;
        size_t *zs, nc;
        if (gv_temoin_calculer(tem, &run->nav, &atx, &cs, &zs, &nc) != GC_OK) {
            ok = false;
            break;
        }
        sb_u(out, nc);
        for (size_t i = 0; ok && i < nc; i++) {
            sb_ou(out, zs[i] != SIZE_MAX, zs[i]);
            sb_i(out, cs[i].t.sec);
            sb_f(out, cs[i].t.frac);
            sb_b(out, cs[i].fixe);
            sb_fc(out, cs[i].est_m);
            sb_fc(out, cs[i].nord_m);
            sb_fc(out, cs[i].haut_m);
            size_t zz = zs[i] != SIZE_MAX ? zs[i] : 99;
            bool has;
            gv_evenement_temoin ev;
            double m[3] = {cs[i].est_m, cs[i].nord_m, cs[i].haut_m};
            int r2 = sans_filtre ? gv_garde_noter_sans_filtre(garde, zz, &cs[i], m, &has, &ev)
                                 : gv_garde_noter(garde, zz, &cs[i], &has, &ev);
            if (r2 != GC_OK) {
                ok = false;
                break;
            }
            evenement_temoin_out(out, has, &ev);
            if (gv_garde_prendre_relance(garde, zz)) {
                gv_temoin_relancer(tem);
                sb_u(out, 1);
            }
        }
        free(cs);
        free(zs);
        if (ok) {
            sb_b(out, gv_garde_retiree(garde, 0));
            sb_b(out, gv_temoin_filtre_en_place(tem));
        }
    }
    ge_msm7_encoder_free(&enc);
    gv_garde_free(garde);
    gv_temoin_free(tem);
    ge_antex_free(&atx);
    return ok;
}

/* Lot 3b : service par tuiles. */
static uint64_t hash64(const uint8_t *b, size_t n)
{
    uint64_t h = UINT64_C(0xcbf29ce484222325);
    for (size_t i = 0; i < n; i++) {
        h ^= b[i];
        h *= UINT64_C(0x00000100000001b3);
    }
    return h;
}

static bool pentes_out(sb_t *o, const gv_pentes *p)
{
    sb_fc(o, p->iono);
    sb_fc(o, p->nondisp);
    sb_u(o, p->n);
    sb_u(o, p->n_par);
    for (size_t i = 0; i < p->n_par; i++) {
        sb_u(o, p->par_satellite[i].sat.sys);
        sb_u(o, p->par_satellite[i].sat.prn);
        sb_fc(o, p->par_satellite[i].pente);
    }
    double *t;
    if (gv_pentes_triees(p, &t) != GC_OK) return false;
    for (size_t i = 0; i < p->n_par; i++) sb_fc(o, t[i]);
    free(t);
    return true;
}

static bool h_trames_station(tr_t *in, sb_t *out)
{
    uint16_t id = (uint16_t)tr_u(in);
    double pos[3] = {tr_f(in), tr_f(in), tr_f(in)};
    size_t na;
    const uint8_t *ant = tr_x(in, &na);
    if (in->err) return false;
    uint8_t buf[GV_TRAMES_STATION_MAX], b2[GV_1008_MAX];
    size_t n, n2;
    if (gv_trames_station(id, pos, buf, sizeof buf, &n) != GC_OK) return false;
    if (gv_encode_1008(id, (const char *)ant, na, b2, sizeof b2, &n2) != GC_OK) return false;
    sb_x(out, buf, n);
    sb_x(out, b2, n2);
    /* Tampons trop petits : refus et taille exacte. */
    size_t m;
    if (gv_trames_station(id, pos, buf, n - 1, &m) != GC_ERR_BUF || m != n) return false;
    if (gv_encode_1008(id, (const char *)ant, na, b2, n2 - 1, &m) != GC_ERR_BUF || m != n2) return false;
    return true;
}

static bool tuiles_loop(tr_t *in, sb_t *out, ge_network_run *run, ge_net_core *core, ge_net_epoch *eps, size_t n,
                        const double coords[6])
{
    double rayon_km = tr_f(in);
    gv_reglages_tuiles rg;
    gv_reglages_tuiles_default(&rg);
    rg.marge_m = tr_f(in);
    rg.periode_station_s = tr_f(in);
    rg.methode = tr_b(in) ? GV_MOINDRES_CARRES : GV_LINEAIRE;
    if (!tr_none(in)) rg.hauteur = (gv_hauteur){true, tr_f(in)};
    rg.has_ecart_max = !tr_none(in);
    if (rg.has_ecart_max) rg.ecart_max_m = tr_f(in);
    rg.retour_s = tr_f(in);
    rg.suivi_perso_m = tr_f(in);
    bool has_bs = !tr_none(in);
    size_t bases_saut = has_bs ? (size_t)tr_u(in) : 0;
    bool has_tk = !tr_none(in);
    size_t temoin_k = has_tk ? (size_t)tr_u(in) : 0;
    size_t ne = (size_t)tr_u(in);
    if (in->err || ne > 100) return false;
    double m[3][3];
    for (int k = 0; k < 3; k++) memcpy(m[k], core->stations[k].marker, sizeof m[k]);
    double bc[3];
    for (int z = 0; z < 3; z++) bc[z] = (m[0][z] + m[1][z] + m[2][z]) / 3.0;
    ge_geodetic geo_c = ge_geodetic_from_ecef(bc);
    gv_pavage pav;
    if (gv_pavage_nouveau(geo_c, rayon_km * 1e3, &pav) != GC_OK) return false;
    gv_service_tuiles *svc;
    if (gv_service_tuiles_nouveau(&pav, &rg, core, &svc) != GC_OK) return false;
    bool ok = true;
    for (size_t i = 0; i < ne && ok; i++) {
        gv_tuile t = {(int32_t)tr_i(in), (int32_t)tr_i(in)};
        ok = gv_service_tuiles_epingler(svc, t) == GC_OK;
    }
    ge_reglages_bases rb;
    ge_reglages_bases_default(&rb);
    rb.liaisons_min = 2;
    ge_surveillance_bases *surv = nullptr;
    gv_reglages_temoin rt;
    gv_reglages_temoin_default(&rt);
    gv_garde *garde = nullptr;
    ok = ok && ge_surveillance_bases_new(&surv, 3, &rb) == GC_OK && gv_garde_new(&rt, &garde) == GC_OK;
    uint64_t ids[64];
    size_t n_ids = 0;
    (void)coords;
    /* Lot B : état du moteur (contrat 22) du service par tuiles. */
    gv_suivi *suivi_etat = nullptr;
    gv_sessions sessions_etat = {0};
    ge_name noms_etat[3];
    for (int k = 0; k < 3; k++) noms_etat[k] = (ge_name){core->stations[k].name, core->stations[k].name_len};
    ok = ok && gv_suivi_nouveau(&suivi_etat) == GC_OK;
    for (size_t kk = 0; ok && kk < n; kk++) {
        ge_epoch t = run->receivers[0].truth[kk].t;
        const ge_epoch_obs *bases[3];
        for (int r = 0; r < 3; r++) bases[r] = obs_a(&run->receivers[r], t);
        size_t nev = (size_t)tr_u(in);
        if (in->err || nev > 64) {
            ok = false;
            break;
        }
        for (size_t e = 0; e < nev && ok; e++) {
            uint64_t id = tr_u(in);
            bool seen = false;
            for (size_t q = 0; q < n_ids; q++) seen |= ids[q] == id;
            if (!seen && n_ids < 64) ids[n_ids++] = id;
            if (tr_none(in)) {
                gv_service_tuiles_retirer(svc, id);
                sb_tok(out, "r");
                continue;
            }
            double p[3] = {tr_f(in), tr_f(in), tr_f(in)};
            bool ch;
            gv_tuile a, b;
            ok = gv_service_tuiles_position(svc, id, p, &ch, &a, &b) == GC_OK;
            if (ch) {
                sb_i(out, a.q);
                sb_i(out, a.r);
                sb_i(out, b.q);
                sb_i(out, b.r);
            } else {
                sb_none(out);
            }
        }
        size_t ev_b = 0;
        if (ok && has_bs) {
            double h = kk == bases_saut ? 0.25 : 0.0;
            ge_variation v[2] = {{0, 0, 1, true, {0.0, 0.0, h}}, {1, 0, 2, true, {0.0, 0.0, h}}};
            ge_evenement_base *evs = nullptr;
            ok = ge_surveillance_bases_avancer(surv, t, v, 2, (const double (*)[3])m, 3, &evs, &ev_b) == GC_OK;
            for (size_t q = 0; ok && q < ev_b; q++)
                ok = gv_suivi_noter_base(suivi_etat, &evs[q], noms_etat, 3, kk % 2 == 0) == GC_OK;
            free(evs);
        }
        if (ok && has_tk && kk >= temoin_k) {
            gv_constat c = {t, true, 0.5, 0.0, 0.0};
            bool has;
            gv_evenement_temoin ev;
            ok = gv_garde_noter(garde, 0, &c, &has, &ev) == GC_OK;
            if (ok && has) gv_evenement_temoin_free(&ev);
        }
        if (!ok) break;
        sb_u(out, ev_b);
        sb_b(out, ge_surveillance_bases_ecartee(surv, 0));
        sb_b(out, gv_garde_retiree(garde, 0));
        gv_gardes gd = {surv, garde};
        gv_reseau_tuiles res = {core, &eps[kk], &run->nav, bases, 3, t};
        gv_envoi *env;
        size_t nenv;
        if (gv_service_tuiles_epoque(svc, &res, &gd, &env, &nenv) != GC_OK) {
            ok = false;
            break;
        }
        {
            gv_etat_reseau et;
            if (gv_etat_de_tuiles(suivi_etat, &sessions_etat, svc, &res, env, nenv, surv, &et) != GC_OK ||
                !h_etat_out_sessions(out, &et)) {
                gv_envois_free(env, nenv);
                ok = false;
                break;
            }
            gv_etat_free(&et);
        }
        sb_u(out, nenv);
        for (size_t e = 0; e < nenv; e++) {
            const gv_envoi *x = &env[e];
            sb_u(out, x->id);
            if (x->kind == GV_ENVOI_TUILE) {
                sb_u(out, 0);
                sb_i(out, x->tuile.q);
                sb_i(out, x->tuile.r);
                sb_u(out, x->station_id);
                sb_ou(out, x->has_entete, x->has_entete ? hash64(x->entete.p, x->entete.n) : 0);
                sb_u(out, x->octets.n);
                sb_u(out, hash64(x->octets.p, x->octets.n));
            } else if (x->kind == GV_ENVOI_PERSONNELLE) {
                sb_u(out, 1);
                sb_ou(out, x->has_entete, x->has_entete ? hash64(x->entete.p, x->entete.n) : 0);
                sb_u(out, x->octets.n);
                sb_u(out, hash64(x->octets.p, x->octets.n));
                sb_fc(out, x->ecart_m);
            } else {
                sb_u(out, 2);
                sb_ou(out, x->has_base, x->base);
                sb_tok(out, gv_refus_regle(x->refus));
            }
        }
        gv_envois_free(env, nenv);
        sb_u(out, gv_service_tuiles_syntheses(svc));
        sb_u(out, gv_service_tuiles_personnelles(svc));
        for (size_t k = 0; k < gv_service_tuiles_n_flux(svc); k++) {
            const gv_flux *f = gv_service_tuiles_flux_rang(svc, k);
            gv_tuile tu = gv_flux_tuile(f);
            sb_i(out, tu.q);
            sb_i(out, tu.r);
            sb_u(out, gv_flux_station_id(f));
            sb_u(out, gv_flux_abonnes(f));
            double c[3];
            gv_flux_centre(f, c);
            for (int z = 0; z < 3; z++) sb_fc(out, c[z]);
            gv_refus rf;
            sb_tok(out, gv_flux_refus(f, &rf) ? gv_refus_regle(rf) : "-");
            sb_u(out, gv_flux_servies(f));
            sb_b(out, gv_flux_derniere(f) != nullptr);
            gv_octets en = gv_flux_entete(f);
            sb_u(out, en.n);
            sb_u(out, hash64(en.p, en.n));
            gv_octets oc;
            if (gv_flux_octets(f, &oc)) sb_x(out, oc.p, oc.n);
            else sb_none(out);
            for (int r = 0; r < GV_N_REFUS; r++)
                if (gv_flux_refusees(f, (gv_refus)r)) {
                    sb_tok(out, gv_refus_regle((gv_refus)r));
                    sb_u(out, gv_flux_refusees(f, (gv_refus)r));
                }
            sb_tok(out, ";");
        }
        for (size_t q = 0; q < n_ids; q++) {
            gv_abonne_vue a;
            if (gv_service_tuiles_abonne(svc, ids[q], &a)) {
                sb_ou(out, a.has_triangle, a.triangle);
                sb_b(out, a.has_personnelle);
                if (a.has_personnelle) {
                    sb_fc(out, a.position_personnelle[0]);
                    sb_b(out, a.derniere_personnelle != nullptr);
                }
            } else {
                sb_none(out);
            }
        }
        double qp[3] = {tr_f(in), tr_f(in), tr_f(in)};
        gv_pentes pe;
        int rc = gv_service_tuiles_pentes_au(svc, &res, qp, &pe);
        if (rc == GC_OK) {
            ok = pentes_out(out, &pe);
            gv_pentes_free(&pe);
        } else if (rc == GC_NONE) {
            sb_none(out);
        } else {
            ok = false;
        }
        double cc[6];
        memcpy(cc, coords, sizeof cc);
        if (ok && gv_pentes_calc(core, &eps[kk], cc, 3, kk % 2, &pe) == GC_OK) {
            ok = pentes_out(out, &pe);
            gv_pentes_free(&pe);
        } else {
            ok = false;
        }
    }
    gv_service_tuiles_free(svc);
    ge_surveillance_bases_free(surv);
    gv_garde_free(garde);
    gv_suivi_free(suivi_etat);
    gv_sessions_free(&sessions_etat);
    return ok && !in->err;
}

/* Lot 3b : service au contrat du caster. */
static void lecture_out(sb_t *o, const gv_lecture *l)
{
    if (l->kind == GV_LECTURE_POINT) {
        sb_u(o, 1);
        sb_f(o, l->pos.lat_deg);
        sb_f(o, l->pos.lon_deg);
        sb_f(o, l->pos.alt_m);
        sb_b(o, l->pos.ntrip1);
        sb_b(o, l->pos.depuis_gga);
    } else {
        sb_u(o, l->kind == GV_LECTURE_TABLE ? 0 : 2);
        sb_b(o, l->ntrip1);
    }
}

static bool h_lire(tr_t *in, sb_t *out)
{
    size_t n;
    const uint8_t *r = tr_x(in, &n);
    if (in->err) return false;
    gv_lecture l = gv_lire_requete((const char *)r, n);
    lecture_out(out, &l);
    return true;
}

static gv_exemple EXEMPLE;
static int EXEMPLE_RC = -100;

static void exemple_liberer(void) { gv_exemple_free(&EXEMPLE); }

static bool h_service(tr_t *in, sb_t *out)
{
    if (EXEMPLE_RC == -100) {
        EXEMPLE_RC = gv_reseau_triangle(&EXEMPLE);
        if (EXEMPLE_RC == GC_OK) atexit(exemple_liberer);
    }
    if (EXEMPLE_RC != GC_OK) return false;
    bool vide = tr_b(in);
    size_t np = (size_t)tr_u(in);
    if (in->err || np > 10) return false;
    ge_msm7_encoder enc;
    ge_msm7_encoder_init(&enc);
    bool ok = true;
    for (size_t k = 0; k < np && ok; k++) {
        gv_position p = {tr_f(in), tr_f(in), tr_f(in), tr_b(in), tr_b(in)};
        gv_reponse rep;
        ok = !in->err && gv_repondre(vide ? nullptr : &EXEMPLE.memoire, &p, &enc, &rep) == GC_OK;
        if (!ok) break;
        double tl, tn;
        gv_tuile_deg(p.lat_deg, p.lon_deg, &tl, &tn);
        sb_f(out, tl);
        sb_f(out, tn);
        sb_u(out, gv_identifiant_tuile(p.lat_deg, p.lon_deg));
        sb_u(out, rep.statut);
        sb_tok(out, rep.regle);
        sb_x(out, rep.raison.s, rep.raison.len);
        sb_u(out, rep.station_id);
        ge_string oc;
        ok = gv_reponse_octets(&rep, &oc) == GC_OK;
        if (ok) sb_x(out, oc.s, oc.len);
        ge_string_free(&oc);
        gv_reponse_free(&rep);
    }
    ge_msm7_encoder_free(&enc);
    return ok;
}

/* Lot 3b : humide. */
static bool h_ecart_zenithal(tr_t *in, sb_t *out)
{
    size_t n = (size_t)tr_u(in);
    if (in->err || n > 10000) return false;
    gv_mesure_zenith *m = case_alloc((n + 1) * sizeof *m);
    for (size_t i = 0; i < n; i++) {
        m[i].sys = (uint8_t)tr_u(in);
        m[i].r = tr_f(in);
        m[i].m = tr_f(in);
    }
    double dz, p;
    int rc = gv_ecart_zenithal(m, n, &dz, &p);
    if (rc == GC_OK) {
        sb_fc(out, dz);
        sb_fc(out, p);
    } else if (rc == GC_NONE) {
        sb_none(out);
    } else {
        return false;
    }
    return !in->err;
}

/* Lot 3b, commande `preuve` : `{:?}` d'un f64 et d'un événement de la surveillance des bases. */
static bool ds_out(sb_t *out, ge_ds *d)
{
    bool ok = !d->oom;
    if (ok) sb_x(out, d->s ? d->s : "", d->len);
    ge_ds_free(d);
    return ok;
}

static bool h_dbg_f64(tr_t *in, sb_t *out)
{
    double v = tr_f(in);
    ge_ds d = {0};
    gv_ds_dbg(&d, v);
    return ds_out(out, &d) && !in->err;
}

static bool h_dbg_evenement(tr_t *in, sb_t *out)
{
    ge_evenement_base e = {0};
    uint64_t k = tr_u(in);
    if (k > GE_EV_SUIVI_PERDU) return false;
    e.kind = (ge_evenement_kind)k;
    e.t.sec = tr_i(in);
    e.t.frac = tr_f(in);
    e.base = (size_t)tr_u(in);
    for (int i = 0; i < 3; i++) e.saut_m[i] = tr_f(in);
    for (int i = 0; i < 3; i++) e.repere[i] = tr_f(in);
    ge_ds d = {0};
    gv_ds_evenement(&d, &e);
    return ds_out(out, &d) && !in->err;
}

static bool h_ajuster(tr_t *in, sb_t *out)
{
    size_t n = (size_t)tr_u(in), jauge = (size_t)tr_u(in), nl = (size_t)tr_u(in);
    if (in->err || n > 1000 || nl > 10000) return false;
    gv_ecart_liaison *l = case_alloc((nl + 1) * sizeof *l);
    for (size_t i = 0; i < nl; i++) {
        l[i].a = (size_t)tr_u(in);
        l[i].b = (size_t)tr_u(in);
        l[i].dz_m = tr_f(in);
        l[i].poids = tr_f(in);
    }
    bool *has = case_alloc((n + 1) * sizeof *has);
    double *z = case_alloc((n + 1) * sizeof *z);
    if (gv_ajuster(n, l, nl, jauge, has, z) != GC_OK) return false;
    for (size_t i = 0; i < n; i++) {
        if (has[i]) sb_fc(out, z[i]);
        else sb_none(out);
    }
    return !in->err;
}

const handler_t VRS_HANDLERS[] = {
    {"gv_ecart_zenithal", h_ecart_zenithal}, {"gv_ajuster", h_ajuster},
    {"gv_dbg_f64", h_dbg_f64}, {"gv_dbg_evenement", h_dbg_evenement},
    {"gv_trames_station", h_trames_station}, {"gv_tuiles", h_tuiles},
    {"gv_lire", h_lire}, {"gv_service", h_service},
    {"gv_garde", h_garde}, {"gv_temoin", h_temoin},
    {"gv_site_csv", h_site_csv}, {"gv_site", h_site},
    {"gv_tuile", h_tuile}, {"gv_pavage", h_pavage},
    {"gv_poids", h_poids}, {"gv_surface", h_surface}, {"gv_plan", h_plan}, {"gv_scene", h_scene}, {nullptr, nullptr}};
