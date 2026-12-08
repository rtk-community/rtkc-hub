/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Banc « une station retirée » (`gnss-vrs preuve --reseau NOM --jour AAAA-JJJ --donnees D`) :
 * port de la commande de crates/gnss-vrs/src/preuve.rs (`lancer`, `une_cible`, `un_creneau`,
 * sondes des fixations, affichage, JSON). La lecture du catalogue est dans gv_preuve_lire.c.
 *
 * Pour chaque station cible : le cœur réseau tourne sur les autres, la station virtuelle est
 * fabriquée à sa position, et la ligne de base vers elle est comparée à la ligne vers la vraie
 * base la plus proche (fixations fausses au-delà de 5 cm en plan, 10 cm en hauteur). */
#define _POSIX_C_SOURCE 200809L
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_rs.h"
#include "gnss_codec/gc_sat.h"
#include "gnss_engine/ge_baseline.h"
#include "gnss_engine/ge_bases.h"
#include "gnss_vrs/gv_champ.h"
#include "gnss_vrs/gv_commandes.h"
#include "gnss_vrs/gv_geometrie.h"
#include "gnss_vrs/gv_synthese.h"
#include "gv_outils.h"
#include "gv_preuve.h"

/* ---- Comptes ------------------------------------------------------------------------------ */
typedef struct {
    double *v;
    size_t n, cap;
} vecf;

[[nodiscard]] static int vecf_push(vecf *v, double x)
{
    if (v->n == v->cap) {
        size_t nc;
        if (ckd_mul(&nc, v->cap ? v->cap : 8, (size_t)2)) return GC_ERR_NOMEM;
        double *g = realloc(v->v, nc * sizeof *g);
        if (!g) return GC_ERR_NOMEM;
        v->v = g;
        v->cap = nc;
    }
    v->v[v->n++] = x;
    return GC_OK;
}

/* `Mesures`. */
typedef struct {
    uint64_t fixes, fausses, justes;
    double somme_plan, somme_haut, pire_plan, pire_haut;
    bool has_premiere;
    double premiere_s;
} mesures;

/* `Compte` : chaînes en ge_ds (vide : longueur nulle). */
typedef struct {
    uint64_t epoques, servies, hors, ouvert, peu;
    ge_ds ancre;
    uint64_t ancre_change;
    bool antennes;
    ge_ds maille;
    double sigma_tropo_m;
    ge_ds raison, code_l2;
    uint64_t n_corrige[5];
    mesures proche, vrs;
    vecf premieres_proche, premieres_vrs;
    uint64_t alertes_bases, ecartees;
} compte;

static void compte_nouveau(compte *c)
{
    *c = (compte){0};
    c->antennes = true;
}

static void compte_free(compte *c)
{
    ge_ds_free(&c->ancre);
    ge_ds_free(&c->maille);
    ge_ds_free(&c->raison);
    ge_ds_free(&c->code_l2);
    free(c->premieres_proche.v);
    free(c->premieres_vrs.v);
    *c = (compte){0};
}

/* Remplace le contenu de *d par une copie de s. */
static void ds_copier(ge_ds *d, const ge_ds *s)
{
    d->len = 0;
    if (d->s) d->s[0] = 0;
    ge_ds_catn(d, s->s ? s->s : "", s->len);
}

static void mesures_ajouter(mesures *m, const mesures *a)
{
    m->fixes += a->fixes;
    m->fausses += a->fausses;
    m->justes += a->justes;
    m->somme_plan += a->somme_plan;
    m->somme_haut += a->somme_haut;
    if (a->pire_plan > m->pire_plan) m->pire_plan = a->pire_plan;
    if (fabs(a->pire_haut) > fabs(m->pire_haut)) m->pire_haut = a->pire_haut;
}

static void compte_ajouter(compte *c, const compte *a)
{
    c->alertes_bases += a->alertes_bases;
    c->ecartees += a->ecartees;
    c->epoques += a->epoques;
    c->servies += a->servies;
    c->hors += a->hors;
    c->ouvert += a->ouvert;
    c->peu += a->peu;
    c->ancre_change += a->ancre_change;
    if (c->ancre.len == 0) ds_copier(&c->ancre, &a->ancre);
    if (c->maille.len == 0) ds_copier(&c->maille, &a->maille);
    if (a->sigma_tropo_m > c->sigma_tropo_m) c->sigma_tropo_m = a->sigma_tropo_m;
    if (c->raison.len == 0) ds_copier(&c->raison, &a->raison);
    if (c->code_l2.len == 0) ds_copier(&c->code_l2, &a->code_l2);
    for (int i = 0; i < 5; i++) c->n_corrige[i] += a->n_corrige[i];
    mesures_ajouter(&c->proche, &a->proche);
    mesures_ajouter(&c->vrs, &a->vrs);
}

static bool compte_oom(const compte *c) { return c->ancre.oom || c->maille.oom || c->raison.oom || c->code_l2.oom; }

/* `Ligne`. */
typedef struct {
    const gv_station *cible, *proche;
    double km;
    ge_ds note;
    size_t creneaux;
    compte compte;
} ligne;

/* `Options`. */
typedef struct {
    ge_sv reseau, jour, donnees;
    double *creneaux_h;
    size_t n_creneaux;
    double heures;
    const char *json, *sonde;
} options;

static ge_sv sv_s(const ge_string *s) { return ge_sv_of(s->s ? s->s : "", s->len); }

/* `court` : les quatre premiers octets du nom. */
static ge_sv court(const gv_station *s)
{
    ge_sv n = sv_s(&s->nom);
    if (n.n > 4) n.n = 4;
    return n;
}

/* ---- Fixations ---------------------------------------------------------------------------- */
/* `noter`. */
static void noter(const ge_ppp_solution *sol, const double vrai[3], mesures *m, ge_epoch depart)
{
    if (!sol->fixed) return;
    m->fixes++;
    ge_geodetic g = ge_geodetic_from_ecef(vrai);
    double d[3], enu[3];
    ge_sub(sol->pos, vrai, d);
    ge_geodetic_to_enu(&g, d, enu);
    double plan = sqrt(enu[0] * enu[0] + enu[1] * enu[1]);
    double haut = enu[2];
    if (plan > GV_SEUIL_PLAN_M || fabs(haut) > GV_SEUIL_HAUT_M) {
        m->fausses++;
    } else {
        m->justes++;
        m->somme_plan += plan;
        m->somme_haut += haut;
    }
    if (plan > m->pire_plan) m->pire_plan = plan;
    if (fabs(haut) > fabs(m->pire_haut)) m->pire_haut = haut;
    if (!m->has_premiere) {
        m->has_premiere = true;
        m->premiere_s = ge_epoch_diff(sol->t, depart);
    }
}

/* `nombre` : `{:.1}` d'une valeur finie, rien sinon. */
static void nombre(ge_ds *d, double v)
{
    if (isfinite(v)) gv_ds_f(d, v, 1);
}

