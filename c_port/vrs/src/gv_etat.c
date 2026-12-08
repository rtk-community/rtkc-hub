/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* État du moteur réseau (contrat 22) : port de crates/gnss-vrs/src/etat_service.rs. */
#define _POSIX_C_SOURCE 200809L
#include "gnss_vrs/gv_etat.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "../../engine/src/ge_json.h"
#include "c_port/linalg.h"
#include "gnss_codec/gc_geo.h"
#include "gnss_codec/gc_rs.h"
#include "gnss_engine/ge_models.h"
#include "gnss_engine/ge_time.h"
#include "gnss_vrs/gv_geometrie.h"
#include "gv_outils.h"

/* ---- Outils ------------------------------------------------------------------------------- */

/* `arrondi(x, d)` : (x · 10^d).round() / 10^d, 10^d par `powi`. */
static double arrondi(double x, int d)
{
    double f = cp_powi(10.0, d);
    return round(x * f) / f;
}

static double deg(double rad) { return gc_to_degrees(rad); }

static char *dup_n(const char *s, size_t n)
{
    char *p = malloc(n + 1);
    if (!p) return nullptr;
    if (n) memcpy(p, s, n);
    p[n] = 0;
    return p;
}
static char *dup_s(const char *s) { return dup_n(s, strlen(s)); }

/* Chaîne possédée (toujours allouée, NUL final en plus de len). */
static bool gs_dup(ge_string *o, const char *s, size_t n)
{
    o->s = dup_n(s, n);
    o->len = o->s ? n : 0;
    return o->s != nullptr;
}

static bool gs_eq(const ge_string *a, const ge_string *b)
{
    return a->len == b->len && (a->len == 0 || memcmp(a->s, b->s, a->len) == 0);
}

/* Nom d'une station du cœur, ou « #i ». */
static bool nom_station(const ge_net_core *core, size_t i, ge_string *o)
{
    if (i < core->n_stations) return gs_dup(o, core->stations[i].name, core->stations[i].name_len);
    char b[32];
    snprintf(b, sizeof b, "#%zu", i);
    return gs_dup(o, b, strlen(b));
}

void gv_iso_utc(int64_t unix_s, char out[GV_ISO_MAX])
{
    int64_t jours = unix_s / GE_DAY_S, s = unix_s % GE_DAY_S;
    if (s < 0) {
        s += GE_DAY_S;
        jours -= 1;
    }
    int64_t a;
    uint32_t m, j;
    ge_civil_from_days(jours, &a, &m, &j);
    ge_ds d = {0};
    ge_ds_int(&d, a, 4, true);
    char reste[32];
    snprintf(reste, sizeof reste, "-%02u-%02uT%02d:%02d:%02dZ", m, j, (int)(s / 3600), (int)(s % 3600 / 60),
             (int)(s % 60));
    ge_ds_cat(&d, reste);
    if (d.oom || !d.s || d.len >= GV_ISO_MAX) out[0] = 0;
    else memcpy(out, d.s, d.len + 1);
    ge_ds_free(&d);
}

int64_t gv_maintenant_unix(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts) != 0 || ts.tv_sec < 0) return 0;
    return (int64_t)ts.tv_sec;
}

int64_t gv_unix_de(ge_epoch t) { return gc_f64_as_i64(round(ge_epoch_to_unix_utc(t, nullptr))); }

static double instant_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

void gv_session_au_hasard(char out[GV_SESSION_MAX])
{
    uint8_t o[4];
    bool lu = false;
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        size_t k = 0;
        while (k < 4) {
            ssize_t r = read(fd, o + k, 4 - k);
            if (r > 0) k += (size_t)r;
            else if (r < 0 && errno == EINTR) continue;
            else break;
        }
        lu = k == 4;
        close(fd);
    }
    uint32_t n;
    if (lu) {
        n = (uint32_t)o[0] | (uint32_t)o[1] << 8 | (uint32_t)o[2] << 16 | (uint32_t)o[3] << 24;
    } else {
        /* Repli : l'horloge brassée (le Rust brasse la sienne avec RandomState). */
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        uint64_t x = (uint64_t)ts.tv_sec * 1000000007u ^ (uint64_t)ts.tv_nsec ^ (uint64_t)getpid() << 32;
        x ^= x >> 33;
        x *= UINT64_C(0xff51afd7ed558ccd);
        x ^= x >> 33;
        n = (uint32_t)x;
    }
    snprintf(out, GV_SESSION_MAX, "r-%08x", n);
}

void gv_session_nouvelle(const char *const *prises, size_t n, char out[GV_SESSION_MAX])
{
    for (;;) {
        gv_session_au_hasard(out);
        bool pris = false;
        for (size_t i = 0; i < n && !pris; i++) pris = strcmp(prises[i], out) == 0;
        if (!pris) return;
    }
}

bool gv_regle_de_texte(const char *s, size_t n, gv_regle *out)
{
    static const struct {
        const char *t;
        gv_regle r;
    } T[] = {{"VRS", GV_REGLE_OK},    {"SERT", GV_REGLE_OK},   {"OK", GV_REGLE_OK},       {"BASE", GV_REGLE_BASE},
             {"TEMOIN", GV_REGLE_TEMOIN}, {"PEU", GV_REGLE_PEU}, {"HORS", GV_REGLE_HORS}, {"PENTE", GV_REGLE_PENTE},
             {"OUVERT", GV_REGLE_OUVERT}};
    for (size_t i = 0; i < sizeof T / sizeof T[0]; i++)
        if (strlen(T[i].t) == n && memcmp(T[i].t, s, n) == 0) {
            if (out) *out = T[i].r;
            return true;
        }
    return false;
}

gv_regle gv_regle_de_refus(gv_refus r)
{
    switch (r) {
    case GV_REFUS_HORS: return GV_REGLE_HORS;
    case GV_REFUS_OUVERT: return GV_REGLE_OUVERT;
    case GV_REFUS_PEU: return GV_REGLE_PEU;
    case GV_REFUS_BASE: return GV_REGLE_BASE;
    case GV_REFUS_TEMOIN: return GV_REGLE_TEMOIN;
    case GV_REFUS_PENTE: return GV_REGLE_PENTE;
    }
    return GV_REGLE_HORS;
}

void gv_geometrie_grille_degres(gv_geometrie_tuiles *out)
{
    *out = (gv_geometrie_tuiles){.forme = GV_FORME_CARRE, .has_taille_deg = true, .taille_deg = GV_TUILE_DEG};
}

void gv_sommets_grille_degres(double lat, double lon, double out[4][2])
{
    double d = GV_TUILE_DEG / 2.0;
    const double dd[4][2] = {{d, -d}, {d, d}, {-d, d}, {-d, -d}};
    for (int k = 0; k < 4; k++) {
        out[k][0] = arrondi(lat + dd[k][0], 5);
        out[k][1] = arrondi(lon + dd[k][1], 5);
    }
}

/* ---- Libérations -------------------------------------------------------------------------- */

static void base_free(gv_base_etat *b)
{
    ge_string_free(&b->nom);
    ge_string_free(&b->raison);
}
static void liaison_free(gv_liaison_etat *l)
{
    ge_string_free(&l->a);
    ge_string_free(&l->b);
}
static void triangle_free(gv_triangle_etat *t)
{
    for (size_t i = 0; i < t->n_bases; i++) ge_string_free(&t->bases[i]);
}
void gv_temoin_etat_free(gv_temoin_etat *t)
{
    if (t) ge_string_free(&t->nom);
}
void gv_tuiles_etat_free(gv_tuile_etat *t, size_t n)
{
    if (!t) return;
    for (size_t i = 0; i < n; i++)
        for (size_t k = 0; k < t[i].n_bases; k++) ge_string_free(&t[i].bases[k]);
    free(t);
}

void gv_maillage_free(gv_maillage *m)
{
    if (!m) return;
    for (size_t i = 0; i < m->n_bases; i++) base_free(&m->bases[i]);
    for (size_t i = 0; i < m->n_liaisons; i++) liaison_free(&m->liaisons[i]);
    for (size_t i = 0; i < m->n_triangles; i++) triangle_free(&m->triangles[i]);
    free(m->bases);
    free(m->liaisons);
    free(m->triangles);
    *m = (gv_maillage){0};
}

void gv_etat_free(gv_etat_reseau *e)
{
    if (!e) return;
    gv_maillage m = {e->bases, e->n_bases, e->liaisons, e->n_liaisons, e->triangles, e->n_triangles};
    gv_maillage_free(&m);
    for (size_t i = 0; i < e->n_temoins; i++) gv_temoin_etat_free(&e->temoins[i]);
    free(e->temoins);
    gv_tuiles_etat_free(e->tuiles, e->n_tuiles);
    free(e->rovers);
    *e = (gv_etat_reseau){0};
}

int gv_etat_ajouter_temoin(gv_etat_reseau *e, gv_temoin_etat *t)
{
    if (e->n_temoins == e->cap_temoins) {
        size_t c = e->cap_temoins ? 2 * e->cap_temoins : 4;
        gv_temoin_etat *v = realloc(e->temoins, c * sizeof *v);
        if (!v) return GC_ERR_NOMEM;
        e->temoins = v;
        e->cap_temoins = c;
    }
    e->temoins[e->n_temoins++] = *t;
    t->nom = (ge_string){0};
    return GC_OK;
}

/* ---- JSON (ordre des champs des structures Rust) ------------------------------------------ */

static void j_s(ge_ds *d, const char *s) { ge_json_str(d, s, strlen(s)); }
static void j_g(ge_ds *d, const ge_string *s) { ge_json_str(d, s->s ? s->s : "", s->len); }
static void j_os(ge_ds *d, const char *s)
{
    if (s) j_s(d, s);
    else ge_ds_cat(d, "null");
}
static void j_of(ge_ds *d, bool has, double v)
{
    if (has) ge_json_f64(d, v);
    else ge_ds_cat(d, "null");
}
static void j_b(ge_ds *d, bool b) { ge_ds_cat(d, b ? "true" : "false"); }
static void j_u(ge_ds *d, uint64_t v) { ge_ds_uint(d, v, 0, false); }

