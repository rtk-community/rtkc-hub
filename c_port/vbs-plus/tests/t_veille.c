/* Essais propres au C de la veille d'intégrité (vp_veille), sur les scènes simulées du banc. */
#define _POSIX_C_SOURCE 200809L
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_common.h"
#include "gnss_codec/gc_sat.h"
#include "gnss_engine/ge_models.h"
#include "vbs_plus/vp_horloge.h"
#include "vbs_plus/vp_telemetrie.h"
#include "vbs_plus/vp_veille.h"
#include "vp_scene.h"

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

/* Le réseau du banc : la base centrale reliée aux six autres, et l'anneau. */
static const size_t LIENS[12][2] = {{0, 1}, {0, 2}, {0, 3}, {0, 4}, {0, 5}, {0, 6},
                                    {1, 2}, {2, 3}, {3, 4}, {4, 5}, {5, 6}, {6, 1}};

static vp_scene *scene_avec(vp_scenario sc, double duree_s, uint64_t graine, double facteur)
{
    vp_reglages_scene r = {.scenario = sc, .maille_km = 30.0, .graine = graine, .chauffe_s = 0.0, .duree_s = duree_s,
                           .distances_km = {5.0}, .n_rovers = 1, .facteur = facteur};
    vp_scene *s = malloc(sizeof *s);
    if (s && vp_scene_creer(&r, s) != GC_OK) {
        free(s);
        s = nullptr;
    }
    return s;
}

static vp_scene *scene(vp_scenario sc, double duree_s, uint64_t graine) { return scene_avec(sc, duree_s, graine, 1.0); }

static vp_veille *veille_de(const vp_scene *s, const vp_reglages_veille *r)
{
    double pos[VP_N_BASES][3];
    for (size_t k = 0; k < VP_N_BASES; k++) ge_geodetic_to_ecef(s->recepteurs[k].marker, pos[k]);
    vp_reglages_veille defaut;
    vp_reglages_veille_defaut(&defaut);
    vp_veille *v = nullptr;
    if (vp_veille_creer(&v, r ? r : &defaut, (const double (*)[3])pos, VP_N_BASES, LIENS, 12) != GC_OK) return nullptr;
    return v;
}

static int epoque(vp_veille *v, const vp_scene *s, size_t k)
{
    const ge_epoch_obs *obs[VP_N_BASES];
    for (size_t q = 0; q < VP_N_BASES; q++) obs[q] = vp_scene_base(s, q, k);
    return vp_veille_epoque(v, s->run.receivers[0].truth[k].t, obs, VP_N_BASES, &s->run.nav);
}

/* Ce que la veille doit rendre d'une base saine : ses mesures, entièrement ramenées à l'instant nominal (géométrie et
 * terme d'horloge commun) si son horloge s'écarte de plus du seuil (les bases simulées ont des horloges de 60 à 120 µs ; vp_horloge.h). `tmp` est à libérer si le
 * résultat pointe dessus. */
static const ge_epoch_obs *attendu(const vp_scene *s, size_t base, const ge_epoch_obs *e, ge_epoch_obs *tmp)
{
    double pos[3], d;
    ge_geodetic_to_ecef(s->recepteurs[base].marker, pos);
    *tmp = (ge_epoch_obs){0};
    if (!e || vp_horloge_ramener(e, pos, &s->run.nav, VP_HORLOGE_SEUIL_S, tmp, &d) != GC_OK) return e;
    vp_horloge_retirer_commun(tmp, d);
    return tmp;
}

static void fermer(vp_scene *s, vp_veille *v)
{
    vp_veille_liberer(v);
    if (s) vp_scene_liberer(s);
    free(s);
}

static void aucune_base_immobile_n_est_ecartee_et_aucun_saut_n_est_invente(void)
{
    vp_scene *s = scene(VP_SC_CALME, 1500.0, 1);
    vp_veille *v = s ? veille_de(s, nullptr) : nullptr;
    VERIFIER(s && v);
    size_t evenements = 0;
    double plan_max = 0.0, haut_max = 0.0;
    for (size_t k = 0; s && v && k < s->n; k++) {
        VERIFIER(epoque(v, s, k) == GC_OK);
        size_t n;
        (void)vp_veille_evenements(v, &n);
        evenements += n;
        for (size_t b = 0; b < VP_N_BASES; b++) {
            double enu[3];
            VERIFIER(!vp_veille_ecartee(v, b));
            VERIFIER(vp_veille_propre(v, b) != nullptr);
            if (vp_veille_deplacement(v, b, enu)) {
                plan_max = fmax(plan_max, hypot(enu[0], enu[1]));
                haut_max = fmax(haut_max, fabs(enu[2]));
            }
        }
    }
    VERIFIER(evenements == 0);
    VERIFIER(s && v && vp_veille_n_quarantaines(v) == 0);
    /* Le déplacement estimé d'une base immobile reste loin des seuils (25 et 45 mm). */
    VERIFIER(plan_max < 0.015 && haut_max < 0.03);
    /* Les mesures propres d'une base saine sont ses mesures, signal pour signal. */
    if (s && v) {
        ge_epoch_obs tmp;
        const ge_epoch_obs *brut = attendu(s, 3, vp_scene_base(s, 3, s->n - 1), &tmp), *propre = vp_veille_propre(v, 3);
        VERIFIER(brut && propre && brut->n_sats == propre->n_sats);
        for (size_t i = 0; brut && propre && i < brut->n_sats && i < propre->n_sats; i++) {
            VERIFIER(brut->sats[i].n_signals == propre->sats[i].n_signals);
            for (size_t q = 0; q < brut->sats[i].n_signals && q < propre->sats[i].n_signals; q++) {
                VERIFIER(brut->sats[i].signals[q].phase == propre->sats[i].signals[q].phase);
                VERIFIER(brut->sats[i].signals[q].slip == propre->sats[i].signals[q].slip);
            }
        }
        ge_epoch_obs_free(&tmp);
        vp_diag_lien d;
        VERIFIER(vp_veille_diag_lien(v, 0, &d) && d.valide && d.n_mesures >= 10);
        VERIFIER(d.residu_max_sigmas < 5.0 && d.mdb_if_m > 0.01 && d.mdb_if_m < 0.3);
        VERIFIER(!vp_veille_diag_lien(v, 12, &d));
    }
    fermer(s, v);
}

static void une_base_qui_saute_est_ecartee_a_la_seconde(void)
{
    /* Le saut de 17 cm (10 est, 8 nord, 12 haut) arrive à 1 200 s. */
    vp_scene *s = scene(VP_SC_BASE_SAUTE, 1300.0, 2);
    vp_veille *v = s ? veille_de(s, nullptr) : nullptr;
    VERIFIER(s && v);
    size_t ecartee_a = SIZE_MAX, pas_seule = 0;
    double enu[3] = {0.0, 0.0, 0.0};
    vp_cause cause = VP_CAUSE_AUCUNE;
    for (size_t k = 0; s && v && k < s->n; k++) {
        VERIFIER(epoque(v, s, k) == GC_OK);
        size_t n;
        const vp_evenement *ev = vp_veille_evenements(v, &n);
        for (size_t q = 0; q < n; q++) {
            if (ev[q].kind == VP_EV_BASE_PAS_SEULE) {
                /* La base seule, sans aucune voisine, voit le pas à la même époque, dans le bon
                 * sens et à 1,5 cm près (2,5 cm en hauteur). */
                VERIFIER(ev[q].base == 0 && k == 1200 && pas_seule == 0);
                VERIFIER(fabs(ev[q].enu[0] - 0.10) < 0.015 && fabs(ev[q].enu[1] - 0.08) < 0.015 && fabs(ev[q].enu[2] - 0.12) < 0.025);
                pas_seule++;
                continue;
            }
            VERIFIER(ev[q].kind == VP_EV_BASE_ECARTEE && ev[q].base == 0);
            if (ev[q].kind == VP_EV_BASE_ECARTEE && ev[q].base == 0 && ecartee_a == SIZE_MAX) {
                ecartee_a = k;
                memcpy(enu, ev[q].enu, sizeof enu);
                cause = ev[q].cause;
            }
        }
        for (size_t b = 1; b < VP_N_BASES; b++) VERIFIER(!vp_veille_ecartee(v, b));
        /* Dès l'époque du saut, les mesures de la base ne sortent plus. */
        VERIFIER((vp_veille_propre(v, 0) != nullptr) == (k < 1200));
    }
    VERIFIER(ecartee_a == 1200 && pas_seule == 1);
    VERIFIER(cause == VP_CAUSE_PAS);
    /* À la dernière époque, la différence temporelle de la base est revenue au repos. */
    vp_td_base td;
    VERIFIER(s && v && vp_veille_td(v, 0, &td) && !td.pas && td.commun_retire && td.n_mesures >= 15);
    VERIFIER(hypot(td.epoque_nette_enu[0], td.epoque_nette_enu[1]) < 0.01);
    VERIFIER(fabs(enu[0] - 0.10) < 0.015 && fabs(enu[1] - 0.08) < 0.015 && fabs(enu[2] - 0.12) < 0.025);
    fermer(s, v);
}

