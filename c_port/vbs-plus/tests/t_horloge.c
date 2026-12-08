/* Essais du VBS+ avec une base à horloge libre (src/vp_horloge.c, docs/horloge-libre/protocole.md). Tout est
 * simulé : le simulateur du dépôt prend la mesure d'un récepteur à l'instant décalé de son horloge, comme un vrai. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_common.h"
#include "gnss_engine/ge_eph.h"
#include "gnss_engine/ge_models.h"
#include "vbs_plus/vp_horloge.h"
#include "vp_scene.h"
#include "vp_voies.h"

static int echecs, essais;
#define VERIFIER(cond)                                                                 \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            fprintf(stderr, "  échec %s:%d : %s\n", __FILE__, __LINE__, #cond);       \
            echecs++;                                                                  \
        }                                                                              \
    } while (0)
#define ESSAI(nom)                         \
    do {                                   \
        int avant = echecs;                \
        essais++;                          \
        nom();                             \
        printf("%s %s\n", avant == echecs ? "ok   " : "ÉCHEC", #nom); \
    } while (0)

/* Scène calme, la base centrale à l'horloge `horloge_s` (les autres gardent celles du simulateur, 60 à 120 µs). */
static vp_scene *scene_horloge(double horloge_s, double chauffe_s, double duree_s, double distance_km)
{
    vp_reglages_scene r = {.scenario = VP_SC_CALME, .maille_km = 30.0, .graine = 1, .chauffe_s = chauffe_s, .duree_s = duree_s,
                           .distances_km = {distance_km}, .n_rovers = 1, .horloge_base = 1, .horloge_s = horloge_s};
    vp_scene *s = calloc(1, sizeof *s);
    if (s && vp_scene_creer(&r, s) != GC_OK) {
        free(s);
        s = nullptr;
    }
    return s;
}

static void liberer_scene(vp_scene *s)
{
    if (s) vp_scene_liberer(s);
    free(s);
}

static const ge_obs_signal *signal_de(const ge_epoch_obs *e, gc_sat sat, gc_signal sig)
{
    const ge_sat_obs *so = ge_epoch_obs_sat(e, sat);
    return so ? ge_sat_obs_signal(so, sig) : nullptr;
}

static int cmp_double(const void *x, const void *y)
{
    double a = *(const double *)x, b = *(const double *)y;
    return (a > b) - (a < b);
}

