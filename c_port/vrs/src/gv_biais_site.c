/* Biais connu du site d'une station témoin : port de crates/gnss-vrs/src/biais_site.rs. */
#include "gnss_vrs/gv_biais_site.h"

#include <math.h>
#include <stdckdint.h>
#include <stdlib.h>
#include <string.h>

#include "../../engine/src/ge_rsx.h"
#include "../../engine/src/ge_text.h"
#include "gnss_codec/gc_rs.h"

void gv_reglages_site_default(gv_reglages_site *r)
{
    if (!r) return;
    *r = (gv_reglages_site){.jours = 7,
                            .min_jours = 3,
                            .min_epoques = 240,
                            .case_az_deg = 15.0,
                            .case_el_deg = 5.0,
                            .min_case = 20,
                            .max_plan_m = 0.02,
                            .max_haut_m = 0.04,
                            .saut_plan_m = 0.015,
                            .saut_haut_m = 0.02};
}

void gv_jour_site_free(gv_jour_site *j)
{
    if (!j) return;
    free(j->carte);
    j->carte = nullptr;
    j->n_carte = 0;
}

void gv_jours_free(gv_jour_site *v, size_t n)
{
    if (!v) return;
    for (size_t i = 0; i < n; i++) gv_jour_site_free(&v[i]);
    free(v);
}

void gv_fermeture_free(gv_fermeture *f)
{
    if (!f) return;
    gv_jour_site_free(&f->jour);
    ge_string_free(&f->changement);
}

bool gv_etat_site_connu(const gv_etat_site *e) { return e && e->kind == GV_SITE_CONNU; }

static int case_cmp(gv_case a, gv_case b)
{
    if (a.az != b.az) return a.az < b.az ? -1 : 1;
    if (a.el != b.el) return a.el < b.el ? -1 : 1;
    return 0;
}

static int32_t as_i32(double x)
{
    if (isnan(x)) return 0;
    if (x <= -2147483648.0) return INT32_MIN;
    if (x >= 2147483647.0) return INT32_MAX;
    return (int32_t)x;
}

static int cmp_f64(const void *x, const void *y) { return gc_total_cmp(*(const double *)x, *(const double *)y); }

static bool mediane(double *v, size_t n, double *out)
{
    if (n == 0) return false;
    qsort(v, n, sizeof *v, cmp_f64);
    *out = n % 2 == 1 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
    return true;
}

/* GC_OK, GC_NONE (vide), GC_ERR_NOMEM. */
static int mediane_enu(const double (*v)[3], size_t n, double out[3])
{
    if (n == 0) return GC_NONE;
    double *c = malloc(n * sizeof *c);
    if (!c) return GC_ERR_NOMEM;
    for (int i = 0; i < 3; i++) {
        for (size_t k = 0; k < n; k++) c[k] = v[k][i];
        (void)mediane(c, n, &out[i]);
    }
    free(c);
    return GC_OK;
}

/* ---- Textes ------------------------------------------------------------------------------------ */
int64_t gv_jour_de(ge_epoch t) { return gc_div_euclid(gc_wrap_add(t.sec, GE_GPS_EPOCH_UNIX), GE_DAY_S); }

static void ds_aaaa_jjj(ge_ds *d, int64_t jour)
{
    int64_t a;
    uint32_t m, j;
    ge_civil_from_days(jour, &a, &m, &j);
    ge_ds_int(d, a, 0, false);
    ge_ds_ch(d, '-');
    ge_ds_int(d, gc_wrap_add(gc_wrap_sub(jour, ge_days_from_civil(a, 1, 1)), 1), 3, true);
}

static int ds_give(ge_ds *d, ge_string *out)
{
    if (d->oom) {
        ge_ds_free(d);
        return GC_ERR_NOMEM;
    }
    out->s = d->s;
    out->len = d->len;
    return GC_OK;
}

int gv_aaaa_jjj(int64_t jour, ge_string *out)
{
    if (!out) return GC_ERR_NULL;
    *out = (ge_string){0};
    ge_ds d = {0};
    ds_aaaa_jjj(&d, jour);
    return ds_give(&d, out);
}

/* `{:+.p}` : signe « + » devant tout ce qui n'est ni négatif ni NaN. */
static void ds_plus(ge_ds *d, double v, int prec)
{
    char b[512];
    size_t n = gc_fmt_fixed(b, sizeof b, v, prec, 0, false);
    if (n >= sizeof b) n = sizeof b - 1;
    if (!isnan(v) && b[0] != '-') ge_ds_ch(d, '+');
    ge_ds_catn(d, b, n);
}

