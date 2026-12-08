/* PPP-RTK régional : messages du flux, encodés et relus (voir pr_message.h). */
#include "ppp_rtk/pr_message.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_common.h"
#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_sat.h"
#include "gnss_codec/gc_ssr.h"
#include "gnss_engine/ge_time.h"

#define N_SYS 8
/* Portées des champs IGS SSR (m), avec une marge. */
#define HORLOGE_MAX_M 200.0
#define CODE_MAX_M 80.0
#define PHASE_MAX_M 50.0
#define SANS_FERMETURE 0xFFFFu

/* ---- Écriture et lecture d'octets (gros-boutiste) ------------------------------------------------- */

typedef struct {
    uint8_t d[GC_MAX_PAYLOAD];
    size_t n;
    bool plein;
} ecrit;

static void w8(ecrit *w, uint8_t v)
{
    if (w->n >= sizeof w->d) {
        w->plein = true;
        return;
    }
    w->d[w->n++] = v;
}
static void w16(ecrit *w, uint16_t v)
{
    w8(w, (uint8_t)(v >> 8));
    w8(w, (uint8_t)v);
}
static void w32(ecrit *w, uint32_t v)
{
    w16(w, (uint16_t)(v >> 16));
    w16(w, (uint16_t)v);
}
static void w64(ecrit *w, uint64_t v)
{
    w32(w, (uint32_t)(v >> 32));
    w32(w, (uint32_t)v);
}
static void wf(ecrit *w, double v)
{
    uint64_t u;
    memcpy(&u, &v, sizeof u);
    w64(w, u);
}
/* Entier signé d'une valeur à une résolution donnée, borné. */
static int32_t fixe32(double v, double pas)
{
    double q = round(v / pas);
    if (!(q > -2147483647.0)) return -2147483647;
    if (q > 2147483647.0) return 2147483647;
    return (int32_t)q;
}
static int16_t fixe16(double v, double pas)
{
    double q = round(v / pas);
    if (!(q > -32767.0)) return -32767;
    if (q > 32767.0) return 32767;
    return (int16_t)q;
}

typedef struct {
    const uint8_t *d;
    size_t n, i;
    bool court;
} lu;

static uint8_t r8(lu *r)
{
    if (r->i >= r->n) {
        r->court = true;
        return 0;
    }
    return r->d[r->i++];
}
static uint16_t r16(lu *r)
{
    uint16_t a = r8(r);
    return (uint16_t)((a << 8) | r8(r));
}
static uint32_t r32(lu *r)
{
    uint32_t a = r16(r);
    return (a << 16) | r16(r);
}
static uint64_t r64(lu *r)
{
    uint64_t a = r32(r);
    return (a << 32) | r32(r);
}
static double rf(lu *r)
{
    uint64_t u = r64(r);
    double v;
    memcpy(&v, &u, sizeof v);
    return v;
}

/* ---- Tampon de sortie ----------------------------------------------------------------------------- */

typedef struct {
    uint8_t *p;
    size_t n, cap;
    bool echec;
} sortie;

static void ajouter_trame(sortie *s, const uint8_t *charge, size_t len, size_t *trames)
{
    uint8_t trame[GC_MAX_FRAME];
    size_t w = 0;
    gc_frame_error fe;
    if (s->echec || gc_try_encode_frame(charge, len, trame, sizeof trame, &w, &fe) != GC_OK) return;
    if (s->n + w > s->cap) {
        size_t cap = s->cap ? 2 * s->cap : 4096;
        while (cap < s->n + w) cap *= 2;
        uint8_t *p = realloc(s->p, cap);
        if (!p) {
            s->echec = true;
            return;
        }
        s->p = p;
        s->cap = cap;
    }
    memcpy(s->p + s->n, trame, w);
    s->n += w;
    if (trames) (*trames)++;
}

/* ---- Diffusion ------------------------------------------------------------------------------------ */

typedef struct {
    bool used;
    gc_sat sat;
    size_t n_sig;
    gc_signal sig[PR_MAX_SIG];
    uint32_t serie[PR_MAX_SIG];
    uint8_t bande1, bande2; /* la paire qui a servi à figer */
    double c, o;            /* constante de l'ionosphère et décalage d'horloge figés (m) */
    double cycles[PR_MAX_SIG];
    uint8_t compteur[PR_MAX_SIG];
} gele_t;

