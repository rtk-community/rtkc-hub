/* Le service par tuiles : port de crates/gnss-vrs/src/tuiles/service.rs. */
#include "gnss_vrs/gv_tuiles.h"

#include <math.h>
#include <stdckdint.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_bits.h"
#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_rs.h"
#include "gnss_codec/gc_sat.h"
#include "gnss_codec/gc_station.h"
#include "gnss_vrs/gv_geometrie.h"
#include "gnss_vrs/gv_synthese.h"

const char *gv_refus_regle(gv_refus r)
{
    switch (r) {
    case GV_REFUS_HORS: return "HORS";
    case GV_REFUS_OUVERT: return "OUVERT";
    case GV_REFUS_PEU: return "PEU";
    case GV_REFUS_BASE: return "BASE";
    case GV_REFUS_TEMOIN: return "TEMOIN";
    case GV_REFUS_PENTE: return "PENTE";
    }
    return nullptr;
}

static gv_refus refus_de(gv_motif m)
{
    return m == GV_TRIANGLE_OUVERT ? GV_REFUS_OUVERT : m == GV_TROP_PEU_DE_SATELLITES ? GV_REFUS_PEU : GV_REFUS_HORS;
}

bool gv_gardes_zone(const gv_gardes *g, const ge_net_core *core, bool has_triangle, size_t t, gv_refus *refus)
{
    if (!g || !has_triangle) return false;
    if (g->bases && core && t < core->n_triangles &&
        ge_surveillance_bases_zone_ecartee(g->bases, core->triangles[t].stations, 3)) {
        if (refus) *refus = GV_REFUS_BASE;
        return true;
    }
    if (g->temoin && gv_garde_retiree(g->temoin, t)) {
        if (refus) *refus = GV_REFUS_TEMOIN;
        return true;
    }
    return false;
}

void gv_reglages_tuiles_default(gv_reglages_tuiles *r)
{
    *r = (gv_reglages_tuiles){.marge_m = 1000.0,
                              .periode_station_s = 10.0,
                              .methode = GV_LINEAIRE,
                              .hauteur = {false, 0.0},
                              .has_ecart_max = true,
                              .ecart_max_m = GV_ECART_MAX_M,
                              .retour_s = 600.0,
                              .suivi_perso_m = 5000.0};
}

/* ---- Pentes ----------------------------------------------------------------------------------- */
void gv_pentes_free(gv_pentes *p)
{
    if (!p) return;
    free(p->par_satellite);
    *p = (gv_pentes){0};
}

/* `par_satellite.insert(sat, v)` (remplace). */
static int pentes_mettre(gv_pentes *p, gc_sat s, double v, size_t *cap)
{
    size_t lo = 0, hi = p->n_par;
    while (lo < hi) {
        size_t m = lo + (hi - lo) / 2;
        int c = gc_sat_cmp(p->par_satellite[m].sat, s);
        if (c == 0) {
            p->par_satellite[m].pente = v;
            return GC_OK;
        }
        if (c < 0) lo = m + 1;
        else hi = m;
    }
    if (p->n_par == *cap) {
        size_t nc = *cap ? 2 * *cap : 16;
        gv_pente_sat *g = realloc(p->par_satellite, nc * sizeof *g);
        if (!g) return GC_ERR_NOMEM;
        p->par_satellite = g;
        *cap = nc;
    }
    memmove(p->par_satellite + lo + 1, p->par_satellite + lo, (p->n_par - lo) * sizeof *p->par_satellite);
    p->par_satellite[lo] = (gv_pente_sat){s, v};
    p->n_par++;
    return GC_OK;
}

static double val(const gv_erreur_triangle *e, const size_t st[3], int k, bool iono)
{
    for (int i = 0; i < 3; i++)
        if (e->sommets[i].station == st[k]) return iono ? e->sommets[i].iono_m : e->sommets[i].nondisp_m;
    return NAN;
}

static int cmp_f64(const void *a, const void *b) { return gc_total_cmp(*(const double *)a, *(const double *)b); }

int gv_pentes_calc(const ge_net_core *core, const ge_net_epoch *ep, const double *coords, size_t n_coords, size_t t,
                   gv_pentes *out)
{
    if (!core || !ep || (!coords && n_coords) || !out) return GC_ERR_NULL;
    *out = (gv_pentes){0};
    if (t >= core->n_triangles) return GC_OK;
    const size_t *st = core->triangles[t].stations;
    for (int i = 0; i < 3; i++)
        if (st[i] >= n_coords) return GC_OK;
    double ax = coords[2 * st[0]], ay = coords[2 * st[0] + 1];
    double x1 = coords[2 * st[1]] - ax, y1 = coords[2 * st[1] + 1] - ay;
    double x2 = coords[2 * st[2]] - ax, y2 = coords[2 * st[2] + 1] - ay;
    double det = x1 * y2 - x2 * y1;
    if (!isfinite(det) || fabs(det) < 1.0) return GC_OK;
    gv_erreur_triangle *er;
    size_t ne;
    int rc = gv_erreurs_triangle(core, ep, t, &er, &ne);
    if (rc != GC_OK) return rc;
    /* Termes communs : médiane par (système, sommet, iono). */
    bool has_c[8][3][2] = {{{false}}};
    double communs[8][3][2];
    double *v = malloc((ne + 1) * sizeof *v);
    if (!v) {
        free(er);
        return GC_ERR_NOMEM;
    }
    for (int sys = 0; sys < 8; sys++) {
        bool present = false;
        for (size_t i = 0; i < ne; i++) present |= (int)er[i].sat.sys == sys;
        if (!present) continue;
        for (int k = 0; k < 3; k++)
            for (int io = 0; io < 2; io++) {
                size_t nv = 0;
                for (size_t i = 0; i < ne; i++) {
                    if ((int)er[i].sat.sys != sys) continue;
                    double x = val(&er[i], st, k, io == 0);
                    if (isfinite(x)) v[nv++] = x;
                }
                if (!nv) continue;
                qsort(v, nv, sizeof *v, cmp_f64);
                has_c[sys][k][io] = true;
                communs[sys][k][io] = v[nv / 2];
            }
    }
    free(v);
    size_t cap = 0;
    for (size_t i = 0; rc == GC_OK && i < ne; i++) {
        const gv_erreur_triangle *e = &er[i];
        int sys = (int)e->sat.sys;
        double g[2];
        for (int io = 0; io < 2; io++) {
            double c[3];
            for (int k = 0; k < 3; k++) {
                double cm = (sys >= 0 && sys < 8 && has_c[sys][k][io]) ? communs[sys][k][io] : NAN;
                c[k] = val(e, st, k, io == 0) - cm;
            }
            double d1 = c[1] - c[0], d2 = c[2] - c[0];
            double gx = (d1 * y2 - d2 * y1) / det;
            double gy = (x1 * d2 - x2 * d1) / det;
            g[io] = hypot(gx, gy);
        }
        if (isfinite(g[0]) && isfinite(g[1])) {
            out->iono = fmax(out->iono, g[0]);
            out->nondisp = fmax(out->nondisp, g[1]);
            out->n++;
            rc = pentes_mettre(out, e->sat, hypot(g[0], g[1]), &cap);
        }
    }
    free(er);
    if (rc != GC_OK) gv_pentes_free(out);
    return rc;
}

