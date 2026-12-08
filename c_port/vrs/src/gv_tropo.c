/* Retard troposphérique ramené à la hauteur du point virtuel : port de
 * crates/gnss-vrs/src/tropo.rs. */
#include "gnss_vrs/gv_tropo.h"

#include <math.h>
#include <string.h>

#include "../../engine/src/ge_text.h"
#include "gnss_engine/ge_baseline.h"
#include "gnss_engine/ge_products.h"

/* Même humidité relative que le cœur. */
#define HUMIDITE 0.5
/* Plafond du filtre de ligne de base. */
#define PLAFOND_M 0.05

double gv_tropo_incline(const ge_geodetic *g, double el, double doy)
{
    double zhd, zwd, mh, mw;
    ge_saastamoinen_zenith(g, HUMIDITE, &zhd, &zwd);
    ge_niell_mapping(g, el, doy, &mh, &mw);
    return zhd * mh + zwd * mw;
}

double gv_tropo_ecart_altitude(const ge_net_core *core, size_t triangle, const double poids[3], const double sat_ecef[3],
                               const double point[3], ge_epoch t)
{
    if (!core || triangle >= core->n_triangles) return 0.0;
    const ge_triangle *tri = &core->triangles[triangle];
    double doy = ge_day_of_year(t);
    ge_geodetic geo_v = ge_geodetic_from_ecef(point);
    double az, el_v;
    ge_azimuth_elevation(&geo_v, point, sat_ecef, &az, &el_v);
    if (!(isfinite(el_v) && el_v > 0.0)) return 0.0;
    double somme = 0.0;
    for (int i = 0; i < 3; i++) {
        size_t idx = tri->stations[i];
        if (idx >= core->n_stations) return 0.0;
        const double *m = core->stations[idx].marker;
        ge_geodetic geo = ge_geodetic_from_ecef(m);
        double el;
        ge_azimuth_elevation(&geo, m, sat_ecef, &az, &el);
        if (!(isfinite(el) && el > 0.0)) return 0.0;
        somme += poids[i] * gv_tropo_incline(&geo, el, doy);
    }
    return gv_tropo_incline(&geo_v, el_v, doy) - somme;
}

double gv_tropo_incertitude(const double distances_m[3], const double poids[3], double denivele_m)
{
    double distance = 0.0, poids_abs = 0.0;
    for (int i = 0; i < 3; i++) {
        double a = fabs(poids[i]);
        distance += a * distances_m[i];
        poids_abs += a;
    }
    distance = poids_abs > 0.0 ? distance / poids_abs : 0.0;
    return fmin(GE_ZTD_MIN_M + GE_ZTD_PPM * distance + GE_ZTD_HEIGHT * fabs(denivele_m), PLAFOND_M);
}

int gv_tropo_geometrie(const ge_net_core *core, size_t triangle, const double poids[3], const double point[3],
                       double distances[3], double *denivele)
{
    if (!core || triangle >= core->n_triangles) return GC_NONE;
    const ge_triangle *tri = &core->triangles[triangle];
    double h_point = ge_geodetic_from_ecef(point).h;
    double d[3] = {0.0, 0.0, 0.0}, h_bary = 0.0;
    for (int i = 0; i < 3; i++) {
        size_t idx = tri->stations[i];
        if (idx >= core->n_stations) return GC_NONE;
        double v[3];
        ge_sub(point, core->stations[idx].marker, v);
        d[i] = ge_norm(v);
        h_bary += poids[i] * ge_geodetic_from_ecef(core->stations[idx].marker).h;
    }
    memcpy(distances, d, sizeof d);
    *denivele = h_point - h_bary;
    return GC_OK;
}

/* `code_l2` : GC_OK (*attr) ou GC_NONE. */
static int code_l2(ge_sv s, uint32_t *attr)
{
    size_t start = 0;
    for (;;) {
        size_t end = start;
        while (end < s.n && s.p[end] != ',') end++;
        ge_sv part = ge_sv_trim(ge_sv_of(s.p + start, end - start));
        if (ge_sv_starts_with(part, "G ")) {
            ge_sv reste = ge_sv_of(part.p + 2, part.n - 2);
            size_t g = 0;
            while (g < reste.n && reste.p[g] != '/') g++;
            ge_sv gauche = ge_sv_of(reste.p, g);
            /* split('+').nth(1) */
            size_t a = 0;
            while (a < gauche.n && gauche.p[a] != '+') a++;
            ge_sv bande = ge_sv_of("", 0);
            if (a < gauche.n) {
                size_t b = a + 1;
                while (b < gauche.n && gauche.p[b] != '+') b++;
                bande = ge_sv_of(gauche.p + a + 1, b - a - 1);
            }
            uint32_t numero, attribut;
            size_t l1, l2;
            if (!ge_sv_first_char(bande, &numero, &l1)) return GC_NONE;
            if (!ge_sv_first_char(ge_sv_of(bande.p + l1, bande.n - l1), &attribut, &l2)) return GC_NONE;
            if (numero == '2') {
                *attr = attribut;
                return GC_OK;
            }
            return GC_NONE;
        }
        if (end >= s.n) break;
        start = end + 1;
    }
    return GC_NONE;
}

gv_lecture_l2 gv_lire_l2(const char *s, size_t n)
{
    ge_sv v = ge_sv_of(s ? s : "", s ? n : 0);
    if (ge_sv_trim(v).n == 0) return (gv_lecture_l2){GV_L2_INCONNU, 0};
    uint32_t a;
    if (code_l2(v, &a) == GC_OK) return (gv_lecture_l2){GV_L2_CODE, a};
    return (gv_lecture_l2){GV_L2_ABSENT, 0};
}

int gv_raison_codes(const gv_cote_l2 *cotes, size_t n, ge_string *out)
{
    if (!out || (!cotes && n)) return GC_ERR_NULL;
    *out = (ge_string){0};
    if (n == 0) return GC_OK;
    size_t connus = 0;
    for (size_t i = 0; i < n; i++) {
        if (cotes[i].code.kind == GV_L2_INCONNU) return GC_OK;
        if (cotes[i].code.kind == GV_L2_CODE) connus++;
    }
    if (connus == 0 || connus == n) return GC_OK;
    ge_ds d = {0};
    ge_ds_cat(&d, "codes L2 incompatibles sur le côté ");
    for (size_t i = 0; i < n; i++) {
        if (i > 0) ge_ds_cat(&d, ", ");
        ge_ds_catn(&d, cotes[i].nom, cotes[i].nom_len);
        ge_ds_cat(&d, " (");
        if (cotes[i].code.kind == GV_L2_CODE) {
            ge_ds_ch(&d, '2');
            ge_ds_cp(&d, cotes[i].code.attribut);
        } else {
            ge_ds_cat(&d, "sans L2");
        }
        ge_ds_ch(&d, ')');
    }
    if (d.oom) {
        ge_ds_free(&d);
        return GC_ERR_NOMEM;
    }
    out->s = d.s;
    out->len = d.len;
    return GC_OK;
}
