/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Essais de la voie réseau : la 1005 servie est bien à la position demandée, et la 1033 annoncée
 * correspond à la neutralisation d'antenne appliquée aux observations (écart voulu avec le Rust,
 * décision du 16/12/2026 : ADVNULLANTENNA, comme la voie tuile et le VBS+).
 *
 * Scène : trois bases simulées (gv-jeux n'est pas nécessaire), dont les observations portent la
 * correction d'une antenne d'essai décalée (comme `antenne_bases` du banc de parité). */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gc_test/harness.h"
#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_station.h"
#include "gnss_engine/ge_models.h"
#include "gnss_engine/ge_netrtk.h"
#include "gnss_engine/ge_simnet.h"
#include "gnss_vrs/gv_geometrie.h"
#include "gnss_vrs/gv_synthese.h"
#include "gnss_vrs/gv_tuiles.h"
#include "../src/gv_rep_reseau.h"

#define N_EPOQUES 40
#define PAS_S 30.0

typedef struct {
    ge_network_run run;
    ge_net_receiver rs[5];
    ge_antenna_model ant;
    bool a_run, a_ant, a_core;
    ge_net_core core;
    ge_net_epoch *eps;
    size_t n;
    double coords[6], est, nord, rover[3];
} scene_t;

static const ge_epoch_obs *obs_a(const ge_receiver_run *r, ge_epoch t)
{
    for (size_t k = 0; k < r->n; k++)
        if (fabs(ge_epoch_diff(r->obs[k].t, t)) < 1e-3) return &r->obs[k];
    return nullptr;
}

/* Comme `porter_antenne` de essais_obs.rs : les mesures de la base portent la correction d'antenne. */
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

static void scene_free(scene_t *s)
{
    if (s->a_core) ge_net_core_free(&s->core);
    for (size_t k = 0; k < s->n; k++) ge_net_epoch_free(&s->eps[k]);
    free(s->eps);
    if (s->a_ant) ge_antenna_model_free(&s->ant);
    if (s->a_run) ge_network_run_free(&s->run);
    for (int k = 0; k < 5; k++) ge_net_receiver_free(&s->rs[k]);
}

/* contaminer : les observations des bases portent l'antenne d'essai ; modele : le cœur la connaît
 * (donc la retire des mesures à l'ancre, et `composer` la retire de la station virtuelle). */
static bool scene_faire(scene_t *s, bool contaminer, bool modele)
{
    memset(s, 0, sizeof *s);
    ge_geodetic centre = {43.6 * 0.017453292519943295, 1.4 * 0.017453292519943295, 150.0};
    ge_sim_config world;
    ge_sim_config_default(&world);
    world.duration_s = PAS_S * N_EPOQUES;
    world.interval_s = PAS_S;
    world.seed = 7;
    world.noise_code = 0.0;
    world.noise_phase = 0.0;
    world.tides = false;
    world.windup = false;
    world.clk_rcv_s = 0.0;
    world.clk_rcv_drift = 0.0;
    ge_simnet_config cfg;
    ge_simnet_config_new(&cfg, centre, &world);
    cfg.atmosphere.iono.rays = GE_IONO_RAYS_PARALLEL;
    cfg.atmosphere.iono.has_bump = false;
    cfg.atmosphere.iono.has_wave = false;
    ge_atmosphere atmo = cfg.atmosphere;
    double *tri;
    size_t nt;
    if (ge_simnet_triangle(30.0 * sqrt(3.0), &tri, &nt) != GC_OK || nt != 3) return false;
    const char *noms[3] = {"B001", "B002", "B003"};
    bool ok = true;
    for (int k = 0; k < 3 && ok; k++)
        ok = ge_net_receiver_base(noms[k], 4, ge_atmosphere_geodetic_at(&atmo, tri[2 * k], tri[2 * k + 1], 150.0),
                                  &s->rs[k]) == GC_OK;
    free(tri);
    ge_motion stat = {.kind = GE_MOTION_STATIC};
    ok = ok && ge_net_receiver_rover("ROV1", 4, ge_atmosphere_geodetic_at(&atmo, 3.0, -2.0, 150.0), stat, &s->rs[3]) == GC_OK;
    ok = ok && ge_net_receiver_base("PRES", 4, ge_atmosphere_geodetic_at(&atmo, 4.0, -2.0, 150.0), &s->rs[4]) == GC_OK;
    for (int k = 0; ok && k < 5; k++) {
        s->rs[k].has_clock_s = true;
        s->rs[k].clock_s = 0.0;
    }
    cfg.receivers = s->rs;
    cfg.n_receivers = 5;
    if (ok) {
        ok = ge_simnet_simulate(&cfg, &s->run) == GC_OK && s->run.n_receivers == 5;
        s->a_run = true;
    }
    if (ok) {
        ok = ge_antenna_model_init(&s->ant) == GC_OK;
        s->a_ant = ok;
    }
    if (ok) {
        const char *nm = "ESSAI DECALEE";
        s->ant.name.s = malloc(strlen(nm) + 1);
        ok = s->ant.name.s != nullptr;
        if (ok) {
            memcpy(s->ant.name.s, nm, strlen(nm) + 1);
            s->ant.name.len = strlen(nm);
        }
        s->ant.zen[0] = 0.0;
        s->ant.zen[1] = 90.0;
        s->ant.zen[2] = 5.0;
        const double p1[3] = {0.0, 0.0, 0.10}, p2[3] = {0.0, 0.0, 0.12};
        ok = ok && ge_antenna_set_pco(&s->ant, (ge_ant_key){'G', 1}, p1) == GC_OK &&
             ge_antenna_set_pco(&s->ant, (ge_ant_key){'G', 2}, p2) == GC_OK &&
             ge_antenna_set_pco(&s->ant, (ge_ant_key){'G', 5}, p2) == GC_OK;
    }
    for (int k = 0; ok && contaminer && k < 3; k++) {
        double m[3];
        ge_geodetic_to_ecef(s->rs[k].marker, m);
        porter_antenne(s->run.receivers[k].obs, s->run.receivers[k].n, m, &s->run.nav, &s->ant);
    }
    ge_net_station st[3];
    for (int k = 0; ok && k < 3; k++) {
        double m[3];
        ge_geodetic_to_ecef(s->rs[k].marker, m);
        ge_net_station_new(&st[k], noms[k], 4, m);
        st[k].antenna = modele ? &s->ant : nullptr;
    }
    ge_net_config ncfg;
    ge_net_config_default(&ncfg);
    if (ok) {
        ok = ge_net_core_new(&s->core, &ncfg, st, 3) == GC_OK;
        s->a_core = ok;
    }
    if (ok) {
        size_t n = SIZE_MAX;
        for (size_t r = 0; r < 5; r++)
            if (s->run.receivers[r].n < n) n = s->run.receivers[r].n;
        s->eps = calloc(n ? n : 1, sizeof *s->eps);
        ok = s->eps != nullptr;
        for (size_t k = 0; ok && k < n; k++) {
            ge_epoch t = s->run.receivers[0].truth[k].t;
            const ge_epoch_obs *obs[3];
            for (int r = 0; r < 3; r++) obs[r] = obs_a(&s->run.receivers[r], t);
            ok = ge_net_core_process(&s->core, t, obs, 3, &s->run.nav, &s->eps[k]) == GC_OK;
            if (ok) s->n++;
        }
    }
    if (ok) {
        double mk[3][3];
        for (int k = 0; k < 3; k++) memcpy(mk[k], s->core.stations[k].marker, sizeof mk[k]);
        gv_plan plan;
        ok = gv_plan_du_reseau((const double (*)[3])mk, 3, &plan) == GC_OK;
        gv_coordonnees(&plan, (const double (*)[3])mk, 3, s->coords);
        ge_geodetic_to_ecef(s->run.receivers[3].receiver.marker, s->rover);
        gv_plan_projeter(&plan, s->rover, &s->est, &s->nord);
    }
    return ok;
}

/* Sert l'époque k : la synthèse (rtcm joint), ou faux. */
static bool servir_k(scene_t *s, size_t k, ge_msm7_encoder *enc, gv_decision *d, gv_demande *dem)
{
    ge_epoch t = s->run.receivers[0].truth[k].t;
    const ge_epoch_obs *bases[3];
    static const ge_epoch_obs *tampon[3];
    for (int r = 0; r < 3; r++) tampon[r] = bases[r] = obs_a(&s->run.receivers[r], t);
    *dem = (gv_demande){.nav = &s->run.nav,
                        .coords = s->coords,
                        .n_coords = 3,
                        .est_m = s->est,
                        .nord_m = s->nord,
                        .bases = tampon,
                        .n_bases = 3,
                        .station_id = 2101,
                        .methode = GV_LINEAIRE};
    memcpy(dem->position, s->rover, sizeof dem->position);
    return gv_servir(&s->core, &s->eps[k], dem, enc, d) == GC_OK && d->sert;
}

/* Décode les trames : 1005/1006 (position) et 1033 (matériel). */
typedef struct {
    bool has_pos, has_mat;
    double pos[3];
    gc_receiver_info mat;
    size_t n_1033;
} decode_t;

static decode_t decoder(const uint8_t *rtcm, size_t n)
{
    decode_t r;
    memset(&r, 0, sizeof r);
    gc_framer fr;
    gc_framer_init(&fr);
    if (gc_framer_push(&fr, rtcm, n) != GC_OK) {
        gc_framer_free(&fr);
        return r;
    }
    gc_frame fm;
    while (gc_framer_next_frame(&fr, &fm) == GC_OK) {
        uint16_t ty = gc_frame_msg_type(fm.raw, fm.len);
        size_t off, pl;
        gc_frame_payload(fm.raw, fm.len, &off, &pl);
        if (ty == 1005 || ty == 1006) {
            gc_station_position p;
            if (gc_decode_1005(fm.raw + off, pl, &p) == GC_OK) {
                r.has_pos = true;
                r.pos[0] = p.x;
                r.pos[1] = p.y;
                r.pos[2] = p.z;
            }
        } else if (ty == 1033 && gc_decode_1033(fm.raw + off, pl, &r.mat) == GC_OK) {
            r.has_mat = true;
            r.n_1033++;
        }
    }
    gc_framer_free(&fr);
    return r;
}

static bool texte_est(const gc_rtcm_str *s, const char *t)
{
    return s->len == strlen(t) && memcmp(s->s, t, s->len) == 0;
}

/* Joint la 1033 de l'ancre (matériel réel « ESSAI DECALEE ») à la synthèse, comme le service. */
static int joindre(gv_decision *d, size_t n_noms, bool actif, size_t *ancre_out)
{
    static const char *const noms[3] = {"B001", "B002", "B003"};
    ge_sv sv[3];
    for (int i = 0; i < 3; i++) sv[i] = (ge_sv){noms[i], 4};
    rs_etat e;
    int rc = rs_etat_nouveau(&e, sv, n_noms);
    if (rc == GC_OK) {
        for (size_t i = 0; i < n_noms; i++) {
            e.has_materiel[i] = true;
            gc_receiver_info *m = &e.materiels[i];
            memset(m, 0, sizeof *m);
            gc_rtcm_str_set(&m->antenna, "ESSAI DECALEE", 13);
            gc_rtcm_str_set(&m->antenna_serial, "SN-1234", 7);
            m->antenna_setup_id = 3;
            gc_rtcm_str_set(&m->receiver, "RECEPTEUR ESSAI", 15);
            gc_rtcm_str_set(&m->firmware, "1.0", 3);
        }
        rs_reglages r = {.materiel_ancre = actif};
        *ancre_out = d->synthese.ancrage;
        rc = rs_ajouter_materiel(&e, &r, &d->synthese, 2101);
    }
    rs_etat_free(&e);
    return rc;
}

void run_c_materiel(void)
{
    scene_t a, b, c;
    bool ok_a = scene_faire(&a, true, true);   /* antenne portée par les bases, connue du cœur : neutralisée */
    bool ok_b = scene_faire(&b, false, false); /* référence : bases sans antenne, cœur sans modèle */
    bool ok_c = scene_faire(&c, true, false);  /* antenne portée mais absente de l'ATX : rien de retiré */
    C_CHECK(ok_a && ok_b && ok_c && a.n >= N_EPOQUES && b.n == a.n && c.n == a.n, "matériel : scènes simulées");
    if (!(ok_a && ok_b && ok_c)) goto fin;

    ge_msm7_encoder ea, eb, ec;
    ge_msm7_encoder_init(&ea);
    ge_msm7_encoder_init(&eb);
    ge_msm7_encoder_init(&ec);
    size_t servies = 0, neutres = 0, bruts = 0, positions_ok = 0, nulles_ok = 0, ecart_ok = 0, brute_ok = 0;
    double pire_pos = 0.0, pire_ecart = 0.0;
    for (size_t k = 0; k < a.n; k++) {
        gv_decision da, db, dc;
        gv_demande dema, demb, demc;
        bool sa = servir_k(&a, k, &ea, &da, &dema);
        bool sb = servir_k(&b, k, &eb, &db, &demb);
        bool sc = servir_k(&c, k, &ec, &dc, &demc);
        if (sa && sb && sc) {
            servies++;
            size_t ancre;
            /* (b) cohérence : les observations de A ont été ramenées à une antenne neutre. */
            if (da.synthese.antenne_neutralisee) neutres++;
            if (!dc.synthese.antenne_neutralisee) bruts++;
            double ecart = 0.0;
            const ge_epoch_obs *oa = &da.synthese.epoch, *ob = &db.synthese.epoch;
            bool meme = oa->n_sats == ob->n_sats;
            for (size_t i = 0; meme && i < oa->n_sats; i++) {
                const ge_sat_obs *sa_ = &oa->sats[i], *sb_ = &ob->sats[i];
                meme = sa_->n_signals == sb_->n_signals;
                for (size_t q = 0; meme && q < sa_->n_signals; q++) {
                    const ge_obs_signal *x = &sa_->signals[q], *y = &sb_->signals[q];
                    if (x->has_code && y->has_code) ecart = fmax(ecart, fabs(x->code - y->code));
                    if (x->has_phase && y->has_phase) ecart = fmax(ecart, fabs(x->phase - y->phase) * 0.19);
                }
            }
            pire_ecart = fmax(pire_ecart, ecart);
            if (meme && ecart < 1e-3) ecart_ok++;
            /* Sans modèle dans le cœur, les observations gardent l'antenne de l'ancre : écart net. */
            double brut = 0.0;
            const ge_epoch_obs *oc = &dc.synthese.epoch;
            for (size_t i = 0; i < oc->n_sats && i < ob->n_sats; i++)
                for (size_t q = 0; q < oc->sats[i].n_signals && q < ob->sats[i].n_signals; q++)
                    if (oc->sats[i].signals[q].has_code && ob->sats[i].signals[q].has_code)
                        brut = fmax(brut, fabs(oc->sats[i].signals[q].code - ob->sats[i].signals[q].code));
            if (brut > 0.05) brute_ok++;

            C_CHECK(joindre(&da, 3, true, &ancre) == GC_OK && joindre(&dc, 3, true, &ancre) == GC_OK, "matériel : jonction");
            /* (a) la 1005 servie est à la position demandée. */
            decode_t xa = decoder(da.synthese.rtcm, da.synthese.rtcm_len);
            decode_t xc = decoder(dc.synthese.rtcm, dc.synthese.rtcm_len);
            if (xa.has_pos) {
                double dx = hypot(hypot(xa.pos[0] - dema.position[0], xa.pos[1] - dema.position[1]),
                                  xa.pos[2] - dema.position[2]);
                pire_pos = fmax(pire_pos, dx);
                if (dx < 1e-4) positions_ok++;
            }
            /* (b) 1033 : ADVNULLANTENNA exactement quand les observations sont neutralisées. */
            if (xa.has_mat && xa.n_1033 == 1 && texte_est(&xa.mat.antenna, GV_ANTENNE_NULLE) && xa.mat.antenna_serial.len == 0 &&
                xa.mat.antenna_setup_id == 0 && texte_est(&xa.mat.receiver, "RECEPTEUR ESSAI") &&
                xa.mat.station_id == 2101)
                nulles_ok++;
            C_CHECK(xc.has_mat && texte_est(&xc.mat.antenna, "ESSAI DECALEE") && texte_est(&xc.mat.antenna_serial, "SN-1234") &&
                        xc.mat.antenna_setup_id == 3,
                    "matériel : antenne absente de l'ATX, la 1033 reste celle de l'ancre");
            /* Réglage `materiel-ancre` à non : aucune 1033. */
            gv_decision dn;
            gv_demande demn;
            ge_msm7_encoder en;
            ge_msm7_encoder_init(&en);
            if (servir_k(&a, k, &en, &dn, &demn)) {
                size_t an;
                C_CHECK(joindre(&dn, 3, false, &an) == GC_OK && !decoder(dn.synthese.rtcm, dn.synthese.rtcm_len).has_mat,
                        "matériel : réglage « non », pas de 1033");
                gv_decision_free(&dn);
            }
            ge_msm7_encoder_free(&en);
        }
        if (sa) gv_decision_free(&da);
        if (sb) gv_decision_free(&db);
        if (sc) gv_decision_free(&dc);
    }
    C_CHECK(servies >= 10, "matériel : assez d'époques servies");
    C_CHECK(neutres == servies && bruts == servies, "matériel : neutralisation signalée si et seulement si le modèle est connu");
    C_CHECK(positions_ok == servies, "matériel : 1005 servie = position demandée (< 1e-4 m)");
    C_CHECK(nulles_ok == servies, "matériel : 1033 = ADVNULLANTENNA quand les observations sont neutralisées");
    C_CHECK(ecart_ok == servies, "matériel : observations neutralisées = observations d'une base sans antenne (< 1 mm)");
    C_CHECK(brute_ok > 0, "matériel : sans modèle, l'antenne de l'ancre reste dans les observations");
    (void)pire_pos;
    (void)pire_ecart;
    ge_msm7_encoder_free(&ea);
    ge_msm7_encoder_free(&eb);
    ge_msm7_encoder_free(&ec);
fin:
    scene_free(&a);
    scene_free(&b);
    scene_free(&c);
}