static int cmp_desc(const void *a, const void *b) { return gc_total_cmp(*(const double *)b, *(const double *)a); }

int gv_pentes_triees(const gv_pentes *p, double **out)
{
    if (!p || !out) return GC_ERR_NULL;
    *out = malloc((p->n_par + 1) * sizeof **out);
    if (!*out) return GC_ERR_NOMEM;
    for (size_t i = 0; i < p->n_par; i++) (*out)[i] = p->par_satellite[i].pente;
    qsort(*out, p->n_par, sizeof **out, cmp_desc); /* valeurs seules : l'ordre des égales est sans effet */
    return GC_OK;
}

int gv_pentes_pire(const gv_pentes *a, const gv_pentes *b, gv_pentes *out)
{
    if (!a || !b || !out) return GC_ERR_NULL;
    *out = (gv_pentes){.iono = fmax(a->iono, b->iono), .nondisp = fmax(a->nondisp, b->nondisp),
                       .n = a->n < b->n ? a->n : b->n};
    size_t cap = 0;
    for (size_t i = 0; i < a->n_par; i++)
        if (pentes_mettre(out, a->par_satellite[i].sat, a->par_satellite[i].pente, &cap) != GC_OK) {
            gv_pentes_free(out);
            return GC_ERR_NOMEM;
        }
    for (size_t i = 0; i < b->n_par; i++) {
        double x = b->par_satellite[i].pente;
        size_t k = 0;
        while (k < out->n_par && gc_sat_cmp(out->par_satellite[k].sat, b->par_satellite[i].sat) != 0) k++;
        if (k < out->n_par) x = fmax(out->par_satellite[k].pente, x);
        if (pentes_mettre(out, b->par_satellite[i].sat, x, &cap) != GC_OK) {
            gv_pentes_free(out);
            return GC_ERR_NOMEM;
        }
    }
    return GC_OK;
}

double gv_pentes_ecart_m(const gv_pentes *p, double d_m) { return p ? d_m * hypot(p->iono, p->nondisp) : NAN; }

/* ---- Trames de station ------------------------------------------------------------------------- */
int gv_encode_1008(uint16_t station_id, const char *antenne, size_t n, uint8_t *out, size_t cap, size_t *out_len)
{
    if ((!antenne && n) || !out_len || (!out && cap)) return GC_ERR_NULL;
    size_t k = n < 31 ? n : 31;
    size_t need = 6 + k;
    *out_len = need;
    if (cap < need) return GC_ERR_BUF;
    gc_bitwriter w;
    gc_bw_init(&w, out, cap);
    gc_bw_u(&w, 1008, 12);
    gc_bw_u(&w, station_id, 12);
    gc_bw_u(&w, k, 8);
    for (size_t i = 0; i < k; i++) gc_bw_u(&w, (uint8_t)antenne[i], 8);
    gc_bw_u(&w, 0, 8);
    gc_bw_u(&w, 0, 8);
    *out_len = gc_bw_len_bytes(&w);
    return GC_OK;
}

int gv_trames_station(uint16_t station_id, const double position[3], uint8_t *out, size_t cap, size_t *out_len)
{
    if (!position || !out_len || (!out && cap)) return GC_ERR_NULL;
    gc_station_position p = {.msg_type = 1005,
                             .station_id = station_id,
                             .itrf_year = 0,
                             .gps = true,
                             .glonass = false,
                             .galileo = true,
                             .non_physical = true,
                             .single_oscillator = true,
                             .quarter_cycle = 0,
                             .x = position[0],
                             .y = position[1],
                             .z = position[2]};
    uint8_t charges[4][GC_1033_MAX_LEN + 8];
    size_t lens[4];
    bool ok[4];
    ok[0] = gc_encode_1005(&p, charges[0], sizeof charges[0], &lens[0]) == GC_OK;
    p.msg_type = 1006;
    p.has_antenna_height = true;
    p.antenna_height = 0.0;
    ok[1] = gc_encode_1005(&p, charges[1], sizeof charges[1], &lens[1]) == GC_OK;
    gc_receiver_info ri;
    memset(&ri, 0, sizeof ri);
    ri.station_id = station_id;
    gc_rtcm_str_set(&ri.antenna, GV_ANTENNE_NULLE, strlen(GV_ANTENNE_NULLE));
    gc_rtcm_str_set(&ri.receiver, GV_RECEPTEUR_TUILES, strlen(GV_RECEPTEUR_TUILES));
    gc_rtcm_str_set(&ri.firmware, "0.1.0", 5);
    ok[2] = gc_encode_1033(&ri, charges[2], sizeof charges[2], &lens[2]) == GC_OK;
    ok[3] = gv_encode_1008(station_id, GV_ANTENNE_NULLE, strlen(GV_ANTENNE_NULLE), charges[3], sizeof charges[3],
                           &lens[3]) == GC_OK;
    size_t n = 0;
    uint8_t trame[GC_MAX_FRAME];
    for (int i = 0; i < 4; i++) {
        size_t w;
        gc_frame_error fe;
        /* Un 1005 refusé (position hors bornes) rend une charge vide en Rust : sa trame est vide
         * aussi (6 octets). */
        if (gc_try_encode_frame(charges[i], ok[i] ? lens[i] : 0, trame, sizeof trame, &w, &fe) != GC_OK) continue;
        if (n + w <= cap) memcpy(out + n, trame, w);
        n += w;
    }
    *out_len = n;
    return n <= cap ? GC_OK : GC_ERR_BUF;
}