/* `resume_iono` : fermeture maximale et quadratique, gradient, fermeture non dispersive. */
[[nodiscard]] static int resume_iono(const ge_net_core *coeur, const ge_net_epoch *ep, size_t triangle, const double *coords,
                                     size_t n_coords, double out[4])
{
    out[0] = out[1] = out[2] = out[3] = 0.0;
    gv_erreur_triangle *er = nullptr;
    size_t n = 0;
    int rc = gv_erreurs_triangle(coeur, ep, triangle, &er, &n);
    if (rc != GC_OK) return rc;
    if (n == 0) {
        free(er);
        return GC_OK;
    }
    double max_f = 0.0, somme = 0.0, max_g = 0.0, max_nd = 0.0;
    for (size_t k = 0; k < n; k++) {
        const gv_erreur_triangle *e = &er[k];
        double f = fabs(e->fermeture_iono_m);
        max_f = fmax(max_f, f);
        max_nd = fmax(max_nd, fabs(e->fermeture_nondisp_m));
        somme += f * f;
        double pos[3][3];
        for (int i = 0; i < 3; i++) {
            size_t s = e->sommets[i].station;
            pos[i][0] = s < n_coords ? coords[2 * s] : 0.0;
            pos[i][1] = s < n_coords ? coords[2 * s + 1] : 0.0;
            pos[i][2] = e->sommets[i].iono_m;
        }
        for (int i = 0; i < 3; i++)
            for (int j = i + 1; j < 3; j++) {
                double de = pos[i][0] - pos[j][0];
                double dn = pos[i][1] - pos[j][1];
                double dd = sqrt(de * de + dn * dn);
                if (dd > 1000.0) max_g = fmax(max_g, fabs(pos[i][2] - pos[j][2]) / dd);
            }
    }
    out[0] = max_f;
    out[1] = sqrt(somme / (double)n);
    out[2] = max_g;
    out[3] = max_nd;
    free(er);
    return GC_OK;
}

/* `FixeVu`. */
typedef struct {
    const gv_station *cible;
    int64_t sod;
    const ge_ppp_solution *sol;
    const ge_net_core *coeur;
    const ge_net_epoch *ep;
    const ge_net_core *verite;
    const ge_net_epoch *ep_v;
    const double *coords;
    double est, nord;
    size_t n_autres;
} fixe_vu;

/* Résultat de `erreur_dd`. */
typedef struct {
    double err_rms, nd_err, el_min;
    bool has_sat;
    gc_sat pire_sat;
    double pire_el, pire;
    size_t n_sat;
} erreur_dd_t;

typedef struct {
    double iono_v, iono_t, nd_v, nd_t, el;
    gc_sat sat;
} paire;

static bool sat_eq(gc_sat a, gc_sat b) { return a.sys == b.sys && a.prn == b.prn; }

/* `erreur_dd` : écart (double différence) entre l'ionosphère interpolée et celle de la liaison
 * réelle vers la cible. */
[[nodiscard]] static int erreur_dd(const fixe_vu *v, const gv_resultat *champ, erreur_dd_t *out)
{
    *out = (erreur_dd_t){NAN, NAN, NAN, false, {0}, NAN, NAN, 0};
    if (!champ->has_ancrage || !v->verite || !v->ep_v) return GC_OK;
    size_t lien;
    int8_t signe;
    if (ge_net_core_link_between(v->verite, champ->ancrage, v->n_autres, &lien, &signe) != GC_OK) return GC_OK;
    const ge_link_epoch *liaison = nullptr;
    for (size_t i = 0; i < v->ep_v->n_links && !liaison; i++)
        if (v->ep_v->links[i].link == lien) liaison = &v->ep_v->links[i];
    if (!liaison) return GC_OK;
    paire *p = malloc((champ->n_satellites + 1) * sizeof *p);
    if (!p) return GC_ERR_NOMEM;
    size_t np = 0;
    double sg = (double)signe;
    for (size_t k = 0; k < champ->n_satellites; k++) {
        const gv_erreur_point *point = &champ->satellites[k];
        const ge_sat_correction *corr = nullptr;
        for (size_t j = 0; j < liaison->n_corr && !corr; j++)
            if (sat_eq(liaison->sats[j].sat, point->sat) && liaison->sats[j].closed) corr = &liaison->sats[j];
        if (!corr) continue;
        double el = corr->el_deg;
        bool vu = false;
        for (size_t i = 0; i < v->ep->n_links && !vu; i++) {
            const ge_link_epoch *l = &v->ep->links[i];
            for (size_t j = 0; j < l->n_corr; j++)
                if (sat_eq(l->sats[j].sat, point->sat)) {
                    el = l->sats[j].el_deg;
                    vu = true;
                    break;
                }
        }
        double nd_t = sg * (corr->nondisp_m + corr->tropo_model_m);
        p[np++] = (paire){point->iono_m, sg * corr->iono_m, point->nondisp_m, nd_t, el, point->sat};
    }
    if (np < 2) {
        free(p);
        return GC_OK;
    }
    /* `max_by(total_cmp)` : le dernier maximum. */
    paire ref = p[0];
    for (size_t i = 1; i < np; i++)
        if (gc_total_cmp(p[i].el, ref.el) >= 0) ref = p[i];
    double somme = 0.0, somme_nd = 0.0, n = 0.0, el_min = 1.7976931348623157e308, pire = 0.0;
    gc_sat pire_sat = ref.sat;
    double pire_el = ref.el;
    for (size_t i = 0; i < np; i++) {
        el_min = fmin(el_min, p[i].el);
        if (sat_eq(p[i].sat, ref.sat)) continue;
        double ecart = (p[i].iono_v - ref.iono_v) - (p[i].iono_t - ref.iono_t);
        double ecart_nd = (p[i].nd_v - ref.nd_v) - (p[i].nd_t - ref.nd_t);
        somme += ecart * ecart;
        somme_nd += ecart_nd * ecart_nd;
        n += 1.0;
        if (fabs(ecart) > fabs(pire)) {
            pire = ecart;
            pire_sat = p[i].sat;
            pire_el = p[i].el;
        }
    }
    free(p);
    if (n < 1.0) return GC_OK;
    *out = (erreur_dd_t){sqrt(somme / n), sqrt(somme_nd / n), el_min, true, pire_sat, pire_el, pire,
                         (size_t)gc_f64_as_u64(n) + 1};
    return GC_OK;
}

/* `decrire_fixation` : une ligne de la sonde (sans fin de ligne), ajoutée à *d. */
[[nodiscard]] static int decrire_fixation(const fixe_vu *v, ge_ds *d)
{
    const double *arp = v->cible->arp;
    ge_geodetic g = ge_geodetic_from_ecef(arp);
    double dd[3], enu[3];
    ge_sub(v->sol->pos, arp, dd);
    ge_geodetic_to_enu(&g, dd, enu);
    double plan = sqrt(enu[0] * enu[0] + enu[1] * enu[1]);
    double haut = enu[2];
    int fausse = plan > GV_SEUIL_PLAN_M || fabs(haut) > GV_SEUIL_HAUT_M;
    gv_resultat champ;
    int rc = gv_interpoler(v->coeur, v->ep, v->est, v->nord, v->coords, v->n_autres, GV_LINEAIRE, &champ);
    if (rc != GC_OK) return rc;
    double io[4] = {0.0, 0.0, 0.0, 0.0};
    if (champ.has_triangle) rc = resume_iono(v->coeur, v->ep, champ.triangle, v->coords, v->n_autres, io);
    erreur_dd_t e = {0};
    if (rc == GC_OK) rc = erreur_dd(v, &champ, &e);
    size_t echecs = 0;
    if (champ.has_triangle)
        for (size_t i = 0; i < v->ep->n_failures; i++) echecs += v->ep->failures[i].triangle == champ.triangle;
    gv_resultat_free(&champ);
    if (rc != GC_OK) return rc;
    ge_ds_sv(d, sv_s(&v->cible->nom));
    ge_ds_ch(d, ',');
    gv_ds_i(d, v->sod);
    ge_ds_ch(d, ',');
    gv_ds_f(d, haut * 1e3, 1);
    ge_ds_ch(d, ',');
    gv_ds_f(d, plan * 1e3, 1);
    ge_ds_ch(d, ',');
    gv_ds_u(d, (uint64_t)fausse);
    ge_ds_ch(d, ',');
    gv_ds_u(d, e.n_sat);
    ge_ds_ch(d, ',');
    gv_ds_f(d, io[0] * 1e3, 1);
    ge_ds_ch(d, ',');
    gv_ds_f(d, io[1] * 1e3, 1);
    ge_ds_ch(d, ',');
    gv_ds_f(d, io[2] * 1e6, 2);
    ge_ds_ch(d, ',');
    nombre(d, e.err_rms * 1e3);
    ge_ds_ch(d, ',');
    nombre(d, io[3] * 1e3);
    ge_ds_ch(d, ',');
    nombre(d, e.nd_err * 1e3);
    ge_ds_ch(d, ',');
    nombre(d, e.el_min);
    ge_ds_ch(d, ',');
    if (e.has_sat) {
        char b[16];
        size_t k = gc_sat_format(e.pire_sat, b, sizeof b);
        ge_ds_catn(d, b, k < sizeof b ? k : sizeof b - 1);
    }
    ge_ds_ch(d, ',');
    nombre(d, e.pire_el);
    ge_ds_ch(d, ',');
    nombre(d, e.pire * 1e3);
    ge_ds_ch(d, ',');
    gv_ds_u(d, echecs);
    return d->oom ? GC_ERR_NOMEM : GC_OK;
}

