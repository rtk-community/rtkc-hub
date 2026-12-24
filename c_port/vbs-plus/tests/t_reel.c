/* Essais de la scène réelle (banc/vp_reel.c, banc/vp_rinex2.c) et des lecteurs gzip et « .Z » (src/vp_gz.c). */
#define _POSIX_C_SOURCE 200809L
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "gnss_codec/gc_common.h"
#include "gnss_engine/ge_eph.h"
#include "vbs_plus/vp_gz.h"
#include "vp_reel.h"
#include "vp_voies.h"

#include "t_reel_donnees.h"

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

/* Le texte des vecteurs d'essai (même générateur que le script qui les a compressés). */
static void texte_essai(uint8_t *out, size_t n)
{
    static const char alphabet[] = "ACGT \n0123456789abcdef";
    uint32_t x = 12345;
    for (size_t i = 0; i < n; i++) {
        x = (x * 1103515245u + 12345u) & 0x7fffffffu;
        out[i] = (uint8_t)alphabet[(x >> 16) % 22u];
    }
}

static void un_vecteur(const uint8_t *v, size_t nv, size_t clair, bool z)
{
    uint8_t attendu[1500], *out = nullptr;
    size_t n = 0;
    texte_essai(attendu, clair);
    int rc = z ? vp_z_lire(v, nv, 1 << 20, &out, &n) : vp_gz_lire(v, nv, 1 << 20, &out, &n);
    VERIFIER(rc == GC_OK);
    VERIFIER(n == clair);
    VERIFIER(rc == GC_OK && n == clair && memcmp(out, attendu, clair) == 0);
    VERIFIER(rc != GC_OK || out[n] == 0);
    free(out);
    /* Sortie bornée : un octet de moins que nécessaire est refusé, sans rien rendre. */
    rc = z ? vp_z_lire(v, nv, clair - 1, &out, &n) : vp_gz_lire(v, nv, clair - 1, &out, &n);
    VERIFIER(rc == GC_ERR_BUF && out == nullptr && n == 0);
    /* Fichier tronqué : jamais accepté comme complet (un « .Z » n'a pas de fin marquée : il rend le début). */
    for (size_t k = 0; k < nv; k += 7) {
        rc = z ? vp_z_lire(v, k, 1 << 20, &out, &n) : vp_gz_lire(v, k, 1 << 20, &out, &n);
        VERIFIER(z ? (rc != GC_OK || n < clair) : rc == GC_ERR_DOMAIN);
        if (rc == GC_OK) free(out);
    }
    /* Un octet abîmé : gzip le voit toujours (CRC) ; dans les deux cas, aucune lecture hors des tampons. */
    uint8_t *copie = malloc(nv);
    VERIFIER(copie != nullptr);
    for (size_t k = 0; copie && k < nv; k += 3) {
        memcpy(copie, v, nv);
        copie[k] ^= 0x10;
        rc = z ? vp_z_lire(copie, nv, 1 << 20, &out, &n) : vp_gz_lire(copie, nv, 1 << 20, &out, &n);
        if (!z && k >= 10) VERIFIER(rc != GC_OK || (n == clair && memcmp(out, attendu, clair) == 0));
        if (rc == GC_OK) free(out);
    }
    free(copie);
}

static void les_fichiers_gzip_et_z_sont_decompresses_et_les_fichiers_abimes_refuses(void)
{
    VERIFIER(vp_gz_est(GZ_FIXE, sizeof GZ_FIXE) && !vp_gz_est(Z_SIMPLE, sizeof Z_SIMPLE));
    VERIFIER(vp_z_est(Z_SIMPLE, sizeof Z_SIMPLE) && !vp_z_est(GZ_FIXE, sizeof GZ_FIXE));
    un_vecteur(GZ_STOCKE, sizeof GZ_STOCKE, GZ_STOCKE_CLAIR, false);
    un_vecteur(GZ_FIXE, sizeof GZ_FIXE, GZ_FIXE_CLAIR, false);
    un_vecteur(GZ_DYNAMIQUE, sizeof GZ_DYNAMIQUE, GZ_DYNAMIQUE_CLAIR, false);
    un_vecteur(Z_SIMPLE, sizeof Z_SIMPLE, Z_SIMPLE_CLAIR, true);
    un_vecteur(Z_EFFACE, sizeof Z_EFFACE, Z_EFFACE_CLAIR, true);
    un_vecteur(Z_DIX_BITS, sizeof Z_DIX_BITS, Z_DIX_BITS_CLAIR, true);
    /* Deux membres gzip à la suite sont concaténés. */
    uint8_t deux[sizeof GZ_STOCKE + sizeof GZ_FIXE], *out = nullptr, attendu[600];
    size_t n = 0;
    memcpy(deux, GZ_STOCKE, sizeof GZ_STOCKE);
    memcpy(deux + sizeof GZ_STOCKE, GZ_FIXE, sizeof GZ_FIXE);
    VERIFIER(vp_gz_lire(deux, sizeof deux, 1 << 20, &out, &n) == GC_OK && n == GZ_STOCKE_CLAIR + GZ_FIXE_CLAIR);
    texte_essai(attendu, 600);
    VERIFIER(out && memcmp(out + GZ_STOCKE_CLAIR, attendu, GZ_FIXE_CLAIR) == 0);
    free(out);
    VERIFIER(vp_gz_crc32(0, (const uint8_t *)"123456789", 9) == 0xcbf43926u);
    VERIFIER(vp_gz_lire(nullptr, 0, 10, &out, &n) == GC_ERR_NULL);
    VERIFIER(vp_gz_lire((const uint8_t *)"", 0, 10, &out, &n) == GC_ERR_DOMAIN);
}

static const ge_obs_signal *signal_de(const ge_rinex_obs *o, size_t k, gc_constellation sys, uint8_t prn, uint8_t bande)
{
    if (k >= o->n_epochs) return nullptr;
    const ge_sat_obs *so = ge_epoch_obs_sat(&o->epochs[k], gc_sat_new(sys, prn));
    for (size_t q = 0; so && q < so->n_signals; q++)
        if (so->signals[q].sig.band == bande) return &so->signals[q];
    return nullptr;
}

static void le_rinex_2_en_clair_et_compresse_rendent_les_memes_mesures(void)
{
    ge_rinex_obs a, b;
    char err[200];
    VERIFIER(vp_reel_est_rinex2(RINEX2_CLAIR, sizeof RINEX2_CLAIR - 1) && vp_reel_est_rinex2(RINEX2_COMPACT, sizeof RINEX2_COMPACT - 1));
    VERIFIER(!vp_reel_est_rinex2("     3.04           OBSERVATION DATA    M                   RINEX VERSION / TYPE\n", 81));
    int ra = vp_reel_lire_obs((const uint8_t *)RINEX2_CLAIR, sizeof RINEX2_CLAIR - 1, &a, err, sizeof err);
    VERIFIER(ra == GC_OK);
    int rb = vp_reel_lire_obs((const uint8_t *)RINEX2_COMPACT, sizeof RINEX2_COMPACT - 1, &b, err, sizeof err);
    VERIFIER(rb == GC_OK);
    if (ra != GC_OK || rb != GC_OK) {
        fprintf(stderr, "  %s\n", err);
        if (ra == GC_OK) ge_rinex_obs_free(&a);
        if (rb == GC_OK) ge_rinex_obs_free(&b);
        return;
    }
    /* Six époques (l'événement du milieu n'en est pas une), mêmes satellites, mêmes valeurs. */
    VERIFIER(a.n_epochs == 6 && b.n_epochs == 6);
    for (size_t k = 0; k < a.n_epochs && k < b.n_epochs; k++) {
        VERIFIER(ge_epoch_diff(a.epochs[k].t, b.epochs[k].t) == 0.0);
        VERIFIER(a.epochs[k].n_sats == b.epochs[k].n_sats);
        for (size_t i = 0; i < a.epochs[k].n_sats && i < b.epochs[k].n_sats; i++) {
            const ge_sat_obs *x = &a.epochs[k].sats[i], *y = &b.epochs[k].sats[i];
            VERIFIER(gc_sat_cmp(x->sat, y->sat) == 0 && x->n_signals == y->n_signals);
            for (size_t q = 0; q < x->n_signals && q < y->n_signals; q++) {
                const ge_obs_signal *u = &x->signals[q], *w = &y->signals[q];
                VERIFIER(gc_signal_eq(u->sig, w->sig) && u->has_code == w->has_code && u->has_phase == w->has_phase && u->slip == w->slip);
                VERIFIER(fabs(u->code - w->code) < 1e-6 && fabs(u->phase - w->phase) < 1e-6 && fabs(u->cnr - w->cnr) < 1e-6);
            }
        }
    }
    /* En-tête. */
    VERIFIER(a.header.marker.s && strcmp(a.header.marker.s, "ESSA") == 0);
    VERIFIER(a.header.receiver_type.s && strcmp(a.header.receiver_type.s, "TRIMBLE NETR9") == 0);
    VERIFIER(a.header.antenna_type.s && strcmp(a.header.antenna_type.s, "TRM57971.00     NONE") == 0);
    VERIFIER(a.header.has_approx_xyz && fabs(a.header.approx_xyz[2] - 4757685.767) < 1e-6 && fabs(a.header.antenna_delta_hen[0] - 0.1) < 1e-9);
    /* Valeurs : la première époque est le 20 janvier 2026 à 10:00:00 (temps GPS) ; GLONASS n'est pas rendu. */
    ge_civil c = ge_epoch_to_gps_civil(b.epochs[0].t);
    VERIFIER(c.y == 2026 && c.m == 1 && c.d == 20 && c.h == 10 && c.min == 0 && fabs(c.s) < 1e-9);
    VERIFIER(b.epochs[0].n_sats == 2 && b.epochs[1].n_sats == 3);
    const ge_obs_signal *x = signal_de(&b, 5, GC_GPS, 5, 1);
    VERIFIER(x && x->has_phase && fabs(x->phase - (120000000.123 + 1000.5 * 5 + 0.25 * 25)) < 1e-6 && x->sig.attr == 'C');
    VERIFIER(x && x->has_code && fabs(x->code - (22835000.12 + 190.4 * 5)) < 1e-6 && x->has_cnr && fabs(x->cnr - 48.5) < 1e-9);
    /* Le saut annoncé (LLI 1) à la deuxième époque seulement. */
    for (size_t k = 0; k < 6; k++) {
        x = signal_de(&b, k, GC_GPS, 5, 1);
        VERIFIER(x && x->slip == (k == 1));
    }
    /* L2 : gardée avec le code P2 (G19, satellite ancien, sans C2), sous le nom 2W ; absente quand la phase manque. */
    x = signal_de(&b, 3, GC_GPS, 19, 2);
    VERIFIER(x && x->has_phase && x->sig.attr == 'W' && fabs(x->phase - (85714285.002 - 1558.6 * 3)) < 1e-6 && !x->slip);
    x = signal_de(&b, 2, GC_GPS, 5, 2);
    VERIFIER(x && !x->has_phase && x->has_code);
    x = signal_de(&b, 4, GC_GPS, 5, 2);
    VERIFIER(x && x->has_phase && fabs(x->phase - (93506493.456 + 779.6 * 4)) < 1e-6);
    /* Galileo : E1 et E5a. */
    x = signal_de(&b, 4, GC_GALILEO, 11, 5);
    VERIFIER(x && x->sig.attr == 'Q' && fabs(x->phase - (97078189.111 + 373.9 * 4)) < 1e-6);
    VERIFIER(signal_de(&b, 0, GC_GALILEO, 11, 1) == nullptr && signal_de(&b, 1, GC_GALILEO, 11, 1) != nullptr);
    ge_rinex_obs_free(&a);
    ge_rinex_obs_free(&b);
    /* Refus : version 3 donnée au lecteur 2, fichier tronqué au milieu d'une époque, différence sans départ. */
    ge_rinex_obs o;
    VERIFIER(vp_reel_lire_rinex2("     3.04           OBSERVATION DATA    M                   RINEX VERSION / TYPE\n", 81, &o, err, sizeof err) == GC_ERR_DOMAIN);
    VERIFIER(strstr(err, "ligne 1") != nullptr);
    size_t coupe = (size_t)(strstr(RINEX2_COMPACT, "3&110000000001") - RINEX2_COMPACT);
    VERIFIER(vp_reel_lire_rinex2(RINEX2_COMPACT, coupe, &o, err, sizeof err) == GC_ERR_DOMAIN);
    char *abime = malloc(sizeof RINEX2_COMPACT);
    VERIFIER(abime != nullptr);
    if (abime) {
        memcpy(abime, RINEX2_COMPACT, sizeof RINEX2_COMPACT);
        char *p = strstr(abime, "3&120000000123");
        memcpy(p, "  120000000123", 14); /* plus d'initialisation : la valeur devient une différence sans départ */
        VERIFIER(vp_reel_lire_rinex2(abime, sizeof RINEX2_COMPACT - 1, &o, err, sizeof err) == GC_ERR_DOMAIN);
        free(abime);
    }
}