struct pr_diffusion {
    gele_t g[PR_MAX_SATS];
};

int pr_diffusion_creer(pr_diffusion **out)
{
    if (!out) return GC_ERR_NULL;
    *out = calloc(1, sizeof **out);
    return *out ? GC_OK : GC_ERR_NOMEM;
}

void pr_diffusion_liberer(pr_diffusion *d) { free(d); }

static int cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y ? 1 : 0;
}

/* Ce qui sera transmis pour un satellite. */
typedef struct {
    size_t ks;
    double horloge; /* horloge + décalage figé */
    double f[PR_MAX_SIG], code[PR_MAX_SIG], phase[PR_MAX_SIG];
    bool has_code[PR_MAX_SIG], has_phase[PR_MAX_SIG];
    uint8_t compteur[PR_MAX_SIG];
    double c;
    bool ok;
} envoi_t;

/* Messages IGS SSR d'une constellation pour un genre donné. */
[[nodiscard]] static int encoder_ssr(const pr_etat *e, const envoi_t *env, size_t n_env, gc_constellation sys, gc_ssr_kind genre, double h,
                                     uint32_t tow, sortie *s, size_t *trames, size_t *octets)
{
    gc_ssr_message m = {.header = {.format = {.igs = true, .version = 3}, .kind = genre, .constellation = sys, .epoch_s = tow}};
    m.body.kind = genre;
    gc_clock_corr *horloges = calloc(n_env ? n_env : 1, sizeof *horloges);
    gc_code_bias_entry *codes = calloc(n_env ? n_env : 1, sizeof *codes);
    gc_phase_bias_entry *phases = calloc(n_env ? n_env : 1, sizeof *phases);
    gc_code_bias *bc = calloc(n_env * PR_MAX_SIG + 1, sizeof *bc);
    gc_phase_bias *bp = calloc(n_env * PR_MAX_SIG + 1, sizeof *bp);
    int rc = horloges && codes && phases && bc && bp ? GC_OK : GC_ERR_NOMEM;
    size_t n = 0, nb = 0;
    for (size_t i = 0; rc == GC_OK && i < n_env; i++) {
        const pr_etat_sat *st = &e->sats[env[i].ks];
        if (!env[i].ok || st->sat.sys != sys) continue;
        if (genre == GC_SSR_CLOCK) {
            horloges[n++] = (gc_clock_corr){.prn = st->sat.prn, .c0 = env[i].horloge - h};
            continue;
        }
        size_t debut = nb;
        for (size_t k = 0; k < st->n_sig; k++) {
            uint8_t ind;
            if (gc_igs_signal_indicator(sys, st->sig[k], &ind) != GC_OK) continue;
            if (genre == GC_SSR_CODE_BIAS && env[i].has_code[k])
                bc[nb++] = (gc_code_bias){.indicator = ind, .has_signal = true, .signal = st->sig[k], .bias = env[i].code[k]};
            if (genre == GC_SSR_PHASE_BIAS && env[i].has_phase[k])
                bp[nb++] = (gc_phase_bias){.indicator = ind, .has_signal = true, .signal = st->sig[k], .integer_indicator = true,
                                           .discontinuity_counter = env[i].compteur[k] & 0x0Fu, .bias = env[i].phase[k]};
        }
        if (nb == debut) continue;
        if (genre == GC_SSR_CODE_BIAS)
            codes[n++] = (gc_code_bias_entry){.prn = st->sat.prn, .biases = bc + debut, .n_biases = nb - debut};
        else
            phases[n++] = (gc_phase_bias_entry){.prn = st->sat.prn, .biases = bp + debut, .n_biases = nb - debut};
    }
    if (rc == GC_OK && n > 0) {
        m.body.n = n;
        if (genre == GC_SSR_CLOCK)
            m.body.v.clock = horloges;
        else if (genre == GC_SSR_CODE_BIAS)
            m.body.v.code_bias = codes;
        else
            m.body.v.phase_bias = phases;
        gc_ssr_encoded enc = {0};
        rc = gc_encode_ssr_igs_split(&m, &enc);
        if (rc == GC_OK) {
            size_t avant = s->n;
            for (size_t q = 0; q < enc.n_payloads; q++) ajouter_trame(s, enc.payloads[q], enc.payload_lens[q], trames);
            *octets += s->n - avant;
        }
        gc_ssr_encoded_free(&enc);
    }
    free(horloges);
    free(codes);
    free(phases);
    free(bc);
    free(bp);
    return rc;
}

