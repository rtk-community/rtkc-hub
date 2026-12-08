#define _POSIX_C_SOURCE 200809L
#include "vp_reseau.h"

#include <math.h>
#include <stdckdint.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_common.h"
#include "gnss_engine/ge_netrtk.h"
#include "gnss_vrs/gv_geometrie.h"

#define PI 3.14159265358979323846
#define DEG (PI / 180.0)
#define RAYON_KM 6371.0
#define PAS_GRILLE_DEG 0.05
#define LAT_MIN 42.2
#define LAT_MAX 51.2
#define LON_MIN -5.0
#define LON_MAX 8.4

const char *const VP_SITES[VP_N_SITES] = {"centre", "bord", "trou"};

/* Contour approché de la France métropolitaine continentale (longitude, latitude), dans le sens
 * des aiguilles d'une montre depuis Dunkerque. `cote` : le segment qui part de ce sommet longe
 * la mer. Écrit à la main : précision de 10 à 20 km, sans la Corse ni les îles. */
static const struct {
    double lon, lat;
    bool cote;
} CONTOUR[] = {
    {2.55, 51.09, false},  /* Dunkerque */
    {4.15, 49.98, false},  {4.85, 50.15, false}, {5.80, 49.55, false}, {6.40, 49.47, false},
    {8.23, 48.97, false},  /* Lauterbourg */
    {7.58, 47.58, false},  /* Bâle */
    {6.85, 47.00, false},  {6.10, 46.40, false}, {6.00, 46.14, false}, {6.80, 46.40, false},
    {7.04, 45.92, false},  {7.10, 45.30, false}, {6.63, 45.10, false}, {7.00, 44.30, false},
    {7.70, 44.15, false},
    {7.53, 43.78, true},   /* Menton : début de la côte méditerranéenne */
    {6.90, 43.45, true},   {6.60, 43.15, true},  {5.90, 43.05, true},  {5.35, 43.20, true},
    {4.80, 43.35, true},   {4.10, 43.50, true},  {3.50, 43.27, true},  {3.05, 42.95, true},
    {3.17, 42.43, false},  /* Cerbère : Pyrénées */
    {2.00, 42.35, false},  {0.70, 42.70, false}, {-0.30, 42.80, false},
    {-1.78, 43.37, true},  /* Hendaye : côte atlantique */
    {-1.45, 43.60, true},  {-1.25, 44.60, true},  {-1.15, 45.60, true}, {-1.25, 46.15, true},
    {-2.20, 46.80, true},  {-2.15, 47.25, true},  {-3.40, 47.70, true}, {-4.35, 47.80, true},
    {-4.75, 48.35, true},  /* pointe de Bretagne */
    {-3.90, 48.72, true},  {-3.00, 48.85, true},  {-2.00, 48.65, true}, {-1.60, 48.63, true},
    {-1.85, 49.70, true},  /* La Hague */
    {-1.25, 49.68, true},  {-1.10, 49.37, true},  {0.10, 49.50, true},  {1.40, 50.07, true},
    {1.60, 50.75, true},   {1.85, 50.95, true},
};
#define N_CONTOUR (sizeof CONTOUR / sizeof *CONTOUR)

void vp_reseau_liberer(vp_reseau *r)
{
    if (!r) return;
    free(r->s);
    *r = (vp_reseau){0};
}

double vp_reseau_distance_km(double lat1, double lon1, double lat2, double lon2)
{
    double a1 = lat1 * DEG, a2 = lat2 * DEG, dl = (lon2 - lon1) * DEG, da = a2 - a1;
    double h = sin(da / 2.0) * sin(da / 2.0) + cos(a1) * cos(a2) * sin(dl / 2.0) * sin(dl / 2.0);
    return 2.0 * RAYON_KM * asin(sqrt(fmin(1.0, fmax(0.0, h))));
}