/* ---- Ensembles d'identifiants ------------------------------------------------------------------- */
typedef struct {
    uint64_t *v;
    size_t n, cap;
} ids_t;

static size_t ids_rang(const ids_t *s, uint64_t id, bool *t)
{
    size_t lo = 0, hi = s->n;
    while (lo < hi) {
        size_t m = lo + (hi - lo) / 2;
        if (s->v[m] == id) {
            *t = true;
            return m;
        }
        if (s->v[m] < id) lo = m + 1;
        else hi = m;
    }
    *t = false;
    return lo;
}
static bool ids_a(const ids_t *s, uint64_t id)
{
    bool t;
    (void)ids_rang(s, id, &t);
    return t;
}
static int ids_mettre(ids_t *s, uint64_t id)
{
    bool t;
    size_t i = ids_rang(s, id, &t);
    if (t) return GC_OK;
    if (s->n == s->cap) {
        size_t nc = s->cap ? 2 * s->cap : 8;
        uint64_t *g = realloc(s->v, nc * sizeof *g);
        if (!g) return GC_ERR_NOMEM;
        s->v = g;
        s->cap = nc;
    }
    memmove(s->v + i + 1, s->v + i, (s->n - i) * sizeof *s->v);
    s->v[i] = id;
    s->n++;
    return GC_OK;
}
static void ids_oter(ids_t *s, uint64_t id)
{
    bool t;
    size_t i = ids_rang(s, id, &t);
    if (!t) return;
    memmove(s->v + i, s->v + i + 1, (s->n - i - 1) * sizeof *s->v);
    s->n--;
}

/* ---- Flux, abonnés --------------------------------------------------------------------------- */
struct gv_flux {
    gv_tuile tuile;
    uint16_t station_id;
    double centre[3];
    double centre_reseau[2];
    ge_msm7_encoder encodeur;
    ids_t abonnes, arrivants;
    gv_octets entete;
    bool has_derniere_station;
    ge_epoch derniere_station;
    bool epinglee;
    bool has_refus;
    gv_refus refus;
    bool has_derniere;
    ge_epoch_obs derniere;
    bool has_octets;
    gv_octets octets;
    uint64_t servies;
    uint64_t refusees[GV_N_REFUS];
};

gv_tuile gv_flux_tuile(const gv_flux *f) { return f->tuile; }
uint16_t gv_flux_station_id(const gv_flux *f) { return f->station_id; }
void gv_flux_centre(const gv_flux *f, double out[3]) { memcpy(out, f->centre, sizeof f->centre); }
size_t gv_flux_abonnes(const gv_flux *f) { return f->abonnes.n; }
gv_octets gv_flux_entete(const gv_flux *f) { return f->entete; }
bool gv_flux_refus(const gv_flux *f, gv_refus *r)
{
    if (f->has_refus && r) *r = f->refus;
    return f->has_refus;
}
const ge_epoch_obs *gv_flux_derniere(const gv_flux *f) { return f->has_derniere ? &f->derniere : nullptr; }
bool gv_flux_octets(const gv_flux *f, gv_octets *out)
{
    if (out) *out = f->has_octets ? f->octets : (gv_octets){0};
    return f->has_octets;
}
uint64_t gv_flux_servies(const gv_flux *f) { return f->servies; }
uint64_t gv_flux_refusees(const gv_flux *f, gv_refus r) { return (unsigned)r < GV_N_REFUS ? f->refusees[r] : 0; }

static void flux_free(gv_flux *f)
{
    ge_msm7_encoder_free(&f->encodeur);
    free(f->abonnes.v);
    free(f->arrivants.v);
    free(f->entete.p);
    if (f->has_derniere) ge_epoch_obs_free(&f->derniere);
    free(f->octets.p);
    free(f);
}

typedef struct {
    double position[3];
    ge_msm7_encoder encodeur;
    gv_octets entete;
    bool has_derniere_station;
    ge_epoch derniere_station;
    bool arrivee;
    bool has_derniere;
    ge_epoch_obs derniere;
} personnelle;

static void perso_free(personnelle *p)
{
    if (!p) return;
    ge_msm7_encoder_free(&p->encodeur);
    free(p->entete.p);
    if (p->has_derniere) ge_epoch_obs_free(&p->derniere);
    free(p);
}

typedef struct {
    uint64_t id;
    double position[3];
    gv_affectation affectation;
    bool has_triangle;
    size_t triangle;
    personnelle *perso;
    bool has_calme;
    ge_epoch calme_depuis;
} abonne;

/* Pentes d'un triangle, gardées le temps d'une époque. */
typedef struct {
    size_t t;
    gv_pentes p;
} champ_t;
typedef struct {
    champ_t *v;
    size_t n, cap;
} champs_t;

