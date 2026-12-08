/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Jumeau hors ligne du service : les fichiers du jour passent par le même chemin que le direct
 * (trames RTCM, époque par époque, même état), sans caster ni horloge. Port de `jumeau`
 * (crates/gnss-vrs/src/repetition/reseau.rs). */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_geo.h"
#include "gnss_codec/gc_rs.h"
#include "gnss_codec/gc_sat.h"
#include "gnss_engine/ge_stream.h"
#include "gv_rep_reseau.h"

static ge_sv sv_s(const ge_string *s) { return ge_sv_of(s->s ? s->s : "", s->len); }

/* `--cle flux|fichier` : vrai pour « flux » (défaut). */
static int choix(const gv_rep_options *o, const char *cle, bool *out, ge_ds *err)
{
    const ge_sv *v = gv_rep_texte(o, cle);
    if (!v || ge_sv_eq(*v, "flux")) {
        *out = true;
        return GC_OK;
    }
    if (ge_sv_eq(*v, "fichier")) {
        *out = false;
        return GC_OK;
    }
    ge_ds_cat(err, "--");
    ge_ds_cat(err, cle);
    ge_ds_cat(err, " : flux ou fichier, lu « ");
    ge_ds_sv(err, *v);
    ge_ds_cat(err, " »");
    return GC_ERR_DOMAIN;
}

/* `--deplacer-plan STATION:début:est_m:nord_m`. */
typedef struct {
    ge_sv station;
    double a, e, n;
} quadruplet;

static int quadruplets(const gv_rep_options *o, const char *cle, const char *forme, quadruplet **out, size_t *n,
                       ge_ds *err)
{
    *out = nullptr;
    *n = 0;
    gv_rep_liste l;
    int rc = gv_rep_liste_lire(o, cle, &l);
    if (rc != GC_OK) return rc;
    *out = malloc((l.n + 1) * sizeof **out);
    if (!*out) {
        gv_rep_liste_free(&l);
        return GC_ERR_NOMEM;
    }
    for (size_t i = 0; i < l.n; i++) {
        ge_sv c = l.v[i], p[5];
        size_t np = 0, a = 0;
        for (size_t k = 0; k <= c.n; k++) {
            if (k < c.n && c.p[k] != ':') continue;
            if (np < 5) p[np] = ge_sv_of(c.p + a, k - a);
            np++;
            a = k + 1;
        }
        double x, y, z;
        if (np != 4 || !ge_parse_f64(p[1], &x) || !ge_parse_f64(p[2], &y) || !ge_parse_f64(p[3], &z)) {
            ge_ds_cat(err, "--");
            ge_ds_cat(err, cle);
            ge_ds_cat(err, " : ");
            ge_ds_cat(err, forme);
            ge_ds_cat(err, " attendu, lu « ");
            ge_ds_sv(err, c);
            ge_ds_cat(err, " »");
            free(*out);
            *out = nullptr;
            gv_rep_liste_free(&l);
            return GC_ERR_DOMAIN;
        }
        (*out)[(*n)++] = (quadruplet){p[0], x, y, z};
    }
    gv_rep_liste_free(&l);
    return GC_OK;
}

static void a_plat_de(const quadruplet *d, size_t n, int64_t debut, ge_sv station, int64_t seconde, double *e,
                      double *no)
{
    double depuis = (double)gc_wrap_sub(seconde, debut);
    *e = 0.0;
    *no = 0.0;
    for (size_t i = 0; i < n; i++)
        if (ge_sv_eq_sv(d[i].station, station) && depuis >= d[i].a) {
            *e += d[i].e;
            *no += d[i].n;
        }
}

static uint64_t phases(const ge_epoch_obs *e)
{
    uint64_t n = 0;
    for (size_t s = 0; s < e->n_sats; s++)
        for (size_t x = 0; x < e->sats[s].n_signals; x++) n += e->sats[s].signals[x].has_phase;
    return n;
}

/* `comme_le_fichier` : verrouillage et indicateur de saut du fichier d'origine. */
static void comme_le_fichier(ge_epoch_obs *recue, const ge_epoch_obs *origine)
{
    for (size_t s = 0; s < recue->n_sats; s++) {
        ge_sat_obs *so = &recue->sats[s];
        const ge_sat_obs *o = nullptr;
        for (size_t k = 0; k < origine->n_sats && !o; k++)
            if (gc_sat_cmp(origine->sats[k].sat, so->sat) == 0) o = &origine->sats[k];
        if (!o) continue;
        for (size_t x = 0; x < so->n_signals; x++) {
            const ge_obs_signal *y = nullptr;
            for (size_t k = 0; k < o->n_signals && !y; k++)
                if (gc_signal_eq(o->signals[k].sig, so->signals[x].sig)) y = &o->signals[k];
            if (!y) continue;
            so->signals[x].has_lock = false;
            so->signals[x].lock_ms = 0;
            so->signals[x].slip = y->slip;
        }
    }
}