/* ---- Maille et code L2 -------------------------------------------------------------------- */
static const char *texte_l2(bool has, ge_l2_code c)
{
    if (!has) return "aucun";
    return c == GE_L2_PY ? "W" : "L2C";
}

/* `decrire_l2`. */
static void decrire_l2(const ge_net_core *coeur, const gv_station *const *stations, size_t n, ge_ds *d)
{
    const char *reseau = texte_l2(coeur->has_l2_plan, coeur->l2_plan);
    ge_ds ec = {0};
    bool premier = true;
    for (size_t k = 0; k < n && k < coeur->n_stations; k++) {
        const char *nom = texte_l2(coeur->has_l2_station[k], coeur->l2_station[k]);
        if (strcmp(nom, reseau) != 0) {
            if (!premier) ge_ds_cat(&ec, ", ");
            premier = false;
            ge_ds_sv(&ec, court(stations[k]));
            ge_ds_cat(&ec, " en ");
            ge_ds_cat(&ec, nom);
        }
    }
    d->len = 0;
    if (d->s) d->s[0] = 0;
    ge_ds_cat(d, reseau);
    if (!premier) {
        ge_ds_cat(d, ", sauf ");
        ge_ds_catn(d, ec.s ? ec.s : "", ec.len);
    }
    if (ec.oom) d->oom = true;
    ge_ds_free(&ec);
}

/* `MailleVue`. */
typedef struct {
    size_t triangle;
    double poids[3];
    uint64_t mes[3], fer[3], n;
} maille_vue;

/* `decrire_maille`. */
[[nodiscard]] static int decrire_maille(const gv_station *const *autres, size_t n, const ge_net_core *coeur,
                                        const gv_station *cible, const maille_vue *vue, ge_ds *d)
{
    d->len = 0;
    if (d->s) d->s[0] = 0;
    if (vue->triangle >= coeur->n_triangles) return GC_OK;
    const ge_triangle *tri = &coeur->triangles[vue->triangle];
    ge_ds sommets = {0}, cotes = {0};
    double h_bary = 0.0;
    bool premier = true;
    for (int i = 0; i < 3; i++) {
        size_t idx = tri->stations[i];
        if (idx >= n) continue;
        const gv_station *s = autres[idx];
        double h = ge_geodetic_from_ecef(s->arp).h;
        h_bary += vue->poids[i] * h;
        if (!premier) ge_ds_cat(&sommets, ", ");
        premier = false;
        ge_ds_sv(&sommets, court(s));
        ge_ds_ch(&sommets, ' ');
        ge_ds_sv(&sommets, sv_s(&s->antenne_nom));
        ge_ds_ch(&sommets, ' ');
        gv_ds_f(&sommets, h, 0);
        ge_ds_cat(&sommets, " m ×");
        gv_ds_f(&sommets, vue->poids[i], 2);
    }
    double h_cible = ge_geodetic_from_ecef(cible->arp).h;
    int rc = GC_OK;
    premier = true;
    for (int i = 0; i < 3 && rc == GC_OK; i++) {
        size_t idx = tri->link[i];
        if (idx >= coeur->n_links) continue;
        const ge_net_link *lien = &coeur->links[idx];
        double mes = 0.0, fer = 0.0;
        if (vue->n > 0) {
            mes = (double)vue->mes[i] / (double)vue->n;
            fer = (double)vue->fer[i] / (double)vue->n;
        }
        ge_string sig = {0};
        rc = ge_net_link_signals(lien, &sig);
        if (rc != GC_OK) break;
        if (!premier) ge_ds_cat(&cotes, " | ");
        premier = false;
        ge_ds_sv(&cotes, lien->a < n ? court(autres[lien->a]) : ge_sv_cstr("?"));
        ge_ds_cat(&cotes, "–");
        ge_ds_sv(&cotes, lien->b < n ? court(autres[lien->b]) : ge_sv_cstr("?"));
        ge_ds_ch(&cotes, ' ');
        gv_ds_f(&cotes, lien->len_m / 1000.0, 0);
        ge_ds_cat(&cotes, " km ");
        if (sig.len) ge_ds_sv(&cotes, sv_s(&sig));
        else ge_ds_cat(&cotes, "—");
        ge_string_free(&sig);
        ge_ds_cat(&cotes, " (");
        gv_ds_f(&cotes, mes, 0);
        ge_ds_cat(&cotes, " mesurés, ");
        gv_ds_f(&cotes, fer, 0);
        ge_ds_cat(&cotes, " fermés)");
    }
    if (rc == GC_OK) {
        ge_ds_cat(d, "triangle ");
        ge_ds_catn(d, sommets.s ? sommets.s : "", sommets.len);
        ge_ds_cat(d, " ; dénivelé interpolé ");
        gv_ds_plus(d, h_bary - h_cible, 0);
        ge_ds_cat(d, " m ; ");
        ge_ds_catn(d, cotes.s ? cotes.s : "", cotes.len);
        if (sommets.oom || cotes.oom || d->oom) rc = GC_ERR_NOMEM;
    }
    ge_ds_free(&sommets);
    ge_ds_free(&cotes);
    return rc;
}

/* ---- Surveillance des bases : `{e:?}` -------------------------------------------------------- */
static void ds_v3_dbg(ge_ds *d, const double v[3])
{
    ge_ds_ch(d, '[');
    for (int i = 0; i < 3; i++) {
        if (i) ge_ds_cat(d, ", ");
        gv_ds_dbg(d, v[i]);
    }
    ge_ds_ch(d, ']');
}

void gv_ds_evenement(ge_ds *d, const ge_evenement_base *e)
{
    static const char *const NOMS[] = {"Ecartee", "Revenue", "NouvellePosition", "Reintegree", "SuiviPerdu"};
    if ((unsigned)e->kind > GE_EV_SUIVI_PERDU) return;
    ge_ds_cat(d, NOMS[e->kind]);
    ge_ds_cat(d, " { t: Epoch { sec: ");
    gv_ds_i(d, e->t.sec);
    ge_ds_cat(d, ", frac: ");
    gv_ds_dbg(d, e->t.frac);
    ge_ds_cat(d, " }, base: ");
    gv_ds_u(d, e->base);
    if (e->kind == GE_EV_ECARTEE || e->kind == GE_EV_NOUVELLE_POSITION) {
        ge_ds_cat(d, ", saut_m: ");
        ds_v3_dbg(d, e->saut_m);
    }
    if (e->kind == GE_EV_NOUVELLE_POSITION) {
        ge_ds_cat(d, ", repere: ");
        ds_v3_dbg(d, e->repere);
    }
    ge_ds_cat(d, " }");
}

/* ---- Un créneau ------------------------------------------------------------------------------ */
typedef struct {
    const ge_nav_store *nav;
    bool actif;     /* sonde demandée */
    ge_ds *journal; /* lignes de la sonde, chacune finie par '\n' */
} contexte;

static bool opt_eq(bool ha, size_t a, bool hb, size_t b) { return ha == hb && (!ha || a == b); }