struct gv_service_tuiles {
    gv_pavage pavage;
    gv_reglages_tuiles reglages;
    gv_plan plan;
    double *coords; /* 2 × n */
    double (*marqueurs)[3];
    size_t n;
    size_t (*triangles)[3];
    size_t n_tri;
    gv_flux **flux; /* triés par tuile */
    size_t n_flux, cap_flux;
    abonne *abonnes; /* triés par identifiant */
    size_t n_ab, cap_ab;
    uint64_t syntheses, personnelles;
};

const gv_pavage *gv_service_tuiles_pavage(const gv_service_tuiles *s) { return &s->pavage; }
const gv_reglages_tuiles *gv_service_tuiles_reglages(const gv_service_tuiles *s) { return &s->reglages; }
uint64_t gv_service_tuiles_syntheses(const gv_service_tuiles *s) { return s->syntheses; }
uint64_t gv_service_tuiles_personnelles(const gv_service_tuiles *s) { return s->personnelles; }

static int octets_de(const uint8_t *p, size_t n, gv_octets *out)
{
    out->p = malloc(n ? n : 1);
    if (!out->p) return GC_ERR_NOMEM;
    if (n) memcpy(out->p, p, n);
    out->n = n;
    return GC_OK;
}

static int entete_de(uint16_t id, const double pos[3], gv_octets *out)
{
    uint8_t buf[GV_TRAMES_STATION_MAX];
    size_t n;
    if (gv_trames_station(id, pos, buf, sizeof buf, &n) != GC_OK) return GC_ERR_NOMEM;
    return octets_de(buf, n, out);
}

void gv_service_tuiles_free(gv_service_tuiles *s)
{
    if (!s) return;
    for (size_t i = 0; i < s->n_flux; i++) flux_free(s->flux[i]);
    free(s->flux);
    for (size_t i = 0; i < s->n_ab; i++) perso_free(s->abonnes[i].perso);
    free(s->abonnes);
    free(s->coords);
    free(s->marqueurs);
    free(s->triangles);
    free(s);
}

int gv_service_tuiles_nouveau(const gv_pavage *pavage, const gv_reglages_tuiles *r, const ge_net_core *core,
                              gv_service_tuiles **out)
{
    if (!pavage || !r || !core || !out) return GC_ERR_NULL;
    *out = nullptr;
    size_t n = core->n_stations;
    gv_service_tuiles *s = calloc(1, sizeof *s);
    if (!s) return GC_ERR_NOMEM;
    s->pavage = *pavage;
    s->reglages = *r;
    s->n = n;
    s->coords = malloc((2 * n + 1) * sizeof *s->coords);
    s->marqueurs = malloc((n + 1) * sizeof *s->marqueurs);
    s->n_tri = core->n_triangles;
    s->triangles = malloc((s->n_tri + 1) * sizeof *s->triangles);
    if (!s->coords || !s->marqueurs || !s->triangles) {
        gv_service_tuiles_free(s);
        return GC_ERR_NOMEM;
    }
    for (size_t i = 0; i < n; i++) memcpy(s->marqueurs[i], core->stations[i].marker, sizeof s->marqueurs[i]);
    for (size_t i = 0; i < s->n_tri; i++) memcpy(s->triangles[i], core->triangles[i].stations, sizeof s->triangles[i]);
    int rc = gv_plan_du_reseau((const double (*)[3])s->marqueurs, n, &s->plan);
    if (rc != GC_OK) {
        gv_service_tuiles_free(s);
        return rc;
    }
    gv_coordonnees(&s->plan, (const double (*)[3])s->marqueurs, n, s->coords);
    *out = s;
    return GC_OK;
}

/* `triangle_de` : premier triangle qui contient le point, et ses poids. */
static bool triangle_de(const gv_service_tuiles *s, double e, double no, size_t *k, double w[3])
{
    const double p[2] = {e, no};
    for (size_t i = 0; i < s->n_tri; i++) {
        const size_t *st = s->triangles[i];
        if (st[0] >= s->n || st[1] >= s->n || st[2] >= s->n) continue;
        double ww[3];
        if (gv_poids_barycentriques(&s->coords[2 * st[0]], &s->coords[2 * st[1]], &s->coords[2 * st[2]], p, ww) != GC_OK)
            continue;
        if (gv_dans_le_triangle(ww)) {
            *k = i;
            if (w) memcpy(w, ww, sizeof ww);
            return true;
        }
    }
    return false;
}

static double hauteur_de(const gv_service_tuiles *s, size_t i)
{
    return i < s->n ? ge_geodetic_from_ecef(s->marqueurs[i]).h : 0.0;
}

static double hauteur_interpolee(const gv_service_tuiles *s, double e, double no)
{
    size_t k;
    double w[3];
    if (triangle_de(s, e, no, &k, w)) {
        const size_t *st = s->triangles[k];
        return w[0] * hauteur_de(s, st[0]) + w[1] * hauteur_de(s, st[1]) + w[2] * hauteur_de(s, st[2]);
    }
    if (s->n == 0) return 0.0;
    size_t proche = 0;
    double dp = hypot(s->coords[0] - e, s->coords[1] - no);
    for (size_t i = 1; i < s->n; i++) {
        double d = hypot(s->coords[2 * i] - e, s->coords[2 * i + 1] - no);
        if (gc_total_cmp(d, dp) < 0) proche = i, dp = d;
    }
    return hauteur_de(s, proche);
}

static size_t flux_rang(const gv_service_tuiles *s, gv_tuile t, bool *trouve)
{
    size_t lo = 0, hi = s->n_flux;
    while (lo < hi) {
        size_t m = lo + (hi - lo) / 2;
        int c = gv_tuile_cmp(s->flux[m]->tuile, t);
        if (c == 0) {
            *trouve = true;
            return m;
        }
        if (c < 0) lo = m + 1;
        else hi = m;
    }
    *trouve = false;
    return lo;
}

static gv_flux *flux_de(const gv_service_tuiles *s, gv_tuile t)
{
    bool tr;
    size_t i = flux_rang(s, t, &tr);
    return tr ? s->flux[i] : nullptr;
}

