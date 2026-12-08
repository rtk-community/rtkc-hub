#define _POSIX_C_SOURCE 200809L
#include "vbs_plus/vp_fabrique.h"

#include "vbs_plus/vp_krigeage.h"
#include "vbs_plus/vp_tropo.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "c_port/linalg.h"
#include "gnss_codec/gc_common.h"
#include "gnss_codec/gc_sat.h"
#include "gnss_engine/ge_models.h"
#include "gnss_vrs/gv_champ.h"
#include "gnss_vrs/gv_geometrie.h"
#include "gnss_vrs/gv_tropo.h"

/* ---- Composition (reprise de `composer` et `decaler` de gv_synthese.c) ------------------- */

static double ecart_enroulement(const double mr[3], const ge_geodetic *mg, const double ms[3], const double pr[3],
                                const ge_geodetic *pg, const double ps[3], const double sun[3])
{
    double w_m = ge_phase_windup(mr, mg, ms, sun, false, 0.0);
    double w_v = ge_phase_windup(pr, pg, ps, sun, false, 0.0);
    double d = w_v - w_m;
    return isfinite(d) ? d - round(d) : 0.0;
}

typedef struct {
    double iono_l1_m, nondisp_m, d_rho_m, d_vent_cycles, f1_hz, antenne_m;
} decalage;

static bool decaler(gc_sat sat, bool has_glo, int8_t glo, const ge_obs_signal *sig, const decalage *d, ge_obs_signal *out)
{
    double f;
    if (gc_frequency(sat.sys, sig->sig.band, has_glo, glo, &f) != GC_OK) return false;
    if (f <= 0.0 || d->f1_hz <= 0.0) return false;
    double d_iono = d->iono_l1_m * cp_powi(d->f1_hz / f, 2);
    if (!isfinite(d_iono) || !isfinite(d->nondisp_m)) return false;
    *out = *sig;
    out->has_code = false;
    out->has_phase = false;
    if (sig->has_code) {
        double c = sig->code + d->d_rho_m + d_iono + d->nondisp_m - d->antenne_m;
        if (isfinite(c)) {
            out->has_code = true;
            out->code = c;
        }
    }
    if (sig->has_phase) {
        double p = sig->phase + (d->d_rho_m - d_iono + d->nondisp_m - d->antenne_m) * f / GC_C + d->d_vent_cycles;
        if (isfinite(p)) {
            out->has_phase = true;
            out->phase = p;
        }
    }
    if (!out->has_code) out->code = 0.0;
    if (!out->has_phase) out->phase = 0.0;
    return out->has_code || out->has_phase;
}

/* Compose l'époque virtuelle à `position` à partir des mesures de l'ancre et des erreurs au point
 * (relatives à l'ancre). `triangle`/`poids` : pour l'écart troposphérique d'altitude seulement. */
/* Troposphère d'altitude. Le rover modélise la troposphère de sa station de référence à la position
 * annoncée : la station virtuelle doit donc porter la troposphère du point, pas celle de l'ancre.
 * `modele` nul : comme le module porté (modèle au point moins modèle interpolé des sommets du
 * triangle, s'il y a un triangle). `modele` non nul (une valeur par satellite) : modèle au point
 * moins modèle à l'ancre, moins `modele[q]` (la part du modèle que l'interpolation a déjà portée
 * jusqu'au point ; zéro en proximité). */