/* `un_creneau`. *c doit être neuf (compte_nouveau). */
[[nodiscard]] static int un_creneau(const contexte *cx, const gv_station *const *autres, size_t n, size_t proche_i,
                                    const gv_station *cible, double debut_h, double heures, compte *c)
{
    int64_t debut = gc_f64_as_i64(round(debut_h * 3600.0));
    int64_t fin = gc_f64_as_i64(round((debut_h + heures) * 3600.0));
    ge_net_core coeur, verite;
    bool has_coeur = false, has_verite = false;
    int rc = gv_coeur_de(autres, n, &coeur);
    if (rc != GC_OK) return rc;
    has_coeur = true;
    if (c->code_l2.len == 0) decrire_l2(&coeur, autres, n, &c->code_l2);
    double (*marq)[3] = malloc((n + 1) * sizeof *marq);
    double *coords = malloc((2 * n + 1) * sizeof *coords);
    const ge_epoch_obs **bases = calloc(n + 2, sizeof *bases);
    const gv_station **tous = malloc((n + 1) * sizeof *tous);
    ge_surveillance_bases *surv = nullptr;
    ge_baseline ligne_proche, ligne_vrs;
    bool has_proche = false, has_vrs = false;
    ge_ds lsonde = {0}, msg = {0};
    if (!marq || !coords || !bases || !tous) {
        rc = GC_ERR_NOMEM;
        goto fin;
    }
    for (size_t i = 0; i < n; i++) memcpy(marq[i], autres[i]->arp, sizeof marq[i]);
    gv_plan plan;
    rc = gv_plan_du_reseau((const double (*)[3])marq, n, &plan);
    if (rc == GC_NONE) {
        rc = GC_OK;
        goto fin;
    }
    if (rc != GC_OK) goto fin;
    for (size_t i = 0; i < n; i++) gv_plan_projeter(&plan, marq[i], &coords[2 * i], &coords[2 * i + 1]);
    double est, nord;
    gv_plan_projeter(&plan, cible->arp, &est, &nord);
    ge_baseline_config cfg;
    gv_reglage(autres[proche_i], cible, &cfg, nullptr);
    if ((rc = ge_baseline_new(&ligne_proche, &cfg, autres[proche_i]->arp)) != GC_OK) goto fin;
    has_proche = true;
    if (cx->actif) {
        for (size_t i = 0; i < n; i++) tous[i] = autres[i];
        tous[n] = cible;
        if ((rc = gv_coeur_de(tous, n + 1, &verite)) != GC_OK) goto fin;
        has_verite = true;
    }
    ge_reglages_bases rb;
    ge_reglages_bases_default(&rb);
    if ((rc = ge_surveillance_bases_new(&surv, n, &rb)) != GC_OK) goto fin;
    bool has_ancre = false, has_t0 = false, has_tri = false;
    size_t ancre = 0, tri_i = 0;
    ge_epoch t0 = {0};
    double poids[3] = {0.0, 0.0, 0.0};
    uint64_t n_corrige[5] = {0}, sommes_mes[3] = {0}, sommes_fer[3] = {0}, n_vu = 0;
    for (size_t k = 0; rc == GC_OK && k < cible->n_index; k++) {
        int64_t cle = cible->index[k].sec;
        int64_t sod = gc_rem_euclid(cle, GE_DAY_S);
        if (sod < debut || sod >= fin) continue;
        const ge_epoch_obs *obs_cible = &cible->obs.epochs[cible->index[k].i];
        if (!has_t0) {
            has_t0 = true;
            t0 = obs_cible->t;
        }
        ge_epoch depart = t0;
        c->epoques++;
        for (size_t i = 0; i < n; i++) bases[i] = gv_station_a(autres[i], cle);
        if (bases[proche_i]) {
            ge_ppp_solution sol;
            ge_ppp_error perr;
            int r = ge_baseline_process_pair(&ligne_proche, bases[proche_i], obs_cible, cx->nav, &sol, &perr);
            if (r == GC_OK) {
                noter(&sol, cible->arp, &c->proche, depart);
                ge_ppp_solution_free(&sol);
            } else if (r != GC_ERR_DOMAIN) {
                rc = r;
                break;
            }
        }
        ge_net_epoch ep = {0}, ep_v = {0};
        bool has_ep_v = false;
        if ((rc = ge_net_core_process(&coeur, obs_cible->t, bases, n, cx->nav, &ep)) != GC_OK) break;
        ge_evenement_base *ev = nullptr;
        size_t nev = 0;
        rc = ge_surveillance_bases_noter(surv, &coeur, &ep, cx->nav, obs_cible->t, &ev, &nev);
        for (size_t i = 0; rc == GC_OK && i < nev; i++) {
            c->alertes_bases++;
            msg.len = 0;
            ge_ds_sv(&msg, sv_s(&cible->nom));
            ge_ds_cat(&msg, " : surveillance des bases, ");
            gv_ds_i(&msg, sod);
            ge_ds_cat(&msg, " s du jour : ");
            gv_ds_evenement(&msg, &ev[i]);
            ge_ds_ch(&msg, '\n');
            if (msg.oom) rc = GC_ERR_NOMEM;
            else gv_sortie_erreur(&msg);
        }
        free(ev);
        if (rc == GC_OK && has_verite) {
            bases[n] = obs_cible;
            rc = ge_net_core_process(&verite, obs_cible->t, bases, n + 1, cx->nav, &ep_v);
            bases[n] = nullptr;
            has_ep_v = rc == GC_OK;
        }
        gv_decision decision = {0};
        bool has_decision = false;
        gv_qualite q = {0};
        if (rc == GC_OK) {
            gv_demande dm = {.nav = cx->nav,
                             .coords = coords,
                             .n_coords = n,
                             .est_m = est,
                             .nord_m = nord,
                             .position = {cible->arp[0], cible->arp[1], cible->arp[2]},
                             .bases = bases,
                             .n_bases = n,
                             .station_id = 1,
                             .has_hauteur = false,
                             .methode = GV_LINEAIRE};
            int r = gv_juger(&coeur, &ep, &dm, &decision);
            if (r == GC_OK) has_decision = true;
            else if (r == GC_NONE) c->hors++;
            else rc = r;
        }
        if (has_decision) rc = gv_decision_qualite(&decision, &q);
        if (rc == GC_OK && has_decision) {
            if (q.sigma_tropo_m > c->sigma_tropo_m) c->sigma_tropo_m = q.sigma_tropo_m;
            if (c->raison.len == 0 && q.raison.len) ge_ds_sv(&c->raison, sv_s(&q.raison));
            if (q.interieur) {
                if (!has_tri) {
                    has_tri = q.has_triangle;
                    tri_i = q.triangle;
                    gv_resultat ch;
                    rc = gv_interpoler(&coeur, &ep, est, nord, coords, n, GV_LINEAIRE, &ch);
                    if (rc == GC_OK) {
                        memcpy(poids, ch.poids, sizeof poids);
                        gv_resultat_free(&ch);
                    }
                }
                if (q.ferme) n_corrige[q.n_sat < 4 ? q.n_sat : 4]++;
                if (rc == GC_OK && opt_eq(q.has_triangle, q.triangle, has_tri, tri_i) && q.has_triangle) {
                    const ge_triangle *tr = &coeur.triangles[q.triangle];
                    for (int i = 0; i < 3; i++) {
                        for (size_t j = 0; j < ep.n_links; j++) {
                            const ge_link_epoch *l = &ep.links[j];
                            if (l->link != tr->link[i]) continue;
                            sommes_mes[i] += (uint64_t)l->n_sats;
                            for (size_t s = 0; s < l->n_corr; s++) sommes_fer[i] += l->sats[s].closed;
                            break;
                        }
                    }
                    n_vu++;
                }
            }
            bool ecartee = q.has_triangle && q.triangle < coeur.n_triangles &&
                           ge_surveillance_bases_zone_ecartee(surv, coeur.triangles[q.triangle].stations, 3);
            if (rc != GC_OK) {
            } else if (decision.sert && ecartee) {
                c->ecartees++;
            } else if (decision.sert) {
                const gv_synthese *faite = &decision.synthese;
                c->servies++;
                if (has_ancre && ancre != faite->ancrage) c->ancre_change++;
                if (!has_ancre) {
                    has_ancre = true;
                    ancre = faite->ancrage;
                    c->ancre.len = 0;
                    if (c->ancre.s) c->ancre.s[0] = 0;
                    if (faite->ancrage < n) ge_ds_sv(&c->ancre, sv_s(&autres[faite->ancrage]->nom));
                    ge_baseline_config cv;
                    gv_reglage_virtuelle(faite->ancrage < n ? autres[faite->ancrage] : cible, cible, &cv);
                    rc = ge_baseline_new(&ligne_vrs, &cv, cible->arp);
                    has_vrs = rc == GC_OK;
                }
                if (rc == GC_OK && has_vrs) {
                    ge_ppp_solution sol;
                    ge_ppp_error perr;
                    int r = ge_baseline_process_pair(&ligne_vrs, &faite->epoch, obs_cible, cx->nav, &sol, &perr);
                    if (r == GC_OK) {
                        if (cx->actif && sol.fixed) {
                            fixe_vu fv = {.cible = cible,
                                          .sod = sod,
                                          .sol = &sol,
                                          .coeur = &coeur,
                                          .ep = &ep,
                                          .verite = has_verite ? &verite : nullptr,
                                          .ep_v = has_ep_v ? &ep_v : nullptr,
                                          .coords = coords,
                                          .est = est,
                                          .nord = nord,
                                          .n_autres = n};
                            lsonde.len = 0;
                            rc = decrire_fixation(&fv, &lsonde);
                            if (rc == GC_OK) {
                                ge_ds_catn(cx->journal, lsonde.s ? lsonde.s : "", lsonde.len);
                                ge_ds_ch(cx->journal, '\n');
                                if (cx->journal->oom) rc = GC_ERR_NOMEM;
                            }
                        }
                        noter(&sol, cible->arp, &c->vrs, depart);
                        ge_ppp_solution_free(&sol);
                    } else if (r != GC_ERR_DOMAIN) {
                        rc = r;
                    }
                }
            } else {
                switch (decision.motif) {
                case GV_HORS_DU_RESEAU: c->hors++; break;
                case GV_TRIANGLE_OUVERT: c->ouvert++; break;
                case GV_TROP_PEU_DE_SATELLITES: c->peu++; break;
                }
            }
        }
        gv_qualite_free(&q);
        if (has_decision) gv_decision_free(&decision);
        ge_net_epoch_free(&ep);
        if (has_ep_v) ge_net_epoch_free(&ep_v);
        if (rc == GC_OK && compte_oom(c)) rc = GC_ERR_NOMEM;
    }
    if (rc == GC_OK) {
        memcpy(c->n_corrige, n_corrige, sizeof n_corrige);
        if (has_tri) {
            maille_vue vue = {.triangle = tri_i, .n = n_vu};
            memcpy(vue.poids, poids, sizeof poids);
            memcpy(vue.mes, sommes_mes, sizeof sommes_mes);
            memcpy(vue.fer, sommes_fer, sizeof sommes_fer);
            rc = decrire_maille(autres, n, &coeur, cible, &vue, &c->maille);
        }
    }
fin:
    if (rc == GC_OK && compte_oom(c)) rc = GC_ERR_NOMEM;
    ge_ds_free(&lsonde);
    ge_ds_free(&msg);
    ge_surveillance_bases_free(surv);
    if (has_proche) ge_baseline_free(&ligne_proche);
    if (has_vrs) ge_baseline_free(&ligne_vrs);
    if (has_verite) ge_net_core_free(&verite);
    if (has_coeur) ge_net_core_free(&coeur);
    free(marq);
    free(coords);
    free(bases);
    free(tous);
    return rc;
}