int gv_etat_site_texte(const gv_etat_site *e, ge_string *out)
{
    if (!e || !out) return GC_ERR_NULL;
    *out = (ge_string){0};
    ge_ds d = {0};
    switch (e->kind) {
    case GV_SITE_CONNU:
        ge_ds_cat(&d, "biais connu du site : ");
        ds_plus(&d, e->enu_m[2] * 1e3, 0);
        ge_ds_cat(&d, " mm en hauteur, ");
        ge_ds_fixed(&d, hypot(e->enu_m[0], e->enu_m[1]) * 1e3, 0, 0);
        ge_ds_cat(&d, " mm en plan (médiane de ");
        ge_ds_uint(&d, e->jours, 0, false);
        ge_ds_cat(&d, " jours, du ");
        ds_aaaa_jjj(&d, e->premier);
        ge_ds_cat(&d, " au ");
        ds_aaaa_jjj(&d, e->dernier);
        ge_ds_cat(&d, ", carte de ");
        ge_ds_uint(&d, e->cases, 0, false);
        ge_ds_cat(&d, " directions), retiré de la mesure du témoin");
        break;
    case GV_SITE_APPRENTISSAGE:
        ge_ds_cat(&d, "biais du site en apprentissage (");
        ge_ds_uint(&d, e->jours, 0, false);
        ge_ds_cat(&d, " jour(s) appris sur ");
        ge_ds_uint(&d, e->requis, 0, false);
        ge_ds_cat(&d, ") : rien n'est retiré");
        break;
    case GV_SITE_TROP_GRAND:
        ge_ds_cat(&d, "biais du site trop grand pour être retiré (");
        ds_plus(&d, e->enu_m[2] * 1e3, 0);
        ge_ds_cat(&d, " mm en hauteur, ");
        ge_ds_fixed(&d, hypot(e->enu_m[0], e->enu_m[1]) * 1e3, 0, 0);
        ge_ds_cat(&d, " mm en plan) : à vérifier sur place");
        break;
    }
    return ds_give(&d, out);
}

int gv_lire_jour(const char *s, size_t n, int64_t *jour)
{
    if (!jour || (!s && n)) return GC_ERR_NULL;
    ge_sv t = ge_sv_trim(ge_sv_of(s ? s : "", s ? n : 0));
    size_t k = 0;
    while (k < t.n && t.p[k] != '-') k++;
    if (k >= t.n) return GC_NONE;
    int64_t a, j;
    if (!ge_parse_int(ge_sv_of(t.p, k), INT64_MIN, INT64_MAX, &a)) return GC_NONE;
    if (!ge_parse_int(ge_sv_of(t.p + k + 1, t.n - k - 1), INT64_MIN, INT64_MAX, &j)) return GC_NONE;
    if (j < 1 || j > 366) return GC_NONE;
    *jour = gc_wrap_sub(gc_wrap_add(ge_days_from_civil(a, 1, 1), j), 1);
    return GC_OK;
}

/* ---- Le calage --------------------------------------------------------------------------------- */
typedef struct {
    gv_case c;
    double s;
    size_t n;
} acc_t;

struct gv_biais_site {
    gv_reglages_site reglages;
    gv_jour_site *hist;
    size_t n_hist, cap_hist;
    gv_case *carte_c;
    double *carte_v;
    size_t n_carte;
    gv_etat_site etat;
    bool has_jour;
    int64_t jour;
    double (*brut)[3];
    size_t n_brut, cap_brut;
    double (*reste)[3];
    size_t n_reste, cap_reste;
    acc_t *cases;
    size_t n_cases, cap_cases;
};

static bool grow(void **p, size_t *cap, size_t need, size_t elem)
{
    if (need <= *cap) return true;
    size_t nc = *cap ? *cap : 8;
    while (nc < need)
        if (ckd_mul(&nc, nc, (size_t)2)) return false;
    size_t bytes;
    if (ckd_mul(&bytes, nc, elem)) return false;
    void *q = realloc(*p, bytes);
    if (!q) return false;
    *p = q;
    *cap = nc;
    return true;
}