[[nodiscard]] static int composer(const ge_net_core *core, const ge_nav_store *nav, const ge_epoch_obs *maitre, size_t ancrage,
                                  const double position[3], uint16_t station_id, const gv_erreur_point *corr, size_t n_corr,
                                  bool has_triangle, size_t triangle, const double poids[3], const double *modele, double pente,
                                  const vp_modele *glonass, ge_epoch_obs *out, double *sigma_iono, double *sigma_nondisp)
{
    const double *maitre_ecef = core->stations[ancrage].marker;
    double si = 0.0, sn = 0.0, sun[3], moon[3];
    ge_sun_moon_ecef(maitre->t, sun, moon);
    ge_geodetic geo_m = ge_geodetic_from_ecef(maitre_ecef);
    ge_geodetic geo_v = ge_geodetic_from_ecef(position);
    double horloge_m = gv_horloge_virtuelle(corr, n_corr);
    const ge_antenna_model *antenne = core->stations[ancrage].antenna;
    ge_epoch_obs v = {.t = maitre->t, .station_id = station_id};
    /* GLONASS sans correction de réseau (vp_modele.glonass_ancre) : ses satellites, que le réseau ne connaît pas,
     * s'ajoutent à la liste avec une ionosphère nulle et la part commune des autres (l'horloge virtuelle). */
    gv_erreur_point *nus = nullptr;
    size_t n_nus = 0;
    if (glonass && glonass->glonass_ancre) {
        double dx = 0.0;
        for (int z = 0; z < 3; z++) dx += (position[z] - maitre_ecef[z]) * (position[z] - maitre_ecef[z]);
        if (!(glonass->glonass_ancre_max_m > 0.0) || sqrt(dx) <= glonass->glonass_ancre_max_m) {
            nus = malloc((maitre->n_sats ? maitre->n_sats : 1) * sizeof *nus);
            if (!nus) return GC_ERR_NOMEM;
            for (size_t i = 0; i < maitre->n_sats; i++) {
                if (maitre->sats[i].sat.sys != GC_GLONASS) continue;
                bool deja = false;
                for (size_t q = 0; q < n_corr && !deja; q++) deja = gc_sat_cmp(corr[q].sat, maitre->sats[i].sat) == 0;
                if (!deja) nus[n_nus++] = (gv_erreur_point){.sat = maitre->sats[i].sat, .nondisp_m = horloge_m};
            }
        }
    }
    for (size_t q = 0; q < n_corr + n_nus; q++) {
        bool nu = q >= n_corr;
        const gv_erreur_point *c = nu ? &nus[q - n_corr] : &corr[q];
        const ge_sat_obs *src = ge_epoch_obs_sat(maitre, c->sat);
        if (!src) continue;
        double f1;
        if (gc_frequency(c->sat.sys, 1, src->has_glo_channel, src->glo_channel, &f1) != GC_OK) continue;
        const ge_obs_signal *s0 = nullptr;
        for (size_t k = 0; k < src->n_signals && !s0; k++)
            if (src->signals[k].has_code) s0 = &src->signals[k];
        if (!s0) continue;
        double rho_m, pos_m[3], rho_v, pos_v[3];
        if (gv_visee(nav, c->sat, maitre->t, maitre_ecef, s0->code, &rho_m, pos_m) != GC_OK) continue;
        if (gv_visee(nav, c->sat, maitre->t, position, rho_m, &rho_v, pos_v) != GC_OK) continue;
        double d_rho = rho_v - rho_m;
        double az_m, el_m;
        ge_azimuth_elevation(&geo_m, maitre_ecef, pos_m, &az_m, &el_m);
        double d_tropo = 0.0;
        if (nu) {
            /* Comme la proximité : la troposphère du modèle au point à la place de celle de l'ancre. */
            double az_v, el_v, doy = ge_day_of_year(maitre->t);
            ge_azimuth_elevation(&geo_v, position, pos_v, &az_v, &el_v);
            if (isfinite(el_v) && el_v > 0.0 && isfinite(el_m) && el_m > 0.0) d_tropo = gv_tropo_incline(&geo_v, el_v, doy) - gv_tropo_incline(&geo_m, el_m, doy);
        } else if (modele) {
            double az_v, el_v, doy = ge_day_of_year(maitre->t);
            ge_azimuth_elevation(&geo_v, position, pos_v, &az_v, &el_v);
            if (isfinite(el_v) && el_v > 0.0 && isfinite(el_m) && el_m > 0.0)
                d_tropo = gv_tropo_incline(&geo_v, el_v, doy) - gv_tropo_incline(&geo_m, el_m, doy) - modele[q];
        } else if (has_triangle) {
            d_tropo = gv_tropo_ecart_altitude(core, triangle, poids, pos_v, position, maitre->t);
        }
        if (pente != 0.0 && !nu) {
            /* Terme d'altitude : la part d'altitude du reste troposphérique, au point. En
             * triangle, l'interpolation en a déjà porté une part (celle des sommets, pondérée) :
             * on la retire. En plan, elle a été retirée des bases avant l'ajustement. */
            double az_v, el_v, doy = ge_day_of_year(maitre->t);
            ge_azimuth_elevation(&geo_v, position, pos_v, &az_v, &el_v);
            d_tropo += vp_tropo_part_altitude(pente, &geo_v, geo_m.h, el_v, doy);
            if (!modele && has_triangle && triangle < core->n_triangles) {
                const size_t *som = core->triangles[triangle].stations;
                for (int z = 0; z < 3; z++) {
                    if (som[z] >= core->n_stations) continue;
                    const double *mk = core->stations[som[z]].marker;
                    ge_geodetic gs = ge_geodetic_from_ecef(mk);
                    double az_s, el_s;
                    ge_azimuth_elevation(&gs, mk, pos_v, &az_s, &el_s);
                    d_tropo -= poids[z] * vp_tropo_part_altitude(pente, &gs, geo_m.h, el_s, doy);
                }
            }
        }
        double d_vent = ecart_enroulement(maitre_ecef, &geo_m, pos_m, position, &geo_v, pos_v, sun);
        if (!isfinite(d_rho) || !isfinite(d_tropo)) continue;
        ge_sat_obs so = {.sat = c->sat, .has_glo_channel = src->has_glo_channel, .glo_channel = src->glo_channel};
        for (size_t k = 0; k < src->n_signals; k++) {
            const ge_obs_signal *sig = &src->signals[k];
            if (!ge_msm_signal_ok(c->sat.sys, sig->sig)) continue;
            double antenne_m = 0.0;
            if (antenne && isfinite(el_m) && el_m > 0.0) {
                double x = ge_antenna_receiver_correction(antenne, c->sat.sys, sig->sig.band, az_m, el_m);
                if (isfinite(x)) antenne_m = x;
            }
            decalage dc = {c->iono_m, c->nondisp_m - horloge_m + d_tropo, d_rho, d_vent, f1, antenne_m};
            ge_obs_signal o;
            if (!decaler(c->sat, src->has_glo_channel, src->glo_channel, sig, &dc, &o)) continue;
            if (ge_sat_obs_push(&so, &o) != GC_OK) {
                ge_sat_obs_free(&so);
                ge_epoch_obs_free(&v);
                free(nus);
                return GC_ERR_NOMEM;
            }
        }
        if (so.n_signals == 0) {
            ge_sat_obs_free(&so);
            continue;
        }
        if (!nu) {
            si = fmax(si, c->sigma_iono_m);
            sn = fmax(sn, c->sigma_nondisp_m);
        }
        int pr = ge_epoch_obs_push(&v, &so);
        ge_sat_obs_free(&so);
        if (pr != GC_OK) {
            ge_epoch_obs_free(&v);
            free(nus);
            return GC_ERR_NOMEM;
        }
    }
    free(nus);
    if (v.n_sats == 0) {
        ge_epoch_obs_free(&v);
        return GC_NONE;
    }
    *out = v;
    if (sigma_iono) *sigma_iono = si;
    if (sigma_nondisp) *sigma_nondisp = sn;
    return GC_OK;
}