bool vp_reseau_en_france(double lat, double lon)
{
    bool dedans = false;
    for (size_t i = 0, j = N_CONTOUR - 1; i < N_CONTOUR; j = i++) {
        double xi = CONTOUR[i].lon, yi = CONTOUR[i].lat, xj = CONTOUR[j].lon, yj = CONTOUR[j].lat;
        if ((yi > lat) != (yj > lat) && lon < (xj - xi) * (lat - yi) / (yj - yi) + xi) dedans = !dedans;
    }
    return dedans;
}

/* Distance (km) d'un point à un segment, en coordonnées planes locales. */
static double distance_segment_km(double lat, double lon, double lat1, double lon1, double lat2, double lon2)
{
    double k = cos(lat * DEG) * RAYON_KM * DEG, m = RAYON_KM * DEG;
    double px = (lon - lon1) * k, py = (lat - lat1) * m, sx = (lon2 - lon1) * k, sy = (lat2 - lat1) * m;
    double l2 = sx * sx + sy * sy, t = l2 > 0.0 ? (px * sx + py * sy) / l2 : 0.0;
    t = fmin(1.0, fmax(0.0, t));
    return hypot(px - t * sx, py - t * sy);
}

double vp_reseau_distance_cote_km(double lat, double lon)
{
    double d = 1e9;
    for (size_t i = 0; i < N_CONTOUR; i++) {
        if (!CONTOUR[i].cote) continue;
        size_t j = (i + 1) % N_CONTOUR;
        d = fmin(d, distance_segment_km(lat, lon, CONTOUR[i].lat, CONTOUR[i].lon, CONTOUR[j].lat, CONTOUR[j].lon));
    }
    return d;
}

/* ---- Lecture ----------------------------------------------------------------------------- */

[[nodiscard]] static int ajouter(vp_reseau *r, const char *pays, size_t n_pays, double lat, double lon)
{
    size_t taille;
    if (ckd_add(&taille, r->n, (size_t)1) || ckd_mul(&taille, taille, sizeof *r->s)) return GC_ERR_NOMEM;
    vp_station *s = realloc(r->s, taille);
    if (!s) return GC_ERR_NOMEM;
    r->s = s;
    vp_station *x = &r->s[r->n++];
    memset(x, 0, sizeof *x);
    for (size_t i = 0; i < n_pays && i < 3; i++) x->pays[i] = pays[i];
    x->lat_deg = lat;
    x->lon_deg = lon;
    return GC_OK;
}

/* Champ de rang k (séparateur `sep`) d'une ligne : vrai et (début, longueur) s'il existe. */
static bool champ(const uint8_t *l, size_t n, char sep, size_t k, const uint8_t **debut, size_t *len)
{
    size_t rang = 0, d = 0;
    for (size_t i = 0; i <= n; i++) {
        if (i < n && l[i] != (uint8_t)sep) continue;
        if (rang == k) {
            *debut = l + d;
            *len = i - d;
            return true;
        }
        rang++;
        d = i + 1;
    }
    return false;
}

/* Nombre décimal d'un champ (au plus 31 caractères) : faux s'il est vide ou illisible. */
static bool nombre(const uint8_t *c, size_t n, double *out)
{
    char tmp[32];
    if (n == 0 || n >= sizeof tmp) return false;
    memcpy(tmp, c, n);
    tmp[n] = '\0';
    char *fin;
    double v = strtod(tmp, &fin);
    if (fin == tmp || *fin != '\0' || !isfinite(v)) return false;
    *out = v;
    return true;
}

static bool contient(const uint8_t *c, size_t n, const char *motif)
{
    size_t m = strlen(motif);
    for (size_t i = 0; i + m <= n; i++) {
        bool egal = true;
        for (size_t j = 0; j < m && egal; j++) {
            uint8_t a = c[i + j];
            if (a >= 'A' && a <= 'Z') a = (uint8_t)(a - 'A' + 'a');
            egal = a == (uint8_t)motif[j];
        }
        if (egal) return true;
    }
    return false;
}

/* Vrai si la liste de messages RTCM d'un flux contient des observations (1001 à 1004, 1009 à
 * 1012, ou un message MSM 107x à 113x). Une liste vide est acceptée (format non détaillé). */