static double mediane(double *v, size_t n)
{
    if (n == 0) return 0.0;
    qsort(v, n, sizeof *v, cmp_double);
    return n % 2 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

static void une_horloge_decalee_est_ramenee_a_l_instant_nominal(void)
{
    /* La même scène, la base centrale à 0 µs puis à 200 µs (le bruit du simulateur est tiré de la même graine).
     * Ramenées, les mesures de la seconde sont celles de la première, à un terme près, commun à tous les satellites
     * de l'époque : l'écart d'horloge n'est estimé qu'à la précision du code (quelques dixièmes de microseconde),
     * et ce reste agit comme une horloge de récepteur, que tout traitement en différences entre satellites retire.
     * Ce qui compte, la part propre à chaque satellite, doit être retrouvée à 2 cm près sur le code et 2 mm près
     * sur la phase ; sans la correction, elle va jusqu'à la vitesse radiale × 200 µs (une quinzaine de cm). */
    vp_scene *a = scene_horloge(0.0, 0.0, 120.0, 2.5), *b = scene_horloge(200.0e-6, 0.0, 120.0, 2.5);
    VERIFIER(a && b);
    if (a && b) {
        double pos[3];
        ge_geodetic_to_ecef(b->recepteurs[0].marker, pos);
        size_t comparees = 0, ramenees = 0;
        double pire_code = 0.0, pire_phase = 0.0, pire_brut = 0.0, ecart_max = 0.0, pire_commun = 0.0;
        for (size_t k = 0; k < b->n; k++) {
            const ge_epoch_obs *ea = &a->run.receivers[0].obs[k], *eb = &b->run.receivers[0].obs[k];
            ge_epoch_obs r = {0};
            double d = -1.0;
            int rc = vp_horloge_ramener(eb, pos, &b->run.nav, VP_HORLOGE_SEUIL_S, &r, &d);
            VERIFIER(rc == GC_OK);
            if (rc != GC_OK) continue;
            ramenees++;
            if (fabs(d - 200.0e-6) > ecart_max) ecart_max = fabs(d - 200.0e-6);
            /* Deux passes : la médiane de l'époque (code, phase, et sans correction), puis l'écart de chaque signal. */
            double dc[256], dp[256], db[256], mc, mp, mb;
            size_t n = 0;
            for (int passe = 0; passe < 2; passe++) {
                if (passe == 1) {
                    mc = mediane(dc, n), mp = mediane(dp, n), mb = mediane(db, n);
                    n = 0;
                    /* Relecture du 07/12/2026 (point 3) : la part commune, elle, doit valoir exactement l'écart des deux
                     * horloges vraies (vérité du simulateur), c × (dB − dA), au mètre près (bruit de code de la médiane) ;
                     * une erreur commune à tous les satellites (signe, terme oublié ou en trop) se verrait ici. */
                    double commun = GC_C * (b->run.receivers[0].truth[k].clock_s - a->run.receivers[0].truth[k].clock_s);
                    pire_commun = fmax(pire_commun, fmax(fabs(mc - commun), fabs(mp - commun)));
                }
                for (size_t i = 0; i < r.n_sats; i++)
                    for (size_t q = 0; q < r.sats[i].n_signals; q++) {
                        const ge_obs_signal *x = &r.sats[i].signals[q], *y = signal_de(ea, r.sats[i].sat, x->sig), *z = signal_de(eb, r.sats[i].sat, x->sig);
                        double lambda = 0.0;
                        if (!y || !z || !x->has_code || !x->has_phase || !y->has_code || !y->has_phase) continue;
                        if (gc_wavelength(r.sats[i].sat.sys, x->sig.band, r.sats[i].has_glo_channel, r.sats[i].glo_channel, &lambda) != GC_OK) continue;
                        double c = x->code - y->code, p = (x->phase - y->phase) * lambda, s0 = z->code - y->code;
                        if (passe == 0) {
                            if (n < 256) dc[n] = c, dp[n] = p, db[n] = s0, n++;
                            continue;
                        }
                        if (fabs(c - mc) > pire_code) pire_code = fabs(c - mc);
                        if (fabs(p - mp) > pire_phase) pire_phase = fabs(p - mp);
                        if (fabs(s0 - mb) > pire_brut) pire_brut = fabs(s0 - mb);
                        comparees++;
                    }
            }
            ge_epoch_obs_free(&r);
        }
        printf("  ramenées %zu époques sur %zu ; écart d'horloge estimé à %.2f µs près ; part propre à chaque satellite : "
               "pire écart au code %.4f m, à la phase %.5f m (sans correction : %.3f m ; %zu signaux)\n",
               ramenees, b->n, 1e6 * ecart_max, pire_code, pire_phase, pire_brut, comparees);
        VERIFIER(ramenees == b->n && comparees > 1000);
        VERIFIER(ecart_max < 2.0e-6);
        VERIFIER(pire_code < 0.02 && pire_phase < 0.002);
        VERIFIER(pire_brut > 0.05); /* l'essai voit bien le défaut qu'il doit voir corriger */
        printf("  part commune : pire écart à c × (écart des horloges vraies) %.3f m\n", pire_commun);
        VERIFIER(pire_commun < 1.0);
    }
    liberer_scene(a);
    liberer_scene(b);
}

static void une_horloge_asservie_n_est_pas_touchee_et_les_arguments_faux_sont_refuses(void)
{
    vp_scene *a = scene_horloge(0.0, 0.0, 60.0, 2.5);
    VERIFIER(a != nullptr);
    if (a) {
        double pos[3];
        ge_geodetic_to_ecef(a->recepteurs[0].marker, pos);
        const ge_epoch_obs *e = &a->run.receivers[0].obs[10];
        ge_epoch_obs r = {.n_sats = 12345};
        double d = 1.0;
        /* Horloge à 0 : sous le seuil, rien n'est fait, et `out` n'est pas touché. */
        VERIFIER(vp_horloge_ramener(e, pos, &a->run.nav, VP_HORLOGE_SEUIL_S, &r, &d) == GC_NONE);
        VERIFIER(fabs(d) < 0.5e-6 && r.n_sats == 12345 && r.sats == nullptr);
        /* Seuil nul : tout écart non nul est ramené (sert aux essais). */
        r = (ge_epoch_obs){0};
        int rc = vp_horloge_ramener(e, pos, &a->run.nav, 0.0, &r, &d);
        VERIFIER(rc == GC_OK || (rc == GC_NONE && d == 0.0));
        if (rc == GC_OK) ge_epoch_obs_free(&r);
        /* Arguments. */
        r = (ge_epoch_obs){0};
        VERIFIER(vp_horloge_ramener(nullptr, pos, &a->run.nav, 1e-6, &r, &d) == GC_ERR_NULL);
        VERIFIER(vp_horloge_ramener(e, nullptr, &a->run.nav, 1e-6, &r, &d) == GC_ERR_NULL);
        VERIFIER(vp_horloge_ramener(e, pos, nullptr, 1e-6, &r, &d) == GC_ERR_NULL);
        VERIFIER(vp_horloge_ramener(e, pos, &a->run.nav, 1e-6, nullptr, &d) == GC_ERR_NULL);
        VERIFIER(vp_horloge_ramener(e, pos, &a->run.nav, 1e-6, &r, nullptr) == GC_ERR_NULL);
        VERIFIER(vp_horloge_ramener(e, pos, &a->run.nav, -1.0, &r, &d) == GC_ERR_ARG);
        VERIFIER(vp_horloge_ramener(e, pos, &a->run.nav, NAN, &r, &d) == GC_ERR_ARG);
        /* Moins de quatre satellites : l'écart n'est pas estimé. */
        ge_epoch_obs trois = {.t = e->t};
        for (size_t i = 0; i < 3 && i < e->n_sats; i++) VERIFIER(ge_epoch_obs_push(&trois, &e->sats[i]) == GC_OK);
        VERIFIER(vp_horloge_ramener(&trois, pos, &a->run.nav, 0.0, &r, &d) == GC_NONE && d == 0.0);
        ge_epoch_obs_free(&trois);
    }
    liberer_scene(a);
}

/* Époques fixées du premier rover d'évaluation sur une voie, lues dans le fichier « par rover ». */
static long fixees(FILE *f, const char *voie)
{
    rewind(f);
    char l[512];
    long total = -1;
    while (fgets(l, sizeof l, f)) {
        int ev;
        size_t ir, tr;
        char nom[8], profil[8], v[8];
        double km;
        unsigned long long c[5];
        if (sscanf(l, "%d,%zu,%7[^,],%7[^,],%lf,%zu,%7[^,],%llu,%llu,%llu,%llu,%llu", &ev, &ir, nom, profil, &km, &tr, v, &c[0], &c[1], &c[2], &c[3], &c[4]) != 12) continue;
        if (ev == 1 && strcmp(v, voie) == 0) total = (total < 0 ? 0 : total) + (long)c[4];
    }
    return total;
}

static void dans_le_vbs_plus_une_base_a_horloge_libre_ne_coute_plus_de_positions(void)
{
    /* La base centrale à 0 µs, les six autres à 60 à 120 µs : avant la correction, le VBS+ fixait environ 30 %
     * d'époques de moins que le VRS pour le premier rover à 7,5 km (réglage du 06/12/2026). Critère fixé avant la
     * correction : au moins 98 % des époques fixées du VRS, et aucune époque de fausse fixation.
     *
     * Historique (06/12/2026) : une version intermédiaire de la correction retirait la géométrie (vitesse × écart)
     * mais laissait le terme d'horloge commun dans les mesures rendues : la station envoyée au rover était
     * incohérente (son horloge disait « mesurée à t − écart », sa géométrie « à t »), et cet essai donnait 4 époques
     * de fausse fixation (10,0 à 10,7 cm). Le critère a été gardé (décision du propriétaire) ; la cause a été trouvée
     * dans la correction, pas dans le rover d'évaluation. */
    vp_scene *s = scene_horloge(0.0, 900.0, 1800.0, 7.5);
    vp_table *t = calloc(1, sizeof *t);
    FILE *pr = tmpfile();
    VERIFIER(s && t && pr);
    if (s && t && pr) {
        vp_options_jeu o = {.par_rover = pr, VP_OPTIONS_LIVREES};
        VERIFIER(vp_jouer_avec(s, t, &o) == GC_OK);
        long vrs = fixees(pr, "vrs"), plus = fixees(pr, "vbs+");
        uint64_t fausses = 0;
        for (size_t k = 0; k < VP_N_TRANCHES; k++) fausses += t->m[VP_SC_CALME][VP_VOIE_PLUS][k].fausses;
        printf("  premier rover, 7,5 km : VRS %ld époques fixées, VBS+ %ld ; VBS+, époques de fausse fixation %llu\n", vrs, plus, (unsigned long long)fausses);
        VERIFIER(vrs > 1000 && plus >= 0.98 * (double)vrs && fausses == 0);
    }
    if (pr) fclose(pr);
    free(t);
    liberer_scene(s);
}

/* Vitesse radiale vraie d'un satellite (m/s) vue par le récepteur `rr` à l'époque k, par différence des distances
 * vraies du simulateur aux époques voisines : calculée sans le code de la correction. */
static bool vitesse_vraie(const ge_receiver_run *rr, size_t k, gc_sat sat, double *v)
{
    if (k == 0 || k + 1 >= rr->n) return false;
    double r[2];
    for (int z = 0; z < 2; z++) {
        const ge_epoch_truth *t = &rr->truth[z == 0 ? k - 1 : k + 1];
        bool vu = false;
        for (size_t i = 0; i < t->n_sats; i++)
            if (gc_sat_cmp(t->sats[i].sat, sat) == 0) {
                r[z] = t->sats[i].range + t->sats[i].sat_clock; /* distance, horloge du satellite comprise (m) */
                vu = true;
            }
        if (!vu) return false;
    }
    *v = (r[1] - r[0]) / 2.0;
    return isfinite(*v);
}

static void une_mesure_qui_ne_peut_pas_etre_ramenee_n_est_jamais_rendue_a_moitie(void)
{
    /* Relecture indépendante du 07/12/2026. Cinq satellites : quatre servent à estimer l'horloge, le cinquième n'a
     * pas d'éphéméride (numéro GPS 37) ; un sixième signal, sur une bande sans longueur d'onde connue pour le GPS (7),
     * porte une phase. Ce que reçoit le rover (ramené, puis terme commun retiré) : le satellite sans éphéméride n'y est
     * plus ; la phase sans longueur d'onde est invalidée ; chaque mesure gardée a reçu toute sa correction, code et
     * phase, égale à (vitesse − c) × écart, la vitesse étant prise dans la vérité du simulateur. */
    vp_scene *b = scene_horloge(200.0e-6, 0.0, 60.0, 2.5);
    VERIFIER(b != nullptr);
    if (b) {
        const ge_receiver_run *rr = &b->run.receivers[0];
        size_t k = 20;
        const ge_epoch_obs *src = &rr->obs[k];
        ge_epoch_obs e = {.t = src->t, .station_id = src->station_id};
        size_t pris = 0;
        for (size_t i = 0; i < src->n_sats && pris < 4; i++) {
            const ge_sat_obs *so = &src->sats[i];
            if (so->sat.sys != GC_GPS && so->sat.sys != GC_GALILEO) continue;
            const ge_ephemeris *eph = ge_nav_store_select(&b->run.nav, so->sat, src->t);
            if (!eph || !ge_eph_healthy(eph)) continue;
            VERIFIER(ge_epoch_obs_push(&e, so) == GC_OK);
            pris++;
        }
        VERIFIER(pris == 4);
        /* Le cinquième : les mesures d'un satellite pris ailleurs, sous un numéro sans éphéméride. */
        ge_sat_obs cinq = {.sat = {.sys = GC_GPS, .prn = 37}};
        for (size_t q = 0; q < e.sats[0].n_signals; q++) VERIFIER(ge_sat_obs_push(&cinq, &e.sats[0].signals[q]) == GC_OK);
        VERIFIER(ge_nav_store_select(&b->run.nav, cinq.sat, src->t) == nullptr);
        VERIFIER(ge_epoch_obs_push(&e, &cinq) == GC_OK);
        ge_sat_obs_free(&cinq);
        /* Le signal sans longueur d'onde, sur le premier satellite GPS. */
        size_t ig = SIZE_MAX;
        for (size_t i = 0; i < 4; i++)
            if (e.sats[i].sat.sys == GC_GPS && ig == SIZE_MAX) ig = i;
        VERIFIER(ig != SIZE_MAX);
        if (ig != SIZE_MAX) {
            ge_obs_signal x = e.sats[ig].signals[0];
            x.sig.band = 7;
            VERIFIER(x.has_phase && ge_sat_obs_push(&e.sats[ig], &x) == GC_OK);
        }
        double pos[3], d = 0.0;
        ge_geodetic_to_ecef(b->recepteurs[0].marker, pos);
        ge_epoch_obs r = {0};
        VERIFIER(vp_horloge_ramener(&e, pos, &b->run.nav, VP_HORLOGE_SEUIL_S, &r, &d) == GC_OK);
        VERIFIER(fabs(d - rr->truth[k].clock_s) < 2.0e-6);
        vp_horloge_retirer_commun(&r, d);
        size_t gardes = 0, phases = 0;
        bool cinquieme = false, phase_bande7 = false;
        double pire = 0.0;
        for (size_t i = 0; i < r.n_sats; i++) {
            if (r.sats[i].sat.sys == GC_GPS && r.sats[i].sat.prn == 37) cinquieme = true;
            const ge_sat_obs *avant = ge_epoch_obs_sat(&e, r.sats[i].sat);
            double v = 0.0;
            bool a_v = vitesse_vraie(rr, k, r.sats[i].sat, &v);
            for (size_t q = 0; q < r.sats[i].n_signals; q++) {
                const ge_obs_signal *x = &r.sats[i].signals[q];
                if (x->sig.band == 7 && x->has_phase) phase_bande7 = true;
                const ge_obs_signal *y = avant ? ge_sat_obs_signal(avant, x->sig) : nullptr;
                if (!y || !a_v) continue;
                double attendu = (v - GC_C) * d; /* calcul à la main */
                if (x->has_code) {
                    pire = fmax(pire, fabs((x->code - y->code) - attendu));
                    gardes++;
                }
                double lambda = 0.0;
                if (x->has_phase && gc_wavelength(r.sats[i].sat.sys, x->sig.band, false, 0, &lambda) == GC_OK) {
                    pire = fmax(pire, fabs((x->phase - y->phase) * lambda - attendu));
                    phases++;
                }
            }
        }
        printf("  rendu au rover : %zu satellites ; %zu codes et %zu phases contrôlés ; pire écart à la correction calculée à la main %.4f m\n", r.n_sats, gardes, phases, pire);
        VERIFIER(!cinquieme);
        VERIFIER(!phase_bande7);
        VERIFIER(r.n_sats == 4 && gardes >= 8 && phases >= 8);
        VERIFIER(pire < 0.001);
        ge_epoch_obs_free(&r);
        ge_epoch_obs_free(&e);
    }
    liberer_scene(b);
}

int main(void)
{
    ESSAI(une_horloge_decalee_est_ramenee_a_l_instant_nominal);
    ESSAI(une_horloge_asservie_n_est_pas_touchee_et_les_arguments_faux_sont_refuses);
    ESSAI(dans_le_vbs_plus_une_base_a_horloge_libre_ne_coute_plus_de_positions);
    ESSAI(une_mesure_qui_ne_peut_pas_etre_ramenee_n_est_jamais_rendue_a_moitie);
    printf("%d essais, %d échecs\n", essais, echecs);
    return echecs ? 1 : 0;
}