/* ---- Une cible ----------------------------------------------------------------------------- */
[[nodiscard]] static int une_cible(const contexte *cx, const gv_station *stations, size_t ns, size_t cible_i,
                                   const options *opt, ligne *out)
{
    const gv_station *cible = &stations[cible_i];
    const gv_station **autres = malloc((ns + 1) * sizeof *autres);
    if (!autres) return GC_ERR_NOMEM;
    size_t n = 0, proche_i = 0;
    double proche_m = 1.7976931348623157e308;
    for (size_t k = 0; k < ns; k++) {
        if (k == cible_i) continue;
        double d[3];
        ge_sub(stations[k].marqueur, cible->marqueur, d);
        double dist = ge_norm(d);
        if (dist < proche_m) {
            proche_m = dist;
            proche_i = n;
        }
        autres[n++] = &stations[k];
    }
    *out = (ligne){0};
    compte *c = &out->compte;
    compte_nouveau(c);
    c->antennes = cible->antenne != nullptr;
    for (size_t k = 0; k < n; k++) c->antennes = c->antennes && autres[k]->antenne != nullptr;
    int rc = GC_OK;
    for (size_t h = 0; rc == GC_OK && h < opt->n_creneaux; h++) {
        compte part;
        compte_nouveau(&part);
        rc = un_creneau(cx, autres, n, proche_i, cible, opt->creneaux_h[h], opt->heures, &part);
        if (rc == GC_OK && part.proche.has_premiere) rc = vecf_push(&c->premieres_proche, part.proche.premiere_s);
        if (rc == GC_OK && part.vrs.has_premiere) rc = vecf_push(&c->premieres_vrs, part.vrs.premiere_s);
        if (rc == GC_OK) compte_ajouter(c, &part);
        compte_free(&part);
    }
    if (rc == GC_OK) {
        ge_ds_sv(&out->note, sv_s(&cible->note));
        if (!c->antennes) ge_ds_cat(&out->note, " ; calibration d'antenne incomplète, aucune n'est appliquée");
        if (c->ancre_change > 0) {
            ge_ds_cat(&out->note, " ; l'ancrage de la synthèse a changé ");
            gv_ds_u(&out->note, c->ancre_change);
            ge_ds_cat(&out->note, " fois");
        }
        out->cible = cible;
        out->proche = autres[proche_i];
        out->km = proche_m / 1000.0;
        out->creneaux = opt->n_creneaux;
        if (out->note.oom || compte_oom(c)) rc = GC_ERR_NOMEM;
    }
    free(autres);
    return rc;
}

/* ---- Affichage ------------------------------------------------------------------------------- */
static int cmp_total(const void *a, const void *b) { return gc_total_cmp(*(const double *)a, *(const double *)b); }

/* Médiane `v[len / 2]` après tri (`total_cmp`) ; faux si vide. */
static bool mediane(const vecf *v, double *m)
{
    if (v->n == 0) return false;
    qsort(v->v, v->n, sizeof *v->v, cmp_total);
    *m = v->v[v->n / 2];
    return true;
}

static void texte_premiere(ge_ds *d, const vecf *v)
{
    double m;
    if (!mediane(v, &m)) {
        ge_ds_cat(d, "jamais");
        return;
    }
    gv_ds_f(d, m, 0);
    ge_ds_cat(d, " s");
}

static void texte_mesures(ge_ds *d, const mesures *m, uint64_t epoques, const vecf *premieres)
{
    if (epoques == 0) {
        ge_ds_cat(d, "aucune époque");
        return;
    }
    gv_ds_f(d, 100.0 * (double)m->fixes / (double)epoques, 0);
    ge_ds_cat(d, " % fixé, 1re ");
    texte_premiere(d, premieres);
    ge_ds_cat(d, ", ");
    gv_ds_u(d, m->fausses);
    ge_ds_cat(d, " fausses, plan/haut ");
    if (m->justes > 0) {
        gv_ds_f(d, m->somme_plan / (double)m->justes * 1e3, 0);
        ge_ds_ch(d, '/');
        gv_ds_f(d, m->somme_haut / (double)m->justes * 1e3, 0);
        ge_ds_cat(d, " mm");
    } else {
        ge_ds_cat(d, "—");
    }
    ge_ds_cat(d, ", pire ");
    gv_ds_f(d, m->pire_plan * 1e3, 0);
    ge_ds_ch(d, '/');
    gv_ds_f(d, m->pire_haut * 1e3, 0);
    ge_ds_cat(d, " mm");
}