static bool a_des_observations(const uint8_t *c, size_t n)
{
    if (n == 0) return true;
    bool un_nombre = false;
    size_t i = 0;
    while (i < n) {
        while (i < n && (c[i] < '0' || c[i] > '9')) i++;
        unsigned long v = 0;
        size_t d = i;
        while (i < n && c[i] >= '0' && c[i] <= '9' && i - d < 6) v = v * 10 + (unsigned long)(c[i++] - '0');
        while (i < n && c[i] >= '0' && c[i] <= '9') i++;
        if (i == d) break;
        /* Le débit entre parenthèses, « 1077(1) », n'est pas un message. */
        if (d > 0 && c[d - 1] == '(') continue;
        un_nombre = true;
        if ((v >= 1001 && v <= 1004) || (v >= 1009 && v <= 1012) || (v >= 1071 && v <= 1137)) return true;
    }
    return !un_nombre;
}

int vp_reseau_lire_sourcetable(const uint8_t *b, size_t n, vp_reseau *out)
{
    if (!out || (!b && n)) return GC_ERR_NULL;
    *out = (vp_reseau){0};
    size_t i = 0;
    while (i < n) {
        size_t d = i;
        while (i < n && b[i] != '\n') i++;
        size_t len = i - d;
        i++;
        if (len > 0 && b[d + len - 1] == '\r') len--;
        const uint8_t *l = b + d, *c;
        size_t lc;
        if (len < 4 || memcmp(l, "STR;", 4) != 0) continue;
        out->lues++;
        const uint8_t *nom, *format, *messages, *pays, *clat, *clon;
        size_t n_nom, n_format, n_messages, n_pays, n_lat, n_lon;
        double lat, lon;
        bool ok = champ(l, len, ';', 1, &nom, &n_nom) && champ(l, len, ';', 3, &format, &n_format) &&
                  champ(l, len, ';', 4, &messages, &n_messages) && champ(l, len, ';', 8, &pays, &n_pays) &&
                  champ(l, len, ';', 9, &clat, &n_lat) && champ(l, len, ';', 10, &clon, &n_lon) && nombre(clat, n_lat, &lat) &&
                  nombre(clon, n_lon, &lon);
        /* Flux sans observations : corrections SSR, point de montage en « _C », flux « no-near ». */
        if (ok && (contient(format, n_format, "ssr") || contient(messages, n_messages, "ssr") || !a_des_observations(messages, n_messages)))
            ok = false;
        if (ok && n_nom >= 2 && nom[n_nom - 2] == '_' && (nom[n_nom - 1] == 'C' || nom[n_nom - 1] == 'c')) ok = false;
        for (size_t k = 11; ok && champ(l, len, ';', k, &c, &lc); k++)
            if (contient(c, lc, "no-near")) ok = false;
        /* Position absente (0 ; 0) ou hors du globe. */
        if (ok && (fabs(lat) > 90.0 || fabs(lon) > 360.0 || (fabs(lat) < 1e-9 && fabs(lon) < 1e-9))) ok = false;
        if (!ok) {
            out->ecartees++;
            continue;
        }
        if (lon > 180.0) lon -= 360.0;
        /* Arrondi à 0,01° dès la lecture : la position exacte d'une base ne sort pas d'ici. */
        lat = round(lat * 100.0) / 100.0;
        lon = round(lon * 100.0) / 100.0;
        int rc = ajouter(out, (const char *)pays, n_pays, lat, lon);
        if (rc != GC_OK) {
            vp_reseau_liberer(out);
            return rc;
        }
    }
    return GC_OK;
}