/* `NavStore::clone()`. */
static int nav_clone(const ge_nav_store *src, ge_nav_store *dst)
{
    *dst = *src;
    dst->lists = nullptr;
    dst->n_lists = dst->cap_lists = 0;
    if (src->n_lists == 0) return GC_OK;
    dst->lists = calloc(src->n_lists, sizeof *dst->lists);
    if (!dst->lists) return GC_ERR_NOMEM;
    dst->cap_lists = src->n_lists;
    for (size_t k = 0; k < src->n_lists; k++) {
        const ge_nav_list *a = &src->lists[k];
        ge_nav_list *b = &dst->lists[k];
        *b = (ge_nav_list){.sat = a->sat, .src = a->src};
        if (a->n) {
            b->list = malloc(a->n * sizeof *b->list);
            if (!b->list) return GC_ERR_NOMEM;
            memcpy(b->list, a->list, a->n * sizeof *b->list);
            b->n = b->cap = a->n;
        }
        dst->n_lists++;
    }
    return GC_OK;
}

/* Index d'un fichier dans la fenêtre : clés triées, la dernière époque d'une clé l'emporte. */
typedef struct {
    int64_t k;
    size_t i;
} cle_i;

static int cmp_cle(const void *a, const void *b)
{
    const cle_i *x = a, *y = b;
    if (x->k != y->k) return x->k < y->k ? -1 : 1;
    return x->i < y->i ? -1 : x->i > y->i;
}

static int indexer(const ge_rinex_obs *obs, int64_t debut, int64_t fin, cle_i **out, size_t *n)
{
    *n = 0;
    *out = malloc((obs->n_epochs + 1) * sizeof **out);
    if (!*out) return GC_ERR_NOMEM;
    for (size_t i = 0; i < obs->n_epochs; i++) {
        int64_t s = gv_rep_sod(obs->epochs[i].t);
        if (s >= debut && s < fin) (*out)[(*n)++] = (cle_i){rs_cle(obs->epochs[i].t), i};
    }
    qsort(*out, *n, sizeof **out, cmp_cle);
    size_t m = 0;
    for (size_t i = 0; i < *n; i++) {
        if (m && (*out)[m - 1].k == (*out)[i].k) (*out)[m - 1] = (*out)[i];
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
        if (v[m].k == k) return &v[m];
        if (v[m].k < k) lo = m + 1;
        else hi = m;
    }
    return nullptr;
}

static int cmp_i64(const void *a, const void *b)
{
    int64_t x = *(const int64_t *)a, y = *(const int64_t *)b;
    return (x > y) - (x < y);
}

/* Compte d'une décision par nom (BTreeMap<&str, u64>). */
typedef struct {
    const char *nom;
    uint64_t n;
} compte;

/* Détail par (constellation, bande, attribut) : codes et phases du fichier puis des trames. */
typedef struct {
    char sys;
    uint8_t bande;
    uint32_t attr;
    uint64_t c[4];
} detail_t;

static int cmp_detail(const void *a, const void *b)
{
    const detail_t *x = a, *y = b;
    if (x->sys != y->sys) return x->sys < y->sys ? -1 : 1;
    if (x->bande != y->bande) return x->bande < y->bande ? -1 : 1;
    return x->attr < y->attr ? -1 : x->attr > y->attr;
}

static int noter_detail(detail_t **d, size_t *n, size_t *cap, const ge_epoch_obs *e, int k)
{
    for (size_t s = 0; s < e->n_sats; s++) {
        char lettre = e->sats[s].sat.sys == GC_GPS ? 'G' : 'E';
        for (size_t x = 0; x < e->sats[s].n_signals; x++) {
            const ge_obs_signal *sg = &e->sats[s].signals[x];
            detail_t cle = {lettre, sg->sig.band, sg->sig.attr, {0}};
            detail_t *t = nullptr;
            for (size_t i = 0; i < *n && !t; i++)
                if (cmp_detail(&(*d)[i], &cle) == 0) t = &(*d)[i];
            if (!t) {
                if (*n == *cap) {
                    size_t nc = *cap ? 2 * *cap : 16;
                    detail_t *g = realloc(*d, nc * sizeof *g);
                    if (!g) return GC_ERR_NOMEM;
                    *d = g;
                    *cap = nc;
                }
                (*d)[*n] = cle;
                t = &(*d)[(*n)++];
            }
            t->c[k] += sg->has_code;
            t->c[k + 1] += sg->has_phase;
        }
    }
    return GC_OK;
}

