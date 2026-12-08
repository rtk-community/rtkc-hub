/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Fabrique hors ligne : la station virtuelle (RINEX) et l'état du réseau rapporté à une base
 * maîtresse (CSV). Port de crates/gnss-vrs/src/repetition/fabrique.rs. */
#define _POSIX_C_SOURCE 200809L
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "gnss_codec/gc_rs.h"
#include "gnss_codec/gc_sat.h"
#include "gnss_vrs/gv_geometrie.h"
#include "gnss_vrs/gv_synthese.h"
#include "gv_repetition.h"

static ge_sv sv_s(const ge_string *s) { return ge_sv_of(s->s ? s->s : "", s->len); }

static double monotone(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

void gv_rep_station_du_coeur(const gv_rep_fichier *f, ge_net_station *st)
{
    ge_sv c = gv_rep_court(f);
    ge_net_station_new(st, c.p, c.n, f->arp);
    st->antenna = f->antenne;
    ge_sv r = ge_sv_trim(sv_s(&f->obs.header.receiver_type));
    st->receiver = r.p;
    st->receiver_len = r.n;
    gv_bandes_codes(&f->obs.header, st);
    st->has_l2_tracked = true;
    st->l2_tracked = (ge_l2_tracked){0};
    for (size_t k = 0; k < f->obs.n_epochs; k++) ge_l2_tracked_add(&st->l2_tracked, &f->obs.epochs[k]);
}

/* Signaux vus d'un système (ensemble trié, sans doublon). */
typedef struct {
    gc_constellation sys;
    gc_signal *s;
    size_t n, cap;
} vus_sys;

int gv_rep_types_vus(const ge_epoch_obs *e, size_t n, ge_rinex_obs_header *h)
{
    vus_sys v[GC_N_CONSTELLATIONS] = {0};
    int rc = GC_OK;
    for (size_t i = 0; rc == GC_OK && i < n; i++)
        for (size_t s = 0; rc == GC_OK && s < e[i].n_sats; s++) {
            const ge_sat_obs *so = &e[i].sats[s];
            int k = (int)so->sat.sys;
            if (k < 0 || k >= GC_N_CONSTELLATIONS) continue;
            vus_sys *w = &v[k];
            for (size_t x = 0; x < so->n_signals; x++) {
                gc_signal g = so->signals[x].sig;
                size_t lo = 0, hi = w->n;
                bool t = false;
                while (lo < hi) {
                    size_t m = lo + (hi - lo) / 2;
                    int c = gc_signal_cmp(w->s[m], g);
                    if (c == 0) {
                        t = true;
                        break;
                    }
                    if (c < 0) lo = m + 1;
                    else hi = m;
                }
                if (t) continue;
                if (w->n == w->cap) {
                    size_t nc = w->cap ? 2 * w->cap : 8;
                    gc_signal *gg = realloc(w->s, nc * sizeof *gg);
                    if (!gg) {
                        rc = GC_ERR_NOMEM;
                        break;
                    }
                    w->s = gg;
                    w->cap = nc;
                }
                memmove(w->s + lo + 1, w->s + lo, (w->n - lo) * sizeof *w->s);
                w->s[lo] = g;
                w->n++;
            }
        }
    for (int k = 0; k < GC_N_CONSTELLATIONS; k++) {
        if (rc == GC_OK && v[k].n) rc = ge_rinex_obs_header_add_sys(h, (gc_constellation)k);
        for (size_t x = 0; rc == GC_OK && x < v[k].n; x++) {
            char b[16];
            size_t l = gc_signal_format(v[k].s[x], b + 1, sizeof b - 1);
            if (l >= sizeof b - 1) l = sizeof b - 2;
            b[0] = 'C';
            rc = ge_rinex_obs_header_add_type(h, (gc_constellation)k, b, l + 1);
            b[0] = 'L';
            if (rc == GC_OK) rc = ge_rinex_obs_header_add_type(h, (gc_constellation)k, b, l + 1);
        }
        free(v[k].s);
    }
    return rc;
}

static const char *motif_court(gv_motif m)
{
    switch (m) {
    case GV_HORS_DU_RESEAU: return "hors du réseau";
    case GV_TRIANGLE_OUVERT: return "triangle ouvert";
    case GV_TROP_PEU_DE_SATELLITES: return "trop peu de satellites";
    }
    return "";
}

/* Index d'un fichier : secondes triées, la dernière époque d'une seconde l'emporte. */
typedef struct {
    int64_t sec;
    size_t i;
} cle_i;

static int cmp_cle(const void *a, const void *b)
{
    const cle_i *x = a, *y = b;
    if (x->sec != y->sec) return x->sec < y->sec ? -1 : 1;
    return x->i < y->i ? -1 : x->i > y->i;
}

static int cmp_i64(const void *a, const void *b)
{
    int64_t x = *(const int64_t *)a, y = *(const int64_t *)b;
    return (x > y) - (x < y);
}

/* Index (trié, dédoublonné) des époques retenues d'un fichier. */
static int indexer(const ge_rinex_obs *obs, int64_t debut, int64_t fin, bool tout, bool par_cle, cle_i **out, size_t *n)
{
    *out = malloc((obs->n_epochs + 1) * sizeof **out);
    *n = 0;
    if (!*out) return GC_ERR_NOMEM;
    for (size_t i = 0; i < obs->n_epochs; i++) {
        ge_epoch t = obs->epochs[i].t;
        int64_t s = gv_rep_sod(t);
        if (!tout && !(s >= debut && s < fin)) continue;
        int64_t k = par_cle ? t.sec + gc_f64_as_i64(round(t.frac)) : t.sec;
        (*out)[(*n)++] = (cle_i){k, i};
    }
    qsort(*out, *n, sizeof **out, cmp_cle);
    size_t m = 0;
    for (size_t i = 0; i < *n; i++) {
        if (m > 0 && (*out)[m - 1].sec == (*out)[i].sec) (*out)[m - 1] = (*out)[i];
        else (*out)[m++] = (*out)[i];
    }
    *n = m;
    return GC_OK;
}

static const cle_i *trouver(const cle_i *v, size_t n, int64_t k)
{
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t m = lo + (hi - lo) / 2;
        if (v[m].sec == k) return &v[m];
        if (v[m].sec < k) lo = m + 1;
        else hi = m;
    }
    return nullptr;
}

