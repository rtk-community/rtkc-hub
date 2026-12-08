/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Contrôles propres au C : PPP cinématique, issue #177.
 *
 * Observations aberrantes : trois scénarios simulés, chacun comparé au même calcul sans défaut
 * (la série témoin) :
 *   1. un satellite qui revient après une coupure (états neufs) avec un code faux de 2 930 m
 *      à toutes les époques à partir de son retour, et sans phase à sa première époque
 *      (défaut qui dure) ;
 *   2. le même retour, mais le code n'est faux qu'à la première époque et redevient bon dès
 *      la deuxième (constaté à OHI3, G07, 18/07/2019 15:23 UTC) ;
 *   3. un satellite suivi depuis longtemps dont les deux phases sautent de 88 m et les codes
 *      de 15 m pendant une époque (constaté à MADR, G18, 18/07/2019 12:43 UTC).
 * Attendu : aucune position perdue par rapport au témoin, une solution à l'époque du défaut et
 * aux suivantes, écart au témoin sous 0,5 m sur des coordonnées finies (avant la correction :
 * plusieurs mètres), le satellite visé rejeté à l'époque du défaut et lui seul ; dans le
 * scénario 2, le satellite contribue de nouveau à la solution (code utilisé, pas rejeté) dès
 * l'époque suivante.
 *
 * Bord d'un SP3 : l'orbite n'est plus extrapolée au-delà du dernier point (ni avant le premier),
 * sauf une marge d'une seconde (temps de trajet du signal, vitesse par différences). La fonction
 * d'orbite est interne au fournisseur : elle est essayée par `ge_provider_sat_state`, qui la
 * demande à t, t − 0,5 s et t + 0,5 s. Les deux côtés de chaque bord sont essayés (± 0,07 s
 * acceptés, ± 2 s refusés) : une marge portée à plusieurs secondes serait vue.
 *
 * Trou dans un fichier d'horloges : pas d'interpolation par-dessus des enregistrements absents. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ge_test/eng.h"
#include "gnss_engine/ge_ppp.h"
#include "gnss_engine/ge_products.h"
#include "gnss_engine/ge_sim.h"

#define AB_C 299792458.0

typedef enum { AB_AUCUN = 0, AB_CODE_NEUF, AB_CODE_UNE, AB_PHASE_SAUT } ab_defaut;

/* Ce que la solution dit d'une époque : `pos` (NaN si pas de solution), état du satellite visé
 * (`cible` : −1 absent de la solution, 0 utilisé, 1 au moins une ligne rejetée ; `cible_code` :
 * au moins un code du satellite visé gardé), nombre d'autres satellites avec une ligne rejetée. */
typedef struct {
    double pos[3];
    int cible;
    bool cible_code;
    size_t autres_rej;
} ab_epoque;

/* Applique le défaut voulu à l'époque i (copie déjà faite par l'appelant). */
static void ab_altere(ge_epoch_obs *e, size_t i, ab_defaut d, gc_sat cible, size_t k0)
{
    for (size_t s = 0; s < e->n_sats; s++) {
        ge_sat_obs *so = &e->sats[s];
        if (so->sat.sys != cible.sys || so->sat.prn != cible.prn) continue;
        for (size_t g = 0; g < so->n_signals; g++) {
            ge_obs_signal *sg = &so->signals[g];
            if ((d == AB_CODE_NEUF && i >= k0) || (d == AB_CODE_UNE && i == k0)) {
                sg->code += 2930.0;
                if (i == k0) sg->has_phase = false;
            }
            if (d == AB_PHASE_SAUT && i == k0) {
                double f = 0.0;
                if (ge_sat_obs_frequency(so, sg->sig.band, &f) == GC_OK && f > 0.0) sg->phase += 88.0 / (AB_C / f);
                sg->code += 15.0;
            }
        }
    }
}

/* Lance le filtre cinématique sur la simulation ; r[i] reçoit ce que dit la solution de l'époque i.
 * Le satellite cible est absent de [k0 − 4, k0) pour AB_CODE_NEUF et AB_CODE_UNE. */