int pr_diffusion_encoder(pr_diffusion *d, const pr_etat *e, uint8_t **out, size_t *len, pr_diffusion_bilan *bilan)
{
    if (!d || !e || !out || !len) return GC_ERR_NULL;
    *out = nullptr;
    *len = 0;
    pr_diffusion_bilan b = {0};
    envoi_t *env = calloc(e->n_sats ? e->n_sats : 1, sizeof *env);
    if (!env) return GC_ERR_NOMEM;
    /* 1. Constantes figées de chaque satellite, puis valeurs bornées. */
    for (size_t ks = 0; ks < e->n_sats; ks++) {
        const pr_etat_sat *st = &e->sats[ks];
        envoi_t *v = &env[ks];
        v->ks = ks;
        int i1 = -1, i2 = -1;
        for (size_t k = 0; k < st->n_sig; k++) {
            v->f[k] = 0.0;
            if (gc_frequency(st->sat.sys, st->sig[k].band, false, 0, &v->f[k]) != GC_OK) continue;
            if (st->has_phase[k] && st->has_code[k] && (i1 < 0 || v->f[k] > v->f[i1])) i1 = (int)k;
        }
        for (size_t k = 0; k < st->n_sig; k++)
            if (i1 >= 0 && st->has_phase[k] && st->has_code[k] && v->f[k] > 0.0 && fabs(v->f[k] - v->f[i1]) > 1.0e6 && (i2 < 0 || v->f[k] > v->f[i2]))
                i2 = (int)k;
        if (i1 < 0 || i2 < 0) continue;
        gele_t *g = nullptr, *libre = nullptr;
        for (size_t q = 0; q < PR_MAX_SATS; q++) {
            if (d->g[q].used && gc_sat_cmp(d->g[q].sat, st->sat) == 0) g = &d->g[q];
            if (!d->g[q].used && !libre) libre = &d->g[q];
        }
        if (!g) g = libre;
        if (!g) continue;
        double gamma2 = (v->f[i1] / v->f[i2]) * (v->f[i1] / v->f[i2]);
        /* Série d'un signal, telle que le satellite la portait à l'époque précédente. */
        bool refiger = !g->used || g->bande1 != st->sig[i1].band || g->bande2 != st->sig[i2].band;
        for (size_t z = 0; z < g->n_sig && !refiger; z++)
            for (int w = 0; w < 2; w++) {
                size_t k = (size_t)(w ? i2 : i1);
                if (gc_signal_eq(g->sig[z], st->sig[k]) && g->serie[z] != st->serie[k]) refiger = true;
            }
        if (refiger) {
            uint8_t compteurs[PR_MAX_SIG] = {0};
            gc_signal anciens[PR_MAX_SIG];
            size_t n_anciens = g->used ? g->n_sig : 0;
            for (size_t z = 0; z < n_anciens; z++) {
                anciens[z] = g->sig[z];
                compteurs[z] = g->compteur[z];
            }
            *g = (gele_t){.used = true, .sat = st->sat, .bande1 = st->sig[i1].band, .bande2 = st->sig[i2].band};
            g->c = (st->code_m[i1] - st->code_m[i2]) / (gamma2 - 1.0);
            g->o = st->code_m[i1] + g->c;
            /* Les compteurs de discontinuité avancent : la phase transmise n'est plus continue. */
            for (size_t z = 0; z < n_anciens && g->n_sig < PR_MAX_SIG; z++) {
                g->sig[g->n_sig] = anciens[z];
                g->compteur[g->n_sig] = (uint8_t)(compteurs[z] + 1);
                g->serie[g->n_sig] = UINT32_MAX;
                g->cycles[g->n_sig] = NAN;
                g->n_sig++;
            }
            b.n_refiges++;
        }
        v->c = g->c;
        v->horloge = st->horloge_m + g->o;
        v->ok = isfinite(v->horloge) && isfinite(g->c);
        for (size_t k = 0; k < st->n_sig && v->ok; k++) {
            if (!(v->f[k] > 0.0)) continue;
            double gamma = (v->f[i1] / v->f[k]) * (v->f[i1] / v->f[k]), lambda = GC_C / v->f[k];
            size_t z = 0;
            while (z < g->n_sig && !gc_signal_eq(g->sig[z], st->sig[k])) z++;
            if (z == g->n_sig) {
                if (g->n_sig == PR_MAX_SIG) continue;
                g->sig[g->n_sig++] = st->sig[k];
                g->compteur[z] = 0;
                g->serie[z] = UINT32_MAX;
                g->cycles[z] = NAN;
            }
            if (st->has_code[k]) {
                v->code[k] = st->code_m[k] + gamma * g->c - g->o;
                v->has_code[k] = fabs(v->code[k]) < CODE_MAX_M;
            }
            if (st->has_phase[k]) {
                double p = st->phase_m[k] - gamma * g->c - g->o;
                if (!isfinite(g->cycles[z]) || g->serie[z] != st->serie[k]) {
                    /* Nouvelle série de ce signal : un autre entier, et la discontinuité est annoncée. */
                    if (isfinite(g->cycles[z])) g->compteur[z]++;
                    g->cycles[z] = round(p / lambda);
                    g->serie[z] = st->serie[k];
                }
                v->phase[k] = p - g->cycles[z] * lambda;
                v->has_phase[k] = fabs(v->phase[k]) < PHASE_MAX_M;
                v->compteur[k] = g->compteur[z];
            }
        }
        /* La paire doit passer : sans elle, l'utilisateur ne peut rien faire du satellite. */
        if (v->ok && (!v->has_phase[i1] || !v->has_phase[i2] || !v->has_code[i1] || !v->has_code[i2])) v->ok = false;
    }
    /* Satellites qui ne sont plus dans l'état : oubliés. */
    for (size_t q = 0; q < PR_MAX_SATS; q++) {
        if (!d->g[q].used) continue;
        bool vu = false;
        for (size_t ks = 0; ks < e->n_sats; ks++)
            if (gc_sat_cmp(e->sats[ks].sat, d->g[q].sat) == 0) vu = true;
        if (!vu) d->g[q].used = false;
    }
    /* 2. Terme commun de chaque constellation (l'horloge du récepteur virtuel) : la médiane. */
    double h[N_SYS] = {0.0};
    bool has_h[N_SYS] = {false};
    for (int sys = 0; sys < N_SYS; sys++) {
        double v[PR_MAX_SATS];
        size_t n = 0;
        for (size_t ks = 0; ks < e->n_sats; ks++)
            if (env[ks].ok && (int)e->sats[ks].sat.sys % N_SYS == sys) v[n++] = env[ks].horloge;
        if (n == 0) continue;
        qsort(v, n, sizeof *v, cmp_double);
        h[sys] = n % 2 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
        has_h[sys] = true;
    }
    for (size_t ks = 0; ks < e->n_sats; ks++) {
        if (env[ks].ok && fabs(env[ks].horloge - h[e->sats[ks].sat.sys % N_SYS]) >= HORLOGE_MAX_M) env[ks].ok = false;
        if (env[ks].ok)
            b.n_sats++;
        else
            b.n_hors_champ++;
    }
    int64_t semaine;
    double tow;
    ge_epoch_to_gps(e->t, &semaine, &tow);
    sortie s = {0};
    int rc = GC_OK;
    /* 3. En-tête d'époque (privé, sous-type 1). */
    {
        ecrit w = {0};
        w16(&w, (uint16_t)((PR_MSG_REGIONAL << 4) | 1u));
        w64(&w, (uint64_t)e->t.sec);
        w16(&w, (uint16_t)round(e->t.frac * 1e3));
        w16(&w, (uint16_t)e->pivot);
        wf(&w, e->horloge_pivot_s);
        uint8_t n_sys = 0;
        for (int sys = 0; sys < N_SYS; sys++)
            if (has_h[sys]) n_sys++;
        w8(&w, n_sys);
        for (int sys = 0; sys < N_SYS; sys++) {
            if (!has_h[sys]) continue;
            w8(&w, (uint8_t)sys);
            wf(&w, h[sys]);
            w8(&w, e->has_iono_pivot[sys] ? 1 : 0);
            wf(&w, e->iono_pivot_m[sys]);
        }
        w32(&w, (uint32_t)fixe32(e->atmo.lat0 * 180.0 / 3.14159265358979323846, 1e-7));
        w32(&w, (uint32_t)fixe32(e->atmo.lon0 * 180.0 / 3.14159265358979323846, 1e-7));
        size_t n_st = e->atmo.n_stations < PR_MAX_STATIONS ? e->atmo.n_stations : PR_MAX_STATIONS;
        w8(&w, (uint8_t)n_st);
        for (size_t i = 0; i < n_st; i++) {
            w32(&w, (uint32_t)fixe32(e->atmo.nord_km[i], 1e-4));
            w32(&w, (uint32_t)fixe32(e->atmo.est_km[i], 1e-4));
        }
        size_t avant = s.n;
        if (!w.plein) ajouter_trame(&s, w.d, w.n, &b.trames);
        b.octets_entete += s.n - avant;
    }
    /* 4. Horloges, biais de code, biais de phase (IGS SSR), par constellation. */
    for (int sys = 0; sys < N_SYS && rc == GC_OK; sys++) {
        if (!has_h[sys]) continue;
        rc = encoder_ssr(e, env, e->n_sats, (gc_constellation)sys, GC_SSR_CLOCK, h[sys], (uint32_t)tow, &s, &b.trames, &b.octets_horloges);
        if (rc == GC_OK) rc = encoder_ssr(e, env, e->n_sats, (gc_constellation)sys, GC_SSR_CODE_BIAS, 0.0, (uint32_t)tow, &s, &b.trames, &b.octets_code);
        if (rc == GC_OK) rc = encoder_ssr(e, env, e->n_sats, (gc_constellation)sys, GC_SSR_PHASE_BIAS, 0.0, (uint32_t)tow, &s, &b.trames, &b.octets_phase);
    }
    /* 5. Ionosphère par satellite (privé, sous-type 2), en autant de messages qu'il faut. */
    size_t suivant = 0;
    while (rc == GC_OK && suivant < e->atmo.n_iono) {
        ecrit w = {0};
        w16(&w, (uint16_t)((PR_MSG_REGIONAL << 4) | 2u));
        size_t pos_n = w.n;
        w8(&w, 0);
        uint8_t n = 0;
        for (; suivant < e->atmo.n_iono; suivant++) {
            const pr_iono_sat *io = &e->atmo.iono[suivant];
            const envoi_t *v = nullptr;
            for (size_t ks = 0; ks < e->n_sats; ks++)
                if (env[ks].ok && gc_sat_cmp(e->sats[ks].sat, io->sat) == 0) v = &env[ks];
            if (!v) continue;
            size_t taille = 2 + 4 + 4 + 4 + 2 + 1 + 3 * io->n;
            if (w.n + taille > sizeof w.d || n == 255) break;
            w8(&w, (uint8_t)io->sat.sys);
            w8(&w, io->sat.prn);
            w32(&w, (uint32_t)fixe32(io->plan.valeur - v->c, 1e-4));
            w32(&w, (uint32_t)fixe32(io->plan.nord, 1e-7));
            w32(&w, (uint32_t)fixe32(io->plan.est, 1e-7));
            w16(&w, io->has_fermeture && io->fermeture_m < 6.5 ? (uint16_t)round(io->fermeture_m / 1e-4) : SANS_FERMETURE);
            w8(&w, (uint8_t)io->n);
            for (size_t i = 0; i < io->n; i++) {
                w8(&w, (uint8_t)io->station[i]);
                w16(&w, (uint16_t)fixe16(io->residu_m[i], 1e-4));
            }
            n++;
        }
        w.d[pos_n] = n;
        size_t avant = s.n;
        if (n > 0 && !w.plein) ajouter_trame(&s, w.d, w.n, &b.trames);
        b.octets_iono += s.n - avant;
        if (n == 0) break;
    }
    /* 6. Troposphère et fin d'époque (privé, sous-type 3). */
    if (rc == GC_OK) {
        ecrit w = {0};
        const pr_tropo *tr = &e->atmo.tropo;
        w16(&w, (uint16_t)((PR_MSG_REGIONAL << 4) | 3u));
        w8(&w, e->atmo.has_tropo ? 1 : 0);
        w32(&w, (uint32_t)fixe32(tr->h0_m, 1e-2));
        w32(&w, (uint32_t)fixe32(tr->h_min_m, 1e-2));
        w32(&w, (uint32_t)fixe32(tr->h_max_m, 1e-2));
        w16(&w, tr->has_fermeture && tr->fermeture_m < 6.5 ? (uint16_t)round(tr->fermeture_m / 1e-4) : SANS_FERMETURE);
        size_t n = e->atmo.has_tropo ? tr->n : 0;
        w8(&w, (uint8_t)n);
        for (size_t i = 0; i < n; i++) {
            w8(&w, (uint8_t)tr->station[i]);
            w16(&w, (uint16_t)fixe16(tr->zwd_m[i], 1e-4));
        }
        size_t avant = s.n;
        if (!w.plein) ajouter_trame(&s, w.d, w.n, &b.trames);
        b.octets_tropo += s.n - avant;
    }
    free(env);
    if (rc == GC_OK && s.echec) rc = GC_ERR_NOMEM;
    if (rc != GC_OK) {
        free(s.p);
        return rc;
    }
    b.octets = s.n;
    *out = s.p;
    *len = s.n;
    if (bilan) *bilan = b;
    return GC_OK;
}

