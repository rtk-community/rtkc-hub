/*
 * Contrôle croisé de récepteurs sur une même antenne : lecture alignée des flux, différences entre
 * récepteurs, sauts de cycle, positions, verdict. Voir cr_controle.h.
 */
#include "controle_recepteurs/cr_controle.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_classify.h"
#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_station.h"
#include "gnss_engine/ge_eph.h"
#include "gnss_engine/ge_models.h"
#include "gnss_engine/ge_sigqc.h"
#include "gnss_engine/ge_spp.h"
#include "gnss_engine/ge_stream.h"
#include "station/st_state.h"

#define CR_PAS_LECTURE 65536u
#define CR_MEME_EPOQUE_S 1e-3
#define CR_DD_CODE_GROSSIER_M 50.0
#define CR_SAUT_HORLOGE_S 1e-5
#define CR_DEG (180.0 / 3.14159265358979323846)

/* ---- Seuils ------------------------------------------------------------------------------- */
void cr_seuils_defaut(cr_seuils *s)
{
    if (!s) return;
    *s = (cr_seuils){
        .masque_deg = 15.0,
        .saut_cycles = 0.25,
        .ecart_max_s = 10.0,
        .intervalle_spp_s = 10.0,
        .instantane_s = 60.0,
        .fenetre_qc_s = 3600.0,
        .epoques_min = 600.0,
        .part_epoques_min = 0.95,
        .part_satellites_min = 0.75,
        .dd_code_rms_m = 1.5,
        .dd_phase_rms_m = 0.010,
        .ligne_code_m = 0.10,
        .ligne_phase_m = 0.005,
        .sauts_pour_mille_max = 1.0,
        .cn0_ecart_db = 5.0,
        .part_constats_max = 0.05,
        .annonce_ecart_m = 0.15,
        .spp_ecart_m = 2.0,
    };
}

typedef struct {
    const char *cle;
    size_t decalage;
    double min, max;
} cr_cle_seuil;

#define CR_S(nom, a, b) {#nom, offsetof(cr_seuils, nom), a, b}
static const cr_cle_seuil CLES[] = {
    CR_S(masque_deg, 0.0, 60.0),          CR_S(saut_cycles, 0.05, 0.49),       CR_S(ecart_max_s, 0.05, 120.0),
    CR_S(intervalle_spp_s, 0.0, 3600.0),  CR_S(instantane_s, 1.0, 86400.0),    CR_S(fenetre_qc_s, 60.0, 86400.0),
    CR_S(epoques_min, 1.0, 1e7),          CR_S(part_epoques_min, 0.0, 1.0),    CR_S(part_satellites_min, 0.0, 1.0),
    CR_S(dd_code_rms_m, 0.001, 100.0),    CR_S(dd_phase_rms_m, 0.0001, 0.1),   CR_S(ligne_code_m, 0.001, 100.0),
    CR_S(ligne_phase_m, 0.0001, 0.1),     CR_S(sauts_pour_mille_max, 0.0, 1000.0), CR_S(cn0_ecart_db, 0.1, 60.0),
    CR_S(part_constats_max, 0.0, 1.0),    CR_S(annonce_ecart_m, 0.0, 1000.0),  CR_S(spp_ecart_m, 0.0, 10000.0),
};
#undef CR_S

static bool blanc(char c) { return c == ' ' || c == '\t' || c == '\r'; }

int cr_seuils_lire(const char *texte, size_t n, cr_seuils *s, size_t *ligne_err)
{
    if (!s || (n && !texte)) return GC_ERR_NULL;
    size_t ligne = 0, pos = 0;
    if (ligne_err) *ligne_err = 0;
    if (n > CR_SEUILS_MAX_OCTETS) {
        if (ligne_err) *ligne_err = 1;
        return GC_ERR_ARG;
    }
    cr_seuils t = *s;
    while (pos < n) {
        ligne++;
        size_t fin = pos;
        while (fin < n && texte[fin] != '\n') fin++;
        size_t l = fin - pos;
        if (l > 200 || ligne > 64) goto refus;
        char buf[208];
        memcpy(buf, texte + pos, l);
        buf[l] = '\0';
        pos = fin < n ? fin + 1 : fin;
        for (size_t k = 0; k < l; k++)
            if (buf[k] == '\0') goto refus;
        char *h = strchr(buf, '#');
        if (h) *h = '\0';
        char *p = buf;
        while (blanc(*p)) p++;
        if (!*p) continue;
        char *cle = p;
        while (*p && !blanc(*p) && *p != '=') p++;
        size_t lc = (size_t)(p - cle);
        while (blanc(*p) || *p == '=') p++;
        if (!*p) goto refus;
        char *val = p;
        while (*p && !blanc(*p)) p++;
        char *reste = p;
        while (blanc(*reste)) reste++;
        if (*reste) goto refus;
        *p = '\0';
        const cr_cle_seuil *k = nullptr;
        for (size_t i = 0; i < sizeof CLES / sizeof CLES[0]; i++)
            if (strlen(CLES[i].cle) == lc && memcmp(CLES[i].cle, cle, lc) == 0) k = &CLES[i];
        if (!k) goto refus;
        char *e = nullptr;
        double v = strtod(val, &e);
        if (!e || *e || e == val || !isfinite(v) || v < k->min || v > k->max) goto refus;
        memcpy((char *)&t + k->decalage, &v, sizeof v);
    }
    *s = t;
    return GC_OK;
refus:
    if (ligne_err) *ligne_err = ligne;
    return GC_ERR_ARG;
}

/* ---- Statistiques ------------------------------------------------------------------------- */
static void stat_ajouter(cr_stats *s, const char *cle, double v)
{
    cr_stat *x = nullptr;
    for (size_t i = 0; i < s->n && !x; i++)
        if (strcmp(s->v[i].cle, cle) == 0) x = &s->v[i];
    if (!x) {
        if (s->n == CR_MAX_CLES) {
            s->debord++;
            return;
        }
        x = &s->v[s->n++];
        memset(x, 0, sizeof *x);
        snprintf(x->cle, sizeof x->cle, "%s", cle);
    }
    x->n++;
    x->s += v;
    x->s2 += v * v;
    if (fabs(v) > x->max_abs) x->max_abs = fabs(v);
}