static bool ab_lance(ge_sim_world *w, ge_epoch_obs *eps, size_t ne, ab_defaut d, gc_sat cible, size_t k0,
                     ab_epoque *r)
{
    ge_ppp_config pc;
    ge_ppp_config_default(&pc);
    pc.mode.kind = GE_POS_KINEMATIC;
    pc.mode.q = 1.0;
    pc.elevation_mask_deg = 15.0;
    ge_ppp ppp;
    if (ge_ppp_new(&ppp, &pc) != GC_OK) return false;
    ge_sat_provider prov = ge_sim_provider(w);
    bool ok = true;
    for (size_t i = 0; ok && i < ne; i++) {
        r[i] = (ab_epoque){{NAN, NAN, NAN}, -1, false, 0};
        ge_epoch_obs e;
        memset(&e, 0, sizeof e);
        e.t = eps[i].t;
        e.station_id = eps[i].station_id;
        for (size_t s = 0; ok && s < eps[i].n_sats; s++) {
            const ge_sat_obs *so = &eps[i].sats[s];
            bool est_cible = so->sat.sys == cible.sys && so->sat.prn == cible.prn;
            if ((d == AB_CODE_NEUF || d == AB_CODE_UNE) && est_cible && i + 4 >= k0 && i < k0) continue;
            ok = ge_epoch_obs_push(&e, so) == GC_OK;
        }
        if (ok) ab_altere(&e, i, d, cible, k0);
        ge_ppp_solution sol;
        ge_ppp_error err;
        int rc = ok ? ge_ppp_process(&ppp, &e, &prov, &sol, &err) : GC_ERR_NOMEM;
        if (rc == GC_OK) {
            memcpy(r[i].pos, sol.pos, sizeof r[i].pos);
            for (size_t s = 0; s < sol.n_sats; s++) {
                const ge_sat_solution *ss = &sol.sats[s];
                if (ss->sat.sys == cible.sys && ss->sat.prn == cible.prn) {
                    r[i].cible = ss->rejected ? 1 : 0;
                    for (size_t j = 0; j < ss->n_residuals; j++) r[i].cible_code |= ss->residuals[j].has_code;
                } else if (ss->rejected) {
                    r[i].autres_rej++;
                }
            }
            ge_ppp_solution_free(&sol);
        } else if (rc != GC_ERR_DOMAIN) {
            ok = false;
        }
        ge_epoch_obs_free(&e);
    }
    ge_ppp_free(&ppp);
    return ok;
}

static bool ab_finie(const double p[3])
{
    return isfinite(p[0]) && isfinite(p[1]) && isfinite(p[2]);
}

/* Compare la série `a` au témoin `t` à partir de l'époque k0 : `perdues` compte les époques où le
 * témoin a une position finie et pas `a` ; le plus grand écart 3D (m) est pris seulement sur des
 * coordonnées finies des deux côtés. */
static double ab_ecart_max(const ab_epoque *t, const ab_epoque *a, size_t ne, size_t k0, size_t *perdues)
{
    double m = 0.0;
    *perdues = 0;
    for (size_t i = k0; i < ne; i++) {
        bool ft = ab_finie(t[i].pos), fa = ab_finie(a[i].pos);
        if (ft && !fa) (*perdues)++;
        if (!ft || !fa) continue;
        double dx = a[i].pos[0] - t[i].pos[0], dy = a[i].pos[1] - t[i].pos[1], dz = a[i].pos[2] - t[i].pos[2];
        double d = sqrt(dx * dx + dy * dy + dz * dz);
        if (d > m) m = d;
    }
    return m;
}

/* Contrôles communs à un scénario : solution à l'époque du défaut et aux 5 suivantes, aucune
 * position perdue par rapport au témoin, écart sous 0,5 m, le satellite visé rejeté à k0 et lui
 * seul. Renvoie l'écart maximal (m). */