/* ---- Réception ------------------------------------------------------------------------------------ */

struct pr_reception {
    gc_framer tramage;
    pr_reception_compteurs c;
    pr_etat *en_cours, *pret;
    bool ouverte, has_pret;
    bool has_h[N_SYS];
    double h[N_SYS];
    bool has_horloge[PR_MAX_SATS];
};

int pr_reception_creer(pr_reception **out)
{
    if (!out) return GC_ERR_NULL;
    pr_reception *r = calloc(1, sizeof *r);
    if (r) {
        r->en_cours = calloc(1, sizeof *r->en_cours);
        r->pret = calloc(1, sizeof *r->pret);
    }
    if (!r || !r->en_cours || !r->pret) {
        pr_reception_liberer(r);
        *out = nullptr;
        return GC_ERR_NOMEM;
    }
    gc_framer_init(&r->tramage);
    *out = r;
    return GC_OK;
}

void pr_reception_liberer(pr_reception *r)
{
    if (!r) return;
    gc_framer_free(&r->tramage);
    free(r->en_cours);
    free(r->pret);
    free(r);
}

const pr_reception_compteurs *pr_reception_cumuls(const pr_reception *r) { return r ? &r->c : nullptr; }

bool pr_reception_etat(pr_reception *r, pr_etat *out)
{
    if (!r || !out || !r->has_pret) return false;
    *out = *r->pret;
    r->has_pret = false;
    return true;
}

