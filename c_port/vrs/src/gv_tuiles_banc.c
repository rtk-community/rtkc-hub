/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Commandes hors ligne du mode tuiles (`gnss-vrs tuiles fabrique|parcours|charge`) : port de
 * crates/gnss-vrs/src/tuiles/banc.rs. Le cœur réseau tourne sur les fichiers comme dans
 * `gnss-vrs repetition fabrique`. */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "gnss_codec/gc_geo.h"
#include "gnss_codec/gc_rs.h"
#include "gnss_engine/ge_simnet.h"
#include "gnss_vrs/gv_commandes.h"
#include "gnss_vrs/gv_etat.h"
#include "gnss_vrs/gv_geometrie.h"
#include "gnss_vrs/gv_synthese.h"
#include "gnss_vrs/gv_tuiles.h"
#include "gv_repetition.h"

static ge_sv sv_s(const ge_string *s) { return ge_sv_of(s->s ? s->s : "", s->len); }

static double monotone(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

/* ---- Banc : le réseau d'un dossier ------------------------------------------------------------ */
typedef struct {
    int64_t k;
    size_t i;
} cle_i;

typedef struct {
    gv_rep_jeu jeu;
    gv_rep_fichier *f;
    size_t n;
    ge_net_station *st;
    ge_net_core core;
    bool has_core;
    cle_i **index;
    size_t *n_index;
    int64_t *instants;
    size_t n_inst;
    ge_epoch_obs *lot; /* n cases */
    const ge_epoch_obs **bases;
} banc;

static void banc_free(banc *b)
{
    for (size_t i = 0; i < b->n; i++) {
        gv_rep_fichier_free(&b->f[i]);
        if (b->index) free(b->index[i]);
        if (b->lot && b->bases && b->bases[i]) ge_epoch_obs_free(&b->lot[i]);
    }
    free(b->f);
    free(b->st);
    if (b->has_core) ge_net_core_free(&b->core);
    free(b->index);
    free(b->n_index);
    free(b->instants);
    free(b->lot);
    free(b->bases);
    gv_rep_jeu_free(&b->jeu);
}

static int cmp_cle(const void *a, const void *c)
{
    const cle_i *x = a, *y = c;
    if (x->k != y->k) return x->k < y->k ? -1 : 1;
    return x->i < y->i ? -1 : x->i > y->i;
}

static int cmp_i64(const void *a, const void *c)
{
    int64_t x = *(const int64_t *)a, y = *(const int64_t *)c;
    return (x > y) - (x < y);
}

/* `Banc::ouvrir(jeu, sauf)` : prend le jeu. */
static int banc_ouvrir(banc *b, const gv_rep_liste *sauf, ge_ds *err)
{
    b->f = calloc(b->jeu.n_stations + 1, sizeof *b->f);
    if (!b->f) return GC_ERR_NOMEM;
    for (size_t i = 0; i < b->jeu.n_stations; i++) {
        ge_sv nom = sv_s(&b->jeu.stations[i]);
        bool exclu = false;
        for (size_t k = 0; k < sauf->n && !exclu; k++) {
            ge_sv s = sauf->v[k];
            exclu = ge_sv_eq_sv(s, nom) || (gv_rep_court_nom(nom).n == 4 && nom.n >= 4 && ge_sv_eq_sv(gv_rep_court_nom(nom), s));
        }
        if (exclu) continue;
        int rc = gv_rep_charger(&b->jeu, nom, &b->f[b->n], err);
        if (rc != GC_OK) return rc;
        b->n++;
    }
    if (b->n < 3) {
        ge_ds_cat(err, "il faut au moins trois bases");
        return GC_ERR_DOMAIN;
    }
    b->st = calloc(b->n, sizeof *b->st);
    b->index = calloc(b->n, sizeof *b->index);
    b->n_index = calloc(b->n, sizeof *b->n_index);
    b->lot = calloc(b->n, sizeof *b->lot);
    b->bases = calloc(b->n, sizeof *b->bases);
    if (!b->st || !b->index || !b->n_index || !b->lot || !b->bases) return GC_ERR_NOMEM;
    for (size_t i = 0; i < b->n; i++) gv_rep_station_du_coeur(&b->f[i], &b->st[i]);
    ge_net_config cfg;
    ge_net_config_default(&cfg);
    int rc = ge_net_core_new(&b->core, &cfg, b->st, b->n);
    if (rc != GC_OK) return rc;
    b->has_core = true;
    size_t total = 0;
    for (size_t i = 0; i < b->n; i++) {
        const ge_rinex_obs *o = &b->f[i].obs;
        b->index[i] = malloc((o->n_epochs + 1) * sizeof **b->index);
        if (!b->index[i]) return GC_ERR_NOMEM;
        for (size_t k = 0; k < o->n_epochs; k++) b->index[i][k] = (cle_i){o->epochs[k].t.sec, k};
        qsort(b->index[i], o->n_epochs, sizeof **b->index, cmp_cle);
        size_t m = 0;
        for (size_t k = 0; k < o->n_epochs; k++) {
            if (m && b->index[i][m - 1].k == b->index[i][k].k) b->index[i][m - 1] = b->index[i][k];
            else b->index[i][m++] = b->index[i][k];
        }
        b->n_index[i] = m;
        total += m;
    }
    b->instants = malloc((total + 1) * sizeof *b->instants);
    if (!b->instants) return GC_ERR_NOMEM;
    for (size_t i = 0; i < b->n; i++)
        for (size_t k = 0; k < b->n_index[i]; k++) b->instants[b->n_inst++] = b->index[i][k].k;
    qsort(b->instants, b->n_inst, sizeof *b->instants, cmp_i64);
    size_t m = 0;
    for (size_t i = 0; i < b->n_inst; i++)
        if (!m || b->instants[m - 1] != b->instants[i]) b->instants[m++] = b->instants[i];
    b->n_inst = m;
    return GC_OK;
}

/* `lot(k)` : b->bases (GPS et Galileo). */
static int banc_lot(banc *b, int64_t k)
{
    for (size_t i = 0; i < b->n; i++) {
        if (b->bases[i]) ge_epoch_obs_free(&b->lot[i]);
        b->bases[i] = nullptr;
        size_t lo = 0, hi = b->n_index[i];
        while (lo < hi) {
            size_t mm = lo + (hi - lo) / 2;
            if (b->index[i][mm].k < k) lo = mm + 1;
            else hi = mm;
        }
        if (lo < b->n_index[i] && b->index[i][lo].k == k) {
            int rc = gv_rep_gps_galileo(&b->f[i].obs.epochs[b->index[i][lo].i], &b->lot[i]);
            if (rc != GC_OK) return rc;
            b->bases[i] = &b->lot[i];
        }
    }
    return GC_OK;
}

static int banc_origine(const banc *b, const gv_rep_options *o, ge_geodetic *out, ge_ds *err)
{
    const ge_sv *t = gv_rep_texte(o, "origine");
    if (t) {
        double v[2];
        size_t n = 0, a = 0;
        bool fini = true;
        for (size_t i = 0; i <= t->n; i++) {
            if (i < t->n && t->p[i] != ',') continue;
            double x;
            if (ge_parse_f64(ge_sv_trim(ge_sv_of(t->p + a, i - a)), &x)) {
                if (n < 2) v[n] = x;
                if (!isfinite(x)) fini = false;
                n++;
            }
            a = i + 1;
        }
        if (n != 2 || !fini) {
            ge_ds_cat(err, "--origine LAT,LON attendu, lu « ");
            ge_ds_sv(err, *t);
            ge_ds_cat(err, " »");
            return GC_ERR_DOMAIN;
        }
        *out = (ge_geodetic){gc_to_radians(v[0]), gc_to_radians(v[1]), 0.0};
        return GC_OK;
    }
    double nf = (double)b->n, c[3] = {0.0, 0.0, 0.0};
    for (size_t i = 0; i < b->n; i++) {
        double q[3] = {b->f[i].arp[0] / nf, b->f[i].arp[1] / nf, b->f[i].arp[2] / nf}, s[3];
        ge_add(c, q, s);
        memcpy(c, s, sizeof c);
    }
    *out = ge_geodetic_from_ecef(c);
    return GC_OK;
}

static int lire_reglages(const gv_rep_options *o, gv_reglages_tuiles *r, ge_ds *err)
{
    *r = (gv_reglages_tuiles){0};
    const ge_sv *h = gv_rep_texte(o, "hauteur");
    if (h && !ge_sv_eq(*h, "bases")) {
        double x;
        if (!ge_parse_f64(*h, &x) || !isfinite(x)) {
            ge_ds_cat(err, "--hauteur : « bases » ou un nombre, lu « ");
            ge_ds_sv(err, *h);
            ge_ds_cat(err, " »");
            return GC_ERR_DOMAIN;
        }
        r->hauteur = (gv_hauteur){true, x};
    }
    const ge_sv *m = gv_rep_texte(o, "methode");
    r->methode = GV_LINEAIRE;
    if (m && ge_sv_eq(*m, "plan")) r->methode = GV_MOINDRES_CARRES;
    else if (m && !ge_sv_eq(*m, "lineaire")) {
        ge_ds_cat(err, "--methode : lineaire ou plan, lu « ");
        ge_ds_sv(err, *m);
        ge_ds_cat(err, " »");
        return GC_ERR_DOMAIN;
    }
    double x;
    int rc = gv_rep_nombre(o, "marge-km", 1.0, &x, err);
    if (rc != GC_OK) return rc;
    r->marge_m = x * 1e3;
    if ((rc = gv_rep_nombre(o, "periode-station-s", 10.0, &r->periode_station_s, err)) != GC_OK) return rc;
    if (!gv_rep_texte_est(o, "ecart-max-m", "aucun")) {
        r->has_ecart_max = true;
        if ((rc = gv_rep_nombre(o, "ecart-max-m", GV_ECART_MAX_M, &r->ecart_max_m, err)) != GC_OK) return rc;
    }
    if ((rc = gv_rep_nombre(o, "retour-s", 600.0, &r->retour_s, err)) != GC_OK) return rc;
    if ((rc = gv_rep_nombre(o, "suivi-perso-km", 5.0, &x, err)) != GC_OK) return rc;
    r->suivi_perso_m = x * 1e3;
    return GC_OK;
}

static int rayon_m(const gv_rep_options *o, double *r, ge_ds *err)
{
    double x;
    int rc = gv_rep_nombre(o, "taille-km", 10.0, &x, err);
    if (rc != GC_OK) return rc;
    *r = x * 1e3;
    if (*r <= 0.0) {
        ge_ds_cat(err, "--taille-km doit être positif");
        return GC_ERR_DOMAIN;
    }
    return GC_OK;
}

static int ecrire_rinex(const char *chemin, const char *marqueur, const double position[3], const ge_epoch_obs *e, size_t n,
                        ge_ds *err)
{
    ge_rinex_obs_header h = {.version = 3.04, .has_approx_xyz = true, .has_interval = true, .interval = 1.0};
    memcpy(h.approx_xyz, position, sizeof h.approx_xyz);
    ge_ds a = {0}, b = {0}, c = {0};
    ge_ds_cat(&a, marqueur);
    ge_ds_cat(&b, "VIRTUELLE VBS TUILES");
    ge_ds_cat(&c, GV_ANTENNE_NULLE);
    int rc = gv_ds_give(&a, &h.marker);
    if (rc == GC_OK) rc = gv_ds_give(&b, &h.receiver_type);
    if (rc == GC_OK) rc = gv_ds_give(&c, &h.antenna_type);
    ge_ds_free(&b);
    ge_ds_free(&c);
    if (rc == GC_OK) rc = gv_rep_types_vus(e, n, &h);
    ge_string t = {0};
    if (rc == GC_OK) rc = ge_write_rinex_obs(&h, e, n, &t);
    ge_rinex_obs_header_free(&h);
    if (rc == GC_OK) rc = gv_ecrire_fichier(chemin, t.s ? t.s : "", t.len, err);
    ge_string_free(&t);
    return rc;
}

/* `deplace(depart, distance, azimut)`. */
static ge_geodetic deplace(const double depart[3], double d, double az)
{
    ge_geodetic g = ge_geodetic_from_ecef(depart);
    double v[3] = {d * sin(az), d * cos(az), 0.0}, w[3], brut[3];
    ge_geodetic_from_enu(&g, v, w);
    ge_add(depart, w, brut);
    ge_geodetic r = ge_geodetic_from_ecef(brut);
    r.h = 0.0;
    return r;
}

static void tuile_nom(ge_ds *d, gv_tuile t)
{
    char b[48];
    size_t k = gv_tuile_nom(t, b, sizeof b);
    if (k > sizeof b - 1) k = sizeof b - 1;
    ge_ds_catn(d, b, k);
}

static const gv_envoi *envoi_de(const gv_envoi *e, size_t n, uint64_t id)
{
    for (size_t i = 0; i < n; i++)
        if (e[i].id == id) return &e[i];
    return nullptr;
}

/* Époques possédées (copies). */
typedef struct {
    ge_epoch_obs *v;
    size_t n, cap;
} epoques;

static int epoques_push(epoques *e, const ge_epoch_obs *x)
{
    if (e->n == e->cap) {
        size_t nc = e->cap ? 2 * e->cap : 64;
        ge_epoch_obs *g = realloc(e->v, nc * sizeof *g);
        if (!g) return GC_ERR_NOMEM;
        e->v = g;
        e->cap = nc;
    }
    int rc = gv_rep_epoque_clone(x, &e->v[e->n]);
    if (rc == GC_OK) e->n++;
    return rc;
}

static void epoques_free(epoques *e)
{
    for (size_t i = 0; i < e->n; i++) ge_epoch_obs_free(&e->v[i]);
    free(e->v);
    *e = (epoques){0};
}

typedef struct {
    const char *regle;
    uint64_t n;
} refus_n;

static void refus_plus(refus_n *r, size_t *n, const char *regle)
{
    size_t k = 0;
    while (k < *n && strcmp(r[k].regle, regle) != 0) k++;
    if (k == *n) r[(*n)++] = (refus_n){regle, 0};
    r[k].n++;
}

static int cmp_refus(const void *a, const void *b) { return strcmp(((const refus_n *)a)->regle, ((const refus_n *)b)->regle); }

static int ecrire_c(const gv_rep_options *o, const char *cle, const ge_ds *d, ge_ds *err)
{
    const ge_sv *v = gv_rep_texte(o, cle);
    if (!v) return GC_OK;
    char *c = gv_rep_cstr(*v);
    if (!c) return GC_ERR_NOMEM;
    int rc = gv_ecrire_fichier(c, d->s ? d->s : "", d->len, err);
    free(c);
    return rc;
}

static void reseau_de(const banc *b, const ge_net_epoch *ep, ge_epoch t, gv_reseau_tuiles *r)
{
    *r = (gv_reseau_tuiles){&b->core, ep, &b->jeu.nav, b->bases, b->n, t};
}

/* ---- fabrique ------------------------------------------------------------------------------- */
static int fabrique(const gv_rep_options *o, ge_ds *err)
{
    banc b = {0};
    gv_rep_fichier cible = {0};
    gv_service_tuiles *svc = nullptr;
    epoques virt = {0}, perso = {0};
    ge_ds etats = {0}, rtcm = {0}, indicateur = {0}, d = {0};
    gv_rep_liste sauf = {0};
    refus_n refus[GV_N_REFUS + 2];
    size_t n_refus = 0;
    bool has_perso = false;
    double pos_perso[3] = {0};
    int rc = gv_rep_jeu_ouvrir(o, &b.jeu, err);
    ge_sv cn;
    size_t ci = 0;
    if (rc == GC_OK) rc = gv_rep_requis(o, "cible", &cn, err);
    if (rc == GC_OK) rc = gv_rep_nom_complet(&b.jeu, cn, &ci, err);
    if (rc == GC_OK) rc = gv_rep_charger(&b.jeu, sv_s(&b.jeu.stations[ci]), &cible, err);
    ge_sv complet = rc == GC_OK ? sv_s(&b.jeu.stations[ci]) : ge_sv_cstr("");
    if (rc == GC_OK) {
        sauf.v = malloc(sizeof *sauf.v);
        if (!sauf.v) rc = GC_ERR_NOMEM;
        else sauf.v[0] = complet, sauf.n = 1;
    }
    if (rc == GC_OK) rc = banc_ouvrir(&b, &sauf, err);
    double rayon, dk, az;
    if (rc == GC_OK) rc = rayon_m(o, &rayon, err);
    if (rc == GC_OK) rc = gv_rep_nombre(o, "decalage-km", 0.0, &dk, err);
    if (rc == GC_OK) rc = gv_rep_nombre(o, "azimut-deg", 0.0, &az, err);
    if (rc != GC_OK) goto sortie;
    double dd = dk * 1e3;
    gv_pavage pav;
    if (gv_pavage_nouveau(deplace(cible.arp, dd, gc_to_radians(az)), rayon, &pav) != GC_OK) {
        ge_ds_cat(err, "pavage illisible");
        rc = GC_ERR_DOMAIN;
        goto sortie;
    }
    gv_tuile tuile = gv_pavage_tuile(&pav, cible.arp);
    if (tuile.q != 0 || tuile.r != 0) {
        ge_ds_cat(err, "à ");
        gv_ds_f(err, dd / 1e3, 1);
        ge_ds_cat(err, " km dans cet azimut, le rover sort de la tuile (rayon ");
        gv_ds_f(err, rayon / 1e3, 1);
        ge_ds_cat(err, " km) : prenez un azimut multiple de 60° ou un décalage plus petit");
        rc = GC_ERR_DOMAIN;
        goto sortie;
    }
    gv_reglages_tuiles regl;
    if ((rc = lire_reglages(o, &regl, err)) != GC_OK) goto sortie;
    rc = gv_service_tuiles_nouveau(&pav, &regl, &b.core, &svc);
    if (rc == GC_NONE) {
        ge_ds_cat(err, "réseau vide");
        rc = GC_ERR_DOMAIN;
    }
    if (rc != GC_OK) goto sortie;
    bool ch;
    gv_tuile ta, tn;
    if ((rc = gv_service_tuiles_position(svc, 1, cible.arp, &ch, &ta, &tn)) != GC_OK) goto sortie;
    const gv_flux *fl = gv_service_tuiles_flux(svc, tuile);
    if (!fl) {
        ge_ds_cat(err, "tuile non ouverte");
        rc = GC_ERR_DOMAIN;
        goto sortie;
    }
    double centre[3];
    gv_flux_centre(fl, centre);
    ge_ds_cat(&etats, "gps_s,etat,regle,ecart_mm\n");
    ge_ds_cat(&indicateur,
              "gps_s,pente_iono_ppm,pente_nondisp_ppm,ecart_prevu_mm,n,ecart_2e_mm,ecart_3e_mm,ecart_med_mm\n");
    double d3[3];
    ge_sub(cible.arp, centre, d3);
    double d_rover = ge_norm(d3);
    bool avec_indicateur = gv_rep_texte(o, "indicateur") != nullptr;
    double calcul = 0.0;
    for (size_t q = 0; q < b.n_inst && rc == GC_OK; q++) {
        int64_t k = b.instants[q];
        if ((rc = banc_lot(&b, k)) != GC_OK) break;
        ge_epoch t = ge_epoch_new(k, 0.0);
        double depart = monotone();
        ge_net_epoch ep = {0};
        if ((rc = ge_net_core_process(&b.core, t, b.bases, b.n, &b.jeu.nav, &ep)) != GC_OK) break;
        gv_reseau_tuiles r;
        reseau_de(&b, &ep, t, &r);
        gv_gardes g = {0};
        gv_envoi *env = nullptr;
        size_t ne = 0;
        rc = gv_service_tuiles_epoque(svc, &r, &g, &env, &ne);
        calcul += monotone() - depart;
        if (rc == GC_OK && avec_indicateur) {
            gv_pentes pa = {0}, pb = {0}, pire = {0};
            int ra = gv_service_tuiles_pentes_au(svc, &r, centre, &pa);
            int rb = gv_service_tuiles_pentes_au(svc, &r, cible.arp, &pb);
            if (ra == GC_ERR_NOMEM || rb == GC_ERR_NOMEM) rc = GC_ERR_NOMEM;
            if (rc == GC_OK) rc = gv_pentes_pire(&pa, &pb, &pire);
            double *tr = nullptr;
            if (rc == GC_OK) rc = gv_pentes_triees(&pire, &tr);
            if (rc == GC_OK) {
                size_t nt = pire.n_par;
                double r1 = nt > 1 ? tr[1] : 0.0, r2 = nt > 2 ? tr[2] : 0.0, rm = nt > nt / 2 ? tr[nt / 2] : 0.0;
                gv_ds_i(&indicateur, k);
                ge_ds_ch(&indicateur, ',');
                gv_ds_f(&indicateur, pire.iono * 1e6, 3);
                ge_ds_ch(&indicateur, ',');
                gv_ds_f(&indicateur, pire.nondisp * 1e6, 3);
                ge_ds_ch(&indicateur, ',');
                gv_ds_f(&indicateur, gv_pentes_ecart_m(&pire, d_rover) * 1e3, 1);
                ge_ds_ch(&indicateur, ',');
                gv_ds_u(&indicateur, pire.n);
                ge_ds_ch(&indicateur, ',');
                gv_ds_f(&indicateur, r1 * d_rover * 1e3, 1);
                ge_ds_ch(&indicateur, ',');
                gv_ds_f(&indicateur, r2 * d_rover * 1e3, 1);
                ge_ds_ch(&indicateur, ',');
                gv_ds_f(&indicateur, rm * d_rover * 1e3, 1);
                ge_ds_ch(&indicateur, '\n');
            }
            free(tr);
            gv_pentes_free(&pa);
            gv_pentes_free(&pb);
            gv_pentes_free(&pire);
        }
        const gv_envoi *e1 = rc == GC_OK ? envoi_de(env, ne, 1) : nullptr;
        bool ligne_tuile = true;
        if (e1 && e1->kind == GV_ENVOI_TUILE) {
            if (e1->has_entete) ge_ds_catn(&rtcm, (const char *)e1->entete.p, e1->entete.n);
            ge_ds_catn(&rtcm, (const char *)e1->octets.p, e1->octets.n);
            const gv_flux *f2 = gv_service_tuiles_flux(svc, tuile);
            const ge_epoch_obs *dern = f2 ? gv_flux_derniere(f2) : nullptr;
            if (dern) rc = epoques_push(&virt, dern);
        } else if (e1 && e1->kind == GV_ENVOI_PERSONNELLE) {
            if (e1->has_entete) ge_ds_catn(&rtcm, (const char *)e1->entete.p, e1->entete.n);
            ge_ds_catn(&rtcm, (const char *)e1->octets.p, e1->octets.n);
            gv_abonne_vue av;
            if (gv_service_tuiles_abonne(svc, 1, &av) && av.has_personnelle) {
                has_perso = true;
                memcpy(pos_perso, av.position_personnelle, sizeof pos_perso);
                if (av.derniere_personnelle) rc = epoques_push(&perso, av.derniere_personnelle);
            }
            gv_ds_i(&etats, k);
            ge_ds_cat(&etats, ",perso,,");
            gv_ds_f(&etats, e1->ecart_m * 1e3, 1);
            ge_ds_ch(&etats, '\n');
            ligne_tuile = false;
        } else if (e1 && e1->kind == GV_ENVOI_REPLI) {
            const char *rg = gv_refus_regle(e1->refus);
            refus_plus(refus, &n_refus, rg);
            gv_ds_i(&etats, k);
            ge_ds_cat(&etats, ",repli,");
            ge_ds_cat(&etats, rg);
            ge_ds_cat(&etats, ",\n");
            ligne_tuile = false;
        } else if (rc == GC_OK) {
            refus_plus(refus, &n_refus, "ABSENT");
        }
        if (rc == GC_OK && ligne_tuile) {
            gv_ds_i(&etats, k);
            ge_ds_cat(&etats, ",tuile,,\n");
        }
        gv_envois_free(env, ne);
        ge_net_epoch_free(&ep);
    }
    if (rc != GC_OK) goto sortie;
    char *c = nullptr;
    if ((rc = gv_rep_requis_c(o, "sortie", &c, err)) != GC_OK) goto sortie;
    rc = ecrire_rinex(c, "VBS", centre, virt.v, virt.n, err);
    free(c);
    if (rc != GC_OK) goto sortie;
    const ge_sv *sp = gv_rep_texte(o, "sortie-perso");
    if (sp && has_perso) {
        c = gv_rep_cstr(*sp);
        if (!c) rc = GC_ERR_NOMEM;
        else rc = ecrire_rinex(c, "VRS", pos_perso, perso.v, perso.n, err);
        free(c);
        if (rc != GC_OK) goto sortie;
        ge_ds_cat(&d, "personnelle : ");
        gv_ds_f(&d, pos_perso[0], 4);
        ge_ds_ch(&d, ',');
        gv_ds_f(&d, pos_perso[1], 4);
        ge_ds_ch(&d, ',');
        gv_ds_f(&d, pos_perso[2], 4);
        ge_ds_ch(&d, '\n');
        gv_sortie(&d);
        d.len = 0;
    }
    if ((rc = ecrire_c(o, "etats", &etats, err)) != GC_OK) goto sortie;
    if ((rc = ecrire_c(o, "rtcm", &rtcm, err)) != GC_OK) goto sortie;
    if ((rc = ecrire_c(o, "indicateur", &indicateur, err)) != GC_OK) goto sortie;
    size_t n = b.n_inst > 1 ? b.n_inst : 1;
    ge_geodetic g = ge_geodetic_from_ecef(centre);
    ge_ds_cat(&d, "tuiles fabrique : tuile ");
    tuile_nom(&d, tuile);
    ge_ds_cat(&d, " (identifiant ");
    gv_ds_u(&d, gv_tuile_identifiant(tuile));
    ge_ds_cat(&d, "), rayon ");
    gv_ds_f(&d, rayon / 1e3, 1);
    ge_ds_cat(&d, " km, rover à ");
    gv_ds_f(&d, d_rover, 0);
    ge_ds_cat(&d, " m du centre\ncentre : ");
    gv_ds_f(&d, centre[0], 4);
    ge_ds_ch(&d, ',');
    gv_ds_f(&d, centre[1], 4);
    ge_ds_ch(&d, ',');
    gv_ds_f(&d, centre[2], 4);
    ge_ds_cat(&d, "\ncentre géodésique : ");
    gv_ds_f(&d, gc_to_degrees(g.lat), 8);
    ge_ds_ch(&d, ' ');
    gv_ds_f(&d, gc_to_degrees(g.lon), 8);
    ge_ds_ch(&d, ' ');
    gv_ds_f(&d, g.h, 3);
    ge_ds_cat(&d, "\ntuiles fabrique : ");
    gv_ds_u(&d, b.n_inst);
    ge_ds_cat(&d, " époques, ");
    gv_ds_u(&d, virt.n);
    ge_ds_cat(&d, " servies (");
    gv_ds_f(&d, 100.0 * (double)virt.n / (double)n, 1);
    ge_ds_cat(&d, " %), calcul ");
    gv_ds_f(&d, calcul * 1e3 / (double)n, 2);
    ge_ds_cat(&d, " ms par époque\n");
    qsort(refus, n_refus, sizeof *refus, cmp_refus);
    for (size_t i = 0; i < n_refus; i++) {
        ge_ds_cat(&d, "tuiles fabrique : ");
        gv_ds_u(&d, refus[i].n);
        ge_ds_cat(&d, " époques en repli, règle ");
        ge_ds_cat(&d, refus[i].regle);
        ge_ds_ch(&d, '\n');
    }
    ge_ds_cat(&d, "tuiles fabrique : ");
    gv_ds_u(&d, perso.n);
    ge_ds_cat(&d, " époques en station personnelle\n");
    if (d.oom || etats.oom || rtcm.oom || indicateur.oom) rc = GC_ERR_NOMEM;
    else gv_sortie(&d);
sortie:
    gv_service_tuiles_free(svc);
    epoques_free(&virt);
    epoques_free(&perso);
    ge_ds_free(&etats);
    ge_ds_free(&rtcm);
    ge_ds_free(&indicateur);
    ge_ds_free(&d);
    gv_rep_liste_free(&sauf);
    gv_rep_fichier_free(&cible);
    banc_free(&b);
    return rc;
}

/* ---- Trajectoire vraie -------------------------------------------------------------------------- */
typedef struct {
    int64_t k;
    double p[3];
} point_t;

static int cmp_point(const void *a, const void *c)
{
    const point_t *x = a, *y = c;
    return (x->k > y->k) - (x->k < y->k);
}

static int trajectoire(const gv_rep_options *o, ge_sv nom, point_t **out, size_t *n, ge_ds *err)
{
    *out = nullptr;
    *n = 0;
    ge_sv dossier;
    int rc = gv_rep_requis(o, "simule", &dossier, err);
    if (rc != GC_OK) return rc;
    ge_ds chemin = {0};
    gv_chemin_joindre(&chemin, dossier, ge_sv_cstr("truth.json"));
    if (chemin.oom) return GC_ERR_NOMEM;
    FILE *f = fopen(chemin.s, "rbe");
    if (!f) {
        ge_ds_catn(err, chemin.s, chemin.len);
        ge_ds_cat(err, " : ");
        gv_ds_io(err, errno);
        ge_ds_free(&chemin);
        return GC_ERR_DOMAIN;
    }
    ge_ds_free(&chemin);
    ge_ds t = {0};
    char b[65536];
    size_t k;
    while ((k = fread(b, 1, sizeof b, f)) > 0) ge_ds_catn(&t, b, k);
    fclose(f);
    if (t.oom) {
        ge_ds_free(&t);
        return GC_ERR_NOMEM;
    }
    ge_network_truth v = {0};
    ge_string e2 = {0};
    rc = ge_network_truth_from_json((const uint8_t *)(t.s ? t.s : ""), t.len, &v, &e2);
    ge_ds_free(&t);
    if (rc == GC_ERR_DOMAIN) {
        ge_ds_cat(err, "truth.json : ");
        ge_ds_sv(err, sv_s(&e2));
    }
    ge_string_free(&e2);
    if (rc != GC_OK) return rc;
    const ge_receiver_truth *r = ge_network_truth_receiver(&v, nom.p, nom.n);
    if (!r) {
        ge_ds_sv(err, nom);
        ge_ds_cat(err, " : absent de truth.json");
        ge_network_truth_free(&v);
        return GC_ERR_DOMAIN;
    }
    ge_epoch debut = ge_epoch_from_gps(v.start_gps_week, v.start_gps_tow);
    *out = malloc((r->n_epochs + 1) * sizeof **out);
    if (!*out) {
        ge_network_truth_free(&v);
        return GC_ERR_NOMEM;
    }
    for (size_t i = 0; i < r->n_epochs; i++) {
        (*out)[i].k = ge_epoch_add_secs(debut, r->epochs[i].t_s).sec;
        memcpy((*out)[i].p, r->epochs[i].ecef, sizeof (*out)[i].p);
    }
    /* `collect` dans un BTreeMap : clés triées, la dernière l'emporte. */
    size_t m = r->n_epochs;
    for (size_t i = 1; i < m; i++) {
        point_t x = (*out)[i];
        size_t j = i;
        while (j > 0 && cmp_point(&(*out)[j - 1], &x) > 0) {
            (*out)[j] = (*out)[j - 1];
            j--;
        }
        (*out)[j] = x;
    }
    size_t w = 0;
    for (size_t i = 0; i < m; i++) {
        if (w && (*out)[w - 1].k == (*out)[i].k) (*out)[w - 1] = (*out)[i];
        else (*out)[w++] = (*out)[i];
    }
    *n = w;
    ge_network_truth_free(&v);
    return GC_OK;
}

static const point_t *point_de(const point_t *v, size_t n, int64_t k)
{
    point_t cle = {.k = k};
    return bsearch(&cle, v, n, sizeof *v, cmp_point);
}

static int creer_dossier(ge_sv s, char **out, ge_ds *err)
{
    *out = gv_rep_cstr(s);
    if (!*out) return GC_ERR_NOMEM;
    /* `create_dir_all`. */
    char *p = *out;
    for (char *q = p + 1; *q; q++) {
        if (*q != '/') continue;
        *q = 0;
        (void)mkdir(p, 0777);
        *q = '/';
    }
    if (mkdir(p, 0777) != 0 && errno != EEXIST) {
        ge_ds_sv(err, s);
        ge_ds_cat(err, " : ");
        gv_ds_io(err, errno);
        return GC_ERR_DOMAIN;
    }
    struct stat st;
    if (stat(p, &st) != 0 || !S_ISDIR(st.st_mode)) {
        ge_ds_sv(err, s);
        ge_ds_cat(err, " : ");
        gv_ds_io(err, EEXIST);
        return GC_ERR_DOMAIN;
    }
    return GC_OK;
}

static int ecrire_dans(const char *dossier, const char *fichier, const ge_ds *d, ge_ds *err)
{
    ge_ds c = {0};
    gv_chemin_joindre(&c, ge_sv_cstr(dossier), ge_sv_cstr(fichier));
    if (c.oom) return GC_ERR_NOMEM;
    int rc = gv_ecrire_fichier(c.s, d->s ? d->s : "", d->len, err);
    ge_ds_free(&c);
    return rc;
}

static void ligne_bases(ge_ds *d, const banc *b)
{
    ge_ds_cat(d, "base,x,y,z\n");
    for (size_t i = 0; i < b->n; i++) {
        ge_ds_sv(d, gv_rep_court(&b->f[i]));
        for (int k = 0; k < 3; k++) {
            ge_ds_ch(d, ',');
            gv_ds_f(d, b->f[i].arp[k], 4);
        }
        ge_ds_ch(d, '\n');
    }
}

/* ---- parcours (mode VRS) --------------------------------------------------------------------- */
typedef struct {
    char nom[32];
    double q[3];
    ge_msm7_encoder enc;
    epoques e;
} pose;

static const char *motif_dbg(gv_motif m)
{
    switch (m) {
    case GV_HORS_DU_RESEAU: return "HorsDuReseau";
    case GV_TRIANGLE_OUVERT: return "TriangleOuvert";
    case GV_TROP_PEU_DE_SATELLITES: return "TropPeuDeSatellites";
    }
    return "";
}

static int parcours_vrs(const gv_rep_options *o, ge_ds *err)
{
    banc b = {0};
    point_t *traj = nullptr;
    size_t nt = 0;
    pose *poses = nullptr;
    size_t np = 0, cap_p = 0;
    ge_ds etats = {0}, liste = {0}, lb = {0}, d = {0};
    gv_rep_liste sauf = {0};
    double *coords = nullptr, (*marq)[3] = nullptr;
    char *sortie = nullptr;
    ge_sv nom;
    int rc = gv_rep_requis(o, "rover", &nom, err);
    if (rc == GC_OK) rc = trajectoire(o, nom, &traj, &nt, err);
    if (rc == GC_OK) rc = gv_rep_jeu_ouvrir(o, &b.jeu, err);
    if (rc == GC_OK) {
        sauf.v = malloc(sizeof *sauf.v);
        if (!sauf.v) rc = GC_ERR_NOMEM;
        else sauf.v[0] = nom, sauf.n = 1;
    }
    if (rc == GC_OK) rc = banc_ouvrir(&b, &sauf, err);
    double suivi_m = 5.0;
    if (rc == GC_OK) rc = gv_rep_nombre(o, "vrs-suivi-km", 5.0, &suivi_m, err);
    suivi_m *= 1e3;
    ge_sv sv;
    if (rc == GC_OK) rc = gv_rep_requis(o, "sortie", &sv, err);
    if (rc == GC_OK) rc = creer_dossier(sv, &sortie, err);
    if (rc != GC_OK) goto sortie_;
    marq = malloc(b.n * sizeof *marq);
    coords = malloc(2 * b.n * sizeof *coords);
    if (!marq || !coords) {
        rc = GC_ERR_NOMEM;
        goto sortie_;
    }
    for (size_t i = 0; i < b.n; i++) memcpy(marq[i], b.f[i].arp, sizeof marq[i]);
    gv_plan plan;
    if ((rc = gv_plan_du_reseau((const double (*)[3])marq, b.n, &plan)) == GC_NONE) {
        ge_ds_cat(err, "réseau vide");
        rc = GC_ERR_DOMAIN;
    }
    if (rc != GC_OK) goto sortie_;
    for (size_t i = 0; i < b.n; i++) gv_plan_projeter(&plan, marq[i], &coords[2 * i], &coords[2 * i + 1]);
    ge_ds_cat(&etats, "gps_s,tuile,identifiant,etat,regle,base,proche,distance_centre_m\n");
    for (size_t q = 0; q < b.n_inst && rc == GC_OK; q++) {
        int64_t k = b.instants[q];
        if ((rc = banc_lot(&b, k)) != GC_OK) break;
        ge_epoch t = ge_epoch_new(k, 0.0);
        ge_net_epoch ep = {0};
        if ((rc = ge_net_core_process(&b.core, t, b.bases, b.n, &b.jeu.nav, &ep)) != GC_OK) break;
        const point_t *pt = point_de(traj, nt, k);
        if (!pt) {
            ge_net_epoch_free(&ep);
            continue;
        }
        double d3[3];
        bool loin = np == 0;
        if (!loin) {
            ge_sub(pt->p, poses[np - 1].q, d3);
            loin = ge_norm(d3) > suivi_m;
        }
        if (loin) {
            if (np == cap_p) {
                size_t nc = cap_p ? 2 * cap_p : 8;
                pose *g = realloc(poses, nc * sizeof *g);
                if (!g) {
                    ge_net_epoch_free(&ep);
                    rc = GC_ERR_NOMEM;
                    break;
                }
                poses = g;
                cap_p = nc;
            }
            pose *x = &poses[np];
            *x = (pose){0};
            snprintf(x->nom, sizeof x->nom, "V%zu", np + 1);
            memcpy(x->q, pt->p, sizeof x->q);
            ge_msm7_encoder_init(&x->enc);
            np++;
        }
        pose *x = &poses[np - 1];
        double est, nord;
        gv_plan_projeter(&plan, x->q, &est, &nord);
        gv_demande dm = {.nav = &b.jeu.nav,
                         .coords = coords,
                         .n_coords = b.n,
                         .est_m = est,
                         .nord_m = nord,
                         .position = {x->q[0], x->q[1], x->q[2]},
                         .bases = b.bases,
                         .n_bases = b.n,
                         .station_id = 1,
                         .methode = GV_LINEAIRE};
        ge_sub(pt->p, x->q, d3);
        double dd = ge_norm(d3);
        size_t proche = 0;
        double best = 0;
        for (size_t i = 0; i < b.n; i++) {
            ge_sub(marq[i], pt->p, d3);
            double v = ge_norm(d3);
            if (i == 0 || gc_total_cmp(v, best) < 0) proche = i, best = v;
        }
        ge_sv np_ = gv_rep_court(&b.f[proche]);
        gv_decision dc;
        int r2 = gv_servir(&b.core, &ep, &dm, &x->enc, &dc);
        if (r2 == GC_OK && dc.sert) {
            rc = epoques_push(&x->e, &dc.synthese.epoch);
            gv_ds_i(&etats, k);
            ge_ds_ch(&etats, ',');
            ge_ds_cat(&etats, x->nom);
            ge_ds_cat(&etats, ",1,tuile,,,");
            ge_ds_sv(&etats, np_);
            ge_ds_ch(&etats, ',');
            gv_ds_f(&etats, dd, 0);
            ge_ds_ch(&etats, '\n');
        } else if (r2 == GC_OK) {
            gv_ds_i(&etats, k);
            ge_ds_ch(&etats, ',');
            ge_ds_cat(&etats, x->nom);
            ge_ds_cat(&etats, ",1,repli,");
            ge_ds_cat(&etats, motif_dbg(dc.motif));
            ge_ds_ch(&etats, ',');
            ge_ds_sv(&etats, np_);
            ge_ds_ch(&etats, ',');
            ge_ds_sv(&etats, np_);
            ge_ds_ch(&etats, ',');
            gv_ds_f(&etats, dd, 0);
            ge_ds_ch(&etats, '\n');
        } else if (r2 != GC_NONE) {
            rc = r2;
        }
        if (r2 == GC_OK) gv_decision_free(&dc);
        ge_net_epoch_free(&ep);
    }
    if (rc != GC_OK) goto sortie_;
    ge_ds_cat(&liste, "tuile,identifiant,x,y,z,servies\n");
    for (size_t i = 0; i < np && rc == GC_OK; i++) {
        ge_ds f = {0};
        ge_ds_cat(&f, poses[i].nom);
        ge_ds_cat(&f, ".obs");
        ge_ds c = {0};
        gv_chemin_joindre(&c, ge_sv_cstr(sortie), ge_sv_of(f.s, f.len));
        rc = c.oom || f.oom ? GC_ERR_NOMEM : ecrire_rinex(c.s, poses[i].nom, poses[i].q, poses[i].e.v, poses[i].e.n, err);
        ge_ds_free(&c);
        ge_ds_free(&f);
        ge_ds_cat(&liste, poses[i].nom);
        ge_ds_cat(&liste, ",1");
        for (int k = 0; k < 3; k++) {
            ge_ds_ch(&liste, ',');
            gv_ds_f(&liste, poses[i].q[k], 4);
        }
        ge_ds_ch(&liste, ',');
        gv_ds_u(&liste, poses[i].e.n);
        ge_ds_ch(&liste, '\n');
    }
    if (rc != GC_OK) goto sortie_;
    ligne_bases(&lb, &b);
    if ((rc = ecrire_dans(sortie, "tuiles.csv", &liste, err)) != GC_OK) goto sortie_;
    if ((rc = ecrire_dans(sortie, "etats.csv", &etats, err)) != GC_OK) goto sortie_;
    if ((rc = ecrire_dans(sortie, "bases.csv", &lb, err)) != GC_OK) goto sortie_;
    ge_ds_cat(&d, "tuiles parcours (vrs) : ");
    gv_ds_u(&d, np);
    ge_ds_cat(&d, " positions de la station virtuelle, replacée au-delà de ");
    gv_ds_f(&d, suivi_m / 1e3, 1);
    ge_ds_cat(&d, " km\n");
    if (d.oom || etats.oom || liste.oom || lb.oom) rc = GC_ERR_NOMEM;
    else gv_sortie(&d);
sortie_:
    for (size_t i = 0; i < np; i++) {
        ge_msm7_encoder_free(&poses[i].enc);
        epoques_free(&poses[i].e);
    }
    free(poses);
    free(traj);
    free(marq);
    free(coords);
    free(sortie);
    ge_ds_free(&etats);
    ge_ds_free(&liste);
    ge_ds_free(&lb);
    ge_ds_free(&d);
    gv_rep_liste_free(&sauf);
    banc_free(&b);
    return rc;
}

/* ---- parcours (mode tuiles) ------------------------------------------------------------------- */
typedef struct {
    gv_tuile t;
    epoques e;
} par_tuile_t;

typedef struct {
    double q[3];
    epoques e;
} perso_t;

static int cmp_tuile(const void *a, const void *b) { return gv_tuile_cmp(*(const gv_tuile *)a, *(const gv_tuile *)b); }

static int parcours(const gv_rep_options *o, ge_ds *err)
{
    if (gv_rep_texte(o, "vrs-suivi-km")) return parcours_vrs(o, err);
    banc b = {0};
    point_t *traj = nullptr;
    size_t nt = 0;
    gv_service_tuiles *svc = nullptr;
    gv_tuile *trav = nullptr;
    size_t ntr = 0;
    par_tuile_t *pt_ = nullptr;
    size_t npt = 0;
    perso_t *persos = nullptr;
    size_t nps = 0;
    ge_ds etats = {0}, liste = {0}, lb = {0}, d = {0};
    gv_rep_liste sauf = {0};
    char *sortie = nullptr;
    ge_sv nom;
    int rc = gv_rep_requis(o, "rover", &nom, err);
    if (rc == GC_OK) rc = trajectoire(o, nom, &traj, &nt, err);
    if (rc == GC_OK) rc = gv_rep_jeu_ouvrir(o, &b.jeu, err);
    if (rc == GC_OK) {
        sauf.v = malloc(sizeof *sauf.v);
        if (!sauf.v) rc = GC_ERR_NOMEM;
        else sauf.v[0] = nom, sauf.n = 1;
    }
    if (rc == GC_OK) rc = banc_ouvrir(&b, &sauf, err);
    ge_geodetic orig;
    double rayon;
    if (rc == GC_OK) rc = banc_origine(&b, o, &orig, err);
    if (rc == GC_OK) rc = rayon_m(o, &rayon, err);
    gv_pavage pav;
    if (rc == GC_OK && gv_pavage_nouveau(orig, rayon, &pav) != GC_OK) {
        ge_ds_cat(err, "pavage illisible");
        rc = GC_ERR_DOMAIN;
    }
    gv_reglages_tuiles regl;
    if (rc == GC_OK) rc = lire_reglages(o, &regl, err);
    double pas_v = 1.0;
    if (rc == GC_OK) rc = gv_rep_nombre(o, "pas-gga", 1.0, &pas_v, err);
    int64_t pas = gc_f64_as_i64(fmax(pas_v, 1.0));
    ge_sv sv;
    if (rc == GC_OK) rc = gv_rep_requis(o, "sortie", &sv, err);
    if (rc == GC_OK) rc = creer_dossier(sv, &sortie, err);
    if (rc != GC_OK) goto sortie_;
    gv_affectation aff = {0};
    trav = malloc((nt + 1) * sizeof *trav);
    if (!trav) {
        rc = GC_ERR_NOMEM;
        goto sortie_;
    }
    for (size_t i = 0; i < nt; i++) {
        if (traj[i].k % pas != 0) continue;
        double e, n;
        gv_pavage_plan(&pav, traj[i].p, &e, &n);
        gv_tuile a, z;
        (void)gv_affectation_suivre(&aff, &pav, e, n, regl.marge_m, &a, &z);
        if (aff.has_tuile) trav[ntr++] = aff.tuile;
    }
    qsort(trav, ntr, sizeof *trav, cmp_tuile);
    {
        size_t m = 0;
        for (size_t i = 0; i < ntr; i++)
            if (!m || gv_tuile_cmp(trav[m - 1], trav[i]) != 0) trav[m++] = trav[i];
        ntr = m;
    }
    rc = gv_service_tuiles_nouveau(&pav, &regl, &b.core, &svc);
    if (rc == GC_NONE) {
        ge_ds_cat(err, "réseau vide");
        rc = GC_ERR_DOMAIN;
    }
    for (size_t i = 0; rc == GC_OK && i < ntr; i++) rc = gv_service_tuiles_epingler(svc, trav[i]);
    if (rc != GC_OK) goto sortie_;
    bool has_proche = false, has_pos = false;
    size_t proche = 0;
    double derniere_pos[3] = {0};
    ge_ds_cat(&etats, "gps_s,tuile,identifiant,etat,regle,base,proche,distance_centre_m\n");
    for (size_t q = 0; q < b.n_inst && rc == GC_OK; q++) {
        int64_t k = b.instants[q];
        if ((rc = banc_lot(&b, k)) != GC_OK) break;
        ge_epoch t = ge_epoch_new(k, 0.0);
        ge_net_epoch ep = {0};
        if ((rc = ge_net_core_process(&b.core, t, b.bases, b.n, &b.jeu.nav, &ep)) != GC_OK) break;
        const point_t *pt = point_de(traj, nt, k);
        if (pt) {
            has_pos = true;
            memcpy(derniere_pos, pt->p, sizeof derniere_pos);
            bool ch;
            gv_tuile a, z;
            if (k % pas == 0 && (rc = gv_service_tuiles_position(svc, 1, pt->p, &ch, &a, &z)) != GC_OK) {
                ge_net_epoch_free(&ep);
                break;
            }
            double d3[3], dm = 0, dc = 0;
            size_t m = 0;
            for (size_t i = 0; i < b.n; i++) {
                ge_sub(b.f[i].arp, pt->p, d3);
                double v = ge_norm(d3);
                if (i == 0 || gc_total_cmp(v, dm) < 0) m = i, dm = v;
            }
            if (has_proche) {
                ge_sub(b.f[proche].arp, pt->p, d3);
                dc = ge_norm(d3);
            }
            if (!(has_proche && dc <= dm + regl.marge_m)) proche = m;
            has_proche = b.n > 0;
        }
        gv_reseau_tuiles r;
        reseau_de(&b, &ep, t, &r);
        gv_gardes g = {0};
        gv_envoi *env = nullptr;
        size_t ne = 0;
        rc = gv_service_tuiles_epoque(svc, &r, &g, &env, &ne);
        for (size_t f = 0; rc == GC_OK && f < gv_service_tuiles_n_flux(svc); f++) {
            const gv_flux *fl = gv_service_tuiles_flux_rang(svc, f);
            const ge_epoch_obs *dern = gv_flux_derniere(fl);
            if (!dern) continue;
            gv_tuile tu = gv_flux_tuile(fl);
            size_t i = 0;
            while (i < npt && gv_tuile_cmp(pt_[i].t, tu) != 0) i++;
            if (i == npt) {
                par_tuile_t *gg = realloc(pt_, (npt + 1) * sizeof *gg);
                if (!gg) {
                    rc = GC_ERR_NOMEM;
                    break;
                }
                pt_ = gg;
                pt_[npt++] = (par_tuile_t){tu, {0}};
            }
            rc = epoques_push(&pt_[i].e, dern);
        }
        if (rc != GC_OK || !has_pos) {
            gv_envois_free(env, ne);
            ge_net_epoch_free(&ep);
            continue;
        }
        ge_sv nom_proche = has_proche ? gv_rep_court(&b.f[proche]) : ge_sv_cstr("-");
        const gv_envoi *e1 = envoi_de(env, ne, 1);
        gv_abonne_vue av;
        if (e1 && e1->kind == GV_ENVOI_PERSONNELLE) {
            if (gv_service_tuiles_abonne(svc, 1, &av) && av.has_personnelle) {
                size_t rang = nps;
                double d3[3];
                for (size_t i = 0; i < nps && rang == nps; i++) {
                    ge_sub(persos[i].q, av.position_personnelle, d3);
                    if (ge_norm(d3) < 1e-3) rang = i;
                }
                if (rang == nps) {
                    perso_t *gg = realloc(persos, (nps + 1) * sizeof *gg);
                    if (!gg) {
                        rc = GC_ERR_NOMEM;
                    } else {
                        persos = gg;
                        persos[nps] = (perso_t){{0}, {0}};
                        memcpy(persos[nps].q, av.position_personnelle, sizeof persos[nps].q);
                        nps++;
                    }
                }
                if (rc == GC_OK && av.derniere_personnelle) rc = epoques_push(&persos[rang].e, av.derniere_personnelle);
                ge_sub(av.position_personnelle, derniere_pos, d3);
                gv_ds_i(&etats, k);
                ge_ds_cat(&etats, ",P");
                gv_ds_u(&etats, rang + 1);
                ge_ds_cat(&etats, ",0,tuile,,,");
                ge_ds_sv(&etats, nom_proche);
                ge_ds_ch(&etats, ',');
                gv_ds_f(&etats, ge_norm(d3), 0);
                ge_ds_ch(&etats, '\n');
            }
        } else if (e1 && e1->kind == GV_ENVOI_TUILE) {
            gv_ds_i(&etats, k);
            ge_ds_ch(&etats, ',');
            tuile_nom(&etats, e1->tuile);
            ge_ds_ch(&etats, ',');
            gv_ds_u(&etats, e1->station_id);
            ge_ds_cat(&etats, ",tuile,,,");
            ge_ds_sv(&etats, nom_proche);
            ge_ds_ch(&etats, ',');
            gv_ds_f(&etats, gv_pavage_distance_centre_m(&pav, e1->tuile, derniere_pos), 0);
            ge_ds_ch(&etats, '\n');
        } else if (e1 && e1->kind == GV_ENVOI_REPLI) {
            bool has_t = gv_service_tuiles_abonne(svc, 1, &av) && av.affectation.has_tuile;
            gv_ds_i(&etats, k);
            ge_ds_ch(&etats, ',');
            if (has_t) tuile_nom(&etats, av.affectation.tuile);
            ge_ds_ch(&etats, ',');
            gv_ds_u(&etats, has_t ? gv_tuile_identifiant(av.affectation.tuile) : 0);
            ge_ds_cat(&etats, ",repli,");
            ge_ds_cat(&etats, gv_refus_regle(e1->refus));
            ge_ds_ch(&etats, ',');
            if (e1->has_base && e1->base < b.n) ge_ds_sv(&etats, gv_rep_court(&b.f[e1->base]));
            else ge_ds_ch(&etats, '-');
            ge_ds_ch(&etats, ',');
            ge_ds_sv(&etats, nom_proche);
            ge_ds_ch(&etats, ',');
            gv_ds_f(&etats, has_t ? gv_pavage_distance_centre_m(&pav, av.affectation.tuile, derniere_pos) : NAN, 0);
            ge_ds_ch(&etats, '\n');
        }
        gv_envois_free(env, ne);
        ge_net_epoch_free(&ep);
    }
    if (rc != GC_OK) goto sortie_;
    ge_ds_cat(&liste, "tuile,identifiant,x,y,z,servies\n");
    for (size_t i = 0; i < nps && rc == GC_OK; i++) {
        char nm[32];
        snprintf(nm, sizeof nm, "P%zu", i + 1);
        ge_ds f = {0}, c = {0};
        ge_ds_cat(&f, nm);
        ge_ds_cat(&f, ".obs");
        gv_chemin_joindre(&c, ge_sv_cstr(sortie), ge_sv_of(f.s, f.len));
        rc = c.oom || f.oom ? GC_ERR_NOMEM : ecrire_rinex(c.s, nm, persos[i].q, persos[i].e.v, persos[i].e.n, err);
        ge_ds_free(&c);
        ge_ds_free(&f);
        ge_ds_cat(&liste, nm);
        ge_ds_cat(&liste, ",0");
        for (int k = 0; k < 3; k++) {
            ge_ds_ch(&liste, ',');
            gv_ds_f(&liste, persos[i].q[k], 4);
        }
        ge_ds_ch(&liste, ',');
        gv_ds_u(&liste, persos[i].e.n);
        ge_ds_ch(&liste, '\n');
    }
    for (size_t fi = 0; rc == GC_OK && fi < gv_service_tuiles_n_flux(svc); fi++) {
        const gv_flux *fl = gv_service_tuiles_flux_rang(svc, fi);
        gv_tuile tu = gv_flux_tuile(fl);
        double centre[3];
        gv_flux_centre(fl, centre);
        const epoques *ee = nullptr;
        for (size_t i = 0; i < npt && !ee; i++)
            if (gv_tuile_cmp(pt_[i].t, tu) == 0) ee = &pt_[i].e;
        epoques vide = {0};
        if (!ee) ee = &vide;
        ge_ds nm = {0}, f = {0}, c = {0};
        tuile_nom(&nm, tu);
        ge_ds_catn(&f, nm.s ? nm.s : "", nm.len);
        ge_ds_cat(&f, ".obs");
        gv_chemin_joindre(&c, ge_sv_cstr(sortie), ge_sv_of(f.s, f.len));
        rc = c.oom || f.oom || nm.oom ? GC_ERR_NOMEM : ecrire_rinex(c.s, nm.s, centre, ee->v, ee->n, err);
        ge_ds_catn(&liste, nm.s ? nm.s : "", nm.len);
        ge_ds_ch(&liste, ',');
        gv_ds_u(&liste, gv_flux_station_id(fl));
        for (int k = 0; k < 3; k++) {
            ge_ds_ch(&liste, ',');
            gv_ds_f(&liste, centre[k], 4);
        }
        ge_ds_ch(&liste, ',');
        gv_ds_u(&liste, ee->n);
        ge_ds_ch(&liste, '\n');
        ge_ds_free(&nm);
        ge_ds_free(&f);
        ge_ds_free(&c);
    }
    if (rc != GC_OK) goto sortie_;
    ligne_bases(&lb, &b);
    if ((rc = ecrire_dans(sortie, "tuiles.csv", &liste, err)) != GC_OK) goto sortie_;
    if ((rc = ecrire_dans(sortie, "etats.csv", &etats, err)) != GC_OK) goto sortie_;
    if ((rc = ecrire_dans(sortie, "bases.csv", &lb, err)) != GC_OK) goto sortie_;
    gv_abonne_vue av;
    uint32_t changements = gv_service_tuiles_abonne(svc, 1, &av) ? av.affectation.changements : 0;
    ge_ds_cat(&d, "tuiles parcours : ");
    gv_ds_u(&d, ntr);
    ge_ds_cat(&d, " tuiles traversées, ");
    gv_ds_u(&d, changements);
    ge_ds_cat(&d, " changements, rayon ");
    gv_ds_f(&d, pav.rayon_m / 1e3, 1);
    ge_ds_cat(&d, " km, marge ");
    gv_ds_f(&d, regl.marge_m / 1e3, 1);
    ge_ds_cat(&d, " km\n");
    if (d.oom || etats.oom || liste.oom || lb.oom) rc = GC_ERR_NOMEM;
    else gv_sortie(&d);
sortie_:
    for (size_t i = 0; i < npt; i++) epoques_free(&pt_[i].e);
    free(pt_);
    for (size_t i = 0; i < nps; i++) epoques_free(&persos[i].e);
    free(persos);
    gv_service_tuiles_free(svc);
    free(trav);
    free(traj);
    free(sortie);
    ge_ds_free(&etats);
    ge_ds_free(&liste);
    ge_ds_free(&lb);
    ge_ds_free(&d);
    gv_rep_liste_free(&sauf);
    banc_free(&b);
    return rc;
}

/* ---- charge -------------------------------------------------------------------------------- */
/* `memoire_max_mo` (VmHWM de /proc/self/status). */
static bool memoire_max_mo(double *mo)
{
    FILE *f = fopen("/proc/self/status", "re");
    if (!f) return false;
    char l[256];
    bool ok = false;
    while (fgets(l, sizeof l, f)) {
        if (strncmp(l, "VmHWM:", 6) != 0) continue;
        char *p = l + 6;
        while (*p == ' ' || *p == '\t') p++;
        char *q = p;
        while (*q && *q != ' ' && *q != '\t' && *q != '\n') q++;
        double ko;
        if (ge_parse_f64(ge_sv_of(p, (size_t)(q - p)), &ko)) {
            *mo = ko / 1024.0;
            ok = true;
        }
        break;
    }
    fclose(f);
    return ok;
}

/* `plan_vers_ecef`. */
static void plan_vers_ecef(const gv_plan *plan, const ge_geodetic *centre, double est, double nord, double out[3])
{
    double c[3], ce, cn;
    ge_geodetic_to_ecef(*centre, c);
    gv_plan_projeter(plan, c, &ce, &cn);
    double d[3] = {est - ce, nord - cn, 0.0}, w[3];
    ge_geodetic_from_enu(centre, d, w);
    ge_add(c, w, out);
}

typedef struct {
    double p[3];
    double e, n;
} rover_t;

static int charge(const gv_rep_options *o, ge_ds *err)
{
    banc b = {0};
    gv_rep_liste sauf = {0};
    gv_ecrivain *w = nullptr;
    gv_suivi *suivi = nullptr;
    gv_sessions sessions = {0};
    gv_service_tuiles *svc = nullptr;
    rover_t *rovers = nullptr;
    size_t nr = 0;
    ge_msm7_encoder *enc = nullptr;
    double *coords = nullptr, (*marq)[3] = nullptr;
    gv_envoi *derniers = nullptr;
    size_t n_derniers = 0;
    bool has_derniers = false;
    ge_ds d = {0};
    int rc = gv_rep_jeu_ouvrir(o, &b.jeu, err);
    if (rc == GC_OK) rc = gv_rep_liste_lire(o, "sans", &sauf);
    if (rc == GC_OK) rc = banc_ouvrir(&b, &sauf, err);
    double x;
    size_t n_rovers = 0, chauffe = 0, k_mesure = 0;
    if (rc == GC_OK) rc = gv_rep_nombre(o, "rovers", 10.0, &x, err);
    if (rc == GC_OK) n_rovers = (size_t)gc_f64_as_u64(fmax(x, 1.0));
    const ge_sv *mv = gv_rep_texte(o, "mode");
    ge_sv mode = mv ? *mv : ge_sv_cstr("tuiles");
    bool tuiles = ge_sv_eq(mode, "tuiles");
    if (rc == GC_OK && !tuiles && !ge_sv_eq(mode, "vrs")) {
        ge_ds_cat(err, "--mode : tuiles ou vrs, lu « ");
        ge_ds_sv(err, mode);
        ge_ds_cat(err, " »");
        rc = GC_ERR_DOMAIN;
    }
    if (rc == GC_OK) rc = gv_rep_nombre(o, "chauffe-s", 900.0, &x, err);
    if (rc == GC_OK) chauffe = (size_t)gc_f64_as_u64(fmax(x, 0.0));
    if (rc == GC_OK) rc = gv_rep_nombre(o, "epoques", 300.0, &x, err);
    if (rc == GC_OK) k_mesure = (size_t)gc_f64_as_u64(fmax(x, 1.0));
    if (rc == GC_OK) {
        const ge_sv *ch = gv_rep_texte(o, "etat-service"), *ca = gv_rep_texte(o, "etat-cadence-s");
        char *c1 = ch ? gv_rep_cstr(*ch) : nullptr, *c2 = ca ? gv_rep_cstr(*ca) : nullptr;
        ge_string e2 = {0};
        if ((ch && !c1) || (ca && !c2)) rc = GC_ERR_NOMEM;
        else rc = gv_ecrivain_lire(c1, c2, &w, &e2);
        if (rc == GC_ERR_DOMAIN) ge_ds_sv(err, sv_s(&e2));
        if (rc == GC_NONE) rc = GC_OK, w = nullptr;
        ge_string_free(&e2);
        free(c1);
        free(c2);
    }
    if (rc == GC_OK && w && !tuiles) {
        ge_ds_cat(err, "--etat-service : avec --mode tuiles seulement");
        rc = GC_ERR_DOMAIN;
    }
    if (rc == GC_OK) rc = gv_suivi_nouveau(&suivi);
    gv_reglages_tuiles regl;
    if (rc == GC_OK) rc = lire_reglages(o, &regl, err);
    ge_geodetic orig;
    double rayon;
    if (rc == GC_OK) rc = banc_origine(&b, o, &orig, err);
    if (rc == GC_OK) rc = rayon_m(o, &rayon, err);
    gv_pavage pav;
    if (rc == GC_OK && gv_pavage_nouveau(orig, rayon, &pav) != GC_OK) {
        ge_ds_cat(err, "pavage illisible");
        rc = GC_ERR_DOMAIN;
    }
    if (rc != GC_OK) goto sortie_;
    marq = malloc(b.n * sizeof *marq);
    coords = malloc(2 * b.n * sizeof *coords);
    if (!marq || !coords) {
        rc = GC_ERR_NOMEM;
        goto sortie_;
    }
    for (size_t i = 0; i < b.n; i++) memcpy(marq[i], b.f[i].arp, sizeof marq[i]);
    gv_plan plan;
    if ((rc = gv_plan_du_reseau((const double (*)[3])marq, b.n, &plan)) == GC_NONE) {
        ge_ds_cat(err, "réseau vide");
        rc = GC_ERR_DOMAIN;
    }
    if (rc != GC_OK) goto sortie_;
    for (size_t i = 0; i < b.n; i++) gv_plan_projeter(&plan, marq[i], &coords[2 * i], &coords[2 * i + 1]);
    rc = gv_service_tuiles_nouveau(&pav, &regl, &b.core, &svc);
    if (rc == GC_NONE) {
        ge_ds_cat(err, "réseau vide");
        rc = GC_ERR_DOMAIN;
    }
    if (rc != GC_OK) goto sortie_;
    double emin = 1.7976931348623157e308, emax = -1.7976931348623157e308, nmin = emin, nmax = emax;
    for (size_t i = 0; i < b.n; i++) {
        emin = fmin(emin, coords[2 * i]);
        emax = fmax(emax, coords[2 * i]);
        nmin = fmin(nmin, coords[2 * i + 1]);
        nmax = fmax(nmax, coords[2 * i + 1]);
    }
    double graine;
    if ((rc = gv_rep_nombre(o, "graine", 1.0, &graine, err)) != GC_OK) goto sortie_;
    uint64_t tirage = gc_f64_as_u64(graine) ^ UINT64_C(0x00005DEECE66D);
    double nf = (double)b.n, c[3] = {0.0, 0.0, 0.0}, hs = -0.0;
    for (size_t i = 0; i < b.n; i++) {
        double q[3] = {marq[i][0] / nf, marq[i][1] / nf, marq[i][2] / nf}, s[3];
        ge_add(c, q, s);
        memcpy(c, s, sizeof c);
        hs += ge_geodetic_from_ecef(marq[i]).h;
    }
    ge_geodetic centre = ge_geodetic_from_ecef(c);
    double h_moy = hs / nf;
    rovers = malloc((n_rovers + 1) * sizeof *rovers);
    if (!rovers) {
        rc = GC_ERR_NOMEM;
        goto sortie_;
    }
    size_t essais = 0;
    while (nr < n_rovers && essais < 1000000 && rc == GC_OK) {
        essais++;
        tirage = tirage * UINT64_C(6364136223846793005) + UINT64_C(1442695040888963407);
        double ue = (double)(tirage >> 11) / (double)(UINT64_C(1) << 53);
        tirage = tirage * UINT64_C(6364136223846793005) + UINT64_C(1442695040888963407);
        double un = (double)(tirage >> 11) / (double)(UINT64_C(1) << 53);
        double e = emin + (emax - emin) * ue, n = nmin + (nmax - nmin) * un, pe[3];
        plan_vers_ecef(&plan, &centre, e, n, pe);
        ge_geodetic g = ge_geodetic_from_ecef(pe);
        g.h = h_moy;
        double p[3];
        ge_geodetic_to_ecef(g, p);
        uint64_t id = nr + 1;
        bool ch;
        gv_tuile ta, tn;
        if ((rc = gv_service_tuiles_position(svc, id, p, &ch, &ta, &tn)) != GC_OK) break;
        gv_abonne_vue av;
        if (gv_service_tuiles_abonne(svc, id, &av) && av.has_triangle) {
            rover_t *r = &rovers[nr++];
            memcpy(r->p, p, sizeof r->p);
            gv_plan_projeter(&plan, p, &r->e, &r->n);
        } else {
            gv_service_tuiles_retirer(svc, id);
        }
    }
    if (rc != GC_OK) goto sortie_;
    if (!tuiles)
        for (size_t i = 0; i < nr; i++) gv_service_tuiles_retirer(svc, i + 1);
    size_t tuiles_occupees = gv_service_tuiles_n_flux(svc);
    enc = calloc(nr + 1, sizeof *enc);
    if (!enc) {
        rc = GC_ERR_NOMEM;
        goto sortie_;
    }
    for (size_t i = 0; i < nr; i++) ge_msm7_encoder_init(&enc[i]);
    double t_coeur = 0, t_fab = 0;
    uint64_t octets = 0, syntheses = 0, personnelles = 0, servis = 0;
    size_t mesurees = 0;
    for (size_t i = 0; i < b.n_inst && rc == GC_OK; i++) {
        if (mesurees >= k_mesure) break;
        int64_t k = b.instants[i];
        if ((rc = banc_lot(&b, k)) != GC_OK) break;
        ge_epoch t = ge_epoch_new(k, 0.0);
        double d0 = monotone();
        ge_net_epoch ep = {0};
        if ((rc = ge_net_core_process(&b.core, t, b.bases, b.n, &b.jeu.nav, &ep)) != GC_OK) break;
        double d_coeur = monotone() - d0;
        if (i < chauffe) {
            ge_net_epoch_free(&ep);
            continue;
        }
        t_coeur += d_coeur;
        double d1 = monotone();
        gv_reseau_tuiles r;
        reseau_de(&b, &ep, t, &r);
        if (!tuiles) {
            for (size_t j = 0; j < nr && rc == GC_OK; j++) {
                gv_demande dm = {.nav = &b.jeu.nav,
                                 .coords = coords,
                                 .n_coords = b.n,
                                 .est_m = rovers[j].e,
                                 .nord_m = rovers[j].n,
                                 .position = {rovers[j].p[0], rovers[j].p[1], rovers[j].p[2]},
                                 .bases = b.bases,
                                 .n_bases = b.n,
                                 .station_id = 1,
                                 .methode = regl.methode};
                gv_decision dc;
                int r2 = gv_servir(&b.core, &ep, &dm, &enc[j], &dc);
                if (r2 == GC_OK) {
                    if (dc.sert) {
                        syntheses++;
                        servis++;
                        octets += dc.synthese.rtcm_len;
                    }
                    gv_decision_free(&dc);
                } else if (r2 != GC_NONE) {
                    rc = r2;
                }
            }
        } else {
            uint64_t avant = gv_service_tuiles_syntheses(svc), avant_p = gv_service_tuiles_personnelles(svc);
            gv_gardes g = {0};
            gv_envoi *env = nullptr;
            size_t ne = 0;
            if ((rc = gv_service_tuiles_epoque(svc, &r, &g, &env, &ne)) == GC_OK) {
                for (size_t q = 0; q < ne; q++)
                    if (env[q].kind == GV_ENVOI_TUILE || env[q].kind == GV_ENVOI_PERSONNELLE) {
                        servis++;
                        octets += env[q].octets.n;
                    }
                syntheses += gv_service_tuiles_syntheses(svc) - avant;
                personnelles += gv_service_tuiles_personnelles(svc) - avant_p;
                gv_envois_free(derniers, n_derniers);
                derniers = env;
                n_derniers = ne;
                has_derniers = true;
            }
        }
        t_fab += monotone() - d1;
        mesurees++;
        if (rc == GC_OK && w && has_derniers) {
            if (!gv_ecrivain_du(w, "") && mesurees < k_mesure) {
                bool *muettes = calloc(b.n + 1, sizeof *muettes);
                if (!muettes) {
                    rc = GC_ERR_NOMEM;
                } else {
                    for (size_t q = 0; q < b.n; q++) muettes[q] = b.bases[q] == nullptr;
                    gv_entree_reseau en = {&b.core, &ep, nullptr, muettes, b.n, gv_unix_de(t)};
                    rc = gv_suivi_observer(suivi, &en);
                    free(muettes);
                }
            } else {
                gv_etat_reseau et;
                rc = gv_etat_de_tuiles(suivi, &sessions, svc, &r, derniers, n_derniers, nullptr, &et);
                if (rc == GC_OK) {
                    if (i >= 1) {
                        int64_t dk = gc_wrap_sub(k, b.instants[i - 1]);
                        et.has_cadence_s = true;
                        et.cadence_s = (uint64_t)(dk > 1 ? dk : 1);
                    } else {
                        et.has_cadence_s = false;
                    }
                    (void)gv_ecrivain_ecrire(w, &et, "");
                }
            }
        }
        ge_net_epoch_free(&ep);
    }
    if (rc != GC_OK) goto sortie_;
    double m = (double)(mesurees > 1 ? mesurees : 1);
    ge_ds_cat(&d, "charge : mode ");
    ge_ds_sv(&d, mode);
    ge_ds_cat(&d, ", ");
    gv_ds_u(&d, nr);
    ge_ds_cat(&d, " rovers, rayon ");
    gv_ds_f(&d, pav.rayon_m / 1e3, 1);
    ge_ds_cat(&d, " km, ");
    gv_ds_u(&d, tuiles ? tuiles_occupees : 0);
    ge_ds_cat(&d, " tuiles occupées, ");
    gv_ds_u(&d, b.n);
    ge_ds_cat(&d, " bases, ");
    gv_ds_u(&d, mesurees);
    ge_ds_cat(&d, " époques mesurées\ncharge : cœur ");
    gv_ds_f(&d, t_coeur * 1e3 / m, 3);
    ge_ds_cat(&d, " ms par époque ; fabrication ");
    gv_ds_f(&d, t_fab * 1e3 / m, 3);
    ge_ds_cat(&d, " ms par époque ; ");
    gv_ds_f(&d, (double)syntheses / m, 1);
    ge_ds_cat(&d, " synthèses par époque ; ");
    gv_ds_f(&d, (double)servis / m, 1);
    ge_ds_cat(&d, " rovers servis par époque ; ");
    gv_ds_f(&d, (double)octets / m, 0);
    ge_ds_cat(&d, " octets remis par époque\ncharge : ");
    gv_ds_f(&d, (double)personnelles / m, 1);
    ge_ds_cat(&d, " personnelles par époque\n");
    double mo;
    if (memoire_max_mo(&mo)) {
        ge_ds_cat(&d, "charge : mémoire maximale ");
        gv_ds_f(&d, mo, 1);
        ge_ds_cat(&d, " Mo\n");
    }
    if (d.oom) rc = GC_ERR_NOMEM;
    else gv_sortie(&d);
sortie_:
    gv_envois_free(derniers, n_derniers);
    if (enc)
        for (size_t i = 0; i < nr; i++) ge_msm7_encoder_free(&enc[i]);
    free(enc);
    free(rovers);
    free(marq);
    free(coords);
    gv_service_tuiles_free(svc);
    gv_sessions_free(&sessions);
    gv_suivi_free(suivi);
    gv_ecrivain_free(w);
    gv_rep_liste_free(&sauf);
    ge_ds_free(&d);
    banc_free(&b);
    return rc;
}

/* ---- Commande ----------------------------------------------------------------------------- */
int gv_tuiles_banc_lancer(size_t argc, char *const *argv)
{
    ge_ds err = {0};
    int rc = GC_ERR_DOMAIN;
    int (*f)(const gv_rep_options *, ge_ds *) = nullptr;
    if (argc > 0 && strcmp(argv[0], "fabrique") == 0) f = fabrique;
    else if (argc > 0 && strcmp(argv[0], "parcours") == 0) f = parcours;
    else if (argc > 0 && strcmp(argv[0], "charge") == 0) f = charge;
    if (f) {
        gv_rep_options o;
        rc = gv_rep_options_lire(&o, argc - 1, argv + 1, &err);
        if (rc == GC_OK) rc = f(&o, &err);
        gv_rep_options_free(&o);
    } else {
        ge_ds_cat(&err, "usage : gnss-vrs tuiles fabrique|parcours|charge --cle valeur…");
    }
    if (rc == GC_OK) {
        ge_ds_free(&err);
        return 0;
    }
    ge_ds m = {0};
    ge_ds_cat(&m, "gnss-vrs tuiles : ");
    if (rc == GC_ERR_DOMAIN && !err.oom) ge_ds_catn(&m, err.s ? err.s : "", err.len);
    else ge_ds_cat(&m, "mémoire insuffisante");
    ge_ds_ch(&m, '\n');
    gv_sortie_erreur(&m);
    ge_ds_free(&m);
    ge_ds_free(&err);
    return 1;
}