int vp_reseau_lire_m3g(const uint8_t *b, size_t n, vp_reseau *out)
{
    if (!out || (!b && n)) return GC_ERR_NULL;
    *out = (vp_reseau){0};
    size_t i = 0;
    bool entete = true;
    while (i < n) {
        size_t d = i;
        while (i < n && b[i] != '\n') i++;
        size_t len = i - d;
        i++;
        if (len > 0 && b[d + len - 1] == '\r') len--;
        if (entete) {
            entete = false;
            continue;
        }
        if (len == 0) continue;
        out->lues++;
        const uint8_t *l = b + d, *pays, *clat, *clon, *rec, *ant;
        size_t n_pays, n_lat, n_lon, n_rec, n_ant;
        double lat, lon;
        bool ok = champ(l, len, ',', 1, &pays, &n_pays) && champ(l, len, ',', 2, &clat, &n_lat) &&
                  champ(l, len, ',', 3, &clon, &n_lon) && champ(l, len, ',', 5, &rec, &n_rec) && champ(l, len, ',', 6, &ant, &n_ant) &&
                  nombre(clat, n_lat, &lat) && nombre(clon, n_lon, &lon);
        /* Station dont l'équipement est retiré : pas une base. */
        if (ok && (n_rec == 0 || n_ant == 0)) ok = false;
        if (ok && (fabs(lat) > 90.0 || fabs(lon) > 180.0)) ok = false;
        if (!ok) {
            out->ecartees++;
            continue;
        }
        int rc = ajouter(out, (const char *)pays, n_pays, lat, lon);
        if (rc != GC_OK) {
            vp_reseau_liberer(out);
            return rc;
        }
    }
    return GC_OK;
}

/* ---- Couverture -------------------------------------------------------------------------- */

static int cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

static double centile(double *v, size_t n, double p)
{
    if (n == 0) return 0.0;
    qsort(v, n, sizeof *v, cmp_double);
    size_t k = (size_t)floor(p * (double)(n - 1) + 0.5);
    return v[k < n ? k : n - 1];
}

/* Base la plus proche d'un point : distance (km) ; 1e9 pour un réseau vide. */
static double plus_proche(const vp_reseau *r, double lat, double lon, size_t sauf)
{
    double d = 1e9;
    for (size_t i = 0; i < r->n; i++) {
        if (i == sauf) continue;
        /* Rejet rapide : plus d'un degré et demi de latitude d'écart ne peut pas battre 150 km. */
        if (d < 150.0 && fabs(r->s[i].lat_deg - lat) > 1.5) continue;
        d = fmin(d, vp_reseau_distance_km(lat, lon, r->s[i].lat_deg, r->s[i].lon_deg));
    }
    return d;
}

int vp_reseau_couverture(const vp_reseau *r, vp_couverture *out)
{
    if (!r || !out) return GC_ERR_NULL;
    *out = (vp_couverture){0};
    if (r->n == 0) return GC_NONE;
    size_t n_lat = (size_t)((LAT_MAX - LAT_MIN) / PAS_GRILLE_DEG) + 1, n_lon = (size_t)((LON_MAX - LON_MIN) / PAS_GRILLE_DEG) + 1;
    double *dist = malloc(n_lat * n_lon * sizeof *dist), *poids = malloc(n_lat * n_lon * sizeof *poids);
    double *vois = malloc(r->n * sizeof *vois);
    if (!dist || !poids || !vois) {
        free(dist);
        free(poids);
        free(vois);
        return GC_ERR_NOMEM;
    }
    size_t nc = 0;
    double total = 0.0, proche = 0.0, moyenne = 0.0, loin = 0.0;
    for (size_t a = 0; a < n_lat; a++)
        for (size_t o = 0; o < n_lon; o++) {
            double lat = LAT_MIN + (double)a * PAS_GRILLE_DEG, lon = LON_MIN + (double)o * PAS_GRILLE_DEG;
            if (!vp_reseau_en_france(lat, lon)) continue;
            double d = plus_proche(r, lat, lon, SIZE_MAX), w = cos(lat * DEG);
            dist[nc] = d;
            poids[nc] = w;
            nc++;
            total += w;
            if (d < 15.0)
                proche += w;
            else if (d <= 50.0)
                moyenne += w;
            else
                loin += w;
        }
    out->cellules = nc;
    if (total > 0.0) {
        out->part_proche = proche / total;
        out->part_moyenne = moyenne / total;
        out->part_loin = loin / total;
    }
    for (size_t i = 0; i < nc; i++) out->distance_max_km = fmax(out->distance_max_km, dist[i]);
    out->distance_mediane_km = centile(dist, nc, 0.5);
    out->distance_p90_km = centile(dist, nc, 0.9);
    /* Voisine la plus proche de chaque base située sur le territoire. */
    size_t nv = 0;
    for (size_t i = 0; i < r->n; i++)
        if (vp_reseau_en_france(r->s[i].lat_deg, r->s[i].lon_deg)) {
            out->bases_du_pays++;
            double d = plus_proche(r, r->s[i].lat_deg, r->s[i].lon_deg, i);
            /* Deux bases au même point arrondi : distance nulle, gardée telle quelle. Une base
             * seule au monde n'a pas de voisine. */
            if (d < 1e8) vois[nv++] = d;
        }
    for (size_t i = 0; i < nv; i++) out->voisine_max_km = fmax(out->voisine_max_km, vois[i]);
    out->voisine_mediane_km = centile(vois, nv, 0.5);
    out->voisine_p90_km = centile(vois, nv, 0.9);
    free(dist);
    free(poids);
    free(vois);
    return GC_OK;
}