static void un_recepteur_qui_suit_le_l2c_sans_l_aligner_est_corrige_d_un_quart_de_cycle(void)
{
    ge_rinex_obs a, b;
    char err[200];
    int ra = vp_reel_lire_obs((const uint8_t *)RINEX2_COMPACT, sizeof RINEX2_COMPACT - 1, &a, err, sizeof err);
    int rb = vp_reel_lire_obs((const uint8_t *)RINEX2_COMPACT_GR30, sizeof RINEX2_COMPACT_GR30 - 1, &b, err, sizeof err);
    VERIFIER(ra == GC_OK && rb == GC_OK);
    if (ra == GC_OK && rb == GC_OK) {
        /* G05 porte le code C2 (il est suivi en L2C) : un quart de cycle retiré. G19 (sans C2) et les autres bandes : rien. */
        const ge_obs_signal *x = signal_de(&a, 4, GC_GPS, 5, 2), *y = signal_de(&b, 4, GC_GPS, 5, 2);
        VERIFIER(x && y && fabs((x->phase - y->phase) - 0.25) < 1e-6);
        x = signal_de(&a, 4, GC_GPS, 19, 2);
        y = signal_de(&b, 4, GC_GPS, 19, 2);
        VERIFIER(x && y && x->phase == y->phase);
        x = signal_de(&a, 4, GC_GPS, 5, 1);
        y = signal_de(&b, 4, GC_GPS, 5, 1);
        VERIFIER(x && y && x->phase == y->phase);
    }
    if (ra == GC_OK) ge_rinex_obs_free(&a);
    if (rb == GC_OK) ge_rinex_obs_free(&b);
}

static void le_fichier_de_coordonnees_est_lu(void)
{
    static const char crd[] = "CRD263180.CRD: Weekly combination                                22-NOV-26 02:31\n"
                              "--------------------------------------------------------------------------------\n"
                              "LOCAL GEODETIC DATUM: IGS14             EPOCH: 2026-11-17 12:00:00\n\n"
                              "NUM  STATION NAME           X (M)          Y (M)          Z (M)     FLAG\n\n"
                              "120  AAER 17916M001    4112957.12086   334002.02356  4847352.92535    A\n"
                              " 89  ACHE 18326M001    4494416.62449   230175.55902  4506042.82482    A\n"
                              "  7  SANS                4192710.72300   562398.96100  4757685.76700    A\n"
                              "  8  FAUX 10000M001          12.00000        3.00000        4.00000    A\n"
                              "ligne quelconque\n"
                              "  9  TROP 10000M002    4192710.72300   562398.96100\n";
    vp_reel_coords c;
    VERIFIER(vp_reel_lire_crd((const uint8_t *)crd, sizeof crd - 1, &c) == GC_OK);
    VERIFIER(c.n == 3 && strcmp(c.repere, "IGS14") == 0 && strcmp(c.epoque, "2026-11-17 12:00:00") == 0);
    const vp_reel_coord *a = vp_reel_coord_de(&c, "ache");
    VERIFIER(a && strcmp(a->domes, "18326M001") == 0 && fabs(a->xyz[0] - 4494416.62449) < 1e-6 && fabs(a->xyz[2] - 4506042.82482) < 1e-6);
    a = vp_reel_coord_de(&c, "SANS");
    VERIFIER(a && a->domes[0] == '\0' && fabs(a->xyz[1] - 562398.961) < 1e-6);
    VERIFIER(vp_reel_coord_de(&c, "FAUX") == nullptr && vp_reel_coord_de(&c, "TROP") == nullptr && vp_reel_coord_de(&c, "AB") == nullptr);
    vp_reel_coords_liberer(&c);
    VERIFIER(vp_reel_lire_crd((const uint8_t *)"rien", 4, &c) == GC_NONE);
}

/* Fichier d'observations en mémoire : quatre satellites GPS, une époque toutes les 30 s pendant une heure ; la
 * phase « sans géométrie » suit une pente lente, plus une onde d'amplitude `onde_tecu` (période de 4 min). */
static bool ciel(double onde_tecu, ge_rinex_obs *o)
{
    memset(o, 0, sizeof *o);
    o->epochs = calloc(120, sizeof *o->epochs);
    if (!o->epochs) return false;
    const double f1 = 1575.42e6, f2 = 1227.60e6, m_par_tecu = 40.308e16 * (1.0 / (f2 * f2) - 1.0 / (f1 * f1));
    for (size_t k = 0; k < 120; k++) {
        ge_epoch_obs *e = &o->epochs[k];
        e->t = ge_epoch_add_secs(ge_epoch_from_gps_civil(2026, 1, 20, 10, 0, 0.0), 30.0 * (double)k);
        o->n_epochs = k + 1;
        for (uint8_t p = 1; p <= 4; p++) {
            double t = 30.0 * (double)k, tec = 20.0 + 0.002 * t * p + onde_tecu * sin(2.0 * 3.14159265358979 * t / 240.0 + p);
            double l1 = 1.0e8 + 100.0 * t, gf = tec * m_par_tecu; /* λ1 φ1 − λ2 φ2 = gf */
            ge_sat_obs so = {.sat = gc_sat_new(GC_GPS, p)};
            ge_obs_signal a = {.sig = gc_signal_new(1, 'C'), .has_phase = true, .phase = l1};
            ge_obs_signal b = {.sig = gc_signal_new(2, 'W'), .has_phase = true, .phase = (GC_C / f1 * l1 - gf) / (GC_C / f2)};
            bool ok = ge_sat_obs_push(&so, &a) == GC_OK && ge_sat_obs_push(&so, &b) == GC_OK && ge_epoch_obs_push(e, &so) == GC_OK;
            ge_sat_obs_free(&so);
            if (!ok) return false;
        }
    }
    return true;
}

static void l_indice_d_agitation_separe_un_ciel_calme_d_un_ciel_agite(void)
{
    ge_rinex_obs calme, agite;
    vp_reel_iono a, b;
    VERIFIER(ciel(0.0, &calme) && ciel(1.5, &agite));
    VERIFIER(vp_reel_indice_iono(&calme, &a) == GC_OK && vp_reel_indice_iono(&agite, &b) == GC_OK);
    VERIFIER(fabs(a.pas_s - 30.0) < 1e-9 && a.epoques == 120 && a.fenetres >= 40);
    /* Ciel calme : la pente seule, écart-type nul sur cinq minutes. Ciel agité : l'onde fait varier le contenu
     * de 1,5 × 2π / 4 TECU par minute au plus. */
    VERIFIER(a.roti_median < 0.01 && a.roti_max < 0.01);
    VERIFIER(b.roti_median > 1.0 && b.roti_median < 2.5 && b.roti_p95 >= b.roti_median && b.roti_max >= b.roti_p95);
    VERIFIER(b.rot_moyen > 2.0 * a.rot_moyen);
    ge_rinex_obs_free(&agite);
    calme.n_epochs = 10;
    VERIFIER(vp_reel_indice_iono(&calme, &a) == GC_NONE);
    calme.n_epochs = 120;
    ge_rinex_obs_free(&calme);
}

/* ---- Scène écrite en fichiers puis relue ---------------------------------------------------- */

static void effacer(const char *chemin)
{
    DIR *d = opendir(chemin);
    if (!d) {
        unlink(chemin);
        return;
    }
    for (struct dirent *e; (e = readdir(d));) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        char c[900];
        snprintf(c, sizeof c, "%s/%s", chemin, e->d_name);
        effacer(c);
    }
    closedir(d);
    rmdir(chemin);
}

#define DECALAGE 18 /* la scène simulée commence à 10:00:00 UTC, soit 10:00:18 en temps GPS */

static void demande_de(const char *dossier, vp_reel_demande *d)
{
    static const char *const bases[VP_N_BASES] = {"B000", "B001", "B002", "B003", "B004", "B005", "B006"};
    *d = (vp_reel_demande){.dossier = dossier, .annee = 2026, .mois = 10, .jour = 31, .heure = 10, .minute = 0, .chauffe_s = 120.0 + DECALAGE, .duree_s = 480.0,
                           .n_rovers = 2, .rover_complet = true, .sans_antennes = true, .scenario = VP_SC_CALME};
    for (size_t k = 0; k < VP_N_BASES; k++) d->bases[k] = bases[k];
    d->rovers[0] = "R000";
    d->rovers[1] = "R001";
}

static size_t recepteur_de(const vp_scene *s, const char *nom)
{
    for (size_t k = 0; k < s->n_recepteurs; k++)
        if (s->recepteurs[k].name.len == 4 && memcmp(s->recepteurs[k].name.s, nom, 4) == 0) return k;
    return SIZE_MAX;
}

static uint64_t fixees(const vp_table *t, size_t voie, uint64_t *fausses, uint64_t *epoques)
{
    uint64_t f = 0;
    *fausses = 0;
    *epoques = 0;
    for (size_t k = 0; k < VP_N_TRANCHES; k++) {
        f += t->m[VP_SC_CALME][voie][k].fixees;
        *fausses += t->m[VP_SC_CALME][voie][k].fausses;
        *epoques += t->m[VP_SC_CALME][voie][k].epoques;
    }
    return f;
}