const gv_flux *gv_service_tuiles_flux(const gv_service_tuiles *s, gv_tuile t) { return s ? flux_de(s, t) : nullptr; }
size_t gv_service_tuiles_n_flux(const gv_service_tuiles *s) { return s ? s->n_flux : 0; }
const gv_flux *gv_service_tuiles_flux_rang(const gv_service_tuiles *s, size_t k)
{
    return s && k < s->n_flux ? s->flux[k] : nullptr;
}

/* `ouvrir` : le flux de la tuile, créé s'il manque. */
static int ouvrir(gv_service_tuiles *s, gv_tuile t, gv_flux **out)
{
    bool tr;
    size_t i = flux_rang(s, t, &tr);
    if (tr) {
        *out = s->flux[i];
        return GC_OK;
    }
    gv_flux *f = calloc(1, sizeof *f);
    if (!f) return GC_ERR_NOMEM;
    double prov[3];
    gv_pavage_centre(&s->pavage, t, 0.0, prov);
    double h;
    if (s->reglages.hauteur.fixe) {
        h = s->reglages.hauteur.h_m;
    } else {
        double e, no;
        gv_plan_projeter(&s->plan, prov, &e, &no);
        h = hauteur_interpolee(s, e, no);
    }
    f->tuile = t;
    gv_pavage_centre(&s->pavage, t, h, f->centre);
    f->station_id = gv_tuile_identifiant(t);
    gv_plan_projeter(&s->plan, f->centre, &f->centre_reseau[0], &f->centre_reseau[1]);
    ge_msm7_encoder_init(&f->encodeur);
    if (entete_de(f->station_id, f->centre, &f->entete) != GC_OK || s->n_flux == SIZE_MAX / 2) {
        flux_free(f);
        return GC_ERR_NOMEM;
    }
    if (s->n_flux == s->cap_flux) {
        size_t nc = s->cap_flux ? 2 * s->cap_flux : 8;
        gv_flux **g = realloc(s->flux, nc * sizeof *g);
        if (!g) {
            flux_free(f);
            return GC_ERR_NOMEM;
        }
        s->flux = g;
        s->cap_flux = nc;
    }
    memmove(s->flux + i + 1, s->flux + i, (s->n_flux - i) * sizeof *s->flux);
    s->flux[i] = f;
    s->n_flux++;
    *out = f;
    return GC_OK;
}

static int rejoindre(gv_service_tuiles *s, gv_tuile t, uint64_t id)
{
    gv_flux *f;
    int rc = ouvrir(s, t, &f);
    if (rc == GC_OK) rc = ids_mettre(&f->abonnes, id);
    if (rc == GC_OK) rc = ids_mettre(&f->arrivants, id);
    return rc;
}

static void quitter(gv_service_tuiles *s, gv_tuile t, uint64_t id)
{
    bool tr;
    size_t i = flux_rang(s, t, &tr);
    if (!tr) return;
    gv_flux *f = s->flux[i];
    ids_oter(&f->abonnes, id);
    ids_oter(&f->arrivants, id);
    if (f->abonnes.n == 0 && !f->epinglee) {
        flux_free(f);
        memmove(s->flux + i, s->flux + i + 1, (s->n_flux - i - 1) * sizeof *s->flux);
        s->n_flux--;
    }
}

int gv_service_tuiles_epingler(gv_service_tuiles *s, gv_tuile t)
{
    if (!s) return GC_ERR_NULL;
    gv_flux *f;
    int rc = ouvrir(s, t, &f);
    if (rc == GC_OK) f->epinglee = true;
    return rc;
}

static size_t ab_rang(const gv_service_tuiles *s, uint64_t id, bool *tr)
{
    size_t lo = 0, hi = s->n_ab;
    while (lo < hi) {
        size_t m = lo + (hi - lo) / 2;
        if (s->abonnes[m].id == id) {
            *tr = true;
            return m;
        }
        if (s->abonnes[m].id < id) lo = m + 1;
        else hi = m;
    }
    *tr = false;
    return lo;
}

int gv_service_tuiles_position(gv_service_tuiles *s, uint64_t id, const double ecef[3], bool *change, gv_tuile *ancienne,
                               gv_tuile *nouvelle)
{
    if (!s || !ecef || !change) return GC_ERR_NULL;
    *change = false;
    if (!isfinite(ecef[0]) || !isfinite(ecef[1]) || !isfinite(ecef[2])) return GC_OK;
    double e, no, pe, pn;
    gv_pavage_plan(&s->pavage, ecef, &e, &no);
    gv_plan_projeter(&s->plan, ecef, &pe, &pn);
    size_t tri = 0;
    bool has_tri = triangle_de(s, pe, pn, &tri, nullptr);
    bool tr;
    size_t i = ab_rang(s, id, &tr);
    if (!tr) {
        if (s->n_ab == s->cap_ab) {
            size_t nc = s->cap_ab ? 2 * s->cap_ab : 8;
            abonne *g = realloc(s->abonnes, nc * sizeof *g);
            if (!g) return GC_ERR_NOMEM;
            s->abonnes = g;
            s->cap_ab = nc;
        }
        memmove(s->abonnes + i + 1, s->abonnes + i, (s->n_ab - i) * sizeof *s->abonnes);
        s->abonnes[i] = (abonne){.id = id};
        s->n_ab++;
    }
    abonne *a = &s->abonnes[i];
    memcpy(a->position, ecef, sizeof a->position);
    a->has_triangle = has_tri;
    a->triangle = tri;
    bool avant_has = a->affectation.has_tuile;
    gv_tuile avant = a->affectation.tuile;
    gv_tuile anc = {0}, nouv = {0};
    *change = gv_affectation_suivre(&a->affectation, &s->pavage, e, no, s->reglages.marge_m, &anc, &nouv);
    if (*change) {
        if (ancienne) *ancienne = anc;
        if (nouvelle) *nouvelle = nouv;
    }
    bool apres_has = a->affectation.has_tuile;
    gv_tuile apres = a->affectation.tuile;
    if (avant_has != apres_has || (avant_has && gv_tuile_cmp(avant, apres) != 0)) {
        if (avant_has) quitter(s, avant, id);
        if (apres_has) return rejoindre(s, apres, id);
    }
    return GC_OK;
}