/* ---- Sites types ------------------------------------------------------------------------- */

typedef struct {
    double d, est, nord;
} voisine;

static int cmp_voisine(const void *a, const void *b)
{
    double x = ((const voisine *)a)->d, y = ((const voisine *)b)->d;
    return (x > y) - (x < y);
}

/* Décrit un point : ses bases les plus proches, le nombre à moins de 30 km, le secteur vide. */
[[nodiscard]] static int decrire(const vp_reseau *r, double lat, double lon, vp_site *s)
{
    voisine *v = malloc(r->n * sizeof *v);
    double *az = malloc(r->n * sizeof *az);
    if (!v || !az) {
        free(v);
        free(az);
        return GC_ERR_NOMEM;
    }
    size_t n_az = 0;
    *s = (vp_site){.lat_deg = lat, .lon_deg = lon, .secteur_vide_deg = 360.0};
    double k = cos(lat * DEG) * RAYON_KM * DEG, m = RAYON_KM * DEG;
    for (size_t i = 0; i < r->n; i++) {
        v[i].d = vp_reseau_distance_km(lat, lon, r->s[i].lat_deg, r->s[i].lon_deg);
        v[i].est = (r->s[i].lon_deg - lon) * k;
        v[i].nord = (r->s[i].lat_deg - lat) * m;
        if (v[i].d < 30.0) s->bases_30km++;
        if (v[i].d < 100.0 && v[i].d > 0.01) az[n_az++] = atan2(v[i].est, v[i].nord) / DEG;
    }
    qsort(v, r->n, sizeof *v, cmp_voisine);
    /* Bases au même point arrondi : une seule est gardée (deux bases confondues ne font pas un triangle). */
    size_t pris = 0;
    for (size_t i = 0; i < r->n && pris < VP_SITE_BASES; i++) {
        bool double_ = false;
        for (size_t q = 0; q < pris; q++)
            if (hypot(v[i].est - s->est_km[q], v[i].nord - s->nord_km[q]) < 0.5) double_ = true;
        if (double_) continue;
        s->est_km[pris] = v[i].est;
        s->nord_km[pris] = v[i].nord;
        s->distance_km[pris] = v[i].d;
        pris++;
    }
    s->trouve = pris == VP_SITE_BASES;
    s->proche_km = r->n ? v[0].d : 1e9;
    if (n_az >= 2) {
        qsort(az, n_az, sizeof *az, cmp_double);
        double trou = az[0] + 360.0 - az[n_az - 1];
        for (size_t i = 1; i < n_az; i++) trou = fmax(trou, az[i] - az[i - 1]);
        s->secteur_vide_deg = trou;
    }
    free(v);
    free(az);
    return GC_OK;
}