static double ab_controle(const char *nom, const ab_epoque *t, const ab_epoque *a, size_t ne, size_t k0)
{
    char msg[200];
    size_t perdues = 0;
    double e = ab_ecart_max(t, a, ne, k0, &perdues);
    bool suite = k0 + 5 < ne;
    for (size_t i = k0; suite && i <= k0 + 5; i++) suite = ab_finie(a[i].pos);
    snprintf(msg, sizeof msg, "aberrants (%s) : une position à l'époque du défaut et aux 5 suivantes", nom);
    C_CHECK(suite, msg);
    snprintf(msg, sizeof msg, "aberrants (%s) : aucune position perdue par rapport au témoin (%zu perdue(s))", nom,
             perdues);
    C_CHECK(perdues == 0, msg);
    snprintf(msg, sizeof msg, "aberrants (%s) : écart au témoin sous 0,5 m (%.3f m)", nom, e);
    C_CHECK(e < 0.5, msg);
    snprintf(msg, sizeof msg, "aberrants (%s) : le satellite visé est rejeté à l'époque du défaut", nom);
    C_CHECK(a[k0].cible == 1, msg);
    snprintf(msg, sizeof msg, "aberrants (%s) : aucun autre satellite rejeté à l'époque du défaut (%zu)", nom,
             a[k0].autres_rej);
    C_CHECK(a[k0].autres_rej == 0, msg);
    if (getenv("AB_TRACE"))
        fprintf(stderr, "aberrants (%s) : écart %.3f m, %zu perdue(s), cible k0 %d k0+1 %d (code %d), autres %zu\n",
                nom, e, perdues, a[k0].cible, a[k0 + 1].cible, a[k0 + 1].cible_code, a[k0].autres_rej);
    return e;
}

/* Orbite au bord d'un SP3 : 12 points à 5 min d'un satellite sur une orbite circulaire. */
static void bord_sp3(void)
{
    const gc_sat g01 = {GC_GPS, 1};
    ge_epoch t0 = ge_epoch_from_utc(2019, 7, 18, 23, 0, 0.0);
    ge_sp3_sat_value val[12];
    ge_sp3_epoch ep[12];
    for (int i = 0; i < 12; i++) {
        double a = 2.0 * 3.141592653589793 * (300.0 * i) / 43082.0, r = 26560e3;
        val[i] = (ge_sp3_sat_value){g01, {r * cos(a), r * sin(a) * 0.5, r * sin(a) * 0.866}, true, 1e-5};
        ep[i] = (ge_sp3_epoch){ge_epoch_add_secs(t0, 300.0 * i), &val[i], 1};
    }
    ge_string txt = {0};
    ge_string err = {0};
    ge_sp3 sp;
    memset(&sp, 0, sizeof sp);
    bool lu = ge_write_sp3(ep, 12, 300.0, &txt) == GC_OK && ge_parse_sp3(txt.s, txt.len, &sp, &err) == GC_OK;
    C_CHECK(lu, "bord SP3 : écriture et lecture");
    if (lu) {
        ge_precise_provider pp = {.sp3 = &sp, .n_points = 10};
        ge_sat_provider prov = ge_precise_provider_as(&pp);
        ge_epoch fin = ep[11].t;
        ge_sat_state st;
        C_CHECK(ge_provider_sat_state(&prov, g01, ge_epoch_add_secs(fin, -150.0), &st) == GC_OK,
                "bord SP3 : interpolation dans le dernier intervalle");
        C_CHECK(ge_provider_sat_state(&prov, g01, ge_epoch_add_secs(fin, -0.07), &st) == GC_OK,
                "bord SP3 : 0,07 s avant le dernier point");
        C_CHECK(ge_provider_sat_state(&prov, g01, ge_epoch_add_secs(fin, 0.07), &st) == GC_OK,
                "bord SP3 : 0,07 s après le dernier point (temps de trajet du signal)");
        C_CHECK(ge_provider_sat_state(&prov, g01, ge_epoch_add_secs(ep[0].t, 0.07), &st) == GC_OK,
                "bord SP3 : 0,07 s après le premier point");
        C_CHECK(ge_provider_sat_state(&prov, g01, ge_epoch_add_secs(ep[0].t, -0.07), &st) == GC_OK,
                "bord SP3 : 0,07 s avant le premier point (temps de trajet du signal)");
        C_CHECK(ge_provider_sat_state(&prov, g01, ge_epoch_add_secs(fin, 2.0), &st) == GC_NONE,
                "bord SP3 : pas d'extrapolation 2 s après le dernier point");
        C_CHECK(ge_provider_sat_state(&prov, g01, ge_epoch_add_secs(ep[0].t, -2.0), &st) == GC_NONE,
                "bord SP3 : pas d'extrapolation 2 s avant le premier point");
        C_CHECK(ge_provider_sat_state(&prov, g01, ge_epoch_add_secs(fin, 30.0), &st) == GC_NONE,
                "bord SP3 : pas d'extrapolation 30 s après le dernier point");
        C_CHECK(ge_provider_sat_state(&prov, g01, ge_epoch_add_secs(fin, 270.0), &st) == GC_NONE,
                "bord SP3 : pas d'extrapolation 270 s après le dernier point");
        C_CHECK(ge_provider_sat_state(&prov, g01, ge_epoch_add_secs(ep[0].t, -30.0), &st) == GC_NONE,
                "bord SP3 : pas d'extrapolation 30 s avant le premier point");
    }
    ge_sp3_free(&sp);
    ge_string_free(&txt);
    ge_string_free(&err);
}