typedef struct {
    const char *motif;
    uint64_t n;
} refus_n;

static void refus_plus(refus_n *r, size_t *n, const char *motif)
{
    size_t k = 0;
    while (k < *n && strcmp(r[k].motif, motif) != 0) k++;
    if (k == *n) r[(*n)++] = (refus_n){motif, 0};
    r[k].n++;
}

static int cmp_refus(const void *a, const void *b) { return strcmp(((const refus_n *)a)->motif, ((const refus_n *)b)->motif); }

int gv_rep_fabrique(const gv_rep_options *o, ge_ds *err)
{
    gv_rep_jeu jeu;
    int rc = gv_rep_jeu_ouvrir(o, &jeu, err);
    if (rc != GC_OK) {
        gv_rep_jeu_free(&jeu);
        return rc;
    }
    gv_rep_fichier cible = {0}, *fichiers = nullptr;
    size_t nf = 0;
    cle_i **index = nullptr;
    size_t *n_index = nullptr;
    int64_t *instants = nullptr;
    size_t n_inst = 0;
    ge_net_station *stations = nullptr;
    ge_net_core coeur;
    bool has_coeur = false;
    double *coords = nullptr, (*marq)[3] = nullptr;
    ge_epoch_obs *virtuelles = nullptr;
    size_t n_virt = 0, cap_virt = 0;
    ge_ds etat = {0}, d = {0};
    gv_rep_liste gardees = {0};
    ge_msm7_encoder enc;
    ge_msm7_encoder_init(&enc);
    refus_n refus[8];
    size_t n_refus = 0;
    uint64_t lignes_etat = 0;
    double calcul = 0.0;

    int64_t debut = 0, fin = INT64_MAX;
    bool tout = true;
    if (gv_rep_texte(o, "debut-h") || gv_rep_texte(o, "heures")) {
        if ((rc = gv_rep_fenetre(o, &debut, &fin, err)) != GC_OK) goto sortie;
        tout = false;
    }
    ge_sv cn;
    size_t ci;
    if ((rc = gv_rep_requis(o, "cible", &cn, err)) != GC_OK) goto sortie;
    if ((rc = gv_rep_nom_complet(&jeu, cn, &ci, err)) != GC_OK) goto sortie;
    if ((rc = gv_rep_charger(&jeu, sv_s(&jeu.stations[ci]), &cible, err)) != GC_OK) goto sortie;
    if ((rc = gv_rep_liste_lire(o, "bases", &gardees)) != GC_OK) goto sortie;
    fichiers = calloc(jeu.n_stations + 1, sizeof *fichiers);
    if (!fichiers) {
        rc = GC_ERR_NOMEM;
        goto sortie;
    }
    for (size_t i = 0; i < jeu.n_stations; i++) {
        if (i == ci || ge_sv_eq_sv(sv_s(&jeu.stations[i]), sv_s(&jeu.stations[ci]))) continue;
        if (gardees.n) {
            bool g = false;
            for (size_t k = 0; k < gardees.n && !g; k++) g = ge_sv_eq_sv(gardees.v[k], sv_s(&jeu.stations[i]));
            if (!g) continue;
        }
        if ((rc = gv_rep_charger(&jeu, sv_s(&jeu.stations[i]), &fichiers[nf], err)) != GC_OK) goto sortie;
        nf++;
    }
    if (nf < 3) {
        ge_ds_cat(err, "il faut au moins trois bases autour de la cible");
        rc = GC_ERR_DOMAIN;
        goto sortie;
    }
    gv_methode methode = GV_LINEAIRE;
    const ge_sv *mv = gv_rep_texte(o, "methode");
    if (mv && ge_sv_eq(*mv, "plan")) methode = GV_MOINDRES_CARRES;
    else if (mv && !ge_sv_eq(*mv, "lineaire")) {
        ge_ds_cat(err, "--methode : lineaire ou plan, lu « ");
        ge_ds_sv(err, *mv);
        ge_ds_cat(err, " »");
        rc = GC_ERR_DOMAIN;
        goto sortie;
    }
    stations = calloc(nf, sizeof *stations);
    marq = malloc(nf * sizeof *marq);
    coords = malloc(2 * nf * sizeof *coords);
    if (!stations || !marq || !coords) {
        rc = GC_ERR_NOMEM;
        goto sortie;
    }
    for (size_t i = 0; i < nf; i++) {
        gv_rep_station_du_coeur(&fichiers[i], &stations[i]);
        memcpy(marq[i], fichiers[i].arp, sizeof marq[i]);
    }
    ge_net_config cfg;
    ge_net_config_default(&cfg);
    if ((rc = ge_net_core_new(&coeur, &cfg, stations, nf)) != GC_OK) goto sortie;
    has_coeur = true;
    gv_plan plan;
    if ((rc = gv_plan_du_reseau((const double (*)[3])marq, nf, &plan)) == GC_NONE) {
        ge_ds_cat(err, "géométrie du réseau illisible");
        rc = GC_ERR_DOMAIN;
    }
    if (rc != GC_OK) goto sortie;
    for (size_t i = 0; i < nf; i++) gv_plan_projeter(&plan, marq[i], &coords[2 * i], &coords[2 * i + 1]);
    double est, nord;
    gv_plan_projeter(&plan, cible.arp, &est, &nord);
    bool has_maitre = false;
    size_t maitre = 0;
    const ge_sv *ms = gv_rep_texte(o, "maitre");
    if (ms) {
        for (size_t i = 0; i < nf && !has_maitre; i++)
            if (ge_sv_eq_sv(gv_rep_court(&fichiers[i]), *ms) || ge_sv_eq_sv(sv_s(&fichiers[i].nom), *ms)) {
                has_maitre = true;
                maitre = i;
            }
        if (!has_maitre) {
            ge_ds_cat(err, "--maitre ");
            ge_ds_sv(err, *ms);
            ge_ds_cat(err, " : base absente");
            rc = GC_ERR_DOMAIN;
            goto sortie;
        }
    }
    if (gv_rep_texte(o, "etat") && !has_maitre) {
        ge_ds_cat(err, "--etat demande --maitre NOM");
        rc = GC_ERR_DOMAIN;
        goto sortie;
    }
    index = calloc(nf, sizeof *index);
    n_index = calloc(nf, sizeof *n_index);
    if (!index || !n_index) {
        rc = GC_ERR_NOMEM;
        goto sortie;
    }
    size_t total = 0;
    for (size_t b = 0; b < nf; b++) {
        if ((rc = indexer(&fichiers[b].obs, debut, fin, tout || fin == INT64_MAX, false, &index[b], &n_index[b])) != GC_OK)
            goto sortie;
        total += n_index[b];
    }
    instants = malloc((total + 1) * sizeof *instants);
    if (!instants) {
        rc = GC_ERR_NOMEM;
        goto sortie;
    }
    for (size_t b = 0; b < nf; b++)
        for (size_t k = 0; k < n_index[b]; k++) instants[n_inst++] = index[b][k].sec;
    qsort(instants, n_inst, sizeof *instants, cmp_i64);
    {
        size_t m = 0;
        for (size_t i = 0; i < n_inst; i++)
            if (m == 0 || instants[m - 1] != instants[i]) instants[m++] = instants[i];
        n_inst = m;
    }
    ge_epoch_obs *lot = calloc(nf, sizeof *lot);
    const ge_epoch_obs **bases = calloc(nf, sizeof *bases);
    if (!lot || !bases) {
        free(lot);
        free(bases);
        rc = GC_ERR_NOMEM;
        goto sortie;
    }
    for (size_t q = 0; rc == GC_OK && q < n_inst; q++) {
        int64_t k = instants[q];
        ge_epoch t = ge_epoch_new(k, 0.0);
        for (size_t b = 0; rc == GC_OK && b < nf; b++) {
            const cle_i *c = trouver(index[b], n_index[b], k);
            bases[b] = nullptr;
            if (c && (rc = gv_rep_gps_galileo(&fichiers[b].obs.epochs[c->i], &lot[b])) == GC_OK) bases[b] = &lot[b];
        }
        double depart = monotone();
        ge_net_epoch ep = {0};
        if (rc == GC_OK) rc = ge_net_core_process(&coeur, t, bases, nf, &jeu.nav, &ep);
        gv_decision dec;
        int r = GC_OK;
        if (rc == GC_OK) {
            gv_demande dm = {.nav = &jeu.nav,
                             .coords = coords,
                             .n_coords = nf,
                             .est_m = est,
                             .nord_m = nord,
                             .position = {cible.arp[0], cible.arp[1], cible.arp[2]},
                             .bases = bases,
                             .n_bases = nf,
                             .station_id = 1,
                             .methode = methode};
            r = gv_servir(&coeur, &ep, &dm, &enc, &dec);
            if (r == GC_OK && dec.sert) {
                if (n_virt == cap_virt) {
                    size_t nc = cap_virt ? 2 * cap_virt : 256;
                    ge_epoch_obs *g = realloc(virtuelles, nc * sizeof *g);
                    if (!g) rc = GC_ERR_NOMEM;
                    else virtuelles = g, cap_virt = nc;
                }
                if (rc == GC_OK) {
                    virtuelles[n_virt++] = dec.synthese.epoch;
                    dec.synthese.epoch = (ge_epoch_obs){0};
                }
            } else if (r == GC_OK) {
                refus_plus(refus, &n_refus, motif_court(dec.motif));
            } else if (r == GC_NONE) {
                refus_plus(refus, &n_refus, "demande illisible");
            } else {
                rc = r;
            }
            if (r == GC_OK) gv_decision_free(&dec);
        }
        calcul += monotone() - depart;
        if (rc == GC_OK && has_maitre) {
            ge_civil cv = ge_epoch_to_gps_civil(t);
            ge_base_corrections *bc = nullptr;
            size_t nbc = 0;
            rc = ge_net_core_corrections_from(&coeur, maitre, &ep, false, &bc, &nbc);
            for (size_t i = 0; rc == GC_OK && i < nbc; i++) {
                ge_sv nom = gv_rep_court(&fichiers[bc[i].station]);
                for (size_t s = 0; s < bc[i].n_sats; s++) {
                    const ge_sat_correction *c = &bc[i].sats[s];
                    char b[64];
                    ge_ds_int(&etat, cv.y, 4, true);
                    ge_ds_ch(&etat, ' ');
                    ge_ds_uint(&etat, cv.m, 2, true);
                    ge_ds_ch(&etat, ' ');
                    ge_ds_uint(&etat, cv.d, 2, true);
                    ge_ds_ch(&etat, ' ');
                    ge_ds_uint(&etat, cv.h, 2, true);
                    ge_ds_ch(&etat, ' ');
                    ge_ds_uint(&etat, cv.min, 2, true);
                    ge_ds_ch(&etat, ' ');
                    size_t l = gc_fmt_fixed(b, sizeof b, cv.s, 3, 6, true);
                    ge_ds_catn(&etat, b, l < sizeof b ? l : sizeof b - 1);
                    ge_ds_ch(&etat, ',');
                    ge_ds_sv(&etat, nom);
                    ge_ds_ch(&etat, ',');
                    l = gc_sat_format(c->sat, b, sizeof b);
                    ge_ds_catn(&etat, b, l < sizeof b ? l : sizeof b - 1);
                    ge_ds_ch(&etat, ',');
                    gv_ds_f(&etat, c->iono_m, 4);
                    ge_ds_ch(&etat, ',');
                    gv_ds_f(&etat, c->nondisp_m + c->tropo_model_m, 4);
                    ge_ds_ch(&etat, ',');
                    gv_ds_f(&etat, c->sigma_iono_m, 4);
                    ge_ds_ch(&etat, ',');
                    gv_ds_f(&etat, c->sigma_nondisp_m, 4);
                    ge_ds_ch(&etat, ',');
                    ge_ds_ch(&etat, c->closed ? '1' : '0');
                    ge_ds_ch(&etat, ',');
                    gv_ds_i(&etat, c->wl);
                    ge_ds_ch(&etat, ',');
                    gv_ds_i(&etat, c->n1);
                    ge_ds_ch(&etat, '\n');
                    lignes_etat++;
                }
            }
            ge_base_corrections_free(bc, nbc);
            if (etat.oom) rc = GC_ERR_NOMEM;
        }
        ge_net_epoch_free(&ep);
        for (size_t b = 0; b < nf; b++)
            if (bases[b]) ge_epoch_obs_free(&lot[b]);
    }
    free(lot);
    free(bases);
    if (rc != GC_OK) goto sortie;
    const ge_sv *sv = gv_rep_texte(o, "sortie");
    if (sv) {
        ge_rinex_obs_header h = {.version = 3.04, .has_approx_xyz = true};
        memcpy(h.approx_xyz, cible.arp, sizeof h.approx_xyz);
        h.has_interval = cible.obs.header.has_interval;
        h.interval = cible.obs.header.interval;
        ge_ds a = {0}, b = {0};
        ge_ds_cat(&a, "VRS");
        ge_ds_cat(&b, "VIRTUELLE GNSS-VRS");
        rc = gv_ds_give(&a, &h.marker);
        if (rc == GC_OK) rc = gv_ds_give(&b, &h.receiver_type);
        else ge_ds_free(&b);
        if (rc == GC_OK) rc = gv_rep_types_vus(virtuelles, n_virt, &h);
        ge_string txt = {0};
        if (rc == GC_OK) rc = ge_write_rinex_obs(&h, virtuelles, n_virt, &txt);
        ge_rinex_obs_header_free(&h);
        char *c = rc == GC_OK ? gv_rep_cstr(*sv) : nullptr;
        if (rc == GC_OK && !c) rc = GC_ERR_NOMEM;
        if (rc == GC_OK) rc = gv_ecrire_fichier(c, txt.s ? txt.s : "", txt.len, err);
        free(c);
        ge_string_free(&txt);
        if (rc != GC_OK) goto sortie;
    }
    const ge_sv *ev = gv_rep_texte(o, "etat");
    if (ev) {
        char *c = gv_rep_cstr(*ev);
        if (!c) rc = GC_ERR_NOMEM;
        else rc = gv_ecrire_fichier(c, etat.s ? etat.s : "", etat.len, err);
        free(c);
        if (rc != GC_OK) goto sortie;
    }
    size_t n = n_inst > 1 ? n_inst : 1;
    ge_ds_cat(&d, "fabrique : ");
    gv_ds_u(&d, nf);
    ge_ds_cat(&d, " bases, ");
    gv_ds_u(&d, coeur.n_links);
    ge_ds_cat(&d, " liaisons, ");
    gv_ds_u(&d, coeur.n_triangles);
    ge_ds_cat(&d, " triangles, ");
    gv_ds_u(&d, n_inst);
    ge_ds_cat(&d, " époques, ");
    gv_ds_u(&d, n_virt);
    ge_ds_cat(&d, " servies (");
    gv_ds_f(&d, 100.0 * (double)n_virt / (double)n, 1);
    ge_ds_cat(&d, " %), calcul ");
    gv_ds_f(&d, calcul * 1000.0 / (double)n, 2);
    ge_ds_cat(&d, " ms par époque\n");
    qsort(refus, n_refus, sizeof *refus, cmp_refus);
    for (size_t i = 0; i < n_refus; i++) {
        ge_ds_cat(&d, "fabrique : ");
        gv_ds_u(&d, refus[i].n);
        ge_ds_cat(&d, " époques refusées, ");
        ge_ds_cat(&d, refus[i].motif);
        ge_ds_ch(&d, '\n');
    }
    if (has_maitre) {
        ge_ds_cat(&d, "fabrique : état du réseau, ");
        gv_ds_u(&d, lignes_etat);
        ge_ds_cat(&d, " lignes\n");
    }
    if (d.oom) rc = GC_ERR_NOMEM;
    else gv_sortie(&d);
sortie:
    ge_ds_free(&d);
    ge_ds_free(&etat);
    for (size_t i = 0; i < n_virt; i++) ge_epoch_obs_free(&virtuelles[i]);
    free(virtuelles);
    if (index)
        for (size_t b = 0; b < nf; b++) free(index[b]);
    free(index);
    free(n_index);
    free(instants);
    if (has_coeur) ge_net_core_free(&coeur);
    free(stations);
    free(marq);
    free(coords);
    ge_msm7_encoder_free(&enc);
    gv_rep_liste_free(&gardees);
    for (size_t i = 0; i < nf; i++) gv_rep_fichier_free(&fichiers[i]);
    free(fichiers);
    gv_rep_fichier_free(&cible);
    gv_rep_jeu_free(&jeu);
    return rc;
}