static void une_base_qui_derive_est_ecartee_avant_cinq_centimetres(void)
{
    /* Dérive de 3 mm/min vers l'est à partir de 600 s : 2,5 cm à 1 100 s, 5 cm à 1 600 s. */
    vp_scene *s = scene(VP_SC_DERIVE, 1700.0, 3);
    vp_veille *v = s ? veille_de(s, nullptr) : nullptr;
    VERIFIER(s && v);
    size_t ecartee_a = SIZE_MAX;
    double enu[3] = {0.0, 0.0, 0.0};
    vp_cause cause = VP_CAUSE_AUCUNE;
    for (size_t k = 0; s && v && k < s->n; k++) {
        VERIFIER(epoque(v, s, k) == GC_OK);
        size_t n;
        const vp_evenement *ev = vp_veille_evenements(v, &n);
        for (size_t q = 0; q < n; q++)
            if (ev[q].kind == VP_EV_BASE_ECARTEE && ev[q].base == 0 && ecartee_a == SIZE_MAX) {
                ecartee_a = k;
                memcpy(enu, ev[q].enu, sizeof enu);
                cause = ev[q].cause;
            }
        for (size_t b = 1; b < VP_N_BASES; b++) VERIFIER(!vp_veille_ecartee(v, b));
    }
    /* Pas avant que la dérive existe vraiment (1 cm à 800 s), et avant 4 cm (1 400 s). */
    VERIFIER(ecartee_a > 800 && ecartee_a < 1400);
    VERIFIER(cause == VP_CAUSE_DERIVE);
    VERIFIER(enu[0] > 0.02 && fabs(enu[1]) < 0.015 && fabs(enu[2]) < 0.03);
    fermer(s, v);
}

static void les_seuils_propres_a_une_base_remplacent_ceux_des_reglages_pour_elle_seule(void)
{
    /* La même dérive (6 cm en tout). Avec une garde de 10 cm en plan sur la base 0, elle n'est plus écartée ; la même
     * garde posée sur une autre base ne change rien pour la base 0 ; remise à zéro, les seuils des réglages
     * reviennent. */
    for (int cas = 0; cas < 3; cas++) {
        vp_scene *s = scene(VP_SC_DERIVE, 1700.0, 3);
        vp_veille *v = s ? veille_de(s, nullptr) : nullptr;
        VERIFIER(s && v);
        if (cas == 0) vp_veille_seuils_base(v, 0, 0.10, 0.15);
        if (cas == 1) vp_veille_seuils_base(v, 3, 0.10, 0.15);
        if (cas == 2) {
            vp_veille_seuils_base(v, 0, 0.10, 0.15);
            vp_veille_seuils_base(v, 0, 0.0, -1.0); /* zéro, négatif ou non fini : les réglages */
        }
        bool ecartee = false;
        for (size_t k = 0; s && v && k < s->n; k++) {
            VERIFIER(epoque(v, s, k) == GC_OK);
            ecartee = ecartee || vp_veille_ecartee(v, 0);
        }
        double enu[3];
        VERIFIER(ecartee == (cas != 0));
        /* La base non écartée garde son déplacement estimé : la dérive (5,5 cm à la fin de la scène), au retard du
         * filtre près. */
        if (cas == 0) {
            bool lu = vp_veille_deplacement(v, 0, enu);
            if (!(lu && enu[0] > 0.035 && enu[0] < 0.07)) fprintf(stderr, "  déplacement lu %d : %.4f %.4f %.4f\n", lu, enu[0], enu[1], enu[2]);
            VERIFIER(lu && enu[0] > 0.035 && enu[0] < 0.07);
        }
        vp_veille_seuils_base(v, VP_N_BASES, 1.0, 1.0);
        vp_veille_seuils_base(nullptr, 0, 1.0, 1.0);
        fermer(s, v);
    }
}

static void avec_une_garde_propre_un_saut_reste_ecarte_a_la_seconde(void)
{
    /* La garde de 10 cm ne vaut que pour une dérive : le saut de 17 cm de la base centrale à 1 200 s, vu comme un pas
     * brusque, reste jugé aux seuils des réglages et la base est écartée à l'époque même. */
    vp_scene *s = scene(VP_SC_BASE_SAUTE, 1300.0, 2);
    vp_veille *v = s ? veille_de(s, nullptr) : nullptr;
    VERIFIER(s && v);
    if (v) vp_veille_seuils_base(v, 0, 0.30, 0.30);
    size_t ecartee_a = SIZE_MAX;
    vp_cause cause = VP_CAUSE_AUCUNE;
    for (size_t k = 0; s && v && k < s->n; k++) {
        VERIFIER(epoque(v, s, k) == GC_OK);
        size_t n;
        const vp_evenement *ev = vp_veille_evenements(v, &n);
        for (size_t q = 0; q < n; q++)
            if (ev[q].kind == VP_EV_BASE_ECARTEE && ev[q].base == 0 && ecartee_a == SIZE_MAX) {
                ecartee_a = k;
                cause = ev[q].cause;
            }
    }
    VERIFIER(ecartee_a >= 1200 && ecartee_a <= 1202 && cause == VP_CAUSE_PAS);
    fermer(s, v);
}

/* Scène dont la base centrale bouge sur un seul axe (1 est, 2 nord, 3 haut). */
static vp_scene *scene_axe(vp_scenario sc, double duree_s, uint64_t graine, double facteur, int direction)
{
    vp_reglages_scene r = {.scenario = sc, .maille_km = 60.0, .graine = graine, .chauffe_s = 0.0, .duree_s = duree_s,
                           .distances_km = {5.0}, .n_rovers = 1, .facteur = facteur, .direction = direction};
    vp_scene *s = malloc(sizeof *s);
    if (s && vp_scene_creer(&r, s) != GC_OK) {
        free(s);
        s = nullptr;
    }
    return s;
}

static void un_saut_en_hauteur_seule_est_vu_une_derive_en_hauteur_ne_l_est_pas_a_temps(void)
{
    /* Saut de 8,8 cm vers le haut à 1 200 s : écarté à la seconde, lu en hauteur. */
    vp_scene *s = scene_axe(VP_SC_BASE_SAUTE, 1260.0, 2, 0.5, 3);
    vp_veille *v = s ? veille_de(s, nullptr) : nullptr;
    VERIFIER(s && v);
    size_t ecartee_a = SIZE_MAX;
    double enu[3] = {0.0, 0.0, 0.0};
    for (size_t k = 0; s && v && k < s->n; k++) {
        VERIFIER(epoque(v, s, k) == GC_OK);
        size_t n;
        const vp_evenement *ev = vp_veille_evenements(v, &n);
        for (size_t q = 0; q < n; q++)
            if (ev[q].kind == VP_EV_BASE_ECARTEE && ev[q].base == 0 && ecartee_a == SIZE_MAX) {
                ecartee_a = k;
                memcpy(enu, ev[q].enu, sizeof enu);
            }
        for (size_t b = 1; b < VP_N_BASES; b++) VERIFIER(!vp_veille_ecartee(v, b));
    }
    VERIFIER(ecartee_a == 1200);
    VERIFIER(hypot(enu[0], enu[1]) < 0.02 && fabs(enu[2] - 0.0878) < 0.03);
    fermer(s, v);

    /* Limite connue, gardée ici pour qu'un progrès se voie : une dérive de 12 mm/min en hauteur
     * seule (à partir de 600 s) n'est pas vue avant 10 cm (1 100 s) : le filtre la range dans
     * l'écart troposphérique. Aucune base immobile n'est écartée pour autant. */
    s = scene_axe(VP_SC_DERIVE, 1100.0, 3, 4.0, 3);
    v = s ? veille_de(s, nullptr) : nullptr;
    VERIFIER(s && v);
    for (size_t k = 0; s && v && k < s->n; k++) {
        VERIFIER(epoque(v, s, k) == GC_OK);
        for (size_t b = 1; b < VP_N_BASES; b++) VERIFIER(!vp_veille_ecartee(v, b));
    }
    VERIFIER(s && v && !vp_veille_ecartee(v, 0));
    /* L'écart troposphérique de la base, lui, a bougé : c'est là que part la hauteur. */
    double var;
    VERIFIER(s && v && vp_veille_variation_zwd(v, 0, &var) && fabs(var) > 0.005);
    fermer(s, v);
}