static bool demande_ok(const ge_net_core *core, const gv_demande *d)
{
    if (d->n_coords != core->n_stations || d->n_bases != core->n_stations) return false;
    return isfinite(d->position[0]) && isfinite(d->position[1]) && isfinite(d->position[2]);
}

/* ---- Triangle ---------------------------------------------------------------------------- */

int vp_fabriquer_triangle(const ge_net_core *core, const ge_net_epoch *epoch, const gv_demande *d, size_t ancrage, ge_epoch_obs *out,
                          vp_fabrique_info *info)
{
    return vp_fabriquer_triangle_m(core, epoch, d, ancrage, nullptr, out, info);
}

int vp_fabriquer_triangle_m(const ge_net_core *core, const ge_net_epoch *epoch, const gv_demande *d, size_t ancrage,
                            const vp_modele *mod, ge_epoch_obs *out, vp_fabrique_info *info)
{
    if (!core || !epoch || !d || !out || !d->nav || (!d->coords && d->n_coords) || (!d->bases && d->n_bases)) return GC_ERR_NULL;
    memset(out, 0, sizeof *out);
    if (info) *info = (vp_fabrique_info){.appui = VP_APPUI_TRIANGLE};
    if (!demande_ok(core, d)) return GC_NONE;
    gv_resultat champ;
    int rc = gv_interpoler(core, epoch, d->est_m, d->nord_m, d->coords, d->n_coords, GV_LINEAIRE, &champ);
    if (rc != GC_OK) return rc;
    rc = GC_NONE;
    gv_erreur_triangle *et = nullptr;
    if (!champ.has_ancrage || !champ.has_triangle || champ.triangle >= core->n_triangles) goto fin;
    size_t ancre = ancrage == SIZE_MAX ? champ.ancrage : ancrage;
    if (ancre != champ.ancrage) {
        /* Autre sommet du même triangle : l'erreur au point, relative à ce sommet, vaut l'erreur
         * relative à l'ancre par défaut plus l'écart entre les deux sommets. */
        const size_t *som = core->triangles[champ.triangle].stations;
        int i0 = -1, ix = -1;
        for (int z = 0; z < 3; z++) {
            if (som[z] == champ.ancrage) i0 = z;
            if (som[z] == ancre) ix = z;
        }
        if (i0 < 0 || ix < 0) goto fin;
        size_t ne = 0;
        rc = gv_erreurs_triangle(core, epoch, champ.triangle, &et, &ne);
        if (rc != GC_OK) goto fin;
        rc = GC_NONE;
        size_t gardes = 0;
        for (size_t q = 0; q < champ.n_satellites; q++) {
            const gv_erreur_triangle *e = nullptr;
            for (size_t k = 0; k < ne; k++)
                if (gc_sat_cmp(et[k].sat, champ.satellites[q].sat) == 0) e = &et[k];
            if (!e) continue;
            gv_erreur_point p = champ.satellites[q];
            p.iono_m += e->sommets[i0].iono_m - e->sommets[ix].iono_m;
            p.nondisp_m += e->sommets[i0].nondisp_m - e->sommets[ix].nondisp_m;
            if (isfinite(p.iono_m) && isfinite(p.nondisp_m)) champ.satellites[gardes++] = p;
        }
        champ.n_satellites = gardes;
    }
    if (ancre >= d->n_bases || !d->bases[ancre] || ancre >= core->n_stations) goto fin;
    double si, sn;
    rc = composer(core, d->nav, d->bases[ancre], ancre, d->position, d->station_id, champ.satellites, champ.n_satellites, true,
                  champ.triangle, champ.poids, nullptr, mod ? mod->pente_altitude : 0.0, mod, out, &si, &sn);
    if (rc == GC_OK && info) {
        info->ancrage = ancre;
        info->has_triangle = true;
        info->triangle = champ.triangle;
        memcpy(info->poids, champ.poids, sizeof info->poids);
        info->interieur = champ.interieur;
        info->n_sat = out->n_sats;
        info->n_bases = 3;
        info->sigma_iono_m = si;
        info->sigma_nondisp_m = sn;
    }
fin:
    free(et);
    gv_resultat_free(&champ);
    return rc;
}