static char dossier_essai[64];

static void une_scene_ecrite_en_fichiers_est_relue_a_l_identique_et_se_joue_pareil(void)
{
    vp_reglages_scene r = {.scenario = VP_SC_CALME, .maille_km = 30.0, .graine = 3, .chauffe_s = 120.0, .duree_s = 480.0, .distances_km = {7.5, 12.5}, .n_rovers = 2};
    vp_scene *s1 = calloc(1, sizeof *s1), *s2 = calloc(1, sizeof *s2);
    vp_table *t1 = calloc(1, sizeof *t1), *t2 = calloc(1, sizeof *t2);
    VERIFIER(s1 && s2 && t1 && t2);
    if (!s1 || !s2 || !t1 || !t2 || vp_scene_creer(&r, s1) != GC_OK) {
        VERIFIER(false);
        return;
    }
    char err[600];
    VERIFIER(vp_reel_exporter(s1, dossier_essai, err, sizeof err) == GC_OK);
    vp_reel_demande d;
    demande_de(dossier_essai, &d);
    vp_reel_bilan bilan;
    int rc = vp_reel_creer(&d, s2, &bilan, err, sizeof err);
    VERIFIER(rc == GC_OK);
    if (rc != GC_OK) {
        fprintf(stderr, "  %s\n", err);
        vp_scene_liberer(s1);
        return;
    }
    VERIFIER(s2->n == s1->n + DECALAGE && s2->chauffe == s1->chauffe + DECALAGE && s2->run.n_receivers == 9 && bilan.n_st == 9);
    VERIFIER(strcmp(bilan.repere, "SCENE") == 0 && bilan.ephemerides > 20);
    /* Mêmes mesures, à l'arrondi du RINEX près (un demi-millimètre, un demi-millième de cycle). */
    size_t compares = 0, absents = 0;
    for (size_t k2 = 0; k2 < s2->run.n_receivers; k2++) {
        size_t k1 = recepteur_de(s1, s2->recepteurs[k2].name.s);
        VERIFIER(k1 != SIZE_MAX);
        if (k1 == SIZE_MAX) continue;
        VERIFIER((k1 < VP_N_BASES) == (k2 < VP_N_BASES));
        double p1[3], p2[3];
        ge_geodetic_to_ecef(s1->recepteurs[k1].marker, p1);
        ge_geodetic_to_ecef(s2->recepteurs[k2].marker, p2);
        VERIFIER(fabs(p1[0] - p2[0]) < 1e-4 && fabs(p1[1] - p2[1]) < 1e-4 && fabs(p1[2] - p2[2]) < 1e-4);
        VERIFIER(bilan.st[k2].manquantes == DECALAGE && bilan.st[k2].ecart_entete_m < 1e-3);
        for (size_t j = 0; j < s1->n; j += 7) {
            const ge_epoch_obs *a = &s1->run.receivers[k1].obs[j], *b = &s2->run.receivers[k2].obs[j + DECALAGE];
            VERIFIER(fabs(ge_epoch_diff(a->t, b->t)) < 1e-6);
            VERIFIER(fabs(s2->run.receivers[k2].truth[j + DECALAGE].pos[0] - p1[0]) < 1e-4);
            for (size_t i = 0; i < a->n_sats; i++) {
                const ge_sat_obs *sb = ge_epoch_obs_sat(b, a->sats[i].sat);
                if (!sb) {
                    absents++; /* au bord du masque de 5° : le simulateur et les éphémérides peuvent différer d'un cheveu */
                    continue;
                }
                VERIFIER(sb->n_signals == a->sats[i].n_signals);
                for (size_t q = 0; q < a->sats[i].n_signals; q++) {
                    const ge_obs_signal *x = &a->sats[i].signals[q], *y = ge_sat_obs_signal(sb, x->sig);
                    VERIFIER(y != nullptr);
                    if (!y) continue;
                    VERIFIER(fabs(x->code - y->code) < 6e-4 && fabs(x->phase - y->phase) < 6e-4 && x->slip == y->slip && y->has_lock);
                    compares++;
                }
            }
            /* L'azimut et l'élévation de chaque satellite accompagnent la mesure (les pannes injectées s'en servent). */
            VERIFIER(s2->run.receivers[k2].truth[j + DECALAGE].n_sats == b->n_sats);
        }
    }
    VERIFIER(compares > 20000 && absents * 200 < compares);
    /* Avant le début des fichiers : bases muettes. */
    VERIFIER(vp_scene_base(s2, 0, 0) == nullptr && vp_scene_base(s2, 0, DECALAGE) != nullptr);
    /* Le banc rend le même résultat par les deux chemins : mêmes époques notées, aucune fausse fixation, et un
     * nombre d'époques fixées égal à quelques pour cent près (les mesures diffèrent de l'arrondi du RINEX). */
    VERIFIER(vp_jouer(s1, t1, nullptr) == GC_OK);
    VERIFIER(vp_jouer(s2, t2, nullptr) == GC_OK);
    for (size_t v = 0; v < VP_N_VOIES; v++) {
        uint64_t x1, x2, e1, e2, f1 = fixees(t1, v, &x1, &e1), f2 = fixees(t2, v, &x2, &e2);
        VERIFIER(e1 == 960 && e2 == 960 && x1 == 0 && x2 == 0);
        VERIFIER(f1 > 300 && (f1 > f2 ? f1 - f2 : f2 - f1) <= 60);
        if (!(f1 > 300 && (f1 > f2 ? f1 - f2 : f2 - f1) <= 60)) fprintf(stderr, "  voie %s : %llu fixées en simulation, %llu par les fichiers\n", VP_VOIES[v], (unsigned long long)f1, (unsigned long long)f2);
    }
    vp_scene_liberer(s1);
    vp_scene_liberer(s2);
    free(s1);
    free(s2);
    free(t1);
    free(t2);
}

static void l_antenne_de_chaque_station_est_ramenee_a_une_antenne_nulle(void)
{
    /* Le dossier de l'essai précédent, avec une antenne dont le centre de phase est 10 cm au-dessus du point de
     * référence, sur toutes les fréquences : chaque mesure doit s'allonger de 10 cm × sin(élévation). */
    char chemin[200], err[600];
    snprintf(chemin, sizeof chemin, "%s/antennes/igs20.atx", dossier_essai);
    FILE *f = fopen(chemin, "w");
    VERIFIER(f != nullptr);
    if (!f) return;
    static const char *const freq[6] = {"G01", "G02", "G05", "E01", "E05", "E07"};
    fprintf(f, "%-60s%s\n%-60s%s\n%-60s%s\n%-60s%s\n%-60s%s\n%-60s%s\n%-60s%s\n%-60s%s\n%-60s%s\n", "     1.4            M", "ANTEX VERSION / SYST", "A",
            "PCV TYPE / REFANT", "", "END OF HEADER", "", "START OF ANTENNA", "SIMNULL         NONE", "TYPE / SERIAL NO",
            "ESSAI               VBS+                     0    22-NOV-26", "METH / BY / # / DATE", "     0.0", "DAZI", "     0.0  90.0   5.0", "ZEN1 / ZEN2 / DZEN", "     6",
            "# OF FREQUENCIES");
    for (int q = 0; q < 6; q++) {
        char debut[16];
        snprintf(debut, sizeof debut, "   %s", freq[q]);
        fprintf(f, "%-60s%s\n%-60s%s\n   NOAZI", debut, "START OF FREQUENCY", "      0.00      0.00    100.00", "NORTH / EAST / UP");
        for (int z = 0; z < 19; z++) fprintf(f, "%8.2f", 0.0);
        fprintf(f, "\n%-60s%s\n", debut, "END OF FREQUENCY");
    }
    fprintf(f, "%-60s%s\n", "", "END OF ANTENNA");
    fclose(f);
    vp_scene *sans = calloc(1, sizeof *sans), *avec = calloc(1, sizeof *avec);
    vp_reel_demande d;
    demande_de(dossier_essai, &d);
    d.chauffe_s = 30.0;
    d.duree_s = 60.0;
    vp_reel_bilan bilan;
    VERIFIER(sans && avec);
    int r1 = sans ? vp_reel_creer(&d, sans, nullptr, err, sizeof err) : GC_ERR_NOMEM;
    d.sans_antennes = false;
    int r2 = avec ? vp_reel_creer(&d, avec, &bilan, err, sizeof err) : GC_ERR_NOMEM;
    VERIFIER(r1 == GC_OK && r2 == GC_OK);
    if (r1 == GC_OK && r2 == GC_OK) {
        VERIFIER(bilan.st[0].antenne_trouvee && !bilan.st[0].sans_radome && strcmp(bilan.st[0].antenne, "SIMNULL         NONE") == 0);
        size_t compares = 0;
        for (size_t k = 0; k < avec->run.n_receivers; k++) {
            const ge_epoch_obs *a = &sans->run.receivers[k].obs[40], *b = &avec->run.receivers[k].obs[40];
            const ge_epoch_truth *v = &avec->run.receivers[k].truth[40];
            VERIFIER(a->n_sats == b->n_sats && v->n_sats == b->n_sats && b->n_sats >= 8);
            for (size_t i = 0; i < a->n_sats && i < b->n_sats; i++) {
                double attendu = 0.100 * sin(v->sats[i].el);
                VERIFIER(v->sats[i].el > 0.08 && v->sats[i].el < 1.58);
                for (size_t q = 0; q < a->sats[i].n_signals && q < b->sats[i].n_signals; q++) {
                    double lambda;
                    const ge_obs_signal *x = &a->sats[i].signals[q], *y = &b->sats[i].signals[q];
                    if (gc_wavelength(a->sats[i].sat.sys, x->sig.band, false, 0, &lambda) != GC_OK) continue;
                    VERIFIER(fabs((y->code - x->code) - attendu) < 1e-6);
                    VERIFIER(fabs((y->phase - x->phase) * lambda - attendu) < 1e-6);
                    compares++;
                }
            }
        }
        VERIFIER(compares > 150);
    }
    if (r1 == GC_OK) vp_scene_liberer(sans);
    if (r2 == GC_OK) vp_scene_liberer(avec);
    free(sans);
    free(avec);
}

/* Rappel du banc pour une scène lue par tranches. */
typedef struct {
    vp_reel_flux *flux;
    vp_scene *scene;
    size_t appels;
} fil;
static int avancer(void *ctx, size_t k)
{
    fil *f = ctx;
    char err[300];
    f->appels++;
    return vp_reel_flux_avancer(f->flux, f->scene, k, err, sizeof err);
}