/* Horloges : un trou dans la série CLK (le centre d'analyse a écarté le satellite, G18 le
 * 18/07/2019 de 12:42 à 12:49:30) n'est pas interpolé ; les intervalles normaux le sont. */
static void trou_clk(void)
{
    const gc_sat g01 = {GC_GPS, 1};
    ge_epoch t0 = ge_epoch_from_utc(2019, 7, 18, 23, 0, 0.0);
    ge_sp3_sat_value val[12];
    ge_sp3_epoch ep[12];
    for (int i = 0; i < 12; i++) {
        double a = 2.0 * 3.141592653589793 * (300.0 * i) / 43082.0, r = 26560e3;
        /* Sans horloge SP3 (« 999999.999999 », comme G18 à 12:45) : seul le CLK compte. */
        val[i] = (ge_sp3_sat_value){g01, {r * cos(a), r * sin(a) * 0.5, r * sin(a) * 0.866}, false, 0.0};
        ep[i] = (ge_sp3_epoch){ge_epoch_add_secs(t0, 300.0 * i), &val[i], 1};
    }
    /* Horloge toutes les 30 s de 23:00 à 23:55, sauf de 23:20:30 à 23:27:00 (trou). */
    ge_clk_sat_value cv[111];
    ge_clk_epoch ce[111];
    size_t nc = 0;
    for (int i = 0; i <= 110; i++) {
        if (i > 40 && i < 55) continue;
        cv[nc] = (ge_clk_sat_value){g01, 1e-5 + 1e-12 * 30.0 * i};
        ce[nc] = (ge_clk_epoch){ge_epoch_add_secs(t0, 30.0 * i), &cv[nc], 1};
        nc++;
    }
    ge_string ts = {0}, tc = {0}, err = {0};
    ge_sp3 sp;
    ge_clock_file ck;
    memset(&sp, 0, sizeof sp);
    memset(&ck, 0, sizeof ck);
    bool lu = ge_write_sp3(ep, 12, 300.0, &ts) == GC_OK && ge_parse_sp3(ts.s, ts.len, &sp, &err) == GC_OK &&
              ge_write_clk(ce, nc, &tc) == GC_OK && ge_parse_clk(tc.s, tc.len, &ck) == GC_OK;
    C_CHECK(lu, "trou CLK : écriture et lecture");
    if (lu) {
        ge_precise_provider pp = {.sp3 = &sp, .clk = &ck, .n_points = 10};
        ge_sat_provider prov = ge_precise_provider_as(&pp);
        ge_sat_state st;
        C_CHECK(ge_provider_sat_state(&prov, g01, ge_epoch_add_secs(t0, 615.0), &st) == GC_OK,
                "trou CLK : intervalle normal interpolé");
        C_CHECK(ge_provider_sat_state(&prov, g01, ge_epoch_add_secs(t0, 1199.93), &st) == GC_OK,
                "trou CLK : dernier intervalle avant le trou interpolé");
        C_CHECK(ge_provider_sat_state(&prov, g01, ge_epoch_add_secs(t0, 1440.0), &st) == GC_NONE,
                "trou CLK : pas d'interpolation par-dessus 6 min 30 sans horloge");
        C_CHECK(ge_provider_sat_state(&prov, g01, ge_epoch_add_secs(t0, 1665.0), &st) == GC_OK,
                "trou CLK : intervalle normal après le trou interpolé");
        /* Les deux bords exacts du trou : la mesure existe, elle est rendue telle quelle (#185).
         * Écart toléré : 1e-10 s, pour la correction de relativité (2e-11 s ici). */
        C_CHECK(ge_provider_sat_state(&prov, g01, ge_epoch_add_secs(t0, 1200.0), &st) == GC_OK &&
                    fabs(st.clk - (1e-5 + 1e-12 * 1200.0)) < 1e-10,
                "trou CLK : instant exact du dernier point avant le trou, mesure rendue");
        C_CHECK(ge_provider_sat_state(&prov, g01, ge_epoch_add_secs(t0, 1650.0), &st) == GC_OK &&
                    fabs(st.clk - (1e-5 + 1e-12 * 1650.0)) < 1e-10,
                "trou CLK : instant exact du premier point après le trou, mesure rendue");
    }
    ge_sp3_free(&sp);
    ge_clock_file_free(&ck);
    ge_string_free(&ts);
    ge_string_free(&tc);
    ge_string_free(&err);
}