double cr_stat_moyenne(const cr_stat *s) { return s && s->n ? s->s / (double)s->n : NAN; }
double cr_stat_rms1(const cr_stat *s) { return s && s->n ? sqrt(s->s2 / (double)s->n) : NAN; }

double cr_stat_rms(const cr_stats *s)
{
    double s2 = 0.0;
    uint64_t n = 0;
    for (size_t i = 0; s && i < s->n; i++) {
        s2 += s->v[i].s2;
        n += s->v[i].n;
    }
    return n ? sqrt(s2 / (double)n) : NAN;
}

static int cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y ? 1 : 0;
}

static double mediane(double *v, size_t n)
{
    qsort(v, n, sizeof *v, cmp_double);
    return n % 2 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

static void cle_bande(gc_sat sat, gc_signal sig, char out[8])
{
    snprintf(out, 8, "%c%u", gc_sys_letter(sat.sys), (unsigned)(sig.band % 10u));
}

static void cle_signal(gc_sat sat, gc_signal sig, char out[8])
{
    char a = sig.attr >= 0x21 && sig.attr < 0x7f ? (char)sig.attr : '?';
    snprintf(out, 8, "%c%u%c", gc_sys_letter(sat.sys), (unsigned)(sig.band % 10u), a);
}

/* ---- Lecteur d'un flux -------------------------------------------------------------------- */
typedef struct {
    cr_source src;
    cr_recepteur *r;
    ge_feeder feeder;
    gc_framer framer;
    ge_epoch pres;
    bool fin;
    ge_epoch_obs *file;
    size_t tete, n_file, cap_file;
    bool has_dernier;
    ge_epoch dernier;
    ge_signal_qc qc;
    bool qc_ouvert;
    ge_epoch qc_debut;
    bool has_spp;
    ge_epoch t_spp;
    uint8_t *tampon;
} cr_lecteur;

static void lecteur_liberer(cr_lecteur *l)
{
    ge_feeder_free(&l->feeder);
    gc_framer_free(&l->framer);
    for (size_t i = l->tete; i < l->tete + l->n_file; i++) ge_epoch_obs_free(&l->file[i]);
    free(l->file);
    ge_signal_qc_free(&l->qc);
    free(l->tampon);
    memset(l, 0, sizeof *l);
}

static void copier_texte(char *dst, const gc_rtcm_str *s)
{
    size_t k = 0;
    for (size_t i = 0; i < s->len && k + 1 < CR_TEXTE_MAX; i++) {
        unsigned char c = (unsigned char)s->s[i];
        if (c >= 0x20 && c < 0x7f && c != '"' && c != '\\') dst[k++] = (char)c;
    }
    dst[k] = '\0';
}

static void lire_station(cr_lecteur *l, cr_resultat *res, size_t idx, const uint8_t *b, size_t n)
{
    if (gc_framer_push(&l->framer, b, n) != GC_OK) return;
    gc_frame fr;
    while (gc_framer_next_frame(&l->framer, &fr) == GC_OK) {
        l->r->trames++;
        size_t off, plen;
        gc_frame_payload(fr.raw, fr.len, &off, &plen);
        const uint8_t *p = fr.raw + off;
        uint16_t mt = gc_msg_type(p, plen);
        if (mt == 1005 || mt == 1006) {
            gc_station_position sp;
            if (gc_decode_1005(p, plen, &sp) != GC_OK) continue;
            double x[3] = {sp.x, sp.y, sp.z};
            if (!isfinite(x[0]) || !isfinite(x[1]) || !isfinite(x[2])) continue;
            cr_recepteur *r = l->r;
            if (r->has_annonce) {
                double d[3];
                ge_sub(x, r->annonce, d);
                if (ge_norm(d) > 1e-3) r->changements_annonce++;
            }
            r->has_annonce = true;
            memcpy(r->annonce, x, sizeof x);
            r->station_id = sp.station_id;
            r->has_hauteur = sp.has_antenna_height;
            r->hauteur_m = sp.has_antenna_height ? sp.antenna_height : 0.0;
            r->n_annonces++;
            double nx = ge_norm(x);
            bool plausible = nx > 6.3e6 && nx < 6.4e6;
            if (plausible && (!res->has_reference || idx == 0)) {
                if (!res->has_reference || idx == 0) memcpy(res->reference, x, sizeof x);
                res->has_reference = true;
            }
        } else if (mt == 1033) {
            gc_receiver_info ri;
            if (gc_decode_1033(p, plen, &ri) != GC_OK) continue;
            l->r->has_materiel = true;
            copier_texte(l->r->recepteur, &ri.receiver);
            copier_texte(l->r->firmware, &ri.firmware);
            copier_texte(l->r->antenne, &ri.antenna);
        }
    }
    l->r->crc_faux = l->framer.crc_errors;
    l->r->octets_ecartes = l->framer.discarded;
}

static int qc_fermer(cr_lecteur *l)
{
    ge_sigqc_window w;
    int rc = ge_signal_qc_close(&l->qc, nullptr, nullptr, &w);
    l->qc_ouvert = false;
    if (rc != GC_OK) return rc;
    l->r->qc_sauts += w.slips;
    l->r->qc_phases += w.phases;
    l->r->qc_attendues += w.expected;
    l->r->qc_observees += w.observed;
    for (size_t i = 0; i < w.n_mp_rms_m; i++)
        if (isfinite(w.mp_rms_m[i].value)) stat_ajouter(&l->r->multitrajet, w.mp_rms_m[i].key, w.mp_rms_m[i].value * w.mp_rms_m[i].value);
    ge_sigqc_window_free(&w);
    return GC_OK;
}

static int spp_ajouter(cr_recepteur *r, const double p[3])
{
    if (r->n_spp == r->cap_spp) {
        size_t c = r->cap_spp ? r->cap_spp * 2 : 256;
        double *v = realloc(r->spp, c * 3 * sizeof *v);
        if (!v) return GC_ERR_NOMEM;
        r->spp = v;
        r->cap_spp = c;
    }
    memcpy(r->spp + 3 * r->n_spp++, p, 3 * sizeof *p);
    return GC_OK;
}

/* Une époque propre à un récepteur : file, contrôle qualité, position autonome. */
static int lecteur_epoque(cr_lecteur *l, cr_resultat *res, const cr_seuils *s, ge_epoch_obs *e)
{
    if (l->has_dernier && ge_epoch_diff(e->t, l->dernier) < CR_MEME_EPOQUE_S) {
        l->r->hors_ordre++;
        ge_epoch_obs_free(e);
        return GC_OK;
    }
    l->has_dernier = true;
    l->dernier = e->t;
    l->pres = e->t;
    l->r->epoques++;
    for (size_t i = 0; i < e->n_sats; i++)
        for (size_t k = 0; k < e->sats[i].n_signals; k++)
            if (e->sats[i].signals[k].slip) l->r->sauts_annonces++;
    int rc = GC_OK;
    if (l->qc_ouvert && ge_epoch_diff(e->t, l->qc_debut) >= s->fenetre_qc_s) rc = qc_fermer(l);
    if (rc != GC_OK) goto echec;
    if (!l->qc_ouvert) {
        l->qc_ouvert = true;
        l->qc_debut = e->t;
    }
    rc = ge_signal_qc_push(&l->qc, e);
    if (rc != GC_OK) goto echec;
    if (s->intervalle_spp_s > 0.0 && (!l->has_spp || ge_epoch_diff(e->t, l->t_spp) >= s->intervalle_spp_s)) {
        ge_spp_solution sol;
        int r = ge_spp_solve(e, &l->feeder.nav, res->has_reference ? res->reference : nullptr, &sol);
        if (r == GC_ERR_NOMEM) {
            rc = r;
            goto echec;
        }
        if (r == GC_OK && isfinite(sol.pos[0]) && isfinite(sol.pos[1]) && isfinite(sol.pos[2])) {
            l->has_spp = true;
            l->t_spp = e->t;
            rc = spp_ajouter(l->r, sol.pos);
            if (rc != GC_OK) goto echec;
            double nx = ge_norm(sol.pos);
            if (!res->has_reference && nx > 6.3e6 && nx < 6.4e6) {
                memcpy(res->reference, sol.pos, sizeof sol.pos);
                res->has_reference = true;
            }
        }
    }
    if (l->tete + l->n_file == l->cap_file) {
        if (l->tete) {
            memmove(l->file, l->file + l->tete, l->n_file * sizeof *l->file);
            l->tete = 0;
        }
        if (l->n_file == l->cap_file) {
            size_t c = l->cap_file ? l->cap_file * 2 : 16;
            ge_epoch_obs *v = realloc(l->file, c * sizeof *v);
            if (!v) {
                rc = GC_ERR_NOMEM;
                goto echec;
            }
            l->file = v;
            l->cap_file = c;
        }
    }
    l->file[l->tete + l->n_file++] = *e;
    return GC_OK;
echec:
    ge_epoch_obs_free(e);
    return rc;
}

/* Remplit la file jusqu'à une époque au moins, ou la fin du flux. */
static int lecteur_remplir(cr_lecteur *l, cr_resultat *res, size_t idx, const cr_seuils *s)
{
    while (l->n_file == 0 && !l->fin) {
        size_t n = l->src.lire(l->src.ctx, l->tampon, CR_PAS_LECTURE);
        if (n > CR_PAS_LECTURE) n = CR_PAS_LECTURE;
        ge_epoch_obs *v = nullptr;
        size_t nv = 0;
        int rc = GC_OK;
        if (n == 0) {
            l->fin = true;
            ge_epoch_obs e;
            while (rc == GC_OK && ge_feeder_flush(&l->feeder, &e)) rc = lecteur_epoque(l, res, s, &e);
            if (rc == GC_OK && l->qc_ouvert) rc = qc_fermer(l);
            if (rc != GC_OK) return rc;
            break;
        }
        l->r->octets += n;
        lire_station(l, res, idx, l->tampon, n);
        rc = ge_feeder_push(&l->feeder, l->tampon, n, l->pres, &v, &nv);
        l->r->msm_rejetes = l->feeder.stats.msm_rejected;
        l->r->ephemerides = l->feeder.stats.ephemerides;
        l->r->autres = l->feeder.stats.unknown;
        for (size_t i = 0; i < nv; i++) {
            if (rc == GC_OK)
                rc = lecteur_epoque(l, res, s, &v[i]);
            else
                ge_epoch_obs_free(&v[i]);
        }
        free(v);
        if (rc != GC_OK) return rc;
    }
    return GC_OK;
}

static void lecteur_retirer(cr_lecteur *l)
{
    ge_epoch_obs_free(&l->file[l->tete]);
    l->tete++;
    l->n_file--;
    if (!l->n_file) l->tete = 0;
}

/* ---- Géométrie d'une époque --------------------------------------------------------------- */
typedef struct {
    gc_sat sat;
    bool ok;
    double el_deg;
    double e[3];
    double rdot;
} cr_geo;

typedef struct {
    cr_geo *v;
    size_t n, cap;
} cr_geos;

static bool sat_eq(gc_sat a, gc_sat b) { return a.sys == b.sys && a.prn == b.prn; }

static const cr_geo *geo_de(const cr_geos *g, gc_sat sat)
{
    for (size_t i = 0; i < g->n; i++)
        if (sat_eq(g->v[i].sat, sat)) return &g->v[i];
    return nullptr;
}

static int geos_calculer(cr_geos *g, cr_lecteur *L, size_t n, const ge_epoch_obs *const *ep, const cr_resultat *res)
{
    g->n = 0;
    ge_geodetic geo = {0};
    if (res->has_reference) geo = ge_geodetic_from_ecef(res->reference);
    for (size_t r = 0; r < n; r++)
        for (size_t i = 0; i < ep[r]->n_sats; i++) {
            gc_sat sat = ep[r]->sats[i].sat;
            if (geo_de(g, sat)) continue;
            if (g->n == g->cap) {
                size_t c = g->cap ? g->cap * 2 : 64;
                cr_geo *v = realloc(g->v, c * sizeof *v);
                if (!v) return GC_ERR_NOMEM;
                g->v = v;
                g->cap = c;
            }
            cr_geo *x = &g->v[g->n++];
            memset(x, 0, sizeof *x);
            x->sat = sat;
            if (!res->has_reference) continue;
            const ge_ephemeris *eph = nullptr;
            ge_epoch tx = ge_epoch_add_secs(ep[0]->t, -0.075);
            for (size_t k = 0; k < n && !eph; k++) eph = ge_nav_store_select(&L[k].feeder.nav, sat, tx);
            if (!eph) continue;
            ge_sat_state st = ge_eph_state(eph, tx);
            if (!isfinite(st.pos[0]) || !isfinite(st.vel[0]) || ge_norm(st.pos) < 1e6) continue;
            double d[3];
            ge_sub(st.pos, res->reference, d);
            double rho = ge_norm(d);
            if (!(rho > 1e6)) continue;
            for (size_t k = 0; k < 3; k++) x->e[k] = d[k] / rho;
            x->rdot = ge_dot(x->e, st.vel);
            double az, el;
            ge_azimuth_elevation(&geo, res->reference, st.pos, &az, &el);
            x->el_deg = el * CR_DEG;
            x->ok = isfinite(x->el_deg) && isfinite(x->rdot);
        }
    return GC_OK;
}

static bool au_dessus(const cr_geos *g, gc_sat sat, double masque)
{
    const cr_geo *x = geo_de(g, sat);
    return !x || !x->ok || x->el_deg >= masque;
}

/* ---- Différences entre deux récepteurs ---------------------------------------------------- */
typedef struct {
    gc_sat sat;
    gc_signal sig;
    bool has_code, has_phase;
    double sdc, sdp, lambda, prio;
    const cr_geo *g;
} cr_item;

typedef struct {
    gc_sat sat;
    gc_signal sig;
    double sdp, lambda;
} cr_prec;

typedef struct {
    cr_item *v;
    size_t n, cap;
    double *tmp;
    size_t cap_tmp;
} cr_travail;

static int travail_place(cr_travail *w, size_t n)
{
    if (n > w->cap) {
        cr_item *v = realloc(w->v, n * sizeof *v);
        if (!v) return GC_ERR_NOMEM;
        w->v = v;
        w->cap = n;
    }
    if (n > w->cap_tmp) {
        double *t = realloc(w->tmp, n * sizeof *t);
        if (!t) return GC_ERR_NOMEM;
        w->tmp = t;
        w->cap_tmp = n;
    }
    return GC_OK;
}

static void normales(double *N, double *u, double *yy, uint64_t *nobs, const double a[3], double y)
{
    for (size_t i = 0; i < 3; i++) {
        for (size_t j = 0; j < 3; j++) N[3 * i + j] += a[i] * a[j];
        u[i] += a[i] * y;
    }
    *yy += y * y;
    (*nobs)++;
}

static void evenement(cr_paire *p, const cr_resultat *res, ge_epoch t, gc_sat sat, gc_signal sig, double cyc)
{
    if (p->n_evenements == CR_MAX_EVENEMENTS) return;
    cr_evenement *ev = &p->evenements[p->n_evenements++];
    ev->t_s = ge_epoch_diff(t, res->debut);
    gc_sat_format(sat, ev->sat, sizeof ev->sat);
    gc_signal_format(sig, ev->sig, sizeof ev->sig);
    ev->cycles = cyc;
}

static int paire_epoque(cr_paire *p, const cr_resultat *res, const cr_seuils *s, const ge_epoch_obs *ea,
                        const ge_epoch_obs *eb, const cr_geos *g, cr_travail *w)
{
    size_t total = 0;
    for (size_t i = 0; i < ea->n_sats; i++) total += ea->sats[i].n_signals;
    int rc = travail_place(w, total + 1);
    if (rc != GC_OK) return rc;
    w->n = 0;
    size_t communs = 0;
    for (size_t i = 0; i < ea->n_sats; i++) {
        const ge_sat_obs *sa = &ea->sats[i];
        const ge_sat_obs *sb = ge_epoch_obs_sat(eb, sa->sat);
        if (!sb || !au_dessus(g, sa->sat, s->masque_deg)) continue;
        communs++;
        const cr_geo *gs = geo_de(g, sa->sat);
        for (size_t k = 0; k < sa->n_signals; k++) {
            const ge_obs_signal *xa = &sa->signals[k];
            const ge_obs_signal *xb = ge_sat_obs_signal(sb, xa->sig);
            if (!xb) continue;
            if (xa->has_cnr && xb->has_cnr && isfinite(xa->cnr) && isfinite(xb->cnr)) {
                char cle[8];
                cle_bande(sa->sat, xa->sig, cle);
                stat_ajouter(&p->cn0, cle, xb->cnr - xa->cnr);
            }
            cr_item it = {.sat = sa->sat, .sig = xa->sig, .g = gs && gs->ok ? gs : nullptr};
            it.prio = it.g ? it.g->el_deg : (xa->has_cnr && xb->has_cnr ? fmin(xa->cnr, xb->cnr) : 0.0);
            if (xa->has_code && xb->has_code && isfinite(xa->code) && isfinite(xb->code) && xa->code != 0.0 &&
                xb->code != 0.0) {
                it.has_code = true;
                it.sdc = xa->code - xb->code;
            }
            double f;
            if (xa->has_phase && xb->has_phase && !xa->half_cycle && !xb->half_cycle && isfinite(xa->phase) &&
                isfinite(xb->phase) && ge_sat_obs_frequency(sa, xa->sig.band, &f) == GC_OK && f > 1e8) {
                it.has_phase = true;
                it.lambda = GC_C / f;
                it.sdp = (xa->phase - xb->phase) * it.lambda;
            }
            if (it.has_code || it.has_phase) w->v[w->n++] = it;
        }
    }
    p->epoques++;
    p->communs_somme += (double)communs;
    /* Écart d'horloge entre les deux récepteurs, puis effet de cet écart sur la distance. */
    size_t nc = 0;
    for (size_t i = 0; i < w->n; i++)
        if (w->v[i].has_code) w->tmp[nc++] = w->v[i].sdc;
    if (!nc) {
        p->has_prec = false;
        return GC_OK;
    }
    double dt = mediane(w->tmp, nc) / GC_C;
    if (fabs(dt) > p->horloge_max_s) p->horloge_max_s = fabs(dt);
    for (size_t i = 0; i < w->n; i++) {
        cr_item *it = &w->v[i];
        if (it->g) {
            double c = it->g->rdot * dt;
            it->sdc += c;
            it->sdp += c;
            p->avec_correction++;
        } else {
            p->sans_correction++;
        }
    }
    /* Doubles différences par signal (systèmes à accès par code : GLONASS écarté). */
    for (size_t i = 0; i < w->n; i++) {
        const cr_item *x = &w->v[i];
        if (x->sat.sys == GC_GLONASS) continue;
        bool premier = true;
        for (size_t j = 0; j < i; j++)
            if (w->v[j].sat.sys == x->sat.sys && gc_signal_eq(w->v[j].sig, x->sig)) premier = false;
        if (!premier) continue;
        for (int phase = 0; phase < 2; phase++) {
            const cr_item *ref = nullptr;
            for (size_t j = i; j < w->n; j++) {
                const cr_item *y = &w->v[j];
                if (y->sat.sys != x->sat.sys || !gc_signal_eq(y->sig, x->sig)) continue;
                if (phase ? !y->has_phase : !y->has_code) continue;
                if (!ref || y->prio > ref->prio) ref = y;
            }
            if (!ref) continue;
            char cle[8];
            cle_signal(x->sat, x->sig, cle);
            for (size_t j = i; j < w->n; j++) {
                const cr_item *y = &w->v[j];
                if (y == ref || y->sat.sys != x->sat.sys || !gc_signal_eq(y->sig, x->sig)) continue;
                if (phase ? !y->has_phase : !y->has_code) continue;
                double a[3] = {0.0, 0.0, 0.0};
                bool geo = y->g && ref->g;
                if (geo)
                    for (size_t k = 0; k < 3; k++) a[k] = y->g->e[k] - ref->g->e[k];
                if (!phase) {
                    double dd = y->sdc - ref->sdc;
                    if (!isfinite(dd) || fabs(dd) > CR_DD_CODE_GROSSIER_M) {
                        p->dd_code_ecartees++;
                        continue;
                    }
                    stat_ajouter(&p->dd_code, cle, dd);
                    if (geo) normales(p->nc, p->uc, &p->yyc, &p->obs_c, a, dd);
                } else {
                    double cyc = (y->sdp - ref->sdp) / y->lambda;
                    if (!isfinite(cyc) || fabs(cyc) > 1e12) continue;
                    double fr = (cyc - round(cyc)) * y->lambda;
                    stat_ajouter(&p->dd_phase, cle, fr);
                    if (geo) normales(p->np, p->up, &p->yyp, &p->obs_p, a, fr);
                }
            }
        }
    }
    /* Sauts de cycle : simples différences de phase dans le temps, part commune retirée. */
    cr_prec *prec = p->prec;
    double ecart = p->has_prec ? ge_epoch_diff(ea->t, p->t_prec) : -1.0;
    bool comparer = p->has_prec && ecart > 0.0 && ecart <= s->ecart_max_s;
    if (comparer && fabs(dt - p->dt_prec_s) > CR_SAUT_HORLOGE_S) {
        p->sauts_horloge++;
        comparer = false;
    }
    if (comparer) {
        size_t nd = 0;
        for (size_t i = 0; i < w->n; i++) {
            if (!w->v[i].has_phase) continue;
            for (size_t j = 0; j < p->n_prec; j++)
                if (sat_eq(prec[j].sat, w->v[i].sat) && gc_signal_eq(prec[j].sig, w->v[i].sig)) {
                    w->tmp[nd++] = w->v[i].sdp - prec[j].sdp;
                    break;
                }
        }
        if (nd >= 4) {
            double m = mediane(w->tmp, nd);
            for (size_t i = 0; i < w->n; i++) {
                if (!w->v[i].has_phase) continue;
                for (size_t j = 0; j < p->n_prec; j++)
                    if (sat_eq(prec[j].sat, w->v[i].sat) && gc_signal_eq(prec[j].sig, w->v[i].sig)) {
                        double r = (w->v[i].sdp - prec[j].sdp - m) / w->v[i].lambda;
                        p->tests_saut++;
                        if (!isfinite(r) || fabs(r) > s->saut_cycles) {
                            p->sauts++;
                            evenement(p, res, ea->t, w->v[i].sat, w->v[i].sig, isfinite(r) ? r : 0.0);
                        }
                        break;
                    }
            }
        }
    }
    size_t np = 0;
    for (size_t i = 0; i < w->n; i++) np += w->v[i].has_phase;
    if (np > p->cap_prec) {
        cr_prec *v = realloc(p->prec, np * sizeof *v);
        if (!v) return GC_ERR_NOMEM;
        p->prec = v;
        p->cap_prec = np;
    }
    prec = p->prec;
    p->n_prec = 0;
    for (size_t i = 0; i < w->n; i++)
        if (w->v[i].has_phase)
            prec[p->n_prec++] = (cr_prec){w->v[i].sat, w->v[i].sig, w->v[i].sdp, w->v[i].lambda};
    p->has_prec = true;
    p->t_prec = ea->t;
    p->dt_prec_s = dt;
    return GC_OK;
}

/* ---- Instantané du contrôle croisé de la Station ------------------------------------------ */
typedef struct {
    char sat[8], sys[2];
} cr_nom_sat;

static int instantane(cr_resultat *res, size_t n, const ge_epoch_obs *const *ep, const cr_geos *g)
{
    st_pipeline_status pipes[CR_MAX_RECEPTEURS];
    st_sat_view *vues[CR_MAX_RECEPTEURS] = {nullptr};
    cr_nom_sat *noms[CR_MAX_RECEPTEURS] = {nullptr};
    st_cnr *cnr[CR_MAX_RECEPTEURS] = {nullptr};
    char (*sigs[CR_MAX_RECEPTEURS])[4] = {nullptr};
    int rc = GC_OK;
    memset(pipes, 0, sizeof pipes);
    for (size_t r = 0; r < n && rc == GC_OK; r++) {
        size_t ns = ep[r]->n_sats, nsig = 0;
        for (size_t i = 0; i < ns; i++) nsig += ep[r]->sats[i].n_signals;
        vues[r] = calloc(ns + 1, sizeof *vues[r]);
        noms[r] = calloc(ns + 1, sizeof *noms[r]);
        cnr[r] = calloc(nsig + 1, sizeof *cnr[r]);
        sigs[r] = calloc(nsig + 1, sizeof *sigs[r]);
        if (!vues[r] || !noms[r] || !cnr[r] || !sigs[r]) {
            rc = GC_ERR_NOMEM;
            break;
        }
        size_t kc = 0;
        for (size_t i = 0; i < ns; i++) {
            const ge_sat_obs *so = &ep[r]->sats[i];
            gc_sat_format(so->sat, noms[r][i].sat, sizeof noms[r][i].sat);
            noms[r][i].sys[0] = gc_sys_letter(so->sat.sys);
            st_sat_view *v = &vues[r][i];
            v->sat = noms[r][i].sat;
            v->sys = noms[r][i].sys;
            const cr_geo *x = geo_de(g, so->sat);
            if (x && x->ok) {
                v->has_el = true;
                v->el = x->el_deg;
            }
            v->cnr = &cnr[r][kc];
            /* Signaux triés (BTreeMap de la Station) : insertion ordonnée. */
            for (size_t k = 0; k < so->n_signals; k++) {
                const ge_obs_signal *sg = &so->signals[k];
                if (!sg->has_cnr || !isfinite(sg->cnr)) continue;
                char nom[4];
                gc_signal_format(sg->sig, nom, sizeof nom);
                size_t at = v->n_cnr;
                while (at > 0 && strcmp(sigs[r][kc + at - 1], nom) > 0) at--;
                bool doublon = false;
                for (size_t z = 0; z < v->n_cnr; z++)
                    if (strcmp(sigs[r][kc + z], nom) == 0) doublon = true;
                if (doublon) continue;
                for (size_t z = v->n_cnr; z > at; z--) {
                    memcpy(sigs[r][kc + z], sigs[r][kc + z - 1], 4);
                    cnr[r][kc + z].cnr = cnr[r][kc + z - 1].cnr;
                }
                memcpy(sigs[r][kc + at], nom, 4);
                cnr[r][kc + at].cnr = sg->cnr;
                v->n_cnr++;
            }
            for (size_t z = 0; z < v->n_cnr; z++) cnr[r][kc + z].sig = sigs[r][kc + z];
            kc += v->n_cnr;
        }
        pipes[r].id = res->r[r].nom;
        pipes[r].antenna_group = "antenne";
        pipes[r].sky = vues[r];
        pipes[r].n_sky = ns;
    }
    if (rc == GC_OK) {
        st_finding *f = nullptr;
        size_t nf = 0;
        if (!st_crosscheck(pipes, n, &f, &nf)) {
            rc = GC_ERR_NOMEM;
        } else {
            res->instantanes++;
            bool meme[CR_MAX_RECEPTEURS] = {false}, bande[CR_MAX_RECEPTEURS] = {false},
                 manq[CR_MAX_RECEPTEURS] = {false};
            for (size_t k = 0; k < nf; k++)
                for (size_t r = 0; r < n; r++) {
                    if (strcmp(f[k].pipeline, res->r[r].nom) != 0) continue;
                    if (strcmp(f[k].kind, "same_receiver") == 0) meme[r] = true;
                    if (strcmp(f[k].kind, "weak_band") == 0) bande[r] = true;
                    if (strcmp(f[k].kind, "missing_satellites") == 0) manq[r] = true;
                }
            for (size_t r = 0; r < n; r++) {
                res->r[r].constat_meme += meme[r];
                res->r[r].constat_bande += bande[r];
                res->r[r].constat_manquants += manq[r];
            }
            st_findings_free(f, nf);
        }
    }
    for (size_t r = 0; r < n; r++) {
        free(vues[r]);
        free(noms[r]);
        free(cnr[r]);
        free(sigs[r]);
    }
    return rc;
}

/* ---- Époque commune ----------------------------------------------------------------------- */
static void satellites(cr_resultat *res, const cr_seuils *s, size_t n, const ge_epoch_obs *const *ep, const cr_geos *g)
{
    for (size_t r = 0; r < n; r++) {
        cr_recepteur *x = &res->r[r];
        bool systemes[8] = {false};
        size_t vus = 0;
        for (size_t i = 0; i < ep[r]->n_sats; i++) {
            gc_sat sat = ep[r]->sats[i].sat;
            if ((unsigned)sat.sys < 8) systemes[sat.sys] = true;
            if (!au_dessus(g, sat, s->masque_deg)) continue;
            vus++;
            if ((unsigned)sat.sys < 8) x->sats_systeme[sat.sys]++;
        }
        x->sats_somme += (double)vus;
        /* Satellites vus par les autres, dans les systèmes que ce récepteur suit. */
        for (size_t i = 0; i < g->n; i++) {
            gc_sat sat = g->v[i].sat;
            if ((unsigned)sat.sys >= 8 || !systemes[sat.sys] || !au_dessus(g, sat, s->masque_deg)) continue;
            bool autre = false;
            for (size_t o = 0; o < n && !autre; o++)
                if (o != r && ge_epoch_obs_sat(ep[o], sat)) autre = true;
            if (!autre) continue;
            x->vus_des_autres += 1.0;
            if (ge_epoch_obs_sat(ep[r], sat)) x->vus_aussi += 1.0;
        }
    }
}

static int commune(cr_resultat *res, const cr_seuils *s, cr_lecteur *L, size_t n, cr_geos *g, cr_travail *w,
                   bool *has_inst, ge_epoch *t_inst)
{
    const ge_epoch_obs *ep[CR_MAX_RECEPTEURS];
    for (size_t r = 0; r < n; r++) ep[r] = &L[r].file[L[r].tete];
    if (!res->has_debut) {
        res->has_debut = true;
        res->debut = ep[0]->t;
    }
    res->fin = ep[0]->t;
    res->epoques_communes++;
    for (size_t r = 0; r < n; r++) res->r[r].epoques_communes++;
    int rc = geos_calculer(g, L, n, ep, res);
    if (rc != GC_OK) return rc;
    satellites(res, s, n, ep, g);
    for (size_t k = 0; k < res->n_paires && rc == GC_OK; k++)
        rc = paire_epoque(&res->p[k], res, s, ep[res->p[k].a], ep[res->p[k].b], g, w);
    if (rc == GC_OK && (!*has_inst || ge_epoch_diff(ep[0]->t, *t_inst) >= s->instantane_s)) {
        *has_inst = true;
        *t_inst = ep[0]->t;
        rc = instantane(res, n, ep, g);
    }
    return rc;
}

void cr_resultat_liberer(cr_resultat *r)
{
    if (!r) return;
    for (size_t i = 0; i < CR_MAX_RECEPTEURS; i++) free(r->r[i].spp);
    for (size_t i = 0; i < CR_MAX_PAIRES; i++) free(r->p[i].prec);
    memset(r, 0, sizeof *r);
}

int cr_analyser(const cr_source *src, size_t n, ge_epoch date, const cr_seuils *s, cr_resultat *out)
{
    if (!src || !s || !out) return GC_ERR_NULL;
    memset(out, 0, sizeof *out);
    if (n < CR_MIN_RECEPTEURS || n > CR_MAX_RECEPTEURS) return GC_ERR_ARG;
    for (size_t i = 0; i < n; i++)
        if (!src[i].lire) return GC_ERR_NULL;
    cr_lecteur L[CR_MAX_RECEPTEURS];
    memset(L, 0, sizeof L);
    out->n = n;
    int rc = GC_OK;
    for (size_t i = 0; i < n; i++) {
        snprintf(out->r[i].nom, sizeof out->r[i].nom, "%s", src[i].nom ? src[i].nom : "?");
        L[i].src = src[i];
        L[i].r = &out->r[i];
        L[i].pres = date;
        ge_feeder_new(&L[i].feeder);
        gc_framer_init(&L[i].framer);
        ge_signal_qc_init(&L[i].qc);
        L[i].tampon = malloc(CR_PAS_LECTURE);
        if (!L[i].tampon) rc = GC_ERR_NOMEM;
    }
    for (size_t a = 0; a < n; a++)
        for (size_t b = a + 1; b < n; b++) {
            out->p[out->n_paires].a = a;
            out->p[out->n_paires].b = b;
            out->n_paires++;
        }
    cr_geos g = {0};
    cr_travail w = {0};
    bool has_inst = false;
    ge_epoch t_inst = {0, 0.0};
    while (rc == GC_OK) {
        bool vide = false;
        for (size_t i = 0; i < n && rc == GC_OK; i++) {
            rc = lecteur_remplir(&L[i], out, i, s);
            if (L[i].n_file == 0) vide = true;
        }
        if (rc != GC_OK || vide) break;
        ge_epoch tmax = L[0].file[L[0].tete].t;
        for (size_t i = 1; i < n; i++)
            if (ge_epoch_diff(L[i].file[L[i].tete].t, tmax) > 0.0) tmax = L[i].file[L[i].tete].t;
        bool tous = true;
        for (size_t i = 0; i < n; i++)
            if (ge_epoch_diff(tmax, L[i].file[L[i].tete].t) >= CR_MEME_EPOQUE_S) tous = false;
        if (tous) {
            rc = commune(out, s, L, n, &g, &w, &has_inst, &t_inst);
            for (size_t i = 0; i < n; i++) lecteur_retirer(&L[i]);
        } else {
            for (size_t i = 0; i < n; i++)
                if (ge_epoch_diff(tmax, L[i].file[L[i].tete].t) >= CR_MEME_EPOQUE_S) lecteur_retirer(&L[i]);
        }
    }
    /* Le reste des flux (sans contrepartie) est lu pour les compteurs. */
    for (size_t i = 0; i < n && rc == GC_OK; i++) {
        while (rc == GC_OK && (L[i].n_file || !L[i].fin)) {
            while (L[i].n_file) lecteur_retirer(&L[i]);
            rc = lecteur_remplir(&L[i], out, i, s);
        }
    }
    for (size_t i = 0; i < n; i++) {
        cr_recepteur *r = &out->r[i];
        if (rc == GC_OK && r->n_spp) {
            double *v = malloc(r->n_spp * sizeof *v);
            if (!v) {
                rc = GC_ERR_NOMEM;
            } else {
                for (size_t k = 0; k < 3; k++) {
                    for (size_t j = 0; j < r->n_spp; j++) v[j] = r->spp[3 * j + k];
                    r->spp_mediane[k] = mediane(v, r->n_spp);
                }
                r->has_spp_mediane = true;
                free(v);
            }
        }
        lecteur_liberer(&L[i]);
    }
    free(g.v);
    free(w.v);
    free(w.tmp);
    if (rc != GC_OK) cr_resultat_liberer(out);
    return rc;
}

/* ---- Ligne de base ------------------------------------------------------------------------ */
static bool inverse3(const double *m, double *inv)
{
    double a = m[0], b = m[1], c = m[2], d = m[3], e = m[4], f = m[5], g = m[6], h = m[7], i = m[8];
    double A = e * i - f * h, B = -(d * i - f * g), C = d * h - e * g;
    double det = a * A + b * B + c * C;
    double tr = fabs(a) + fabs(e) + fabs(i);
    if (!isfinite(det) || tr <= 0.0 || fabs(det) < 1e-12 * tr * tr * tr) return false;
    inv[0] = A / det;
    inv[1] = -(b * i - c * h) / det;
    inv[2] = (b * f - c * e) / det;
    inv[3] = B / det;
    inv[4] = (a * i - c * g) / det;
    inv[5] = -(a * f - c * d) / det;
    inv[6] = C / det;
    inv[7] = -(a * h - b * g) / det;
    inv[8] = (a * e - b * d) / det;
    return true;
}

static bool ligne(const double *N, const double *u, double yy, uint64_t nobs, const double ref[3], double enu[3],
                  double sigma[3])
{
    double inv[9];
    if (nobs < 4 || !ref || !inverse3(N, inv)) return false;
    double b[3];
    for (size_t i = 0; i < 3; i++) b[i] = inv[3 * i] * u[0] + inv[3 * i + 1] * u[1] + inv[3 * i + 2] * u[2];
    double rss = yy - (b[0] * u[0] + b[1] * u[1] + b[2] * u[2]);
    double s0 = rss > 0.0 ? rss / (double)(nobs - 3) : 0.0;
    ge_geodetic geo = ge_geodetic_from_ecef(ref);
    double ax[3][3];
    ge_geodetic_enu_axes(&geo, ax[0], ax[1], ax[2]);
    for (size_t k = 0; k < 3; k++) {
        enu[k] = ge_dot(ax[k], b);
        double v = 0.0;
        for (size_t i = 0; i < 3; i++)
            for (size_t j = 0; j < 3; j++) v += ax[k][i] * inv[3 * i + j] * ax[k][j];
        sigma[k] = sqrt(fmax(v * s0, 0.0));
    }
    return isfinite(enu[0]) && isfinite(enu[1]) && isfinite(enu[2]);
}

bool cr_ligne_code(const cr_paire *p, const double ref[3], double enu[3], double sigma[3])
{
    return p && ligne(p->nc, p->uc, p->yyc, p->obs_c, ref, enu, sigma);
}

bool cr_ligne_phase(const cr_paire *p, const double ref[3], double enu[3], double sigma[3])
{
    return p && ligne(p->np, p->up, p->yyp, p->obs_p, ref, enu, sigma);
}

/* ---- Verdict ------------------------------------------------------------------------------ */
static int critere(cr_verdict *v, const char *quoi, const char *qui, double valeur, double seuil, bool superieur,
                   bool requis)
{
    if (v->n == v->cap) {
        size_t c = v->cap ? v->cap * 2 : 32;
        cr_critere *x = realloc(v->c, c * sizeof *x);
        if (!x) return GC_ERR_NOMEM;
        v->c = x;
        v->cap = c;
    }
    cr_critere *c = &v->c[v->n++];
    memset(c, 0, sizeof *c);
    snprintf(c->quoi, sizeof c->quoi, "%s", quoi);
    snprintf(c->qui, sizeof c->qui, "%s", qui);
    c->valeur = valeur;
    c->seuil = seuil;
    c->superieur = superieur;
    c->requis = requis;
    c->evalue = isfinite(valeur);
    c->ok = c->evalue ? (superieur ? valeur <= seuil : valeur >= seuil) : !requis;
    if (!c->ok) v->conforme = false;
    return GC_OK;
}

void cr_verdict_liberer(cr_verdict *v)
{
    if (!v) return;
    free(v->c);
    memset(v, 0, sizeof *v);
}

static double distance(const double a[3], const double b[3])
{
    double d[3];
    ge_sub(a, b, d);
    return ge_norm(d);
}

int cr_conclure(const cr_resultat *r, const cr_seuils *s, cr_verdict *v)
{
    if (!r || !s || !v) return GC_ERR_NULL;
    memset(v, 0, sizeof *v);
    v->conforme = true;
    int rc = critere(v, "epoques_communes", "tous", (double)r->epoques_communes, s->epoques_min, false, true);
    v->conclu = rc == GC_OK && v->c[0].ok;
    double inst = (double)(r->instantanes ? r->instantanes : 1);
    for (size_t i = 0; i < r->n && rc == GC_OK; i++) {
        const cr_recepteur *x = &r->r[i];
        double pe = x->epoques ? (double)x->epoques_communes / (double)x->epoques : NAN;
        rc = critere(v, "part_epoques", x->nom, pe, s->part_epoques_min, false, true);
        double ps = x->vus_des_autres > 0.0 ? x->vus_aussi / x->vus_des_autres : 1.0;
        if (rc == GC_OK) rc = critere(v, "part_satellites", x->nom, ps, s->part_satellites_min, false, true);
        if (rc == GC_OK) rc = critere(v, "constats_meme_recepteur", x->nom, (double)x->constat_meme / inst, s->part_constats_max, true, true);
        if (rc == GC_OK) rc = critere(v, "constats_bande_affaiblie", x->nom, (double)x->constat_bande / inst, s->part_constats_max, true, true);
        if (rc == GC_OK)
            rc = critere(v, "constats_satellites_manquants", x->nom, (double)x->constat_manquants / inst, s->part_constats_max, true, true);
    }
    for (size_t k = 0; k < r->n_paires && rc == GC_OK; k++) {
        const cr_paire *p = &r->p[k];
        char qui[160];
        snprintf(qui, sizeof qui, "%s / %s", r->r[p->a].nom, r->r[p->b].nom);
        rc = critere(v, "dd_code_rms_m", qui, cr_stat_rms(&p->dd_code), s->dd_code_rms_m, true, true);
        if (rc == GC_OK) rc = critere(v, "dd_phase_rms_m", qui, cr_stat_rms(&p->dd_phase), s->dd_phase_rms_m, true, true);
        double enu[3], sig[3];
        double lc = r->has_reference && cr_ligne_code(p, r->reference, enu, sig) ? ge_norm(enu) : NAN;
        if (rc == GC_OK) rc = critere(v, "ligne_code_m", qui, lc, s->ligne_code_m, true, true);
        double lp = r->has_reference && cr_ligne_phase(p, r->reference, enu, sig) ? ge_norm(enu) : NAN;
        if (rc == GC_OK) rc = critere(v, "ligne_phase_m", qui, lp, s->ligne_phase_m, true, true);
        double spm = p->tests_saut ? 1000.0 * (double)p->sauts / (double)p->tests_saut : NAN;
        if (rc == GC_OK) rc = critere(v, "sauts_pour_mille", qui, spm, s->sauts_pour_mille_max, true, true);
        double pire = 0.0;
        bool une = false;
        for (size_t i = 0; i < p->cn0.n; i++) {
            if (p->cn0.v[i].n < 30) continue;
            une = true;
            double m = fabs(cr_stat_moyenne(&p->cn0.v[i]));
            if (m > pire) pire = m;
        }
        if (rc == GC_OK) rc = critere(v, "cn0_ecart_db", qui, une ? pire : NAN, s->cn0_ecart_db, true, true);
        const cr_recepteur *a = &r->r[p->a], *b = &r->r[p->b];
        if (rc == GC_OK)
            rc = critere(v, "annonce_ecart_m", qui, a->has_annonce && b->has_annonce ? distance(a->annonce, b->annonce) : NAN,
                         s->annonce_ecart_m, true, false);
        if (rc == GC_OK)
            rc = critere(v, "spp_ecart_m", qui,
                         a->has_spp_mediane && b->has_spp_mediane ? distance(a->spp_mediane, b->spp_mediane) : NAN,
                         s->spp_ecart_m, true, false);
    }
    if (rc != GC_OK) cr_verdict_liberer(v);
    return rc;
}

size_t cr_lire_memoire(void *ctx, uint8_t *tampon, size_t cap)
{
    cr_memoire *m = ctx;
    if (!m || !tampon || m->pos >= m->n) return 0;
    size_t k = m->n - m->pos;
    if (k > cap) k = cap;
    if (m->pas && k > m->pas) k = m->pas;
    memcpy(tampon, m->b + m->pos, k);
    m->pos += k;
    return k;
}