static void une_derive_rapide_est_vue_et_l_anticipation_la_voit_plus_tot(void)
{
    /* Dérive de 30 mm/min (dix fois le scénario) à partir de 600 s : 5 cm à 700 s, 7 cm à 740 s.
     * Réglage par défaut : le filtre traîne, la base est écartée vers 5 à 7 cm. Avec
     * l'anticipation par la vitesse (non retenue par défaut : elle écarte à tort une base sous
     * fort multitrajet), elle l'est plus tôt. */
    vp_scene *s = scene_avec(VP_SC_DERIVE, 800.0, 2, 10.0);
    vp_reglages_veille avec;
    vp_reglages_veille_defaut(&avec);
    avec.base_plan_anticipe_m = 0.035;
    vp_veille *v = s ? veille_de(s, nullptr) : nullptr, *va = s ? veille_de(s, &avec) : nullptr;
    VERIFIER(s && v && va);
    size_t ecartee_a = SIZE_MAX, anticipee_a = SIZE_MAX;
    for (size_t k = 0; s && v && va && k < s->n; k++) {
        VERIFIER(epoque(v, s, k) == GC_OK && epoque(va, s, k) == GC_OK);
        if (ecartee_a == SIZE_MAX && vp_veille_ecartee(v, 0)) ecartee_a = k;
        if (anticipee_a == SIZE_MAX && vp_veille_ecartee(va, 0)) anticipee_a = k;
        for (size_t b = 1; b < VP_N_BASES; b++) VERIFIER(!vp_veille_ecartee(v, b) && !vp_veille_ecartee(va, b));
    }
    VERIFIER(ecartee_a > 630 && ecartee_a < 750);     /* après 1,5 cm, avant 7,5 cm */
    VERIFIER(anticipee_a > 630 && anticipee_a < 710); /* avant 5,5 cm */
    VERIFIER(anticipee_a <= ecartee_a);
    vp_veille_liberer(va);
    fermer(s, v);
}

static void un_saut_sans_drapeau_est_marque_sur_le_bon_signal(void)
{
    /* À 700 s, un cycle de plus sur la bande 2 du satellite GPS le plus haut de la base centrale. */
    vp_scene *s = scene(VP_SC_SAUT_SIGNAL, 800.0, 1);
    /* Sans la réparation : le saut est marqué (avec elle, il est réparé : essai plus bas). */
    vp_reglages_veille sans_reparation;
    vp_reglages_veille_defaut(&sans_reparation);
    sans_reparation.reparer_sauts = false;
    vp_veille *v = s ? veille_de(s, &sans_reparation) : nullptr;
    VERIFIER(s && v);
    size_t sauts = 0;
    for (size_t k = 0; s && v && k < s->n; k++) {
        VERIFIER(epoque(v, s, k) == GC_OK);
        size_t n;
        const vp_evenement *ev = vp_veille_evenements(v, &n);
        for (size_t q = 0; q < n; q++) {
            VERIFIER(ev[q].kind == VP_EV_SAUT && ev[q].base == 0 && ev[q].bande == 2 && ev[q].sat.sys == GC_GPS && k == 700);
            /* Un cycle de L2 : 24 cm. */
            VERIFIER(fabs(fabs(ev[q].valeur_m) - 0.244) < 0.03);
            if (ev[q].kind != VP_EV_SAUT || k != 700) continue;
            sauts++;
            /* Les mesures propres portent le drapeau sur ce signal, et sur lui seul. */
            const ge_epoch_obs *propre = vp_veille_propre(v, 0), *brut = vp_scene_base(s, 0, k);
            VERIFIER(propre && brut);
            size_t drapeaux = 0;
            for (size_t i = 0; propre && i < propre->n_sats; i++)
                for (size_t z = 0; z < propre->sats[i].n_signals; z++) {
                    const ge_obs_signal *sg = &propre->sats[i].signals[z];
                    if (!sg->slip) continue;
                    drapeaux++;
                    VERIFIER(propre->sats[i].sat.prn == ev[q].sat.prn && propre->sats[i].sat.sys == GC_GPS && sg->sig.band == 2);
                    VERIFIER(!sg->has_lock || sg->lock_ms == 0);
                }
            VERIFIER(drapeaux == 1);
            for (size_t i = 0; brut && i < brut->n_sats; i++)
                for (size_t z = 0; z < brut->sats[i].n_signals; z++) VERIFIER(!brut->sats[i].signals[z].slip);
        }
        for (size_t b = 0; b < VP_N_BASES; b++) VERIFIER(!vp_veille_ecartee(v, b));
    }
    VERIFIER(sauts == 1);
    VERIFIER(s && v && vp_veille_n_quarantaines(v) == 0);
    fermer(s, v);
}

static void un_signal_qui_glisse_est_mis_en_quarantaine_puis_libere(void)
{
    /* Bande 1 d'un satellite GPS de la base centrale : +0,5 mm/s à partir de 800 s jusqu'à 8 cm,
     * retour à zéro de 2 000 à 2 160 s. Puis bande 7 d'un satellite Galileo : +0,3 mm/s à partir
     * de 2 400 s jusqu'à 6 cm, sans retour. */
    vp_scene *s = scene(VP_SC_SIGNAL_FAUX, 2380.0 + 400.0, 1);
    /* Ici la quarantaine retire la seule bande fautive (réglage) ; les deux autres façons sont
     * essayées plus bas. */
    vp_reglages_veille bande;
    vp_reglages_veille_defaut(&bande);
    bande.retirer_quarantaines = true;
    bande.quarantaine_satellite = false;
    vp_veille *v = s ? veille_de(s, &bande) : nullptr;
    VERIFIER(s && v);
    size_t entree = SIZE_MAX, sortie = SIZE_MAX, entree_gal = SIZE_MAX;
    gc_sat sat = {0}, sat_gal = {0};
    for (size_t k = 0; s && v && k < s->n; k++) {
        VERIFIER(epoque(v, s, k) == GC_OK);
        size_t n;
        const vp_evenement *ev = vp_veille_evenements(v, &n);
        for (size_t q = 0; q < n; q++) {
            if (ev[q].sat.sys == GC_GALILEO) {
                /* La seconde faute : la bonne bande (7, pas la 1 ni la 5), une seule entrée. */
                VERIFIER(ev[q].kind == VP_EV_QUARANTAINE && ev[q].base == 0 && ev[q].bande == 7 && entree_gal == SIZE_MAX);
                entree_gal = k;
                sat_gal = ev[q].sat;
                continue;
            }
            VERIFIER(ev[q].base == 0 && ev[q].bande == 1 && ev[q].sat.sys == GC_GPS);
            VERIFIER(ev[q].kind == VP_EV_QUARANTAINE || ev[q].kind == VP_EV_LIBERE);
            if (ev[q].kind == VP_EV_QUARANTAINE && entree == SIZE_MAX) {
                entree = k;
                sat = ev[q].sat;
                VERIFIER(ev[q].cause == VP_CAUSE_BIAIS);
            }
            if (ev[q].kind == VP_EV_LIBERE) sortie = k;
        }
        if (entree != SIZE_MAX && sortie == SIZE_MAX) {
            /* En quarantaine : le signal ne sort plus, les autres bandes du satellite restent. */
            VERIFIER(vp_veille_quarantaine(v, 0, sat, 1) && !vp_veille_quarantaine(v, 0, sat, 2) &&
                     !vp_veille_quarantaine(v, 1, sat, 1));
            const ge_epoch_obs *propre = vp_veille_propre(v, 0);
            const ge_sat_obs *so = propre ? ge_epoch_obs_sat(propre, sat) : nullptr;
            VERIFIER(so != nullptr);
            bool bande1 = false, bande2 = false;
            for (size_t z = 0; so && z < so->n_signals; z++) {
                if (so->signals[z].sig.band == 1) bande1 = true;
                if (so->signals[z].sig.band == 2) bande2 = true;
            }
            VERIFIER(!bande1 && bande2);
        }
        for (size_t b = 0; b < VP_N_BASES; b++) VERIFIER(!vp_veille_ecartee(v, b));
    }
    /* Entrée avant que le biais atteigne 3 cm (860 s). Sortie 600 s (durée stable réglée) après
     * la dernière époque en faute, qui tombe entre 2 100 s (biais encore de 3 cm) et 2 160 s
     * (biais nul). */
    VERIFIER(entree > 800 && entree <= 860);
    VERIFIER(sortie != SIZE_MAX && sortie >= 2100 + 600 && sortie <= 2160 + 600 + 10);
    /* Galileo : entrée avant 4 cm de biais (2 400 + 133 s) ; ce signal reste seul en quarantaine. */
    VERIFIER(entree_gal > 2400 && entree_gal <= 2533);
    VERIFIER(s && v && vp_veille_n_quarantaines(v) == 1 && vp_veille_quarantaine(v, 0, sat_gal, 7) &&
             !vp_veille_quarantaine(v, 0, sat_gal, 1));
    fermer(s, v);
}

/* Copie modifiable des mesures d'une base. */
static ge_epoch_obs *base_modifiable(vp_scene *s, size_t b, size_t k) { return &s->run.receivers[b].obs[k]; }

static bool a_le_signal(const ge_epoch_obs *e, gc_sat sat, uint8_t bande)
{
    const ge_sat_obs *so = e ? ge_epoch_obs_sat(e, sat) : nullptr;
    for (size_t z = 0; so && z < so->n_signals; z++)
        if (so->signals[z].sig.band == bande) return true;
    return false;
}