static void une_scene_lue_par_tranches_rend_les_memes_mesures_et_le_meme_jeu(void)
{
    char err[600];
    vp_scene *entiere = calloc(1, sizeof *entiere), *s = calloc(1, sizeof *s);
    vp_table *t1 = calloc(1, sizeof *t1), *t2 = calloc(1, sizeof *t2);
    VERIFIER(entiere && s && t1 && t2);
    if (!entiere || !s || !t1 || !t2) return;
    vp_reel_demande d;
    demande_de(dossier_essai, &d);
    VERIFIER(vp_reel_creer(&d, entiere, nullptr, err, sizeof err) == GC_OK);
    VERIFIER(entiere->k0 == 0 && entiere->n_stock == entiere->n);
    /* Tranches de 170 s (la dernière est plus courte) : mêmes mesures, mêmes drapeaux, mêmes temps de verrouillage,
     * mêmes silences, époque par époque. */
    vp_reel_flux *flux = nullptr;
    vp_reel_bilan bilan;
    int rc = vp_reel_flux_ouvrir(&d, 170, s, &bilan, &flux, err, sizeof err);
    VERIFIER(rc == GC_OK && flux != nullptr);
    if (rc == GC_OK) {
        VERIFIER(s->n == entiere->n && s->chauffe == entiere->chauffe && s->k0 == 0 && s->n_stock == 170 && bilan.n_st == 9);
        size_t compares = 0, verrous = 0;
        for (size_t k = 0; k < s->n; k++) {
            if (k - s->k0 >= s->n_stock) {
                /* Seule la tranche suivante peut être chargée. */
                if (k + 200 < s->n) VERIFIER(vp_reel_flux_avancer(flux, s, k + 200, err, sizeof err) == GC_ERR_ARG);
                VERIFIER(vp_reel_flux_avancer(flux, s, k, err, sizeof err) == GC_OK);
                VERIFIER(s->k0 == k && s->n_stock == (s->n - k < 170 ? s->n - k : 170));
            }
            VERIFIER(vp_reel_flux_avancer(flux, s, k, err, sizeof err) == GC_OK); /* déjà en mémoire : rien à faire */
            for (size_t q = 0; q < s->run.n_receivers; q++) {
                const ge_epoch_obs *a = &entiere->run.receivers[q].obs[k], *b = &s->run.receivers[q].obs[k - s->k0];
                VERIFIER(a->n_sats == b->n_sats && ge_epoch_diff(a->t, b->t) == 0.0);
                if (q < VP_N_BASES) VERIFIER((vp_scene_base(entiere, q, k) == nullptr) == (vp_scene_base(s, q, k) == nullptr));
                for (size_t i = 0; i < a->n_sats && i < b->n_sats; i++) {
                    VERIFIER(a->sats[i].n_signals == b->sats[i].n_signals && a->sats[i].sat.prn == b->sats[i].sat.prn);
                    for (size_t x = 0; x < a->sats[i].n_signals && x < b->sats[i].n_signals; x++) {
                        const ge_obs_signal *u = &a->sats[i].signals[x], *v = &b->sats[i].signals[x];
                        VERIFIER(u->code == v->code && u->phase == v->phase && u->slip == v->slip && u->has_lock == v->has_lock && u->lock_ms == v->lock_ms);
                        compares++;
                        if (v->lock_ms > 200000) verrous++; /* un temps de verrouillage plus long qu'une tranche */
                    }
                }
            }
        }
        VERIFIER(compares > 100000 && verrous > 10000);
        VERIFIER(vp_reel_flux_avancer(flux, s, s->n, err, sizeof err) == GC_ERR_ARG);
        VERIFIER(vp_scene_base(s, 0, 0) == nullptr); /* une époque qui n'est plus en mémoire */
        vp_scene_liberer(s);
    }
    vp_reel_flux_fermer(flux);
    /* Le banc joue la scène par tranches et rend exactement le même tableau. */
    VERIFIER(vp_jouer(entiere, t1, nullptr) == GC_OK);
    fil f = {0};
    rc = vp_reel_flux_ouvrir(&d, 170, s, nullptr, &f.flux, err, sizeof err);
    VERIFIER(rc == GC_OK);
    if (rc == GC_OK) {
        f.scene = s;
        vp_options_jeu o = {.avancer = avancer, .avancer_ctx = &f, VP_OPTIONS_LIVREES};
        VERIFIER(vp_jouer_avec(s, t2, &o) == GC_OK);
        VERIFIER(f.appels == 3 && memcmp(t1, t2, sizeof *t1) == 0);
        /* Sans rappel pour charger la suite, le jeu s'arrête sur une erreur au lieu de lire hors de la tranche. */
        vp_scene_liberer(s);
        vp_reel_flux_fermer(f.flux);
        rc = vp_reel_flux_ouvrir(&d, 170, s, nullptr, &f.flux, err, sizeof err);
        VERIFIER(rc == GC_OK);
        if (rc == GC_OK) {
            vp_options_jeu sans = {VP_OPTIONS_LIVREES};
            VERIFIER(vp_jouer_avec(s, t2, &sans) == GC_ERR_ARG);
            vp_scene_liberer(s);
        }
    }
    vp_reel_flux_fermer(f.flux);
    vp_reel_flux_fermer(nullptr);
    /* Refus. */
    vp_reel_flux *rien = nullptr;
    VERIFIER(vp_reel_flux_ouvrir(&d, 0, s, nullptr, &rien, err, sizeof err) == GC_ERR_ARG && rien == nullptr);
    VERIFIER(vp_reel_flux_ouvrir(nullptr, 170, s, nullptr, &rien, err, sizeof err) == GC_ERR_NULL);
    VERIFIER(vp_reel_flux_avancer(nullptr, s, 0, err, sizeof err) == GC_ERR_NULL);
    vp_scene_liberer(entiere);
    free(entiere);
    free(s);
    free(t1);
    free(t2);
}

/* Écart de code (m) entre deux scènes pour le satellite le plus haut d'une base à une époque, et ce que le
 * déplacement `enu` devrait donner. */
static bool ecart_de_code(const vp_scene *calme, const vp_scene *s, size_t base, size_t k, const double enu[3], double *mesure, double *attendu)
{
    const ge_receiver_run *rc = &calme->run.receivers[base], *rs = &s->run.receivers[base];
    if (k < s->k0 || k - s->k0 >= s->n_stock) return false;
    const ge_epoch_truth *t = &rs->truth[k - s->k0];
    const ge_epoch_obs *x = &rc->obs[k], *y = &rs->obs[k - s->k0];
    size_t haut = SIZE_MAX;
    for (size_t i = 0; i < t->n_sats; i++)
        if (haut == SIZE_MAX || t->sats[i].el > t->sats[haut].el) haut = i;
    if (haut == SIZE_MAX || haut >= x->n_sats || haut >= y->n_sats || x->sats[haut].n_signals == 0) return false;
    *mesure = y->sats[haut].signals[0].code - x->sats[haut].signals[0].code;
    *attendu = vp_ecart_deplacement(&t->sats[haut], enu);
    return true;
}

/* Lit un journal d'horloges ; `vu` : 9 × n cases, une par station (B000 à B006, R000, R001) et par seconde. */
static size_t lire_horloges(FILE *f, double *ecarts, bool *vu, size_t n)
{
    char ligne[120];
    size_t lignes = 0;
    rewind(f);
    while (fgets(ligne, sizeof ligne, f)) {
        double t, e;
        if (sscanf(ligne + 4, ",%lf,%lf", &t, &e) != 2 || !(t >= 0.0) || t >= (double)n) return 0;
        size_t c = (ligne[0] == 'R' || ligne[0] == 'r' ? 7u : 0u) + (size_t)(ligne[3] - '0');
        if (c >= 9 || vu[c * n + (size_t)t]) return 0; /* deux fois la même seconde */
        vu[c * n + (size_t)t] = true;
        ecarts[c * n + (size_t)t] = e;
        lignes++;
    }
    return lignes;
}

static void une_scene_lue_par_tranches_date_ses_horloges_du_debut(void)
{
    char err[600];
    vp_scene *s = calloc(1, sizeof *s);
    vp_reel_demande d;
    demande_de(dossier_essai, &d);
    size_t n = 700;
    FILE *f1 = tmpfile(), *f2 = tmpfile();
    double *e1 = calloc(9 * n, sizeof *e1), *e2 = calloc(9 * n, sizeof *e2);
    bool *v1 = calloc(9 * n, sizeof *v1), *v2 = calloc(9 * n, sizeof *v2);
    VERIFIER(s && f1 && f2 && e1 && e2 && v1 && v2);
    if (!s || !f1 || !f2 || !e1 || !e2 || !v1 || !v2) return;
    d.horloges = f1;
    VERIFIER(vp_reel_creer(&d, s, nullptr, err, sizeof err) == GC_OK);
    VERIFIER(s->n <= n);
    vp_scene_liberer(s);
    d.horloges = f2;
    vp_reel_flux *flux = nullptr;
    int rc = vp_reel_flux_ouvrir(&d, 170, s, nullptr, &flux, err, sizeof err);
    VERIFIER(rc == GC_OK);
    if (rc == GC_OK) {
        for (size_t k = 170; k < s->n; k += 170) VERIFIER(vp_reel_flux_avancer(flux, s, k, err, sizeof err) == GC_OK);
        VERIFIER(s->k0 > 0);
        size_t l1 = lire_horloges(f1, e1, v1, n), l2 = lire_horloges(f2, e2, v2, n);
        VERIFIER(l1 > 5000 && l2 == l1);
        VERIFIER(memcmp(v1, v2, 9 * n * sizeof *v1) == 0 && memcmp(e1, e2, 9 * n * sizeof *e1) == 0);
        vp_scene_liberer(s);
    }
    vp_reel_flux_fermer(flux);
    fclose(f1);
    fclose(f2);
    free(e1);
    free(e2);
    free(v1);
    free(v2);
    free(s);
}

/* Une tranche n'est pas la scène : l'écrire lirait au-delà des tableaux. Le dossier donné ne peut pas être créé : sans
 * le refus, une date lue hors des tableaux ferait écrire un fichier par jour, jusqu'au disque plein. */
static void une_scene_lue_par_tranches_ne_s_ecrit_pas_en_fichiers(void)
{
    char err[600];
    vp_scene *s = calloc(1, sizeof *s);
    VERIFIER(s != nullptr);
    if (!s) return;
    vp_reel_demande d;
    demande_de(dossier_essai, &d);
    vp_reel_flux *flux = nullptr;
    int rc = vp_reel_flux_ouvrir(&d, 170, s, nullptr, &flux, err, sizeof err);
    VERIFIER(rc == GC_OK);
    if (rc == GC_OK) {
        VERIFIER(s->n_stock < s->n);
        for (size_t k = 0; k < 340; k += 170) {
            VERIFIER(vp_reel_flux_avancer(flux, s, k, err, sizeof err) == GC_OK && s->k0 == k);
            VERIFIER(vp_reel_exporter(s, "/dev/null/jamais-ecrit", err, sizeof err) == GC_ERR_ARG && strstr(err, "tranches") != nullptr);
        }
        vp_scene_liberer(s);
    }
    vp_reel_flux_fermer(flux);
    free(s);
}