static int jour_copy(gv_jour_site *dst, const gv_jour_site *src)
{
    *dst = *src;
    dst->carte = malloc((src->n_carte ? src->n_carte : 1) * sizeof *dst->carte);
    if (!dst->carte) return GC_ERR_NOMEM;
    if (src->n_carte) memcpy(dst->carte, src->carte, src->n_carte * sizeof *dst->carte);
    return GC_OK;
}

/* sort_by_key(jour), stable (insertion). */
static void hist_sort(gv_jour_site *v, size_t n)
{
    for (size_t i = 1; i < n; i++) {
        gv_jour_site x = v[i];
        size_t j = i;
        while (j > 0 && v[j - 1].jour > x.jour) {
            v[j] = v[j - 1];
            j--;
        }
        v[j] = x;
    }
}

static size_t max1(size_t x) { return x > 1 ? x : 1; }

/* `apprendre`. */
static int apprendre(gv_biais_site *b)
{
    const gv_reglages_site *r = &b->reglages;
    size_t na = 0;
    for (size_t i = 0; i < b->n_hist; i++) na += b->hist[i].appris;
    size_t keep = max1(r->jours);
    size_t skip = na > keep ? na - keep : 0;
    const gv_jour_site **rec = malloc((na ? na : 1) * sizeof *rec);
    if (!rec) return GC_ERR_NOMEM;
    size_t nr = 0, seen = 0;
    for (size_t i = 0; i < b->n_hist; i++)
        if (b->hist[i].appris && seen++ >= skip) rec[nr++] = &b->hist[i];
    b->n_carte = 0;
    int rc = GC_OK;
    if (nr < max1(r->min_jours)) {
        b->etat = (gv_etat_site){.kind = GV_SITE_APPRENTISSAGE, .jours = nr, .requis = max1(r->min_jours)};
        goto fin;
    }
    double (*v)[3] = malloc(nr * sizeof *v);
    if (!v) {
        rc = GC_ERR_NOMEM;
        goto fin;
    }
    for (size_t i = 0; i < nr; i++) memcpy(v[i], rec[i]->enu_m, sizeof v[i]);
    double enu[3];
    rc = mediane_enu((const double (*)[3])v, nr, enu);
    free(v);
    if (rc != GC_OK) {
        if (rc == GC_NONE) rc = GC_OK;
        goto fin;
    }
    if (hypot(enu[0], enu[1]) > r->max_plan_m || fabs(enu[2]) > r->max_haut_m) {
        b->etat = (gv_etat_site){.kind = GV_SITE_TROP_GRAND, .enu_m = {enu[0], enu[1], enu[2]}};
        goto fin;
    }
    /* par_case : (case, ordre, valeur), trié par case puis ordre d'arrivée. */
    size_t tot = 0;
    for (size_t i = 0; i < nr; i++) tot += rec[i]->n_carte;
    acc_t *pc = malloc((tot ? tot : 1) * sizeof *pc);
    double *tmp = malloc((tot ? tot : 1) * sizeof *tmp);
    gv_case *cc = malloc((tot ? tot : 1) * sizeof *cc);
    double *cv = malloc((tot ? tot : 1) * sizeof *cv);
    if (!pc || !tmp || !cc || !cv) {
        free(pc);
        free(tmp);
        free(cc);
        free(cv);
        rc = GC_ERR_NOMEM;
        goto fin;
    }
    size_t np = 0;
    for (size_t i = 0; i < nr; i++)
        for (size_t k = 0; k < rec[i]->n_carte; k++)
            if (rec[i]->carte[k].n >= r->min_case) {
                pc[np] = (acc_t){rec[i]->carte[k].c, rec[i]->carte[k].m, np};
                np++;
            }
    /* tri stable par case (l'ordre d'arrivée est dans n). */
    for (size_t i = 1; i < np; i++) {
        acc_t x = pc[i];
        size_t j = i;
        while (j > 0 && case_cmp(pc[j - 1].c, x.c) > 0) {
            pc[j] = pc[j - 1];
            j--;
        }
        pc[j] = x;
    }
    size_t nc = 0;
    for (size_t a = 0; a < np;) {
        size_t z = a;
        while (z < np && case_cmp(pc[z].c, pc[a].c) == 0) z++;
        if (z - a >= 2) {
            for (size_t q = a; q < z; q++) tmp[q - a] = pc[q].s;
            double m;
            if (mediane(tmp, z - a, &m)) {
                cc[nc] = pc[a].c;
                cv[nc] = m;
                nc++;
            }
        }
        a = z;
    }
    free(pc);
    free(tmp);
    free(b->carte_c);
    free(b->carte_v);
    b->carte_c = cc;
    b->carte_v = cv;
    b->n_carte = nc;
    b->etat = (gv_etat_site){.kind = GV_SITE_CONNU,
                             .enu_m = {enu[0], enu[1], enu[2]},
                             .cases = nc,
                             .jours = nr,
                             .premier = rec[0]->jour,
                             .dernier = rec[nr - 1]->jour};
fin:
    free(rec);
    return rc;
}

