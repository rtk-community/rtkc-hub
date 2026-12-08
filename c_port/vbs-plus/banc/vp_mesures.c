#define _POSIX_C_SOURCE 200809L
#include "vp_mesures.h"

#include <inttypes.h>
#include <math.h>
#include <string.h>

#include "gnss_codec/gc_common.h"

static const double BORNES_KM[VP_N_TRANCHES - 1] = {5.0, 10.0, 15.0, 20.0, 30.0, 40.0, 50.0, 75.0, 100.0};
static const char *const NOMS[VP_N_TRANCHES] = {"0–5 km",   "5–10 km",  "10–15 km", "15–20 km",
                                                "20–30 km", "30–40 km", "40–50 km", "50–75 km",
                                                "75–100 km", "> 100 km"};

size_t vp_tranche(double km)
{
    if (!(km > 0.0)) return 0;
    for (size_t k = 0; k < VP_N_TRANCHES - 1; k++)
        if (km < BORNES_KM[k]) return k;
    return VP_N_TRANCHES - 1;
}

const char *vp_tranche_nom(size_t k) { return k < VP_N_TRANCHES ? NOMS[k] : nullptr; }

void vp_noter_sans_correction(vp_mesure *m, bool debut_de_trou)
{
    m->epoques++;
    m->sans_correction++;
    if (debut_de_trou) m->trous++;
}

void vp_noter_sans_solution(vp_mesure *m) { m->epoques++; }

/* Case d'un histogramme pour une valeur positive (non finie : dernière case). */
static size_t case_de(double v, double pas, size_t n)
{
    if (!(v >= 0.0)) return n;
    double c = floor(v / pas);
    if (!(c < (double)n)) return n;
    return (size_t)c;
}

void vp_noter_solution(vp_mesure *m, bool fixee, const double err_enu[3], const double sigma_enu[3])
{
    m->epoques++;
    m->solutions++;
    if (!fixee) return;
    m->fixees++;
    double h = hypot(err_enu[0], err_enu[1]), v = fabs(err_enu[2]);
    if (!(h <= VP_FAUSSE_PLAN_M) || !(v <= VP_FAUSSE_HAUT_M)) m->fausses++;
    bool hors = false;
    for (int z = 0; z < 3; z++)
        if (!(fabs(err_enu[z]) <= VP_SIGMAS * sigma_enu[z])) hors = true;
    if (hors) m->hors_sigma++;
    if (isfinite(h) && isfinite(v)) {
        m->somme_h2 += h * h;
        m->somme_v2 += v * v;
    }
    m->hist_h[case_de(h, 1e-3, VP_HIST_MM)]++;
    m->hist_v[case_de(v, 1e-3, VP_HIST_MM)]++;
}

void vp_noter_depart(vp_mesure *m, bool has_ttff, double ttff_s)
{
    m->departs++;
    if (!has_ttff) {
        m->departs_sans_fix++;
        return;
    }
    m->hist_ttff[case_de(ttff_s, 1.0, VP_HIST_S)]++;
}

void vp_ajouter(vp_mesure *d, const vp_mesure *s)
{
    d->epoques += s->epoques;
    d->sans_correction += s->sans_correction;
    d->trous += s->trous;
    d->solutions += s->solutions;
    d->fixees += s->fixees;
    d->fausses += s->fausses;
    d->hors_sigma += s->hors_sigma;
    d->bascules += s->bascules;
    d->departs += s->departs;
    d->departs_sans_fix += s->departs_sans_fix;
    d->somme_h2 += s->somme_h2;
    d->somme_v2 += s->somme_v2;
    for (size_t k = 0; k <= VP_HIST_MM; k++) {
        d->hist_h[k] += s->hist_h[k];
        d->hist_v[k] += s->hist_v[k];
    }
    for (size_t k = 0; k <= VP_HIST_S; k++) d->hist_ttff[k] += s->hist_ttff[k];
}

int vp_centile(const uint64_t *hist, size_t n, double pas, double p, double *out)
{
    if (!hist || !out) return GC_ERR_NULL;
    uint64_t total = 0;
    for (size_t k = 0; k <= n; k++) total += hist[k];
    if (total == 0) return GC_NONE;
    double rang = ceil(p * (double)total);
    if (rang < 1.0) rang = 1.0;
    uint64_t cumul = 0;
    for (size_t k = 0; k <= n; k++) {
        cumul += hist[k];
        if ((double)cumul >= rang) {
            *out = (double)(k + 1) * pas;
            return GC_OK;
        }
    }
    *out = (double)(n + 1) * pas;
    return GC_OK;
}