static void texte_vrs(ge_ds *d, const ligne *l)
{
    const compte *c = &l->compte;
    if (c->epoques == 0) {
        ge_ds_cat(d, "aucune époque");
        return;
    }
    if (c->servies == 0) {
        ge_ds_cat(d, "non servie (hors ");
        gv_ds_u(d, c->hors);
        ge_ds_cat(d, ", ouvert ");
        gv_ds_u(d, c->ouvert);
        ge_ds_cat(d, ", peu ");
        gv_ds_u(d, c->peu);
        ge_ds_ch(d, ')');
        return;
    }
    ge_ds_cat(d, "servie ");
    gv_ds_u(d, c->servies);
    ge_ds_ch(d, '/');
    gv_ds_u(d, c->epoques);
    ge_ds_cat(d, " (ancre ");
    if (c->ancre.len) ge_ds_catn(d, c->ancre.s, c->ancre.len);
    else ge_ds_cat(d, "—");
    ge_ds_cat(d, "), ");
    texte_mesures(d, &c->vrs, c->epoques, &c->premieres_vrs);
    ge_ds_cat(d, " ; refus hors ");
    gv_ds_u(d, c->hors);
    ge_ds_cat(d, " ouvert ");
    gv_ds_u(d, c->ouvert);
    ge_ds_cat(d, " peu ");
    gv_ds_u(d, c->peu);
    ge_ds_cat(d, " ; bases : ");
    gv_ds_u(d, c->alertes_bases);
    ge_ds_cat(d, " alerte(s), ");
    gv_ds_u(d, c->ecartees);
    ge_ds_cat(d, " époque(s) d'une zone mise de côté");
}

/* `afficher` : tout le texte de la sortie standard. */
static void afficher(ge_ds *d, const options *opt, const ligne *lignes, size_t nl)
{
    size_t n = nl ? lignes[0].creneaux : 0;
    ge_ds_cat(d, "# ");
    ge_ds_sv(d, opt->reseau);
    ge_ds_ch(d, ' ');
    ge_ds_sv(d, opt->jour);
    ge_ds_cat(d, " — ");
    gv_ds_u(d, n);
    ge_ds_cat(d, n > 1 ? " créneaux de " : " créneau de ");
    ge_ds_disp(d, opt->heures);
    ge_ds_cat(d, " h, statique, GPS et Galileo, masque 10°, seuil 5 cm / 10 cm\n");
    for (size_t i = 0; i < nl; i++) {
        const ligne *l = &lignes[i];
        const compte *c = &l->compte;
        ge_ds_sv(d, sv_s(&l->cible->nom));
        ge_ds_cat(d, " → ");
        ge_ds_sv(d, sv_s(&l->proche->nom));
        ge_ds_cat(d, " à ");
        gv_ds_f(d, l->km, 1);
        ge_ds_cat(d, " km | base ");
        texte_mesures(d, &c->proche, c->epoques, &c->premieres_proche);
        ge_ds_cat(d, " | VRS ");
        texte_vrs(d, l);
        ge_ds_ch(d, '\n');
        if (l->note.len) {
            ge_ds_cat(d, "  ");
            ge_ds_catn(d, l->note.s, l->note.len);
            ge_ds_ch(d, '\n');
        }
        if (c->maille.len) {
            ge_ds_cat(d, "  ");
            ge_ds_catn(d, c->maille.s, c->maille.len);
            ge_ds_cat(d, "\n  code GPS L2 du réseau : ");
            ge_ds_catn(d, c->code_l2.s ? c->code_l2.s : "", c->code_l2.len);
            ge_ds_cat(d, "\n  troposphère annoncée ");
            gv_ds_f(d, c->sigma_tropo_m * 1e3, 0);
            ge_ds_cat(d, " mm\n");
            if (c->raison.len) {
                ge_ds_cat(d, "  ");
                ge_ds_catn(d, c->raison.s, c->raison.len);
                ge_ds_ch(d, '\n');
            }
            ge_ds_cat(d, "  satellites corrigés, triangle fermé : 0 ");
            gv_ds_u(d, c->n_corrige[0]);
            ge_ds_cat(d, " | 1 ");
            gv_ds_u(d, c->n_corrige[1]);
            ge_ds_cat(d, " | 2 ");
            gv_ds_u(d, c->n_corrige[2]);
            ge_ds_cat(d, " | 3 ");
            gv_ds_u(d, c->n_corrige[3]);
            ge_ds_cat(d, " | 4 et plus ");
            gv_ds_u(d, c->n_corrige[4]);
            ge_ds_ch(d, '\n');
        }
    }
}

/* ---- JSON (écrit à la main, comme le Rust : `{}` et `{:.p}` de Rust, pas serde_json) -------- */
/* `echapper` : « \ » et « " » seulement. */
static void echapper(ge_ds *d, const char *s, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '\\' || s[i] == '"') ge_ds_ch(d, '\\');
        ge_ds_ch(d, s[i]);
    }
}

static void json_mesures(ge_ds *d, const char *pre, const mesures *m, const vecf *premieres)
{
    ge_ds_ch(d, '"');
    ge_ds_cat(d, pre);
    ge_ds_cat(d, "_fixes\": ");
    gv_ds_u(d, m->fixes);
    ge_ds_cat(d, ", \"");
    ge_ds_cat(d, pre);
    ge_ds_cat(d, "_fausses\": ");
    gv_ds_u(d, m->fausses);
    ge_ds_cat(d, ", \"");
    ge_ds_cat(d, pre);
    ge_ds_cat(d, "_premiere_s\": ");
    double med;
    if (mediane(premieres, &med)) gv_ds_f(d, med, 1);
    else ge_ds_cat(d, "null");
    ge_ds_cat(d, ", \"");
    ge_ds_cat(d, pre);
    ge_ds_cat(d, "_plan_mm\": ");
    if (m->justes > 0) gv_ds_f(d, m->somme_plan / (double)m->justes * 1e3, 4);
    else ge_ds_cat(d, "null");
    ge_ds_cat(d, ", \"");
    ge_ds_cat(d, pre);
    ge_ds_cat(d, "_haut_mm\": ");
    if (m->justes > 0) gv_ds_f(d, m->somme_haut / (double)m->justes * 1e3, 4);
    else ge_ds_cat(d, "null");
    ge_ds_cat(d, ", \"");
    ge_ds_cat(d, pre);
    ge_ds_cat(d, "_pire_plan_mm\": ");
    gv_ds_f(d, m->pire_plan * 1e3, 1);
    ge_ds_cat(d, ", \"");
    ge_ds_cat(d, pre);
    ge_ds_cat(d, "_pire_haut_mm\": ");
    gv_ds_f(d, m->pire_haut * 1e3, 1);
}