/* ---- Plan des moindres carrés sur les bases utilisables ---------------------------------- */

typedef struct {
    gc_sat sat;
    size_t st;
    double est, nord, iono, nondisp, s_iono, s_nondisp;
} mesure_plan;

static int cmp_mesure_plan(const void *x, const void *y)
{
    const mesure_plan *a = x, *b = y;
    return gc_sat_cmp(a->sat, b->sat);
}

/* Médiane de la première colonne de `n` lignes (les lignes sont réordonnées). */
static double mediane_colonne(double (*v)[4], size_t n)
{
    for (size_t i = 1; i < n; i++) {
        double x = v[i][0];
        size_t j = i;
        while (j > 0 && v[j - 1][0] > x) {
            v[j][0] = v[j - 1][0];
            j--;
        }
        v[j][0] = x;
    }
    return n % 2 ? v[n / 2][0] : 0.5 * (v[n / 2 - 1][0] + v[n / 2][0]);
}

/* Écart, au point (xp, yp), entre la surface « plan plus courbure égale » et le plan, tous deux
 * nuls à l'ancre et ajustés par moindres carrés (poids égaux) sur n points (x, y, v) pris par
 * rapport à l'ancre. Faux s'il y a moins de quatre points ou s'ils ne déterminent pas la surface. */
static bool courbure_au_point(const double (*pts)[4], size_t n, const double ancre[2], double xp, double yp, double *ecart)
{
    if (n < 4) return false;
    const double L = 1.0e4; /* mise à l'échelle : des dizaines de kilomètres deviennent des unités */
    double a[3][3] = {{0}}, y[3] = {0};
    for (size_t k = 0; k < n; k++) {
        double u = (pts[k][0] - ancre[0]) / L, w = (pts[k][1] - ancre[1]) / L;
        double f[3] = {u, w, u * u + w * w};
        for (int i = 0; i < 3; i++) {
            y[i] += f[i] * pts[k][2];
            for (int j = 0; j < 3; j++) a[i][j] += f[i] * f[j];
        }
    }
    /* Plan seul : le bloc 2 × 2. */
    double det2 = a[0][0] * a[1][1] - a[0][1] * a[1][0];
    if (!(fabs(det2) > 1e-9 * a[0][0] * a[1][1] + 1e-300)) return false;
    double pb = (y[0] * a[1][1] - y[1] * a[0][1]) / det2, pc = (a[0][0] * y[1] - a[1][0] * y[0]) / det2;
    /* Surface : 3 × 3, par les cofacteurs. */
    double c00 = a[1][1] * a[2][2] - a[1][2] * a[2][1], c01 = a[1][2] * a[2][0] - a[1][0] * a[2][2],
           c02 = a[1][0] * a[2][1] - a[1][1] * a[2][0];
    double det3 = a[0][0] * c00 + a[0][1] * c01 + a[0][2] * c02;
    if (!(fabs(det3) > 1e-9 * fabs(a[0][0] * a[1][1] * a[2][2]) + 1e-300)) return false;
    double c10 = a[0][2] * a[2][1] - a[0][1] * a[2][2], c11 = a[0][0] * a[2][2] - a[0][2] * a[2][0],
           c12 = a[0][1] * a[2][0] - a[0][0] * a[2][1];
    double c20 = a[0][1] * a[1][2] - a[0][2] * a[1][1], c21 = a[0][2] * a[1][0] - a[0][0] * a[1][2],
           c22 = a[0][0] * a[1][1] - a[0][1] * a[1][0];
    double sb = (c00 * y[0] + c10 * y[1] + c20 * y[2]) / det3, sc = (c01 * y[0] + c11 * y[1] + c21 * y[2]) / det3,
           sq = (c02 * y[0] + c12 * y[1] + c22 * y[2]) / det3;
    double u = (xp - ancre[0]) / L, w = (yp - ancre[1]) / L;
    *ecart = (sb - pb) * u + (sc - pc) * w + sq * (u * u + w * w);
    return isfinite(*ecart);
}

/* Gain de bruit, au point, du plan nul à l'ancre ajusté (poids égaux) sur n points : racine de la
 * somme des carrés des poids que la prédiction donne aux points. Infini si le plan n'est pas
 * déterminé. */