/* Retire des fichiers de mesures d'un dossier les canaux GLONASS de l'en-tête (la ligne devient un commentaire). */
static size_t effacer_canaux(const char *dossier)
{
    size_t n = 0;
    DIR *d = opendir(dossier);
    if (!d) return 0;
    for (struct dirent *e; (e = readdir(d));) {
        if (!strstr(e->d_name, ".rnx")) continue;
        char chemin[900], ligne[200];
        snprintf(chemin, sizeof chemin, "%s/%s", dossier, e->d_name);
        FILE *f = fopen(chemin, "r+");
        if (!f) continue;
        long debut = 0;
        while (fgets(ligne, sizeof ligne, f) && !strstr(ligne, "END OF HEADER")) {
            if (strstr(ligne, "GLONASS SLOT / FRQ #")) {
                fseek(f, debut + 60, SEEK_SET);
                fputs("COMMENT             ", f);
                fseek(f, 0, SEEK_CUR);
                fseek(f, debut + (long)strlen(ligne), SEEK_SET);
                n++;
            }
            debut = ftell(f);
        }
        fclose(f);
    }
    closedir(d);
    return n;
}

static void ramener_l_horloge_deplace_le_code_et_la_phase_glonass_ensemble_sans_canal_dans_l_en_tete(void)
{
    vp_reglages_scene r = {.scenario = VP_SC_CALME, .maille_km = 30.0, .graine = 5, .chauffe_s = 30.0, .duree_s = 60.0, .distances_km = {7.5}, .n_rovers = 1,
                           .systemes = VP_SYS_TOUT};
    vp_scene *s = calloc(1, sizeof *s);
    char dossier[64] = "build/t-reel-canal-XXXXXX", obs[200], err[600] = "";
    bool pret = s && mkdtemp(dossier) && vp_scene_creer(&r, s) == GC_OK;
    VERIFIER(pret);
    if (!pret) {
        free(s);
        return;
    }
    VERIFIER(vp_reel_exporter(s, dossier, err, sizeof err) == GC_OK);
    vp_reel_demande d;
    demande_de(dossier, &d);
    d.duree_s = 90.0;
    d.systemes = VP_SYS_TOUT;
    d.horloges_ramenees = true;
    d.n_rovers = 1;
    d.rovers[0] = "B001";
    vp_reel_station_seule avec, sans;
    int ra = vp_reel_station(&d, nullptr, &avec, err, sizeof err);
    snprintf(obs, sizeof obs, "%s/obs/2026/304", dossier);
    VERIFIER(effacer_canaux(obs) > 0);
    int rb = vp_reel_station(&d, nullptr, &sans, err, sizeof err);
    VERIFIER(ra == GC_OK && rb == GC_OK);
    if (ra == GC_OK && rb == GC_OK) {
        size_t glonass = 0;
        double pire_code = 0.0, pire_phase = 0.0;
        for (size_t k = 0; k < avec.n && k < sans.n; k++) {
            VERIFIER(avec.obs[k].n_sats == sans.obs[k].n_sats);
            for (size_t i = 0; i < avec.obs[k].n_sats; i++) {
                const ge_sat_obs *x = &avec.obs[k].sats[i], *y = ge_epoch_obs_sat(&sans.obs[k], x->sat);
                VERIFIER(y && y->n_signals == x->n_signals && y->has_glo_channel == x->has_glo_channel);
                for (size_t q = 0; y && q < x->n_signals && q < y->n_signals; q++) {
                    if (x->sat.sys == GC_GLONASS) glonass++;
                    pire_code = fmax(pire_code, fabs(x->signals[q].code - y->signals[q].code));
                    pire_phase = fmax(pire_phase, fabs(x->signals[q].phase - y->signals[q].phase));
                }
            }
        }
        printf("      %zu signaux GLONASS, écart avec et sans canal dans l'en-tête : code %.4f m, phase %.4f cycle\n", glonass, pire_code, pire_phase);
        VERIFIER(glonass > 200 && pire_code == 0.0 && pire_phase == 0.0);
    }
    if (ra == GC_OK) vp_reel_station_liberer(&avec);
    if (rb == GC_OK) vp_reel_station_liberer(&sans);
    vp_scene_liberer(s);
    free(s);
    effacer(dossier);
}

static void les_pannes_libres_se_posent_par_le_temps_sur_une_scene_entiere_ou_par_tranches(void)
{
    char err[600];
    vp_scene *calme = calloc(1, sizeof *calme), *s = calloc(1, sizeof *s);
    VERIFIER(calme && s);
    if (!calme || !s) return;
    vp_reel_demande d;
    demande_de(dossier_essai, &d);
    VERIFIER(vp_reel_creer(&d, calme, nullptr, err, sizeof err) == GC_OK);
    /* Un saut de 5 cm vers l'est à 100 s sur B002, une dérive de 1 mm/s vers le haut pendant 60 s à partir de 200 s
     * sur B004, un silence de 40 s à 300 s sur B005 : les bases sont données par leur nom. */
    vp_reglages_scene pannes = {.graine = 1, .n_pannes = 3};
    pannes.pannes[0] = (vp_panne){.genre = VP_PANNE_SAUT, .debut_s = 100.0, .enu = {0.05, 0.0, 0.0}};
    pannes.pannes[1] = (vp_panne){.genre = VP_PANNE_DERIVE, .debut_s = 200.0, .duree_s = 60.0, .enu = {0.0, 0.0, 0.001}};
    pannes.pannes[2] = (vp_panne){.genre = VP_PANNE_SILENCE, .debut_s = 300.0, .duree_s = 40.0};
    d.pannes = &pannes;
    d.pannes_noms[0] = "B002";
    d.pannes_noms[1] = "B004";
    d.pannes_noms[2] = "B005";
    for (int par_tranches = 0; par_tranches < 2; par_tranches++) {
        vp_reel_flux *flux = nullptr;
        int rc = par_tranches ? vp_reel_flux_ouvrir(&d, 130, s, nullptr, &flux, err, sizeof err) : vp_reel_creer(&d, s, nullptr, err, sizeof err);
        VERIFIER(rc == GC_OK);
        if (rc != GC_OK) continue;
        VERIFIER(strstr(s->journal, "pannes libres : 3") != nullptr);
        size_t b2 = recepteur_de(s, "B002"), b4 = recepteur_de(s, "B004"), b5 = recepteur_de(s, "B005"), c = s->chauffe, vus = 0;
        VERIFIER(b2 < VP_N_BASES && b4 < VP_N_BASES && b5 < VP_N_BASES);
        VERIFIER(s->reglages.pannes[0].base == b2 && s->reglages.pannes[1].base == b4 && s->reglages.pannes[2].base == b5);
        for (size_t k = 0; k < s->n; k++) {
            if (par_tranches) VERIFIER(vp_reel_flux_avancer(flux, s, k, err, sizeof err) == GC_OK);
            double m, a, t = (double)k - (double)c;
            const double saut[3] = {0.05, 0.0, 0.0};
            if (ecart_de_code(calme, s, b2, k, saut, &m, &a)) {
                VERIFIER(fabs(m - (t >= 100.0 ? a : 0.0)) < 1e-7); /* à l'arrondi d'une distance de 2·10⁷ m près */
                if (t >= 100.0) VERIFIER(fabs(a) > 1e-4);
                vus++;
            }
            double monte = t < 200.0 ? 0.0 : (t > 260.0 ? 0.06 : 0.001 * (t - 200.0));
            const double derive[3] = {0.0, 0.0, monte};
            if (ecart_de_code(calme, s, b4, k, derive, &m, &a)) {
                VERIFIER(fabs(m - a) < 1e-7);
                if (t > 260.0) VERIFIER(a < -0.03); /* l'antenne monte : la distance au satellite le plus haut diminue */
            }
            bool muette = t >= 300.0 && t < 340.0;
            if (k >= c) VERIFIER((vp_scene_base(s, b5, k) == nullptr) == muette);
            /* Les autres bases ne sont pas touchées. */
            const double rien[3] = {0.0, 0.0, 0.0};
            size_t autre = b2 == 0 || b4 == 0 || b5 == 0 ? (b2 == 6 || b4 == 6 || b5 == 6 ? 3 : 6) : 0;
            if (autre != b2 && autre != b4 && autre != b5 && ecart_de_code(calme, s, autre, k, rien, &m, &a)) VERIFIER(m == 0.0);
        }
        VERIFIER(vus > s->n / 2);
        vp_scene_liberer(s);
        vp_reel_flux_fermer(flux);
    }
    /* Une base qui n'est pas dans la scène : refus, avec son nom. */
    d.pannes_noms[1] = "ZZZZ";
    VERIFIER(vp_reel_creer(&d, s, nullptr, err, sizeof err) == GC_ERR_ARG && strstr(err, "ZZZZ") != nullptr);
    vp_scene_liberer(calme);
    free(calme);
    free(s);
}

/* Une scène lue par tranches ne sait pas poser la panne d'un scénario nommé : elle doit le dire, pas rendre un jeu
 * sans panne sous le nom d'une panne (piège rencontré le 24/11/2026 : 32 rejeux « base-saute » sans saut). */
static void un_derangement_impossible_par_tranches_est_refuse_avec_sa_raison(void)
{
    char err[600];
    vp_scene *s = calloc(1, sizeof *s);
    VERIFIER(s != nullptr);
    if (!s) return;
    vp_reel_demande d;
    demande_de(dossier_essai, &d);
    size_t total = (size_t)(d.chauffe_s + d.duree_s);
    for (size_t sc = 0; sc < VP_N_SCENARIOS; sc++) {
        vp_reel_flux *flux = (vp_reel_flux *)s; /* doit être remis à nul en cas de refus */
        d.scenario = (vp_scenario)sc;
        err[0] = '\0';
        int rc = vp_reel_flux_ouvrir(&d, 130, s, nullptr, &flux, err, sizeof err);
        if (sc <= VP_SC_GRADIENT) {
            /* Calme, agitée, gradient : sur le réel ce ne sont que des noms de rangée, rien n'est posé. */
            VERIFIER(rc == GC_OK && flux != nullptr);
            if (rc == GC_OK) {
                VERIFIER(strcmp(s->journal, "aucun dérangement") == 0);
                vp_scene_liberer(s);
                vp_reel_flux_fermer(flux);
            }
        } else {
            VERIFIER(rc == GC_ERR_ARG && flux == nullptr);
            VERIFIER(strstr(err, VP_SCENARIOS[sc]) != nullptr && strstr(err, "--panne") != nullptr && strstr(err, "--tranches") != nullptr);
            if (rc == GC_OK) {
                vp_scene_liberer(s);
                vp_reel_flux_fermer(flux);
            }
        }
        /* La même demande avec une tranche qui couvre toute la scène : lue d'un bloc, donc acceptée (la scène
         * d'essai est trop courte pour que tous les scénarios y posent leur panne : seul le saut de la base, qui
         * l'écrit toujours au journal, est regardé). */
        flux = nullptr;
        rc = vp_reel_flux_ouvrir(&d, total, s, nullptr, &flux, err, sizeof err);
        VERIFIER(rc == GC_OK && flux != nullptr);
        if (rc == GC_OK) {
            VERIFIER(s->k0 == 0 && s->n_stock == s->n);
            if (sc <= VP_SC_GRADIENT) VERIFIER(strcmp(s->journal, "aucun dérangement") == 0);
            if (sc == VP_SC_BASE_SAUTE) VERIFIER(strstr(s->journal, "saut de") != nullptr);
            vp_scene_liberer(s);
            vp_reel_flux_fermer(flux);
        }
    }
    /* Les autres dérangements qui supposent la scène entière : refusés de même, chacun sous son nom. */
    d.scenario = VP_SC_CALME;
    const struct {
        vp_reglages_scene r;
        const char *mot;
    } cas[] = {
        {{.graine = 1, .sauts_cycles_s = 300.0}, "sauts de cycle"},
        {{.graine = 1, .has_silence = true, .silence_base = 1, .silence_debut_s = 10.0, .silence_duree_s = 20.0}, "silence"},
        {{.graine = 1, .sans_centre = true}, "sans sa base centrale"},
        {{.graine = 1, .voisine_faible = 2}, "voisine faible"},
    };
    for (size_t k = 0; k < sizeof cas / sizeof cas[0]; k++) {
        vp_reel_flux *flux = nullptr;
        d.pannes = &cas[k].r;
        err[0] = '\0';
        int rc = vp_reel_flux_ouvrir(&d, 130, s, nullptr, &flux, err, sizeof err);
        VERIFIER(rc == GC_ERR_ARG && flux == nullptr && strstr(err, cas[k].mot) != nullptr);
        if (rc == GC_OK) {
            vp_scene_liberer(s);
            vp_reel_flux_fermer(flux);
        }
    }
    /* Des réglages de scène sans dérangement ne gênent pas. */
    vp_reglages_scene neutre = {.graine = 1};
    vp_reel_flux *flux = nullptr;
    d.pannes = &neutre;
    int rc = vp_reel_flux_ouvrir(&d, 130, s, nullptr, &flux, err, sizeof err);
    VERIFIER(rc == GC_OK);
    if (rc == GC_OK) {
        vp_scene_liberer(s);
        vp_reel_flux_fermer(flux);
    }
    free(s);
}