int vp_reseau_sites(const vp_reseau *r, vp_site out[VP_N_SITES])
{
    if (!r || !out) return GC_ERR_NULL;
    for (int k = 0; k < VP_N_SITES; k++) out[k] = (vp_site){0};
    if (r->n < VP_SITE_BASES) return GC_NONE;
    vp_couverture c;
    int rc = vp_reseau_couverture(r, &c);
    if (rc != GC_OK) return rc;
    /* Grille plus lâche (0,1°) : trois sites à choisir, pas une carte. */
    bool has[VP_N_SITES] = {false, false, false};
    double note[VP_N_SITES] = {0.0, 0.0, 0.0};
    for (double lat = LAT_MIN; lat <= LAT_MAX; lat += 0.1)
        for (double lon = LON_MIN; lon <= LON_MAX; lon += 0.1) {
            if (!vp_reseau_en_france(lat, lon)) continue;
            vp_site s;
            rc = decrire(r, lat, lon, &s);
            if (rc != GC_OK) return rc;
            if (!s.trouve) continue;
            double cote = vp_reseau_distance_cote_km(lat, lon);
            /* Centre dense : le plus de bases à moins de 30 km, loin de la côte. */
            double n_centre = (double)s.bases_30km - 0.01 * s.proche_km;
            if (cote > 50.0 && s.secteur_vide_deg < 120.0 && (!has[VP_SITE_CENTRE] || n_centre > note[VP_SITE_CENTRE])) {
                has[VP_SITE_CENTRE] = true;
                note[VP_SITE_CENTRE] = n_centre;
                out[VP_SITE_CENTRE] = s;
            }
            /* Bord côtier : près de la côte, plus de 180° sans base, distance la plus courante. */
            double n_bord = -fabs(s.proche_km - c.distance_mediane_km);
            if (cote < 10.0 && s.secteur_vide_deg > 180.0 && (!has[VP_SITE_BORD] || n_bord > note[VP_SITE_BORD])) {
                has[VP_SITE_BORD] = true;
                note[VP_SITE_BORD] = n_bord;
                out[VP_SITE_BORD] = s;
            }
            /* Trou : le plus loin de toute base, mais entouré. */
            if (cote > 30.0 && s.secteur_vide_deg < 120.0 && (!has[VP_SITE_TROU] || s.proche_km > note[VP_SITE_TROU])) {
                has[VP_SITE_TROU] = true;
                note[VP_SITE_TROU] = s.proche_km;
                out[VP_SITE_TROU] = s;
            }
        }
    for (int k = 0; k < VP_N_SITES; k++) out[k].trouve = has[k];
    return GC_OK;
}

/* ---- Stations témoins -------------------------------------------------------------------- */

#define ZONE_COTE_MAX_KM 100.0
#define MARGE_DEG 1.0

/* Projection plane locale (km) : assez juste à l'échelle du pays pour mailler et tester un point. */
static void plan_local(double lat, double lon, double *x, double *y)
{
    *x = (lon - 2.5) * cos(46.5 * DEG) * RAYON_KM * DEG;
    *y = (lat - 46.5) * RAYON_KM * DEG;
}

