/* Niveau de protection du rover (voir ri_niveau.h). */
#include "rover_integrite/ri_niveau.h"

#include <math.h>

void ri_reglages_defaut(ri_reglages *r)
{
    if (!r) return;
    *r = (ri_reglages){.risque = 1.0e-3,
                       .part_entiers = 0.1,
                       .gonflement_fixe = 1.5,
                       .gonflement_flot = 3.0,
                       .plancher_plan_m = 0.005,
                       .plancher_haut_m = 0.010,
                       .hdop_reseau = 1.0,
                       .vdop_reseau = 1.5,
                       .separation_k = 4.0,
                       .ratio_min = 0.0,
                       .limite_plan_m = 0.10,
                       .limite_haut_m = 0.20,
                       .avec_reseau = true,
                       .avec_entiers = true,
                       .avec_separation = true};
}

/* Approximation rationnelle d'Acklam, puis un pas de Halley sur la fonction d'erreur. */
double ri_quantile_normal(double p)
{
    if (!(p > 0.0 && p < 1.0)) return p <= 0.0 ? -INFINITY : INFINITY;
    static const double a[6] = {-3.969683028665376e+01, 2.209460984245205e+02, -2.759285104469687e+02,
                                1.383577518672690e+02,  -3.066479806614716e+01, 2.506628277459239e+00};
    static const double b[5] = {-5.447609879822406e+01, 1.615858368580409e+02, -1.556989798598866e+02, 6.680131188771972e+01,
                                -1.328068155288572e+01};
    static const double c[6] = {-7.784894002430293e-03, -3.223964580411365e-01, -2.400758277161838e+00,
                                -2.549732539343734e+00, 4.374664141464968e+00,  2.938163982698783e+00};
    static const double d[4] = {7.784695709041462e-03, 3.224671290700398e-01, 2.445134137142996e+00, 3.754408661907416e+00};
    double x;
    if (p < 0.02425) {
        double q = sqrt(-2.0 * log(p));
        x = (((((c[0] * q + c[1]) * q + c[2]) * q + c[3]) * q + c[4]) * q + c[5]) / ((((d[0] * q + d[1]) * q + d[2]) * q + d[3]) * q + 1.0);
    } else if (p > 1.0 - 0.02425) {
        double q = sqrt(-2.0 * log(1.0 - p));
        x = -(((((c[0] * q + c[1]) * q + c[2]) * q + c[3]) * q + c[4]) * q + c[5]) / ((((d[0] * q + d[1]) * q + d[2]) * q + d[3]) * q + 1.0);
    } else {
        double q = p - 0.5, t = q * q;
        x = (((((a[0] * t + a[1]) * t + a[2]) * t + a[3]) * t + a[4]) * t + a[5]) * q /
            (((((b[0] * t + b[1]) * t + b[2]) * t + b[3]) * t + b[4]) * t + 1.0);
    }
    double e = 0.5 * erfc(-x / sqrt(2.0)) - p;
    double u = e * sqrt(2.0 * 3.14159265358979323846) * exp(0.5 * x * x);
    return x - u / (1.0 + 0.5 * x * u);
}

double ri_k_plan(double p) { return p > 0.0 && p < 1.0 ? sqrt(-2.0 * log(p)) : p <= 0.0 ? INFINITY : 0.0; }

double ri_k_haut(double p) { return p > 0.0 && p < 1.0 ? ri_quantile_normal(1.0 - 0.5 * p) : p <= 0.0 ? INFINITY : 0.0; }

static bool finis3(const double v[3]) { return isfinite(v[0]) && isfinite(v[1]) && isfinite(v[2]) && v[0] >= 0.0 && v[1] >= 0.0 && v[2] >= 0.0; }