/* Le rang d'une station se demande à la scène : elle range les bases par distance au premier rover, pas dans
 * l'ordre de la demande. */
static void le_rang_d_une_station_est_celui_de_la_scene_pas_celui_de_la_demande(void)
{
    char err[600];
    vp_scene *s = calloc(1, sizeof *s);
    VERIFIER(s != nullptr);
    if (!s) return;
    vp_reel_demande d;
    demande_de(dossier_essai, &d);
    int rc = vp_reel_creer(&d, s, nullptr, err, sizeof err);
    VERIFIER(rc == GC_OK);
    if (rc == GC_OK) {
        size_t deplacees = 0;
        bool vu[VP_N_BASES + 2] = {false};
        for (size_t q = 0; q < VP_N_BASES + 2; q++) {
            const char *nom = q < VP_N_BASES ? d.bases[q] : d.rovers[q - VP_N_BASES];
            size_t k = vp_reel_rang(s, nom);
            VERIFIER(k != SIZE_MAX && k == recepteur_de(s, nom) && (k < VP_N_BASES) == (q < VP_N_BASES));
            if (k == SIZE_MAX) continue;
            VERIFIER(!vu[k]);
            vu[k] = true;
            if (k != q) deplacees++;
            if (q >= VP_N_BASES) VERIFIER(k == q); /* les rovers gardent leur ordre */
        }
        VERIFIER(deplacees >= 2); /* la scène d'essai ne garde pas l'ordre de la demande : sinon l'essai ne dirait rien */
        VERIFIER(vp_reel_rang(s, "b003") == recepteur_de(s, "B003"));
        VERIFIER(vp_reel_rang(s, "ZZZZ") == SIZE_MAX && vp_reel_rang(s, "B00") == SIZE_MAX && vp_reel_rang(s, nullptr) == SIZE_MAX && vp_reel_rang(nullptr, "B003") == SIZE_MAX);
        vp_scene_liberer(s);
    }
    free(s);
}

static void une_base_sans_fichier_est_muette_un_rover_sans_fichier_est_refuse_et_les_pannes_s_appliquent(void)
{
    char err[600], chemin[200];
    vp_scene *s = calloc(1, sizeof *s), *calme = calloc(1, sizeof *calme);
    VERIFIER(s && calme);
    if (!s || !calme) return;
    vp_reel_demande d;
    demande_de(dossier_essai, &d);
    VERIFIER(vp_reel_creer(&d, calme, nullptr, err, sizeof err) == GC_OK);
    /* Pannes : la base la plus proche du premier rover se tait 50 s, et des sauts de cycle sont semés. */
    vp_reglages_scene pannes = {.graine = 5, .has_silence = true, .silence_base = 0, .silence_debut_s = 100.0, .silence_duree_s = 50.0, .sauts_cycles_s = 60.0};
    d.pannes = &pannes;
    int rc = vp_reel_creer(&d, s, nullptr, err, sizeof err);
    VERIFIER(rc == GC_OK);
    if (rc == GC_OK) {
        VERIFIER(strstr(s->journal, "sauts de cycle semés") != nullptr);
        VERIFIER(vp_scene_base(s, 0, s->chauffe + 99) != nullptr && vp_scene_base(s, 0, s->chauffe + 100) == nullptr &&
                 vp_scene_base(s, 0, s->chauffe + 149) == nullptr && vp_scene_base(s, 0, s->chauffe + 150) != nullptr);
        /* Un saut semé décale la phase d'un nombre entier (ou d'un demi) de cycles, et rien d'autre. */
        size_t decales = 0;
        for (size_t b = 0; b < VP_N_BASES; b++) {
            const ge_epoch_obs *x = &calme->run.receivers[b].obs[s->n - 1], *y = &s->run.receivers[b].obs[s->n - 1];
            VERIFIER(x->n_sats == y->n_sats);
            for (size_t i = 0; i < x->n_sats && i < y->n_sats; i++)
                for (size_t q = 0; q < x->sats[i].n_signals; q++) {
                    double dphi = y->sats[i].signals[q].phase - x->sats[i].signals[q].phase;
                    VERIFIER(fabs(2.0 * dphi - round(2.0 * dphi)) < 1e-6 && y->sats[i].signals[q].code == x->sats[i].signals[q].code);
                    if (fabs(dphi) > 0.4) decales++;
                }
        }
        VERIFIER(decales >= 3);
        vp_scene_liberer(s);
    }
    vp_scene_liberer(calme);
    /* La base B003 perd ses fichiers : elle est muette du début à la fin, la scène se construit. */
    snprintf(chemin, sizeof chemin, "%s/obs/2026/304/B00300SIM_R_20263041000_15M_01S_MO.rnx", dossier_essai);
    VERIFIER(unlink(chemin) == 0);
    d.pannes = nullptr;
    vp_reel_bilan bilan;
    rc = vp_reel_creer(&d, s, &bilan, err, sizeof err);
    VERIFIER(rc == GC_OK);
    if (rc == GC_OK) {
        size_t b = recepteur_de(s, "B003");
        VERIFIER(b < VP_N_BASES && bilan.st[b].epoques == 0 && vp_scene_base(s, b, s->n / 2) == nullptr);
        vp_scene_liberer(s);
    }
    /* Une station absente des coordonnées de la semaine prend celle du fichier de complément, et c'est dit. */
    {
        char crd[200], comp[200], ligne[300], sauve[300] = "";
        snprintf(crd, sizeof crd, "%s/coord/IGS14_2026-304.CRD", dossier_essai);
        snprintf(comp, sizeof comp, "%s/coord/complement.CRD", dossier_essai);
        /* La ligne de B005 passe du fichier de la semaine au fichier de complément. */
        FILE *f = fopen(crd, "r"), *g = fopen("build/t-reel-crd.tmp", "w");
        VERIFIER(f != nullptr && g != nullptr);
        if (f && g) {
            while (fgets(ligne, sizeof ligne, f)) {
                if (strstr(ligne, " B005 ")) snprintf(sauve, sizeof sauve, "%s", ligne);
                else fputs(ligne, g);
            }
        }
        if (f) fclose(f);
        if (g) fclose(g);
        VERIFIER(sauve[0] != '\0' && rename("build/t-reel-crd.tmp", crd) == 0);
        rc = vp_reel_creer(&d, s, &bilan, err, sizeof err);
        VERIFIER(rc == GC_NONE && strstr(err, "B005") != nullptr); /* sans complément : refus */
        f = fopen(comp, "w");
        VERIFIER(f != nullptr);
        if (f) {
            fprintf(f, "Complément\n----\nLOCAL GEODETIC DATUM: SCENE             EPOCH: 2026-11-04 12:00:00\n\nNUM  STATION NAME           X (M)          Y (M)          Z (M)     FLAG\n\n%s", sauve);
            fclose(f);
        }
        rc = vp_reel_creer(&d, s, &bilan, err, sizeof err);
        VERIFIER(rc == GC_OK);
        if (rc == GC_OK) {
            size_t b5 = recepteur_de(s, "B005"), b4 = recepteur_de(s, "B004");
            VERIFIER(b5 < VP_N_BASES && bilan.st[b5].coordonnee_de_complement && !bilan.st[b4].coordonnee_de_complement);
            VERIFIER(vp_scene_base(s, b5, s->n / 2) != nullptr);
            vp_scene_liberer(s);
        }
        /* La ligne revient dans le fichier de la semaine pour la suite de l'essai. */
        VERIFIER(unlink(comp) == 0);
        f = fopen(crd, "a");
        VERIFIER(f != nullptr);
        if (f) {
            fputs(sauve, f);
            fclose(f);
        }
    }
    /* Un rover sans fichier, une station inconnue, une station donnée deux fois : refus. */
    snprintf(chemin, sizeof chemin, "%s/obs/2026/304/R00100SIM_R_20263041000_15M_01S_MO.rnx", dossier_essai);
    VERIFIER(unlink(chemin) == 0);
    VERIFIER(vp_reel_creer(&d, s, nullptr, err, sizeof err) == GC_NONE && strstr(err, "R001") != nullptr);
    d.n_rovers = 1;
    d.rovers[0] = "ZZZZ";
    VERIFIER(vp_reel_creer(&d, s, nullptr, err, sizeof err) == GC_NONE && strstr(err, "ZZZZ") != nullptr);
    d.rovers[0] = "B002";
    VERIFIER(vp_reel_creer(&d, s, nullptr, err, sizeof err) == GC_ERR_ARG);
    d.rovers[0] = "R000";
    d.dossier = "build/dossier-qui-n-existe-pas";
    VERIFIER(vp_reel_creer(&d, s, nullptr, err, sizeof err) == GC_NONE);
    free(s);
    free(calme);
}

/* ---- Une station seule --------------------------------------------------------------------- */