static pr_etat_sat *sat_en_cours(pr_reception *r, gc_sat sat, size_t *rang)
{
    pr_etat *e = r->en_cours;
    for (size_t k = 0; k < e->n_sats; k++)
        if (gc_sat_cmp(e->sats[k].sat, sat) == 0) {
            if (rang) *rang = k;
            return &e->sats[k];
        }
    if (e->n_sats == PR_MAX_SATS) return nullptr;
    e->sats[e->n_sats] = (pr_etat_sat){.sat = sat};
    if (rang) *rang = e->n_sats;
    return &e->sats[e->n_sats++];
}

static size_t signal_de(pr_etat_sat *s, gc_signal sig)
{
    for (size_t k = 0; k < s->n_sig; k++)
        if (gc_signal_eq(s->sig[k], sig)) return k;
    if (s->n_sig == PR_MAX_SIG) return SIZE_MAX;
    s->sig[s->n_sig] = sig;
    return s->n_sig++;
}

static void recevoir_ssr(pr_reception *r, const gc_ssr_message *m)
{
    if (!r->ouverte) return;
    gc_constellation sys = m->header.constellation;
    for (size_t i = 0; i < m->body.n; i++) {
        if (m->body.kind == GC_SSR_CLOCK) {
            size_t rang = 0;
            pr_etat_sat *s = sat_en_cours(r, gc_sat_new(sys, m->body.v.clock[i].prn), &rang);
            if (!s) continue;
            s->horloge_m = m->body.v.clock[i].c0;
            r->has_horloge[rang] = true;
        } else if (m->body.kind == GC_SSR_CODE_BIAS) {
            const gc_code_bias_entry *en = &m->body.v.code_bias[i];
            pr_etat_sat *s = sat_en_cours(r, gc_sat_new(sys, en->prn), nullptr);
            for (size_t q = 0; s && q < en->n_biases; q++) {
                if (!en->biases[q].has_signal) continue;
                size_t k = signal_de(s, en->biases[q].signal);
                if (k == SIZE_MAX) continue;
                s->has_code[k] = true;
                s->code_m[k] = en->biases[q].bias;
            }
        } else if (m->body.kind == GC_SSR_PHASE_BIAS) {
            const gc_phase_bias_entry *en = &m->body.v.phase_bias[i];
            pr_etat_sat *s = sat_en_cours(r, gc_sat_new(sys, en->prn), nullptr);
            for (size_t q = 0; s && q < en->n_biases; q++) {
                if (!en->biases[q].has_signal) continue;
                size_t k = signal_de(s, en->biases[q].signal);
                if (k == SIZE_MAX) continue;
                s->has_phase[k] = true;
                s->phase_m[k] = en->biases[q].bias;
                /* Le compteur de discontinuité tient lieu de série : il change quand la phase n'est plus continue. */
                s->serie[k] = en->biases[q].discontinuity_counter;
            }
        }
    }
}