static void une_quarantaine_s_annonce_retire_la_bande_ou_retire_le_satellite(void)
{
    /* La même faute (bande 1 d'un satellite GPS de la base centrale, dès 800 s), vue par trois
     * veilles réglées différemment : elles entrent en quarantaine à la même époque, et ne
     * diffèrent que par ce qu'elles laissent sortir. */
    vp_scene *s = scene(VP_SC_SIGNAL_FAUX, 900.0, 1);
    vp_reglages_veille r[3];
    for (int q = 0; q < 3; q++) vp_reglages_veille_defaut(&r[q]);
    r[0].retirer_quarantaines = false;                                  /* annoncer seulement */
    r[1].retirer_quarantaines = true, r[1].quarantaine_satellite = false; /* retirer la bande */
    r[2].retirer_quarantaines = true, r[2].quarantaine_satellite = true;  /* retirer le satellite */
    vp_veille *v[3] = {nullptr, nullptr, nullptr};
    for (int q = 0; s && q < 3; q++) v[q] = veille_de(s, &r[q]);
    VERIFIER(s && v[0] && v[1] && v[2]);
    size_t entree[3] = {SIZE_MAX, SIZE_MAX, SIZE_MAX};
    gc_sat sat = {0};
    for (size_t k = 0; s && v[0] && v[1] && v[2] && k < s->n; k++)
        for (int q = 0; q < 3; q++) {
            VERIFIER(epoque(v[q], s, k) == GC_OK);
            size_t n;
            const vp_evenement *ev = vp_veille_evenements(v[q], &n);
            for (size_t z = 0; z < n; z++)
                if (ev[z].kind == VP_EV_QUARANTAINE && entree[q] == SIZE_MAX) {
                    entree[q] = k;
                    sat = ev[z].sat;
                    VERIFIER(ev[z].base == 0 && ev[z].bande == 1);
                }
        }
    VERIFIER(entree[0] != SIZE_MAX && entree[0] == entree[1] && entree[1] == entree[2]);
    if (s && v[0] && v[1] && v[2]) {
        for (int q = 0; q < 3; q++) VERIFIER(vp_veille_quarantaine(v[q], 0, sat, 1) && !vp_veille_ecartee(v[q], 0));
        const ge_epoch_obs *p0 = vp_veille_propre(v[0], 0), *p1 = vp_veille_propre(v[1], 0), *p2 = vp_veille_propre(v[2], 0);
        VERIFIER(a_le_signal(p0, sat, 1) && a_le_signal(p0, sat, 2));   /* tout sort */
        VERIFIER(!a_le_signal(p1, sat, 1) && a_le_signal(p1, sat, 2));  /* la bande 1 manque */
        VERIFIER(p2 && ge_epoch_obs_sat(p2, sat) == nullptr);           /* le satellite manque */
        /* Les autres satellites et les autres bases ne sont pas touchés. */
        const ge_epoch_obs *brut = vp_scene_base(s, 0, s->n - 1);
        VERIFIER(brut && p2 && p2->n_sats + 1 == brut->n_sats && p1 && p1->n_sats == brut->n_sats);
        const ge_epoch_obs *autre = vp_veille_propre(v[2], 3);
        VERIFIER(autre && a_le_signal(autre, sat, 1));
    }
    for (int q = 0; q < 3; q++) vp_veille_liberer(v[q]);
    if (s) vp_scene_liberer(s);
    free(s);
}

/* Pose sur un récepteur un Doppler cohérent avec sa phase (dérivée de la phase, de part et d'autre de chaque époque) :
 * le simulateur n'en donne pas. */
static void poser_doppler(ge_receiver_run *r)
{
    for (size_t k = 0; k < r->n; k++)
        for (size_t i = 0; i < r->obs[k].n_sats; i++) {
            ge_sat_obs *so = &r->obs[k].sats[i];
            size_t k0 = k > 0 ? k - 1 : k, k1 = k + 1 < r->n ? k + 1 : k;
            const ge_sat_obs *avant = ge_epoch_obs_sat(&r->obs[k0], so->sat), *apres = ge_epoch_obs_sat(&r->obs[k1], so->sat);
            for (size_t z = 0; z < so->n_signals; z++) {
                const ge_obs_signal *a = avant ? ge_sat_obs_signal(avant, so->signals[z].sig) : nullptr;
                const ge_obs_signal *c = apres ? ge_sat_obs_signal(apres, so->signals[z].sig) : nullptr;
                if (!a || !c || k1 == k0) continue;
                so->signals[z].has_doppler = true;
                so->signals[z].doppler = -(c->phase - a->phase) / (double)(k1 - k0);
            }
        }
}

static void le_doppler_voit_un_saut_que_le_reste_ne_voit_pas(void)
{
    vp_scene *s = scene(VP_SC_CALME, 90.0, 4);
    VERIFIER(s != nullptr);
    if (!s) return;
    /* Le simulateur ne donne pas de Doppler : on en pose un cohérent avec la phase sur la base 3. */
    ge_receiver_run *r = &s->run.receivers[3];
    poser_doppler(r);
    /* À 60 s, toutes les bandes d'un satellite haut avancent d'un mètre : la combinaison sans
     * géométrie ne bouge pas, le code non plus, mais la phase ne suit plus son Doppler. */
    gc_sat cible = {0};
    double el = -1.0;
    for (size_t i = 0; i < r->truth[60].n_sats; i++)
        if (r->truth[60].sats[i].el > el) {
            el = r->truth[60].sats[i].el;
            cible = r->truth[60].sats[i].sat;
        }
    for (size_t k = 60; k < r->n; k++) {
        ge_epoch_obs *e = base_modifiable(s, 3, k);
        for (size_t i = 0; i < e->n_sats; i++)
            if (e->sats[i].sat.sys == cible.sys && e->sats[i].sat.prn == cible.prn)
                for (size_t z = 0; z < e->sats[i].n_signals; z++) {
                    double f;
                    if (gc_frequency(cible.sys, e->sats[i].signals[z].sig.band, false, 0, &f) == GC_OK)
                        e->sats[i].signals[z].phase += 1.0 * f / GC_C;
                }
    }
    vp_veille *v = veille_de(s, nullptr);
    VERIFIER(v != nullptr);
    size_t doppler = 0, autres = 0;
    for (size_t k = 0; v && k < s->n; k++) {
        VERIFIER(epoque(v, s, k) == GC_OK);
        size_t n;
        const vp_evenement *ev = vp_veille_evenements(v, &n);
        for (size_t q = 0; q < n; q++) {
            if (ev[q].kind == VP_EV_SAUT && ev[q].cause == VP_CAUSE_SOURCE_DOPPLER && ev[q].base == 3 && k == 60 &&
                ev[q].sat.sys == cible.sys && ev[q].sat.prn == cible.prn)
                doppler++;
            else
                autres++;
        }
    }
    VERIFIER(doppler >= 2 && autres == 0); /* au moins deux bandes du satellite, rien d'autre */
    fermer(s, v);
}

/* Le `rang`-ième satellite le plus haut d'une constellation, vu d'un récepteur à une époque. */
static gc_sat haut(const ge_receiver_run *r, size_t k, gc_constellation sys, int rang)
{
    gc_sat pris[4] = {0};
    for (int n = 0; n <= rang && n < 4; n++) {
        double el = -1.0;
        for (size_t i = 0; i < r->truth[k].n_sats; i++) {
            gc_sat c = r->truth[k].sats[i].sat;
            bool deja = false;
            for (int q = 0; q < n; q++)
                if (pris[q].sys == c.sys && pris[q].prn == c.prn) deja = true;
            if (c.sys == sys && !deja && r->truth[k].sats[i].el > el) {
                el = r->truth[k].sats[i].el;
                pris[n] = c;
            }
        }
    }
    return pris[rang < 4 ? rang : 3];
}

static const ge_obs_signal *signal_de(const ge_epoch_obs *e, gc_sat sat, uint8_t bande)
{
    for (size_t i = 0; e && i < e->n_sats; i++)
        if (e->sats[i].sat.sys == sat.sys && e->sats[i].sat.prn == sat.prn)
            for (size_t z = 0; z < e->sats[i].n_signals; z++)
                if (e->sats[i].signals[z].sig.band == bande) return &e->sats[i].signals[z];
    return nullptr;
}

/* Réparation des sauts de cycle d'une base : quatre sauts sur la base 2, d'un réseau par temps calme.
 *   100 s : +3 cycles, GPS le plus haut, bande 2, sans drapeau ;
 *   120 s : −7 cycles, Galileo le plus haut, bande 1, annoncé par le récepteur (drapeau, verrouillage à zéro) ;
 *   140 s : +1 et +2 cycles sur les deux bandes du deuxième GPS, sans drapeau ;
 *   160 s : un demi-cycle, deuxième Galileo, bande 1 : pas un entier, il ne doit pas être réparé.
 * Avec la réparation, les mesures propres retrouvent la phase qu'elles auraient eue sans saut (une scène
 * jumelle, sans les sauts, sert de vérité), sans drapeau et avec un temps de verrouillage qui ne retombe pas. */
