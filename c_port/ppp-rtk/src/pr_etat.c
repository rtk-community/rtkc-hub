/* PPP-RTK régional : état du réseau et station virtuelle d'état (voir pr_etat.h). */
#include "ppp_rtk/pr_etat.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_common.h"
#include "gnss_codec/gc_sat.h"
#include "gnss_engine/ge_models.h"
#include "gnss_engine/ge_time.h"
#include "gnss_vrs/gv_tropo.h"

#define PI 3.14159265358979323846
#define N_SYS 8
/* Écart-type prêté au retard humide d'une base, pour le modèle régional. */
#define SIGMA_ZWD_BASE_M 0.003

void pr_reglages_etat_defaut(pr_reglages_etat *r)
{
    if (!r) return;
    *r = (pr_reglages_etat){.masque_deg = 10.0,
                            .sigma_nd_m = 0.006,
                            .rejet_sigma = 4.0,
                            .rejet_min_m = 0.02,
                            .rejet_phase_m = 0.03,
                            .rejet_code_m = 5.0,
                            .bases_min = 3,
                            .sats_min = 5,
                            .iono_max_m = 0.3 * PR_TECU_L1_M,
                            .zwd_max_m = 0.03};
}

int pr_modele_mesure(const ge_nav_store *nav, gc_sat sat, ge_epoch t_vrai, const double position[3], double *modele_m, double *el_rad,
                     double *mw)
{
    if (!nav || !position || !modele_m || !el_rad) return GC_ERR_NULL;
    double tau = 0.075, r = 0.0, e[3], pos[3], dts = 0.0;
    for (int k = 0; k < 3; k++) {
        ge_epoch tx = ge_epoch_add_secs(t_vrai, -tau);
        const ge_ephemeris *eph = ge_nav_store_select(nav, sat, tx);
        if (!eph) return GC_NONE;
        ge_sat_state st = ge_eph_state(eph, tx);
        if (!isfinite(st.pos[0]) || !isfinite(st.pos[1]) || !isfinite(st.pos[2])) return GC_NONE;
        r = ge_geometric_range(position, st.pos, e, pos);
        if (!isfinite(r) || r < 1.0e6) return GC_NONE;
        /* Horloge radiodiffusée et correction relativiste périodique. */
        dts = ge_eph_clock(eph, tx) - 2.0 * (st.pos[0] * st.vel[0] + st.pos[1] * st.vel[1] + st.pos[2] * st.vel[2]) / (GC_C * GC_C);
        tau = r / GC_C;
    }
    ge_geodetic g = ge_geodetic_from_ecef(position);
    double az, el;
    ge_azimuth_elevation(&g, position, pos, &az, &el);
    if (!(el > 0.0)) return GC_NONE;
    double doy = ge_day_of_year(t_vrai), mh, m;
    ge_niell_mapping(&g, el, doy, &mh, &m);
    *modele_m = r - GC_C * dts + gv_tropo_incline(&g, el, doy);
    *el_rad = el;
    if (mw) *mw = m;
    return isfinite(*modele_m) ? GC_OK : GC_NONE;
}

/* ---- Mesures d'une base, mises au niveau commun ------------------------------------------------- */

typedef struct {
    size_t base;
    gc_sat sat;
    double el, mw;
    size_t n_sig;
    gc_signal sig[PR_MAX_SIG];
    double f[PR_MAX_SIG];
    bool has_p[PR_MAX_SIG], has_l[PR_MAX_SIG];
    double zp[PR_MAX_SIG], zl[PR_MAX_SIG]; /* code et phase (m) moins le modèle */
    bool has_comb, actif;
    uint8_t bande1, bande2; /* la paire de bandes de la combinaison */
    double f_ref;    /* fréquence de référence de l'ionosphère (la première de la paire) */
    double iono, nd; /* retard ionosphérique sur f_ref, et combinaison sans ionosphère (m), à des constantes près */
} mes_t;

static int cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y ? 1 : 0;
}