static const char *MODE[] = {"vrs", "tuiles", "vrs+tuiles"};
static const char *FORME[] = {"hexagone", "carre"};
static const char *ETAT[] = {"en_service", "mise_de_cote", "suivi_perdu", "hors_reseau", "muette"};
static const char *RAISON[] = {"deplacement_vu",       "position_proposee",    "position_appliquee", "revenue",
                               "mise_de_cote",         "suivi_perdu",          "station_surveillance",
                               "liaison_surveillance", "hors_maillage",        "muette"};
static const char *POINT[] = {"arp", "centre_phase_l1"};
static const char *REGLE[] = {"OK", "BASE", "TEMOIN", "PEU", "HORS", "PENTE", "OUVERT"};
static const char *MODE_ROVER[] = {"vrs", "vbs"};
static const char *SERVI[] = {"tuile", "personnelle", "base_proche"};

static void j_noms(ge_ds *d, const ge_string *v, size_t n)
{
    ge_ds_ch(d, '[');
    for (size_t i = 0; i < n; i++) {
        if (i) ge_ds_ch(d, ',');
        j_g(d, &v[i]);
    }
    ge_ds_ch(d, ']');
}

static void j_rover(ge_ds *d, const gv_rover_etat *r)
{
    ge_ds_ch(d, '{');
    ge_json_key(d, "session", true);
    j_s(d, r->session);
    ge_json_key(d, "mode", false);
    j_s(d, MODE_ROVER[r->mode]);
    ge_json_key(d, "tuile", false);
    if (r->has_tuile) j_u(d, r->tuile);
    else ge_ds_cat(d, "null");
    ge_json_key(d, "regle", false);
    j_s(d, REGLE[r->regle]);
    ge_json_key(d, "servi_par", false);
    j_s(d, SERVI[r->servi_par]);
    ge_json_key(d, "depuis", false);
    j_s(d, r->depuis);
    ge_json_key(d, "fixe_annonce", false);
    if (r->has_fixe_annonce) j_b(d, r->fixe_annonce);
    else ge_ds_cat(d, "null");
    ge_ds_ch(d, '}');
}

static void j_etat(ge_ds *d, const gv_etat_reseau *e)
{
    ge_ds_ch(d, '{');
    ge_json_key(d, "schema", true);
    j_s(d, GV_ETAT_SCHEMA);
    ge_json_key(d, "moteur", false);
    ge_ds_ch(d, '{');
    ge_json_key(d, "nom", true);
    j_s(d, e->moteur_nom);
    ge_json_key(d, "version", false);
    j_s(d, e->moteur_version);
    ge_json_key(d, "demarre_le", false);
    j_s(d, e->demarre_le);
    ge_ds_ch(d, '}');
    ge_json_key(d, "ecrit_le", false);
    j_s(d, e->ecrit_le);
    ge_json_key(d, "epoque", false);
    j_os(d, e->has_epoque ? e->epoque : nullptr);
    ge_json_key(d, "cadence_s", false);
    if (e->has_cadence_s) j_u(d, e->cadence_s);
    else ge_ds_cat(d, "null");

    const gv_reglages_etat *r = &e->reglages;
    ge_json_key(d, "reglages", false);
    ge_ds_ch(d, '{');
    ge_json_key(d, "mode", true);
    j_s(d, MODE[r->mode]);
    ge_json_key(d, "tuile_km", false);
    j_of(d, r->has_tuile_km, r->tuile_km);
    ge_json_key(d, "pente_max_cm", false);
    j_of(d, r->has_pente_max_cm, r->pente_max_cm);
    ge_json_key(d, "refus_avant_renvoi_s", false);
    j_of(d, r->has_refus_avant_renvoi_s, r->refus_avant_renvoi_s);
    ge_json_key(d, "tuiles", false);
    if (r->has_tuiles) {
        ge_ds_ch(d, '{');
        ge_json_key(d, "forme", true);
        j_s(d, FORME[r->tuiles.forme]);
        ge_json_key(d, "taille_km", false);
        j_of(d, r->tuiles.has_taille_km, r->tuiles.taille_km);
        ge_json_key(d, "taille_deg", false);
        j_of(d, r->tuiles.has_taille_deg, r->tuiles.taille_deg);
        ge_json_key(d, "orientation_deg", false);
        ge_json_f64(d, r->tuiles.orientation_deg);
        ge_ds_ch(d, '}');
    } else
        ge_ds_cat(d, "null");
    ge_ds_ch(d, '}');

    ge_json_key(d, "bases", false);
    ge_ds_ch(d, '[');
    for (size_t i = 0; i < e->n_bases; i++) {
        const gv_base_etat *b = &e->bases[i];
        if (i) ge_ds_ch(d, ',');
        ge_ds_ch(d, '{');
        ge_json_key(d, "nom", true);
        j_g(d, &b->nom);
        ge_json_key(d, "lat", false);
        ge_json_f64(d, b->lat);
        ge_json_key(d, "lon", false);
        ge_json_f64(d, b->lon);
        ge_json_key(d, "dans_le_reseau", false);
        j_b(d, b->dans_le_reseau);
        ge_json_key(d, "etat", false);
        j_s(d, ETAT[b->etat]);
        ge_json_key(d, "raison", false);
        if (b->has_raison) j_g(d, &b->raison);
        else ge_ds_cat(d, "null");
        ge_json_key(d, "raison_code", false);
        j_os(d, b->has_raison_code ? RAISON[b->raison_code] : nullptr);
        ge_json_key(d, "depuis", false);
        j_s(d, b->depuis);
        ge_json_key(d, "liaisons", false);
        j_u(d, b->liaisons);
        ge_json_key(d, "liaisons_fixees", false);
        j_u(d, b->liaisons_fixees);
        ge_json_key(d, "position_proposee", false);
        if (b->has_position_proposee) {
            const gv_position_proposee *p = &b->position_proposee;
            ge_ds_ch(d, '{');
            ge_json_key(d, "lat", true);
            ge_json_f64(d, p->lat);
            ge_json_key(d, "lon", false);
            ge_json_f64(d, p->lon);
            ge_json_key(d, "h", false);
            ge_json_f64(d, p->h);
            ge_json_key(d, "ecart_cm", false);
            ge_json_f64(d, p->ecart_cm);
            ge_json_key(d, "repere", false);
            j_os(d, p->has_repere ? "declare" : nullptr);
            ge_json_key(d, "point", false);
            j_os(d, p->has_point ? POINT[p->point] : nullptr);
            ge_json_key(d, "ecart_plan_cm", false);
            j_of(d, p->has_ecart_plan_cm, p->ecart_plan_cm);
            ge_json_key(d, "ecart_h_cm", false);
            j_of(d, p->has_ecart_h_cm, p->ecart_h_cm);
            ge_ds_ch(d, '}');
        } else
            ge_ds_cat(d, "null");
        ge_ds_ch(d, '}');
    }
    ge_ds_ch(d, ']');

    ge_json_key(d, "liaisons", false);
    ge_ds_ch(d, '[');
    for (size_t i = 0; i < e->n_liaisons; i++) {
        const gv_liaison_etat *l = &e->liaisons[i];
        if (i) ge_ds_ch(d, ',');
        ge_ds_ch(d, '{');
        ge_json_key(d, "a", true);
        j_g(d, &l->a);
        ge_json_key(d, "b", false);
        j_g(d, &l->b);
        ge_json_key(d, "km", false);
        ge_json_f64(d, l->km);
        ge_json_key(d, "fixee", false);
        j_b(d, l->fixee);
        ge_json_key(d, "satellites_fixes", false);
        j_u(d, l->satellites_fixes);
        ge_json_key(d, "depuis", false);
        j_s(d, l->depuis);
        ge_ds_ch(d, '}');
    }
    ge_ds_ch(d, ']');

    ge_json_key(d, "triangles", false);
    ge_ds_ch(d, '[');
    for (size_t i = 0; i < e->n_triangles; i++) {
        const gv_triangle_etat *t = &e->triangles[i];
        if (i) ge_ds_ch(d, ',');
        ge_ds_ch(d, '{');
        ge_json_key(d, "bases", true);
        j_noms(d, t->bases, t->n_bases);
        ge_json_key(d, "ferme", false);
        j_b(d, t->ferme);
        ge_json_key(d, "ecart_max_cycles", false);
        j_of(d, t->has_ecart, t->ecart_max_cycles);
        ge_ds_ch(d, '}');
    }
    ge_ds_ch(d, ']');

    ge_json_key(d, "temoins", false);
    ge_ds_ch(d, '[');
    for (size_t i = 0; i < e->n_temoins; i++) {
        const gv_temoin_etat *t = &e->temoins[i];
        if (i) ge_ds_ch(d, ',');
        ge_ds_ch(d, '{');
        ge_json_key(d, "nom", true);
        j_g(d, &t->nom);
        ge_json_key(d, "lat", false);
        j_of(d, t->has_lat, t->lat);
        ge_json_key(d, "lon", false);
        j_of(d, t->has_lon, t->lon);
        ge_json_key(d, "zone_retiree", false);
        j_b(d, t->zone_retiree);
        ge_json_key(d, "ecart_cm", false);
        j_of(d, t->has_ecart_cm, t->ecart_cm);
        ge_json_key(d, "depuis", false);
        j_s(d, t->depuis);
        ge_ds_ch(d, '}');
    }
    ge_ds_ch(d, ']');

    ge_json_key(d, "tuiles", false);
    ge_ds_ch(d, '[');
    for (size_t i = 0; i < e->n_tuiles; i++) {
        const gv_tuile_etat *t = &e->tuiles[i];
        if (i) ge_ds_ch(d, ',');
        ge_ds_ch(d, '{');
        ge_json_key(d, "id", true);
        j_u(d, t->id);
        ge_json_key(d, "lat", false);
        ge_json_f64(d, t->lat);
        ge_json_key(d, "lon", false);
        ge_json_f64(d, t->lon);
        ge_json_key(d, "servie", false);
        j_b(d, t->servie);
        ge_json_key(d, "regle", false);
        j_s(d, REGLE[t->regle]);
        ge_json_key(d, "bases", false);
        j_noms(d, t->bases, t->n_bases);
        ge_json_key(d, "pente_cm", false);
        j_of(d, t->has_pente_cm, t->pente_cm);
        ge_json_key(d, "abonnes", false);
        j_u(d, t->abonnes);
        ge_json_key(d, "sommets", false);
        ge_ds_ch(d, '[');
        for (size_t k = 0; k < t->n_sommets; k++) {
            if (k) ge_ds_ch(d, ',');
            ge_ds_ch(d, '[');
            ge_json_f64(d, t->sommets[k][0]);
            ge_ds_ch(d, ',');
            ge_json_f64(d, t->sommets[k][1]);
            ge_ds_ch(d, ']');
        }
        ge_ds_ch(d, ']');
        ge_ds_ch(d, '}');
    }
    ge_ds_ch(d, ']');

    ge_json_key(d, "rovers", false);
    ge_ds_ch(d, '[');
    for (size_t i = 0; i < e->n_rovers; i++) {
        if (i) ge_ds_ch(d, ',');
        j_rover(d, &e->rovers[i]);
    }
    ge_ds_ch(d, ']');
    ge_json_key(d, "rovers_tronques", false);
    j_u(d, e->rovers_tronques);

    const gv_charge *c = &e->charge;
    ge_json_key(d, "charge", false);
    ge_ds_ch(d, '{');
    ge_json_key(d, "rovers", true);
    j_u(d, c->rovers);
    ge_json_key(d, "flux_tuiles", false);
    j_u(d, c->flux_tuiles);
    ge_json_key(d, "flux_personnels", false);
    j_u(d, c->flux_personnels);
    ge_json_key(d, "cpu_ms_par_s", false);
    j_of(d, c->has_cpu_ms_par_s, c->cpu_ms_par_s);
    ge_json_key(d, "memoire_mio", false);
    j_of(d, c->has_memoire_mio, c->memoire_mio);
    ge_ds_ch(d, '}');
    ge_ds_ch(d, '}');
}