static double gain_au_point(const double (*pts)[4], size_t n, const double ancre[2], double xp, double yp)
{
    const double L = 1.0e4;
    double a00 = 0.0, a01 = 0.0, a11 = 0.0;
    for (size_t k = 0; k < n; k++) {
        double u = (pts[k][0] - ancre[0]) / L, w = (pts[k][1] - ancre[1]) / L;
        a00 += u * u;
        a01 += u * w;
        a11 += w * w;
    }
    double det = a00 * a11 - a01 * a01;
    if (!(fabs(det) > 1e-9 * a00 * a11 + 1e-300)) return INFINITY;
    double u = (xp - ancre[0]) / L, w = (yp - ancre[1]) / L;
    /* poids = pᵀ (AᵀA)⁻¹ Aᵀ ; somme des carrés = pᵀ (AᵀA)⁻¹ p. */
    double q = (u * (a11 * u - a01 * w) + w * (a00 * w - a01 * u)) / det;
    return q > 0.0 ? sqrt(q) : 0.0;
}

int vp_fabriquer_plan(const ge_net_core *core, const ge_net_epoch *epoch, const gv_demande *d, size_t ancrage, const bool *utiles,
                      bool fermes_seulement, double ecart_sat_max_m, double courbure_point_max_m, double gain_point_max,
                      ge_epoch_obs *out, vp_fabrique_info *info)
{
    return vp_fabriquer_plan_m(core, epoch, d, ancrage, utiles, fermes_seulement, ecart_sat_max_m, courbure_point_max_m, gain_point_max,
                               nullptr, out, info);
}