static double mediane(double *v, size_t n)
{
    if (n == 0) return NAN;
    qsort(v, n, sizeof *v, cmp_double);
    return n % 2 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

/* Mesures d'une base : horloge du récepteur d'après les codes, puis mesure moins modèle signal par signal. */
/* `paires` (n_paires) : les mesures du pivot ; une autre base ne forme, pour chaque satellite, que la paire
 * de bandes du pivot (sinon ses constantes d'ambiguïté ne seraient pas celles des autres bases). Nul pour
 * le pivot lui-même : les deux plus hautes fréquences dont la phase a son niveau. `horloge_s` reçoit
 * l'horloge du récepteur lue sur les codes. */
[[nodiscard]] static int mesurer_base(const pr_reglages_etat *r, size_t b, const double pos[3], const ge_epoch_obs *obs, const vp_niveau *niveau,
                                      const ge_nav_store *nav, const mes_t *paires, size_t n_paires, mes_t **mes, size_t *n, size_t *cap,
                                      double *horloge_s)
{
    double ecarts[128];
    size_t ne = 0;
    for (size_t i = 0; i < obs->n_sats && ne < 128; i++) {
        double m, el;
        if (pr_modele_mesure(nav, obs->sats[i].sat, obs->t, pos, &m, &el, nullptr) != GC_OK) continue;
        for (size_t q = 0; q < obs->sats[i].n_signals; q++)
            if (obs->sats[i].signals[q].has_code) {
                ecarts[ne++] = (obs->sats[i].signals[q].code - m) / GC_C;
                break;
            }
    }
    double dt = mediane(ecarts, ne);
    if (!isfinite(dt) || fabs(dt) > 0.5) dt = 0.0;
    if (horloge_s) *horloge_s = dt;
    ge_epoch t_vrai = ge_epoch_add_secs(obs->t, -dt);
    double masque = r->masque_deg * PI / 180.0;
    for (size_t i = 0; i < obs->n_sats; i++) {
        const ge_sat_obs *so = &obs->sats[i];
        mes_t m = {.base = b, .sat = so->sat, .actif = true};
        double modele;
        if (pr_modele_mesure(nav, so->sat, t_vrai, pos, &modele, &m.el, &m.mw) != GC_OK || m.el < masque) continue;
        for (size_t q = 0; q < so->n_signals && m.n_sig < PR_MAX_SIG; q++) {
            const ge_obs_signal *sg = &so->signals[q];
            double f;
            if (gc_frequency(so->sat.sys, sg->sig.band, so->has_glo_channel, so->glo_channel, &f) != GC_OK) continue;
            size_t k = m.n_sig;
            int64_t niv = 0;
            uint32_t serie = 0;
            bool has_l = sg->has_phase && isfinite(sg->phase) && !sg->half_cycle && niveau && vp_niveau_de(niveau, b, so->sat, sg->sig, &niv, &serie);
            bool has_p = sg->has_code && isfinite(sg->code);
            if (!has_l && !has_p) continue;
            m.sig[k] = sg->sig;
            m.f[k] = f;
            m.has_l[k] = has_l;
            m.has_p[k] = has_p;
            if (has_l) m.zl[k] = (sg->phase - (double)niv) * GC_C / f - modele;
            if (has_p) m.zp[k] = sg->code - modele;
            m.n_sig++;
        }
        /* Paire de fréquences : les deux plus hautes fréquences distinctes dont la phase a son niveau ;
         * pour une autre base que le pivot, la paire du pivot pour ce satellite. */
        int i1 = -1, i2 = -1;
        if (paires) {
            for (size_t z = 0; z < n_paires; z++) {
                if (!paires[z].has_comb || gc_sat_cmp(paires[z].sat, so->sat) != 0) continue;
                for (size_t k = 0; k < m.n_sig; k++) {
                    if (!m.has_l[k]) continue;
                    if (m.sig[k].band == paires[z].bande1 && i1 < 0) i1 = (int)k;
                    if (m.sig[k].band == paires[z].bande2 && i2 < 0) i2 = (int)k;
                }
            }
            if (i1 < 0 || i2 < 0) i1 = i2 = -1;
        } else {
            for (size_t k = 0; k < m.n_sig; k++) {
                if (!m.has_l[k]) continue;
                if (i1 < 0 || m.f[k] > m.f[i1]) i1 = (int)k;
            }
            for (size_t k = 0; k < m.n_sig; k++) {
                if (!m.has_l[k] || i1 < 0 || fabs(m.f[k] - m.f[i1]) < 1.0e6) continue;
                if (i2 < 0 || m.f[k] > m.f[i2]) i2 = (int)k;
            }
        }
        if (i1 >= 0 && i2 >= 0) {
            m.bande1 = m.sig[i1].band;
            m.bande2 = m.sig[i2].band;
            double gamma = (m.f[i1] / m.f[i2]) * (m.f[i1] / m.f[i2]);
            m.has_comb = true;
            m.f_ref = m.f[i1];
            m.iono = (m.zl[i1] - m.zl[i2]) / (gamma - 1.0);
            m.nd = (gamma * m.zl[i1] - m.zl[i2]) / (gamma - 1.0);
        }
        if (m.n_sig == 0) continue;
        if (*n == *cap) {
            size_t c = *cap ? 2 * *cap : 128;
            mes_t *p = realloc(*mes, c * sizeof *p);
            if (!p) return GC_ERR_NOMEM;
            *mes = p;
            *cap = c;
        }
        (*mes)[(*n)++] = m;
    }
    return GC_OK;
}

/* Résout a·x = b (ordre n) par élimination de Gauss à pivot partiel ; x dans b. */
static bool resoudre(double *a, double *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        size_t p = i;
        for (size_t k = i + 1; k < n; k++)
            if (fabs(a[k * n + i]) > fabs(a[p * n + i])) p = k;
        if (!(fabs(a[p * n + i]) > 1e-12)) return false;
        if (p != i) {
            for (size_t j = 0; j < n; j++) {
                double t = a[i * n + j];
                a[i * n + j] = a[p * n + j];
                a[p * n + j] = t;
            }
            double t = b[i];
            b[i] = b[p];
            b[p] = t;
        }
        for (size_t k = i + 1; k < n; k++) {
            double f = a[k * n + i] / a[i * n + i];
            if (f == 0.0) continue;
            for (size_t j = i; j < n; j++) a[k * n + j] -= f * a[i * n + j];
            b[k] -= f * b[i];
        }
    }
    for (size_t i = n; i-- > 0;) {
        double s = b[i];
        for (size_t j = i + 1; j < n; j++) s -= a[i * n + j] * b[j];
        b[i] = s / a[i * n + i];
    }
    return true;
}