int gv_etat_json(const gv_etat_reseau *e, ge_string *out)
{
    if (!e || !out) return GC_ERR_NULL;
    ge_ds d = {0};
    j_etat(&d, e);
    return gv_ds_give(&d, out);
}

int gv_rover_etat_json(const gv_rover_etat *r, ge_string *out)
{
    if (!r || !out) return GC_ERR_NULL;
    ge_ds d = {0};
    j_rover(&d, r);
    return gv_ds_give(&d, out);
}

/* ---- Suivi -------------------------------------------------------------------------------- */

typedef struct {
    bool perdu;
    char *raison;
    gv_raison_base code;
    int64_t depuis;
    bool has_proposee;
    gv_position_proposee proposee;
} cote_t;

typedef struct {
    ge_string nom;
    bool has_cote;
    cote_t cote;
    bool has_vu;
    gv_etat_base vu_etat;
    int64_t vu_depuis;
} suivi_base_t;

typedef struct {
    ge_string a, b; /* b vide pour un témoin */
    bool v;
    int64_t depuis;
} suivi_val_t;

struct gv_suivi {
    int64_t demarre_le;
    suivi_base_t *bases;
    size_t n_bases, cap_bases;
    suivi_val_t *liaisons;
    size_t n_liaisons, cap_liaisons;
    suivi_val_t *temoins;
    size_t n_temoins, cap_temoins;
    bool has_cpu;
    double cpu_instant, cpu_s;
};

static bool temps_cpu_s(double *out);

int gv_suivi_nouveau(gv_suivi **out)
{
    if (!out) return GC_ERR_NULL;
    gv_suivi *s = calloc(1, sizeof *s);
    if (!s) return GC_ERR_NOMEM;
    s->demarre_le = gv_maintenant_unix();
    double c;
    if (temps_cpu_s(&c)) {
        s->has_cpu = true;
        s->cpu_instant = instant_s();
        s->cpu_s = c;
    }
    *out = s;
    return GC_OK;
}

static void cote_vider(cote_t *c)
{
    free(c->raison);
    c->raison = nullptr;
}

void gv_suivi_free(gv_suivi *s)
{
    if (!s) return;
    for (size_t i = 0; i < s->n_bases; i++) {
        ge_string_free(&s->bases[i].nom);
        cote_vider(&s->bases[i].cote);
    }
    for (size_t i = 0; i < s->n_liaisons; i++) ge_string_free(&s->liaisons[i].a), ge_string_free(&s->liaisons[i].b);
    for (size_t i = 0; i < s->n_temoins; i++) ge_string_free(&s->temoins[i].a), ge_string_free(&s->temoins[i].b);
    free(s->bases);
    free(s->liaisons);
    free(s->temoins);
    free(s);
}

int64_t gv_suivi_demarre_le(const gv_suivi *s) { return s ? s->demarre_le : 0; }
void gv_suivi_set_demarre_le(gv_suivi *s, int64_t t)
{
    if (s) s->demarre_le = t;
}

/* `bases.entry(nom).or_default()`. */
static suivi_base_t *suivi_base(gv_suivi *s, const char *nom, size_t n)
{
    for (size_t i = 0; i < s->n_bases; i++)
        if (s->bases[i].nom.len == n && (n == 0 || memcmp(s->bases[i].nom.s, nom, n) == 0)) return &s->bases[i];
    if (s->n_bases == s->cap_bases) {
        size_t c = s->cap_bases ? 2 * s->cap_bases : 8;
        suivi_base_t *v = realloc(s->bases, c * sizeof *v);
        if (!v) return nullptr;
        s->bases = v;
        s->cap_bases = c;
    }
    ge_string k;
    if (!gs_dup(&k, nom, n)) return nullptr;
    suivi_base_t *b = &s->bases[s->n_bases++];
    *b = (suivi_base_t){.nom = k};
    return b;
}

/* `changement(m, k, v, t)` : rend `depuis` ; -1 en cas de manque de mémoire (*oom). */
static int64_t changement(suivi_val_t **m, size_t *n, size_t *cap, const ge_string *a, const ge_string *b, bool v,
                          int64_t t, bool *oom)
{
    static const ge_string vide = {0};
    if (!b) b = &vide;
    for (size_t i = 0; i < *n; i++) {
        suivi_val_t *x = &(*m)[i];
        if (gs_eq(&x->a, a) && gs_eq(&x->b, b)) {
            if (x->v == v) return x->depuis;
            x->v = v;
            x->depuis = t;
            return t;
        }
    }
    if (*n == *cap) {
        size_t c = *cap ? 2 * *cap : 8;
        suivi_val_t *nv = realloc(*m, c * sizeof *nv);
        if (!nv) {
            *oom = true;
            return t;
        }
        *m = nv;
        *cap = c;
    }
    ge_string ka = {0}, kb = {0};
    if (!gs_dup(&ka, a->s ? a->s : "", a->len) || !gs_dup(&kb, b->s ? b->s : "", b->len)) {
        ge_string_free(&ka);
        ge_string_free(&kb);
        *oom = true;
        return t;
    }
    (*m)[(*n)++] = (suivi_val_t){ka, kb, v, t};
    return t;
}

static int cote_raison(cote_t *c, const char *texte)
{
    char *r = dup_s(texte);
    if (!r) return GC_ERR_NOMEM;
    free(c->raison);
    c->raison = r;
    return GC_OK;
}

int gv_suivi_noter_base(gv_suivi *s, const ge_evenement_base *e, const ge_name *noms, size_t n_noms, bool aut)
{
    if (!s || !e) return GC_ERR_NULL;
    if (e->base >= n_noms) return GC_OK;
    suivi_base_t *sb = suivi_base(s, noms[e->base].s, noms[e->base].n);
    if (!sb) return GC_ERR_NOMEM;
    int64_t t = gv_unix_de(e->t);
    /* `get_or_insert` : une côte neuve si aucune. */
    if (e->kind != GE_EV_ECARTEE && e->kind != GE_EV_REINTEGREE && !sb->has_cote) {
        sb->has_cote = true;
        sb->cote = (cote_t){.perdu = e->kind == GE_EV_SUIVI_PERDU,
                            .code = e->kind == GE_EV_SUIVI_PERDU ? GV_RAISON_SUIVI_PERDU : GV_RAISON_MISE_DE_COTE,
                            .depuis = t};
        sb->cote.raison = dup_s("");
        if (!sb->cote.raison) {
            sb->has_cote = false;
            return GC_ERR_NOMEM;
        }
    }
    cote_t *c = &sb->cote;
    switch (e->kind) {
    case GE_EV_ECARTEE: {
        ge_ds d = {0};
        ge_ds_cat(&d, "déplacement de ");
        gv_ds_f(&d, ge_norm(e->saut_m) * 100.0, 0);
        ge_ds_cat(&d, " cm vu par ses voisines");
        if (d.oom || !d.s) {
            ge_ds_free(&d);
            return GC_ERR_NOMEM;
        }
        if (sb->has_cote) cote_vider(c);
        sb->has_cote = true;
        *c = (cote_t){.perdu = false, .raison = d.s, .code = GV_RAISON_DEPLACEMENT_VU, .depuis = t};
        return GC_OK;
    }
    case GE_EV_SUIVI_PERDU:
        c->perdu = true;
        c->depuis = t;
        c->code = GV_RAISON_SUIVI_PERDU;
        return cote_raison(c, "plus suivie (liaisons défixées ou muettes) : décision de l'administrateur");
    case GE_EV_NOUVELLE_POSITION:
        if (aut) {
            c->code = GV_RAISON_POSITION_APPLIQUEE;
            c->has_proposee = false;
            return cote_raison(c, "nouvelle position appliquée, réintégration après le calme");
        } else {
            ge_geodetic g = ge_geodetic_from_ecef(e->repere);
            c->code = GV_RAISON_POSITION_PROPOSEE;
            c->has_proposee = true;
            c->proposee = (gv_position_proposee){
                .lat = arrondi(deg(g.lat), 8),
                .lon = arrondi(deg(g.lon), 8),
                .h = arrondi(g.h, 3),
                .ecart_cm = arrondi(ge_norm(e->saut_m) * 100.0, 1),
                .has_repere = true,
                .has_point = true,
                .point = GV_POINT_ARP,
                .has_ecart_plan_cm = true,
                .ecart_plan_cm = arrondi(hypot(e->saut_m[0], e->saut_m[1]) * 100.0, 1),
                .has_ecart_h_cm = true,
                .ecart_h_cm = arrondi(e->saut_m[2] * 100.0, 1),
            };
            return cote_raison(c, "nouvelle position stable, proposée à l'administrateur");
        }
    case GE_EV_REVENUE:
        c->code = GV_RAISON_REVENUE;
        c->has_proposee = false;
        return cote_raison(c, "revenue à sa position déclarée, réintégration après le calme");
    case GE_EV_REINTEGREE:
        if (sb->has_cote) cote_vider(c);
        sb->has_cote = false;
        return GC_OK;
    }
    return GC_OK;
}