void vp_resumer(const vp_mesure *m, vp_resume *r)
{
    *r = (vp_resume){0};
    if (m->epoques > 0) r->taux_fix = (double)m->fixees / (double)m->epoques;
    if (m->fixees > 0) {
        r->fausses_10000 = 1e4 * (double)m->fausses / (double)m->fixees;
        r->rms_h_m = sqrt(m->somme_h2 / (double)m->fixees);
        r->rms_v_m = sqrt(m->somme_v2 / (double)m->fixees);
        r->has_erreurs = vp_centile(m->hist_h, VP_HIST_MM, 1e-3, 0.95, &r->p95_h_m) == GC_OK &&
                         vp_centile(m->hist_v, VP_HIST_MM, 1e-3, 0.95, &r->p95_v_m) == GC_OK;
    }
    /* Médiane sur tous les départs : un départ sans fixation compte comme « plus de 600 s ». */
    if (m->departs > 0) {
        uint64_t rang = (m->departs + 1) / 2, cumul = 0;
        for (size_t k = 0; k <= VP_HIST_S; k++) {
            cumul += m->hist_ttff[k];
            if (cumul >= rang) {
                r->has_ttff = true;
                r->ttff_median_s = (double)k;
                break;
            }
        }
    }
}

/* ---- Fichier de compteurs ---------------------------------------------------------------- */

static bool ecrire_hist(FILE *f, const char *nom, const uint64_t *h, size_t n)
{
    if (fprintf(f, " %s", nom) < 0) return false;
    size_t non_nuls = 0;
    for (size_t k = 0; k <= n; k++) non_nuls += h[k] != 0;
    if (fprintf(f, " %zu", non_nuls) < 0) return false;
    for (size_t k = 0; k <= n; k++)
        if (h[k] != 0 && fprintf(f, " %zu:%" PRIu64, k, h[k]) < 0) return false;
    return true;
}

int vp_table_ecrire(const vp_table *t, const char *const *scenarios, size_t ns, const char *const *voies, size_t nv,
                    FILE *f)
{
    if (!t || !scenarios || !voies || !f) return GC_ERR_NULL;
    if (ns > VP_MAX_SCENARIOS || nv > VP_MAX_VOIES) return GC_ERR_ARG;
    if (fprintf(f, "vbs-plus-banc/1\n") < 0) return GC_ERR_DOMAIN;
    for (size_t s = 0; s < ns; s++)
        for (size_t v = 0; v < nv; v++)
            for (size_t k = 0; k < VP_N_TRANCHES; k++) {
                const vp_mesure *m = &t->m[s][v][k];
                if (m->epoques == 0 && m->departs == 0 && m->bascules == 0) continue;
                if (fprintf(f,
                            "%s %s %zu %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64
                            " %" PRIu64 " %" PRIu64 " %" PRIu64 " %.17g %.17g",
                            scenarios[s], voies[v], k, m->epoques, m->sans_correction, m->trous, m->solutions, m->fixees,
                            m->fausses, m->hors_sigma, m->bascules, m->departs, m->departs_sans_fix, m->somme_h2,
                            m->somme_v2) < 0)
                    return GC_ERR_DOMAIN;
                if (!ecrire_hist(f, "h", m->hist_h, VP_HIST_MM) || !ecrire_hist(f, "v", m->hist_v, VP_HIST_MM) ||
                    !ecrire_hist(f, "t", m->hist_ttff, VP_HIST_S) || fputc('\n', f) == EOF)
                    return GC_ERR_DOMAIN;
            }
    return GC_OK;
}

static bool rang_de(const char *nom, const char *const *noms, size_t n, size_t *out)
{
    for (size_t k = 0; k < n; k++)
        if (strcmp(nom, noms[k]) == 0) {
            *out = k;
            return true;
        }
    return false;
}

static bool lire_hist(FILE *f, char lettre, uint64_t *h, size_t n)
{
    char nom[8];
    size_t non_nuls;
    if (fscanf(f, " %7s %zu", nom, &non_nuls) != 2 || nom[0] != lettre || nom[1] != '\0' || non_nuls > n + 1)
        return false;
    for (size_t q = 0; q < non_nuls; q++) {
        size_t k;
        uint64_t v;
        if (fscanf(f, " %zu:%" SCNu64, &k, &v) != 2 || k > n) return false;
        h[k] += v;
    }
    return true;
}

int vp_table_lire(vp_table *t, const char *const *scenarios, size_t ns, const char *const *voies, size_t nv, FILE *f)
{
    if (!t || !scenarios || !voies || !f) return GC_ERR_NULL;
    if (ns > VP_MAX_SCENARIOS || nv > VP_MAX_VOIES) return GC_ERR_ARG;
    char entete[32];
    if (fscanf(f, " %31s", entete) != 1 || strcmp(entete, "vbs-plus-banc/1") != 0) return GC_ERR_DOMAIN;
    for (;;) {
        char sc[64], vo[64];
        int lu = fscanf(f, " %63s %63s", sc, vo);
        if (lu == EOF) return GC_OK;
        size_t s, v, k;
        if (lu != 2 || !rang_de(sc, scenarios, ns, &s) || !rang_de(vo, voies, nv, &v)) return GC_ERR_DOMAIN;
        vp_mesure a = {0};
        if (fscanf(f,
                   " %zu %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64
                   " %" SCNu64 " %" SCNu64 " %lg %lg",
                   &k, &a.epoques, &a.sans_correction, &a.trous, &a.solutions, &a.fixees, &a.fausses, &a.hors_sigma,
                   &a.bascules, &a.departs, &a.departs_sans_fix, &a.somme_h2, &a.somme_v2) != 13 ||
            k >= VP_N_TRANCHES)
            return GC_ERR_DOMAIN;
        if (!lire_hist(f, 'h', a.hist_h, VP_HIST_MM) || !lire_hist(f, 'v', a.hist_v, VP_HIST_MM) ||
            !lire_hist(f, 't', a.hist_ttff, VP_HIST_S))
            return GC_ERR_DOMAIN;
        vp_ajouter(&t->m[s][v][k], &a);
    }
}