static bool memes_mesures(const ge_epoch_obs *a, const ge_epoch_obs *b, bool verrous)
{
    if (a->n_sats != b->n_sats) return false;
    for (size_t i = 0; i < a->n_sats; i++) {
        const ge_sat_obs *sb = ge_epoch_obs_sat(b, a->sats[i].sat);
        if (!sb || sb->n_signals != a->sats[i].n_signals) return false;
        for (size_t q = 0; q < a->sats[i].n_signals; q++) {
            const ge_obs_signal *x = &a->sats[i].signals[q], *y = ge_sat_obs_signal(sb, x->sig);
            if (!y || x->code != y->code || x->phase != y->phase || x->cnr != y->cnr) return false;
            if (verrous && (x->lock_ms != y->lock_ms || x->has_lock != y->has_lock)) return false;
        }
    }
    return true;
}

static void une_station_seule_est_lue_comme_dans_la_scene_et_ses_verrouillages_se_suivent(void)
{
    char err[600];
    vp_scene *s = calloc(1, sizeof *s);
    VERIFIER(s != nullptr);
    if (!s) return;
    vp_reel_demande d;
    demande_de(dossier_essai, &d);
    int rc = vp_reel_creer(&d, s, nullptr, err, sizeof err);
    VERIFIER(rc == GC_OK);
    if (rc != GC_OK) {
        free(s);
        return;
    }
    size_t r = recepteur_de(s, "R000"), total = s->n;
    VERIFIER(r != SIZE_MAX);
    /* La même station, seule, sur la même fenêtre : mêmes mesures, mêmes temps de verrouillage, même repère. */
    vp_reel_demande d1 = {.dossier = dossier_essai, .annee = 2026, .mois = 10, .jour = 31, .heure = 10, .minute = 0, .duree_s = (double)total, .n_rovers = 1, .sans_antennes = true};
    d1.rovers[0] = "r000"; /* la casse ne compte pas */
    vp_reel_station_seule st;
    rc = vp_reel_station(&d1, nullptr, &st, err, sizeof err);
    VERIFIER(rc == GC_OK);
    if (rc == GC_OK && r != SIZE_MAX) {
        double p[3];
        ge_geodetic_to_ecef(s->recepteurs[r].marker, p);
        VERIFIER(st.n == total && st.epoques == total - DECALAGE && fabs(st.pos[0] - p[0]) < 1e-4 && fabs(st.pos[2] - p[2]) < 1e-4);
        VERIFIER(ge_nav_store_len(&st.nav) > 20);
        VERIFIER(strncmp(st.antenne, "SIMNULL", 7) == 0);
        size_t differents = 0;
        for (size_t k = 0; k < total; k++) {
            if (!memes_mesures(&s->run.receivers[r].obs[k], &st.obs[k], true)) differents++;
            VERIFIER(st.verite[k].n_sats == st.obs[k].n_sats);
        }
        VERIFIER(differents == 0);
        VERIFIER(st.obs[0].n_sats == 0 && st.obs[DECALAGE].n_sats > 4 && st.verite[DECALAGE].sats[0].el > 0.05);
        /* Lue en deux fenêtres qui se suivent : avec la suite, les temps de verrouillage continuent ; sans elle,
         * la seconde fenêtre repart de zéro sur tous ses signaux. */
        vp_reel_demande da = d1, db = d1;
        da.duree_s = 300.0;
        db.minute = 5;
        db.duree_s = (double)(total - 300);
        vp_reel_station_seule a, b, c;
        void *suite = nullptr;
        int ra = vp_reel_station(&da, &suite, &a, err, sizeof err), rb = vp_reel_station(&db, &suite, &b, err, sizeof err);
        int rc2 = vp_reel_station(&db, nullptr, &c, err, sizeof err);
        VERIFIER(ra == GC_OK && rb == GC_OK && rc2 == GC_OK && suite != nullptr);
        if (ra == GC_OK && rb == GC_OK && rc2 == GC_OK) {
            VERIFIER(a.n == 300 && b.n == total - 300);
            size_t ecarts = 0, zeros = 0, signaux = 0;
            for (size_t k = 0; k < a.n; k++) ecarts += !memes_mesures(&st.obs[k], &a.obs[k], true);
            for (size_t k = 0; k < b.n; k++) ecarts += !memes_mesures(&st.obs[300 + k], &b.obs[k], true);
            VERIFIER(ecarts == 0);
            for (size_t k = 0; k < c.n; k++) VERIFIER(memes_mesures(&st.obs[300 + k], &c.obs[k], false));
            for (size_t i = 0; i < c.obs[0].n_sats; i++)
                for (size_t q = 0; q < c.obs[0].sats[i].n_signals; q++) {
                    signaux++;
                    if (c.obs[0].sats[i].signals[q].lock_ms == 0) zeros++;
                }
            VERIFIER(signaux > 10 && zeros == signaux);
            VERIFIER(b.obs[0].sats[0].signals[0].lock_ms >= 200000);
        }
        if (ra == GC_OK) vp_reel_station_liberer(&a);
        if (rb == GC_OK) vp_reel_station_liberer(&b);
        if (rc2 == GC_OK) vp_reel_station_liberer(&c);
        free(suite);
        vp_reel_station_liberer(&st);
        VERIFIER(st.n == 0 && st.obs == nullptr);
    }
    /* Refus. */
    VERIFIER(vp_reel_station(nullptr, nullptr, &st, err, sizeof err) == GC_ERR_NULL && vp_reel_station(&d1, nullptr, nullptr, err, sizeof err) == GC_ERR_NULL);
    vp_reel_demande faux = d1;
    faux.duree_s = 0.0;
    VERIFIER(vp_reel_station(&faux, nullptr, &st, err, sizeof err) == GC_ERR_ARG);
    faux = d1;
    faux.duree_s = 86401.0;
    VERIFIER(vp_reel_station(&faux, nullptr, &st, err, sizeof err) == GC_ERR_ARG);
    faux = d1;
    faux.rovers[0] = "R00";
    VERIFIER(vp_reel_station(&faux, nullptr, &st, err, sizeof err) == GC_ERR_ARG);
    faux = d1;
    faux.rovers[0] = "ZZZZ";
    VERIFIER(vp_reel_station(&faux, nullptr, &st, err, sizeof err) == GC_NONE && strstr(err, "ZZZZ") != nullptr && st.n == 0);
    faux = d1;
    faux.dossier = "build/dossier-qui-n-existe-pas";
    VERIFIER(vp_reel_station(&faux, nullptr, &st, err, sizeof err) == GC_NONE && strstr(err, "coordonnées") != nullptr);
    vp_reel_station_liberer(nullptr);
    vp_scene_liberer(s);
    free(s);
}

static size_t sats_du_systeme(const ge_epoch_obs *e, gc_constellation sys)
{
    size_t n = 0;
    for (size_t i = 0; i < e->n_sats; i++) n += e->sats[i].sat.sys == sys ? 1 : 0;
    return n;
}