int vp_fabriquer_plan_m(const ge_net_core *core, const ge_net_epoch *epoch, const gv_demande *d, size_t ancrage, const bool *utiles,
                        bool fermes_seulement, double ecart_sat_max_m, double courbure_point_max_m, double gain_point_max,
                        const vp_modele *mod, ge_epoch_obs *out, vp_fabrique_info *info)
{
    if (!core || !epoch || !d || !out || !utiles || !d->nav || (!d->coords && d->n_coords) || (!d->bases && d->n_bases))
        return GC_ERR_NULL;
    memset(out, 0, sizeof *out);
    if (info) *info = (vp_fabrique_info){.appui = VP_APPUI_PLAN};
    if (!demande_ok(core, d) || ancrage >= core->n_stations || !utiles[ancrage] || !d->bases[ancrage]) return GC_NONE;
    ge_base_corrections *bc = nullptr;
    size_t nbc = 0;
    int rc = ge_net_core_corrections_from(core, ancrage, epoch, fermes_seulement, &bc, &nbc);
    if (rc != GC_OK) return rc < 0 ? rc : GC_NONE;
    size_t total = 0;
    for (size_t i = 0; i < nbc; i++) total += bc[i].n_sats;
    double *bruts = nullptr, *modele = nullptr, *gains = nullptr;
    mesure_plan *m = malloc((total ? total : 1) * sizeof *m);
    gv_erreur_point *sats = malloc((total ? total : 1) * sizeof *sats);
    double (*vi)[4] = malloc((total ? total : 1) * sizeof *vi);
    double (*vn)[4] = malloc((total ? total : 1) * sizeof *vn);
    rc = GC_ERR_NOMEM;
    if (!m || !sats || !vi || !vn) goto fin;
    size_t nm = 0;
    bool entree[256] = {false};
    double pente = mod ? mod->pente_altitude : 0.0;
    double h_ancre = ge_geodetic_from_ecef(core->stations[ancrage].marker).h, doy_p = ge_day_of_year(d->bases[ancrage]->t);
    for (size_t i = 0; i < nbc; i++) {
        size_t st = bc[i].station;
        if (st >= d->n_coords || st >= core->n_stations || st == ancrage || !utiles[st] || !d->bases[st]) continue;
        ge_geodetic geo_st = ge_geodetic_from_ecef(core->stations[st].marker);
        /* Chaque base porte, par constellation, une constante commune à tous ses satellites
         * (horloge et biais de son récepteur par rapport à l'ancre : des kilomètres). Ce n'est pas
         * un champ : laissée dans l'ajustement, elle se mélangerait différemment d'un satellite à
         * l'autre (poids et bases différents) et fausserait tout de plusieurs mètres. On retire
         * donc à chaque base la médiane de chaque constellation ; ce qui est retiré est commun à
         * une constellation, donc une horloge pour le rover. */
        for (int sys = 0; sys < GC_N_CONSTELLATIONS; sys++) {
            size_t debut = nm;
            for (size_t k = 0; k < bc[i].n_sats; k++) {
                const ge_sat_correction *s = &bc[i].sats[k];
                /* Le plan s'ajuste sur le **reste** au modèle troposphérique, pas sur le total : entre
                 * des bases à des altitudes différentes, le modèle lui-même n'est pas un plan (20 cm de
                 * retard zénithal pour 800 m), et les contrôles d'écart au plan le prendraient pour une
                 * faute. Le modèle se remet exactement au point (composeur : modèle au point moins
                 * modèle à l'ancre). */
                double nondisp = s->nondisp_m;
                /* Terme d'altitude : la part d'altitude de cette base est retirée avant
                 * l'ajustement (elle n'est pas un champ horizontal) ; le composeur la remet au
                 * point, à son altitude. */
                if (pente != 0.0) nondisp -= vp_tropo_part_altitude(pente, &geo_st, h_ancre, s->el_deg * (3.14159265358979323846 / 180.0), doy_p);
                if ((int)s->sat.sys != sys || (fermes_seulement && !s->closed) || !isfinite(s->iono_m) || !isfinite(nondisp)) continue;
                m[nm++] = (mesure_plan){s->sat, st, d->coords[2 * st], d->coords[2 * st + 1], s->iono_m, nondisp, s->sigma_iono_m,
                                        s->sigma_nondisp_m};
            }
            size_t n = nm - debut;
            if (n == 0) continue;
            for (size_t k = 0; k < n; k++) {
                vi[k][0] = m[debut + k].iono;
                vn[k][0] = m[debut + k].nondisp;
            }
            double mi = mediane_colonne(vi, n), mn = mediane_colonne(vn, n);
            for (size_t k = 0; k < n; k++) {
                m[debut + k].iono -= mi;
                m[debut + k].nondisp -= mn;
            }
            if (st < 256) entree[st] = true;
        }
    }
    /* Tri stable par satellite (les bases restent dans l'ordre des corrections). */
    for (size_t i = 1; i < nm; i++) {
        mesure_plan x = m[i];
        size_t j = i;
        while (j > 0 && cmp_mesure_plan(&m[j - 1], &x) > 0) {
            m[j] = m[j - 1];
            j--;
        }
        m[j] = x;
    }
    const double *ancre = &d->coords[2 * ancrage];
    size_t ns = 0, ecartes = 0, n_bruts = 0, courbes = 0, lointains = 0, n_gains = 0, kriges = 0;
    double ecart_plan = 0.0, ecart_brut = 0.0, courbure_point = 0.0;
    bruts = malloc((total ? total : 1) * sizeof *bruts);
    modele = calloc(total ? total : 1, sizeof *modele);
    gains = malloc((total ? total : 1) * sizeof *gains);
    if (!bruts || !modele || !gains) {
        rc = GC_ERR_NOMEM;
        goto fin;
    }
    for (size_t a = 0; a < nm;) {
        size_t b = a;
        while (b < nm && gc_sat_cmp(m[b].sat, m[a].sat) == 0) b++;
        /* Ajustement, puis contrôle : si une base s'éloigne trop du plan, la plus éloignée est
         * retirée et l'ajustement refait (deux fois au plus) : une base qui vient de revenir, ou un
         * entier faux sur une base, ne doit pas coûter le satellite. S'il reste un écart, le
         * satellite n'est pas rendu. */
        bool retire[64] = {false};
        size_t nb = b - a < 64 ? b - a : 64;
        for (int tour = 0; tour < 3; tour++) {
            size_t n = 0, rang[64];
            for (size_t q = 0; q < nb; q++) {
                if (retire[q]) continue;
                vi[n][0] = vn[n][0] = m[a + q].est;
                vi[n][1] = vn[n][1] = m[a + q].nord;
                vi[n][2] = m[a + q].iono;
                vi[n][3] = m[a + q].s_iono;
                vn[n][2] = m[a + q].nondisp;
                vn[n][3] = m[a + q].s_nondisp;
                rang[n++] = q;
            }
            if (n < 2) break;
            gv_ajustement ai, an;
            if (gv_surface_ancree(ancre, (const double (*)[4])vi, n, &ai) != GC_OK ||
                gv_surface_ancree(ancre, (const double (*)[4])vn, n, &an) != GC_OK)
                break;
            gv_erreur_point e = {.sat = m[a].sat};
            gv_ajustement_predire(&ai, d->est_m - ancre[0], d->nord_m - ancre[1], &e.iono_m, &e.sigma_iono_m);
            gv_ajustement_predire(&an, d->est_m - ancre[0], d->nord_m - ancre[1], &e.nondisp_m, &e.sigma_nondisp_m);
            if (!isfinite(e.iono_m) || !isfinite(e.nondisp_m)) break;
            double ei = 0.0, pire = 0.0;
            size_t pire_q = 0;
            for (size_t q = 0; q < n; q++) {
                double v, sg, x = 0.0;
                gv_ajustement_predire(&ai, vi[q][0] - ancre[0], vi[q][1] - ancre[1], &v, &sg);
                if (isfinite(v)) {
                    ei = fmax(ei, fabs(vi[q][2] - v));
                    x = fabs(vi[q][2] - v);
                }
                gv_ajustement_predire(&an, vn[q][0] - ancre[0], vn[q][1] - ancre[1], &v, &sg);
                if (isfinite(v)) x = fmax(x, fabs(vn[q][2] - v));
                if (x > pire) {
                    pire = x;
                    pire_q = rang[q];
                }
            }
            if (tour == 0) {
                /* Écart brut de ce satellite, avant tout retrait : la courbure du champ. */
                ecart_brut = fmax(ecart_brut, ei);
                bruts[n_bruts++] = ei;
            }
            if (ecart_sat_max_m > 0.0 && pire > ecart_sat_max_m) {
                if (tour < 2 && n >= 3) {
                    retire[pire_q] = true;
                    continue;
                }
                ecartes++;
                break;
            }
            if (courbure_point_max_m > 0.0) {
                /* Extrapolation : la courbure, ramenée au point. Un satellite qu'on ne sait pas
                 * vérifier n'est pas rendu. */
                double ci, cn;
                if (!courbure_au_point((const double (*)[4])vi, n, ancre, d->est_m, d->nord_m, &ci) ||
                    !courbure_au_point((const double (*)[4])vn, n, ancre, d->est_m, d->nord_m, &cn) ||
                    fmax(fabs(ci), fabs(cn)) > courbure_point_max_m) {
                    courbes++;
                    break;
                }
                courbure_point = fmax(courbure_point, fmax(fabs(ci), fabs(cn)));
            }
            {
                double g = gain_au_point((const double (*)[4])vi, n, ancre, d->est_m, d->nord_m);
                gains[n_gains++] = g;
                if (gain_point_max > 0.0 && !(g <= gain_point_max)) {
                    lointains++;
                    break;
                }
            }
            /* Krigeage : la valeur au point par les poids du krigeage à dérive plane, sur l'ancre
             * (valeur nulle) et les mêmes bases. Le plan reste le contrôle. */
            double wk[VP_KRIGEAGE_MAX];
            if (mod && mod->krigeage && n + 1 <= VP_KRIGEAGE_MAX) {
                double pk[VP_KRIGEAGE_MAX][2];
                pk[0][0] = ancre[0];
                pk[0][1] = ancre[1];
                for (size_t q = 0; q < n; q++) {
                    pk[q + 1][0] = vi[q][0];
                    pk[q + 1][1] = vi[q][1];
                }
                const double pp[2] = {d->est_m, d->nord_m};
                if (vp_krigeage_poids((const double (*)[2])pk, n + 1, pp, mod->krigeage_expo > 0.0 ? mod->krigeage_expo : VP_KRIGEAGE_EXPO, wk,
                                      nullptr) == GC_OK) {
                    double ki = 0.0, kn = 0.0;
                    for (size_t q = 0; q < n; q++) {
                        ki += wk[q + 1] * vi[q][2];
                        kn += wk[q + 1] * vn[q][2];
                    }
                    if (isfinite(ki) && isfinite(kn)) {
                        e.iono_m = ki;
                        e.nondisp_m = kn;
                        kriges++;
                    }
                }
            }
            /* Rien du modèle n'a été interpolé : le composeur le remet en entier. */
            double au_point = 0.0;
            modele[ns] = au_point;
            sats[ns++] = e;
            ecart_plan = fmax(ecart_plan, ei);
            break;
        }
        a = b;
    }
    /* Triangle géométrique du point, pour l'écart troposphérique d'altitude (comme le module
     * porté en moindres carrés). */
    gv_resultat geo;
    rc = gv_interpoler(core, epoch, d->est_m, d->nord_m, d->coords, d->n_coords, GV_MOINDRES_CARRES, &geo);
    if (rc != GC_OK) goto fin;
    bool has_tri = geo.has_triangle && geo.triangle < core->n_triangles;
    size_t tri = geo.triangle;
    double poids[3] = {geo.poids[0], geo.poids[1], geo.poids[2]};
    bool interieur = geo.interieur;
    gv_resultat_free(&geo);
    double si, sn;
    rc = composer(core, d->nav, d->bases[ancrage], ancrage, d->position, d->station_id, sats, ns, has_tri, tri, poids, modele, pente, mod, out, &si,
                  &sn);
    if (info) {
        /* Ce que les contrôles ont écarté, même si rien n'est rendu. */
        info->n_ecartes = ecartes;
        info->n_courbes = courbes;
        info->n_lointains = lointains;
        info->n_kriges = kriges;
        for (size_t i = 1; i < n_gains; i++) {
            double x = gains[i];
            size_t j = i;
            while (j > 0 && gains[j - 1] > x) {
                gains[j] = gains[j - 1];
                j--;
            }
            gains[j] = x;
        }
        info->gain_point = n_gains ? gains[n_gains / 2] : 0.0;
    }
    if (rc == GC_OK && info) {
        info->ancrage = ancrage;
        info->has_triangle = has_tri;
        info->triangle = tri;
        memcpy(info->poids, poids, sizeof info->poids);
        info->interieur = interieur;
        info->n_sat = out->n_sats;
        info->n_bases = 1;
        for (size_t k = 0; k < 256; k++) info->n_bases += entree[k];
        info->sigma_iono_m = si;
        info->sigma_nondisp_m = sn;
        info->ecart_plan_iono_m = ecart_plan;
        info->n_ecartes = ecartes;
        info->ecart_brut_iono_m = ecart_brut;
        info->courbure_point_m = courbure_point;
        /* Médiane des écarts bruts. */
        for (size_t i = 1; i < n_bruts; i++) {
            double x = bruts[i];
            size_t j = i;
            while (j > 0 && bruts[j - 1] > x) {
                bruts[j] = bruts[j - 1];
                j--;
            }
            bruts[j] = x;
        }
        info->ecart_median_iono_m = n_bruts ? bruts[n_bruts / 2] : 0.0;
    }
fin:
    free(bruts);
    free(modele);
    free(gains);
    free(m);
    free(sats);
    free(vi);
    free(vn);
    ge_base_corrections_free(bc, nbc);
    return rc;
}