int gv_biais_site_new(const gv_reglages_site *r, const gv_jour_site *historique, size_t n, gv_biais_site **out)
{
    if (!r || !out || (!historique && n)) return GC_ERR_NULL;
    *out = nullptr;
    gv_biais_site *b = calloc(1, sizeof *b);
    if (!b) return GC_ERR_NOMEM;
    b->reglages = *r;
    if (!grow((void **)&b->hist, &b->cap_hist, n ? n : 1, sizeof *b->hist)) {
        free(b);
        return GC_ERR_NOMEM;
    }
    for (size_t i = 0; i < n; i++) {
        if (jour_copy(&b->hist[i], &historique[i]) != GC_OK) {
            b->n_hist = i;
            gv_biais_site_free(b);
            return GC_ERR_NOMEM;
        }
        b->n_hist = i + 1;
    }
    hist_sort(b->hist, b->n_hist);
    /* dedup_by_key(jour) : garde le premier de chaque suite. */
    size_t w = 0;
    for (size_t i = 0; i < b->n_hist; i++) {
        if (w > 0 && b->hist[w - 1].jour == b->hist[i].jour)
            gv_jour_site_free(&b->hist[i]);
        else
            b->hist[w++] = b->hist[i];
    }
    b->n_hist = w;
    b->etat = (gv_etat_site){.kind = GV_SITE_APPRENTISSAGE, .jours = 0, .requis = max1(r->min_jours)};
    if (apprendre(b) != GC_OK) {
        gv_biais_site_free(b);
        return GC_ERR_NOMEM;
    }
    *out = b;
    return GC_OK;
}

void gv_biais_site_free(gv_biais_site *b)
{
    if (!b) return;
    for (size_t i = 0; i < b->n_hist; i++) gv_jour_site_free(&b->hist[i]);
    free(b->hist);
    free(b->carte_c);
    free(b->carte_v);
    free(b->brut);
    free(b->reste);
    free(b->cases);
    free(b);
}

gv_etat_site gv_biais_site_etat(const gv_biais_site *b) { return b->etat; }
const gv_reglages_site *gv_biais_site_reglages(const gv_biais_site *b) { return b ? &b->reglages : nullptr; }

const gv_jour_site *gv_biais_site_historique(const gv_biais_site *b, size_t *n)
{
    *n = b->n_hist;
    return b->hist;
}

gv_case gv_biais_site_case(const gv_biais_site *b, double az_deg, double el_deg)
{
    const gv_reglages_site *r = &b->reglages;
    return (gv_case){as_i32(floor(ge_rem_euclid_f(az_deg, 360.0) / fmax(r->case_az_deg, 1.0))),
                     as_i32(floor(el_deg / fmax(r->case_el_deg, 1.0)))};
}

double gv_biais_site_corriger(const gv_biais_site *b, const gv_mesure_site *m)
{
    if (b->etat.kind != GV_SITE_CONNU) return m->e_m;
    gv_case c = gv_biais_site_case(b, m->az_deg, m->el_deg);
    double v = 0.0;
    for (size_t i = 0; i < b->n_carte; i++)
        if (case_cmp(b->carte_c[i], c) == 0) {
            v = b->carte_v[i];
            break;
        }
    return m->e_m - v;
}

/* `cases.entry(c).or_insert((0, 0))` (tableau trié). */
static acc_t *case_entry(gv_biais_site *b, gv_case c)
{
    size_t lo = 0, hi = b->n_cases;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (case_cmp(b->cases[mid].c, c) < 0)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo < b->n_cases && case_cmp(b->cases[lo].c, c) == 0) return &b->cases[lo];
    if (!grow((void **)&b->cases, &b->cap_cases, b->n_cases + 1, sizeof *b->cases)) return nullptr;
    memmove(&b->cases[lo + 1], &b->cases[lo], (b->n_cases - lo) * sizeof *b->cases);
    b->n_cases++;
    b->cases[lo] = (acc_t){c, 0.0, 0};
    return &b->cases[lo];
}

