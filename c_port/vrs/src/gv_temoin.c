/* Station témoin : port de crates/gnss-vrs/src/temoin.rs. */
#include "gnss_vrs/gv_temoin.h"

#include <math.h>
#include <stdckdint.h>
#include <stdlib.h>
#include <string.h>

#include "../../engine/src/ge_text.h"
#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_rs.h"
#include "gnss_codec/gc_sat.h"
#include "gnss_engine/ge_baseline.h"
#include "gnss_engine/ge_models.h"
#include "gnss_engine/ge_stream.h"

/* Seuils de la fausse fixation (preuve.rs) et temps de corrélation des mesures. */
#define SEUIL_PLAN_M 0.05
#define SEUIL_HAUT_M 0.10
#define CORRELATION_MESURES_S 30.0
/* Secondes de mesures et de stations virtuelles gardées en attente. */
#define ATTENTE_MAX_S 600

void gv_reglages_temoin_default(gv_reglages_temoin *r)
{
    if (!r) return;
    *r = (gv_reglages_temoin){.seuil_plan_m = SEUIL_PLAN_M,
                              .seuil_haut_m = SEUIL_HAUT_M,
                              .fenetre = 10,
                              .depassements = 3,
                              .biais_n = 20,
                              .biais_plan_m = 0.03,
                              .biais_haut_m = 0.05,
                              .retour_s = 1800.0,
                              .justes_retour = 20,
                              .relance_s = 900.0,
                              .biais_sans_filtre_n = 60};
}

double gv_constat_plan_m(const gv_constat *c) { return hypot(c->est_m, c->nord_m); }

bool gv_constat_fausse(const gv_constat *c, const gv_reglages_temoin *r)
{
    return c->fixe && (gv_constat_plan_m(c) > r->seuil_plan_m || fabs(c->haut_m) > r->seuil_haut_m);
}

void gv_evenement_temoin_free(gv_evenement_temoin *e)
{
    if (!e) return;
    ge_string_free(&e->raison);
}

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

/* ---- Garde ------------------------------------------------------------------------------------- */
typedef struct {
    double (*v)[3];
    size_t n, cap;
} fifo3;

static bool fifo3_push(fifo3 *f, const double x[3])
{
    if (!grow((void **)&f->v, &f->cap, f->n + 1, sizeof *f->v)) return false;
    memcpy(f->v[f->n++], x, 3 * sizeof *x);
    return true;
}

static void fifo3_trim(fifo3 *f, size_t max)
{
    if (f->n <= max) return;
    size_t d = f->n - max;
    memmove(f->v, f->v + d, max * sizeof *f->v);
    f->n = max;
}

typedef struct {
    size_t zone;
    bool *recentes;
    size_t n_rec, cap_rec;
    fifo3 ecarts, sans_filtre;
    bool has_retiree, has_dernier, has_relance, a_relancer;
    ge_epoch retiree_depuis, dernier_ecart, relance;
    size_t justes;
} suivi_t;

struct gv_garde {
    gv_reglages_temoin reglages;
    suivi_t *zones;
    size_t n, cap;
};

static void suivi_vider(suivi_t *s)
{
    s->n_rec = 0;
    s->ecarts.n = 0;
    s->sans_filtre.n = 0;
}

static void suivi_free(suivi_t *s)
{
    free(s->recentes);
    free(s->ecarts.v);
    free(s->sans_filtre.v);
}

int gv_garde_new(const gv_reglages_temoin *r, gv_garde **out)
{
    if (!r || !out) return GC_ERR_NULL;
    *out = calloc(1, sizeof **out);
    if (!*out) return GC_ERR_NOMEM;
    (*out)->reglages = *r;
    return GC_OK;
}

void gv_garde_free(gv_garde *g)
{
    if (!g) return;
    for (size_t i = 0; i < g->n; i++) suivi_free(&g->zones[i]);
    free(g->zones);
    free(g);
}

const gv_reglages_temoin *gv_garde_reglages(const gv_garde *g) { return g ? &g->reglages : nullptr; }

static size_t zone_pos(const gv_garde *g, size_t zone, bool *found)
{
    size_t lo = 0, hi = g->n;
    while (lo < hi) {
        size_t m = lo + (hi - lo) / 2;
        if (g->zones[m].zone < zone)
            lo = m + 1;
        else
            hi = m;
    }
    *found = lo < g->n && g->zones[lo].zone == zone;
    return lo;
}