int ri_niveau_calculer(const ri_reglages *r, const ri_entree *e, ri_niveau *out)
{
    if (!r || !e || !out) return -1;
    if (!(r->risque > 0.0 && r->risque < 1.0) || !(r->part_entiers >= 0.0 && r->part_entiers < 1.0) || !(r->gonflement_fixe > 0.0) ||
        !(r->gonflement_flot > 0.0) || !(r->separation_k > 0.0) || !(r->plancher_plan_m >= 0.0) || !(r->plancher_haut_m >= 0.0))
        return -1;
    *out = (ri_niveau){.plan_m = INFINITY, .haut_m = INFINITY, .base = RI_BASE_AUCUNE};
    if (e->degrade) {
        out->alerte = true;
        out->motifs = RI_MOTIF_DEGRADE;
        return 0;
    }
    if (!finis3(e->sigma_enu)) {
        out->alerte = true;
        out->motifs = RI_MOTIF_INCONNU;
        return 0;
    }
    /* Part de risque de l'hypothèse « tout va bien », partagée entre le plan et la hauteur. */
    double p = 0.5 * r->risque * (1.0 - (r->avec_entiers ? r->part_entiers : 0.0));
    double kp = ri_k_plan(p), kh = ri_k_haut(p);
    double sr = r->avec_reseau && e->has_reseau && isfinite(e->sigma_reseau_m) && e->sigma_reseau_m > 0.0 ? e->sigma_reseau_m : 0.0;
    bool flot_connu = e->has_flottant && finis3(e->sigma_flottant_enu) && isfinite(e->ecart_flottant_enu[0]) && isfinite(e->ecart_flottant_enu[1]) &&
                      isfinite(e->ecart_flottant_enu[2]);
    unsigned motifs = 0;
    if (!e->fixe) {
        /* Solution flottante rendue : rayon de sa propre dispersion. */
        out->base = RI_BASE_FLOTTANT;
        out->plan_m = r->plancher_plan_m + kp * hypot(r->gonflement_flot * fmax(e->sigma_enu[0], e->sigma_enu[1]), r->hdop_reseau * sr);
        out->haut_m = r->plancher_haut_m + kh * hypot(r->gonflement_flot * e->sigma_enu[2], r->vdop_reseau * sr);
    } else {
        bool cru = true;
        if (r->avec_entiers) {
            if (!e->has_succes || !isfinite(e->succes)) {
                cru = false;
                motifs |= RI_MOTIF_INCONNU;
            } else if (1.0 - e->succes > r->part_entiers * r->risque) {
                cru = false;
                motifs |= RI_MOTIF_ENTIERS;
            }
        }
        if (r->ratio_min > 0.0 && (!e->has_ratio || !(e->ratio >= r->ratio_min))) {
            cru = false;
            motifs |= RI_MOTIF_RATIO;
        }
        if (r->avec_separation && flot_connu) {
            double dp = hypot(e->ecart_flottant_enu[0], e->ecart_flottant_enu[1]);
            double sp = r->gonflement_flot * fmax(e->sigma_flottant_enu[0], e->sigma_flottant_enu[1]);
            double sh = r->gonflement_flot * e->sigma_flottant_enu[2];
            if (dp > r->separation_k * sp || fabs(e->ecart_flottant_enu[2]) > r->separation_k * sh) {
                cru = false;
                motifs |= RI_MOTIF_SEPARATION;
            }
        }
        if (cru) {
            out->base = RI_BASE_FIXE;
            out->plan_m = r->plancher_plan_m + kp * hypot(r->gonflement_fixe * fmax(e->sigma_enu[0], e->sigma_enu[1]), r->hdop_reseau * sr);
            out->haut_m = r->plancher_haut_m + kh * hypot(r->gonflement_fixe * e->sigma_enu[2], r->vdop_reseau * sr);
        } else if (flot_connu) {
            /* La fixation n'est pas crue : le rayon du flottant, autour de la solution rendue. */
            out->base = RI_BASE_FLOTTANT;
            out->plan_m = hypot(e->ecart_flottant_enu[0], e->ecart_flottant_enu[1]) + r->plancher_plan_m +
                          kp * hypot(r->gonflement_flot * fmax(e->sigma_flottant_enu[0], e->sigma_flottant_enu[1]), r->hdop_reseau * sr);
            out->haut_m = fabs(e->ecart_flottant_enu[2]) + r->plancher_haut_m + kh * hypot(r->gonflement_flot * e->sigma_flottant_enu[2], r->vdop_reseau * sr);
        } else {
            motifs |= RI_MOTIF_INCONNU;
        }
    }
    if (!(out->plan_m <= r->limite_plan_m) || !(out->haut_m <= r->limite_haut_m)) motifs |= RI_MOTIF_LIMITE;
    out->motifs = motifs;
    out->alerte = (motifs & (RI_MOTIF_SEPARATION | RI_MOTIF_LIMITE | RI_MOTIF_INCONNU | RI_MOTIF_DEGRADE)) != 0;
    return 0;
}