static void json(ge_ds *d, const options *opt, const ligne *lignes, size_t nl)
{
    ge_ds_cat(d, "{\n  \"reseau\": \"");
    ge_ds_sv(d, opt->reseau);
    ge_ds_cat(d, "\",\n  \"jour\": \"");
    ge_ds_sv(d, opt->jour);
    ge_ds_cat(d, "\",\n  \"heures\": ");
    ge_ds_disp(d, opt->heures);
    ge_ds_cat(d, ",\n  \"creneaux\": [");
    for (size_t i = 0; i < opt->n_creneaux; i++) {
        if (i) ge_ds_cat(d, ", ");
        ge_ds_disp(d, opt->creneaux_h[i]);
    }
    ge_ds_cat(d, "],\n  \"cibles\": [\n");
    for (size_t i = 0; i < nl; i++) {
        const ligne *l = &lignes[i];
        const compte *c = &l->compte;
        ge_ds_cat(d, "    {\"cible\": \"");
        ge_ds_sv(d, sv_s(&l->cible->nom));
        ge_ds_cat(d, "\", \"proche\": \"");
        ge_ds_sv(d, sv_s(&l->proche->nom));
        ge_ds_cat(d, "\", \"km\": ");
        gv_ds_f(d, l->km, 3);
        ge_ds_cat(d, ", \"epoque_sinex\": \"");
        ge_ds_sv(d, sv_s(&l->cible->epoque_sinex));
        ge_ds_cat(d, "\", \"note\": \"");
        echapper(d, l->note.s ? l->note.s : "", l->note.len);
        ge_ds_cat(d, "\", \"epoques\": ");
        gv_ds_u(d, c->epoques);
        ge_ds_cat(d, ", \"servies\": ");
        gv_ds_u(d, c->servies);
        ge_ds_cat(d, ", \"hors\": ");
        gv_ds_u(d, c->hors);
        ge_ds_cat(d, ", \"ouvert\": ");
        gv_ds_u(d, c->ouvert);
        ge_ds_cat(d, ", \"peu\": ");
        gv_ds_u(d, c->peu);
        ge_ds_cat(d, ", \"ancre\": \"");
        ge_ds_catn(d, c->ancre.s ? c->ancre.s : "", c->ancre.len);
        ge_ds_cat(d, "\", \"ancre_change\": ");
        gv_ds_u(d, c->ancre_change);
        ge_ds_cat(d, ", \"alertes_bases\": ");
        gv_ds_u(d, c->alertes_bases);
        ge_ds_cat(d, ", \"ecartees\": ");
        gv_ds_u(d, c->ecartees);
        ge_ds_cat(d, ", ");
        json_mesures(d, "base", &c->proche, &c->premieres_proche);
        ge_ds_cat(d, ", ");
        json_mesures(d, "vrs", &c->vrs, &c->premieres_vrs);
        ge_ds_cat(d, ", \"n_corrige\": [");
        for (int k = 0; k < 5; k++) {
            if (k) ge_ds_cat(d, ", ");
            gv_ds_u(d, c->n_corrige[k]);
        }
        ge_ds_cat(d, "], \"sigma_tropo_mm\": ");
        gv_ds_f(d, c->sigma_tropo_m * 1e3, 1);
        ge_ds_cat(d, ", \"raison\": \"");
        echapper(d, c->raison.s ? c->raison.s : "", c->raison.len);
        ge_ds_cat(d, "\", \"maille\": \"");
        echapper(d, c->maille.s ? c->maille.s : "", c->maille.len);
        ge_ds_cat(d, "\"}");
        if (i + 1 != nl) ge_ds_ch(d, ',');
        ge_ds_ch(d, '\n');
    }
    ge_ds_cat(d, "  ]\n}\n");
}

/* ---- Options --------------------------------------------------------------------------------- */
static void err_de(ge_ds *err, const char *a, ge_sv b, const char *c)
{
    err->len = 0;
    if (err->s) err->s[0] = 0;
    ge_ds_cat(err, a);
    ge_ds_sv(err, b);
    ge_ds_cat(err, c);
}

/* `lire_options`. */
[[nodiscard]] static int lire_options(size_t argc, char *const *argv, options *o, ge_ds *err)
{
    bool has_reseau = false, has_jour = false, has_donnees = false;
    ge_sv creneaux = ge_sv_cstr("8,12,16");
    o->heures = 2.0;
    for (size_t i = 0; i < argc; i += 2) {
        ge_sv nom = ge_sv_cstr(argv[i]);
        if (i + 1 >= argc) {
            err_de(err, "", nom, " : valeur manquante");
            return GC_ERR_DOMAIN;
        }
        const char *val = argv[i + 1];
        ge_sv valeur = ge_sv_cstr(val);
        if (ge_sv_eq(nom, "--reseau")) o->reseau = valeur, has_reseau = true;
        else if (ge_sv_eq(nom, "--jour")) o->jour = valeur, has_jour = true;
        else if (ge_sv_eq(nom, "--donnees")) o->donnees = valeur, has_donnees = true;
        else if (ge_sv_eq(nom, "--creneaux")) creneaux = valeur;
        else if (ge_sv_eq(nom, "--heures")) {
            if (!ge_parse_f64(valeur, &o->heures)) {
                err_de(err, "--heures : nombre attendu, lu « ", valeur, " »");
                return GC_ERR_DOMAIN;
            }
        } else if (ge_sv_eq(nom, "--json")) o->json = val;
        else if (ge_sv_eq(nom, "--sonde")) o->sonde = val;
        else {
            err_de(err, "option inconnue : ", nom, "");
            return GC_ERR_DOMAIN;
        }
    }
    size_t cap = 1;
    for (size_t i = 0; i < creneaux.n; i++) cap += creneaux.p[i] == ',';
    o->creneaux_h = malloc(cap * sizeof *o->creneaux_h);
    if (!o->creneaux_h) return GC_ERR_NOMEM;
    size_t a = 0;
    for (size_t i = 0; i <= creneaux.n; i++) {
        if (i < creneaux.n && creneaux.p[i] != ',') continue;
        ge_sv s = ge_sv_of(creneaux.p + a, i - a);
        a = i + 1;
        if (s.n == 0) continue;
        double h;
        if (!ge_parse_f64(ge_sv_trim(s), &h)) {
            err_de(err, "créneau illisible : ", s, "");
            return GC_ERR_DOMAIN;
        }
        o->creneaux_h[o->n_creneaux++] = h;
    }
    bool hors = o->n_creneaux == 0;
    for (size_t i = 0; i < o->n_creneaux; i++) hors = hors || !(o->creneaux_h[i] >= 0.0 && o->creneaux_h[i] < 24.0);
    if (hors) {
        err_de(err, "créneaux : des heures entre 0 et 24, séparées par des virgules", ge_sv_cstr(""), "");
        return GC_ERR_DOMAIN;
    }
    if (!(0.0 < o->heures && o->heures <= 24.0)) {
        err_de(err, "--heures : entre 0 et 24, exclu", ge_sv_cstr(""), "");
        return GC_ERR_DOMAIN;
    }
    for (size_t i = 0; i < o->n_creneaux; i++)
        if (o->creneaux_h[i] + o->heures > 24.0) {
            err_de(err, "un créneau dépasse minuit", ge_sv_cstr(""), "");
            return GC_ERR_DOMAIN;
        }
    const char *manque = !has_reseau ? "--reseau" : !has_jour ? "--jour" : !has_donnees ? "--donnees" : nullptr;
    if (manque) {
        err_de(err, "il manque ", ge_sv_cstr(manque), "");
        return GC_ERR_DOMAIN;
    }
    return GC_OK;
}

/* ---- Exécution ------------------------------------------------------------------------------- */
typedef struct {
    options opt;
    ge_antex atx;
    bool has_atx;
    ge_nav_store nav;
    gv_publies publies, rgp;
    gv_station *stations;
    size_t n_stations;
    ligne *lignes;
    size_t n_lignes;
    ge_ds jour, chemin, journal, texte, msg;
} etat_preuve;

static void liberer(etat_preuve *e)
{
    free(e->opt.creneaux_h);
    if (e->has_atx) ge_antex_free(&e->atx);
    ge_nav_store_free(&e->nav);
    gv_publies_free(&e->publies);
    gv_publies_free(&e->rgp);
    for (size_t i = 0; i < e->n_stations; i++) gv_station_free(&e->stations[i]);
    free(e->stations);
    for (size_t i = 0; i < e->n_lignes; i++) {
        ge_ds_free(&e->lignes[i].note);
        compte_free(&e->lignes[i].compte);
    }
    free(e->lignes);
    ge_ds_free(&e->jour);
    ge_ds_free(&e->chemin);
    ge_ds_free(&e->journal);
    ge_ds_free(&e->texte);
    ge_ds_free(&e->msg);
}