static void dbg_l2(ge_ds *d, bool has, ge_l2_code c)
{
    if (!has) ge_ds_cat(d, "None");
    else ge_ds_cat(d, c == GE_L2_PY ? "Some(Py)" : "Some(Civil)");
}

/* `{:?}` d'une chaîne (noms de motifs : ASCII sans échappement). */
static void dbg_str(ge_ds *d, const char *s)
{
    ge_ds_ch(d, '"');
    for (; *s; s++) {
        if (*s == '"' || *s == '\\') ge_ds_ch(d, '\\');
        ge_ds_ch(d, *s);
    }
    ge_ds_ch(d, '"');
}

typedef struct {
    const char *nom;
    uint64_t n;
} refus_t;

static int cmp_refus(const void *a, const void *b) { return strcmp(((const refus_t *)a)->nom, ((const refus_t *)b)->nom); }

int gv_rep_jumeau(const gv_rep_options *o, ge_ds *err)
{
    bool mesures_flux, eph_flux, entete_flux, verrou_flux;
    int rc = choix(o, "mesures", &mesures_flux, err);
    if (rc == GC_OK) rc = choix(o, "ephemerides", &eph_flux, err);
    if (rc == GC_OK) rc = choix(o, "entete", &entete_flux, err);
    if (rc == GC_OK) rc = choix(o, "verrou", &verrou_flux, err);
    if (rc != GC_OK) return rc;
    uint64_t signaux_fichier = 0, signaux_flux = 0, sats_fichier = 0, sats_flux = 0;
    detail_t *detail = nullptr;
    size_t n_detail = 0, cap_detail = 0;
    gv_rep_jeu jeu = {0};
    gv_rep_fichier cible = {0}, *fichiers = nullptr;
    size_t nf = 0;
    rs_etat etat = {0};
    bool has_etat = false;
    FILE *journal = nullptr;
    gv_triplet *deplacements = nullptr;
    size_t n_dep = 0;
    quadruplet *a_plat = nullptr;
    size_t n_plat = 0;
    cle_i *index_cible = nullptr, **index = nullptr;
    size_t n_index_cible = 0, *n_index = nullptr;
    int64_t *instants = nullptr;
    size_t n_inst = 0;
    ge_msm7_encoder *encodeurs = nullptr, enc_t;
    ge_feeder *decodeurs = nullptr, dec_t, passe;
    gv_verrous **verrous = nullptr, *verrou_t = nullptr;
    ge_ds d = {0};
    ge_sv *noms = nullptr;
    compte decisions[8];
    size_t n_decisions = 0;
    ge_msm7_encoder_init(&enc_t);
    ge_feeder_new(&dec_t);
    ge_feeder_new(&passe);
    passe.keep_fresh = true;

    if ((rc = gv_rep_jeu_ouvrir(o, &jeu, err)) != GC_OK) goto sortie;
    int64_t debut, fin;
    if ((rc = gv_rep_fenetre(o, &debut, &fin, err)) != GC_OK) goto sortie;
    ge_sv cn;
    size_t ci;
    if ((rc = gv_rep_requis(o, "cible", &cn, err)) != GC_OK) goto sortie;
    if ((rc = gv_rep_nom_complet(&jeu, cn, &ci, err)) != GC_OK) goto sortie;
    if ((rc = gv_rep_charger(&jeu, sv_s(&jeu.stations[ci]), &cible, err)) != GC_OK) goto sortie;
    fichiers = calloc(jeu.n_stations + 1, sizeof *fichiers);
    if (!fichiers) {
        rc = GC_ERR_NOMEM;
        goto sortie;
    }
    for (size_t i = 0; i < jeu.n_stations; i++) {
        if (ge_sv_eq_sv(sv_s(&jeu.stations[i]), sv_s(&jeu.stations[ci]))) continue;
        if ((rc = gv_rep_charger(&jeu, sv_s(&jeu.stations[i]), &fichiers[nf], err)) != GC_OK) goto sortie;
        nf++;
    }
    ge_geodetic g = ge_geodetic_from_ecef(cible.arp);
    rs_reglages reglages = {.attente_s = 86400.0, .materiel_ancre = true, .has_sonde = true, .atx = &jeu.atx};
    reglages.sonde[0] = gc_to_degrees(g.lat);
    reglages.sonde[1] = gc_to_degrees(g.lon);
    reglages.sonde[2] = g.h;
    if ((rc = gv_horloge_nouvelle(o, &reglages.horloge, err)) != GC_OK) goto sortie;
    double x;
    if ((rc = gv_rep_nombre(o, "amorce", 4.0, &x, err)) != GC_OK) goto sortie;
    reglages.amorce = (size_t)gc_f64_as_u64(fmax(x, 1.0));
    const ge_sv *jv = gv_rep_texte(o, "journal");
    if (jv) {
        char *c = gv_rep_cstr(*jv);
        if (!c) {
            rc = GC_ERR_NOMEM;
            goto sortie;
        }
        journal = fopen(c, "we");
        if (!journal) {
            ge_ds_cat(err, c);
            ge_ds_cat(err, " : ");
            gv_ds_io(err, errno);
            rc = GC_ERR_DOMAIN;
        }
        free(c);
        if (rc != GC_OK) goto sortie;
    }
    noms = calloc(nf + 1, sizeof *noms);
    if (!noms) {
        rc = GC_ERR_NOMEM;
        goto sortie;
    }
    for (size_t i = 0; i < nf; i++) noms[i] = gv_rep_court(&fichiers[i]);
    if ((rc = rs_etat_nouveau(&etat, noms, nf)) != GC_OK) goto sortie;
    has_etat = true;
    if ((rc = gv_rep_triplets(o, "deplacer", "STATION:début:montée_m", &deplacements, &n_dep, err)) != GC_OK) goto sortie;
    if ((rc = quadruplets(o, "deplacer-plan", "STATION:début:est_m:nord_m", &a_plat, &n_plat, err)) != GC_OK)
        goto sortie;
    etat.bases_surveillees = !gv_rep_texte_est(o, "surveillance-bases", "non");
    if ((rc = rs_reglages_bases(o, &etat.reglages_bases, err)) != GC_OK) goto sortie;
    etat.position_auto = !gv_rep_texte_est(o, "bases-position-auto", "non");
    if ((rc = rs_surveillance_seule(o, &etat, err)) != GC_OK) goto sortie;
    if (gv_rep_texte_est(o, "temoin", "oui")) {
        if ((rc = rs_surveillance_nouvelle(o, gv_rep_court(&cible), &etat.surveillance, err)) != GC_OK) goto sortie;
        rs_surveillance *s = etat.surveillance;
        s->has_arp = true;
        memcpy(s->arp, cible.arp, sizeof s->arp);
        gv_temoin_set_arp(s->temoin, cible.arp);
        const ge_rinex_obs_header *h = &cible.obs.header;
        gc_receiver_info m = {0};
        ge_sv a = ge_sv_trim_end(sv_s(&h->antenna_type)), se = ge_sv_trim(sv_s(&h->antenna_serial)),
              r = ge_sv_trim(sv_s(&h->receiver_type));
        gc_rtcm_str_set(&m.antenna, a.p, a.n);
        gc_rtcm_str_set(&m.antenna_serial, se.p, se.n);
        gc_rtcm_str_set(&m.receiver, r.p, r.n);
        s->has_materiel = true;
        s->materiel = m;
        gv_temoin_set_materiel(s->temoin, &m);
    }
    if ((rc = rs_etat_service_lire(o, &etat.etat_service, err)) != GC_OK) goto sortie;
    if ((rc = indexer(&cible.obs, debut, fin, &index_cible, &n_index_cible)) != GC_OK) goto sortie;
    if ((rc = gv_verrous_new(&verrou_t)) != GC_OK) goto sortie;
    if (!entete_flux) {
        etat.declares = calloc(nf + 1, sizeof *etat.declares);
        if (!etat.declares) {
            rc = GC_ERR_NOMEM;
            goto sortie;
        }
        for (size_t b = 0; b < nf; b++) {
            ge_net_station *st = &etat.declares[b].st;
            gv_bandes_codes(&fichiers[b].obs.header, st);
            st->has_l2_tracked = true;
            for (size_t k = 0; k < fichiers[b].obs.n_epochs; k++)
                ge_l2_tracked_add(&st->l2_tracked, &fichiers[b].obs.epochs[k]);
        }
    }
    if (!eph_flux) {
        ge_nav_store_free(&etat.nav);
        if ((rc = nav_clone(&jeu.nav, &etat.nav)) != GC_OK) goto sortie;
    }
    for (size_t b = 0; b < nf; b++) {
        if ((rc = rs_recevoir_position(&etat, b, fichiers[b].arp)) != GC_OK) goto sortie;
        const ge_rinex_obs_header *h = &fichiers[b].obs.header;
        gc_receiver_info m = {.station_id = (uint16_t)(b + 1)};
        ge_sv a = ge_sv_trim_end(sv_s(&h->antenna_type)), se = ge_sv_trim(sv_s(&h->antenna_serial)),
              r = ge_sv_trim(sv_s(&h->receiver_type));
        gc_rtcm_str_set(&m.antenna, a.p, a.n);
        gc_rtcm_str_set(&m.antenna_serial, se.p, se.n);
        gc_rtcm_str_set(&m.receiver, r.p, r.n);
        if ((rc = rs_recevoir_materiel(&etat, b, &m)) != GC_OK) goto sortie;
    }
    index = calloc(nf + 1, sizeof *index);
    n_index = calloc(nf + 1, sizeof *n_index);
    encodeurs = calloc(nf + 1, sizeof *encodeurs);
    decodeurs = calloc(nf + 1, sizeof *decodeurs);
    verrous = calloc(nf + 1, sizeof *verrous);
    if (!index || !n_index || !encodeurs || !decodeurs || !verrous) {
        rc = GC_ERR_NOMEM;
        goto sortie;
    }
    size_t total = 0;
    for (size_t b = 0; b < nf; b++) {
        if ((rc = indexer(&fichiers[b].obs, debut, fin, &index[b], &n_index[b])) != GC_OK) goto sortie;
        total += n_index[b];
        ge_msm7_encoder_init(&encodeurs[b]);
        ge_feeder_new(&decodeurs[b]);
        if ((rc = gv_verrous_new(&verrous[b])) != GC_OK) goto sortie;
    }
    instants = malloc((total + 1) * sizeof *instants);
    if (!instants) {
        rc = GC_ERR_NOMEM;
        goto sortie;
    }
    for (size_t b = 0; b < nf; b++)
        for (size_t k = 0; k < n_index[b]; k++) instants[n_inst++] = index[b][k].k;
    qsort(instants, n_inst, sizeof *instants, cmp_i64);
    {
        size_t m = 0;
        for (size_t i = 0; i < n_inst; i++)
            if (!m || instants[m - 1] != instants[i]) instants[m++] = instants[i];
        n_inst = m;
    }
    int64_t dernieres_eph = INT64_MIN / 2;
    bool has_premiere = false;
    int64_t premiere = 0;
    uint64_t lignes = 0;
    if (journal) fputs("sod,decision,n_sat,fermes_min,bases,sats_fermes,echecs\n", journal);
    for (size_t q = 0; q < n_inst && rc == GC_OK; q++) {
        int64_t k = instants[q];
        ge_epoch t = ge_epoch_new(k, 0.0);
        if (eph_flux && gc_wrap_sub(k, dernieres_eph) >= 30) {
            ge_ds tr = {0};
            if ((rc = gv_rep_trames_ephemerides(&jeu.nav, t, &tr)) != GC_OK) {
                ge_ds_free(&tr);
                break;
            }
            ge_epoch_obs *eps = nullptr;
            size_t ne = 0;
            rc = ge_feeder_push(&passe, (const uint8_t *)(tr.s ? tr.s : ""), tr.len, t, &eps, &ne);
            ge_ds_free(&tr);
            for (size_t i = 0; i < ne; i++) ge_epoch_obs_free(&eps[i]);
            free(eps);
            ge_ephemeris *ephs = nullptr;
            size_t nph = 0;
            ge_feeder_take_new_ephemerides(&passe, &ephs, &nph);
            for (size_t i = 0; rc == GC_OK && i < nph; i++) rc = rs_recevoir_ephemeride(&etat, &ephs[i]);
            free(ephs);
            if (rc != GC_OK) break;
            dernieres_eph = k;
        }
        for (size_t b = 0; b < nf && rc == GC_OK; b++) {
            const cle_i *c = trouver(index[b], n_index[b], k);
            if (!c) continue;
            ge_epoch_obs e;
            if ((rc = gv_rep_gps_galileo(&fichiers[b].obs.epochs[c->i], &e)) != GC_OK) break;
            if ((rc = gv_verrous_dater(verrous[b], &e, 30.0)) != GC_OK) {
                ge_epoch_obs_free(&e);
                break;
            }
            ge_sv court = gv_rep_court(&fichiers[b]);
            double h = gv_rep_montee(deplacements, n_dep, debut, court, gv_rep_sod(e.t));
            double de, dn;
            a_plat_de(a_plat, n_plat, debut, court, gv_rep_sod(e.t), &de, &dn);
            if (h != 0.0 || de != 0.0 || dn != 0.0) {
                double v[3] = {de, dn, h};
                gv_deplacer_antenne_enu(&e, fichiers[b].arp, v, &jeu.nav);
            }
            if (mesures_flux) {
                ge_payloads pl = {0};
                ge_ds oct = {0};
                if ((rc = ge_msm7_encode(&encodeurs[b], &e, (uint16_t)(b + 1), &pl)) == GC_OK) gv_rep_trames(&oct, &pl);
                ge_payloads_free(&pl);
                ge_epoch_obs *recues = nullptr;
                size_t nr = 0;
                if (rc == GC_OK && oct.oom) rc = GC_ERR_NOMEM;
                if (rc == GC_OK)
                    rc = ge_feeder_push(&decodeurs[b], (const uint8_t *)(oct.s ? oct.s : ""), oct.len, t, &recues, &nr);
                ge_ds_free(&oct);
                for (size_t i = 0; i < nr; i++) {
                    if (rc != GC_OK) {
                        ge_epoch_obs_free(&recues[i]);
                        continue;
                    }
                    signaux_fichier += phases(&e);
                    signaux_flux += phases(&recues[i]);
                    sats_fichier += e.n_sats;
                    sats_flux += recues[i].n_sats;
                    rc = noter_detail(&detail, &n_detail, &cap_detail, &e, 0);
                    if (rc == GC_OK) rc = noter_detail(&detail, &n_detail, &cap_detail, &recues[i], 2);
                    if (!verrou_flux) comme_le_fichier(&recues[i], &e);
                    if (rc == GC_OK) rc = rs_recevoir_epoque(&etat, b, &recues[i]);
                    else ge_epoch_obs_free(&recues[i]);
                }
                free(recues);
                ge_epoch_obs_free(&e);
            } else {
                rc = rs_recevoir_epoque(&etat, b, &e);
            }
        }
        if (rc != GC_OK) break;
        const cle_i *ct = etat.surveillance ? trouver(index_cible, n_index_cible, k) : nullptr;
        if (ct) {
            ge_epoch_obs e;
            if ((rc = gv_rep_gps_galileo(&cible.obs.epochs[ct->i], &e)) != GC_OK) break;
            rc = gv_verrous_dater(verrou_t, &e, 30.0);
            ge_payloads pl = {0};
            ge_ds oct = {0};
            if (rc == GC_OK && (rc = ge_msm7_encode(&enc_t, &e, 999, &pl)) == GC_OK) gv_rep_trames(&oct, &pl);
            ge_payloads_free(&pl);
            ge_epoch_obs_free(&e);
            ge_epoch_obs *recues = nullptr;
            size_t nr = 0;
            if (rc == GC_OK) rc = ge_feeder_push(&dec_t, (const uint8_t *)(oct.s ? oct.s : ""), oct.len, t, &recues, &nr);
            ge_ds_free(&oct);
            for (size_t i = 0; i < nr; i++) {
                if (rc == GC_OK) rc = gv_temoin_mesure(etat.surveillance->temoin, &recues[i]);
                ge_epoch_obs_free(&recues[i]);
            }
            free(recues);
            if (rc != GC_OK) break;
        }
        for (;;) {
            if (!etat.reseau && (rc = rs_naitre(&etat, &reglages, true)) != GC_OK) break;
            if (etat.n_lots == 0 || !etat.reseau) break;
            rs_lot lot;
            (void)rs_premier_lot(&etat, &lot);
            ge_epoch instant = ge_epoch_new(lot.k, 0.0);
            const ge_epoch_obs **refs = calloc(nf + 1, sizeof *refs);
            if (!refs) {
                rs_lot_free(&lot, nf);
                rc = GC_ERR_NOMEM;
                break;
            }
            size_t presentes = 0;
            for (size_t b = 0; b < nf; b++) {
                refs[b] = lot.has[b] ? &lot.obs[b] : nullptr;
                presentes += lot.has[b];
            }
            ge_net_epoch ep = {0};
            rc = ge_net_core_process(&etat.reseau->core, instant, refs, nf, &etat.nav, &ep);
            free(refs);
            if (rc == GC_OK) rc = rs_surveiller_bases(&etat, &ep, instant);
            if (rc == GC_OK) {
                etat.has_traite = true;
                etat.dernier_traite = lot.k;
            }
            size_t fermes = 0;
            for (size_t i = 0; i < ep.n_links; i++)
                for (size_t s = 0; s < ep.links[i].n_corr; s++) fermes += ep.links[i].sats[s].closed;
            if (rc == GC_OK) rc = rs_surveillance_epoque(&etat, &reglages, &ep, &lot, instant);
            gv_decision dc;
            int rd = rc == GC_OK ? rs_juger_point(&etat, &ep, &lot, reglages.sonde[0], reglages.sonde[1],
                                                  reglages.sonde[2], 1, &dc)
                                 : GC_NONE;
            if (rd != GC_OK && rd != GC_NONE) rc = rd;
            const char *nom = "VIDE";
            size_t n_sat = 0, fermes_min = 0;
            if (rc == GC_OK && rd == GC_OK) {
                if (dc.sert) {
                    n_sat = dc.synthese.n_sat;
                    fermes_min = dc.synthese.fermes_min;
                    bool ht = dc.synthese.has_triangle;
                    size_t tr = dc.synthese.triangle;
                    nom = rs_retiree(&etat, ht, tr) ? "TEMOIN" : rs_zone_ecartee(&etat, ht, tr) ? "BASE" : "SERT";
                } else {
                    nom = rs_regle(dc.motif);
                    n_sat = dc.qualite.n_sat;
                    fermes_min = dc.qualite.fermes_min;
                }
                gv_decision_free(&dc);
            }
            if (rc == GC_OK) {
                size_t i = 0;
                while (i < n_decisions && strcmp(decisions[i].nom, nom) != 0) i++;
                if (i == n_decisions) decisions[n_decisions++] = (compte){nom, 0};
                decisions[i].n++;
                lignes++;
                if (strcmp(nom, "SERT") == 0 && !has_premiere) {
                    has_premiere = true;
                    premiere = gc_wrap_sub(gv_rep_sod(instant), debut);
                }
                if (journal)
                    fprintf(journal, "%lld,%s,%zu,%zu,%zu,%zu,%zu\n", (long long)gv_rep_sod(instant), nom, n_sat,
                            fermes_min, presentes, fermes, ep.n_failures);
                rs_garder_dernier(&etat, &ep, &lot);
                rc = rs_publier_etat(&etat, false);
            }
            ge_net_epoch_free(&ep);
            rs_lot_free(&lot, nf);
            if (rc != GC_OK) break;
        }
    }
    if (rc != GC_OK) goto sortie;
    if ((rc = rs_publier_etat(&etat, true)) != GC_OK) goto sortie;
    ge_ds_cat(&d, "# ");
    ge_ds_sv(&d, gv_rep_court(&cible));
    ge_ds_cat(&d, " : mesures ");
    ge_ds_cat(&d, mesures_flux ? "flux" : "fichier");
    ge_ds_cat(&d, ", éphémérides ");
    ge_ds_cat(&d, eph_flux ? "flux" : "fichier");
    ge_ds_cat(&d, ", en-tête ");
    ge_ds_cat(&d, entete_flux ? "flux" : "fichier");
    ge_ds_cat(&d, ", amorce ");
    gv_ds_u(&d, reglages.amorce);
    ge_ds_cat(&d, " ; ");
    gv_ds_u(&d, lignes);
    ge_ds_cat(&d, " époques jugées, première servie à ");
    if (has_premiere) {
        gv_ds_i(&d, premiere);
        ge_ds_cat(&d, " s");
    } else {
        ge_ds_cat(&d, "jamais");
    }
    ge_ds_ch(&d, '\n');
    for (size_t i = 1; i < n_decisions; i++)
        for (size_t j = i; j > 0 && strcmp(decisions[j - 1].nom, decisions[j].nom) > 0; j--) {
            compte t = decisions[j];
            decisions[j] = decisions[j - 1];
            decisions[j - 1] = t;
        }
    for (size_t i = 0; i < n_decisions; i++) {
        ge_ds_uint(&d, decisions[i].n, 6, false);
        ge_ds_cat(&d, "  ");
        ge_ds_cat(&d, decisions[i].nom);
        ge_ds_ch(&d, '\n');
    }
    ge_ds_cat(&d, "codes L2 : ");
    if (etat.reseau) {
        const ge_net_core *c = &etat.reseau->core;
        for (size_t b = 0; b < nf && b < c->n_stations; b++) {
            if (b) ge_ds_ch(&d, ' ');
            ge_ds_sv(&d, noms[b]);
            ge_ds_ch(&d, ':');
            dbg_l2(&d, c->has_l2_station[b], c->l2_station[b]);
        }
    }
    ge_ds_ch(&d, '\n');
    if (etat.bases_surveillees) {
        ge_ds_cat(&d, "surveillance des bases : ");
        gv_ds_u(&d, etat.bases_ecartees);
        ge_ds_cat(&d, " mise(s) de côté\n");
    }
    if (etat.surveillance) {
        rs_surveillance *s = etat.surveillance;
        rs_surveillance_terminer(s);
        ge_ds_cat(&d, "station témoin ");
        ge_ds_cat(&d, s->nom);
        ge_ds_cat(&d, " : ");
        gv_ds_u(&d, s->retraits);
        ge_ds_cat(&d, " retrait(s), ");
        gv_ds_u(&d, s->retours);
        ge_ds_cat(&d, " retour(s)\n");
        if (s->site) {
            gv_etat_site es = gv_biais_site_etat(s->site->biais);
            ge_string tx = {0};
            if ((rc = gv_etat_site_texte(&es, &tx)) != GC_OK) goto sortie;
            ge_ds_cat(&d, "station témoin ");
            ge_ds_cat(&d, s->nom);
            ge_ds_cat(&d, " : ");
            ge_ds_sv(&d, sv_s(&tx));
            ge_ds_ch(&d, '\n');
            ge_string_free(&tx);
        }
    }
    if (etat.reseau) {
        const ge_net_core *c = &etat.reseau->core;
        uint64_t s[10] = {0}, refus[GE_NET_N_REFUSAL_KINDS] = {0};
        for (size_t i = 0; i < c->n_links; i++) {
            const ge_link_stats *x = &c->links[i].stats;
            s[0] += x->sat_epochs;
            s[1] += x->wl_sat_epochs;
            s[2] += x->nl_sat_epochs;
            s[3] += x->closed_sat_epochs;
            s[4] += x->slips;
            s[5] += x->wl_fixed;
            s[6] += x->wl_released;
            s[7] += x->nl_fixed;
            s[8] += x->nl_released;
            s[9] += x->closure_resets;
            for (int k = 0; k < GE_NET_N_REFUSAL_KINDS; k++) refus[k] += x->nl_refusals[k];
        }
        static const char *const TXT[] = {" sat×époques, voie large ", ", voie étroite ", ", fermés ", " ; sauts ",
                                          ", voie large fixée ", " relâchée ", ", voie étroite fixée ", " relâchée ",
                                          ", reprises après fermeture "};
        ge_ds_cat(&d, "cœur : ");
        for (int i = 0; i < 10; i++) {
            gv_ds_u(&d, s[i]);
            if (i < 9) ge_ds_cat(&d, TXT[i]);
        }
        ge_ds_ch(&d, '\n');
        refus_t rt[GE_NET_N_REFUSAL_KINDS];
        size_t nr = 0;
        for (int k = 0; k < GE_NET_N_REFUSAL_KINDS; k++)
            if (refus[k]) rt[nr++] = (refus_t){ge_refusal_kind_name((ge_ar_refusal_kind)k), refus[k]};
        qsort(rt, nr, sizeof *rt, cmp_refus);
        ge_ds_cat(&d, "refus de validation de la voie étroite : {");
        for (size_t i = 0; i < nr; i++) {
            if (i) ge_ds_cat(&d, ", ");
            dbg_str(&d, rt[i].nom);
            ge_ds_cat(&d, ": ");
            gv_ds_u(&d, rt[i].n);
        }
        ge_ds_cat(&d, "}\n");
    }
    if (mesures_flux) {
        ge_ds_cat(&d, "phases du fichier ");
        gv_ds_u(&d, signaux_fichier);
        ge_ds_cat(&d, ", phases sorties des trames ");
        gv_ds_u(&d, signaux_flux);
        ge_ds_cat(&d, "\nsatellites × époques du fichier ");
        gv_ds_u(&d, sats_fichier);
        ge_ds_cat(&d, ", sortis des trames ");
        gv_ds_u(&d, sats_flux);
        ge_ds_ch(&d, '\n');
        qsort(detail, n_detail, sizeof *detail, cmp_detail);
        for (size_t i = 0; i < n_detail; i++) {
            const detail_t *t = &detail[i];
            if (t->c[0] == t->c[2] && t->c[1] == t->c[3]) continue;
            ge_ds_cat(&d, "  ");
            ge_ds_ch(&d, t->sys);
            ge_ds_ch(&d, ' ');
            gv_ds_u(&d, t->bande);
            ge_ds_cp(&d, t->attr);
            ge_ds_cat(&d, " : codes ");
            gv_ds_u(&d, t->c[0]);
            ge_ds_cat(&d, " → ");
            gv_ds_u(&d, t->c[2]);
            ge_ds_cat(&d, ", phases ");
            gv_ds_u(&d, t->c[1]);
            ge_ds_cat(&d, " → ");
            gv_ds_u(&d, t->c[3]);
            ge_ds_ch(&d, '\n');
        }
    }
    if (d.oom) rc = GC_ERR_NOMEM;
    else gv_sortie(&d);
sortie:
    ge_ds_free(&d);
    if (journal) fclose(journal);
    free(detail);
    free(deplacements);
    free(a_plat);
    free(index_cible);
    if (index)
        for (size_t b = 0; b < nf; b++) free(index[b]);
    free(index);
    free(n_index);
    if (encodeurs)
        for (size_t b = 0; b < nf; b++) ge_msm7_encoder_free(&encodeurs[b]);
    free(encodeurs);
    if (decodeurs)
        for (size_t b = 0; b < nf; b++) ge_feeder_free(&decodeurs[b]);
    free(decodeurs);
    if (verrous)
        for (size_t b = 0; b < nf; b++) gv_verrous_free(verrous[b]);
    free(verrous);
    gv_verrous_free(verrou_t);
    ge_msm7_encoder_free(&enc_t);
    ge_feeder_free(&dec_t);
    ge_feeder_free(&passe);
    free(instants);
    if (has_etat) rs_etat_free(&etat);
    free(noms);
    for (size_t i = 0; i < nf; i++) gv_rep_fichier_free(&fichiers[i]);
    free(fichiers);
    gv_rep_fichier_free(&cible);
    gv_rep_jeu_free(&jeu);
    return rc;
}