static void un_saut_de_cycle_d_une_base_est_repare_a_l_entier_pres(void)
{
    vp_scene *s = scene(VP_SC_CALME, 220.0, 2), *jumelle = scene(VP_SC_CALME, 220.0, 2);
    VERIFIER(s && jumelle);
    if (!s || !jumelle) return;
    ge_receiver_run *r = &s->run.receivers[2];
    const gc_sat g1 = haut(r, 100, GC_GPS, 0), e1 = haut(r, 120, GC_GALILEO, 0), g2 = haut(r, 140, GC_GPS, 1), e2 = haut(r, 160, GC_GALILEO, 1);
    for (size_t k = 0; k < r->n; k++) {
        ge_epoch_obs *e = base_modifiable(s, 2, k), *j = base_modifiable(jumelle, 2, k);
        /* Le récepteur de la base 2 annonce un temps de verrouillage. */
        for (size_t i = 0; i < e->n_sats; i++)
            for (size_t z = 0; z < e->sats[i].n_signals; z++) {
                bool perdu = e->sats[i].sat.sys == e1.sys && e->sats[i].sat.prn == e1.prn && e->sats[i].signals[z].sig.band == 1 && k >= 120;
                e->sats[i].signals[z].has_lock = j->sats[i].signals[z].has_lock = true;
                e->sats[i].signals[z].lock_ms = 1000 * (uint64_t)(perdu ? k - 120 : k + 30);
                j->sats[i].signals[z].lock_ms = 1000 * (uint64_t)(k + 30);
                if (perdu && k == 120) e->sats[i].signals[z].slip = true;
            }
        if (k >= 100) vp_ajouter_cycles(e, g1, 2, 3.0);
        if (k >= 120) vp_ajouter_cycles(e, e1, 1, -7.0);
        if (k >= 140) {
            vp_ajouter_cycles(e, g2, 1, 1.0);
            vp_ajouter_cycles(e, g2, 2, 2.0);
        }
        if (k >= 160) vp_ajouter_cycles(e, e2, 1, 0.5);
    }
    for (int avec = 1; avec >= 0; avec--) {
        vp_reglages_veille rv;
        vp_reglages_veille_defaut(&rv);
        rv.reparer_sauts = avec == 1;
        vp_veille *v = veille_de(s, &rv);
        VERIFIER(v != nullptr);
        size_t repares = 0, marques = 0, drapeaux = 0, demis = 0, vus_demi = 0;
        uint64_t verrou_avant = 0;
        for (size_t k = 0; v && k < s->n; k++) {
            VERIFIER(epoque(v, s, k) == GC_OK);
            size_t n;
            const vp_evenement *ev = vp_veille_evenements(v, &n);
            for (size_t q = 0; q < n; q++) {
                VERIFIER(ev[q].base == 2);
                if (ev[q].kind == VP_EV_REPARE) {
                    repares++;
                    double f;
                    VERIFIER(gc_frequency(ev[q].sat.sys, ev[q].bande, false, 0, &f) == GC_OK);
                    double cycles = ev[q].valeur_m * f / GC_C;
                    /* Exactement les entiers posés. */
                    /* À 140 s, les deux sauts font aussi soupçonner la troisième bande du satellite : son saut vaut
                     * zéro, le drapeau est levé. */
#define VAUT(n) (fabs(cycles - (n)) < 1e-9)
                    VERIFIER((k == 100 && VAUT(3.0)) || (k == 120 && VAUT(-7.0)) ||
                             (k == 140 && ((ev[q].bande == 1 && VAUT(1.0)) || (ev[q].bande == 2 && VAUT(2.0)) || (ev[q].bande == 5 && VAUT(0.0)))));
#undef VAUT
                } else if (ev[q].kind == VP_EV_SAUT) {
                    marques++;
                } else if (ev[q].kind == VP_EV_QUARANTAINE) {
                    /* Le demi-cycle : pas un entier, le satellite sort des mesures de cette base. */
                    VERIFIER(avec && k == 160 && ev[q].cause == VP_CAUSE_DEMI_CYCLE && ev[q].sat.sys == e2.sys && ev[q].sat.prn == e2.prn && ev[q].bande == 1);
                    demis++;
                }
            }
            ge_epoch_obs tmp;
            const ge_epoch_obs *propre = vp_veille_propre(v, 2), *vrai = attendu(jumelle, 2, vp_scene_base(jumelle, 2, k), &tmp);
            VERIFIER(propre && vrai);
            for (size_t i = 0; propre && i < propre->n_sats; i++)
                for (size_t z = 0; z < propre->sats[i].n_signals; z++) {
                    const ge_obs_signal *sg = &propre->sats[i].signals[z];
                    const ge_obs_signal *sv = signal_de(vrai, propre->sats[i].sat, sg->sig.band);
                    VERIFIER(sv != nullptr);
                    if (!sv) continue;
                    bool demi = propre->sats[i].sat.sys == e2.sys && propre->sats[i].sat.prn == e2.prn && sg->sig.band == 1 && k >= 160;
                    if (propre->sats[i].sat.sys == e2.sys && propre->sats[i].sat.prn == e2.prn && k >= 160) vus_demi++;
                    if (sg->slip) drapeaux++;
                    if (avec && !demi) {
                        /* La phase sans saut, au bit près ; aucun drapeau ; le verrouillage de la vérité. */
                        VERIFIER(sg->phase == sv->phase && !sg->slip);
                        VERIFIER(sg->has_lock && sg->lock_ms == sv->lock_ms);
                    }
                    if (demi) {
                        VERIFIER(sg->phase == sv->phase + 0.5);
                        VERIFIER(sg->slip == (k == 160));
                    }
                    if (propre->sats[i].sat.sys == e1.sys && propre->sats[i].sat.prn == e1.prn && sg->sig.band == 1) {
                        /* Le signal annoncé perdu à 120 s : réparé, son verrouillage ne retombe pas ; sinon il retombe. */
                        if (k == 120) VERIFIER(avec ? sg->lock_ms > verrou_avant : sg->lock_ms < verrou_avant);
                        verrou_avant = sg->lock_ms;
                    }
                }
            ge_epoch_obs_free(&tmp);
            for (size_t b = 0; b < VP_N_BASES; b++) VERIFIER(!vp_veille_ecartee(v, b));
        }
        uint64_t n_rep = 99, n_laisses = 99;
        vp_veille_reparations(v, 2, &n_rep, &n_laisses);
        if (avec) {
            /* Quatre sauts réparés et un drapeau levé sans saut ; le demi-cycle n'est pas réparé : son satellite
             * n'est plus dans les mesures propres de la base (aucun drapeau n'en sort donc). */
            VERIFIER(repares == 5 && n_rep == 5 && n_laisses >= 1 && drapeaux == 0 && demis == 1 && vus_demi == 0);
        } else {
            /* Sans la réparation : rien n'est réparé, les sauts sont marqués comme avant. */
            VERIFIER(repares == 0 && n_rep == 0 && marques >= 4 && drapeaux >= 5 && demis == 0 && vus_demi > 0);
        }
        vp_veille_liberer(v);
    }
    fermer(s, nullptr);
    fermer(jumelle, nullptr);
}

/* Une époque où la base `muette` se tait (SIZE_MAX : aucune). */
static int epoque_sans(vp_veille *v, const vp_scene *s, size_t k, size_t muette)
{
    const ge_epoch_obs *obs[VP_N_BASES];
    for (size_t q = 0; q < VP_N_BASES; q++) obs[q] = q == muette ? nullptr : vp_scene_base(s, q, k);
    return vp_veille_epoque(v, s->run.receivers[0].truth[k].t, obs, VP_N_BASES, &s->run.nav);
}

static void une_base_qui_se_tait_ne_garde_rien_de_l_epoque_precedente(void)
{
    vp_scene *s = scene(VP_SC_CALME, 660.0, 1);
    vp_veille *v = s ? veille_de(s, nullptr) : nullptr;
    VERIFIER(s && v);
    for (size_t k = 0; s && v && k < s->n; k++) {
        VERIFIER(epoque_sans(v, s, k, k >= 650 ? 2 : SIZE_MAX) == GC_OK);
        if (k < 640) continue;
        vp_td_base td;
        double var;
        VERIFIER(vp_veille_td(v, 2, &td) == (k < 650));
        VERIFIER(vp_veille_variation_zwd(v, 2, &var) == (k < 650));
        VERIFIER(vp_veille_td(v, 1, &td) && vp_veille_variation_zwd(v, 1, &var));
    }
    fermer(s, v);
}

/* `sauts_max` : de 1 à 4 ; 0, ou plus de 4, se comprend comme 4 (constat : le comportement n'a pas changé). */
static void le_nombre_de_sauts_repetes_va_de_un_a_quatre(void)
{
    static const uint32_t regles[4] = {2, 4, 0, 9};
    static const size_t attendus[4] = {2, 4, 4, 4};
    for (int c = 0; c < 4; c++) {
        vp_scene *s = scene(VP_SC_CALME, 100.0, 1);
        vp_reglages_veille r;
        vp_reglages_veille_defaut(&r);
        r.sauts_max = regles[c];
        r.reparer_sauts = false;
        vp_veille *v = s ? veille_de(s, &r) : nullptr;
        VERIFIER(s && v);
        gc_sat sat = s ? haut(&s->run.receivers[2], 60, GC_GPS, 0) : (gc_sat){0};
        size_t sauts = 0, quarantaine = 0;
        for (size_t k = 0; s && v && k < s->n; k++) {
            /* Un saut annoncé toutes les 5 s à partir de 40 s, six fois. */
            if (k >= 40 && k <= 65 && k % 5 == 0) {
                ge_epoch_obs *e = base_modifiable(s, 2, k);
                for (size_t i = 0; i < e->n_sats; i++)
                    for (size_t z = 0; gc_sat_cmp(e->sats[i].sat, sat) == 0 && z < e->sats[i].n_signals; z++)
                        if (e->sats[i].signals[z].sig.band == 1) e->sats[i].signals[z].slip = true;
                sauts++;
            }
            VERIFIER(epoque(v, s, k) == GC_OK);
            if (!quarantaine && vp_veille_quarantaine(v, 2, sat, 1)) quarantaine = sauts;
        }
        VERIFIER(quarantaine == attendus[c]);
        fermer(s, v);
    }
}