/* `lire_sinex(lire_texte(jour/nom))` dans *out. */
[[nodiscard]] static int sinex_du_jour(etat_preuve *e, const char *nom, gv_publies *out, ge_ds *err)
{
    gv_chemin_joindre(&e->chemin, ge_sv_of(e->jour.s, e->jour.len), ge_sv_cstr(nom));
    if (e->chemin.oom) return GC_ERR_NOMEM;
    ge_string t = {0};
    int rc = gv_lire_texte(e->chemin.s, &t, err);
    if (rc != GC_OK) return rc;
    rc = gv_lire_sinex(t.s ? t.s : "", t.len, out, err);
    ge_string_free(&t);
    return rc;
}

static bool est_fichier_du_jour(etat_preuve *e, const char *nom)
{
    gv_chemin_joindre(&e->chemin, ge_sv_of(e->jour.s, e->jour.len), ge_sv_cstr(nom));
    return !e->chemin.oom && gv_est_fichier(e->chemin.s);
}

[[nodiscard]] static int executer(etat_preuve *e, size_t argc, char *const *argv, ge_ds *err)
{
    options *opt = &e->opt;
    int rc = lire_options(argc, argv, opt, err);
    if (rc != GC_OK) return rc;
    const gv_reseau *reseau = gv_reseau_de(opt->reseau.p, opt->reseau.n);
    if (!reseau) {
        err_de(err, "réseau inconnu : ", opt->reseau, " (toulouse, marseille, rgp, rgp9)");
        return GC_ERR_DOMAIN;
    }
    gv_chemin_joindre(&e->jour, opt->donnees, opt->jour);
    gv_chemin_joindre(&e->chemin, opt->donnees, ge_sv_cstr("igs20.atx"));
    if (e->jour.oom || e->chemin.oom) return GC_ERR_NOMEM;
    if ((rc = gv_charger_atx(e->chemin.s, &e->atx, err)) != GC_OK) return rc;
    e->has_atx = true;
    gv_chemin_joindre(&e->chemin, ge_sv_of(e->jour.s, e->jour.len), ge_sv_cstr("nav.rnx"));
    if (e->chemin.oom) return GC_ERR_NOMEM;
    ge_string t = {0};
    if ((rc = gv_lire_texte(e->chemin.s, &t, err)) != GC_OK) return rc;
    size_t n_aj = 0;
    ge_string pe = {0};
    rc = ge_parse_rinex_nav(t.s ? t.s : "", t.len, &e->nav, &n_aj, &pe);
    ge_string_free(&t);
    if (rc == GC_ERR_DOMAIN) err_de(err, "navigation : ", sv_s(&pe), "");
    ge_string_free(&pe);
    if (rc != GC_OK) return rc;
    if (n_aj == 0) {
        err_de(err, "aucune éphéméride dans nav.rnx", ge_sv_cstr(""), "");
        return GC_ERR_DOMAIN;
    }
    if (est_fichier_du_jour(e, "epn.snx")) {
        if ((rc = sinex_du_jour(e, "epn.snx", &e->publies, err)) != GC_OK) return rc;
    }
    bool rgp = strcmp(reseau->sinex, "rgp") == 0;
    if (est_fichier_du_jour(e, "rgp.snx")) {
        if ((rc = sinex_du_jour(e, "rgp.snx", &e->rgp, err)) != GC_OK) return rc;
        for (size_t i = 0; i < e->rgp.n; i++) {
            gv_publie *x = &e->rgp.v[i];
            if (rgp || !gv_publies_get(&e->publies, x->code.s, x->code.len))
                if ((rc = gv_publies_mettre(&e->publies, x)) != GC_OK) return rc;
        }
    } else if (e->chemin.oom) {
        return GC_ERR_NOMEM;
    } else if (rgp) {
        err_de(err, "", opt->jour, " : pas de rgp.snx (le jour 2026-299 n'a pas de solution quotidienne publiée)");
        return GC_ERR_DOMAIN;
    }
    e->stations = calloc(reseau->n_stations + 1, sizeof *e->stations);
    e->lignes = calloc(reseau->n_stations + 1, sizeof *e->lignes);
    if (!e->stations || !e->lignes) return GC_ERR_NOMEM;
    for (size_t i = 0; i < reseau->n_stations; i++) {
        const char *nom = reseau->stations[i];
        rc = gv_charger_station(e->jour.s, nom, strlen(nom), &e->publies, &e->atx, &e->stations[i], err);
        if (rc != GC_OK) return rc;
        e->n_stations++;
    }
    contexte cx = {.nav = &e->nav, .actif = opt->sonde != nullptr, .journal = &e->journal};
    for (size_t i = 0; i < e->n_stations; i++) {
        e->msg.len = 0;
        ge_ds_sv(&e->msg, opt->reseau);
        ge_ds_ch(&e->msg, ' ');
        ge_ds_sv(&e->msg, opt->jour);
        ge_ds_cat(&e->msg, " : ");
        ge_ds_sv(&e->msg, sv_s(&e->stations[i].nom));
        ge_ds_cat(&e->msg, " retirée, ");
        gv_ds_u(&e->msg, e->n_stations - 1);
        ge_ds_cat(&e->msg, " stations restent\n");
        if (e->msg.oom) return GC_ERR_NOMEM;
        gv_sortie_erreur(&e->msg);
        rc = une_cible(&cx, e->stations, e->n_stations, i, opt, &e->lignes[i]);
        e->n_lignes = i + 1;
        if (rc != GC_OK) return rc;
    }
    afficher(&e->texte, opt, e->lignes, e->n_lignes);
    if (e->texte.oom) return GC_ERR_NOMEM;
    gv_sortie(&e->texte);
    if (opt->sonde) {
        e->texte.len = 0;
        ge_ds_cat(&e->texte, "cible,sod,haut_mm,plan_mm,fausse,n_sat,ferm_max_mm,ferm_rms_mm,grad_mm_km,err_rms_mm,"
                             "nd_max_mm,nd_err_mm,el_min,pire_sat,pire_el,pire_err_mm,echecs\n");
        ge_ds_catn(&e->texte, e->journal.s ? e->journal.s : "", e->journal.len);
        if (e->texte.oom) return GC_ERR_NOMEM;
        if ((rc = gv_ecrire_fichier(opt->sonde, e->texte.s, e->texte.len, err)) != GC_OK) return rc;
    }
    if (opt->json) {
        e->texte.len = 0;
        json(&e->texte, opt, e->lignes, e->n_lignes);
        if (e->texte.oom) return GC_ERR_NOMEM;
        if ((rc = gv_ecrire_fichier(opt->json, e->texte.s, e->texte.len, err)) != GC_OK) return rc;
    }
    return GC_OK;
}

int gv_preuve_lancer(size_t argc, char *const *argv)
{
    etat_preuve e = {0};
    ge_nav_store_default(&e.nav);
    ge_ds err = {0};
    int rc = executer(&e, argc, argv, &err);
    liberer(&e);
    if (rc == GC_OK) {
        ge_ds_free(&err);
        return 0;
    }
    ge_ds m = {0};
    ge_ds_cat(&m, "gnss-vrs : ");
    if (rc == GC_ERR_DOMAIN && !err.oom) ge_ds_catn(&m, err.s ? err.s : "", err.len);
    else ge_ds_cat(&m, "mémoire insuffisante");
    ge_ds_ch(&m, '\n');
    gv_sortie_erreur(&m);
    ge_ds_free(&m);
    ge_ds_free(&err);
    return 1;
}
