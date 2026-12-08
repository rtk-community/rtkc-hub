/* VBS+ : bases à horloge libre, voir vp_horloge.h. */
#include "vbs_plus/vp_horloge.h"

#include <math.h>
#include <stdlib.h>

#include "gnss_codec/gc_common.h"
#include "gnss_codec/gc_sat.h"
#include "gnss_engine/ge_models.h"

static int cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

static const ge_ephemeris *ephemeride_saine(const ge_nav_store *nav, gc_sat sat, ge_epoch t)
{
    const ge_ephemeris *eph = ge_nav_store_select(nav, sat, t);
    return eph && ge_eph_healthy(eph) ? eph : nullptr;
}

/* Distance géométrique de `rcv` au satellite pour une réception à `t_rx` (temps de trajet itéré, rotation de la
 * Terre comprise), et horloge du satellite à l'émission. */
static bool portee(const ge_ephemeris *eph, const double rcv[3], ge_epoch t_rx, double *rho, double *clk)
{
    double tau = 0.072;
    for (int k = 0; k < 4; k++) {
        ge_sat_state s = ge_eph_state(eph, ge_epoch_add_secs(t_rx, -tau));
        double e[3], sr[3];
        double r = ge_geometric_range(rcv, s.pos, e, sr);
        if (!isfinite(r) || r < 1.0e6 || !isfinite(s.clk)) return false;
        tau = r / GC_C;
        *rho = r;
        *clk = s.clk;
    }
    return true;
}

/* Écart d'horloge de l'époque (s), ou NAN s'il ne peut pas être estimé. */
static double ecart(const ge_epoch_obs *in, const double pos[3], const ge_nav_store *nav)
{
    double res[128];
    size_t n = 0;
    for (size_t i = 0; i < in->n_sats && n < 128; i++) {
        const ge_sat_obs *so = &in->sats[i];
        if (so->sat.sys != GC_GPS && so->sat.sys != GC_GALILEO) continue;
        const ge_ephemeris *eph = ephemeride_saine(nav, so->sat, in->t);
        if (!eph) continue;
        /* Le code de la bande 1 de préférence (le mieux suivi), sinon le premier code fini. */
        const ge_obs_signal *code = nullptr;
        for (size_t q = 0; q < so->n_signals; q++) {
            const ge_obs_signal *x = &so->signals[q];
            if (x->has_code && isfinite(x->code) && (!code || (x->sig.band == 1 && code->sig.band != 1))) code = x;
        }
        double rho, clk;
        if (!code || !portee(eph, pos, in->t, &rho, &clk)) continue;
        double r = code->code - (rho - GC_C * clk);
        if (isfinite(r)) res[n++] = r;
    }
    if (n < 4) return NAN;
    qsort(res, n, sizeof res[0], cmp_double);
    double d = (n % 2 ? res[n / 2] : 0.5 * (res[n / 2 - 1] + res[n / 2])) / GC_C;
    return isfinite(d) && fabs(d) <= VP_HORLOGE_MAX_S ? d : NAN;
}

int vp_horloge_ramener(const ge_epoch_obs *in, const double pos[3], const ge_nav_store *nav, double seuil_s, ge_epoch_obs *out,
                       double *ecart_s)
{
    if (!in || !pos || !nav || !out || !ecart_s) return GC_ERR_NULL;
    if (!isfinite(seuil_s) || seuil_s < 0.0) return GC_ERR_ARG;
    double d = ecart(in, pos, nav);
    if (!isfinite(d)) {
        *ecart_s = 0.0;
        return GC_NONE;
    }
    *ecart_s = d;
    if (fabs(d) < seuil_s || d == 0.0) return GC_NONE;
    ge_epoch_obs r = {.t = in->t, .station_id = in->station_id};
    for (size_t i = 0; i < in->n_sats; i++) {
        /* Règle : une mesure qui ne peut pas être entièrement ramenée n'est pas rendue. Un satellite dont la géométrie
         * ne peut pas être calculée (pas d'éphéméride saine) est retiré, code et phase. */
        const ge_ephemeris *eph = ephemeride_saine(nav, in->sats[i].sat, in->t);
        double avant, apres, c1, c2;
        if (!eph || !portee(eph, pos, ge_epoch_add_secs(in->t, -0.5), &avant, &c1) || !portee(eph, pos, ge_epoch_add_secs(in->t, 0.5), &apres, &c2))
            continue;
        /* Mesuré d secondes trop tôt : la distance (horloge du satellite comprise) était plus courte de vitesse × d.
         * Seule cette part, propre à chaque satellite, est retirée. Le terme c × d, le même pour tous les satellites,
         * est une horloge de récepteur ordinaire : il reste (la veille et le cœur réseau le traitent déjà), car d n'est
         * estimé qu'à quelques dixièmes de microseconde près, et le retirer ferait trembler la phase de dizaines de
         * mètres d'une époque à l'autre. Ce bruit ne pèse ici que vitesse × erreur sur d, moins d'un millimètre. */
        double vitesse = (apres - GC_C * c2) - (avant - GC_C * c1);
        double corr = vitesse * d;
        if (!isfinite(corr)) continue;
        if (ge_epoch_obs_push(&r, &in->sats[i]) != GC_OK) {
            ge_epoch_obs_free(&r);
            return GC_ERR_NOMEM;
        }
        ge_sat_obs *so = &r.sats[r.n_sats - 1];
        for (size_t q = 0; q < so->n_signals; q++) {
            ge_obs_signal *x = &so->signals[q];
            double lambda;
            if (x->has_code) x->code += corr;
            /* Une phase dont la longueur d'onde est inconnue ne peut pas être ramenée : elle est invalidée. */
            if (x->has_phase) {
                if (gc_wavelength(so->sat.sys, x->sig.band, so->has_glo_channel, so->glo_channel, &lambda) == GC_OK && lambda > 0.0) x->phase += corr / lambda;
                else x->has_phase = false;
            }
        }
    }
    *out = r;
    return GC_OK;
}

void vp_horloge_retirer_commun(ge_epoch_obs *e, double ecart_s)
{
    if (!e || !isfinite(ecart_s) || ecart_s == 0.0) return;
    double m = GC_C * ecart_s;
    for (size_t i = 0; i < e->n_sats; i++) {
        ge_sat_obs *so = &e->sats[i];
        for (size_t q = 0; q < so->n_signals; q++) {
            ge_obs_signal *x = &so->signals[q];
            double lambda;
            if (x->has_code) x->code -= m;
            /* Même règle : une phase qu'on ne peut pas corriger est invalidée, jamais laissée à moitié corrigée. */
            if (x->has_phase) {
                if (gc_wavelength(so->sat.sys, x->sig.band, so->has_glo_channel, so->glo_channel, &lambda) == GC_OK && lambda > 0.0) x->phase -= m / lambda;
                else x->has_phase = false;
            }
        }
    }
}