static bool nom_dans(const ge_name *v, size_t n, const char *s, size_t len)
{
    for (size_t i = 0; i < n; i++)
        if (v[i].n == len && memcmp(v[i].s, s, len) == 0) return true;
    return false;
}

int gv_suivi_maillage(gv_suivi *s, const gv_entree_reseau *e, gv_maillage *out)
{
    if (!s || !e || !e->core || !out) return GC_ERR_NULL;
    *out = (gv_maillage){0};
    const ge_net_core *core = e->core;
    size_t nl = core->n_links, nt = core->n_triangles, ns = core->n_stations;
    bool *fixee = calloc(nl + 1, sizeof *fixee);
    bool *dans = calloc(ns + 1, sizeof *dans);
    gv_maillage m = {0};
    m.liaisons = calloc(nl + 1, sizeof *m.liaisons);
    m.triangles = calloc(nt + 1, sizeof *m.triangles);
    m.bases = calloc(ns + 1, sizeof *m.bases);
    bool oom = !fixee || !dans || !m.liaisons || !m.triangles || !m.bases;

    for (size_t i = 0; i < nl && !oom; i++) {
        const ge_net_link *l = &core->links[i];
        /* `BTreeMap` des liens de l'époque : la dernière entrée d'un même lien l'emporte. */
        size_t n = 0;
        if (e->epoch)
            for (size_t k = 0; k < e->epoch->n_links; k++)
                if (e->epoch->links[k].link == i) n = e->epoch->links[k].n_nl;
        bool f = n >= GV_SATELLITES_LIAISON_FIXEE;
        fixee[i] = f;
        gv_liaison_etat *le = &m.liaisons[m.n_liaisons++];
        if (!nom_station(core, l->a, &le->a) || !nom_station(core, l->b, &le->b)) {
            oom = true;
            break;
        }
        int64_t depuis = changement(&s->liaisons, &s->n_liaisons, &s->cap_liaisons, &le->a, &le->b, f, e->t, &oom);
        le->km = arrondi(l->len_m / 1000.0, 1);
        le->fixee = f;
        le->satellites_fixes = n;
        gv_iso_utc(depuis, le->depuis);
    }

    for (size_t k = 0; k < nt && !oom; k++) {
        const ge_triangle *tri = &core->triangles[k];
        for (int z = 0; z < 3; z++)
            if (tri->stations[z] < ns) dans[tri->stations[z]] = true;
        bool has_pire = false;
        uint64_t pire = 0;
        if (e->epoch)
            for (size_t q = 0; q < e->epoch->n_failures; q++) {
                const ge_closure_failure *f = &e->epoch->failures[q];
                if (f->triangle != k) continue;
                uint64_t a = f->misclosure < 0 ? (uint64_t)0 - (uint64_t)f->misclosure : (uint64_t)f->misclosure;
                if (!has_pire || a >= pire) pire = a;
                has_pire = true;
            }
        bool tous = true;
        for (int z = 0; z < 3; z++) tous = tous && tri->link[z] < nl && fixee[tri->link[z]];
        gv_triangle_etat *te = &m.triangles[m.n_triangles++];
        if (has_pire) {
            te->ferme = false;
            te->has_ecart = true;
            te->ecart_max_cycles = (double)pire;
        } else if (tous && e->epoch) {
            te->ferme = true;
            te->has_ecart = true;
            te->ecart_max_cycles = 0.0;
        }
        for (int z = 0; z < 3; z++) {
            if (!nom_station(core, tri->stations[z], &te->bases[z])) {
                oom = true;
                break;
            }
            te->n_bases = (size_t)z + 1;
        }
    }

    for (size_t i = 0; i < ns && !oom; i++) {
        const ge_net_station *st = &core->stations[i];
        ge_geodetic g = ge_geodetic_from_ecef(st->marker);
        size_t n_liens = 0, fixes = 0;
        bool tous_surv = true;
        for (size_t k = 0; k < nl; k++)
            if (core->links[k].a == i || core->links[k].b == i) {
                n_liens++;
                if (fixee[k]) fixes++;
                if (!core->links[k].surveillance_only) tous_surv = false;
            }
        bool ecartee = e->surveillance && ge_surveillance_bases_ecartee(e->surveillance, i);
        suivi_base_t *sb = suivi_base(s, st->name, st->name_len);
        if (!sb) {
            oom = true;
            break;
        }
        if (!ecartee && sb->has_cote) {
            cote_vider(&sb->cote);
            sb->has_cote = false;
        }
        gv_base_etat *b = &m.bases[m.n_bases++];
        gv_etat_base etat;
        const char *raison = nullptr;
        bool has_code = false, has_quand = false;
        gv_raison_base code = GV_RAISON_MUETTE;
        int64_t quand = 0;
        if (ecartee) {
            if (sb->has_cote) {
                etat = sb->cote.perdu ? GV_ETAT_SUIVI_PERDU : GV_ETAT_MISE_DE_COTE;
                raison = sb->cote.raison;
                code = sb->cote.code;
                has_code = true;
                has_quand = true;
                quand = sb->cote.depuis;
                if (!sb->cote.perdu && sb->cote.has_proposee) {
                    b->has_position_proposee = true;
                    b->position_proposee = sb->cote.proposee;
                }
            } else {
                etat = GV_ETAT_MISE_DE_COTE;
                raison = "mise de côté par la surveillance des bases";
                code = GV_RAISON_MISE_DE_COTE;
                has_code = true;
            }
        } else if (!dans[i]) {
            etat = GV_ETAT_HORS_RESEAU;
            has_code = true;
            if (nom_dans(core->cfg.surveillance_only, core->cfg.n_surveillance_only, st->name, st->name_len)) {
                raison = "station de surveillance seulement";
                code = GV_RAISON_STATION_SURVEILLANCE;
            } else if (n_liens > 0 && tous_surv) {
                raison = "liaison de surveillance seulement";
                code = GV_RAISON_LIAISON_SURVEILLANCE;
            } else {
                raison = "dans aucun triangle du maillage";
                code = GV_RAISON_HORS_MAILLAGE;
            }
        } else if (i < e->n_muettes && e->muettes && e->muettes[i]) {
            etat = GV_ETAT_MUETTE;
            raison = "aucune mesure reçue récemment";
            code = GV_RAISON_MUETTE;
            has_code = true;
        } else {
            etat = GV_ETAT_EN_SERVICE;
        }
        int64_t depuis = sb->has_vu && sb->vu_etat == etat ? sb->vu_depuis : (has_quand ? quand : e->t);
        sb->has_vu = true;
        sb->vu_etat = etat;
        sb->vu_depuis = depuis;
        b->has_raison = raison != nullptr;
        if (!gs_dup(&b->nom, st->name, st->name_len) || (raison && !gs_dup(&b->raison, raison, strlen(raison)))) {
            oom = true;
            break;
        }
        b->lat = arrondi(deg(g.lat), 6);
        b->lon = arrondi(deg(g.lon), 6);
        b->dans_le_reseau = dans[i];
        b->etat = etat;
        b->has_raison_code = has_code;
        b->raison_code = code;
        gv_iso_utc(depuis, b->depuis);
        b->liaisons = n_liens;
        b->liaisons_fixees = fixes;
    }
    free(fixee);
    free(dans);
    if (oom) {
        gv_maillage_free(&m);
        return GC_ERR_NOMEM;
    }
    *out = m;
    return GC_OK;
}

int gv_suivi_observer(gv_suivi *s, const gv_entree_reseau *e)
{
    gv_maillage m;
    int rc = gv_suivi_maillage(s, e, &m);
    if (rc == GC_OK) gv_maillage_free(&m);
    return rc;
}

int gv_suivi_temoin(gv_suivi *s, const char *nom, size_t n, const double *position, bool zone_retiree, bool has_ecart,
                    double ecart_m, int64_t t, gv_temoin_etat *out)
{
    if (!s || !nom || !out) return GC_ERR_NULL;
    *out = (gv_temoin_etat){0};
    ge_string k;
    if (!gs_dup(&k, nom, n)) return GC_ERR_NOMEM;
    bool oom = false;
    int64_t depuis = changement(&s->temoins, &s->n_temoins, &s->cap_temoins, &k, nullptr, zone_retiree, t, &oom);
    if (oom) {
        ge_string_free(&k);
        return GC_ERR_NOMEM;
    }
    out->nom = k;
    if (position) {
        ge_geodetic g = ge_geodetic_from_ecef(position);
        out->has_lat = out->has_lon = true;
        out->lat = arrondi(deg(g.lat), 6);
        out->lon = arrondi(deg(g.lon), 6);
    }
    out->zone_retiree = zone_retiree;
    out->has_ecart_cm = has_ecart;
    if (has_ecart) out->ecart_cm = arrondi(ecart_m * 100.0, 1);
    gv_iso_utc(depuis, out->depuis);
    return GC_OK;
}