int vp_reseau_temoins(const vp_reseau *r, double rayon_km, vp_temoins *out)
{
    if (!r || !out) return GC_ERR_NULL;
    *out = (vp_temoins){.rayon_km = rayon_km};
    /* Bases du voisinage du territoire. */
    size_t n = 0;
    double *xy = malloc((r->n ? r->n : 1) * 2 * sizeof *xy), *voisine = malloc((r->n ? r->n : 1) * sizeof *voisine);
    int *role = calloc(r->n ? r->n : 1, sizeof *role); /* 0 : libre de choix ; 1 : gardée ; 2 : témoin */
    size_t *ordre = malloc((r->n ? r->n : 1) * sizeof *ordre);
    if (!xy || !voisine || !role || !ordre) {
        free(xy);
        free(voisine);
        free(role);
        free(ordre);
        return GC_ERR_NOMEM;
    }
    for (size_t i = 0; i < r->n; i++) {
        double lat = r->s[i].lat_deg, lon = r->s[i].lon_deg;
        if (lat < LAT_MIN - MARGE_DEG || lat > LAT_MAX + MARGE_DEG || lon < LON_MIN - MARGE_DEG || lon > LON_MAX + MARGE_DEG) continue;
        plan_local(lat, lon, &xy[2 * n], &xy[2 * n + 1]);
        n++;
    }
    out->bases = n;
    int rc = GC_NONE;
    size_t *tris = nullptr;
    double *pts = nullptr;
    size_t *rang = nullptr;
    bool *avec = nullptr;
    if (n < 4) goto fin;
    /* Voisine la plus proche de chaque base, puis tri des bases les plus serrées aux plus espacées. */
    for (size_t i = 0; i < n; i++) {
        voisine[i] = 1e18;
        for (size_t j = 0; j < n; j++)
            if (j != i) voisine[i] = fmin(voisine[i], hypot(xy[2 * i] - xy[2 * j], xy[2 * i + 1] - xy[2 * j + 1]));
        ordre[i] = i;
    }
    for (size_t i = 1; i < n; i++) {
        size_t x = ordre[i], j = i;
        while (j > 0 && voisine[ordre[j - 1]] > voisine[x]) {
            ordre[j] = ordre[j - 1];
            j--;
        }
        ordre[j] = x;
    }
    /* Choix glouton : une base devient témoin si une base non témoin est à moins de `rayon_km` ;
     * cette voisine est alors gardée. */
    for (size_t q = 0; q < n; q++) {
        size_t i = ordre[q];
        if (role[i] != 0) continue;
        size_t garde = SIZE_MAX;
        double meilleure = rayon_km;
        for (size_t j = 0; j < n; j++) {
            if (j == i || role[j] == 2) continue;
            double d = hypot(xy[2 * i] - xy[2 * j], xy[2 * i + 1] - xy[2 * j + 1]);
            if (d <= meilleure) {
                meilleure = d;
                garde = j;
            }
        }
        if (garde == SIZE_MAX) {
            role[i] = 1;
            continue;
        }
        role[i] = 2;
        role[garde] = 1;
        out->temoins++;
    }
    /* Maillage des bases gardées (les positions confondues, à moins de 100 m, n'y entrent qu'une fois). */
    pts = malloc(n * 2 * sizeof *pts);
    rang = malloc(n * sizeof *rang);
    rc = GC_ERR_NOMEM;
    if (!pts || !rang) goto fin;
    size_t np = 0;
    for (size_t i = 0; i < n; i++) {
        if (role[i] == 2) continue;
        bool doublon = false;
        for (size_t j = 0; j < np && !doublon; j++) doublon = hypot(pts[2 * j] - xy[2 * i], pts[2 * j + 1] - xy[2 * i + 1]) < 0.1;
        if (doublon) continue;
        pts[2 * np] = xy[2 * i];
        pts[2 * np + 1] = xy[2 * i + 1];
        rang[np++] = i;
    }
    rc = GC_NONE;
    if (np < 3) goto fin;
    size_t ntri = 0;
    rc = ge_delaunay(pts, np, &tris, &ntri);
    if (rc != GC_OK) {
        rc = rc < 0 ? rc : GC_NONE;
        goto fin;
    }
    avec = calloc(ntri ? ntri : 1, sizeof *avec);
    bool *zone = calloc(ntri ? ntri : 1, sizeof *zone);
    if (!avec || !zone) {
        free(zone);
        rc = GC_ERR_NOMEM;
        goto fin;
    }
    for (size_t t = 0; t < ntri; t++) {
        const double *a = &pts[2 * tris[3 * t]], *b = &pts[2 * tris[3 * t + 1]], *c = &pts[2 * tris[3 * t + 2]];
        double cote = fmax(hypot(a[0] - b[0], a[1] - b[1]), fmax(hypot(b[0] - c[0], b[1] - c[1]), hypot(c[0] - a[0], c[1] - a[1])));
        /* Centre du triangle, ramené en latitude et longitude. */
        double gx = (a[0] + b[0] + c[0]) / 3.0, gy = (a[1] + b[1] + c[1]) / 3.0;
        double lat = 46.5 + gy / (RAYON_KM * DEG), lon = 2.5 + gx / (cos(46.5 * DEG) * RAYON_KM * DEG);
        zone[t] = cote <= ZONE_COTE_MAX_KM && vp_reseau_en_france(lat, lon);
        if (zone[t]) out->zones++;
    }
    /* Chaque témoin dans sa zone. */
    for (size_t i = 0; i < n; i++) {
        if (role[i] != 2) continue;
        for (size_t t = 0; t < ntri; t++) {
            if (!zone[t]) continue;
            double w[3];
            if (gv_poids_barycentriques(&pts[2 * tris[3 * t]], &pts[2 * tris[3 * t + 1]], &pts[2 * tris[3 * t + 2]], &xy[2 * i], w) != GC_OK) continue;
            if (w[0] >= -1e-9 && w[1] >= -1e-9 && w[2] >= -1e-9) {
                avec[t] = true;
                break;
            }
        }
    }
    for (size_t t = 0; t < ntri; t++) out->zones_avec_temoin += zone[t] && avec[t];
    /* Bases surveillées : sommets d'une zone à témoin ; zones voisines : celles qui en ont une. */
    bool *surv = calloc(np, sizeof *surv), *voisines = calloc(ntri ? ntri : 1, sizeof *voisines);
    if (!surv || !voisines) {
        free(surv);
        free(voisines);
        free(zone);
        rc = GC_ERR_NOMEM;
        goto fin;
    }
    for (size_t t = 0; t < ntri; t++)
        if (zone[t] && avec[t])
            for (int z = 0; z < 3; z++) surv[tris[3 * t + z]] = true;
    out->bases_gardees = np;
    for (size_t i = 0; i < np; i++) out->bases_surveillees += surv[i];
    for (size_t t = 0; t < ntri; t++) {
        voisines[t] = zone[t] && (surv[tris[3 * t]] || surv[tris[3 * t + 1]] || surv[tris[3 * t + 2]]);
        out->zones_voisines += voisines[t];
    }
    double part_v = 0.0;
    /* Territoire : dans une zone, dans une zone à témoin, à moins de 15 km d'une base avant et après. */
    double total = 0.0, dans = 0.0, protege = 0.0, avant = 0.0, apres = 0.0;
    for (double lat = LAT_MIN; lat <= LAT_MAX; lat += 0.1)
        for (double lon = LON_MIN; lon <= LON_MAX; lon += 0.1) {
            if (!vp_reseau_en_france(lat, lon)) continue;
            double p[2], poids = cos(lat * DEG);
            plan_local(lat, lon, &p[0], &p[1]);
            total += poids;
            double d_avant = 1e18, d_apres = 1e18;
            for (size_t i = 0; i < n; i++) {
                double d = hypot(xy[2 * i] - p[0], xy[2 * i + 1] - p[1]);
                d_avant = fmin(d_avant, d);
                if (role[i] != 2) d_apres = fmin(d_apres, d);
            }
            if (d_avant < 15.0) avant += poids;
            if (d_apres < 15.0) apres += poids;
            for (size_t t = 0; t < ntri; t++) {
                if (!zone[t]) continue;
                double w[3];
                if (gv_poids_barycentriques(&pts[2 * tris[3 * t]], &pts[2 * tris[3 * t + 1]], &pts[2 * tris[3 * t + 2]], p, w) != GC_OK) continue;
                if (w[0] >= 0.0 && w[1] >= 0.0 && w[2] >= 0.0) {
                    dans += poids;
                    if (avec[t]) protege += poids;
                    if (voisines[t]) part_v += poids;
                    break;
                }
            }
        }
    if (total > 0.0) {
        out->part_zones = dans / total;
        out->part_avec_temoin = protege / total;
        out->part_voisines = part_v / total;
        out->part_proche_avant = avant / total;
        out->part_proche_apres = apres / total;
    }
    free(zone);
    free(surv);
    free(voisines);
    rc = GC_OK;
fin:
    free(avec);
    free(tris);
    free(pts);
    free(rang);
    free(xy);
    free(voisine);
    free(role);
    free(ordre);
    return rc;
}