/* L'édition de liens de cet essai fait passer ici chaque realloc (voir le Makefile). `sans_place` : la veille ne peut
 * plus agrandir sa liste d'événements (les autres demandes sont accordées). */
void *__real_realloc(void *p, size_t n);
void *__wrap_realloc(void *p, size_t n);
static bool sans_place;
static size_t refusees;
void *__wrap_realloc(void *p, size_t n)
{
    if (sans_place && n >= 512 * sizeof(vp_evenement) && n % (512 * sizeof(vp_evenement)) == 0) {
        refusees++;
        return nullptr;
    }
    return __real_realloc(p, n);
}

/* Les valeurs de « rejets_en_cours » de l'état : une par base, puis celle de la racine (-1 : null). */
static size_t lire_en_cours(const vp_telemetrie *t, long *valeurs, size_t cap, long *perdus)
{
    static const char cle[] = "\"rejets_en_cours\":", cle_perdus[] = "\"evenements_perdus\":";
    char *j = nullptr;
    size_t n = 0, len = 0;
    if (vp_telemetrie_json(t, 0.0, &j, &len) != GC_OK) return 0;
    for (const char *p = j; (p = strstr(p, cle)) != nullptr && n < cap; n++) {
        p += sizeof cle - 1;
        valeurs[n] = strncmp(p, "null", 4) == 0 ? -1 : strtol(p, nullptr, 10);
    }
    const char *p = strstr(j, cle_perdus);
    *perdus = p ? strtol(p + sizeof cle_perdus - 1, nullptr, 10) : -1;
    free(j);
    return n;
}

/* De la veille au fichier d'état : avec `sauts_max` à 1, un saut annoncé sur tous les signaux de toutes les bases les met
 * en quarantaine à la même époque, et ils en sortent ensemble. Le compte de l'état est celui de la veille à chaque époque. Au second
 * tour, la mémoire est refusée : la veille décide pareil, et l'état dit qu'il ne sait plus. */
static void plus_de_256_evenements_en_une_epoque_se_comptent_tous_ou_se_disent_perdus(void)
{
    static const vp_tele_base noms[VP_N_BASES] = {{"BAS0", 10.0, 20.0}, {"BAS1", 10.1, 20.0}, {"BAS2", 10.2, 20.0}, {"BAS3", 10.3, 20.0},
                                                  {"BAS4", 10.4, 20.0}, {"BAS5", 10.5, 20.0}, {"BAS6", 10.6, 20.0}};
    size_t decisions[2][60] = {{0}};
    for (int tour = 0; tour < 2; tour++) {
        vp_scene *s = scene(VP_SC_CALME, 60.0, 1);
        vp_reglages_veille r;
        vp_reglages_veille_defaut(&r);
        r.sauts_max = 1;
        r.reparer_sauts = false;
        r.sortie_s = 20.0;
        vp_veille *v = s ? veille_de(s, &r) : nullptr;
        vp_telemetrie *t = nullptr;
        FILE *journal = tmpfile();
        VERIFIER(s && v && journal && vp_telemetrie_creer(noms, VP_N_BASES, 1.0, journal, &t) == GC_OK);
        size_t entrees = 0, sorties = 0;
        long annonces = 0;
        refusees = 0;
        for (size_t k = 0; s && v && t && k < s->n && k < 60; k++) {
            for (size_t b = 0; b < VP_N_BASES && k == 5; b++) {
                ge_epoch_obs *o = base_modifiable(s, b, k);
                for (size_t i = 0; i < o->n_sats; i++)
                    for (size_t z = 0; z < o->sats[i].n_signals; z++) o->sats[i].signals[z].slip = true;
            }
            sans_place = tour == 1;
            VERIFIER(epoque(v, s, k) == GC_OK);
            sans_place = false;
            size_t n = 0, e = 0, l = 0;
            const vp_evenement *ev = vp_veille_evenements(v, &n);
            for (size_t q = 0; q < n; q++) {
                if (ev[q].kind == VP_EV_QUARANTAINE) e++;
                if (ev[q].kind == VP_EV_LIBERE) l++;
                if (ev[q].kind == VP_EV_PERDUS) {
                    VERIFIER(q == n - 1 && n == 256);
                    annonces += (long)ev[q].valeur_m;
                }
            }
            if (e > entrees) entrees = e;
            if (l > sorties) sorties = l;
            vp_telemetrie_epoque(t, s->run.receivers[0].truth[k].t);
            VERIFIER(vp_telemetrie_veille(t, ev, n) == GC_OK);
            decisions[tour][k] = vp_veille_n_quarantaines(v);
            long en_cours[VP_N_BASES + 2], perdus = 0, somme = 0;
            VERIFIER(lire_en_cours(t, en_cours, VP_N_BASES + 2, &perdus) == VP_N_BASES + 1);
            for (size_t q = 0; q < VP_N_BASES; q++) somme += en_cours[q];
            if (tour == 0) {
                VERIFIER(perdus == 0 && somme == (long)decisions[0][k] && en_cours[VP_N_BASES] == somme);
            } else {
                VERIFIER((annonces > 0) == (k >= 5) && perdus == annonces);
                if (k >= 5) VERIFIER(somme == -VP_N_BASES && en_cours[VP_N_BASES] == -1);
                VERIFIER(decisions[1][k] == decisions[0][k]);
            }
        }
        if (tour == 0) {
            printf("      en une époque : %zu entrées en quarantaine, puis %zu sorties\n", entrees, sorties);
            VERIFIER(entrees > 256 && sorties > 256 && refusees == 0);
        } else {
            VERIFIER(refusees > 0);
        }
        if (journal) {
            char ligne[400];
            size_t dites = 0;
            rewind(journal);
            while (fgets(ligne, sizeof ligne, journal))
                if (strstr(ligne, "\"ev\":\"evenements_perdus\",\"nombre\":")) dites++;
            VERIFIER(tour == 0 ? dites == 0 : dites >= 1);
            fclose(journal);
        }
        vp_telemetrie_liberer(t);
        fermer(s, v);
    }
}

static void un_signal_bien_plus_faible_que_chez_les_voisines_est_mis_en_quarantaine(void)
{
    vp_scene *s = scene(VP_SC_CALME, 60.0, 5);
    VERIFIER(s != nullptr);
    if (!s) return;
    /* La base 5 reçoit tout 6 dB plus bas (autre récepteur) : ce n'est pas une faute. La base 2
     * perd 15 dB sur la bande 1 d'un seul satellite à partir de 20 s : c'en est une. */
    gc_sat cible = s->run.receivers[2].obs[20].sats[2].sat;
    for (size_t k = 0; k < s->n; k++) {
        ge_epoch_obs *e5 = base_modifiable(s, 5, k), *e2 = base_modifiable(s, 2, k);
        for (size_t i = 0; i < e5->n_sats; i++)
            for (size_t z = 0; z < e5->sats[i].n_signals; z++) e5->sats[i].signals[z].cnr -= 6.0;
        if (k < 20) continue;
        for (size_t i = 0; i < e2->n_sats; i++)
            if (e2->sats[i].sat.sys == cible.sys && e2->sats[i].sat.prn == cible.prn)
                for (size_t z = 0; z < e2->sats[i].n_signals; z++)
                    if (e2->sats[i].signals[z].sig.band == 1) e2->sats[i].signals[z].cnr -= 15.0;
    }
    vp_veille *v = veille_de(s, nullptr);
    VERIFIER(v != nullptr);
    size_t entree = SIZE_MAX, autres = 0;
    for (size_t k = 0; v && k < s->n; k++) {
        VERIFIER(epoque(v, s, k) == GC_OK);
        size_t n;
        const vp_evenement *ev = vp_veille_evenements(v, &n);
        for (size_t q = 0; q < n; q++) {
            if (ev[q].kind == VP_EV_QUARANTAINE && ev[q].cause == VP_CAUSE_CNR && ev[q].base == 2 && ev[q].bande == 1 &&
                ev[q].sat.sys == cible.sys && ev[q].sat.prn == cible.prn)
                entree = k;
            else
                autres++;
        }
    }
    /* Dix secondes de signal faible : entrée vers 30 s. */
    VERIFIER(entree >= 29 && entree <= 31 && autres == 0);
    VERIFIER(v && vp_veille_quarantaine(v, 2, cible, 1) && vp_veille_n_quarantaines(v) == 1);
    fermer(s, v);
}