void ri_bilan_init(ri_bilan *b, double pas_s)
{
    if (!b) return;
    *b = (ri_bilan){.pas_s = pas_s > 0.0 ? pas_s : 1.0};
}

static void fermer(ri_bilan *b)
{
    if (!b->en_cours) return;
    double d = b->dernier_s - b->debut_s + b->pas_s;
    if (d > b->delai_max_s) b->delai_max_s = d;
    b->en_cours = false;
}

void ri_bilan_ajouter(ri_bilan *b, const ri_reglages *r, const ri_niveau *n, bool fixe, double err_plan_m, double err_haut_m, double t_s)
{
    if (!b || !r || !n) return;
    b->epoques++;
    if (fixe) b->fixees++;
    for (unsigned i = 0; i < 6; i++)
        if (n->motifs & (1u << i)) b->motifs[i]++;
    bool depasse = err_plan_m > n->plan_m || err_haut_m > n->haut_m;
    if (depasse) b->depassements++;
    if (!n->alerte) {
        b->utiles++;
        if (depasse) b->depassements_utiles++;
        double q = fmax(n->plan_m > 0.0 ? err_plan_m / n->plan_m : 0.0, n->haut_m > 0.0 ? err_haut_m / n->haut_m : 0.0);
        if (q > b->pire_rapport) b->pire_rapport = q;
        double c = n->plan_m / RI_HISTO_PAS_M;
        size_t i = c >= (double)(RI_HISTO - 1) ? RI_HISTO - 1 : c > 0.0 ? (size_t)c : 0;
        b->histo_plan[i]++;
    }
    bool trompeuse = !n->alerte && (err_plan_m > r->limite_plan_m || err_haut_m > r->limite_haut_m);
    /* Un trou dans les époques ferme la suite en cours. */
    if (b->en_cours && (!trompeuse || t_s - b->dernier_s > 1.5 * b->pas_s)) fermer(b);
    if (trompeuse) {
        b->trompeuses++;
        if (!b->en_cours) {
            b->en_cours = true;
            b->debut_s = t_s;
            b->episodes++;
        }
        b->dernier_s = t_s;
        double d = t_s - b->debut_s + b->pas_s;
        if (d > b->delai_max_s) b->delai_max_s = d;
    }
}

void ri_bilan_fusionner(ri_bilan *dans, const ri_bilan *autre)
{
    if (!dans || !autre) return;
    dans->epoques += autre->epoques;
    dans->fixees += autre->fixees;
    dans->utiles += autre->utiles;
    dans->depassements += autre->depassements;
    dans->depassements_utiles += autre->depassements_utiles;
    dans->trompeuses += autre->trompeuses;
    dans->episodes += autre->episodes;
    if (autre->delai_max_s > dans->delai_max_s) dans->delai_max_s = autre->delai_max_s;
    if (autre->pire_rapport > dans->pire_rapport) dans->pire_rapport = autre->pire_rapport;
    for (size_t i = 0; i < 6; i++) dans->motifs[i] += autre->motifs[i];
    for (size_t i = 0; i < RI_HISTO; i++) dans->histo_plan[i] += autre->histo_plan[i];
}

double ri_bilan_rayon_plan(const ri_bilan *b, double centile)
{
    if (!b || b->utiles == 0) return NAN;
    double cible = fmin(fmax(centile, 0.0), 100.0) / 100.0 * (double)b->utiles;
    uint64_t cumul = 0;
    for (size_t i = 0; i < RI_HISTO; i++) {
        cumul += b->histo_plan[i];
        if ((double)cumul >= cible && cumul > 0) return (double)(i + 1) * RI_HISTO_PAS_M;
    }
    return (double)RI_HISTO * RI_HISTO_PAS_M;
}