static suivi_t *zone_get(const gv_garde *g, size_t zone)
{
    bool f;
    size_t p = zone_pos(g, zone, &f);
    return f ? &g->zones[p] : nullptr;
}

bool gv_garde_retiree(const gv_garde *g, size_t zone)
{
    const suivi_t *s = g ? zone_get(g, zone) : nullptr;
    return s && s->has_retiree;
}

bool gv_garde_prendre_relance(gv_garde *g, size_t zone)
{
    suivi_t *s = g ? zone_get(g, zone) : nullptr;
    if (!s || !s->a_relancer) return false;
    s->a_relancer = false;
    return true;
}

/* `moyenne(v, n)` : écart moyen (plan, haut) des n derniers, s'ils y sont tous. La somme part de
 * −0 (somme de f64 en Rust). */
static bool moyenne(const fifo3 *f, size_t n, double *plan, double *haut)
{
    if (n == 0 || f->n < n) return false;
    double m[3];
    for (int i = 0; i < 3; i++) {
        double s = -0.0;
        for (size_t k = 0; k < f->n; k++) s += f->v[k][i];
        m[i] = s / (double)n;
    }
    *plan = hypot(m[0], m[1]);
    *haut = m[2];
    return true;
}

static size_t max1(size_t x) { return x > 1 ? x : 1; }

/* `{:+.p}`. */
static void ds_plus(ge_ds *d, double v, int prec)
{
    char b[512];
    size_t n = gc_fmt_fixed(b, sizeof b, v, prec, 0, false);
    if (n >= sizeof b) n = sizeof b - 1;
    if (!isnan(v) && b[0] != '-') ge_ds_ch(d, '+');
    ge_ds_catn(d, b, n);
}