int gv_biais_site_fermer(gv_biais_site *b, bool *has, gv_fermeture *f)
{
    if (!b || !has || !f) return GC_ERR_NULL;
    *has = false;
    memset(f, 0, sizeof *f);
    if (!b->has_jour) return GC_OK;
    int64_t jour = b->jour;
    b->has_jour = false;
    size_t nb = b->n_brut, nre = b->n_reste;
    double (*brut)[3] = b->brut, (*reste)[3] = b->reste;
    acc_t *cases = b->cases;
    size_t ncas = b->n_cases;
    b->brut = nullptr;
    b->reste = nullptr;
    b->cases = nullptr;
    b->n_brut = b->cap_brut = b->n_reste = b->cap_reste = b->n_cases = b->cap_cases = 0;
    const gv_reglages_site *r = &b->reglages;
    int rc = GC_OK;
    gv_jour_site j = {0};
    if (nb < max1(r->min_epoques)) goto fin;
    double enu[3];
    rc = mediane_enu((const double (*)[3])brut, nb, enu);
    if (rc != GC_OK) {
        if (rc == GC_NONE) rc = GC_OK;
        goto fin;
    }
    bool has_reste = false;
    double rm[3] = {0};
    if (nre >= max1(r->min_epoques)) {
        rc = mediane_enu((const double (*)[3])reste, nre, rm);
        if (rc < 0) goto fin;
        has_reste = rc == GC_OK;
        rc = GC_OK;
    }
    bool changement = false;
    ge_ds msg = {0};
    if (has_reste) {
        double plan = hypot(rm[0], rm[1]);
        if (plan > r->saut_plan_m || fabs(rm[2]) > r->saut_haut_m) {
            changement = true;
            ge_ds_cat(&msg, "le biais du site a changé le ");
            ds_aaaa_jjj(&msg, jour);
            ge_ds_cat(&msg, " : il reste ");
            ds_plus(&msg, rm[2] * 1e3, 0);
            ge_ds_cat(&msg, " mm en hauteur et ");
            ge_ds_fixed(&msg, plan * 1e3, 0, 0);
            ge_ds_cat(&msg, " mm en plan une fois le biais connu retiré ; jour non appris, à vérifier");
        }
    }
    j.jour = jour;
    j.epoques = nb;
    memcpy(j.enu_m, enu, sizeof enu);
    j.carte = malloc((ncas ? ncas : 1) * sizeof *j.carte);
    if (!j.carte || msg.oom) {
        ge_ds_free(&msg);
        rc = GC_ERR_NOMEM;
        goto fin;
    }
    for (size_t i = 0; i < ncas; i++)
        if (cases[i].n > 0) j.carte[j.n_carte++] = (gv_case_jour){cases[i].c, cases[i].s / (double)cases[i].n, cases[i].n};
    j.appris = !changement;
    /* historique.retain(jour ≠), push, sort_by_key. */
    size_t w = 0;
    for (size_t i = 0; i < b->n_hist; i++) {
        if (b->hist[i].jour == jour)
            gv_jour_site_free(&b->hist[i]);
        else
            b->hist[w++] = b->hist[i];
    }
    b->n_hist = w;
    gv_jour_site copie;
    if (!grow((void **)&b->hist, &b->cap_hist, b->n_hist + 1, sizeof *b->hist) || jour_copy(&copie, &j) != GC_OK) {
        ge_ds_free(&msg);
        rc = GC_ERR_NOMEM;
        goto fin;
    }
    b->hist[b->n_hist++] = copie;
    hist_sort(b->hist, b->n_hist);
    rc = apprendre(b);
    if (rc != GC_OK) {
        ge_ds_free(&msg);
        goto fin;
    }
    f->jour = j;
    j = (gv_jour_site){0};
    f->has_reste = has_reste;
    memcpy(f->reste_m, rm, sizeof rm);
    f->has_changement = changement;
    if (changement) {
        f->changement.s = msg.s;
        f->changement.len = msg.len;
    } else {
        ge_ds_free(&msg);
    }
    f->etat = b->etat;
    *has = true;
fin:
    gv_jour_site_free(&j);
    free(brut);
    free(reste);
    free(cases);
    return rc;
}