static void une_scene_a_quatre_constellations_se_relit_des_fichiers_et_une_station_se_rejoue_sous_plusieurs_profils(void)
{
    /* Scène simulée à quatre constellations, un rover sous trois profils (GE, GEC, GER : trois récepteurs tirés des
     * mêmes mesures), écrite en fichiers puis relue. */
    vp_reglages_scene r = {.scenario = VP_SC_CALME, .maille_km = 30.0, .graine = 3, .chauffe_s = 60.0, .duree_s = 240.0, .distances_km = {7.5}, .n_rovers = 1, .systemes = VP_SYS_TOUT};
    VERIFIER(vp_profils_lire("GE,GEC,GER", r.profils_liste, &r.n_profils) == GC_OK);
    vp_scene *s1 = calloc(1, sizeof *s1), *s2 = calloc(1, sizeof *s2), *s3 = calloc(1, sizeof *s3);
    char dossier[64];
    snprintf(dossier, sizeof dossier, "build/t-reel-4c-XXXXXX");
    VERIFIER(s1 && s2 && s3 && mkdtemp(dossier) != nullptr);
    if (!s1 || !s2 || !s3 || vp_scene_creer(&r, s1) != GC_OK) {
        VERIFIER(false);
        return;
    }
    char err[600];
    VERIFIER(vp_reel_exporter(s1, dossier, err, sizeof err) == GC_OK);
    vp_reel_demande d;
    demande_de(dossier, &d);
    d.chauffe_s = 60.0 + DECALAGE;
    d.duree_s = 240.0;
    d.systemes = VP_SYS_TOUT;
    d.n_rovers = 3;
    d.rovers[2] = "R002";
    vp_reel_bilan bilan;
    int rc = vp_reel_creer(&d, s2, &bilan, err, sizeof err);
    VERIFIER(rc == GC_OK);
    if (rc != GC_OK) fprintf(stderr, "  %s\n", err);
    if (rc == GC_OK) {
        VERIFIER(s2->reglages.systemes == VP_SYS_TOUT && s2->run.n_receivers == VP_N_BASES + 3);
        /* Mêmes mesures qu'en simulation, à l'arrondi du RINEX près, pour les quatre constellations ; GLONASS garde son
         * canal de fréquence ; BeiDou garde ses trois fréquences sur les bases. */
        size_t compares[4] = {0}, absents = 0;
        for (size_t k2 = 0; k2 < s2->run.n_receivers; k2++) {
            size_t k1 = recepteur_de(s1, s2->recepteurs[k2].name.s);
            VERIFIER(k1 != SIZE_MAX);
            if (k1 == SIZE_MAX) continue;
            for (size_t j = 0; j < s1->n; j += 11) {
                const ge_epoch_obs *a = &s1->run.receivers[k1].obs[j], *b = &s2->run.receivers[k2].obs[j + DECALAGE];
                for (size_t i = 0; i < a->n_sats; i++) {
                    const ge_sat_obs *sa = &a->sats[i], *sb = ge_epoch_obs_sat(b, sa->sat);
                    if (!sb) {
                        absents++;
                        continue;
                    }
                    VERIFIER(sb->n_signals == sa->n_signals);
                    if (sa->sat.sys == GC_GLONASS) VERIFIER(sb->has_glo_channel && sb->glo_channel == sa->glo_channel);
                    if (sa->sat.sys == GC_BEIDOU && k1 < VP_N_BASES) VERIFIER(sb->n_signals == 3);
                    for (size_t q = 0; q < sa->n_signals; q++) {
                        const ge_obs_signal *x = &sa->signals[q], *y = ge_sat_obs_signal(sb, x->sig);
                        VERIFIER(y != nullptr);
                        if (!y) continue;
                        VERIFIER(fabs(x->code - y->code) < 6e-4 && fabs(x->phase - y->phase) < 6e-4 && y->has_lock);
                        compares[sa->sat.sys == GC_GPS ? 0 : sa->sat.sys == GC_GALILEO ? 1 : sa->sat.sys == GC_BEIDOU ? 2 : 3]++;
                    }
                }
            }
        }
        VERIFIER(compares[0] > 2000 && compares[1] > 2000 && compares[2] > 2000 && compares[3] > 1000 && absents * 100 < compares[0]);
        /* Les rovers relus ne portent que les constellations de leur fichier. */
        const ge_epoch_obs *ge = &s2->run.receivers[VP_N_BASES].obs[100], *gec = &s2->run.receivers[VP_N_BASES + 1].obs[100], *ger = &s2->run.receivers[VP_N_BASES + 2].obs[100];
        VERIFIER(sats_du_systeme(ge, GC_BEIDOU) == 0 && sats_du_systeme(ge, GC_GLONASS) == 0 && sats_du_systeme(gec, GC_BEIDOU) >= 4 && sats_du_systeme(gec, GC_GLONASS) == 0 &&
                 sats_du_systeme(ger, GC_GLONASS) >= 4 && sats_du_systeme(ger, GC_BEIDOU) == 0);
    }
    /* La même station (R001, qui porte GPS, Galileo et BeiDou) rejouée sous trois profils : mêmes mesures, les
     * constellations en trop retirées. Sans l'option des constellations, la scène reste GPS + Galileo. */
    vp_reel_demande d3;
    demande_de(dossier, &d3);
    d3.chauffe_s = 60.0 + DECALAGE;
    d3.duree_s = 240.0;
    d3.systemes = VP_SYS_TOUT;
    d3.n_rovers = 3;
    d3.rovers[0] = d3.rovers[1] = d3.rovers[2] = "R001";
    d3.profils[0] = VP_SYS_G;
    d3.profils[1] = VP_SYS_G | VP_SYS_E;
    d3.profils[2] = VP_SYS_G | VP_SYS_E | VP_SYS_C;
    int rc3 = vp_reel_creer(&d3, s3, nullptr, err, sizeof err);
    VERIFIER(rc3 == GC_OK);
    if (rc3 == GC_OK && rc == GC_OK) {
        VERIFIER(s3->reglages.profils[0] == VP_SYS_G && s3->reglages.profils[2] == (VP_SYS_G | VP_SYS_E | VP_SYS_C));
        size_t egaux = 0;
        for (size_t j = DECALAGE; j < s3->n; j += 13) {
            const ge_epoch_obs *g = &s3->run.receivers[VP_N_BASES].obs[j], *ge = &s3->run.receivers[VP_N_BASES + 1].obs[j], *gec = &s3->run.receivers[VP_N_BASES + 2].obs[j];
            const ge_epoch_obs *fichier = &s2->run.receivers[VP_N_BASES + 1].obs[j];
            VERIFIER(sats_du_systeme(g, GC_GALILEO) == 0 && sats_du_systeme(g, GC_BEIDOU) == 0 && sats_du_systeme(ge, GC_BEIDOU) == 0 && sats_du_systeme(ge, GC_GALILEO) >= 4);
            VERIFIER(gec->n_sats == fichier->n_sats && g->n_sats == sats_du_systeme(fichier, GC_GPS));
            for (size_t i = 0; i < gec->n_sats; i++) {
                const ge_sat_obs *x = &gec->sats[i], *y = ge_epoch_obs_sat(fichier, x->sat), *z = ge_epoch_obs_sat(ge, x->sat);
                VERIFIER(y != nullptr && y->n_signals == x->n_signals);
                if (!y) continue;
                for (size_t q = 0; q < x->n_signals; q++) {
                    VERIFIER(x->signals[q].code == y->signals[q].code && x->signals[q].phase == y->signals[q].phase);
                    if (z) VERIFIER(z->signals[q].phase == x->signals[q].phase);
                    egaux++;
                }
            }
        }
        VERIFIER(egaux > 500);
        vp_scene_liberer(s3);
    }
    d3.systemes = 0;
    d3.profils[0] = d3.profils[1] = d3.profils[2] = 0;
    d3.n_rovers = 1;
    if (vp_reel_creer(&d3, s3, nullptr, err, sizeof err) == GC_OK) {
        VERIFIER(s3->reglages.systemes == VP_SYS_DEFAUT);
        for (size_t q = 0; q < s3->run.n_receivers; q++)
            VERIFIER(sats_du_systeme(&s3->run.receivers[q].obs[100], GC_BEIDOU) == 0 && sats_du_systeme(&s3->run.receivers[q].obs[100], GC_GLONASS) == 0 && sats_du_systeme(&s3->run.receivers[q].obs[100], GC_GPS) >= 4);
        vp_scene_liberer(s3);
    } else {
        VERIFIER(false);
    }
    /* Refus : la même station deux fois sous le même profil ; un profil hors de la scène ; une base aussi rover. */
    d3.systemes = VP_SYS_TOUT;
    d3.n_rovers = 2;
    d3.profils[0] = d3.profils[1] = VP_SYS_G;
    VERIFIER(vp_reel_creer(&d3, s3, nullptr, err, sizeof err) == GC_ERR_ARG);
    d3.profils[1] = 0;
    d3.rovers[1] = "B003";
    VERIFIER(vp_reel_creer(&d3, s3, nullptr, err, sizeof err) == GC_ERR_ARG);
    d3.n_rovers = 1;
    d3.systemes = VP_SYS_DEFAUT;
    d3.profils[0] = VP_SYS_C;
    VERIFIER(vp_reel_creer(&d3, s3, nullptr, err, sizeof err) == GC_ERR_ARG);
    if (rc == GC_OK) vp_scene_liberer(s2);
    vp_scene_liberer(s1);
    effacer(dossier);
    free(s1);
    free(s2);
    free(s3);
}

static void une_ephemeride_beidou_recue_en_fin_de_semaine_est_placee_dans_la_bonne_semaine(void)
{
    /* PR rtk-community/rtkc-hub#39 : un message 1042 porte, selon l'émetteur, la semaine d'émission ou celle de
     * toe. En fin de semaine BDT, une éphéméride dont le toe est au début de la semaine suivante doit être placée
     * juste après la réception, pas une semaine plus tôt (elle serait alors périmée et le satellite perdu). Vérifié
     * ici sur la bibliothèque que le banc lie. */
    ge_epoch samedi = ge_epoch_from_gps_civil(2026, 11, 21, 23, 30, 0.0);
    int64_t semaine;
    double sow;
    ge_epoch_to_bdt(samedi, &semaine, &sow);
    VERIFIER(sow > 604800.0 - 3600.0 && sow < 604800.0); /* dernière heure de la semaine BDT */
    ge_kepler_eph k = {.sat = gc_sat_new(GC_BEIDOU, 20), .source = GE_SRC_BDS_D1D2, .iode = 1, .iodc = 1, .sqrt_a = 5282.625, .e = 0.0012, .i0 = 0.9599,
                       .omega0 = 1.25, .omega = -0.6, .m0 = 0.4, .delta_n = 4.0e-9, .omega_dot = -7.0e-9, .af0 = 1.0e-4, .healthy = true};
    for (int cas = 0; cas < 3; cas++) {
        /* 0 : le message porte la semaine de toe (la suivante) ; 1 : il porte la semaine d'émission, toe à zéro ;
         * 2 : milieu de semaine, rien à déplacer. */
        ge_epoch recu = cas == 2 ? ge_epoch_from_bdt(semaine, 3.0 * 86400.0 + 3600.0) : samedi;
        ge_epoch attendu = cas == 2 ? ge_epoch_from_bdt(semaine, 3.0 * 86400.0) : ge_epoch_from_bdt(semaine + 1, 0.0);
        k.toe = k.toc = cas == 1 ? ge_epoch_from_bdt(semaine, 0.0) : attendu;
        uint8_t charge[256];
        size_t n = 0;
        VERIFIER(ge_eph_to_rtcm(&k, charge, sizeof charge, &n) == GC_OK && n > 0);
        ge_ephemeris e;
        int rc = ge_eph_from_rtcm(charge, n, recu, &e);
        VERIFIER(rc == GC_OK && !e.glonass && e.k.sat.sys == GC_BEIDOU && e.k.sat.prn == 20);
        if (rc != GC_OK) continue;
        if (fabs(ge_epoch_diff(e.k.toe, attendu)) > 1.0) fprintf(stderr, "  cas %d : toe à %.0f s de l'attendu\n", cas, ge_epoch_diff(e.k.toe, attendu));
        VERIFIER(fabs(ge_epoch_diff(e.k.toe, attendu)) < 1.0 && fabs(ge_epoch_diff(e.k.toc, attendu)) < 1.0);
        /* Le satellite se calcule à la réception : une orbite moyenne de BeiDou, à 27 900 km du centre de la Terre. */
        VERIFIER(fabs(ge_epoch_diff(e.k.toe, recu)) <= 3600.0);
        ge_sat_state x = ge_eph_state(&e, recu);
        double rayon = sqrt(x.pos[0] * x.pos[0] + x.pos[1] * x.pos[1] + x.pos[2] * x.pos[2]);
        VERIFIER(rayon > 27.5e6 && rayon < 28.3e6 && isfinite(x.clk));
    }
}

int main(void)
{
    ESSAI(les_fichiers_gzip_et_z_sont_decompresses_et_les_fichiers_abimes_refuses);
    ESSAI(le_rinex_2_en_clair_et_compresse_rendent_les_memes_mesures);
    ESSAI(un_recepteur_qui_suit_le_l2c_sans_l_aligner_est_corrige_d_un_quart_de_cycle);
    ESSAI(le_fichier_de_coordonnees_est_lu);
    ESSAI(l_indice_d_agitation_separe_un_ciel_calme_d_un_ciel_agite);
    ESSAI(une_ephemeride_beidou_recue_en_fin_de_semaine_est_placee_dans_la_bonne_semaine);
    snprintf(dossier_essai, sizeof dossier_essai, "build/t-reel-XXXXXX");
    if (!mkdtemp(dossier_essai)) {
        fprintf(stderr, "dossier d'essai impossible\n");
        return 1;
    }
    ESSAI(une_scene_ecrite_en_fichiers_est_relue_a_l_identique_et_se_joue_pareil);
    ESSAI(une_station_seule_est_lue_comme_dans_la_scene_et_ses_verrouillages_se_suivent);
    ESSAI(l_antenne_de_chaque_station_est_ramenee_a_une_antenne_nulle);
    ESSAI(une_scene_lue_par_tranches_rend_les_memes_mesures_et_le_meme_jeu);
    ESSAI(une_scene_lue_par_tranches_date_ses_horloges_du_debut);
    ESSAI(une_scene_lue_par_tranches_ne_s_ecrit_pas_en_fichiers);
    ESSAI(ramener_l_horloge_deplace_le_code_et_la_phase_glonass_ensemble_sans_canal_dans_l_en_tete);
    ESSAI(les_pannes_libres_se_posent_par_le_temps_sur_une_scene_entiere_ou_par_tranches);
    ESSAI(un_derangement_impossible_par_tranches_est_refuse_avec_sa_raison);
    ESSAI(le_rang_d_une_station_est_celui_de_la_scene_pas_celui_de_la_demande);
    ESSAI(une_base_sans_fichier_est_muette_un_rover_sans_fichier_est_refuse_et_les_pannes_s_appliquent);
    ESSAI(une_scene_a_quatre_constellations_se_relit_des_fichiers_et_une_station_se_rejoue_sous_plusieurs_profils);
    effacer(dossier_essai);
    printf("%d essais, %d échecs\n", essais, echecs);
    return echecs ? 1 : 0;
}