void gv_service_tuiles_retirer(gv_service_tuiles *s, uint64_t id)
{
    if (!s) return;
    bool tr;
    size_t i = ab_rang(s, id, &tr);
    if (!tr) return;
    abonne a = s->abonnes[i];
    memmove(s->abonnes + i, s->abonnes + i + 1, (s->n_ab - i - 1) * sizeof *s->abonnes);
    s->n_ab--;
    if (a.affectation.has_tuile) quitter(s, a.affectation.tuile, id);
    perso_free(a.perso);
}

bool gv_service_tuiles_abonne(const gv_service_tuiles *s, uint64_t id, gv_abonne_vue *out)
{
    if (!s) return false;
    bool tr;
    size_t i = ab_rang(s, id, &tr);
    if (!tr) return false;
    if (out) {
        const abonne *a = &s->abonnes[i];
        *out = (gv_abonne_vue){.affectation = a->affectation, .has_triangle = a->has_triangle, .triangle = a->triangle};
        memcpy(out->position, a->position, sizeof out->position);
        if (a->perso) {
            out->has_personnelle = true;
            memcpy(out->position_personnelle, a->perso->position, sizeof out->position_personnelle);
            out->derniere_personnelle = a->perso->has_derniere ? &a->perso->derniere : nullptr;
        }
    }
    return true;
}

int gv_service_tuiles_pentes_au(const gv_service_tuiles *s, const gv_reseau_tuiles *r, const double point[3],
                                gv_pentes *out)
{
    if (!s || !r || !point || !out) return GC_ERR_NULL;
    double e, no;
    gv_plan_projeter(&s->plan, point, &e, &no);
    size_t t;
    if (!triangle_de(s, e, no, &t, nullptr)) return GC_NONE;
    return gv_pentes_calc(r->core, r->epoch, s->coords, s->n, t, out);
}

/* ---- Époque -------------------------------------------------------------------------------- */
static void champs_free(champs_t *c)
{
    for (size_t i = 0; i < c->n; i++) gv_pentes_free(&c->v[i].p);
    free(c->v);
}

/* `champs.entry(t).or_insert_with(pentes)`. */
static int champ_de(const gv_service_tuiles *s, const gv_reseau_tuiles *r, champs_t *c, size_t t, const gv_pentes **out)
{
    for (size_t i = 0; i < c->n; i++)
        if (c->v[i].t == t) {
            *out = &c->v[i].p;
            return GC_OK;
        }
    if (c->n == c->cap) {
        size_t nc = c->cap ? 2 * c->cap : 8;
        champ_t *g = realloc(c->v, nc * sizeof *g);
        if (!g) return GC_ERR_NOMEM;
        c->v = g;
        c->cap = nc;
    }
    int rc = gv_pentes_calc(r->core, r->epoch, s->coords, s->n, t, &c->v[c->n].p);
    if (rc != GC_OK) return rc;
    c->v[c->n].t = t;
    *out = &c->v[c->n].p;
    c->n++;
    return GC_OK;
}

static bool refus_rover(const gv_reseau_tuiles *r, const gv_gardes *g, const abonne *a, gv_refus *refus)
{
    if (!a->has_triangle) {
        *refus = GV_REFUS_HORS;
        return true;
    }
    for (size_t i = 0; i < r->epoch->n_failures; i++)
        if (r->epoch->failures[i].triangle == a->triangle) {
            *refus = GV_REFUS_OUVERT;
            return true;
        }
    return gv_gardes_zone(g, r->core, true, a->triangle, refus);
}

/* `ecart_et_choix`. */
static int ecart_et_choix(const gv_service_tuiles *s, const gv_reseau_tuiles *r, const abonne *a, const gv_flux *f,
                          champs_t *champs, double *ecart, bool *veut)
{
    if (!s->reglages.has_ecart_max) {
        *ecart = 0.0;
        *veut = true;
        return GC_OK;
    }
    double seuil = s->reglages.ecart_max_m;
    double pe, pn;
    gv_plan_projeter(&s->plan, a->position, &pe, &pn);
    double d = hypot(pe - f->centre_reseau[0], pn - f->centre_reseau[1]);
    gv_pentes champ = {0};
    size_t tc;
    bool has_tc = triangle_de(s, f->centre_reseau[0], f->centre_reseau[1], &tc, nullptr);
    const size_t tris[2] = {tc, a->triangle};
    const bool has[2] = {has_tc, a->has_triangle};
    for (int i = 0; i < 2; i++) {
        if (!has[i]) continue;
        const gv_pentes *c;
        int rc = champ_de(s, r, champs, tris[i], &c);
        gv_pentes p2;
        if (rc == GC_OK) rc = gv_pentes_pire(&champ, c, &p2);
        if (rc != GC_OK) {
            gv_pentes_free(&champ);
            return rc;
        }
        gv_pentes_free(&champ);
        champ = p2;
    }
    double e = gv_pentes_ecart_m(&champ, d);
    gv_pentes_free(&champ);
    *ecart = e;
    if (!a->perso) {
        *veut = e <= seuil;
    } else {
        bool has_dep = false;
        ge_epoch dep = {0};
        if (e <= 0.5 * seuil) {
            has_dep = true;
            dep = a->has_calme ? a->calme_depuis : r->t;
        }
        *veut = has_dep && ge_epoch_diff(r->t, dep) >= s->reglages.retour_s;
    }
    return GC_OK;
}