static size_t rang_sat(const pr_etat *e, gc_sat sat)
{
    for (size_t k = 0; k < e->n_sats; k++)
        if (gc_sat_cmp(e->sats[k].sat, sat) == 0) return k;
    return SIZE_MAX;
}

/* Décomposition « terme du satellite + terme de la base » d'une grandeur x(base, satellite), le terme
 * du pivot tenu à zéro ; une mesure à plus de `rejet` de l'accord est écartée. `terme` (par satellite de
 * l'état) reçoit le résultat, `has` dit s'il existe. */
static void decomposer(const double *x, const bool *has_x, const mes_t *mes, size_t n_mes, const pr_etat *e, size_t n_bases, size_t pivot,
                       double rejet, double *terme, bool *has, double *biais, bool *garde)
{
    for (size_t q = 0; q < n_mes; q++) garde[q] = has_x[q];
    for (int tour = 0; tour < 6; tour++) {
        for (size_t b = 0; b < n_bases; b++) biais[b] = 0.0;
        /* Moyennes alternées, sans référence imposée (elles convergent alors en quelques tours) ; la
         * référence (biais du pivot nul) est posée après. */
        for (int it = 0; it < 40; it++) {
            for (size_t k = 0; k < e->n_sats; k++) {
                double s = 0.0;
                size_t c = 0;
                for (size_t q = 0; q < n_mes; q++)
                    if (garde[q] && rang_sat(e, mes[q].sat) == k) {
                        s += x[q] - biais[mes[q].base];
                        c++;
                    }
                has[k] = c > 0;
                terme[k] = c ? s / (double)c : 0.0;
            }
            for (size_t b = 0; b < n_bases; b++) {
                double s = 0.0;
                size_t c = 0;
                for (size_t q = 0; q < n_mes; q++) {
                    size_t k = rang_sat(e, mes[q].sat);
                    if (garde[q] && mes[q].base == b && k != SIZE_MAX && has[k]) {
                        s += x[q] - terme[k];
                        c++;
                    }
                }
                biais[b] = c ? s / (double)c : 0.0;
            }
        }
        double ref = biais[pivot];
        for (size_t b = 0; b < n_bases; b++) biais[b] -= ref;
        for (size_t k = 0; k < e->n_sats; k++) terme[k] += ref;
        double pire = rejet;
        size_t ipire = SIZE_MAX;
        for (size_t q = 0; q < n_mes; q++) {
            size_t k = rang_sat(e, mes[q].sat);
            if (!garde[q] || k == SIZE_MAX || !has[k]) continue;
            double res = fabs(x[q] - terme[k] - biais[mes[q].base]);
            if (res > pire) {
                pire = res;
                ipire = q;
            }
        }
        if (ipire == SIZE_MAX) break;
        garde[ipire] = false;
    }
    for (size_t k = 0; k < e->n_sats; k++) {
        size_t c = 0;
        for (size_t q = 0; q < n_mes; q++)
            if (garde[q] && rang_sat(e, mes[q].sat) == k) c++;
        if (c == 0) has[k] = false;
    }
}