/* `juger` : sf = 0 (noter), 1 (sans filtre, mesure absente), 2 (sans filtre, mesure). */
static int juger(gv_garde *g, size_t zone, const gv_constat *c, int sf, const double *mesure, bool *has,
                 gv_evenement_temoin *ev)
{
    *has = false;
    memset(ev, 0, sizeof *ev);
    if (!c->fixe) return GC_OK;
    const gv_reglages_temoin r = g->reglages;
    bool found;
    size_t p = zone_pos(g, zone, &found);
    if (!found) {
        if (!grow((void **)&g->zones, &g->cap, g->n + 1, sizeof *g->zones)) return GC_ERR_NOMEM;
        memmove(&g->zones[p + 1], &g->zones[p], (g->n - p) * sizeof *g->zones);
        g->n++;
        memset(&g->zones[p], 0, sizeof *g->zones);
        g->zones[p].zone = zone;
    }
    suivi_t *s = &g->zones[p];
    bool fausse = gv_constat_fausse(c, &r);
    if (!grow((void **)&s->recentes, &s->cap_rec, s->n_rec + 1, sizeof *s->recentes)) return GC_ERR_NOMEM;
    s->recentes[s->n_rec++] = fausse;
    size_t fen = max1(r.fenetre);
    if (s->n_rec > fen) {
        memmove(s->recentes, s->recentes + (s->n_rec - fen), fen * sizeof *s->recentes);
        s->n_rec = fen;
    }
    const double e3[3] = {c->est_m, c->nord_m, c->haut_m};
    if (!fifo3_push(&s->ecarts, e3)) return GC_ERR_NOMEM;
    fifo3_trim(&s->ecarts, max1(r.biais_n));
    size_t n_biais = r.biais_n;
    bool has_b;
    double bp = 0.0, bh = 0.0;
    if (sf == 0) {
        has_b = moyenne(&s->ecarts, r.biais_n, &bp, &bh);
    } else {
        if (sf == 2 && !fifo3_push(&s->sans_filtre, mesure)) return GC_ERR_NOMEM;
        fifo3_trim(&s->sans_filtre, max1(r.biais_sans_filtre_n));
        n_biais = r.biais_sans_filtre_n;
        has_b = moyenne(&s->sans_filtre, r.biais_sans_filtre_n, &bp, &bh);
    }
    bool biais = has_b && (bp > r.biais_plan_m || fabs(bh) > r.biais_haut_m);
    const char *source = sf ? " (mesure sans filtre, biais connu du site retiré)" : "";
    if (fausse || biais) {
        s->has_dernier = true;
        s->dernier_ecart = c->t;
        s->justes = 0;
    } else {
        s->justes++;
    }
    if (s->has_retiree) {
        bool echue = !s->has_relance || ge_epoch_diff(c->t, s->relance) >= r.relance_s;
        if ((fausse || biais) && echue) {
            s->has_relance = true;
            s->relance = c->t;
            s->a_relancer = true;
            suivi_vider(s);
        }
        bool calme = !s->has_dernier || ge_epoch_diff(c->t, s->dernier_ecart) >= r.retour_s;
        if (calme && s->justes >= r.justes_retour) {
            s->has_retiree = false;
            suivi_vider(s);
            *has = true;
            ev->kind = GV_RETOUR;
            ev->t = c->t;
            ev->zone = zone;
        }
        return GC_OK;
    }
    size_t nf = 0;
    for (size_t k = 0; k < s->n_rec; k++) nf += s->recentes[k];
    ge_ds d = {0};
    if (fausse && nf >= max1(r.depassements)) {
        ge_ds_uint(&d, nf, 0, false);
        ge_ds_cat(&d, " époques fixées fausses sur les ");
        ge_ds_uint(&d, r.fenetre, 0, false);
        ge_ds_cat(&d, " dernières (seuils ");
        ge_ds_fixed(&d, r.seuil_plan_m * 100.0, 0, 0);
        ge_ds_cat(&d, " cm en plan, ");
        ge_ds_fixed(&d, r.seuil_haut_m * 100.0, 0, 0);
        ge_ds_cat(&d, " cm en hauteur) ; dernière : ");
        ge_ds_fixed(&d, gv_constat_plan_m(c) * 100.0, 0, 1);
        ge_ds_cat(&d, " cm en plan, ");
        ds_plus(&d, c->haut_m * 100.0, 1);
        ge_ds_cat(&d, " cm en hauteur");
    } else if (biais) {
        ge_ds_cat(&d, "biais sur les ");
        ge_ds_uint(&d, n_biais, 0, false);
        ge_ds_cat(&d, " dernières époques fixées");
        ge_ds_cat(&d, source);
        ge_ds_cat(&d, " : ");
        ge_ds_fixed(&d, bp * 100.0, 0, 1);
        ge_ds_cat(&d, " cm en plan, ");
        ds_plus(&d, bh * 100.0, 1);
        ge_ds_cat(&d, " cm en hauteur (seuils ");
        ge_ds_fixed(&d, r.biais_plan_m * 100.0, 0, 0);
        ge_ds_cat(&d, " cm et ");
        ge_ds_fixed(&d, r.biais_haut_m * 100.0, 0, 0);
        ge_ds_cat(&d, " cm)");
    } else {
        return GC_OK;
    }
    if (d.oom) {
        ge_ds_free(&d);
        return GC_ERR_NOMEM;
    }
    s->has_retiree = true;
    s->retiree_depuis = c->t;
    s->has_relance = true;
    s->relance = c->t;
    s->a_relancer = true;
    suivi_vider(s);
    *has = true;
    ev->kind = GV_RETRAIT;
    ev->t = c->t;
    ev->zone = zone;
    ev->raison.s = d.s;
    ev->raison.len = d.len;
    return GC_OK;
}

int gv_garde_noter(gv_garde *g, size_t zone, const gv_constat *c, bool *has, gv_evenement_temoin *ev)
{
    if (!g || !c || !has || !ev) return GC_ERR_NULL;
    return juger(g, zone, c, 0, nullptr, has, ev);
}

int gv_garde_noter_sans_filtre(gv_garde *g, size_t zone, const gv_constat *c, const double *mesure, bool *has,
                               gv_evenement_temoin *ev)
{
    if (!g || !c || !has || !ev) return GC_ERR_NULL;
    return juger(g, zone, c, mesure ? 2 : 1, mesure, has, ev);
}

/* ---- Témoin ------------------------------------------------------------------------------------ */
typedef struct {
    int64_t k;
    ge_epoch_obs obs;
} mes_t;

typedef struct {
    int64_t k;
    ge_epoch_obs obs;
    double position[3];
    bool calculee, has_materiel, has_zone;
    gc_receiver_info materiel;
    size_t zone;
} recue_t;