/* ---- Proximité : la base seule, vue du point ----------------------------------------------- */

int vp_fabriquer_proche(const ge_net_core *core, const gv_demande *d, size_t ancrage, ge_epoch_obs *out, vp_fabrique_info *info)
{
    return vp_fabriquer_proche_m(core, d, ancrage, nullptr, out, info);
}

int vp_fabriquer_proche_m(const ge_net_core *core, const gv_demande *d, size_t ancrage, const vp_modele *mod, ge_epoch_obs *out,
                          vp_fabrique_info *info)
{
    if (!core || !d || !out || !d->nav || (!d->bases && d->n_bases)) return GC_ERR_NULL;
    memset(out, 0, sizeof *out);
    if (info) *info = (vp_fabrique_info){.appui = VP_APPUI_PROCHE};
    if (!demande_ok(core, d) || ancrage >= core->n_stations || !d->bases[ancrage]) return GC_NONE;
    const ge_epoch_obs *o = d->bases[ancrage];
    gv_erreur_point *c = malloc((o->n_sats ? o->n_sats : 1) * sizeof *c);
    if (!c) return GC_ERR_NOMEM;
    for (size_t i = 0; i < o->n_sats; i++) c[i] = (gv_erreur_point){.sat = o->sats[i].sat};
    const double zero[3] = {0.0, 0.0, 0.0};
    /* Proximité : la troposphère du point à la place de celle de l'ancre (rien n'est interpolé). */
    double *modele = calloc(o->n_sats ? o->n_sats : 1, sizeof *modele);
    if (!modele) {
        free(c);
        return GC_ERR_NOMEM;
    }
    int rc = composer(core, d->nav, o, ancrage, d->position, d->station_id, c, o->n_sats, false, 0, zero, modele, mod ? mod->pente_altitude : 0.0,
                      nullptr, out, nullptr, nullptr);
    free(c);
    free(modele);
    if (rc == GC_OK && info) {
        info->ancrage = ancrage;
        info->n_sat = out->n_sats;
        info->n_bases = 1;
    }
    return rc;
}