void run_c_ppp_cinematique(void)
{
    bord_sp3();
    trou_clk();
    ge_sim_config c;
    ge_sim_config_default(&c);
    c.duration_s = 7200.0;
    ge_sim_world w;
    C_CHECK(ge_sim_world_new(&w, &c) == GC_OK, "aberrants : monde simulé");
    ge_epoch_obs *eps = nullptr;
    size_t ne = 0;
    C_CHECK(ge_sim_generate(&w, &eps, nullptr, &ne) == GC_OK && ne == 241, "aberrants : 241 époques");
    ab_epoque *propre = calloc(ne, sizeof *propre);
    ab_epoque *altere = calloc(ne, sizeof *altere);
    C_CHECK(propre && altere, "aberrants : mémoire");
    if (propre && altere && ne == 241) {
        /* Cible : le premier GPS présent à toutes les époques de la deuxième heure. */
        gc_sat cible = {0};
        bool trouve = false;
        for (size_t s = 0; !trouve && s < eps[120].n_sats; s++) {
            gc_sat sat = eps[120].sats[s].sat;
            if (sat.sys != GC_GPS) continue;
            bool partout = true;
            for (size_t i = 100; partout && i < ne; i++) partout = ge_epoch_obs_sat(&eps[i], sat) != nullptr;
            if (partout) {
                cible = sat;
                trouve = true;
            }
        }
        C_CHECK(trouve, "aberrants : satellite cible");
        const size_t k0 = 150;
        C_CHECK(ab_lance(&w, eps, ne, AB_AUCUN, cible, k0, propre), "aberrants : calcul sans défaut");
        bool temoin = true;
        for (size_t i = k0; temoin && i < ne; i++) temoin = ab_finie(propre[i].pos);
        C_CHECK(temoin, "aberrants : le témoin a une position à chaque époque à partir du défaut");
        C_CHECK(ab_lance(&w, eps, ne, AB_CODE_NEUF, cible, k0, altere), "aberrants : code neuf faux qui dure");
        ab_controle("code faux qui dure", propre, altere, ne, k0);
        C_CHECK(ab_lance(&w, eps, ne, AB_CODE_UNE, cible, k0, altere), "aberrants : code neuf faux une époque");
        ab_controle("code faux une époque", propre, altere, ne, k0);
        C_CHECK(altere[k0 + 1].cible == 0 && altere[k0 + 1].cible_code,
                "aberrants (code faux une époque) : le satellite contribue de nouveau dès l'époque suivante");
        C_CHECK(ab_lance(&w, eps, ne, AB_PHASE_SAUT, cible, k0, altere), "aberrants : saut de phase");
        ab_controle("saut de phase", propre, altere, ne, k0);
    }
    free(propre);
    free(altere);
    for (size_t i = 0; i < ne; i++) ge_epoch_obs_free(&eps[i]);
    free(eps);
    ge_sim_world_free(&w);
}