struct gv_temoin {
    ge_string nom;
    bool has_arp, has_materiel;
    double arp[3];
    gc_receiver_info materiel;
    mes_t *mesures;
    size_t n_mes, cap_mes;
    recue_t *recues;
    size_t n_rec, cap_rec;
    bool has_ligne, has_reference;
    ge_baseline ligne;
    ge_antenna_model ant[2];
    bool has_ant[2];
    double reference[3];
    ge_feeder decodeur;
};

static int64_t cle(ge_epoch t) { return gc_wrap_add(t.sec, gc_f64_as_i64(round(t.frac))); }

int gv_temoin_new(const char *nom, size_t n, gv_temoin **out)
{
    if (!out || (!nom && n)) return GC_ERR_NULL;
    gv_temoin *t = calloc(1, sizeof *t);
    if (!t) return GC_ERR_NOMEM;
    t->nom.s = malloc(n + 1);
    if (!t->nom.s) {
        free(t);
        return GC_ERR_NOMEM;
    }
    if (n) memcpy(t->nom.s, nom, n);
    t->nom.s[n] = 0;
    t->nom.len = n;
    ge_feeder_new(&t->decodeur);
    *out = t;
    return GC_OK;
}

static void ligne_free(gv_temoin *t)
{
    if (t->has_ligne) ge_baseline_free(&t->ligne);
    t->has_ligne = false;
    for (int i = 0; i < 2; i++)
        if (t->has_ant[i]) {
            ge_antenna_model_free(&t->ant[i]);
            t->has_ant[i] = false;
        }
}

void gv_temoin_free(gv_temoin *t)
{
    if (!t) return;
    ge_string_free(&t->nom);
    for (size_t i = 0; i < t->n_mes; i++) ge_epoch_obs_free(&t->mesures[i].obs);
    free(t->mesures);
    for (size_t i = 0; i < t->n_rec; i++) ge_epoch_obs_free(&t->recues[i].obs);
    free(t->recues);
    ligne_free(t);
    ge_feeder_free(&t->decodeur);
    free(t);
}

void gv_temoin_set_arp(gv_temoin *t, const double *arp)
{
    if (!t) return;
    t->has_arp = arp != nullptr;
    if (arp) memcpy(t->arp, arp, sizeof t->arp);
}

void gv_temoin_set_materiel(gv_temoin *t, const gc_receiver_info *m)
{
    if (!t) return;
    t->has_materiel = m != nullptr;
    if (m) t->materiel = *m;
}

void gv_temoin_relancer(gv_temoin *t)
{
    if (!t) return;
    ligne_free(t);
    t->has_reference = false;
}

bool gv_temoin_filtre_en_place(const gv_temoin *t) { return t && t->has_ligne; }

static size_t mes_pos(const gv_temoin *t, int64_t k, bool *f)
{
    size_t lo = 0, hi = t->n_mes;
    while (lo < hi) {
        size_t m = lo + (hi - lo) / 2;
        if (t->mesures[m].k < k)
            lo = m + 1;
        else
            hi = m;
    }
    *f = lo < t->n_mes && t->mesures[lo].k == k;
    return lo;
}

static size_t rec_pos(const gv_temoin *t, int64_t k, bool *f)
{
    size_t lo = 0, hi = t->n_rec;
    while (lo < hi) {
        size_t m = lo + (hi - lo) / 2;
        if (t->recues[m].k < k)
            lo = m + 1;
        else
            hi = m;
    }
    *f = lo < t->n_rec && t->recues[lo].k == k;
    return lo;
}

const ge_epoch_obs *gv_temoin_mesure_a(const gv_temoin *t, ge_epoch at)
{
    if (!t) return nullptr;
    bool f;
    size_t p = mes_pos(t, cle(at), &f);
    return f ? &t->mesures[p].obs : nullptr;
}

size_t gv_temoin_mesures_en_attente(const gv_temoin *t) { return t ? t->n_mes : 0; }

const ge_epoch_obs *gv_temoin_mesure_en_attente(const gv_temoin *t, size_t i)
{
    return t && i < t->n_mes ? &t->mesures[i].obs : nullptr;
}

/* `purger` : garde les clés > dernière − ATTENTE_MAX_S. */
static void purger_mes(gv_temoin *t)
{
    if (t->n_mes == 0) return;
    int64_t lim = gc_wrap_sub(t->mesures[t->n_mes - 1].k, ATTENTE_MAX_S);
    size_t w = 0;
    for (size_t i = 0; i < t->n_mes; i++) {
        if (t->mesures[i].k > lim)
            t->mesures[w++] = t->mesures[i];
        else
            ge_epoch_obs_free(&t->mesures[i].obs);
    }
    t->n_mes = w;
}