/* ---- Tableau Markdown -------------------------------------------------------------------- */

static const char ENTETE[] =
    "Époques | Fixées | Fausses | Fausses / 10 000 | Hors 3σ | 1re fixation | Départs sans fixation | "
    "RMS plan / hauteur (mm) | 95 %% plan / hauteur (mm) | Bascules | Sans correction (coupures) |\n";
static const char TRAITS[] = "---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|\n";

static bool ligne(FILE *f, const char *a, const char *b, const vp_mesure *m)
{
    vp_resume r;
    vp_resumer(m, &r);
    char ttff[32], rms[48], p95[48];
    if (r.has_ttff && r.ttff_median_s < (double)VP_HIST_S)
        snprintf(ttff, sizeof ttff, "%.0f s", r.ttff_median_s);
    else
        snprintf(ttff, sizeof ttff, "%s", m->departs ? "> 600 s" : "–");
    if (r.has_erreurs) {
        snprintf(rms, sizeof rms, "%.1f / %.1f", 1e3 * r.rms_h_m, 1e3 * r.rms_v_m);
        snprintf(p95, sizeof p95, "%.0f / %.0f", 1e3 * r.p95_h_m, 1e3 * r.p95_v_m);
    } else {
        snprintf(rms, sizeof rms, "–");
        snprintf(p95, sizeof p95, "–");
    }
    return fprintf(f,
                   "| %s | %s | %" PRIu64 " | %.1f %% | %" PRIu64 " | %.1f | %" PRIu64 " | %s | %" PRIu64 " sur %" PRIu64
                   " | %s | %s | %" PRIu64 " | %" PRIu64 " (%" PRIu64 ") |\n",
                   a, b, m->epoques, 100.0 * r.taux_fix, m->fausses, r.fausses_10000, m->hors_sigma, ttff,
                   m->departs_sans_fix, m->departs, rms, p95, m->bascules, m->sans_correction, m->trous) >= 0;
}

int vp_table_markdown(const vp_table *t, size_t s, const char *const *voies, size_t nv, FILE *f)
{
    if (!t || !voies || !f) return GC_ERR_NULL;
    if (nv > VP_MAX_VOIES || (s != SIZE_MAX && s >= VP_MAX_SCENARIOS)) return GC_ERR_ARG;
    if (fprintf(f, "| Tranche | Voie | ") < 0 || fprintf(f, ENTETE) < 0 || fprintf(f, "|---|---|%s", TRAITS) < 0)
        return GC_ERR_DOMAIN;
    for (size_t k = 0; k < VP_N_TRANCHES; k++)
        for (size_t v = 0; v < nv; v++) {
            vp_mesure m = {0};
            if (s == SIZE_MAX) {
                for (size_t q = 0; q < VP_MAX_SCENARIOS; q++) vp_ajouter(&m, &t->m[q][v][k]);
            } else {
                m = t->m[s][v][k];
            }
            if (m.epoques == 0) continue;
            if (!ligne(f, NOMS[k], voies[v], &m)) return GC_ERR_DOMAIN;
        }
    return GC_OK;
}

int vp_table_markdown_scenarios(const vp_table *t, const char *const *scenarios, size_t ns, const char *const *voies,
                                size_t nv, FILE *f)
{
    if (!t || !scenarios || !voies || !f) return GC_ERR_NULL;
    if (ns > VP_MAX_SCENARIOS || nv > VP_MAX_VOIES) return GC_ERR_ARG;
    if (fprintf(f, "| Scénario | Voie | ") < 0 || fprintf(f, ENTETE) < 0 || fprintf(f, "|---|---|%s", TRAITS) < 0)
        return GC_ERR_DOMAIN;
    for (size_t s = 0; s < ns; s++)
        for (size_t v = 0; v < nv; v++) {
            vp_mesure m = {0};
            for (size_t k = 0; k < VP_N_TRANCHES; k++) vp_ajouter(&m, &t->m[s][v][k]);
            if (m.epoques == 0) continue;
            if (!ligne(f, scenarios[s], voies[v], &m)) return GC_ERR_DOMAIN;
        }
    return GC_OK;
}