/* Lit un fichier de /proc en entier (au plus 64 Kio). */
static bool lire_proc(const char *chemin, char *buf, size_t cap)
{
    int fd = open(chemin, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    size_t n = 0;
    for (;;) {
        if (n + 1 >= cap) break;
        ssize_t r = read(fd, buf + n, cap - 1 - n);
        if (r > 0) n += (size_t)r;
        else if (r < 0 && errno == EINTR) continue;
        else break;
    }
    close(fd);
    buf[n] = 0;
    return true;
}

/* `temps_cpu_s` : (utime + stime) / 100, champs 14 et 15 de /proc/self/stat. */
static bool temps_cpu_s(double *out)
{
    char buf[4096];
    if (!lire_proc("/proc/self/stat", buf, sizeof buf)) return false;
    char *p = strrchr(buf, ')');
    if (!p) return false;
    ge_ws_iter it = ge_ws(ge_sv_cstr(p + 1));
    ge_sv tok;
    double u = 0, st = 0;
    bool hu = false, hs = false;
    for (int k = 0; ge_ws_next(&it, &tok); k++) {
        if (k == 11) hu = ge_parse_f64(tok, &u);
        if (k == 12) {
            hs = ge_parse_f64(tok, &st);
            break;
        }
    }
    if (!hu || !hs) return false;
    *out = (u + st) / 100.0;
    return true;
}

/* `memoire_mio` : VmRSS / 1024. */
static bool memoire_mio(double *out)
{
    char buf[8192];
    if (!lire_proc("/proc/self/status", buf, sizeof buf)) return false;
    ge_lines li;
    ge_lines_init(&li, buf, strlen(buf));
    ge_sv l;
    while (ge_lines_next(&li, &l)) {
        if (!ge_sv_starts_with(l, "VmRSS:")) continue;
        ge_ws_iter it = ge_ws(l);
        ge_sv tok;
        if (!ge_ws_next(&it, &tok) || !ge_ws_next(&it, &tok)) return false;
        double ko;
        if (!ge_parse_f64(tok, &ko)) return false;
        *out = ko / 1024.0;
        return true;
    }
    return false;
}

void gv_suivi_charge(gv_suivi *s, size_t rovers, size_t flux_tuiles, size_t flux_personnels, gv_charge *out)
{
    *out = (gv_charge){.rovers = rovers, .flux_tuiles = flux_tuiles, .flux_personnels = flux_personnels};
    double c1;
    bool maint = temps_cpu_s(&c1);
    double i1 = maint ? instant_s() : 0.0;
    if (s->has_cpu && maint) {
        double mur = i1 - s->cpu_instant;
        if (mur > 0.0) {
            out->has_cpu_ms_par_s = true;
            out->cpu_ms_par_s = arrondi(fmax(c1 - s->cpu_s, 0.0) * 1000.0 / mur, 1);
        }
    }
    if (maint) {
        s->has_cpu = true;
        s->cpu_instant = i1;
        s->cpu_s = c1;
    }
    double mo;
    if (memoire_mio(&mo)) {
        out->has_memoire_mio = true;
        out->memoire_mio = arrondi(mo, 1);
    }
}

void gv_suivi_etat(const gv_suivi *s, bool has_epoque, int64_t epoque, const gv_reglages_etat *r, gv_maillage *m,
                   gv_etat_reseau *out)
{
    *out = (gv_etat_reseau){0};
    snprintf(out->moteur_nom, sizeof out->moteur_nom, "gnss-vrs");
    snprintf(out->moteur_version, sizeof out->moteur_version, "0.1.0");
    gv_iso_utc(s->demarre_le, out->demarre_le);
    gv_iso_utc(gv_maintenant_unix(), out->ecrit_le);
    out->has_epoque = has_epoque;
    if (has_epoque) gv_iso_utc(epoque, out->epoque);
    out->reglages = *r;
    if (m) {
        out->bases = m->bases;
        out->n_bases = m->n_bases;
        out->liaisons = m->liaisons;
        out->n_liaisons = m->n_liaisons;
        out->triangles = m->triangles;
        out->n_triangles = m->n_triangles;
        *m = (gv_maillage){0};
    }
}

/* ---- Rovers et tuiles --------------------------------------------------------------------- */

static int cmp_rover_etat(const void *a, const void *b)
{
    return strcmp(((const gv_rover_etat *)a)->session, ((const gv_rover_etat *)b)->session);
}

int gv_rovers_etat(const gv_rover_vu *r, size_t n, gv_rover_etat **out)
{
    if (!out || (n && !r)) return GC_ERR_NULL;
    gv_rover_etat *v = calloc(n + 1, sizeof *v);
    if (!v) return GC_ERR_NOMEM;
    for (size_t i = 0; i < n; i++) {
        gv_rover_etat *e = &v[i];
        memcpy(e->session, r[i].session, GV_SESSION_MAX);
        e->mode = r[i].mode;
        e->has_tuile = r[i].has_tuile;
        e->tuile = r[i].tuile_id;
        e->regle = r[i].regle;
        e->servi_par = r[i].servi_par;
        gv_iso_utc(r[i].depuis, e->depuis);
        e->has_fixe_annonce = r[i].has_fixe_annonce;
        e->fixe_annonce = r[i].fixe_annonce;
        /* tri stable : rang d'origine en cas d'égalité (insertion) */
    }
    /* `sort_by` stable : tri par insertion (les sessions sont presque toujours distinctes). */
    for (size_t i = 1; i < n; i++) {
        gv_rover_etat x = v[i];
        size_t j = i;
        while (j > 0 && cmp_rover_etat(&v[j - 1], &x) > 0) {
            v[j] = v[j - 1];
            j--;
        }
        v[j] = x;
    }
    *out = v;
    return GC_OK;
}

/* `noms_du_triangle(core, t)` : GC_OK (3 noms alloués), GC_NONE, GC_ERR_NOMEM. */
static int noms_du_triangle(const ge_net_core *core, size_t t, ge_string noms[3], size_t *n)
{
    *n = 0;
    if (!core || t >= core->n_triangles) return GC_NONE;
    const ge_triangle *tri = &core->triangles[t];
    for (int z = 0; z < 3; z++)
        if (tri->stations[z] >= core->n_stations) return GC_NONE;
    for (int z = 0; z < 3; z++) {
        const ge_net_station *st = &core->stations[tri->stations[z]];
        if (!gs_dup(&noms[z], st->name, st->name_len)) {
            for (int q = 0; q < z; q++) ge_string_free(&noms[q]);
            return GC_ERR_NOMEM;
        }
    }
    *n = 3;
    return GC_OK;
}

int gv_tuiles_des_rovers(const gv_rover_vu *r, size_t n, const ge_net_core *core, gv_tuile_etat **out, size_t *n_out)
{
    if (!out || !n_out || (n && !r)) return GC_ERR_NULL;
    /* Identifiants distincts, croissants. */
    uint16_t *ids = malloc((n + 1) * sizeof *ids);
    gv_tuile_etat *v = calloc(n + 1, sizeof *v);
    if (!ids || !v) {
        free(ids);
        free(v);
        return GC_ERR_NOMEM;
    }
    size_t ni = 0;
    for (size_t i = 0; i < n; i++) {
        if (r[i].mode != GV_ROVER_VBS || !r[i].has_tuile) continue;
        size_t j = 0;
        while (j < ni && ids[j] < r[i].tuile_id) j++;
        if (j < ni && ids[j] == r[i].tuile_id) continue;
        memmove(ids + j + 1, ids + j, (ni - j) * sizeof *ids);
        ids[j] = r[i].tuile_id;
        ni++;
    }
    size_t nv = 0;
    int rc = GC_OK;
    for (size_t k = 0; k < ni && rc == GC_OK; k++) {
        const gv_rover_vu *premier = nullptr;
        bool servie = false, has_min = false, has_tri = false;
        gv_regle min = GV_REGLE_HORS;
        size_t tri = 0, abonnes = 0;
        for (size_t i = 0; i < n; i++) {
            if (r[i].mode != GV_ROVER_VBS || !r[i].has_tuile || r[i].tuile_id != ids[k]) continue;
            if (!premier) premier = &r[i];
            abonnes++;
            servie = servie || r[i].servi;
            if (!has_min || r[i].regle < min) min = r[i].regle;
            has_min = true;
            if (!has_tri && r[i].has_triangle) has_tri = true, tri = r[i].triangle;
        }
        gv_tuile_etat *t = &v[nv++];
        t->id = ids[k];
        t->lat = arrondi(premier->tuile_lat, 4);
        t->lon = arrondi(premier->tuile_lon, 4);
        t->servie = servie;
        t->regle = servie ? GV_REGLE_OK : min;
        if (has_tri) {
            int q = noms_du_triangle(core, tri, t->bases, &t->n_bases);
            if (q == GC_ERR_NOMEM) rc = q;
        }
        t->abonnes = abonnes;
        double s4[4][2];
        gv_sommets_grille_degres(premier->tuile_lat, premier->tuile_lon, s4);
        memcpy(t->sommets, s4, sizeof s4);
        t->n_sommets = 4;
    }
    free(ids);
    if (rc != GC_OK) {
        gv_tuiles_etat_free(v, nv);
        return rc;
    }
    *out = v;
    *n_out = nv;
    return GC_OK;
}

void gv_sessions_free(gv_sessions *s)
{
    if (!s) return;
    free(s->v);
    *s = (gv_sessions){0};
}

int gv_sessions_session(gv_sessions *s, uint64_t id, int64_t t, char session[GV_SESSION_MAX], int64_t *depuis)
{
    size_t j = 0;
    while (j < s->n && s->v[j].id < id) j++;
    if (j < s->n && s->v[j].id == id) {
        memcpy(session, s->v[j].session, GV_SESSION_MAX);
        *depuis = s->v[j].t;
        return GC_OK;
    }
    if (s->n == s->cap) {
        size_t c = s->cap ? 2 * s->cap : 8;
        gv_session_id *v = realloc(s->v, c * sizeof *v);
        if (!v) return GC_ERR_NOMEM;
        s->v = v;
        s->cap = c;
    }
    const char **prises = malloc((s->n + 1) * sizeof *prises);
    if (!prises) return GC_ERR_NOMEM;
    for (size_t i = 0; i < s->n; i++) prises[i] = s->v[i].session;
    char nouv[GV_SESSION_MAX];
    gv_session_nouvelle(prises, s->n, nouv);
    free(prises);
    memmove(s->v + j + 1, s->v + j, (s->n - j) * sizeof *s->v);
    s->v[j].id = id;
    memcpy(s->v[j].session, nouv, GV_SESSION_MAX);
    s->v[j].t = t;
    s->n++;
    memcpy(session, nouv, GV_SESSION_MAX);
    *depuis = t;
    return GC_OK;
}

void gv_sessions_garder(gv_sessions *s, const uint64_t *presents, size_t n)
{
    size_t k = 0;
    for (size_t i = 0; i < s->n; i++) {
        bool garde = false;
        for (size_t q = 0; q < n && !garde; q++) garde = presents[q] == s->v[i].id;
        if (garde) s->v[k++] = s->v[i];
    }
    s->n = k;
}

void gv_etat_tuiles_free(gv_etat_tuiles *e)
{
    if (!e) return;
    gv_tuiles_etat_free(e->tuiles, e->n_tuiles);
    free(e->rovers);
    *e = (gv_etat_tuiles){0};
}

int gv_depuis_service_tuiles(const gv_service_tuiles *svc, const gv_reseau_tuiles *r, const gv_envoi *envois,
                             size_t n_envois, gv_sessions *sessions, gv_etat_tuiles *out)
{
    if (!svc || !r || !r->core || !sessions || !out || (n_envois && !envois)) return GC_ERR_NULL;
    *out = (gv_etat_tuiles){0};
    int64_t t = gv_unix_de(r->t);
    const ge_net_core *core = r->core;
    size_t ns = core->n_stations;
    double (*marq)[3] = malloc((ns + 1) * sizeof *marq);
    double *coords = malloc((2 * ns + 1) * sizeof *coords);
    uint64_t *ids = malloc((n_envois + 1) * sizeof *ids);
    size_t nf = gv_service_tuiles_n_flux(svc);
    gv_etat_tuiles et = {0};
    et.rovers = calloc(n_envois + 1, sizeof *et.rovers);
    et.tuiles = calloc(nf + 1, sizeof *et.tuiles);
    int rc = (!marq || !coords || !ids || !et.rovers || !et.tuiles) ? GC_ERR_NOMEM : GC_OK;
    gv_plan plan;
    bool has_plan = false;
    if (rc == GC_OK) {
        for (size_t i = 0; i < ns; i++) memcpy(marq[i], core->stations[i].marker, sizeof marq[i]);
        has_plan = gv_plan_du_reseau((const double (*)[3])marq, ns, &plan) == GC_OK;
        if (has_plan) gv_coordonnees(&plan, (const double (*)[3])marq, ns, coords);
    }
    const gv_pavage *pav = gv_service_tuiles_pavage(svc);
    double rayon = pav->rayon_m;

    for (size_t k = 0; k < n_envois && rc == GC_OK; k++) {
        const gv_envoi *en = &envois[k];
        ids[k] = en->id;
        gv_rover_vu *rv = &et.rovers[et.n_rovers];
        rc = gv_sessions_session(sessions, en->id, t, rv->session, &rv->depuis);
        if (rc != GC_OK) break;
        et.n_rovers++;
        gv_abonne_vue ab;
        bool has_ab = gv_service_tuiles_abonne(svc, en->id, &ab);
        const gv_flux *flux = has_ab && ab.affectation.has_tuile ? gv_service_tuiles_flux(svc, ab.affectation.tuile)
                                                                 : nullptr;
        if (flux) {
            double c[3];
            gv_flux_centre(flux, c);
            ge_geodetic g = ge_geodetic_from_ecef(c);
            rv->has_tuile = true;
            rv->tuile_id = gv_flux_station_id(flux);
            rv->tuile_lat = deg(g.lat);
            rv->tuile_lon = deg(g.lon);
        }
        switch (en->kind) {
        case GV_ENVOI_TUILE:
            rv->regle = GV_REGLE_OK;
            rv->servi_par = GV_SERVI_TUILE;
            rv->servi = true;
            break;
        case GV_ENVOI_PERSONNELLE: {
            et.flux_personnels++;
            gv_refus rf;
            rv->regle = flux && gv_flux_refus(flux, &rf) ? gv_regle_de_refus(rf) : GV_REGLE_PENTE;
            rv->servi_par = GV_SERVI_PERSONNELLE;
            rv->servi = true;
            break;
        }
        case GV_ENVOI_REPLI:
            rv->regle = gv_regle_de_refus(en->refus);
            rv->servi_par = GV_SERVI_BASE_PROCHE;
            rv->servi = false;
            break;
        }
        rv->mode = GV_ROVER_VBS;
        rv->has_triangle = has_ab && ab.has_triangle;
        rv->triangle = has_ab ? ab.triangle : 0;
    }
    if (rc == GC_OK) gv_sessions_garder(sessions, ids, n_envois);

    for (size_t q = 0; q < nf && rc == GC_OK; q++) {
        const gv_flux *f = gv_service_tuiles_flux_rang(svc, q);
        double c[3];
        gv_flux_centre(f, c);
        ge_geodetic g = ge_geodetic_from_ecef(c);
        gv_octets oc;
        bool servie = gv_flux_octets(f, &oc);
        et.flux_tuiles += servie;
        gv_refus rf;
        bool refusee = gv_flux_refus(f, &rf);
        gv_regle regle;
        if (servie) regle = GV_REGLE_OK;
        else if (refusee) regle = gv_regle_de_refus(rf);
        else {
            uint16_t sid = gv_flux_station_id(f);
            bool pente = false, has_min = false;
            gv_regle min = GV_REGLE_HORS;
            for (size_t i = 0; i < et.n_rovers; i++) {
                const gv_rover_vu *rv = &et.rovers[i];
                if (!rv->has_tuile || rv->tuile_id != sid) continue;
                gv_regle x = rv->servi_par == GV_SERVI_PERSONNELLE ? GV_REGLE_PENTE : rv->regle;
                if (x == GV_REGLE_PENTE) pente = true;
                if (!has_min || x < min) min = x;
                has_min = true;
            }
            regle = pente ? GV_REGLE_PENTE : (has_min ? min : GV_REGLE_HORS);
        }
        gv_tuile_etat *te = &et.tuiles[et.n_tuiles++];
        te->id = gv_flux_station_id(f);
        te->lat = arrondi(deg(g.lat), 4);
        te->lon = arrondi(deg(g.lon), 4);
        te->servie = servie;
        te->regle = regle;
        gv_pentes p;
        int pr = gv_service_tuiles_pentes_au(svc, r, c, &p);
        if (pr == GC_OK) {
            te->has_pente_cm = true;
            te->pente_cm = arrondi(gv_pentes_ecart_m(&p, rayon) * 100.0, 1);
            gv_pentes_free(&p);
        } else if (pr != GC_NONE) {
            rc = pr;
            break;
        }
        /* `triangle_de(centre)` : premier triangle qui contient la projection du centre. */
        if (has_plan) {
            double pe[2];
            gv_plan_projeter(&plan, c, &pe[0], &pe[1]);
            for (size_t k = 0; k < core->n_triangles; k++) {
                const ge_triangle *tri = &core->triangles[k];
                if (tri->stations[0] >= ns || tri->stations[1] >= ns || tri->stations[2] >= ns) continue;
                double w[3];
                if (gv_poids_barycentriques(&coords[2 * tri->stations[0]], &coords[2 * tri->stations[1]],
                                            &coords[2 * tri->stations[2]], pe, w) == GC_OK &&
                    gv_dans_le_triangle(w)) {
                    int qq = noms_du_triangle(core, k, te->bases, &te->n_bases);
                    if (qq == GC_ERR_NOMEM) rc = qq;
                    break;
                }
            }
        }
        te->abonnes = gv_flux_abonnes(f);
        double s6[6][2];
        gv_pavage_sommets(pav, gv_flux_tuile(f), s6);
        for (int z = 0; z < 6; z++) {
            te->sommets[z][0] = arrondi(s6[z][0], 5);
            te->sommets[z][1] = arrondi(s6[z][1], 5);
        }
        te->n_sommets = 6;
    }
    const gv_reglages_tuiles *rg = gv_service_tuiles_reglages(svc);
    et.reglages = (gv_reglages_etat){
        .mode = GV_MODE_TUILES,
        .has_tuile_km = true,
        .tuile_km = arrondi(rayon / 1000.0, 3),
        .has_pente_max_cm = rg->has_ecart_max,
        .pente_max_cm = rg->has_ecart_max ? arrondi(rg->ecart_max_m * 100.0, 2) : 0.0,
        .has_tuiles = true,
        .tuiles = {.forme = GV_FORME_HEXAGONE, .has_taille_km = true, .taille_km = arrondi(rayon / 1000.0, 3)},
    };
    free(marq);
    free(coords);
    free(ids);
    if (rc != GC_OK) {
        gv_etat_tuiles_free(&et);
        return rc;
    }
    *out = et;
    return GC_OK;
}

int gv_etat_de_tuiles(gv_suivi *suivi, gv_sessions *sessions, const gv_service_tuiles *svc, const gv_reseau_tuiles *r,
                      const gv_envoi *envois, size_t n_envois, const ge_surveillance_bases *surveillance,
                      gv_etat_reseau *out)
{
    if (!suivi || !r || !out) return GC_ERR_NULL;
    int64_t t = gv_unix_de(r->t);
    bool *muettes = calloc(r->n_bases + 1, sizeof *muettes);
    if (!muettes) return GC_ERR_NOMEM;
    for (size_t i = 0; i < r->n_bases; i++) muettes[i] = r->bases[i] == nullptr;
    gv_entree_reseau en = {r->core, r->epoch, surveillance, muettes, r->n_bases, t};
    gv_maillage m;
    int rc = gv_suivi_maillage(suivi, &en, &m);
    free(muettes);
    if (rc != GC_OK) return rc;
    gv_etat_tuiles et;
    rc = gv_depuis_service_tuiles(svc, r, envois, n_envois, sessions, &et);
    if (rc != GC_OK) {
        gv_maillage_free(&m);
        return rc;
    }
    gv_suivi_etat(suivi, true, t, &et.reglages, &m, out);
    out->tuiles = et.tuiles;
    out->n_tuiles = et.n_tuiles;
    et.tuiles = nullptr;
    et.n_tuiles = 0;
    gv_suivi_charge(suivi, et.n_rovers, et.flux_tuiles, et.flux_personnels, &out->charge);
    rc = gv_rovers_etat(et.rovers, et.n_rovers, &out->rovers);
    if (rc == GC_OK) out->n_rovers = et.n_rovers;
    gv_etat_tuiles_free(&et);
    if (rc != GC_OK) gv_etat_free(out);
    return rc;
}

/* ---- Écriture ----------------------------------------------------------------------------- */

int gv_etat_borner(gv_etat_reseau *e, size_t max, ge_string *out, ge_string *err)
{
    if (!e || !out) return GC_ERR_NULL;
    *out = (ge_string){0};
    if (err) *err = (ge_string){0};
    ge_string s;
    int rc = gv_etat_json(e, &s);
    if (rc != GC_OK) return rc;
    if (s.len <= max) {
        *out = s;
        return GC_OK;
    }
    ge_string_free(&s);
    gv_rover_etat *rovers = e->rovers;
    size_t n = e->n_rovers;
    e->rovers = nullptr;
    e->n_rovers = 0;
    uint64_t total = (uint64_t)n + e->rovers_tronques;
    e->rovers_tronques = total;
    rc = gv_etat_json(e, &s);
    if (rc != GC_OK) {
        e->rovers = rovers;
        e->n_rovers = n;
        return rc;
    }
    size_t socle = s.len;
    ge_string_free(&s);
    size_t place = max > socle ? max - socle : 0, gardes = 0;
    for (size_t i = 0; i < n; i++) {
        ge_string j;
        rc = gv_rover_etat_json(&rovers[i], &j);
        if (rc != GC_OK) {
            free(rovers);
            return rc;
        }
        size_t l = j.len + 1;
        ge_string_free(&j);
        if (l > place) break;
        place -= l;
        gardes++;
    }
    e->rovers_tronques = total - gardes;
    e->rovers = rovers;
    e->n_rovers = gardes;
    rc = gv_etat_json(e, &s);
    if (rc != GC_OK) return rc;
    if (s.len > max) {
        if (err) {
            ge_ds d = {0};
            ge_ds_cat(&d, "état de ");
            gv_ds_u(&d, s.len);
            ge_ds_cat(&d, " octets sans rover, plus que ");
            gv_ds_u(&d, max);
            if (gv_ds_give(&d, err) != GC_OK) {
                ge_string_free(&s);
                return GC_ERR_NOMEM;
            }
        }
        ge_string_free(&s);
        return GC_ERR_DOMAIN;
    }
    *out = s;
    return GC_OK;
}

/* `Path::parent` et `Path::file_name` (chemins Unix) : *parent = longueur du parent (SIZE_MAX :
 * None) ; *nom, *n_nom : dernier composant normal (nul : None). */
static void chemin_decouper(const char *p, size_t *parent, const char **nom, size_t *n_nom)
{
    size_t n = strlen(p);
    *parent = SIZE_MAX;
    *nom = nullptr;
    *n_nom = 0;
    /* composants : début, fin ; la racine compte comme un composant. */
    size_t deb[2] = {0, 0}, fin[2] = {0, 0};
    int type[2] = {-1, -1}; /* 0 racine, 1 « . », 2 « .. », 3 normal */
    size_t i = 0;
    int nc = 0;
    if (n > 0 && p[0] == '/') {
        type[1] = 0;
        deb[1] = 0;
        fin[1] = 1;
        nc = 1;
        i = 1;
    }
    bool premier = true;
    while (i < n) {
        while (i < n && p[i] == '/') i++;
        if (i >= n) break;
        size_t a = i;
        while (i < n && p[i] != '/') i++;
        size_t l = i - a;
        int ty;
        if (l == 1 && p[a] == '.') {
            /* « . » n'est gardé qu'en tête d'un chemin relatif. */
            if (!(premier && p[0] != '/')) {
                premier = false;
                continue;
            }
            ty = 1;
        } else if (l == 2 && p[a] == '.' && p[a + 1] == '.')
            ty = 2;
        else
            ty = 3;
        premier = false;
        type[0] = type[1];
        deb[0] = deb[1];
        fin[0] = fin[1];
        type[1] = ty;
        deb[1] = a;
        fin[1] = i;
        nc++;
    }
    if (nc == 0) return;
    if (type[1] == 3) {
        *nom = p + deb[1];
        *n_nom = fin[1] - deb[1];
    }
    if (type[1] == 0) return; /* racine : pas de parent */
    *parent = nc >= 2 ? fin[0] : 0;
}

int gv_ecrire_atomique(const char *chemin, const uint8_t *octets, size_t n)
{
    size_t lp;
    const char *nom;
    size_t n_nom;
    chemin_decouper(chemin, &lp, &nom, &n_nom);
    ge_ds dossier = {0}, prov = {0}, base = {0};
    if (lp == SIZE_MAX || lp == 0) ge_ds_cat(&dossier, lp == 0 && chemin[0] == '/' ? "/" : ".");
    else ge_ds_catn(&dossier, chemin, lp);
    ge_ds_ch(&base, '.');
    if (nom) {
        char *l = malloc(3 * n_nom + 1);
        size_t ln = 0;
        if (l && gc_utf8_lossy((const uint8_t *)nom, n_nom, l, 3 * n_nom + 1, &ln) == GC_OK) ge_ds_catn(&base, l, ln);
        else base.oom = true;
        free(l);
    } else
        ge_ds_cat(&base, "etat.json");
    ge_ds_ch(&base, '.');
    gv_ds_i(&base, (int64_t)getpid());
    ge_ds_cat(&base, ".tmp");
    if (!dossier.oom && !base.oom && dossier.s && base.s)
        gv_chemin_joindre(&prov, ge_sv_of(dossier.s, dossier.len), ge_sv_of(base.s, base.len));
    int rc = 0;
    if (dossier.oom || base.oom || prov.oom || !prov.s) rc = ENOMEM;
    int fd = -1;
    if (rc == 0) {
        fd = open(prov.s, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0640);
        if (fd < 0) rc = errno;
    }
    if (rc == 0) {
        size_t k = 0;
        while (k < n && rc == 0) {
            ssize_t w = write(fd, octets + k, n - k);
            if (w > 0) k += (size_t)w;
            else if (w < 0 && errno == EINTR) continue;
            else rc = w < 0 ? errno : EIO;
        }
        /* Le masque du processus peut retirer des droits : on les impose. */
        if (rc == 0 && fchmod(fd, 0640) != 0) rc = errno;
        if (rc == 0 && fsync(fd) != 0) rc = errno;
        close(fd);
    }
    if (rc == 0 && rename(prov.s, chemin) != 0) rc = errno;
    if (rc == 0) {
        int d = open(dossier.s, O_RDONLY | O_CLOEXEC);
        if (d >= 0) {
            (void)fsync(d);
            close(d);
        }
    }
    if (rc != 0 && prov.s) (void)unlink(prov.s);
    ge_ds_free(&dossier);
    ge_ds_free(&prov);
    ge_ds_free(&base);
    return rc;
}

struct gv_ecrivain {
    char *chemin;
    uint64_t cadence_s;
    size_t taille_max;
    bool has_derniere;
    double derniere;
    char *signature; /* nul : None */
    char *erreur;    /* nul : None */
    uint64_t ecritures;
};

static int ecrivain_nouveau(const char *chemin, uint64_t cadence_s, gv_ecrivain **out)
{
    gv_ecrivain *w = calloc(1, sizeof *w);
    if (!w || !(w->chemin = dup_s(chemin))) {
        free(w);
        return GC_ERR_NOMEM;
    }
    w->cadence_s = cadence_s < GV_ETAT_CADENCE_MIN_S   ? GV_ETAT_CADENCE_MIN_S
                   : cadence_s > GV_ETAT_CADENCE_MAX_S ? GV_ETAT_CADENCE_MAX_S
                                                       : cadence_s;
    w->taille_max = GV_ETAT_TAILLE_MAX_OCTETS;
    *out = w;
    return GC_OK;
}

static int err_texte(ge_string *err, const char *a, const char *b, const char *c)
{
    if (!err) return GC_ERR_DOMAIN;
    ge_ds d = {0};
    ge_ds_cat(&d, a);
    if (b) ge_ds_cat(&d, b);
    if (c) ge_ds_cat(&d, c);
    return gv_ds_give(&d, err) == GC_OK ? GC_ERR_DOMAIN : GC_ERR_NOMEM;
}

int gv_ecrivain_lire(const char *chemin, const char *cadence, gv_ecrivain **out, ge_string *err)
{
    if (!out) return GC_ERR_NULL;
    *out = nullptr;
    if (err) *err = (ge_string){0};
    if (!chemin || !*chemin) {
        if (cadence) return err_texte(err, "--etat-cadence-s sans --etat-service", nullptr, nullptr);
        return GC_NONE;
    }
    uint64_t c = GV_ETAT_CADENCE_DEFAUT_S;
    if (cadence) {
        uint64_t v;
        if (!ge_parse_uint(ge_sv_cstr(cadence), UINT64_MAX, &v) || v < GV_ETAT_CADENCE_MIN_S ||
            v > GV_ETAT_CADENCE_MAX_S)
            return err_texte(err, "--etat-cadence-s : secondes entières de 2 à 60, lu « ", cadence, " »");
        c = v;
    }
    return ecrivain_nouveau(chemin, c, out);
}

int gv_ecrivain_lire_ligne(size_t argc, char *const *argv, gv_ecrivain **out, ge_string *err)
{
    const char *chemin = nullptr, *cadence = nullptr;
    if (err) *err = (ge_string){0};
    for (size_t i = 0; i < argc; i += 2) {
        const char *v = i + 1 < argc ? argv[i + 1] : nullptr;
        if (v && strcmp(argv[i], "--etat-service") == 0) chemin = v;
        else if (v && strcmp(argv[i], "--etat-cadence-s") == 0) cadence = v;
        else return err_texte(err, "option inconnue ou sans valeur : ", argv[i], nullptr);
    }
    return gv_ecrivain_lire(chemin, cadence, out, err);
}

void gv_ecrivain_free(gv_ecrivain *w)
{
    if (!w) return;
    free(w->chemin);
    free(w->signature);
    free(w->erreur);
    free(w);
}

void gv_ecrivain_set_taille_max(gv_ecrivain *w, size_t octets) { w->taille_max = octets; }
const char *gv_ecrivain_chemin(const gv_ecrivain *w) { return w->chemin; }
uint64_t gv_ecrivain_cadence_s(const gv_ecrivain *w) { return w->cadence_s; }
uint64_t gv_ecrivain_ecritures(const gv_ecrivain *w) { return w->ecritures; }

bool gv_ecrivain_du(const gv_ecrivain *w, const char *signature)
{
    if (!w->has_derniere || !w->signature) return true;
    return instant_s() - w->derniere >= (double)w->cadence_s || strcmp(w->signature, signature) != 0;
}

/* Affiche le chemin comme `Path::display` (UTF-8 avec remplacement). */
static void ds_chemin(ge_ds *d, const char *chemin)
{
    size_t n = strlen(chemin);
    char *l = malloc(3 * n + 1);
    size_t ln = 0;
    if (l && gc_utf8_lossy((const uint8_t *)chemin, n, l, 3 * n + 1, &ln) == GC_OK) ge_ds_catn(d, l, ln);
    else d->oom = true;
    free(l);
}

bool gv_ecrivain_ecrire(gv_ecrivain *w, gv_etat_reseau *etat, const char *signature)
{
    ge_string octets, err;
    ge_ds msg = {0};
    int rc = gv_etat_borner(etat, w->taille_max, &octets, &err);
    gv_etat_free(etat);
    if (rc == GC_OK) {
        int e = gv_ecrire_atomique(w->chemin, (const uint8_t *)octets.s, octets.len);
        ge_string_free(&octets);
        if (e != 0) {
            ds_chemin(&msg, w->chemin);
            ge_ds_cat(&msg, " : ");
            gv_ds_io(&msg, e);
        }
    } else if (rc == GC_ERR_DOMAIN) {
        ge_ds_catn(&msg, err.s ? err.s : "", err.len);
        ge_string_free(&err);
    } else {
        ge_ds_cat(&msg, "mémoire insuffisante");
    }
    char *sig = dup_s(signature);
    if (sig) {
        free(w->signature);
        w->signature = sig;
    }
    w->has_derniere = true;
    w->derniere = instant_s();
    if (msg.len == 0 && !msg.oom) {
        ge_ds_free(&msg);
        if (w->erreur) {
            free(w->erreur);
            w->erreur = nullptr;
            ge_ds d = {0};
            ge_ds_cat(&d, "état du moteur : ");
            ds_chemin(&d, w->chemin);
            ge_ds_cat(&d, " de nouveau écrit\n");
            gv_sortie_erreur(&d);
            ge_ds_free(&d);
        }
        w->ecritures++;
        return true;
    }
    if (!msg.oom && msg.s && (!w->erreur || strcmp(w->erreur, msg.s) != 0)) {
        ge_ds d = {0};
        ge_ds_cat(&d, "état du moteur : ");
        ge_ds_catn(&d, msg.s, msg.len);
        ge_ds_ch(&d, '\n');
        gv_sortie_erreur(&d);
        ge_ds_free(&d);
        free(w->erreur);
        w->erreur = msg.s;
        msg.s = nullptr;
    }
    ge_ds_free(&msg);
    return false;
}

/* ---- Service au contrat du caster ----------------------------------------------------------- */

int gv_etat_de_la_memoire(const gv_memoire *mem, const gv_rover_vu *rovers, size_t n, gv_suivi *suivi,
                          gv_etat_reseau *out)
{
    if (!suivi || !out || (n && !rovers)) return GC_ERR_NULL;
    int64_t ep = 0;
    bool has_ep = mem && gv_heure_memoire(mem, &ep);
    gv_maillage m = {0};
    if (mem) {
        bool *muettes = calloc(mem->n_bases + 1, sizeof *muettes);
        if (!muettes) return GC_ERR_NOMEM;
        for (size_t i = 0; i < mem->n_bases; i++) muettes[i] = !mem->has_base[i];
        gv_entree_reseau en = {&mem->core, &mem->epoch, nullptr, muettes, mem->n_bases,
                               has_ep ? ep : gv_maintenant_unix()};
        int rc = gv_suivi_maillage(suivi, &en, &m);
        free(muettes);
        if (rc != GC_OK) return rc;
    }
    gv_reglages_etat rg = {.mode = GV_MODE_TUILES, .has_tuiles = true};
    gv_geometrie_grille_degres(&rg.tuiles);
    gv_suivi_etat(suivi, has_ep, ep, &rg, &m, out);
    int rc = gv_tuiles_des_rovers(rovers, n, mem ? &mem->core : nullptr, &out->tuiles, &out->n_tuiles);
    if (rc == GC_OK) {
        size_t ft = 0;
        for (size_t i = 0; i < out->n_tuiles; i++) ft += out->tuiles[i].servie;
        gv_suivi_charge(suivi, n, ft, 0, &out->charge);
        rc = gv_rovers_etat(rovers, n, &out->rovers);
        if (rc == GC_OK) out->n_rovers = n;
    }
    if (rc != GC_OK) gv_etat_free(out);
    return rc;
}

typedef struct {
    uint64_t num;
    gv_rover_vu rv;
} inscrit_t;

struct gv_registre {
    const gv_memoire *mem;
    inscrit_t *v;
    size_t n, cap;
    uint64_t suivant;
};

int gv_registre_nouveau(const gv_memoire *mem, gv_registre **out)
{
    if (!out) return GC_ERR_NULL;
    gv_registre *r = calloc(1, sizeof *r);
    if (!r) return GC_ERR_NOMEM;
    r->mem = mem;
    r->suivant = 1;
    *out = r;
    return GC_OK;
}

void gv_registre_free(gv_registre *r)
{
    if (!r) return;
    free(r->v);
    free(r);
}

static void tuile_de_reponse(gv_rover_vu *v, const gv_reponse *rep)
{
    v->has_tuile = true;
    v->tuile_id = rep->station_id;
    v->tuile_lat = rep->tuile_lat_deg;
    v->tuile_lon = rep->tuile_lon_deg;
    v->has_triangle = rep->has_qualite && rep->qualite.has_triangle;
    v->triangle = v->has_triangle ? rep->qualite.triangle : 0;
}

/* `inscrire` : 0 si la mémoire manque (le rover est servi sans être inscrit). */
static uint64_t reg_inscrire(void *ctx, const gv_reponse *rep)
{
    gv_registre *r = ctx;
    if (r->n == r->cap) {
        size_t c = r->cap ? 2 * r->cap : 16;
        inscrit_t *v = realloc(r->v, c * sizeof *v);
        if (!v) return 0;
        r->v = v;
        r->cap = c;
    }
    const char **prises = malloc((r->n + 1) * sizeof *prises);
    if (!prises) return 0;
    for (size_t i = 0; i < r->n; i++) prises[i] = r->v[i].rv.session;
    inscrit_t *x = &r->v[r->n];
    *x = (inscrit_t){.num = r->suivant++};
    gv_session_nouvelle(prises, r->n, x->rv.session);
    free(prises);
    x->rv.mode = GV_ROVER_VBS;
    tuile_de_reponse(&x->rv, rep);
    x->rv.regle = GV_REGLE_OK;
    x->rv.servi_par = GV_SERVI_TUILE;
    x->rv.servi = true;
    int64_t h;
    x->rv.depuis = r->mem && gv_heure_memoire(r->mem, &h) ? h : gv_maintenant_unix();
    r->n++;
    return x->num;
}

static void reg_modifier(void *ctx, uint64_t num, const gv_reponse *rep)
{
    gv_registre *r = ctx;
    for (size_t i = 0; i < r->n; i++)
        if (r->v[i].num == num) tuile_de_reponse(&r->v[i].rv, rep);
}

static void reg_desinscrire(void *ctx, uint64_t num)
{
    gv_registre *r = ctx;
    for (size_t i = 0; i < r->n; i++)
        if (r->v[i].num == num) {
            r->v[i] = r->v[r->n - 1];
            r->n--;
            return;
        }
}

gv_serveur_rappels gv_registre_rappels(gv_registre *r)
{
    return (gv_serveur_rappels){r, reg_inscrire, reg_modifier, reg_desinscrire};
}

static int cmp_rover_vu(const void *a, const void *b)
{
    return strcmp(((const gv_rover_vu *)a)->session, ((const gv_rover_vu *)b)->session);
}

int gv_registre_rovers(const gv_registre *r, gv_rover_vu **out, size_t *n)
{
    if (!r || !out || !n) return GC_ERR_NULL;
    gv_rover_vu *v = malloc((r->n + 1) * sizeof *v);
    if (!v) return GC_ERR_NOMEM;
    for (size_t i = 0; i < r->n; i++) v[i] = r->v[i].rv;
    qsort(v, r->n, sizeof *v, cmp_rover_vu);
    *out = v;
    *n = r->n;
    return GC_OK;
}