static void purger_rec(gv_temoin *t)
{
    if (t->n_rec == 0) return;
    int64_t lim = gc_wrap_sub(t->recues[t->n_rec - 1].k, ATTENTE_MAX_S);
    size_t w = 0;
    for (size_t i = 0; i < t->n_rec; i++) {
        if (t->recues[i].k > lim)
            t->recues[w++] = t->recues[i];
        else
            ge_epoch_obs_free(&t->recues[i].obs);
    }
    t->n_rec = w;
}

static int obs_copy(ge_epoch_obs *dst, const ge_epoch_obs *src)
{
    *dst = (ge_epoch_obs){.t = src->t, .station_id = src->station_id};
    for (size_t i = 0; i < src->n_sats; i++) {
        int rc = ge_epoch_obs_push(dst, &src->sats[i]);
        if (rc != GC_OK) {
            ge_epoch_obs_free(dst);
            return rc;
        }
    }
    return GC_OK;
}

int gv_temoin_mesure(gv_temoin *t, const ge_epoch_obs *obs)
{
    if (!t || !obs) return GC_ERR_NULL;
    ge_epoch_obs c;
    int rc = obs_copy(&c, obs);
    if (rc != GC_OK) return rc;
    int64_t k = cle(obs->t);
    bool f;
    size_t p = mes_pos(t, k, &f);
    if (f) {
        ge_epoch_obs_free(&t->mesures[p].obs);
        t->mesures[p].obs = c;
    } else {
        if (!grow((void **)&t->mesures, &t->cap_mes, t->n_mes + 1, sizeof *t->mesures)) {
            ge_epoch_obs_free(&c);
            return GC_ERR_NOMEM;
        }
        memmove(&t->mesures[p + 1], &t->mesures[p], (t->n_mes - p) * sizeof *t->mesures);
        t->n_mes++;
        t->mesures[p] = (mes_t){k, c};
    }
    purger_mes(t);
    return GC_OK;
}

int gv_temoin_virtuelle(gv_temoin *t, ge_epoch at, const uint8_t *rtcm, size_t n, bool has_zone, size_t zone)
{
    if (!t || (!rtcm && n)) return GC_ERR_NULL;
    bool has_pos = false, calculee = false, has_mat = false;
    double position[3] = {0};
    gc_receiver_info materiel;
    memset(&materiel, 0, sizeof materiel);
    gc_framer fr;
    gc_framer_init(&fr);
    int rc = n ? gc_framer_push(&fr, rtcm, n) : GC_OK;
    if (rc != GC_OK) {
        gc_framer_free(&fr);
        return rc;
    }
    gc_frame fm;
    while (gc_framer_next_frame(&fr, &fm) == GC_OK) {
        uint16_t ty = gc_frame_msg_type(fm.raw, fm.len);
        size_t off, pl;
        gc_frame_payload(fm.raw, fm.len, &off, &pl);
        if (ty == 1005 || ty == 1006) {
            gc_station_position p;
            if (gc_decode_1005(fm.raw + off, pl, &p) == GC_OK) {
                has_pos = true;
                position[0] = p.x;
                position[1] = p.y;
                position[2] = p.z;
                calculee = p.non_physical;
            }
        } else if (ty == 1033) {
            has_mat = gc_decode_1033(fm.raw + off, pl, &materiel) == GC_OK;
        }
    }
    gc_framer_free(&fr);
    ge_feeder_reset_framing(&t->decodeur);
    ge_epoch_obs *eps = nullptr;
    size_t ne = 0;
    rc = ge_feeder_push(&t->decodeur, rtcm, n, at, &eps, &ne);
    if (rc != GC_OK) return rc;
    for (size_t i = 0; i + 1 < ne; i++) ge_epoch_obs_free(&eps[i]);
    if (ne == 0 || !has_pos) {
        if (ne) ge_epoch_obs_free(&eps[ne - 1]);
        free(eps);
        return GC_OK;
    }
    recue_t r = {.k = cle(at),
                 .obs = eps[ne - 1],
                 .position = {position[0], position[1], position[2]},
                 .calculee = calculee,
                 .has_materiel = has_mat,
                 .has_zone = has_zone,
                 .materiel = materiel,
                 .zone = has_zone ? zone : 0};
    free(eps);
    bool f;
    size_t p = rec_pos(t, r.k, &f);
    if (f) {
        ge_epoch_obs_free(&t->recues[p].obs);
        t->recues[p] = r;
    } else {
        if (!grow((void **)&t->recues, &t->cap_rec, t->n_rec + 1, sizeof *t->recues)) {
            ge_epoch_obs_free(&r.obs);
            return GC_ERR_NOMEM;
        }
        memmove(&t->recues[p + 1], &t->recues[p], (t->n_rec - p) * sizeof *t->recues);
        t->n_rec++;
        t->recues[p] = r;
    }
    purger_rec(t);
    return GC_OK;
}