int gv_biais_site_noter(gv_biais_site *b, ge_epoch t, const gv_mesure_site *mesures, size_t n, const double brut[3],
                        const double reste[3], bool *has, gv_fermeture *f)
{
    if (!b || !has || !f || !brut || !reste || (!mesures && n)) return GC_ERR_NULL;
    *has = false;
    memset(f, 0, sizeof *f);
    int64_t jour = gv_jour_de(t);
    if (b->has_jour && b->jour != jour) {
        int rc = gv_biais_site_fermer(b, has, f);
        if (rc != GC_OK) return rc;
    }
    b->has_jour = true;
    b->jour = jour;
    if (!grow((void **)&b->brut, &b->cap_brut, b->n_brut + 1, sizeof *b->brut)) return GC_ERR_NOMEM;
    memcpy(b->brut[b->n_brut++], brut, 3 * sizeof *brut);
    if (b->etat.kind == GV_SITE_CONNU) {
        if (!grow((void **)&b->reste, &b->cap_reste, b->n_reste + 1, sizeof *b->reste)) return GC_ERR_NOMEM;
        memcpy(b->reste[b->n_reste++], reste, 3 * sizeof *reste);
    }
    /* systemes : BTreeMap<char, (somme, n)>, sommes dans l'ordre des mesures. */
    typedef struct {
        uint32_t sys;
        double somme;
        size_t n;
    } sys_t;
    sys_t *sy = malloc((n ? n : 1) * sizeof *sy);
    if (!sy) return GC_ERR_NOMEM;
    size_t ns = 0;
    for (size_t i = 0; i < n; i++) {
        size_t k = 0;
        while (k < ns && sy[k].sys != mesures[i].systeme) k++;
        if (k == ns) sy[ns++] = (sys_t){mesures[i].systeme, 0.0, 0};
        sy[k].somme += mesures[i].e_m;
        sy[k].n++;
    }
    for (size_t i = 0; i < n; i++) {
        size_t k = 0;
        while (sy[k].sys != mesures[i].systeme) k++;
        if (sy[k].n < 3) continue;
        acc_t *x = case_entry(b, gv_biais_site_case(b, mesures[i].az_deg, mesures[i].el_deg));
        if (!x) {
            free(sy);
            return GC_ERR_NOMEM;
        }
        x->s += mesures[i].e_m - sy[k].somme / (double)sy[k].n;
        x->n++;
    }
    free(sy);
    return GC_OK;
}

/* ---- Historique (CSV) ---------------------------------------------------------------------------- */
static int jour_idx(gv_jour_site *v, size_t n, int64_t jour)
{
    for (size_t i = 0; i < n; i++)
        if (v[i].jour == jour) return (int)i;
    return -1;
}