static void les_arguments_invalides_sont_refuses(void)
{
    vp_reglages_veille r;
    vp_reglages_veille_defaut(&r);
    double pos[2][3] = {{4.6e6, 1.0e5, 4.4e6}, {4.6e6, 1.3e5, 4.4e6}};
    const size_t bon[1][2] = {{0, 1}}, boucle[1][2] = {{1, 1}}, hors[1][2] = {{0, 2}};
    vp_veille *v = nullptr;
    VERIFIER(vp_veille_creer(nullptr, &r, (const double (*)[3])pos, 2, bon, 1) == GC_ERR_NULL);
    VERIFIER(vp_veille_creer(&v, nullptr, (const double (*)[3])pos, 2, bon, 1) == GC_ERR_NULL);
    VERIFIER(vp_veille_creer(&v, &r, (const double (*)[3])pos, 0, bon, 0) == GC_ERR_ARG);
    VERIFIER(vp_veille_creer(&v, &r, (const double (*)[3])pos, 2, boucle, 1) == GC_ERR_ARG);
    VERIFIER(vp_veille_creer(&v, &r, (const double (*)[3])pos, 2, hors, 1) == GC_ERR_ARG);
    VERIFIER(vp_veille_creer(&v, &r, (const double (*)[3])pos, VP_V_MAX_BASES + 1, bon, 1) == GC_ERR_ARG);
    VERIFIER(vp_veille_creer(&v, &r, (const double (*)[3])pos, 2, bon, 1) == GC_OK && v != nullptr);
    /* Sans aucune mesure : rien à dire, rien d'écarté. */
    ge_nav_store nav = {0};
    const ge_epoch_obs *obs[2] = {nullptr, nullptr};
    VERIFIER(vp_veille_epoque(v, ge_epoch_new(1400000000, 0.0), obs, 2, &nav) == GC_OK);
    VERIFIER(vp_veille_epoque(v, ge_epoch_new(1400000001, 0.0), obs, 2, nullptr) == GC_ERR_NULL);
    size_t n = 7;
    VERIFIER(vp_veille_evenements(v, &n) != nullptr && n == 0);
    double enu[3];
    VERIFIER(!vp_veille_ecartee(v, 0) && !vp_veille_ecartee(v, 9) && !vp_veille_deplacement(v, 0, enu));
    VERIFIER(vp_veille_propre(v, 0) == nullptr && vp_veille_propre(v, 9) == nullptr);
    VERIFIER(strcmp(vp_cause_nom(VP_CAUSE_BIAIS), "biais lent") == 0 && strcmp(vp_cause_nom((vp_cause)99), "?") == 0);
    vp_veille_liberer(v);
    vp_veille_liberer(nullptr);
}

/* ---- Base à horloge libre : ce que la veille rend, contre une valeur calculée à la main ------------------------
 * Relecture indépendante du 07/12/2026 (points 2 et 4). La référence n'appelle pas le code de la correction : la
 * vitesse radiale est prise dans la vérité du simulateur (différence des distances vraies aux époques voisines), et la
 * mesure rendue doit valoir la mesure brute plus (vitesse − c) × écart, l'écart étant celui que la veille annonce
 * (lui-même comparé à l'horloge vraie). */

static bool vitesse_vraie(const ge_receiver_run *rr, size_t k, gc_sat sat, double *v)
{
    if (k == 0 || k + 1 >= rr->n) return false;
    double r[2];
    for (int z = 0; z < 2; z++) {
        const ge_epoch_truth *t = &rr->truth[z == 0 ? k - 1 : k + 1];
        bool vu = false;
        for (size_t i = 0; i < t->n_sats; i++)
            if (gc_sat_cmp(t->sats[i].sat, sat) == 0) {
                r[z] = t->sats[i].range + t->sats[i].sat_clock;
                vu = true;
            }
        if (!vu) return false;
    }
    *v = (r[1] - r[0]) / 2.0;
    return isfinite(*v);
}

/* Joue la veille sur la scène, la base `base` muette de `muet_de` à `muet_a` (exclus) ; contrôle à l'époque `k`. */
static void controler_a_la_main(double horloge_s, size_t muet_de, size_t muet_a, size_t k, const char *nom)
{
    vp_reglages_scene r = {.scenario = VP_SC_CALME, .maille_km = 30.0, .graine = 1, .chauffe_s = 0.0, .duree_s = 160.0,
                           .distances_km = {5.0}, .n_rovers = 1, .horloge_base = 4, .horloge_s = horloge_s};
    const size_t base = 3;
    vp_scene *s = malloc(sizeof *s);
    VERIFIER(s && vp_scene_creer(&r, s) == GC_OK);
    vp_veille *v = s ? veille_de(s, nullptr) : nullptr;
    VERIFIER(v != nullptr);
    for (size_t j = 0; v && j <= k; j++) {
        const ge_epoch_obs *obs[VP_N_BASES];
        for (size_t q = 0; q < VP_N_BASES; q++) obs[q] = vp_scene_base(s, q, j);
        if (j >= muet_de && j < muet_a) obs[base] = nullptr;
        VERIFIER(vp_veille_epoque(v, s->run.receivers[0].truth[j].t, obs, VP_N_BASES, &s->run.nav) == GC_OK);
    }
    if (s && v) {
        const ge_receiver_run *rr = &s->run.receivers[base];
        bool ramenee = false;
        double d = vp_veille_horloge(v, base, &ramenee);
        const ge_epoch_obs *brut = vp_scene_base(s, base, k), *propre = vp_veille_propre(v, base);
        VERIFIER(ramenee && fabs(d - rr->truth[k].clock_s) < 2.0e-6 && propre && brut);
        size_t codes = 0, phases = 0;
        double pire = 0.0;
        for (size_t i = 0; propre && brut && i < propre->n_sats; i++) {
            const ge_sat_obs *b = ge_epoch_obs_sat(brut, propre->sats[i].sat);
            double vit;
            if (!b || !vitesse_vraie(rr, k, propre->sats[i].sat, &vit)) continue;
            double attendu = (vit - GC_C) * d;
            for (size_t q = 0; q < propre->sats[i].n_signals; q++) {
                const ge_obs_signal *x = &propre->sats[i].signals[q], *y = ge_sat_obs_signal(b, x->sig);
                if (!y) continue;
                if (x->has_code) {
                    pire = fmax(pire, fabs((x->code - y->code) - attendu));
                    codes++;
                }
                double lambda;
                if (x->has_phase && gc_wavelength(propre->sats[i].sat.sys, x->sig.band, false, 0, &lambda) == GC_OK) {
                    pire = fmax(pire, fabs((x->phase - y->phase) * lambda - attendu));
                    phases++;
                }
            }
        }
        printf("  %s : écart annoncé %+.2f µs (vrai %+.2f) ; %zu codes, %zu phases ; pire écart à la valeur calculée à la main %.4f m\n", nom,
               1e6 * d, 1e6 * rr->truth[k].clock_s, codes, phases, pire);
        VERIFIER(codes >= 10 && phases >= 10 && pire < 0.001);
    }
    fermer(s, v);
}

static void une_base_a_horloge_libre_est_rendue_comme_le_calcul_a_la_main(void)
{
    controler_a_la_main(200.0e-6, SIZE_MAX, SIZE_MAX, 60, "décalage positif (+200 µs)");
    controler_a_la_main(-200.0e-6, SIZE_MAX, SIZE_MAX, 60, "décalage négatif (−200 µs)");
}

static void apres_une_longue_absence_la_premiere_epoque_rendue_est_entierement_ramenee(void)
{
    /* La base se tait de 20 à 139 s (deux minutes) ; ce que la veille rend à 140 s, sa première époque de retour. */
    controler_a_la_main(200.0e-6, 20, 140, 140, "première époque après deux minutes d'absence");
}

/* Mesuré sur le réel (docs/horloge-libre/reglage.md, 08/12/2026) : l'horloge libre d'IGNP tremble de quelques
 * centimètres d'une seconde à l'autre (écart-type 0,28 cycle en L1). Ce tremblement est dans la phase et dans le code,
 * pas dans le Doppler, que le récepteur lisse. Sur la bande 1, il dépasse le seuil du contrôle Doppler (0,5 cycle) sans
 * toucher la majorité des signaux : la veille marquait des sauts sur tous les satellites à la fois (570 sur un quart
 * d'heure d'IGNP, aucun sur CHE2 ni DHUI, bases asservies). Ici : la scène de l'essai précédent (un vrai saut d'un
 * mètre sur un satellite haut de la base 3 à 60 s), et la même horloge qui tremble de ±12 cm, posée sur le code et la
 * phase de la base 3 après le Doppler. Le vrai saut doit être vu, et aucun autre. Témoin : la correction d'horloge
 * coupée, la veille marque bien des sauts (l'essai voit le défaut). */