/* Antenne d'un matériel dans l'ANTEX : clone dans *dst. GC_OK, GC_NONE, GC_ERR_NOMEM. */
static int antenne(const gc_receiver_info *m, const ge_antex *atx, ge_antenna_model *dst)
{
    if (!m || !atx) return GC_NONE;
    ge_antenna_match how;
    const ge_antenna_model *a =
        ge_antex_receiver_or_no_radome(atx, m->antenna.s, m->antenna.len, m->antenna_serial.s, m->antenna_serial.len, &how);
    if (!a) return GC_NONE;
    return ge_antenna_model_clone(dst, a);
}

/* `reglage_ligne` puis Baseline::new : la ligne, ses antennes recopiées. */
static int nouvelle_ligne(gv_temoin *t, const recue_t *r, const ge_antex *atx)
{
    ligne_free(t);
    const gc_receiver_info *mref = r->has_materiel ? &r->materiel : nullptr;
    const gc_receiver_info *mtem = t->has_materiel ? &t->materiel : nullptr;
    ge_baseline_config cfg;
    ge_baseline_config_default(&cfg);
    for (int i = 0; i < 2; i++) {
        int rc = antenne(i == 0 ? mref : mtem, atx, &t->ant[i]);
        if (rc < 0) {
            ligne_free(t);
            return rc;
        }
        t->has_ant[i] = rc == GC_OK;
    }
    if (r->calculee) {
        cfg.ppp.rcv_antenna = t->has_ant[1] ? &t->ant[1] : nullptr;
    } else if (t->has_ant[0] && t->has_ant[1]) {
        cfg.ref_antenna = &t->ant[0];
        cfg.ppp.rcv_antenna = &t->ant[1];
    }
    cfg.avoid_gps_l2w_a = mref && ge_l2w_unreliable(mref->receiver.s, mref->receiver.len);
    cfg.avoid_gps_l2w_b = mtem && ge_l2w_unreliable(mtem->receiver.s, mtem->receiver.len);
    if (cfg.ppp.has_ar) cfg.ppp.ar.min_arc_step_s = 30.0;
    cfg.ppp.noise_correlation_s = CORRELATION_MESURES_S;
    int rc = ge_baseline_new(&t->ligne, &cfg, r->position);
    if (rc != GC_OK) {
        ligne_free(t);
        return rc;
    }
    t->has_ligne = true;
    return GC_OK;
}