int pr_etat_estimer(const pr_reglages_etat *r, const pr_reglages_modele *rm, const ge_net_core *core, const ge_epoch_obs *const *bases,
                    const bool *utiles, size_t n_bases, const vp_niveau *niveau, const ge_nav_store *nav, size_t pivot, pr_etat *out)
{
    if (!r || !rm || !core || !bases || !niveau || !nav || !out) return GC_ERR_NULL;
    if (n_bases > core->n_stations) n_bases = core->n_stations;
    if (n_bases > PR_MAX_STATIONS) n_bases = PR_MAX_STATIONS;
    if (pivot >= n_bases || !bases[pivot] || (utiles && !utiles[pivot])) return GC_NONE;
    memset(out, 0, sizeof *out);
    out->t = bases[pivot]->t;
    out->pivot = pivot;
    mes_t *mes = nullptr;
    size_t n_mes = 0, cap = 0;
    int rc = GC_OK;
    /* Le pivot d'abord : il fixe, pour chaque satellite, la paire de bandes de tout le réseau. */
    rc = mesurer_base(r, pivot, core->stations[pivot].marker, bases[pivot], niveau, nav, nullptr, 0, &mes, &n_mes, &cap, &out->horloge_pivot_s);
    size_t n_pivot = n_mes;
    for (size_t b = 0; b < n_bases && rc == GC_OK; b++) {
        if (b == pivot || !bases[b] || (utiles && !utiles[b])) continue;
        size_t avant = n_mes;
        mes_t *paires = malloc((n_pivot ? n_pivot : 1) * sizeof *paires);
        if (!paires) {
            rc = GC_ERR_NOMEM;
            break;
        }
        memcpy(paires, mes, n_pivot * sizeof *paires);
        rc = mesurer_base(r, b, core->stations[b].marker, bases[b], niveau, nav, paires, n_pivot, &mes, &n_mes, &cap, nullptr);
        free(paires);
        /* Une base qui n'a presque rien à dire n'entre pas dans l'état. */
        size_t combs = 0;
        for (size_t q = avant; q < n_mes; q++)
            if (mes[q].has_comb) combs++;
        if (combs < r->sats_min && b != pivot) n_mes = avant;
    }
    double *a = nullptr, *bb = nullptr, *x = nullptr, *terme = nullptr, *biais = nullptr;
    bool *has_x = nullptr, *garde = nullptr;
    pr_oblique *obl = nullptr;
    if (rc != GC_OK || n_mes == 0) goto fin;

    /* 1. Satellites de l'état : ceux que le pivot et assez de bases portent avec leurs deux fréquences. */
    for (size_t q = 0; q < n_mes; q++) {
        if (!mes[q].has_comb || rang_sat(out, mes[q].sat) != SIZE_MAX || out->n_sats == PR_MAX_SATS) continue;
        size_t c = 0;
        for (size_t z = 0; z < n_mes; z++)
            if (mes[z].has_comb && gc_sat_cmp(mes[z].sat, mes[q].sat) == 0) c++;
        if (c < r->bases_min) continue;
        out->sats[out->n_sats++] = (pr_etat_sat){.sat = mes[q].sat, .n_bases = c};
    }
    bool vues[PR_MAX_STATIONS] = {false};
    for (size_t q = 0; q < n_mes; q++)
        if (mes[q].has_comb && rang_sat(out, mes[q].sat) != SIZE_MAX) vues[mes[q].base] = true;
    for (size_t b = 0; b < n_bases; b++)
        if (vues[b]) out->n_bases++;
    if (out->n_sats < r->sats_min || out->n_bases < r->bases_min || !vues[pivot]) {
        rc = GC_NONE;
        goto fin;
    }

    /* 2. Part non dispersive : terme du satellite + horloge de la base (par constellation, nulle au
     * pivot) + retard humide de la base (somme nulle sur les bases) × fonction de projection. */
    size_t ns = out->n_sats, ng = n_bases * N_SYS, nx = ns + ng + n_bases;
    a = malloc(nx * nx * sizeof *a);
    bb = malloc(nx * sizeof *bb);
    double g[PR_MAX_STATIONS][N_SYS], zwd[PR_MAX_STATIONS];
    if (!a || !bb) {
        rc = GC_ERR_NOMEM;
        goto fin;
    }
    bool ok = false;
    for (int tour = 0; tour < 12; tour++) {
        memset(a, 0, nx * nx * sizeof *a);
        memset(bb, 0, nx * sizeof *bb);
        double fort = 1.0 / (1e-4 * 1e-4);
        for (size_t q = 0; q < n_mes; q++) {
            size_t k = rang_sat(out, mes[q].sat);
            if (!mes[q].actif || !mes[q].has_comb || k == SIZE_MAX) continue;
            size_t idx[3] = {k, ns + mes[q].base * N_SYS + (size_t)mes[q].sat.sys % N_SYS, ns + ng + mes[q].base};
            double h[3] = {1.0, 1.0, mes[q].mw};
            double sigma = r->sigma_nd_m / fmax(sin(mes[q].el), 0.1), w = 1.0 / (sigma * sigma);
            for (int i = 0; i < 3; i++) {
                for (int j = 0; j < 3; j++) a[idx[i] * nx + idx[j]] += w * h[i] * h[j];
                bb[idx[i]] += w * h[i] * mes[q].nd;
            }
        }
        /* Références : horloges du pivot à zéro, inconnues sans mesure à zéro, somme des retards humides nulle. */
        for (size_t i = 0; i < nx; i++) {
            bool pivot_g = i >= ns && i < ns + ng && (i - ns) / N_SYS == pivot;
            if (pivot_g || a[i * nx + i] == 0.0) a[i * nx + i] += fort;
        }
        for (size_t i = 0; i < n_bases; i++)
            for (size_t j = 0; j < n_bases; j++)
                if (vues[i] && vues[j]) a[(ns + ng + i) * nx + ns + ng + j] += fort;
        if (!resoudre(a, bb, nx)) break;
        for (size_t b = 0; b < n_bases; b++) {
            for (int s = 0; s < N_SYS; s++) g[b][s] = bb[ns + b * N_SYS + (size_t)s];
            zwd[b] = bb[ns + ng + b];
        }
        double pire = 0.0;
        size_t ipire = SIZE_MAX;
        for (size_t q = 0; q < n_mes; q++) {
            size_t k = rang_sat(out, mes[q].sat);
            if (!mes[q].actif || !mes[q].has_comb || k == SIZE_MAX) continue;
            double res = fabs(mes[q].nd - bb[k] - g[mes[q].base][mes[q].sat.sys % N_SYS] - zwd[mes[q].base] * mes[q].mw);
            double norme = res * fmax(sin(mes[q].el), 0.1) / r->sigma_nd_m;
            if (norme > r->rejet_sigma && res > r->rejet_min_m && norme > pire) {
                pire = norme;
                ipire = q;
            }
        }
        if (ipire == SIZE_MAX) {
            ok = true;
            break;
        }
        mes[ipire].actif = false;
        out->n_rejets++;
    }
    if (!ok) {
        rc = GC_NONE;
        goto fin;
    }
    for (size_t k = 0; k < ns; k++) {
        pr_etat_sat *s = &out->sats[k];
        s->horloge_m = bb[k];
        double somme = 0.0;
        size_t c = 0;
        for (size_t q = 0; q < n_mes; q++) {
            if (!mes[q].actif || !mes[q].has_comb || rang_sat(out, mes[q].sat) != k) continue;
            double res = mes[q].nd - bb[k] - g[mes[q].base][mes[q].sat.sys % N_SYS] - zwd[mes[q].base] * mes[q].mw;
            somme += res * res;
            c++;
        }
        s->n_bases = c;
        s->ecart_m = c ? sqrt(somme / (double)c) : 0.0;
    }

    /* 3. Modèle régional : ionosphère oblique par satellite, retard humide par base. */
    obl = calloc(n_mes, sizeof *obl);
    if (!obl) {
        rc = GC_ERR_NOMEM;
        goto fin;
    }
    pr_station st[PR_MAX_STATIONS];
    size_t n_st = 0, n_obl = 0;
    for (size_t b = 0; b < n_bases; b++) {
        if (!vues[b]) continue;
        ge_geodetic geo = ge_geodetic_from_ecef(core->stations[b].marker);
        size_t debut = n_obl;
        for (size_t q = 0; q < n_mes; q++)
            if (mes[q].base == b && mes[q].actif && mes[q].has_comb && rang_sat(out, mes[q].sat) != SIZE_MAX)
                obl[n_obl++] = (pr_oblique){.sat = mes[q].sat, .el_rad = mes[q].el, .iono_m = mes[q].iono};
        st[n_st++] = (pr_station){.lat = geo.lat, .lon = geo.lon, .h_m = geo.h, .obliques = obl + debut, .n_obliques = n_obl - debut,
                                  .has_zwd = true, .zwd_m = zwd[b], .sigma_zwd_m = SIGMA_ZWD_BASE_M};
    }
    rc = pr_modele_ajuster(st, n_st, rm, out->t, &out->atmo);
    if (rc != GC_OK) goto fin;
    /* Décalage ionosphérique du pivot dans le modèle, par constellation : la station virtuelle garde
     * ainsi les biais de récepteur du pivot. */
    ge_geodetic gp = ge_geodetic_from_ecef(core->stations[pivot].marker);
    for (int sys = 0; sys < N_SYS; sys++) {
        double ecarts[PR_MAX_SATS];
        size_t ne = 0;
        for (size_t q = 0; q < n_mes && ne < PR_MAX_SATS; q++) {
            if (mes[q].base != pivot || !mes[q].actif || !mes[q].has_comb || (int)mes[q].sat.sys % N_SYS != sys) continue;
            double v, s;
            if (pr_modele_iono(&out->atmo, rm, mes[q].sat, gp.lat, gp.lon, &v, &s) == GC_OK) ecarts[ne++] = mes[q].iono - v;
        }
        if (ne > 0) {
            out->has_iono_pivot[sys] = true;
            out->iono_pivot_m[sys] = mediane(ecarts, ne);
        }
    }

    /* 4. Termes de phase et de code de chaque signal : ce qui reste, la part non dispersive et
     * l'ionosphère de la base retirées, est un terme du satellite plus un biais de la base. */
    x = malloc(n_mes * sizeof *x);
    has_x = malloc(n_mes * sizeof *has_x);
    garde = malloc(n_mes * sizeof *garde);
    terme = malloc(PR_MAX_SATS * sizeof *terme);
    biais = malloc(PR_MAX_STATIONS * sizeof *biais);
    if (!x || !has_x || !garde || !terme || !biais) {
        rc = GC_ERR_NOMEM;
        goto fin;
    }
    for (int sys = 0; sys < N_SYS; sys++) {
        /* Signaux distincts de cette constellation, tels que le pivot les suit. */
        gc_signal sigs[PR_MAX_SIG];
        size_t n_sigs = 0;
        for (size_t q = 0; q < n_mes; q++) {
            if (mes[q].base != pivot || (int)mes[q].sat.sys % N_SYS != sys) continue;
            for (size_t k = 0; k < mes[q].n_sig; k++) {
                size_t z = 0;
                while (z < n_sigs && !gc_signal_eq(sigs[z], mes[q].sig[k])) z++;
                if (z == n_sigs && n_sigs < PR_MAX_SIG) sigs[n_sigs++] = mes[q].sig[k];
            }
        }
        for (size_t z = 0; z < n_sigs; z++)
            for (int code = 0; code < 2; code++) {
                bool has_k[PR_MAX_SATS];
                for (size_t q = 0; q < n_mes; q++) {
                    has_x[q] = false;
                    size_t ks = rang_sat(out, mes[q].sat);
                    if ((int)mes[q].sat.sys % N_SYS != sys || !mes[q].actif || !mes[q].has_comb || ks == SIZE_MAX) continue;
                    for (size_t k = 0; k < mes[q].n_sig; k++) {
                        if (!gc_signal_eq(mes[q].sig[k], sigs[z]) || !(code ? mes[q].has_p[k] : mes[q].has_l[k])) continue;
                        double gamma = (mes[q].f_ref / mes[q].f[k]) * (mes[q].f_ref / mes[q].f[k]);
                        double nd = out->sats[ks].horloge_m + g[mes[q].base][sys] + zwd[mes[q].base] * mes[q].mw;
                        x[q] = code ? mes[q].zp[k] - gamma * mes[q].iono - nd : mes[q].zl[k] + gamma * mes[q].iono - nd;
                        has_x[q] = true;
                    }
                }
                decomposer(x, has_x, mes, n_mes, out, n_bases, pivot, code ? r->rejet_code_m : r->rejet_phase_m, terme, has_k, biais, garde);
                for (size_t ks = 0; ks < out->n_sats; ks++) {
                    pr_etat_sat *s = &out->sats[ks];
                    if (!has_k[ks] || (int)s->sat.sys % N_SYS != sys) continue;
                    size_t k = 0;
                    while (k < s->n_sig && !gc_signal_eq(s->sig[k], sigs[z])) k++;
                    if (k == s->n_sig) {
                        if (s->n_sig == PR_MAX_SIG) continue;
                        s->sig[s->n_sig++] = sigs[z];
                    }
                    if (code) {
                        s->has_code[k] = true;
                        s->code_m[k] = terme[ks];
                    } else {
                        s->has_phase[k] = true;
                        s->phase_m[k] = terme[ks];
                    }
                }
            }
    }
    for (size_t ks = 0; ks < out->n_sats; ks++)
        for (size_t k = 0; k < out->sats[ks].n_sig; k++) {
            int64_t niv;
            uint32_t serie = 0;
            if (vp_niveau_de(niveau, pivot, out->sats[ks].sat, out->sats[ks].sig[k], &niv, &serie)) out->sats[ks].serie[k] = serie;
        }
    rc = GC_OK;
fin:
    free(mes);
    free(a);
    free(bb);
    free(x);
    free(has_x);
    free(garde);
    free(terme);
    free(biais);
    free(obl);
    return rc;
}