/* `repli` : la base la plus proche qui a une mesure. */
static gv_envoi repli(const gv_service_tuiles *s, const gv_reseau_tuiles *r, uint64_t id, const double pos[3],
                      gv_refus refus)
{
    gv_envoi e = {.id = id, .kind = GV_ENVOI_REPLI, .refus = refus};
    double best = 0;
    for (size_t k = 0; k < s->n; k++) {
        if (!(k < r->n_bases && r->bases[k])) continue;
        double d[3];
        ge_sub(s->marqueurs[k], pos, d);
        double x = ge_norm(d);
        if (!e.has_base || gc_total_cmp(x, best) < 0) {
            e.has_base = true;
            e.base = k;
            best = x;
        }
    }
    return e;
}

/* Juge et fabrique une station à `position` (tuile ou personnelle). GC_OK et *servi (époque
 * déplacée dans *epoch), ou *refus. */
static int fabriquer(const gv_service_tuiles *s, const gv_reseau_tuiles *r, const gv_gardes *g, double e, double no,
                     const double position[3], uint16_t station_id, bool *servi, ge_epoch_obs *epoch, gv_refus *refus)
{
    gv_demande d = {.nav = r->nav,
                    .coords = s->coords,
                    .n_coords = s->n,
                    .est_m = e,
                    .nord_m = no,
                    .bases = r->bases,
                    .n_bases = r->n_bases,
                    .station_id = station_id,
                    .methode = s->reglages.methode};
    memcpy(d.position, position, sizeof d.position);
    gv_decision dec;
    int rc = gv_juger(r->core, r->epoch, &d, &dec);
    *servi = false;
    if (rc == GC_NONE) {
        *refus = GV_REFUS_HORS;
        return GC_OK;
    }
    if (rc != GC_OK) return rc;
    if (dec.sert) {
        if (gv_gardes_zone(g, r->core, dec.synthese.has_triangle, dec.synthese.triangle, refus)) {
            gv_decision_free(&dec);
            return GC_OK;
        }
        *servi = true;
        *epoch = dec.synthese.epoch;
        dec.synthese.epoch = (ge_epoch_obs){0};
    } else {
        *refus = refus_de(dec.motif);
    }
    gv_decision_free(&dec);
    return GC_OK;
}

/* Octets d'une époque : en-tête si dû, puis les MSM7. */
static int octets_epoque(ge_msm7_encoder *enc, const ge_epoch_obs *ep, uint16_t id, const gv_octets *entete, bool due,
                         gv_octets *out)
{
    ge_payloads pl = {0};
    int rc = ge_msm7_encode(enc, ep, id, &pl);
    if (rc != GC_OK) return rc;
    size_t cap = due ? entete->n : 0;
    for (size_t i = 0; i < pl.n; i++)
        if (ckd_add(&cap, cap, pl.items[i].len + 6)) {
            ge_payloads_free(&pl);
            return GC_ERR_NOMEM;
        }
    uint8_t *buf = malloc(cap ? cap : 1);
    if (!buf) {
        ge_payloads_free(&pl);
        return GC_ERR_NOMEM;
    }
    size_t n = 0;
    if (due && entete->n) memcpy(buf, entete->p, entete->n), n = entete->n;
    for (size_t i = 0; i < pl.n; i++) {
        size_t w;
        gc_frame_error fe;
        if (gc_try_encode_frame(pl.items[i].data, pl.items[i].len, buf + n, cap - n, &w, &fe) == GC_OK) n += w;
    }
    ge_payloads_free(&pl);
    out->p = buf;
    out->n = n;
    return GC_OK;
}

static bool due_de(bool has, ge_epoch d, ge_epoch t, double periode)
{
    return !has || ge_epoch_diff(t, d) >= periode - 1e-6 || ge_epoch_diff(t, d) < 0.0;
}

static int envoi(gv_service_tuiles *s, const gv_reseau_tuiles *r, const gv_gardes *g, size_t ia, champs_t *champs,
                 gv_envoi *out)
{
    abonne *a = &s->abonnes[ia];
    uint64_t id = a->id;
    gv_refus refus;
    if (refus_rover(r, g, a, &refus)) {
        *out = repli(s, r, id, a->position, refus);
        perso_free(a->perso);
        a->perso = nullptr;
        a->has_calme = false;
        return GC_OK;
    }
    gv_flux *f = a->affectation.has_tuile ? flux_de(s, a->affectation.tuile) : nullptr;
    double ecart = 0.0;
    bool veut = false;
    int rc;
    if (f && (rc = ecart_et_choix(s, r, a, f, champs, &ecart, &veut)) != GC_OK) return rc;
    if (veut && f && f->has_octets) {
        *out = (gv_envoi){.id = id, .kind = GV_ENVOI_TUILE, .tuile = f->tuile, .station_id = f->station_id};
        if (ids_a(&f->arrivants, id) || a->perso) {
            out->has_entete = true;
            if ((rc = octets_de(f->entete.p, f->entete.n, &out->entete)) != GC_OK) return rc;
        }
        if ((rc = octets_de(f->octets.p, f->octets.n, &out->octets)) != GC_OK) {
            free(out->entete.p);
            return rc;
        }
        perso_free(a->perso);
        a->perso = nullptr;
        a->has_calme = false;
        return GC_OK;
    }
    bool has_rt = f && f->has_refus;
    gv_refus refus_tuile = has_rt ? f->refus : GV_REFUS_HORS;
    if (!s->reglages.has_ecart_max) {
        *out = repli(s, r, id, a->position, refus_tuile);
        return GC_OK;
    }
    bool calme = ecart <= 0.5 * s->reglages.ecart_max_m;
    if (calme) {
        if (!a->has_calme) a->has_calme = true, a->calme_depuis = r->t;
    } else {
        a->has_calme = false;
    }
    bool replacer = true;
    if (a->perso) {
        double d[3];
        ge_sub(a->perso->position, a->position, d);
        replacer = ge_norm(d) > s->reglages.suivi_perso_m;
    }
    if (replacer) {
        personnelle *p = calloc(1, sizeof *p);
        if (!p) return GC_ERR_NOMEM;
        memcpy(p->position, a->position, sizeof p->position);
        ge_msm7_encoder_init(&p->encodeur);
        p->arrivee = true;
        if ((rc = entete_de(GV_ID_PERSONNELLE, p->position, &p->entete)) != GC_OK) {
            perso_free(p);
            return rc;
        }
        perso_free(a->perso);
        a->perso = p;
    }
    personnelle *p = a->perso;
    double pe, pn;
    gv_plan_projeter(&s->plan, p->position, &pe, &pn);
    bool servi;
    ge_epoch_obs ep = {0};
    rc = fabriquer(s, r, g, pe, pn, p->position, GV_ID_PERSONNELLE, &servi, &ep, &refus);
    if (rc != GC_OK) return rc;
    if (!servi) {
        if (p->has_derniere) ge_epoch_obs_free(&p->derniere);
        p->has_derniere = false;
        *out = repli(s, r, id, a->position, refus);
        return GC_OK;
    }
    bool due = due_de(p->has_derniere_station, p->derniere_station, r->t, s->reglages.periode_station_s);
    if (due) p->has_derniere_station = true, p->derniere_station = r->t;
    *out = (gv_envoi){.id = id, .kind = GV_ENVOI_PERSONNELLE, .ecart_m = ecart};
    rc = octets_epoque(&p->encodeur, &ep, GV_ID_PERSONNELLE, &p->entete, due, &out->octets);
    if (rc == GC_OK && p->arrivee) {
        out->has_entete = true;
        rc = octets_de(p->entete.p, p->entete.n, &out->entete);
    }
    if (rc != GC_OK) {
        ge_epoch_obs_free(&ep);
        free(out->octets.p);
        return rc;
    }
    p->arrivee = false;
    if (p->has_derniere) ge_epoch_obs_free(&p->derniere);
    p->derniere = ep;
    p->has_derniere = true;
    s->syntheses++;
    s->personnelles++;
    return GC_OK;
}