int gv_temoin_calculer(gv_temoin *t, const ge_nav_store *nav, const ge_antex *atx, gv_constat **constats, size_t **zones,
                       size_t *n)
{
    if (!t || !nav || !constats || !zones || !n) return GC_ERR_NULL;
    *constats = nullptr;
    *zones = nullptr;
    *n = 0;
    if (!t->has_arp) {
        *constats = malloc(sizeof **constats);
        *zones = malloc(sizeof **zones);
        if (!*constats || !*zones) {
            free(*constats);
            free(*zones);
            *constats = nullptr;
            *zones = nullptr;
            return GC_ERR_NOMEM;
        }
        return GC_OK;
    }
    size_t cap = t->n_rec ? t->n_rec : 1;
    gv_constat *cs = malloc(cap * sizeof *cs);
    size_t *zs = malloc(cap * sizeof *zs);
    int64_t *pretes = malloc(cap * sizeof *pretes);
    if (!cs || !zs || !pretes) {
        free(cs);
        free(zs);
        free(pretes);
        return GC_ERR_NOMEM;
    }
    size_t np = 0, nc = 0;
    for (size_t i = 0; i < t->n_rec; i++) {
        bool f;
        (void)mes_pos(t, t->recues[i].k, &f);
        if (f) pretes[np++] = t->recues[i].k;
    }
    int rc = GC_OK;
    ge_geodetic garp = ge_geodetic_from_ecef(t->arp);
    for (size_t q = 0; q < np && rc == GC_OK; q++) {
        bool f1, f2;
        size_t pr = rec_pos(t, pretes[q], &f1);
        size_t pm = mes_pos(t, pretes[q], &f2);
        if (!f1 || !f2) continue;
        recue_t recue = t->recues[pr];
        memmove(&t->recues[pr], &t->recues[pr + 1], (t->n_rec - pr - 1) * sizeof *t->recues);
        t->n_rec--;
        ge_epoch_obs obs = t->mesures[pm].obs;
        memmove(&t->mesures[pm], &t->mesures[pm + 1], (t->n_mes - pm - 1) * sizeof *t->mesures);
        t->n_mes--;
        bool deplacee = true;
        if (t->has_reference) {
            double d[3];
            ge_sub(t->reference, recue.position, d);
            deplacee = ge_norm(d) > 0.01;
        }
        if (deplacee) {
            rc = nouvelle_ligne(t, &recue, atx);
            if (rc == GC_OK) {
                t->has_reference = true;
                memcpy(t->reference, recue.position, sizeof t->reference);
            }
        }
        if (rc == GC_OK && t->has_ligne) {
            ge_ppp_solution sol = {0};
            ge_ppp_error err = {0};
            int pr2 = ge_baseline_process_pair(&t->ligne, &recue.obs, &obs, nav, &sol, &err);
            if (pr2 == GC_OK) {
                double d[3], enu[3];
                ge_sub(sol.pos, t->arp, d);
                ge_geodetic_to_enu(&garp, d, enu);
                cs[nc] = (gv_constat){obs.t, sol.fixed, enu[0], enu[1], enu[2]};
                zs[nc] = recue.has_zone ? recue.zone : SIZE_MAX;
                nc++;
            } else if (pr2 == GC_ERR_NOMEM) {
                rc = pr2;
            }

            ge_ppp_solution_free(&sol);
        }
        ge_epoch_obs_free(&recue.obs);
        ge_epoch_obs_free(&obs);
    }
    free(pretes);
    /* Les mesures plus anciennes que la dernière station virtuelle reçue n'en auront plus. */
    if (rc == GC_OK && t->n_rec > 0) {
        int64_t lim = gc_wrap_sub(t->recues[t->n_rec - 1].k, 60);
        size_t w = 0;
        for (size_t i = 0; i < t->n_mes; i++) {
            if (t->mesures[i].k > lim)
                t->mesures[w++] = t->mesures[i];
            else
                ge_epoch_obs_free(&t->mesures[i].obs);
        }
        t->n_mes = w;
    }
    if (rc != GC_OK) {
        free(cs);
        free(zs);
        return rc;
    }
    *constats = cs;
    *zones = zs;
    *n = nc;
    return GC_OK;
}

void gv_deplacer_antenne_enu(ge_epoch_obs *e, const double arp[3], const double d_enu[3], const ge_nav_store *nav)
{
    ge_geodetic g = ge_geodetic_from_ecef(arp);
    for (size_t i = 0; i < e->n_sats; i++) {
        ge_sat_obs *s = &e->sats[i];
        const ge_ephemeris *eph = ge_nav_store_select(nav, s->sat, e->t);
        if (!eph) continue;
        ge_sat_state st = ge_eph_state(eph, e->t);
        double az, el;
        ge_azimuth_elevation(&g, arp, st.pos, &az, &el);
        double d = d_enu[0] * cos(el) * sin(az) + d_enu[1] * cos(el) * cos(az) + d_enu[2] * sin(el);
        for (size_t k = 0; k < s->n_signals; k++) {
            ge_obs_signal *x = &s->signals[k];
            double f;
            bool hf = ge_sat_obs_frequency(s, x->sig.band, &f) == GC_OK;
            if (x->has_code) x->code -= d;
            if (x->has_phase && hf) x->phase -= d * f / GC_C;
        }
    }
}

void gv_deplacer_antenne(ge_epoch_obs *e, const double arp[3], double haut_m, const ge_nav_store *nav)
{
    const double d[3] = {0.0, 0.0, haut_m};
    gv_deplacer_antenne_enu(e, arp, d, nav);
}