int pr_etat_station(const pr_reglages_etat *r, const pr_reglages_modele *rm, const pr_etat *etat, const ge_nav_store *nav,
                    const vp_niveau *niveau, const double position[3], ge_epoch_obs *out, pr_station_info *info)
{
    if (!r || !rm || !etat || !nav || !niveau || !position || !out) return GC_ERR_NULL;
    pr_station_info bilan = {0};
    *out = (ge_epoch_obs){.t = etat->t};
    ge_geodetic g = ge_geodetic_from_ecef(position);
    double zwd = 0.0, sigma_zwd = 0.0;
    int rz = pr_modele_tropo(&etat->atmo, rm, g.lat, g.lon, g.h, &zwd, &sigma_zwd);
    bilan.sigma_zwd_m = sigma_zwd;
    double nord, est;
    pr_plan_local(etat->atmo.lat0, etat->atmo.lon0, g.lat, g.lon, &nord, &est);
    bilan.hors_km = pr_hors_du_reseau_km(etat->atmo.nord_km, etat->atmo.est_km, etat->atmo.n_stations, nord, est);
    double sigmas[PR_MAX_SATS];
    size_t n_sigmas = 0;
    int rc = GC_OK;
    for (size_t ks = 0; ks < etat->n_sats && rc == GC_OK; ks++) {
        const pr_etat_sat *s = &etat->sats[ks];
        int sys = (int)s->sat.sys % N_SYS;
        double modele, el, mw, iono, sigma;
        /* L'état porte l'horloge du pivot : la station virtuelle mesure donc à l'instant vrai du pivot. */
        if (pr_modele_mesure(nav, s->sat, ge_epoch_add_secs(etat->t, -etat->horloge_pivot_s), position, &modele, &el, &mw) != GC_OK ||
            el < r->masque_deg * PI / 180.0)
            continue;
        if (rz != GC_OK || sigma_zwd > r->zwd_max_m || !etat->has_iono_pivot[sys] ||
            pr_modele_iono(&etat->atmo, rm, s->sat, g.lat, g.lon, &iono, &sigma) != GC_OK) {
            bilan.n_sans_etat++;
            continue;
        }
        if (sigma > r->iono_max_m) {
            bilan.n_incertains++;
            continue;
        }
        iono += etat->iono_pivot_m[sys];
        double nd = s->horloge_m + zwd * mw;
        /* Fréquence de référence de l'ionosphère : la plus haute des signaux du satellite. */
        double f_ref = 0.0, f[PR_MAX_SIG];
        for (size_t k = 0; k < s->n_sig; k++) {
            f[k] = 0.0;
            if (gc_frequency(s->sat.sys, s->sig[k].band, false, 0, &f[k]) != GC_OK) continue;
            if (s->has_phase[k]) f_ref = fmax(f_ref, f[k]);
        }
        if (!(f_ref > 0.0)) continue;
        ge_sat_obs so = {.sat = s->sat};
        for (size_t k = 0; k < s->n_sig && rc == GC_OK; k++) {
            int64_t niv = 0;
            uint32_t serie = 0;
            if (!(f[k] > 0.0) || !s->has_phase[k] || !vp_niveau_de(niveau, etat->pivot, s->sat, s->sig[k], &niv, &serie)) continue;
            double gamma = (f_ref / f[k]) * (f_ref / f[k]);
            ge_obs_signal sg = {.sig = s->sig[k],
                                .has_phase = true,
                                .phase = (modele + s->phase_m[k] - gamma * iono + nd) * f[k] / GC_C + (double)niv,
                                .has_code = s->has_code[k],
                                .code = s->has_code[k] ? modele + s->code_m[k] + gamma * iono + nd : 0.0};
            rc = ge_sat_obs_push(&so, &sg);
        }
        if (rc == GC_OK && so.n_signals > 0) {
            rc = ge_epoch_obs_push(out, &so);
            if (rc == GC_OK) {
                bilan.n_sat++;
                bilan.sigma_iono_max_m = fmax(bilan.sigma_iono_max_m, sigma);
                if (n_sigmas < PR_MAX_SATS) sigmas[n_sigmas++] = sigma;
            }
        }
        ge_sat_obs_free(&so);
    }
    if (rc != GC_OK) {
        ge_epoch_obs_free(out);
        return rc;
    }
    if (n_sigmas > 0) bilan.sigma_iono_med_m = mediane(sigmas, n_sigmas);
    if (info) *info = bilan;
    if (out->n_sats == 0) {
        ge_epoch_obs_free(out);
        return GC_NONE;
    }
    return GC_OK;
}