/* ---- Direct : d'une base à une autre ----------------------------------------------------- */

int vp_fabriquer_direct(const ge_net_core *core, const ge_net_epoch *epoch, const ge_nav_store *nav, const ge_epoch_obs *const *bases,
                        size_t n_bases, size_t ancrage, size_t cible, const gc_sat *liste, size_t n_liste, bool fermes_seulement,
                        ge_epoch_obs *out)
{
    if (!core || !epoch || !nav || !bases || !out || (!liste && n_liste)) return GC_ERR_NULL;
    memset(out, 0, sizeof *out);
    if (ancrage >= core->n_stations || cible >= core->n_stations || ancrage >= n_bases || !bases[ancrage]) return GC_NONE;
    const double zero[3] = {0.0, 0.0, 0.0};
    if (cible == ancrage) {
        gv_erreur_point *c = malloc((n_liste ? n_liste : 1) * sizeof *c);
        if (!c) return GC_ERR_NOMEM;
        for (size_t i = 0; i < n_liste; i++) c[i] = (gv_erreur_point){.sat = liste[i]};
        int rc = composer(core, nav, bases[ancrage], ancrage, core->stations[ancrage].marker, 0, c, n_liste, false, 0, zero, nullptr, 0.0, nullptr, out,
                          nullptr, nullptr);
        free(c);
        return rc;
    }
    ge_base_corrections *bc = nullptr;
    size_t nbc = 0;
    int rc = ge_net_core_corrections_from(core, ancrage, epoch, fermes_seulement, &bc, &nbc);
    if (rc != GC_OK) return rc < 0 ? rc : GC_NONE;
    rc = GC_NONE;
    for (size_t i = 0; i < nbc; i++) {
        if (bc[i].station != cible) continue;
        gv_erreur_point *c = malloc((bc[i].n_sats ? bc[i].n_sats : 1) * sizeof *c);
        if (!c) {
            rc = GC_ERR_NOMEM;
            break;
        }
        size_t n = 0;
        for (size_t k = 0; k < bc[i].n_sats; k++) {
            const ge_sat_correction *s = &bc[i].sats[k];
            double nondisp = s->nondisp_m + s->tropo_model_m;
            if ((fermes_seulement && !s->closed) || !isfinite(s->iono_m) || !isfinite(nondisp)) continue;
            c[n++] = (gv_erreur_point){s->sat, s->iono_m, nondisp, s->sigma_iono_m, s->sigma_nondisp_m};
        }
        rc = composer(core, nav, bases[ancrage], ancrage, core->stations[cible].marker, 0, c, n, false, 0, zero, nullptr, 0.0, nullptr, out, nullptr,
                      nullptr);
        free(c);
        break;
    }
    ge_base_corrections_free(bc, nbc);
    return rc;
}