int gv_lire_historique(const char *texte, size_t n, gv_jour_site **out, size_t *nj)
{
    if (!out || !nj || (!texte && n)) return GC_ERR_NULL;
    *out = nullptr;
    *nj = 0;
    gv_jour_site *jours = nullptr;
    size_t njours = 0, cap = 0;
    typedef struct {
        int64_t j;
        gv_case c;
        double m;
        size_t n;
    } case_t;
    case_t *cs = nullptr;
    size_t ncs = 0, capc = 0;
    ge_lines it;
    ge_lines_init(&it, texte ? texte : "", texte ? n : 0);
    ge_sv l;
    int rc = GC_OK;
    while (ge_lines_next(&it, &l)) {
        ge_sv c[8];
        size_t nc = 0, start = 0;
        for (;;) {
            size_t e = start;
            while (e < l.n && l.p[e] != ',') e++;
            if (nc < 8) c[nc] = ge_sv_trim(ge_sv_of(l.p + start, e - start));
            nc++;
            if (e >= l.n) break;
            start = e + 1;
        }
        if (nc == 7 && ge_sv_eq(c[0], "jour")) {
            int64_t j;
            uint64_t ne;
            double e, no, h;
            if (gv_lire_jour(c[1].p, c[1].n, &j) != GC_OK || !ge_parse_uint(c[2], SIZE_MAX, &ne) || !ge_parse_f64(c[3], &e) ||
                !ge_parse_f64(c[4], &no) || !ge_parse_f64(c[5], &h))
                continue;
            gv_jour_site x = {.jour = j, .epoques = (size_t)ne, .enu_m = {e / 1e3, no / 1e3, h / 1e3}, .appris = ge_sv_eq(c[6], "1")};
            int k = jour_idx(jours, njours, j);
            if (k >= 0) {
                gv_jour_site_free(&jours[k]);
                jours[k] = x;
            } else {
                if (!grow((void **)&jours, &cap, njours + 1, sizeof *jours)) {
                    rc = GC_ERR_NOMEM;
                    break;
                }
                jours[njours++] = x;
            }
        } else if (nc == 6 && ge_sv_eq(c[0], "case")) {
            int64_t j, az, el;
            uint64_t nn;
            double m;
            if (gv_lire_jour(c[1].p, c[1].n, &j) == GC_OK && ge_parse_int(c[2], INT32_MIN, INT32_MAX, &az) &&
                ge_parse_int(c[3], INT32_MIN, INT32_MAX, &el) && ge_parse_f64(c[4], &m) && ge_parse_uint(c[5], SIZE_MAX, &nn)) {
                if (!grow((void **)&cs, &capc, ncs + 1, sizeof *cs)) {
                    rc = GC_ERR_NOMEM;
                    break;
                }
                cs[ncs++] = (case_t){j, {(int32_t)az, (int32_t)el}, m / 1e3, (size_t)nn};
            }
        }
    }
    for (size_t i = 0; rc == GC_OK && i < ncs; i++) {
        int k = jour_idx(jours, njours, cs[i].j);
        if (k < 0) continue;
        gv_jour_site *x = &jours[k];
        size_t p = 0;
        while (p < x->n_carte && case_cmp(x->carte[p].c, cs[i].c) < 0) p++;
        if (p < x->n_carte && case_cmp(x->carte[p].c, cs[i].c) == 0) {
            x->carte[p].m = cs[i].m;
            x->carte[p].n = cs[i].n;
            continue;
        }
        gv_case_jour *nc = realloc(x->carte, (x->n_carte + 1) * sizeof *nc);
        if (!nc) {
            rc = GC_ERR_NOMEM;
            break;
        }
        x->carte = nc;
        memmove(&x->carte[p + 1], &x->carte[p], (x->n_carte - p) * sizeof *nc);
        x->carte[p] = (gv_case_jour){cs[i].c, cs[i].m, cs[i].n};
        x->n_carte++;
    }
    free(cs);
    if (rc != GC_OK) {
        gv_jours_free(jours, njours);
        return rc;
    }
    hist_sort(jours, njours);
    *out = jours;
    *nj = njours;
    return GC_OK;
}

int gv_ecrire_historique(const gv_jour_site *jours, size_t n, ge_string *out)
{
    if (!out || (!jours && n)) return GC_ERR_NULL;
    *out = (ge_string){0};
    ge_ds d = {0};
    ge_ds_cat(&d, "# biais connu du site du témoin : jour,AAAA-JJJ,époques,est_mm,nord_mm,haut_mm,appris ; "
                  "case,AAAA-JJJ,azimut,élévation,erreur_mm,mesures\n");
    for (size_t i = 0; i < n; i++) {
        const gv_jour_site *j = &jours[i];
        ge_ds dj = {0};
        ds_aaaa_jjj(&dj, j->jour);
        ge_ds_cat(&d, "jour,");
        ge_ds_catn(&d, dj.s ? dj.s : "", dj.len);
        ge_ds_ch(&d, ',');
        ge_ds_uint(&d, j->epoques, 0, false);
        for (int k = 0; k < 3; k++) {
            ge_ds_ch(&d, ',');
            ge_ds_fixed(&d, j->enu_m[k] * 1e3, 0, 1);
        }
        ge_ds_ch(&d, ',');
        ge_ds_ch(&d, j->appris ? '1' : '0');
        ge_ds_ch(&d, '\n');
        for (size_t k = 0; k < j->n_carte; k++) {
            ge_ds_cat(&d, "case,");
            ge_ds_catn(&d, dj.s ? dj.s : "", dj.len);
            ge_ds_ch(&d, ',');
            ge_ds_int(&d, j->carte[k].c.az, 0, false);
            ge_ds_ch(&d, ',');
            ge_ds_int(&d, j->carte[k].c.el, 0, false);
            ge_ds_ch(&d, ',');
            ge_ds_fixed(&d, j->carte[k].m * 1e3, 0, 1);
            ge_ds_ch(&d, ',');
            ge_ds_uint(&d, j->carte[k].n, 0, false);
            ge_ds_ch(&d, '\n');
        }
        if (dj.oom) d.oom = true;
        ge_ds_free(&dj);
    }
    return ds_give(&d, out);
}