static void recevoir_prive(pr_reception *r, const uint8_t *charge, size_t len)
{
    lu l = {.d = charge, .n = len};
    uint16_t tete = r16(&l);
    unsigned sous_type = tete & 0x0Fu;
    pr_etat *e = r->en_cours;
    if (sous_type == 1) {
        if (r->ouverte) r->c.epoques_incompletes++;
        memset(e, 0, sizeof *e);
        memset(r->has_h, 0, sizeof r->has_h);
        memset(r->has_horloge, 0, sizeof r->has_horloge);
        e->t.sec = (int64_t)r64(&l);
        e->t.frac = (double)r16(&l) / 1e3;
        e->pivot = r16(&l);
        e->horloge_pivot_s = rf(&l);
        uint8_t n_sys = r8(&l);
        for (uint8_t i = 0; i < n_sys && !l.court; i++) {
            uint8_t sys = r8(&l);
            double h = rf(&l);
            uint8_t has = r8(&l);
            double pivot = rf(&l);
            if (sys >= N_SYS) continue;
            r->has_h[sys] = true;
            r->h[sys] = h;
            e->has_iono_pivot[sys] = has != 0;
            e->iono_pivot_m[sys] = pivot;
        }
        e->atmo.lat0 = (double)(int32_t)r32(&l) * 1e-7 * 3.14159265358979323846 / 180.0;
        e->atmo.lon0 = (double)(int32_t)r32(&l) * 1e-7 * 3.14159265358979323846 / 180.0;
        uint8_t n_st = r8(&l);
        for (uint8_t i = 0; i < n_st && !l.court; i++) {
            double nord = (double)(int32_t)r32(&l) * 1e-4, est = (double)(int32_t)r32(&l) * 1e-4;
            if (i >= PR_MAX_STATIONS) continue;
            e->atmo.nord_km[i] = nord;
            e->atmo.est_km[i] = est;
            e->atmo.n_stations = (size_t)i + 1;
        }
        e->atmo.t = e->t;
        r->ouverte = !l.court && isfinite(e->horloge_pivot_s);
        if (!r->ouverte) r->c.illisibles++;
        return;
    }
    if (!r->ouverte) return;
    if (sous_type == 2) {
        uint8_t n = r8(&l);
        for (uint8_t i = 0; i < n && !l.court; i++) {
            pr_iono_sat io = {0};
            uint8_t sys = r8(&l);
            io.sat = gc_sat_new((gc_constellation)(sys <= (uint8_t)GC_NAVIC ? sys : 0), r8(&l));
            io.plan.valeur = (double)(int32_t)r32(&l) * 1e-4;
            io.plan.nord = (double)(int32_t)r32(&l) * 1e-7;
            io.plan.est = (double)(int32_t)r32(&l) * 1e-7;
            uint16_t f = r16(&l);
            io.has_fermeture = f != SANS_FERMETURE;
            io.fermeture_m = io.has_fermeture ? (double)f * 1e-4 : 0.0;
            uint8_t ns = r8(&l);
            for (uint8_t q = 0; q < ns && !l.court; q++) {
                uint8_t st = r8(&l);
                double res = (double)(int16_t)r16(&l) * 1e-4;
                if (io.n >= PR_MAX_STATIONS || st >= e->atmo.n_stations) continue;
                io.station[io.n] = st;
                io.residu_m[io.n] = res;
                io.n++;
            }
            if (l.court || sys > (uint8_t)GC_NAVIC || e->atmo.n_iono >= PR_MAX_SATS) continue;
            e->atmo.iono[e->atmo.n_iono++] = io;
        }
        if (l.court) r->c.illisibles++;
        return;
    }
    if (sous_type == 3) {
        pr_tropo *tr = &e->atmo.tropo;
        e->atmo.has_tropo = r8(&l) != 0;
        tr->h0_m = (double)(int32_t)r32(&l) * 1e-2;
        tr->h_min_m = (double)(int32_t)r32(&l) * 1e-2;
        tr->h_max_m = (double)(int32_t)r32(&l) * 1e-2;
        uint16_t f = r16(&l);
        tr->has_fermeture = f != SANS_FERMETURE;
        tr->fermeture_m = tr->has_fermeture ? (double)f * 1e-4 : 0.0;
        uint8_t n = r8(&l);
        for (uint8_t i = 0; i < n && !l.court; i++) {
            uint8_t st = r8(&l);
            double z = (double)(int16_t)r16(&l) * 1e-4;
            if (tr->n >= PR_MAX_STATIONS || st >= e->atmo.n_stations) continue;
            tr->station[tr->n] = st;
            tr->zwd_m[tr->n] = z;
            tr->n++;
        }
        r->ouverte = false;
        if (l.court) {
            r->c.illisibles++;
            return;
        }
        /* Fin d'époque : seuls restent les satellites complets (horloge reçue, constellation connue). */
        size_t garde = 0;
        for (size_t k = 0; k < e->n_sats; k++) {
            int sys = (int)e->sats[k].sat.sys % N_SYS;
            if (!r->has_horloge[k] || !r->has_h[sys]) continue;
            e->sats[k].horloge_m += r->h[sys];
            e->sats[garde++] = e->sats[k];
        }
        e->n_sats = garde;
        e->n_bases = e->atmo.n_stations;
        *r->pret = *e;
        r->has_pret = true;
        r->c.epoques++;
    }
}