void gv_envois_free(gv_envoi *e, size_t n)
{
    if (!e) return;
    for (size_t i = 0; i < n; i++) {
        free(e[i].entete.p);
        free(e[i].octets.p);
    }
    free(e);
}

int gv_service_tuiles_epoque(gv_service_tuiles *s, const gv_reseau_tuiles *r, const gv_gardes *g, gv_envoi **out,
                             size_t *n)
{
    if (!s || !r || !r->core || !r->epoch || !r->nav || (!r->bases && r->n_bases) || !out || !n) return GC_ERR_NULL;
    *out = nullptr;
    *n = 0;
    gv_gardes sans = {0};
    if (!g) g = &sans;
    champs_t champs = {0};
    int rc = GC_OK;
    /* Tuiles utiles. */
    bool *utile = calloc(s->n_flux + 1, sizeof *utile);
    if (!utile) return GC_ERR_NOMEM;
    for (size_t i = 0; rc == GC_OK && i < s->n_ab; i++) {
        const abonne *a = &s->abonnes[i];
        if (!a->affectation.has_tuile) continue;
        bool tr;
        size_t k = flux_rang(s, a->affectation.tuile, &tr);
        if (!tr || utile[k]) continue;
        gv_refus rf;
        if (refus_rover(r, g, a, &rf)) continue;
        double ec;
        bool veut;
        rc = ecart_et_choix(s, r, a, s->flux[k], &champs, &ec, &veut);
        if (rc == GC_OK && veut) utile[k] = true;
    }
    uint64_t faites = 0;
    for (size_t k = 0; rc == GC_OK && k < s->n_flux; k++) {
        gv_flux *f = s->flux[k];
        if (!f->epinglee && !utile[k]) {
            free(f->octets.p);
            f->octets = (gv_octets){0};
            f->has_octets = false;
            if (f->has_derniere) ge_epoch_obs_free(&f->derniere);
            f->has_derniere = false;
            f->has_refus = false;
            continue;
        }
        bool servi;
        ge_epoch_obs ep = {0};
        gv_refus refus = GV_REFUS_HORS;
        rc = fabriquer(s, r, g, f->centre_reseau[0], f->centre_reseau[1], f->centre, f->station_id, &servi, &ep, &refus);
        if (rc != GC_OK) break;
        free(f->octets.p);
        f->octets = (gv_octets){0};
        f->has_octets = false;
        if (f->has_derniere) ge_epoch_obs_free(&f->derniere);
        f->has_derniere = false;
        if (servi) {
            bool due = due_de(f->has_derniere_station, f->derniere_station, r->t, s->reglages.periode_station_s);
            if (due) f->has_derniere_station = true, f->derniere_station = r->t;
            rc = octets_epoque(&f->encodeur, &ep, f->station_id, &f->entete, due, &f->octets);
            if (rc != GC_OK) {
                ge_epoch_obs_free(&ep);
                break;
            }
            f->has_octets = true;
            f->derniere = ep;
            f->has_derniere = true;
            f->has_refus = false;
            f->servies++;
            faites++;
        } else {
            f->has_refus = true;
            f->refus = refus;
            f->refusees[refus]++;
        }
    }
    free(utile);
    s->syntheses += faites;
    gv_envoi *env = nullptr;
    if (rc == GC_OK) {
        env = calloc(s->n_ab + 1, sizeof *env);
        if (!env) rc = GC_ERR_NOMEM;
    }
    size_t ne = 0;
    for (size_t i = 0; rc == GC_OK && i < s->n_ab; i++) {
        rc = envoi(s, r, g, i, &champs, &env[i]);
        if (rc == GC_OK) ne++;
    }
    if (rc == GC_OK)
        for (size_t k = 0; k < s->n_flux; k++)
            if (s->flux[k]->has_octets) s->flux[k]->arrivants.n = 0;
    champs_free(&champs);
    if (rc != GC_OK) {
        gv_envois_free(env, ne);
        return rc;
    }
    *out = env;
    *n = ne;
    return GC_OK;
}