static size_t sauts_doppler_avec_tremblement(double seuil_s, bool *vrai_vu)
{
    vp_scene *s = scene(VP_SC_CALME, 90.0, 4);
    VERIFIER(s != nullptr);
    *vrai_vu = false;
    if (!s) return 0;
    ge_receiver_run *r = &s->run.receivers[3];
    poser_doppler(r);
    uint64_t x = 20261208;
    for (size_t k = 0; k < r->n; k++) {
        x = x * 6364136223846793005ULL + 1442695040888963407ULL;
        double tremble = 0.12 * (2.0 * (double)(x >> 11) / 9007199254740992.0 - 1.0); /* mètres, uniforme sur ±12 cm */
        ge_epoch_obs *e = base_modifiable(s, 3, k);
        for (size_t i = 0; i < e->n_sats; i++)
            for (size_t z = 0; z < e->sats[i].n_signals; z++) {
                ge_obs_signal *g = &e->sats[i].signals[z];
                double lambda;
                if (gc_wavelength(e->sats[i].sat.sys, g->sig.band, e->sats[i].has_glo_channel, e->sats[i].glo_channel, &lambda) != GC_OK) continue;
                if (g->has_code) g->code += tremble;
                if (g->has_phase) g->phase += tremble / lambda;
            }
    }
    gc_sat cible = {0};
    double el = -1.0;
    for (size_t i = 0; i < r->truth[60].n_sats; i++)
        if (r->truth[60].sats[i].el > el) {
            el = r->truth[60].sats[i].el;
            cible = r->truth[60].sats[i].sat;
        }
    for (size_t k = 60; k < r->n; k++) {
        ge_epoch_obs *e = base_modifiable(s, 3, k);
        for (size_t i = 0; i < e->n_sats; i++)
            if (e->sats[i].sat.sys == cible.sys && e->sats[i].sat.prn == cible.prn)
                for (size_t z = 0; z < e->sats[i].n_signals; z++) {
                    double f;
                    if (gc_frequency(cible.sys, e->sats[i].signals[z].sig.band, false, 0, &f) == GC_OK) e->sats[i].signals[z].phase += 1.0 * f / GC_C;
                }
    }
    vp_reglages_veille rv;
    vp_reglages_veille_defaut(&rv);
    rv.horloge_seuil_s = seuil_s;
    vp_veille *v = veille_de(s, &rv);
    VERIFIER(v != nullptr);
    size_t faux = 0, vrais = 0;
    for (size_t k = 0; v && k < s->n; k++) {
        VERIFIER(epoque(v, s, k) == GC_OK);
        size_t n;
        const vp_evenement *ev = vp_veille_evenements(v, &n);
        for (size_t q = 0; q < n; q++) {
            if (ev[q].kind != VP_EV_SAUT || ev[q].cause != VP_CAUSE_SOURCE_DOPPLER) continue;
            if (ev[q].base == 3 && k == 60 && ev[q].sat.sys == cible.sys && ev[q].sat.prn == cible.prn)
                vrais++;
            else
                faux++;
        }
    }
    *vrai_vu = vrais >= 2;
    fermer(s, v);
    return faux;
}

static void une_horloge_libre_qui_tremble_ne_fait_pas_marquer_de_faux_saut(void)
{
    bool vu_avec = false, vu_sans = false;
    size_t avec = sauts_doppler_avec_tremblement(VP_HORLOGE_SEUIL_S, &vu_avec);
    size_t sans = sauts_doppler_avec_tremblement(-1.0, &vu_sans);
    printf("  horloge qui tremble de ±12 cm : faux sauts Doppler %zu (correction coupée : %zu) ; vrai saut vu : %s\n", avec, sans,
           vu_avec ? "oui" : "non");
    VERIFIER(sans > 0);          /* témoin : l'essai voit bien le défaut */
    VERIFIER(avec == 0 && vu_avec); /* corrigé : aucun faux saut, et le vrai reste vu */
}

/* Demande du propriétaire (08/12/2026) : une seule correction d'horloge au total. La mesure rendue d'une base à
 * horloge libre vaut la mesure brute plus (vitesse − c) × écart, une fois : ni zéro fois, ni deux. Et une mesure déjà
 * ramenée, présentée de nouveau, n'est plus touchée (son écart d'horloge est sous le seuil). */
static void une_seule_correction_d_horloge_au_total(void)
{
    vp_reglages_scene rs = {.scenario = VP_SC_CALME, .maille_km = 30.0, .graine = 1, .chauffe_s = 0.0, .duree_s = 80.0,
                            .distances_km = {5.0}, .n_rovers = 1, .horloge_base = 4, .horloge_s = 200.0e-6};
    const size_t base = 3, k = 60;
    vp_scene *s = malloc(sizeof *s);
    VERIFIER(s && vp_scene_creer(&rs, s) == GC_OK);
    vp_veille *v = s ? veille_de(s, nullptr) : nullptr;
    VERIFIER(v != nullptr);
    for (size_t j = 0; v && j <= k; j++) VERIFIER(epoque(v, s, j) == GC_OK);
    if (s && v) {
        const ge_receiver_run *rr = &s->run.receivers[base];
        bool ramenee = false;
        double d = vp_veille_horloge(v, base, &ramenee);
        const ge_epoch_obs *brut = vp_scene_base(s, base, k), *propre = vp_veille_propre(v, base);
        VERIFIER(ramenee && propre && brut);
        size_t n1 = 0, n0 = 0, n2 = 0, n = 0;
        for (size_t i = 0; propre && brut && i < propre->n_sats; i++) {
            const ge_sat_obs *b = ge_epoch_obs_sat(brut, propre->sats[i].sat);
            double vit;
            if (!b || !vitesse_vraie(rr, k, propre->sats[i].sat, &vit)) continue;
            double une = (vit - GC_C) * d;
            for (size_t q = 0; q < propre->sats[i].n_signals; q++) {
                const ge_obs_signal *x = &propre->sats[i].signals[q], *y = ge_sat_obs_signal(b, x->sig);
                if (!y || !x->has_code) continue;
                double ecart = x->code - y->code;
                n++;
                n1 += fabs(ecart - une) < 0.001;
                n0 += fabs(ecart) < 0.001;
                n2 += fabs(ecart - 2.0 * une) < 0.001;
            }
        }
        double pos[3], d2 = -1.0;
        ge_geodetic_to_ecef(s->recepteurs[base].marker, pos);
        ge_epoch_obs r = {0};
        int rc = propre ? vp_horloge_ramener(propre, pos, &s->run.nav, VP_HORLOGE_SEUIL_S, &r, &d2) : GC_ERR_NULL;
        if (rc == GC_OK) ge_epoch_obs_free(&r);
        printf("  %zu codes : corrigés une fois %zu, jamais %zu, deux fois %zu ; présentée de nouveau, écart estimé %+.3f µs (%s)\n", n, n1, n0,
               n2, 1e6 * d2, rc == GC_NONE ? "pas touchée" : "touchée");
        VERIFIER(n >= 10 && n1 == n && n0 == 0 && n2 == 0);
        VERIFIER(rc == GC_NONE && fabs(d2) < VP_HORLOGE_SEUIL_S);
    }
    fermer(s, v);
}

int main(void)
{
    ESSAI(les_arguments_invalides_sont_refuses);
    ESSAI(aucune_base_immobile_n_est_ecartee_et_aucun_saut_n_est_invente);
    ESSAI(une_base_qui_saute_est_ecartee_a_la_seconde);
    ESSAI(une_base_qui_derive_est_ecartee_avant_cinq_centimetres);
    ESSAI(les_seuils_propres_a_une_base_remplacent_ceux_des_reglages_pour_elle_seule);
    ESSAI(avec_une_garde_propre_un_saut_reste_ecarte_a_la_seconde);
    ESSAI(un_saut_en_hauteur_seule_est_vu_une_derive_en_hauteur_ne_l_est_pas_a_temps);
    ESSAI(une_derive_rapide_est_vue_et_l_anticipation_la_voit_plus_tot);
    ESSAI(un_saut_sans_drapeau_est_marque_sur_le_bon_signal);
    ESSAI(un_signal_qui_glisse_est_mis_en_quarantaine_puis_libere);
    ESSAI(une_quarantaine_s_annonce_retire_la_bande_ou_retire_le_satellite);
    ESSAI(le_doppler_voit_un_saut_que_le_reste_ne_voit_pas);
    ESSAI(un_signal_bien_plus_faible_que_chez_les_voisines_est_mis_en_quarantaine);
    ESSAI(un_saut_de_cycle_d_une_base_est_repare_a_l_entier_pres);
    ESSAI(une_base_qui_se_tait_ne_garde_rien_de_l_epoque_precedente);
    ESSAI(le_nombre_de_sauts_repetes_va_de_un_a_quatre);
    ESSAI(plus_de_256_evenements_en_une_epoque_se_comptent_tous_ou_se_disent_perdus);
    ESSAI(une_base_a_horloge_libre_est_rendue_comme_le_calcul_a_la_main);
    ESSAI(apres_une_longue_absence_la_premiere_epoque_rendue_est_entierement_ramenee);
    ESSAI(une_seule_correction_d_horloge_au_total);
    ESSAI(une_horloge_libre_qui_tremble_ne_fait_pas_marquer_de_faux_saut);
    printf("%d essais, %d vérifications en échec\n", essais, echecs);
    return echecs == 0 ? 0 : 1;
}