int pr_reception_pousser(pr_reception *r, const uint8_t *octets, size_t n)
{
    if (!r || (!octets && n)) return GC_ERR_NULL;
    if (n == 0) return GC_OK;
    int rc = gc_framer_push(&r->tramage, octets, n);
    if (rc != GC_OK) return rc;
    r->c.octets += n;
    gc_frame trame;
    while (gc_framer_next_frame(&r->tramage, &trame) == GC_OK) {
        r->c.trames++;
        size_t debut = 0, len = 0;
        gc_frame_payload(trame.raw, trame.len, &debut, &len);
        const uint8_t *charge = trame.raw + debut;
        uint16_t type = gc_msg_type(charge, len);
        if (type == PR_MSG_REGIONAL) {
            recevoir_prive(r, charge, len);
        } else if (type == GC_IGS_SSR_MSG) {
            gc_ssr_message m;
            memset(&m, 0, sizeof m);
            int rd = gc_decode_ssr(charge, len, &m);
            if (rd == GC_OK) {
                recevoir_ssr(r, &m);
                gc_ssr_message_free(&m);
            } else if (rd == GC_ERR_NOMEM) {
                return rd;
            } else {
                r->c.illisibles++;
            }
        }
    }
    r->c.crc_faux = r->tramage.crc_errors;
    return GC_OK;
}
