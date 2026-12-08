/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* releve : couches.rs (lot D). Projet GeoPackage sur SQLite 3.54.1 (rover/tiers/sqlite), mêmes
 * requêtes, mêmes textes SQL (rangés dans sqlite_master), mêmes valeurs liées que le Rust.
 * Les appels à SQLite suivent rusqlite 0.41 : ouverture (`SQLITE_OPEN_READ_WRITE | CREATE |
 * NO_MUTEX | URI | EXRESCODE`, délai d'attente 5 s), `transaction()` = BEGIN DEFERRED,
 * `savepoint()`, messages d'erreur (`error_from_handle`, `error_with_offset`). */
#define _POSIX_C_SOURCE 200809L
#include "rover/rl_couches.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <sqlite3.h>

#include "gnss_codec/gc_rs.h"
#include "rover/rv_config.h"

/* ---- Outils ---------------------------------------------------------------------------- */
static bool fail(ge_ds *e, const char *msg)
{
    ge_ds_cat(e, msg);
    return false;
}

/* `.context(c)` sur une erreur déjà écrite. */
static bool ctxn(ge_ds *e, const char *c, size_t cn)
{
    ge_ds t = {0};
    ge_ds_catn(&t, c, cn);
    ge_ds_cat(&t, ": ");
    ge_ds_catn(&t, e->s ? e->s : "", e->len);
    ge_ds_free(e);
    *e = t;
    return false;
}

static bool ctx(ge_ds *e, const char *c) { return ctxn(e, c, strlen(c)); }

static rl_str str_dup(const char *p, size_t n) { return (rl_str){rv_xstrndup(p, n), n}; }

static void str_free(rl_str *s)
{
    free(s->p);
    s->p = nullptr;
    s->n = 0;
}

static bool str_eq(const char *a, size_t an, const char *b, size_t bn) { return an == bn && memcmp(a, b, an) == 0; }

/* f64::max / f64::min de Rust (NaN ignoré, second argument à égalité). */
static double rs_max(double a, double b)
{
    if (isnan(a)) return b;
    if (isnan(b)) return a;
    return a > b ? a : b;
}

static double rs_min(double a, double b)
{
    if (isnan(a)) return b;
    if (isnan(b)) return a;
    return a < b ? a : b;
}

static bool invalid_type(const rj *v, const char *exp, ge_ds *e)
{
    ge_ds_cat(e, "invalid type: ");
    rj_unexpected(e, v);
    ge_ds_cat(e, ", expected ");
    ge_ds_cat(e, exp);
    return false;
}

static bool invalid_type_c(const rj *v, const char *exp, ge_ds *e)
{
    ge_ds_cat(e, "invalid type: ");
    rj_unexpected(e, v);
    ge_ds_cat(e, ", expected ");
    ge_ds_cat(e, exp);
    return false;
}

static bool missing(const char *f, ge_ds *e)
{
    ge_ds_cat(e, "missing field `");
    ge_ds_cat(e, f);
    ge_ds_ch(e, '`');
    return false;
}

static bool invalid_length(size_t n, const char *exp, ge_ds *e)
{
    ge_ds_cat(e, "invalid length ");
    ge_ds_uint(e, n, 0, false);
    ge_ds_cat(e, ", expected ");
    ge_ds_cat(e, exp);
    return false;
}

static bool unknown_variant(const char *p, size_t n, const char *expected, ge_ds *e)
{
    ge_ds_cat(e, "unknown variant `");
    ge_ds_catn(e, p, n);
    ge_ds_cat(e, "`, expected ");
    ge_ds_cat(e, expected);
    return false;
}

/* `String` depuis une Value. */
static bool de_string(const rj *v, rl_str *out, ge_ds *e)
{
    const char *p;
    size_t n;
    if (!rj_de_str(v, &p, &n, e)) return false;
    *out = str_dup(p, n);
    return true;
}

/* `Option<String>` depuis une Value. */
static bool de_opt_string(const rj *v, bool *has, rl_str *out, ge_ds *e)
{
    if (v->k == RJ_NULL) {
        *has = false;
        return true;
    }
    if (!de_string(v, out, e)) return false;
    *has = true;
    return true;
}

/* ---- Couche : désérialisation ------------------------------------------------------------ */
static const char *const GEOMS[] = {"point", "ligne", "surface"};
static const char *const TYPES[] = {"texte", "nombre", "entier", "liste", "case", "date", "photo"};

/* `Geometrie` (enum unitaire) depuis une Value : chaîne, ou objet à une clé dont la valeur est
 * null. */
static bool de_geometrie(const rj *v, rl_geometrie *out, ge_ds *e)
{
    const char *p;
    size_t n;
    const rj *val = nullptr;
    if (v->k == RJ_STR) {
        p = v->s.p;
        n = v->s.n;
    } else if (v->k == RJ_OBJ) {
        if (v->o.n != 1) {
            ge_ds_cat(e, "invalid value: map, expected map with a single key");
            return false;
        }
        p = v->o.kv[0].k;
        n = v->o.kv[0].kn;
        val = &v->o.kv[0].v;
    } else
        return invalid_type(v, "string or map", e);
    int k = -1;
    for (int i = 0; i < 3; i++)
        if (str_eq(p, n, GEOMS[i], strlen(GEOMS[i]))) k = i;
    if (k < 0) return unknown_variant(p, n, "one of `point`, `ligne`, `surface`", e);
    if (val && val->k != RJ_NULL) return invalid_type(val, "unit", e);
    *out = (rl_geometrie)k;
    return true;
}

static void champ_free(rl_champ *c)
{
    str_free(&c->nom);
    if (c->has_titre) str_free(&c->titre);
    for (size_t i = 0; i < c->n_valeurs; i++) str_free(&c->valeurs[i]);
    free(c->valeurs);
    memset(c, 0, sizeof *c);
}

void rl_couche_free(rl_couche *c)
{
    str_free(&c->nom);
    if (c->has_titre) str_free(&c->titre);
    for (size_t i = 0; i < c->n_champs; i++) champ_free(&c->champs[i]);
    free(c->champs);
    memset(c, 0, sizeof *c);
}

/* `TypeChamp` (étiquette interne « type ») depuis les clés non prises par Champ (Content). */
static bool de_type_champ(const rj_kv *rest, size_t nr, rl_champ *c, ge_ds *e)
{
    const rj *tag = nullptr;
    for (size_t i = 0; i < nr; i++)
        if (str_eq(rest[i].k, rest[i].kn, "type", 4)) {
            tag = &rest[i].v;
            break;
        }
    if (!tag) return missing("type", e);
    int k = -1;
    switch (tag->k) {
    case RJ_STR:
        for (int i = 0; i < 7; i++)
            if (str_eq(tag->s.p, tag->s.n, TYPES[i], strlen(TYPES[i]))) k = i;
        if (k < 0)
            return unknown_variant(tag->s.p, tag->s.n,
                                   "one of `texte`, `nombre`, `entier`, `liste`, `case`, `date`, `photo`", e);
        break;
    case RJ_U64:
        if (tag->u > 6) {
            ge_ds_cat(e, "invalid value: integer `");
            ge_ds_uint(e, tag->u, 0, false);
            ge_ds_cat(e, "`, expected variant index 0 <= i < 7");
            return false;
        }
        k = (int)tag->u;
        break;
    default: return invalid_type_c(tag, "variant identifier", e);
    }
    c->type = (rl_type_champ)k;
    if (c->type != RL_LISTE) return true;
    /* Liste { valeurs } : depuis la carte des autres entrées. */
    const rj *val = nullptr;
    for (size_t i = 0; i < nr; i++)
        if (str_eq(rest[i].k, rest[i].kn, "valeurs", 7)) val = &rest[i].v;
    if (!val) return missing("valeurs", e);
    if (val->k != RJ_ARR) return invalid_type_c(val, "a sequence", e);
    c->valeurs = rv_xmalloc((val->a.n ? val->a.n : 1) * sizeof *c->valeurs);
    for (size_t i = 0; i < val->a.n; i++) {
        const rj *x = &val->a.v[i];
        if (x->k != RJ_STR) return invalid_type_c(x, "a string", e);
        c->valeurs[c->n_valeurs++] = str_dup(x->s.p, x->s.n);
    }
    return true;
}

/* `Champ` : carte seulement (flatten), clés dans l'ordre, puis champs manquants et TypeChamp. */
static bool de_champ(const rj *v, rl_champ *c, ge_ds *e)
{
    memset(c, 0, sizeof *c);
    if (v->k != RJ_OBJ) return invalid_type(v, "struct Champ", e);
    bool has_nom = false;
    rj_kv *rest = rv_xmalloc((v->o.n ? v->o.n : 1) * sizeof *rest);
    size_t nr = 0;
    bool ok = true;
    for (size_t i = 0; i < v->o.n && ok; i++) {
        const rj_kv *kv = &v->o.kv[i];
        if (str_eq(kv->k, kv->kn, "nom", 3)) {
            if (has_nom) str_free(&c->nom);
            ok = de_string(&kv->v, &c->nom, e);
            has_nom = ok;
        } else if (str_eq(kv->k, kv->kn, "titre", 5)) {
            if (c->has_titre) str_free(&c->titre);
            ok = de_opt_string(&kv->v, &c->has_titre, &c->titre, e);
        } else if (str_eq(kv->k, kv->kn, "obligatoire", 11)) {
            ok = rj_de_bool(&kv->v, &c->obligatoire, e);
        } else
            rest[nr++] = *kv;
    }
    if (ok && !has_nom) ok = missing("nom", e);
    if (ok) ok = de_type_champ(rest, nr, c, e);
    free(rest);
    if (!ok) champ_free(c);
    return ok;
}

static bool de_champs(const rj *v, rl_champ **out, size_t *n, ge_ds *e)
{
    if (v->k != RJ_ARR) return invalid_type(v, "a sequence", e);
    rl_champ *cs = rv_xmalloc((v->a.n ? v->a.n : 1) * sizeof *cs);
    for (size_t i = 0; i < v->a.n; i++)
        if (!de_champ(&v->a.v[i], &cs[i], e)) {
            for (size_t k = 0; k < i; k++) champ_free(&cs[k]);
            free(cs);
            return false;
        }
    *out = cs;
    *n = v->a.n;
    return true;
}

/* Champs de Couche : nom, titre, geometrie, champs (déclaration). */
static bool couche_field(rl_couche *c, int f, const rj *v, bool *seen, ge_ds *e)
{
    switch (f) {
    case 0:
        if (seen[0]) str_free(&c->nom);
        if (!de_string(v, &c->nom, e)) return false;
        break;
    case 1:
        if (c->has_titre) str_free(&c->titre);
        if (!de_opt_string(v, &c->has_titre, &c->titre, e)) return false;
        break;
    case 2:
        if (!de_geometrie(v, &c->geometrie, e)) return false;
        break;
    default:
        for (size_t i = 0; i < c->n_champs; i++) champ_free(&c->champs[i]);
        free(c->champs);
        c->champs = nullptr;
        c->n_champs = 0;
        if (!de_champs(v, &c->champs, &c->n_champs, e)) return false;
        break;
    }
    seen[f] = true;
    return true;
}

bool rl_couche_from_json(const rj *v, rl_couche *c, ge_ds *e)
{
    static const char *const F[] = {"nom", "titre", "geometrie", "champs"};
    memset(c, 0, sizeof *c);
    bool seen[4] = {false, false, false, false};
    if (v->k == RJ_OBJ) {
        for (size_t i = 0; i < v->o.n; i++) {
            const rj_kv *kv = &v->o.kv[i];
            for (int f = 0; f < 4; f++)
                if (str_eq(kv->k, kv->kn, F[f], strlen(F[f]))) {
                    if (!couche_field(c, f, &kv->v, seen, e)) goto ko;
                    break;
                }
        }
        if (!seen[0]) {
            missing("nom", e);
            goto ko;
        }
        if (!seen[2]) {
            missing("geometrie", e);
            goto ko;
        }
        return true;
    }
    if (v->k == RJ_ARR) {
        size_t n = v->a.n;
        for (int f = 0; f < 4; f++) {
            if ((size_t)f >= n) {
                if (f == 0 || f == 2) {
                    invalid_length((size_t)f, "struct Couche with 4 elements", e);
                    goto ko;
                }
                continue;
            }
            if (!couche_field(c, f, &v->a.v[f], seen, e)) goto ko;
        }
        if (n > 4) {
            invalid_length(n, "fewer elements in array", e);
            goto ko;
        }
        return true;
    }
    invalid_type(v, "struct Couche", e);
ko:
    rl_couche_free(c);
    return false;
}

bool rl_base_from_json(const rj *v, rl_base *b, ge_ds *e)
{
    memset(b, 0, sizeof *b);
    const rj *f[2] = {nullptr, nullptr};
    size_t nf = 0;
    if (v->k == RJ_OBJ) {
        f[0] = rj_getn(v, "point_de_montage", 16);
        f[1] = rj_getn(v, "id", 2);
        /* ordre des clés : « id » avant « point_de_montage » */
        bool has_id = false, has_pm = false;
        for (size_t i = 0; i < v->o.n; i++) {
            if (str_eq(v->o.kv[i].k, v->o.kv[i].kn, "id", 2)) has_id = true;
            if (str_eq(v->o.kv[i].k, v->o.kv[i].kn, "point_de_montage", 16)) has_pm = true;
        }
        if (has_id && f[1]->k != RJ_NULL) {
            uint64_t u;
            if (!rj_de_uint(f[1], UINT32_MAX, "u32", &u, e)) return false;
            b->has_id = true;
            b->id = (uint32_t)u;
        }
        if (has_pm && !de_opt_string(f[0], &b->has_point_de_montage, &b->point_de_montage, e)) return false;
        return true;
    }
    if (v->k == RJ_ARR) {
        nf = v->a.n;
        if (nf > 0 && !de_opt_string(&v->a.v[0], &b->has_point_de_montage, &b->point_de_montage, e)) return false;
        if (nf > 1 && v->a.v[1].k != RJ_NULL) {
            uint64_t u;
            if (!rj_de_uint(&v->a.v[1], UINT32_MAX, "u32", &u, e)) {
                rl_base_free(b);
                return false;
            }
            b->has_id = true;
            b->id = (uint32_t)u;
        }
        if (nf > 2) {
            rl_base_free(b);
            return invalid_length(nf, "fewer elements in array", e);
        }
        return true;
    }
    return invalid_type(v, "struct Base", e);
}

void rl_base_free(rl_base *b)
{
    if (b->has_point_de_montage) str_free(&b->point_de_montage);
    memset(b, 0, sizeof *b);
}

/* ---- Couche : sérialisation ---------------------------------------------------------------- */
/* `serde_json::to_string(&Couche)` (ordre des champs de la structure). */
static void couche_to_string(ge_ds *d, const rl_couche *c)
{
    ge_ds_cat(d, "{\"nom\":");
    rj_write_str(d, c->nom.p, c->nom.n);
    ge_ds_cat(d, ",\"titre\":");
    if (c->has_titre)
        rj_write_str(d, c->titre.p, c->titre.n);
    else
        ge_ds_cat(d, "null");
    ge_ds_cat(d, ",\"geometrie\":\"");
    ge_ds_cat(d, GEOMS[c->geometrie]);
    ge_ds_cat(d, "\",\"champs\":[");
    for (size_t i = 0; i < c->n_champs; i++) {
        const rl_champ *f = &c->champs[i];
        if (i) ge_ds_ch(d, ',');
        ge_ds_cat(d, "{\"nom\":");
        rj_write_str(d, f->nom.p, f->nom.n);
        ge_ds_cat(d, ",\"titre\":");
        if (f->has_titre)
            rj_write_str(d, f->titre.p, f->titre.n);
        else
            ge_ds_cat(d, "null");
        ge_ds_cat(d, ",\"type\":\"");
        ge_ds_cat(d, TYPES[f->type]);
        ge_ds_ch(d, '"');
        if (f->type == RL_LISTE) {
            ge_ds_cat(d, ",\"valeurs\":[");
            for (size_t k = 0; k < f->n_valeurs; k++) {
                if (k) ge_ds_ch(d, ',');
                rj_write_str(d, f->valeurs[k].p, f->valeurs[k].n);
            }
            ge_ds_ch(d, ']');
        }
        ge_ds_cat(d, ",\"obligatoire\":");
        ge_ds_cat(d, f->obligatoire ? "true" : "false");
        ge_ds_ch(d, '}');
    }
    ge_ds_cat(d, "]}");
}

/* `serde_json::to_value(&Couche)`. */
static rj couche_to_value(const rl_couche *c)
{
    rj o = rj_obj();
    rj_set(&o, "nom", rj_strn(c->nom.p, c->nom.n));
    rj_set(&o, "titre", c->has_titre ? rj_strn(c->titre.p, c->titre.n) : rj_null());
    rj_set(&o, "geometrie", rj_str(GEOMS[c->geometrie]));
    rj a = rj_arr();
    for (size_t i = 0; i < c->n_champs; i++) {
        const rl_champ *f = &c->champs[i];
        rj m = rj_obj();
        rj_set(&m, "nom", rj_strn(f->nom.p, f->nom.n));
        rj_set(&m, "titre", f->has_titre ? rj_strn(f->titre.p, f->titre.n) : rj_null());
        rj_set(&m, "type", rj_str(TYPES[f->type]));
        if (f->type == RL_LISTE) {
            rj vs = rj_arr();
            for (size_t k = 0; k < f->n_valeurs; k++) rj_push(&vs, rj_strn(f->valeurs[k].p, f->valeurs[k].n));
            rj_set(&m, "valeurs", vs);
        }
        rj_set(&m, "obligatoire", rj_bool(f->obligatoire));
        rj_push(&a, m);
    }
    rj_set(&o, "champs", a);
    return o;
}

/* ---- Validation ------------------------------------------------------------------------ */
static const char *const QUALITE[][2] = {
    {"horodatage", "DATETIME"},
    {"lat", "REAL"},
    {"lon", "REAL"},
    {"h_ellipsoide_m", "REAL"},
    {"e_l93", "REAL"},
    {"n_l93", "REAL"},
    {"altitude_m", "REAL"},
    {"systeme_altitude", "TEXT"},
    {"hauteur_instrument_m", "REAL"},
    {"qualite", "TEXT"},
    {"epoques", "INTEGER"},
    {"fixe_pct", "INTEGER"},
    {"ecart_type_e_m", "REAL"},
    {"ecart_type_n_m", "REAL"},
    {"ecart_type_u_m", "REAL"},
    {"sigma_plan_m", "REAL"},
    {"sigma_haut_m", "REAL"},
    {"age_corrections_max_s", "REAL"},
    {"satellites", "REAL"},
    {"base", "TEXT"},
    {"base_id", "INTEGER"},
    {"repere", "TEXT"},
    {"longueur_m", "REAL"},
    {"surface_m2", "REAL"},
};
#define N_QUALITE (sizeof QUALITE / sizeof QUALITE[0])

static bool nom_valide(const char *p, size_t n)
{
    if (n == 0 || n > 40 || !(p[0] >= 'a' && p[0] <= 'z')) return false;
    for (size_t i = 0; i < n; i++)
        if (!((p[i] >= 'a' && p[i] <= 'z') || (p[i] >= '0' && p[i] <= '9') || p[i] == '_')) return false;
    return true;
}

static bool starts(const char *p, size_t n, const char *pre) { return n >= strlen(pre) && memcmp(p, pre, strlen(pre)) == 0; }

static bool valider(const rl_couche *c, ge_ds *e)
{
    if (!nom_valide(c->nom.p, c->nom.n) || starts(c->nom.p, c->nom.n, "gpkg_") || starts(c->nom.p, c->nom.n, "rtree_") ||
        starts(c->nom.p, c->nom.n, "releve_") || starts(c->nom.p, c->nom.n, "sqlite_")) {
        ge_ds_cat(e, "nom de couche « ");
        ge_ds_catn(e, c->nom.p, c->nom.n);
        ge_ds_cat(e, " » : minuscules, chiffres et _, commençant par une lettre (40 au plus)");
        return false;
    }
    for (size_t i = 0; i < c->n_champs; i++) {
        const rl_champ *f = &c->champs[i];
        bool reserve = str_eq(f->nom.p, f->nom.n, "fid", 3) || str_eq(f->nom.p, f->nom.n, "geom", 4);
        for (size_t q = 0; q < N_QUALITE; q++)
            if (str_eq(f->nom.p, f->nom.n, QUALITE[q][0], strlen(QUALITE[q][0]))) reserve = true;
        if (!nom_valide(f->nom.p, f->nom.n) || reserve) {
            ge_ds_cat(e, "nom de champ « ");
            ge_ds_catn(e, f->nom.p, f->nom.n);
            ge_ds_cat(e, " » invalide ou réservé");
            return false;
        }
        for (size_t k = 0; k < i; k++)
            if (str_eq(c->champs[k].nom.p, c->champs[k].nom.n, f->nom.p, f->nom.n)) {
                ge_ds_cat(e, "champ « ");
                ge_ds_catn(e, f->nom.p, f->nom.n);
                ge_ds_cat(e, " » en double");
                return false;
            }
        if (f->type == RL_LISTE && f->n_valeurs == 0) {
            ge_ds_cat(e, "champ « ");
            ge_ds_catn(e, f->nom.p, f->nom.n);
            ge_ds_cat(e, " » : liste sans valeur");
            return false;
        }
    }
    return true;
}

/* ---- Valeurs SQL ----------------------------------------------------------------------------- */
typedef enum { SV_NULL, SV_INT, SV_REAL, SV_TEXT, SV_BLOB } sv_kind;

typedef struct {
    sv_kind k;
    int64_t i;
    double r;
    char *p; /* texte ou blob possédés */
    size_t n;
} sval;

static sval sv_null(void) { return (sval){.k = SV_NULL}; }
static sval sv_int(int64_t i) { return (sval){.k = SV_INT, .i = i}; }
static sval sv_real(double r) { return (sval){.k = SV_REAL, .r = r}; }
static sval sv_text(const char *p, size_t n) { return (sval){.k = SV_TEXT, .p = rv_xstrndup(p, n), .n = n}; }
static sval sv_text_ds(ge_ds *d)
{
    size_t n;
    char *p = rv_ds_take(d, &n);
    if (!p) p = rv_xstrndup("", 0);
    return (sval){.k = SV_TEXT, .p = p, .n = n};
}

static void sv_free(sval *v)
{
    free(v->p);
    v->p = nullptr;
}

/* `horodate::parse_date(s, "%Y-%m-%d")` (même lecture que `chrono::NaiveDate::parse_from_str`,
 * qu'elle remplace dans couches.rs) : vrai si la date se lit. */
static bool chrono_num(const char **pp, const char *end, size_t width, bool sign, int64_t *out)
{
    const char *p = *pp;
    /* trim_start (espaces Unicode) */
    ge_sv t = ge_sv_trim_start((ge_sv){p, (size_t)(end - p)});
    p = t.p;
    bool neg = false;
    size_t max = width;
    if (sign && p < end && (*p == '-' || *p == '+')) {
        neg = *p == '-';
        p++;
        max = SIZE_MAX;
    }
    if (p >= end) return false;
    int64_t v = 0;
    size_t i = 0;
    for (; i < max && p + i < end && p[i] >= '0' && p[i] <= '9'; i++)
        if (ckd_mul(&v, v, (int64_t)10) || ckd_add(&v, v, (int64_t)(p[i] - '0'))) return false;
    if (i == 0) return false;
    *out = neg ? -v : v;
    *pp = p + i;
    return true;
}

bool rl_date_valide(const char *s, size_t n)
{
    const char *p = s, *end = s + n;
    int64_t y, m, d;
    if (!chrono_num(&p, end, 4, true, &y)) return false;
    if (p >= end || *p != '-') return false;
    p++;
    if (!chrono_num(&p, end, 2, false, &m)) return false;
    if (p >= end || *p != '-') return false;
    p++;
    if (!chrono_num(&p, end, 2, false, &d)) return false;
    if (p != end) return false;
    if (y < (INT32_MIN >> 13) + 1 || y > (INT32_MAX >> 13) - 1) return false;
    if (m < 1 || m > 12 || d < 1) return false;
    static const int DM[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int dm = DM[m - 1];
    bool bis = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
    if (m == 2 && bis) dm = 29;
    return d <= dm;
}

/* `Couche::valeur` : valeur SQL d'un attribut selon son champ. */
static bool valeur(const rl_champ *c, const rj *attrs, sval *out, ge_ds *e)
{
    const rj *v = attrs ? rj_getn(attrs, c->nom.p, c->nom.n) : nullptr;
    if (!v || v->k == RJ_NULL || (v->k == RJ_STR && v->s.n == 0)) {
        if (c->obligatoire) {
            ge_ds_cat(e, "« ");
            if (c->has_titre)
                ge_ds_catn(e, c->titre.p, c->titre.n);
            else
                ge_ds_catn(e, c->nom.p, c->nom.n);
            ge_ds_cat(e, " » est obligatoire");
            return false;
        }
        *out = sv_null();
        return true;
    }
#define ERR()                                                                                                          \
    do {                                                                                                               \
        ge_ds_cat(e, "« ");                                                                                            \
        ge_ds_catn(e, c->nom.p, c->nom.n);                                                                             \
        ge_ds_cat(e, " » : valeur ");                                                                                  \
        rj_write(e, v);                                                                                                \
        ge_ds_cat(e, " inadaptée");                                                                                    \
        return false;                                                                                                  \
    } while (0)
    switch (c->type) {
    case RL_TEXTE:
    case RL_PHOTO:
        if (v->k == RJ_STR)
            *out = sv_text(v->s.p, v->s.n);
        else {
            ge_ds d = {0};
            rj_write(&d, v);
            *out = sv_text_ds(&d);
        }
        return true;
    case RL_NOMBRE: {
        double x;
        if (v->k == RJ_STR) {
            ge_ds t = {0};
            for (size_t i = 0; i < v->s.n; i++) ge_ds_ch(&t, v->s.p[i] == ',' ? '.' : v->s.p[i]);
            ge_sv s = ge_sv_trim((ge_sv){t.s ? t.s : "", t.len});
            bool ok = s.n && gc_parse_f64(s.p, s.n, &x);
            ge_ds_free(&t);
            if (!ok) ERR();
        } else if (!rj_as_f64(v, &x))
            ERR();
        *out = sv_real(x);
        return true;
    }
    case RL_ENTIER: {
        int64_t x;
        if (v->k == RJ_STR) {
            ge_sv s = ge_sv_trim((ge_sv){v->s.p, v->s.n});
            if (!ge_parse_int(s, INT64_MIN, INT64_MAX, &x)) ERR();
        } else if (!rj_as_i64(v, &x))
            ERR();
        *out = sv_int(x);
        return true;
    }
    case RL_CASE: {
        bool b;
        if (v->k == RJ_BOOL)
            b = v->b;
        else if (v->k == RJ_STR)
            b = str_eq(v->s.p, v->s.n, "oui", 3) || str_eq(v->s.p, v->s.n, "1", 1) ||
                str_eq(v->s.p, v->s.n, "true", 4) || str_eq(v->s.p, v->s.n, "vrai", 4);
        else {
            int64_t x;
            if (!rj_as_i64(v, &x)) ERR();
            b = x != 0;
        }
        *out = sv_int(b);
        return true;
    }
    case RL_LISTE: {
        if (v->k != RJ_STR) ERR();
        bool in = false;
        for (size_t i = 0; i < c->n_valeurs; i++)
            if (str_eq(c->valeurs[i].p, c->valeurs[i].n, v->s.p, v->s.n)) in = true;
        if (!in) {
            ge_ds_cat(e, "« ");
            ge_ds_catn(e, c->nom.p, c->nom.n);
            ge_ds_cat(e, " » : « ");
            ge_ds_catn(e, v->s.p, v->s.n);
            ge_ds_cat(e, " » n'est pas dans la liste");
            return false;
        }
        *out = sv_text(v->s.p, v->s.n);
        return true;
    }
    case RL_DATE:
        if (v->k != RJ_STR || !rl_date_valide(v->s.p, v->s.n)) ERR();
        *out = sv_text(v->s.p, v->s.n);
        return true;
    }
#undef ERR
    return false;
}

/* ---- SQLite à la manière de rusqlite --------------------------------------------------------- */
bool rl_couches_securite;

struct rl_projet {
    sqlite3 *db;
    char *chemin;
    size_t chemin_n;
};

/* `error_from_handle` : message de la connexion s'il correspond au code, sinon `sqlite3_errstr`. */
static void sq_msg(sqlite3 *db, int rc, ge_ds *e)
{
    if (!db || sqlite3_errcode(db) != rc)
        ge_ds_cat(e, sqlite3_errstr(rc));
    else
        ge_ds_cat(e, sqlite3_errmsg(db));
}

/* Source de l'erreur (`ffi::Error`), que `{:#}` d'anyhow écrit après le message. */
static void sq_source(int rc, ge_ds *e)
{
    char b[32];
    snprintf(b, sizeof b, ": Error code %d: ", rc);
    ge_ds_cat(e, b);
    ge_ds_cat(e, sqlite3_errstr(rc));
}

static bool sq_err(sqlite3 *db, int rc, ge_ds *e)
{
    sq_msg(db, rc, e);
    sq_source(rc, e);
    return false;
}

/* `error_with_offset` (erreurs de préparation). */
static bool sq_prep_err(sqlite3 *db, int rc, const char *sql, size_t sn, ge_ds *e)
{
    if ((rc & 0xff) == SQLITE_ERROR) {
        int off = sqlite3_error_offset(db);
        if (off >= 0) {
            ge_ds_cat(e, sqlite3_errcode(db) == rc ? sqlite3_errmsg(db) : sqlite3_errstr(rc));
            ge_ds_cat(e, " in ");
            ge_ds_catn(e, sql, sn);
            ge_ds_cat(e, " at offset ");
            ge_ds_int(e, off, 0, false);
            sq_source(rc, e);
            return false;
        }
    }
    return sq_err(db, rc, e);
}

/* `Connection::prepare` : une seule instruction ; le reste, s'il en contient une, est refusé
 * (« Multiple statements provided »), après avoir été préparé lui aussi. */
static bool prepare(sqlite3 *db, const char *sql, size_t sn, sqlite3_stmt **st, ge_ds *e)
{
    const char *tail = nullptr;
    int rc = sqlite3_prepare_v3(db, sql, (int)sn, 0, st, &tail);
    if (rc != SQLITE_OK) return sq_prep_err(db, rc, sql, sn, e);
    if (tail && tail > sql && tail < sql + sn) {
        sqlite3_stmt *rest;
        if (!prepare(db, tail, (size_t)(sql + sn - tail), &rest, e)) {
            sqlite3_finalize(*st);
            return false;
        }
        if (rest) {
            sqlite3_finalize(rest);
            sqlite3_finalize(*st);
            return fail(e, "Multiple statements provided");
        }
    }
    return true;
}

static void bind(sqlite3_stmt *st, int i, const sval *v)
{
    switch (v->k) {
    case SV_NULL: sqlite3_bind_null(st, i); break;
    case SV_INT: sqlite3_bind_int64(st, i, v->i); break;
    case SV_REAL: sqlite3_bind_double(st, i, v->r); break;
    case SV_TEXT: sqlite3_bind_text64(st, i, v->p, v->n, SQLITE_TRANSIENT, SQLITE_UTF8); break;
    case SV_BLOB: sqlite3_bind_blob64(st, i, v->p ? v->p : "", v->n, SQLITE_TRANSIENT); break;
    }
}

/* `Connection::execute` : prépare, lie, exécute ; nombre de lignes changées. */
static bool execute(sqlite3 *db, const char *sql, size_t sn, const sval *vals, int nv, int *changes, ge_ds *e)
{
    sqlite3_stmt *st;
    if (!prepare(db, sql, sn, &st, e)) return false;
    for (int i = 0; i < nv; i++) bind(st, i + 1, &vals[i]);
    int rc = sqlite3_step(st);
    bool ok = true;
    if (rc == SQLITE_ROW)
        ok = fail(e, "Execute returned results - did you mean to call query?");
    else if (rc != SQLITE_DONE)
        ok = sq_err(db, rc, e);
    if (ok && changes) *changes = (int)sqlite3_changes64(db);
    sqlite3_finalize(st);
    return ok;
}

static bool exec_c(sqlite3 *db, const char *sql, ge_ds *e) { return execute(db, sql, strlen(sql), nullptr, 0, nullptr, e); }

/* `execute_batch`. */
static bool execute_batch(sqlite3 *db, const char *sql, size_t sn, ge_ds *e)
{
    const char *p = sql, *end = sql + sn;
    while (p < end) {
        sqlite3_stmt *st;
        const char *tail;
        int rc = sqlite3_prepare_v3(db, p, (int)(end - p), 0, &st, &tail);
        if (rc != SQLITE_OK) return sq_prep_err(db, rc, p, (size_t)(end - p), e);
        if (st) {
            rc = sqlite3_step(st);
            if (rc != SQLITE_ROW && rc != SQLITE_DONE) {
                sq_err(db, rc, e);
                sqlite3_finalize(st);
                return false;
            }
            sqlite3_finalize(st);
        }
        if (!tail || tail <= p || tail >= end) break;
        p = tail;
    }
    return true;
}

/* `query_row(...).optional()` d'une colonne texte : *found faux si aucune ligne. */
static bool query_text(sqlite3 *db, const char *sql, const sval *vals, int nv, bool *found, ge_ds *out, ge_ds *e)
{
    sqlite3_stmt *st;
    if (!prepare(db, sql, strlen(sql), &st, e)) return false;
    for (int i = 0; i < nv; i++) bind(st, i + 1, &vals[i]);
    int rc = sqlite3_step(st);
    bool ok = true;
    *found = false;
    if (rc == SQLITE_ROW) {
        *found = true;
        int t = sqlite3_column_type(st, 0);
        if (t == SQLITE_TEXT) {
            const unsigned char *s = sqlite3_column_text(st, 0);
            ge_ds_catn(out, (const char *)s, (size_t)sqlite3_column_bytes(st, 0));
        } else {
            /* FromSql de String sur autre chose qu'un texte */
            static const char *const TN[] = {"", "Integer", "Real", "Text", "Blob", "Null"};
            ge_ds_cat(e, "Invalid column type ");
            ge_ds_cat(e, TN[t]);
            ge_ds_cat(e, " at index: 0, name: ");
            ge_ds_cat(e, sqlite3_column_name(st, 0));
            ok = false;
        }
    } else if (rc != SQLITE_DONE)
        ok = sq_err(db, rc, e);
    sqlite3_finalize(st);
    return ok;
}

static bool query_i64(sqlite3 *db, const char *sql, size_t sn, int64_t *out, ge_ds *e)
{
    sqlite3_stmt *st;
    if (!prepare(db, sql, sn, &st, e)) return false;
    int rc = sqlite3_step(st);
    bool ok = true;
    if (rc == SQLITE_ROW) {
        int t = sqlite3_column_type(st, 0);
        if (t == SQLITE_INTEGER)
            *out = sqlite3_column_int64(st, 0);
        else {
            static const char *const TN[] = {"", "Integer", "Real", "Text", "Blob", "Null"};
            ge_ds_cat(e, "Invalid column type ");
            ge_ds_cat(e, TN[t]);
            ge_ds_cat(e, " at index: 0, name: ");
            ge_ds_cat(e, sqlite3_column_name(st, 0));
            ok = false;
        }
    } else if (rc == SQLITE_DONE)
        ok = fail(e, "Query returned no rows");
    else
        ok = sq_err(db, rc, e);
    sqlite3_finalize(st);
    return ok;
}

/* Transaction (`transaction()` / `savepoint()`) : abandon à la sortie sans validation. */
static bool begin(sqlite3 *db, ge_ds *e) { return exec_c(db, "BEGIN DEFERRED", e); }
static bool commit(sqlite3 *db, ge_ds *e) { return exec_c(db, "COMMIT", e); }
static void rollback(sqlite3 *db)
{
    ge_ds t = {0};
    (void)exec_c(db, "ROLLBACK", &t);
    ge_ds_free(&t);
}
static bool sp_begin(sqlite3 *db, ge_ds *e) { return exec_c(db, "SAVEPOINT _rusqlite_sp_0", e); }
static bool sp_commit(sqlite3 *db, ge_ds *e) { return exec_c(db, "RELEASE _rusqlite_sp_0", e); }
static void sp_rollback(sqlite3 *db)
{
    ge_ds t = {0};
    (void)exec_c(db, "ROLLBACK TO _rusqlite_sp_0", &t);
    (void)exec_c(db, "RELEASE _rusqlite_sp_0", &t);
    ge_ds_free(&t);
}

/* ---- Constantes du GeoPackage ---------------------------------------------------------------- */
#define SRS 9782
#define SRS_WKT                                                                                                        \
    "GEOGCS[\"RGF93 v2b\",DATUM[\"Reseau_Geodesique_Francais_1993_v2b\",SPHEROID[\"GRS "                              \
    "1980\",6378137,298.257222101,AUTHORITY[\"EPSG\",\"7019\"]],AUTHORITY[\"EPSG\",\"1313\"]],PRIMEM[\"Greenwich\",0," \
    "AUTHORITY[\"EPSG\",\"8901\"]],UNIT[\"degree\",0.0174532925199433,AUTHORITY[\"EPSG\",\"9122\"]],AUTHORITY["        \
    "\"EPSG\",\"9782\"]]"
#define WGS84_WKT                                                                                                      \
    "GEOGCS[\"WGS 84\",DATUM[\"WGS_1984\",SPHEROID[\"WGS "                                                            \
    "84\",6378137,298.257223563,AUTHORITY[\"EPSG\",\"7030\"]],AUTHORITY[\"EPSG\",\"6326\"]],PRIMEM[\"Greenwich\",0,"   \
    "AUTHORITY[\"EPSG\",\"8901\"]],UNIT[\"degree\",0.0174532925199433,AUTHORITY[\"EPSG\",\"9122\"]],AUTHORITY["        \
    "\"EPSG\",\"4326\"]]"

/* Texte exact de `execute_batch(&format!(…))` (retraits compris : sqlite_master les garde). */
static const char CREATION[] =
    "PRAGMA application_id = 1196444487; PRAGMA user_version = 10400;\n"
    "                 CREATE TABLE gpkg_spatial_ref_sys (srs_name TEXT NOT NULL, srs_id INTEGER PRIMARY KEY,\n"
    "                   organization TEXT NOT NULL, organization_coordsys_id INTEGER NOT NULL,\n"
    "                   definition TEXT NOT NULL, description TEXT);\n"
    "                 CREATE TABLE gpkg_contents (table_name TEXT NOT NULL PRIMARY KEY, data_type TEXT NOT NULL,\n"
    "                   identifier TEXT UNIQUE, description TEXT DEFAULT '',\n"
    "                   last_change DATETIME NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),\n"
    "                   min_x DOUBLE, min_y DOUBLE, max_x DOUBLE, max_y DOUBLE,\n"
    "                   srs_id INTEGER, CONSTRAINT fk_gc_r_srs_id FOREIGN KEY (srs_id) REFERENCES "
    "gpkg_spatial_ref_sys(srs_id));\n"
    "                 CREATE TABLE gpkg_geometry_columns (table_name TEXT NOT NULL, column_name TEXT NOT NULL,\n"
    "                   geometry_type_name TEXT NOT NULL, srs_id INTEGER NOT NULL, z TINYINT NOT NULL, m TINYINT NOT "
    "NULL,\n"
    "                   CONSTRAINT pk_geom_cols PRIMARY KEY (table_name, column_name),\n"
    "                   CONSTRAINT fk_gc_tn FOREIGN KEY (table_name) REFERENCES gpkg_contents(table_name),\n"
    "                   CONSTRAINT fk_gc_srs FOREIGN KEY (srs_id) REFERENCES gpkg_spatial_ref_sys (srs_id));\n"
    "                 INSERT INTO gpkg_spatial_ref_sys VALUES\n"
    "                   ('Undefined cartesian SRS', -1, 'NONE', -1, 'undefined', 'undefined cartesian coordinate "
    "reference system'),\n"
    "                   ('Undefined geographic SRS', 0, 'NONE', 0, 'undefined', 'undefined geographic coordinate "
    "reference system'),\n"
    "                   ('WGS 84 geodetic', 4326, 'EPSG', 4326, '" WGS84_WKT
    "', 'longitude/latitude coordinates in decimal degrees on the WGS 84 spheroid'),\n"
    "                   ('RGF93 v2b', 9782, 'EPSG', 9782, '" SRS_WKT
    "', 'RGF93 v2b (ETRF2000), repère des bases Centipède et RTK Community');\n"
    "                 CREATE TABLE releve_couches (nom TEXT PRIMARY KEY, definition TEXT NOT NULL, cree TEXT NOT "
    "NULL);\n"
    "                 CREATE TABLE releve_sommets (couche TEXT NOT NULL, fid INTEGER NOT NULL, ordre INTEGER NOT NULL,\n"
    "                   lat REAL, lon REAL, h_ellipsoide_m REAL, e_l93 REAL, n_l93 REAL, altitude_m REAL,\n"
    "                   qualite TEXT, epoques INTEGER, sigma_plan_m REAL, sigma_haut_m REAL, age_corrections_max_s "
    "REAL,\n"
    "                   PRIMARY KEY (couche, fid, ordre));";

static const char PHOTOS[] = "CREATE TABLE IF NOT EXISTS releve_photos (\n"
                             "               couche TEXT NOT NULL, fid INTEGER NOT NULL, champ TEXT NOT NULL,\n"
                             "               nom TEXT NOT NULL, contenu BLOB NOT NULL,\n"
                             "               PRIMARY KEY (couche, fid, champ))";

/* `maintenant()` : horodatage UTC au millième. */
static sval maintenant(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    struct tm tm;
    gmtime_r(&ts.tv_sec, &tm);
    char b[128];
    snprintf(b, sizeof b, "%04d-%02d-%02dT%02d:%02d:%02d.%03ldZ", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
             tm.tm_hour, tm.tm_min, tm.tm_sec, (long)(ts.tv_nsec / 1000000) % 1000);
    return sv_text(b, strlen(b));
}

/* ---- Géométries ---------------------------------------------------------------------------- */
static void le32(ge_ds *d, uint32_t v)
{
    for (int i = 0; i < 4; i++) ge_ds_ch(d, (char)(v >> (8 * i)));
}

static void le64f(ge_ds *d, double f)
{
    uint64_t u;
    memcpy(&u, &f, 8);
    for (int i = 0; i < 8; i++) ge_ds_ch(d, (char)(u >> (8 * i)));
}

typedef struct {
    double lon, lat;
} xy;

static void gpkg_geom(ge_ds *g, rl_geometrie geom, const xy *pts, size_t n, const double *env)
{
    ge_ds_cat(g, "GP");
    ge_ds_ch(g, 0);
    ge_ds_ch(g, env ? 0x03 : 0x01);
    le32(g, SRS);
    if (env)
        for (int i = 0; i < 4; i++) le64f(g, env[i]);
    ge_ds_ch(g, 1);
    switch (geom) {
    case RL_POINT:
        le32(g, 1);
        le64f(g, pts[0].lon);
        le64f(g, pts[0].lat);
        break;
    case RL_LIGNE:
        le32(g, 2);
        le32(g, (uint32_t)n);
        for (size_t i = 0; i < n; i++) {
            le64f(g, pts[i].lon);
            le64f(g, pts[i].lat);
        }
        break;
    case RL_SURFACE:
        le32(g, 3);
        le32(g, 1);
        le32(g, (uint32_t)n + 1);
        for (size_t i = 0; i <= n; i++) {
            le64f(g, pts[i % n].lon);
            le64f(g, pts[i % n].lat);
        }
        break;
    }
}

static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static double rdf(const uint8_t *p)
{
    uint64_t u = 0;
    for (int i = 7; i >= 0; i--) u = u << 8 | p[i];
    double f;
    memcpy(&f, &u, 8);
    return f;
}

/* `lire_geom` : coordonnées (lon, lat). */
static bool lire_geom(const uint8_t *b, size_t n, xy **out, size_t *np, ge_ds *e)
{
    if (n < 8 || b[0] != 'G' || b[1] != 'P') return fail(e, "géométrie GeoPackage attendue");
    size_t env;
    switch ((b[3] >> 1) & 0x07) {
    case 0: env = 0; break;
    case 1: env = 32; break;
    case 2:
    case 3: env = 48; break;
    case 4: env = 64; break;
    default: return fail(e, "enveloppe inconnue");
    }
    if (8 + env > n) {
        /* Écart voulu (sécurité) : le Rust panique ici (`&b[8 + env..]`, défaut 17). */
        rl_couches_securite = true;
        return fail(e, "géométrie GeoPackage refusée : plus courte que son enveloppe");
    }
    const uint8_t *w = b + 8 + env;
    size_t wn = n - 8 - env;
    if (wn < 1 || w[0] != 1) return fail(e, "WKB petit-boutiste attendu");
#define U(o, dst)                                                                                                      \
    do {                                                                                                               \
        if ((o) + 4 > wn) return fail(e, "WKB tronqué");                                                              \
        dst = rd32(w + (o));                                                                                           \
    } while (0)
    uint32_t t, cnt;
    size_t off;
    U(1, t);
    if (t == 1) {
        cnt = 1;
        off = 5;
    } else if (t == 2) {
        U(5, cnt);
        off = 9;
    } else if (t == 3) {
        U(9, cnt);
        off = 13;
    } else {
        ge_ds_cat(e, "type WKB ");
        ge_ds_uint(e, t, 0, false);
        ge_ds_cat(e, " non pris en charge");
        return false;
    }
#undef U
    /* Tous les points dans le WKB, sinon « WKB tronqué » au premier qui manque (même message). */
    if (cnt > (wn > off ? wn - off : 0) / 16) return fail(e, "WKB tronqué");
    xy *p = rv_xmalloc((cnt ? cnt : 1) * sizeof *p);
    for (size_t i = 0; i < cnt; i++) {
        size_t o = off + 16 * i;
        if (o + 16 > wn) {
            free(p);
            return fail(e, "WKB tronqué");
        }
        p[i].lon = rdf(w + o);
        p[i].lat = rdf(w + o + 8);
    }
    if (t == 3 && cnt > 0) cnt--;
    *out = p;
    *np = cnt;
    return true;
}

/* `mesures` : longueur (m) et surface (m²) dans le plan Lambert-93 corrigé de l'échelle. */
static void mesures(rl_geometrie g, const xy *pts, size_t n, bool *has_l, double *l, bool *has_a, double *a)
{
    *has_l = *has_a = false;
    if (g == RL_POINT) return;
    rl_plan *pl = rv_xmalloc(n * sizeof *pl);
    double k = -0.0;
    for (size_t i = 0; i < n; i++) {
        pl[i] = rl_projection_forward(RL_L93, pts[i].lat, pts[i].lon);
        k += pl[i].k;
    }
    k /= (double)n;
    bool ferme = g == RL_SURFACE;
    size_t segs = ferme ? n : n - 1;
    double s = -0.0;
    for (size_t i = 0; i < segs; i++) {
        rl_plan p = pl[i], q = pl[(i + 1) % n];
        s += hypot(q.e - p.e, q.n - p.n);
    }
    *l = s / k;
    *has_l = true;
    if (ferme) {
        double t = -0.0;
        for (size_t i = 0; i < n; i++) {
            rl_plan p = pl[i], q = pl[(i + 1) % n];
            t += p.e * q.n - q.e * p.n;
        }
        *a = fabs(t) / 2.0 / (k * k);
        *has_a = true;
    }
    free(pl);
}

static double pow10i(int d)
{
    double m = 1.0;
    for (int i = 0; i < d; i++) m *= 10.0;
    return m;
}

/* `r(v, d)` */
static sval r_opt(bool has, double x, int d)
{
    if (!has) return sv_null();
    double m = pow10i(d);
    return sv_real(round(x * m) / m);
}

/* ---- Fichiers ---------------------------------------------------------------------------------- */
/* `Path::exists` */
static bool path_exists(const char *p, size_t n)
{
    if (memchr(p, 0, n)) return false;
    struct stat sb;
    return stat(p, &sb) == 0;
}

static void io_error(ge_ds *e, int err)
{
    ge_ds_cat(e, strerror(err));
    ge_ds_cat(e, " (os error ");
    ge_ds_int(e, err, 0, false);
    ge_ds_ch(e, ')');
}

/* `lire_prefixe` : au plus n octets (un seul read). */
static bool lire_prefixe(const char *chemin, size_t cn, size_t n, uint8_t *buf, size_t *lu, ge_ds *e)
{
    int fd = open(chemin, O_RDONLY | O_CLOEXEC);
    ssize_t k = -1;
    int er = 0;
    if (fd >= 0) {
        do
            k = read(fd, buf, n);
        while (k < 0 && errno == EINTR);
        er = errno;
        close(fd);
    } else
        er = errno;
    if (k < 0) {
        ge_ds_catn(e, chemin, cn);
        ge_ds_cat(e, " : en-tête illisible, ouverture refusée: ");
        io_error(e, er);
        return false;
    }
    *lu = (size_t)k;
    return true;
}

static bool refus(ge_ds *e, const char *chemin, size_t cn, const char *msg)
{
    ge_ds_catn(e, chemin, cn);
    ge_ds_cat(e, msg);
    return false;
}

static bool verifier_avant_ouverture(const char *chemin, size_t cn, ge_ds *e)
{
    if (!path_exists(chemin, cn)) return true;
    uint8_t h[100];
    size_t lu;
    if (!lire_prefixe(chemin, cn, 100, h, &lu, e)) return false;
    if (lu < 100) return refus(e, chemin, cn, " : en-tête illisible, ouverture refusée");
    if (memcmp(h, "SQLite format 3\0", 16) != 0) return refus(e, chemin, cn, " : signature SQLite absente, ouverture refusée");
    uint32_t id = (uint32_t)h[68] << 24 | (uint32_t)h[69] << 16 | (uint32_t)h[70] << 8 | h[71];
    if (id != 0x47504B47u)
        return refus(e, chemin, cn, " : identifiant d'application GeoPackage absent, ouverture refusée");
    ge_ds wal = {0};
    ge_ds_catn(&wal, chemin, cn);
    ge_ds_cat(&wal, "-wal");
    bool ok = true;
    if (path_exists(wal.s, wal.len)) {
        uint8_t w[32];
        size_t wl;
        if (!lire_prefixe(wal.s, wal.len, 32, w, &wl, e))
            ok = false;
        else if (wl == 0)
            ok = true;
        else if (wl < 12)
            ok = refus(e, chemin, cn, " : en-tête du fichier -wal illisible, ouverture refusée");
        else {
            uint32_t pw = (uint32_t)w[8] << 24 | (uint32_t)w[9] << 16 | (uint32_t)w[10] << 8 | w[11];
            uint32_t brute = (uint32_t)h[16] << 8 | h[17], pb;
            bool pbok = true;
            if (brute == 1)
                pb = 65536;
            else if (brute >= 512 && brute <= 32768 && (brute & (brute - 1)) == 0)
                pb = brute;
            else {
                pb = 0;
                pbok = false;
            }
            if (!pbok) {
                ge_ds_catn(e, chemin, cn);
                ge_ds_cat(e, " : en-tête illisible, ouverture refusée: en-tête illisible");
                ok = false;
            } else if (pw != pb) {
                ge_ds_catn(e, chemin, cn);
                ge_ds_cat(e, " : la taille de page du fichier -wal (");
                ge_ds_uint(e, pw, 0, false);
                ge_ds_cat(e, ") diffère de celle de la base (");
                ge_ds_uint(e, pb, 0, false);
                ge_ds_cat(e, "), ouverture refusée");
                ok = false;
            }
        }
    }
    ge_ds_free(&wal);
    return ok;
}

/* ---- Projet ---------------------------------------------------------------------------------- */
void rl_projet_free(rl_projet *p)
{
    if (!p) return;
    sqlite3_close(p->db);
    free(p->chemin);
    free(p);
}

static bool projet_sur(sqlite3 *db, ge_ds *e);

bool rl_projet_ouvrir(const char *chemin, size_t cn, rl_projet **out, ge_ds *e)
{
    if (!verifier_avant_ouverture(chemin, cn, e)) return false;
    bool neuf = !path_exists(chemin, cn);
    const char *nul = memchr(chemin, 0, cn);
    if (nul) {
        ge_ds_cat(e, "ouverture de ");
        ge_ds_catn(e, chemin, cn);
        /* NulError, puis sa source (la même) */
        for (int k = 0; k < 2; k++) {
            ge_ds_cat(e, ": nul byte found in provided data at position: ");
            ge_ds_uint(e, (uint64_t)(nul - chemin), 0, false);
        }
        return false;
    }
    sqlite3 *db = nullptr;
    int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_NOMUTEX | SQLITE_OPEN_URI | SQLITE_OPEN_EXRESCODE;
    int rc = sqlite3_open_v2(chemin, &db, flags, nullptr);
    if (rc != SQLITE_OK) {
        ge_ds m = {0};
        if (!db)
            ge_ds_catn(&m, chemin, cn); /* err!(r, "{}", chemin) */
        else {
            sq_msg(db, rc, &m);
            if ((rc & 0xff) == SQLITE_CANTOPEN) {
                ge_ds_cat(&m, ": ");
                ge_ds_catn(&m, chemin, cn);
            }
            sqlite3_close(db);
        }
        sq_source(rc, &m);
        ge_ds_cat(e, "ouverture de ");
        ge_ds_catn(e, chemin, cn);
        ge_ds_cat(e, ": ");
        ge_ds_catn(e, m.s ? m.s : "", m.len);
        ge_ds_free(&m);
        return false;
    }
    rc = sqlite3_busy_timeout(db, 5000);
    if (rc != SQLITE_OK) {
        ge_ds_cat(e, "ouverture de ");
        ge_ds_catn(e, chemin, cn);
        ge_ds_cat(e, ": ");
        sq_err(db, rc, e);
        sqlite3_close(db);
        return false;
    }
    if (neuf) {
        if (!execute_batch(db, CREATION, sizeof CREATION - 1, e)) {
            sqlite3_close(db);
            return ctx(e, "création du GeoPackage");
        }
    } else {
        int64_t id;
        if (!query_i64(db, "PRAGMA application_id", 21, &id, e)) {
            sqlite3_close(db);
            return false;
        }
        bool found;
        ge_ds name = {0};
        if (!query_text(db, "SELECT name FROM sqlite_master WHERE name = 'releve_couches'", nullptr, 0, &found, &name, e)) {
            ge_ds_free(&name);
            sqlite3_close(db);
            return false;
        }
        ge_ds_free(&name);
        if (id != 1196444487 || !found) {
            sqlite3_close(db);
            ge_ds_catn(e, chemin, cn);
            ge_ds_cat(e, " n'est pas un projet de relevé (GeoPackage de Rover de RTK Community)");
            return false;
        }
        ge_ds m = {0};
        if (!projet_sur(db, &m)) {
            sqlite3_close(db);
            ge_ds_cat(e, "ouverture de ");
            ge_ds_catn(e, chemin, cn);
            ge_ds_cat(e, " : ");
            ge_ds_catn(e, m.s ? m.s : "", m.len);
            ge_ds_free(&m);
            return false;
        }
        ge_ds_free(&m);
    }
    if (!execute_batch(db, PHOTOS, sizeof PHOTOS - 1, e)) {
        sqlite3_close(db);
        return ctx(e, "table des photos");
    }
    rl_projet *p = rv_xmalloc(sizeof *p);
    p->db = db;
    p->chemin = rv_xstrndup(chemin, cn);
    p->chemin_n = cn;
    *out = p;
    return true;
}

/* ---- Écart voulu (sécurité) : noms de couches lus dans le fichier -----------------------------
 * Le Rust met tel quel dans le SQL et dans le chemin des photos le nom lu dans `releve_couches`
 * (défaut 17). Ici, un nom lu n'est accepté que s'il suit la règle de création (minuscules,
 * chiffres, _, une lettre en tête, 40 au plus, hors préfixes réservés : donc ni /, ni \, ni ..,
 * ni guillemet, ni point-virgule, ni caractère de contrôle) et s'il est inscrit comme table
 * d'objets dans `gpkg_contents` (requête préparée). Sinon : refus, `rl_couches_securite`. */
static bool nom_sur(const char *p, size_t n)
{
    return nom_valide(p, n) && !starts(p, n, "gpkg_") && !starts(p, n, "rtree_") && !starts(p, n, "releve_") &&
           !starts(p, n, "sqlite_");
}

static bool dans_contents(sqlite3 *db, const char *p, size_t n, bool *found, ge_ds *e)
{
    sval k = sv_text(p, n);
    ge_ds t = {0};
    bool ok = query_text(db, "SELECT table_name FROM gpkg_contents WHERE table_name = ?1 AND data_type = 'features'",
                         &k, 1, found, &t, e);
    sv_free(&k);
    ge_ds_free(&t);
    return ok;
}

/* Vrai si le nom est sûr ; faux avec e rempli (refus ou erreur SQLite). */
static bool couche_sure(sqlite3 *db, const char *p, size_t n, ge_ds *e)
{
    bool found = false;
    if (nom_sur(p, n)) {
        ge_ds tmp = {0};
        bool ok = dans_contents(db, p, n, &found, &tmp);
        ge_ds_free(&tmp);
        if (!ok) found = false;
    }
    if (found) return true;
    rl_couches_securite = true;
    ge_ds_cat(e, "couche « ");
    ge_ds_catn(e, p, n);
    ge_ds_cat(e, " » refusée : nom hors de la règle GeoPackage (minuscules, chiffres, _) ou absent de gpkg_contents");
    return false;
}

/* À l'ouverture d'un projet existant : toutes les couches inscrites (colonne nom et nom de la
 * définition quand elle se lit) doivent être sûres, sinon le projet n'est pas ouvert. */
static bool projet_sur(sqlite3 *db, ge_ds *e)
{
    sqlite3_stmt *st;
    const char *sql = "SELECT nom, definition FROM releve_couches";
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) return true; /* l'erreur viendra de la liste */
    bool ok = true;
    while (ok && sqlite3_step(st) == SQLITE_ROW) {
        if (sqlite3_column_type(st, 0) != SQLITE_TEXT) {
            ok = couche_sure(db, "", 0, e);
            break;
        }
        const char *n = (const char *)sqlite3_column_text(st, 0);
        size_t nn = (size_t)sqlite3_column_bytes(st, 0);
        if (!couche_sure(db, n, nn, e)) {
            ok = false;
            break;
        }
        if (sqlite3_column_type(st, 1) == SQLITE_TEXT) {
            rj v;
            ge_ds tmp = {0};
            if (rj_parse((const char *)sqlite3_column_text(st, 1), (size_t)sqlite3_column_bytes(st, 1), &v, &tmp)) {
                rl_couche c;
                if (rl_couche_from_json(&v, &c, &tmp)) {
                    ok = couche_sure(db, c.nom.p, c.nom.n, e);
                    rl_couche_free(&c);
                }
                rj_free(&v);
            }
            ge_ds_free(&tmp);
        }
    }
    sqlite3_finalize(st);
    return ok;
}

/* `couche(nom)` : définition lue dans releve_couches. */
static bool couche_de(rl_projet *p, const char *nom, size_t nn, rl_couche *c, ge_ds *e)
{
    sval k = sv_text(nom, nn);
    ge_ds def = {0};
    bool found;
    bool ok = query_text(p->db, "SELECT definition FROM releve_couches WHERE nom = ?1", &k, 1, &found, &def, e);
    sv_free(&k);
    if (ok && !found) {
        ge_ds_cat(e, "couche « ");
        ge_ds_catn(e, nom, nn);
        ge_ds_cat(e, " » inconnue");
        ok = false;
    }
    if (ok) {
        rj v;
        if (!rj_parse(def.s ? def.s : "", def.len, &v, e))
            ok = false;
        else {
            ok = rl_couche_from_json(&v, c, e);
            rj_free(&v);
            if (ok && (!couche_sure(p->db, nom, nn, e) || !couche_sure(p->db, c->nom.p, c->nom.n, e))) {
                rl_couche_free(c);
                ok = false;
            }
        }
    }
    ge_ds_free(&def);
    return ok;
}

/* Identifiant SQL entre guillemets, guillemets internes doublés. Les noms qui arrivent ici ont
 * déjà passé `couche_sure` ; l'échappement est une seconde barrière. */
static void quoted(ge_ds *d, const char *p, size_t n)
{
    ge_ds_ch(d, '"');
    for (size_t i = 0; i < n; i++) {
        if (p[i] == '"') ge_ds_ch(d, '"');
        ge_ds_ch(d, p[i]);
    }
    ge_ds_ch(d, '"');
}

bool rl_projet_couches(rl_projet *p, rj *out, ge_ds *e)
{
    sqlite3_stmt *st;
    const char *sql = "SELECT definition FROM releve_couches ORDER BY cree";
    if (!prepare(p->db, sql, strlen(sql), &st, e)) return false;
    ge_ds *defs = nullptr;
    size_t nd = 0;
    int rc;
    bool ok = true;
    while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
        defs = rv_xrealloc(defs, (nd + 1) * sizeof *defs);
        defs[nd] = (ge_ds){0};
        if (sqlite3_column_type(st, 0) == SQLITE_TEXT)
            ge_ds_catn(&defs[nd], (const char *)sqlite3_column_text(st, 0), (size_t)sqlite3_column_bytes(st, 0));
        nd++;
    }
    if (rc != SQLITE_DONE) ok = sq_err(p->db, rc, e);
    sqlite3_finalize(st);
    rj a = rj_arr();
    for (size_t i = 0; ok && i < nd; i++) {
        rj v;
        if (!rj_parse(defs[i].s ? defs[i].s : "", defs[i].len, &v, e)) {
            ok = false;
            break;
        }
        rl_couche c;
        ok = rl_couche_from_json(&v, &c, e);
        rj_free(&v);
        if (!ok) break;
        if (!couche_sure(p->db, c.nom.p, c.nom.n, e)) {
            rl_couche_free(&c);
            ok = false;
            break;
        }
        ge_ds q = {0};
        ge_ds_cat(&q, "SELECT count(*) FROM ");
        quoted(&q, c.nom.p, c.nom.n);
        int64_t cnt;
        ok = query_i64(p->db, q.s, q.len, &cnt, e);
        ge_ds_free(&q);
        if (ok) {
            rj o = couche_to_value(&c);
            rj_set(&o, "objets", rj_i64(cnt));
            rj_push(&a, o);
        }
        rl_couche_free(&c);
    }
    for (size_t i = 0; i < nd; i++) ge_ds_free(&defs[i]);
    free(defs);
    if (!ok) {
        rj_free(&a);
        return false;
    }
    *out = a;
    return true;
}

static const char *const SQL_TYPES[] = {"TEXT", "REAL", "INTEGER", "TEXT", "BOOLEAN", "DATE", "TEXT"};
static const char *const GPKG_TYPES[] = {"POINT", "LINESTRING", "POLYGON"};

bool rl_projet_creer(rl_projet *p, const rl_couche *c, ge_ds *e)
{
    if (!valider(c, e)) return false;
    if (!begin(p->db, e)) return false;
    sval k = sv_text(c->nom.p, c->nom.n);
    ge_ds tmp = {0};
    bool found;
    bool ok = query_text(p->db, "SELECT name FROM sqlite_master WHERE lower(name) = ?1", &k, 1, &found, &tmp, e);
    ge_ds_free(&tmp);
    if (ok && found) {
        ge_ds_cat(e, "la couche « ");
        ge_ds_catn(e, c->nom.p, c->nom.n);
        ge_ds_cat(e, " » existe déjà");
        ok = false;
    }
    if (ok) {
        ge_ds q = {0};
        ge_ds_cat(&q, "CREATE TABLE ");
        quoted(&q, c->nom.p, c->nom.n);
        ge_ds_cat(&q, " (fid INTEGER PRIMARY KEY AUTOINCREMENT NOT NULL, geom BLOB");
        for (size_t i = 0; i < c->n_champs; i++) {
            ge_ds_cat(&q, ", ");
            quoted(&q, c->champs[i].nom.p, c->champs[i].nom.n);
            ge_ds_ch(&q, ' ');
            ge_ds_cat(&q, SQL_TYPES[c->champs[i].type]);
        }
        for (size_t i = 0; i < N_QUALITE; i++) {
            ge_ds_cat(&q, ", \"");
            ge_ds_cat(&q, QUALITE[i][0]);
            ge_ds_cat(&q, "\" ");
            ge_ds_cat(&q, QUALITE[i][1]);
        }
        ge_ds_cat(&q, ");");
        ok = execute_batch(p->db, q.s, q.len, e);
        ge_ds_free(&q);
    }
    if (ok) {
        sval v[4] = {sv_text(c->nom.p, c->nom.n), c->has_titre ? sv_text(c->titre.p, c->titre.n) : sv_text("", 0),
                     maintenant(), sv_int(SRS)};
        const char *sql = "INSERT INTO gpkg_contents (table_name, data_type, identifier, description, last_change, srs_id)\n"
                          "             VALUES (?1, 'features', ?1, ?2, ?3, ?4)";
        ok = execute(p->db, sql, strlen(sql), v, 4, nullptr, e);
        for (int i = 0; i < 4; i++) sv_free(&v[i]);
    }
    if (ok) {
        sval v[3] = {sv_text(c->nom.p, c->nom.n), sv_text(GPKG_TYPES[c->geometrie], strlen(GPKG_TYPES[c->geometrie])),
                     sv_int(SRS)};
        const char *sql = "INSERT INTO gpkg_geometry_columns VALUES (?1, 'geom', ?2, ?3, 0, 0)";
        ok = execute(p->db, sql, strlen(sql), v, 3, nullptr, e);
        for (int i = 0; i < 3; i++) sv_free(&v[i]);
    }
    if (ok) {
        ge_ds d = {0};
        couche_to_string(&d, c);
        sval v[3] = {sv_text(c->nom.p, c->nom.n), sv_text_ds(&d), maintenant()};
        const char *sql = "INSERT INTO releve_couches VALUES (?1, ?2, ?3)";
        ok = execute(p->db, sql, strlen(sql), v, 3, nullptr, e);
        for (int i = 0; i < 3; i++) sv_free(&v[i]);
    }
    if (ok) ok = commit(p->db, e);
    if (!ok) rollback(p->db);
    sv_free(&k);
    return ok;
}

/* ---- base64 et noms de photos ---------------------------------------------------------------- */
static void b64_encode(ge_ds *d, const uint8_t *p, size_t n)
{
    static const char A[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (size_t i = 0; i < n; i += 3) {
        uint32_t b0 = p[i], b1 = i + 1 < n ? p[i + 1] : 0, b2 = i + 2 < n ? p[i + 2] : 0;
        uint32_t v = b0 << 16 | b1 << 8 | b2;
        ge_ds_ch(d, A[(v >> 18) & 63]);
        ge_ds_ch(d, A[(v >> 12) & 63]);
        ge_ds_ch(d, i + 1 < n ? A[(v >> 6) & 63] : '=');
        ge_ds_ch(d, i + 2 < n ? A[v & 63] : '=');
    }
}

static int b64v(uint8_t c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static bool b64_decode(const char *s, size_t n, ge_ds *out, ge_ds *e)
{
    ge_ds b = {0};
    for (size_t i = 0; i < n; i++) {
        uint8_t c = (uint8_t)s[i];
        if (!(c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == 0x0c)) ge_ds_ch(&b, (char)c);
    }
    if (b.len == 0 || b.len % 4) {
        ge_ds_free(&b);
        return fail(e, "base64 incomplet");
    }
    const uint8_t *q = (const uint8_t *)b.s;
    for (size_t i = 0; i < b.len; i += 4) {
        int a = b64v(q[i]), bb = a < 0 ? -1 : b64v(q[i + 1]);
        bool cpad = q[i + 2] == '=', dpad = q[i + 3] == '=';
        int c = 0, d = 0;
        if (a >= 0 && bb >= 0) {
            c = cpad ? 0 : b64v(q[i + 2]);
            d = (c < 0 || dpad) ? 0 : b64v(q[i + 3]);
        }
        if (a < 0 || bb < 0 || c < 0 || d < 0) {
            ge_ds_free(&b);
            return fail(e, "caractère base64 inattendu");
        }
        uint32_t v = (uint32_t)a << 18 | (uint32_t)bb << 12 | (uint32_t)c << 6 | (uint32_t)d;
        ge_ds_ch(out, (char)(v >> 16));
        if (!cpad) ge_ds_ch(out, (char)(v >> 8));
        if (!dpad) ge_ds_ch(out, (char)v);
    }
    ge_ds_free(&b);
    return true;
}

/* `nom_photo` : 40 caractères au plus, autres que [A-Za-z0-9._-] remplacés par « _ ». */
static void nom_photo(ge_ds *d, const char *s, size_t n)
{
    size_t from = d->len, chars = 0;
    for (size_t i = 0; i < n && chars < 40;) {
        uint32_t cp;
        size_t w = gc_utf8_decode((const uint8_t *)s + i, n - i, &cp);
        if (w == 0) w = 1;
        char c = s[i];
        if (w == 1 && ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' ||
                       c == '-' || c == '_'))
            ge_ds_ch(d, c);
        else
            ge_ds_ch(d, '_');
        i += w;
        chars++;
    }
    if (d->len == from || d->s[from] == '.') {
        d->len = from;
        if (d->s) d->s[from] = 0;
        ge_ds_cat(d, "photo.bin");
    }
}

/* ---- ajouter --------------------------------------------------------------------------------- */
static int rang_qualite(const char *q, size_t n)
{
    if (str_eq(q, n, "fixed", 5)) return 5;
    if (str_eq(q, n, "float", 5)) return 4;
    if (str_eq(q, n, "dgnss", 5)) return 3;
    if (str_eq(q, n, "autonomous", 10)) return 2;
    return 1;
}

typedef struct {
    rl_str champ, nom;
    ge_ds octets;
} photo_t;

/* `Path::parent` (None pour « » et « / »). */
static bool path_parent(const char *p, size_t n, size_t *pn)
{
    while (n > 1 && p[n - 1] == '/') n--;
    if (n == 0 || (n == 1 && p[0] == '/')) return false;
    size_t k = n;
    while (k > 0 && p[k - 1] != '/') k--;
    if (k == 0) {
        *pn = 0;
        return true;
    }
    size_t e2 = k - 1;
    while (e2 > 0 && p[e2 - 1] == '/') e2--;
    *pn = e2 == 0 ? 1 : e2;
    return true;
}

static bool create_dir_all(const char *p, ge_ds *e)
{
    struct stat sb;
    if (stat(p, &sb) == 0 && S_ISDIR(sb.st_mode)) return true;
    size_t n = strlen(p), pn;
    if (path_parent(p, n, &pn) && pn > 0) {
        char *q = rv_xstrndup(p, pn);
        bool ok = create_dir_all(q, e);
        free(q);
        if (!ok) return false;
    }
    if (mkdir(p, 0777) != 0 && !(errno == EEXIST && stat(p, &sb) == 0 && S_ISDIR(sb.st_mode))) {
        io_error(e, errno);
        return false;
    }
    return true;
}

static bool write_file(const char *path, const char *p, size_t n, ge_ds *e)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666);
    if (fd < 0) {
        io_error(e, errno);
        return false;
    }
    size_t off = 0;
    while (off < n) {
        ssize_t k = write(fd, p + off, n - off);
        if (k < 0) {
            if (errno == EINTR) continue;
            int er = errno;
            close(fd);
            io_error(e, er);
            return false;
        }
        off += (size_t)k;
    }
    close(fd);
    return true;
}

bool rl_projet_ajouter(rl_projet *p, const char *couche, size_t cn, const rl_moyenne *som, size_t ns, const rj *attrs_in,
                       const rl_base *base, bool accepter, int64_t *fid_out, ge_ds *e)
{
    rl_couche c;
    if (!couche_de(p, couche, cn, &c, e)) return false;
    static const size_t MIN[] = {1, 2, 3};
    bool ok = true;
    photo_t *ph = nullptr;
    size_t nph = 0;
    rj attrs = attrs_in ? rj_clone(attrs_in) : rj_obj();
    sval *vals = nullptr;
    size_t nvals = 0;
    xy *pts = nullptr;
    if (ns < MIN[c.geometrie]) {
        ge_ds_cat(e, GPKG_TYPES[c.geometrie]);
        ge_ds_cat(e, " : ");
        ge_ds_uint(e, MIN[c.geometrie], 0, false);
        ge_ds_cat(e, " point(s) au moins");
        ok = false;
        goto fin;
    }
    if (c.geometrie == RL_POINT && ns != 1) {
        ok = fail(e, "un point, un seul sommet");
        goto fin;
    }
    if (!accepter)
        for (size_t i = 0; i < ns; i++)
            if (som[i].n_refus) {
                if (ns > 1) {
                    ge_ds_cat(e, "sommet ");
                    ge_ds_uint(e, i + 1, 0, false);
                    ge_ds_ch(e, ' ');
                }
                ge_ds_cat(e, "refusé : ");
                for (size_t k = 0; k < som[i].n_refus; k++) {
                    if (k) ge_ds_cat(e, " ; ");
                    ge_ds_cat(e, som[i].refus[k]);
                }
                ok = false;
                goto fin;
            }
    for (size_t i = 0; i < c.n_champs; i++) {
        const rl_champ *f = &c.champs[i];
        if (f->type != RL_PHOTO) continue;
        const rj *o = rj_getn(&attrs, f->nom.p, f->nom.n);
        if (o->k != RJ_OBJ) continue;
        const rj *nv = rj_get(o, "nom");
        const char *np = "photo.bin";
        size_t nn = 9;
        if (nv->k == RJ_STR) {
            np = nv->s.p;
            nn = nv->s.n;
        }
        ge_ds nom = {0};
        nom_photo(&nom, np, nn);
        const rj *b = rj_get(o, "contenu_base64");
        if (b->k != RJ_STR) {
            ge_ds_free(&nom);
            ge_ds_cat(e, "photo « ");
            ge_ds_catn(e, f->nom.p, f->nom.n);
            ge_ds_cat(e, " » : contenu_base64 attendu");
            ok = false;
            goto fin;
        }
        ge_ds oct = {0};
        if (!b64_decode(b->s.p, b->s.n, &oct, e)) {
            ge_ds_free(&nom);
            ge_ds_free(&oct);
            ge_ds t = {0};
            ge_ds_cat(&t, "photo « ");
            ge_ds_catn(&t, f->nom.p, f->nom.n);
            ge_ds_cat(&t, " » illisible");
            ctxn(e, t.s, t.len);
            ge_ds_free(&t);
            ok = false;
            goto fin;
        }
        ph = rv_xrealloc(ph, (nph + 1) * sizeof *ph);
        ph[nph].champ = str_dup(f->nom.p, f->nom.n);
        ph[nph].nom = str_dup(nom.s, nom.len);
        ge_ds_free(&nom);
        ph[nph].octets = oct;
        nph++;
        rj_setn(&attrs, f->nom.p, f->nom.n, rj_str("en-cours"));
    }
    for (size_t i = 0; i < attrs.o.n; i++) {
        bool connu = false;
        for (size_t k = 0; k < c.n_champs; k++)
            if (str_eq(c.champs[k].nom.p, c.champs[k].nom.n, attrs.o.kv[i].k, attrs.o.kv[i].kn)) connu = true;
        if (!connu) {
            ge_ds_cat(e, "champ « ");
            ge_ds_catn(e, attrs.o.kv[i].k, attrs.o.kv[i].kn);
            ge_ds_cat(e, " » inconnu de la couche « ");
            ge_ds_catn(e, couche, cn);
            ge_ds_cat(e, " »");
            ok = false;
            goto fin;
        }
    }
    vals = rv_xmalloc((1 + c.n_champs + N_QUALITE) * sizeof *vals);
    vals[0] = sv_null();
    nvals = 1;
    for (size_t i = 0; i < c.n_champs; i++) {
        if (!valeur(&c.champs[i], &attrs, &vals[nvals], e)) {
            ok = false;
            goto fin;
        }
        nvals++;
    }
    pts = rv_xmalloc(ns * sizeof *pts);
    for (size_t i = 0; i < ns; i++) pts[i] = (xy){som[i].lon, som[i].lat};
    double env[4];
    if (c.geometrie != RL_POINT) {
        double a = 1.7976931348623157e308, b = -1.7976931348623157e308, cc = a, d = b;
        for (size_t i = 0; i < ns; i++) {
            a = rs_min(a, pts[i].lon);
            b = rs_max(b, pts[i].lon);
            cc = rs_min(cc, pts[i].lat);
            d = rs_max(d, pts[i].lat);
        }
        env[0] = a;
        env[1] = b;
        env[2] = cc;
        env[3] = d;
    }
    ge_ds geom = {0};
    gpkg_geom(&geom, c.geometrie, pts, ns, c.geometrie != RL_POINT ? env : nullptr);
    size_t gl;
    char *gp = rv_ds_take(&geom, &gl);
    vals[0] = (sval){.k = SV_BLOB, .n = gl, .p = gp};
    if (!vals[0].p) vals[0].p = rv_xmalloc(1);
    bool has_l, has_a;
    double lg = 0, ar = 0;
    mesures(c.geometrie, pts, ns, &has_l, &lg, &has_a, &ar);
    const rl_moyenne *s0 = &som[0];
    rl_plan pl = rl_projection_forward(RL_L93, s0->lat, s0->lon);
    rl_altitude ngf;
    bool has_ngf = rl_altitude_ngf(s0->lat, s0->lon, s0->has_h, s0->h, &ngf);
    /* pire qualité : premier des minima */
    size_t ip = 0;
    for (size_t i = 1; i < ns; i++)
        if (rang_qualite(som[i].qualite, som[i].qualite_n) < rang_qualite(som[ip].qualite, som[ip].qualite_n)) ip = i;
    uint64_t epoques = 0, recues = 0;
    double fixes = -0.0;
    for (size_t i = 0; i < ns; i++) {
        epoques += som[i].epoques;
        recues += som[i].epoques_recues;
        fixes += som[i].part_fixe * (double)som[i].epoques_recues;
    }
    /* Maxima (reduce(f64::max)) et minimum des satellites (reduce(f64::min)). */
    bool hm[6] = {false};
    double mv[6] = {0};
    for (size_t i = 0; i < ns; i++) {
        const rl_moyenne *s = &som[i];
        const bool has[6] = {s->has_ecart_e, s->has_ecart_n, s->has_ecart_u, s->has_sigma_h, s->has_sigma_v, s->has_age_max_s};
        const double v[6] = {s->ecart_e, s->ecart_n, s->ecart_u, s->sigma_h, s->sigma_v, s->age_max_s};
        for (int k = 0; k < 6; k++)
            if (has[k]) {
                mv[k] = hm[k] ? rs_max(mv[k], v[k]) : v[k];
                hm[k] = true;
            }
    }
    bool hsat = false;
    double sat = 0;
    for (size_t i = 0; i < ns; i++)
        if (som[i].has_satellites) {
            sat = hsat ? rs_min(sat, som[i].satellites) : som[i].satellites;
            hsat = true;
        }
    vals[nvals++] = maintenant();
    vals[nvals++] = sv_real(s0->lat);
    vals[nvals++] = sv_real(s0->lon);
    vals[nvals++] = r_opt(s0->has_h, s0->h, 4);
    vals[nvals++] = sv_real(round(pl.e * 1000.0) / 1000.0);
    vals[nvals++] = sv_real(round(pl.n * 1000.0) / 1000.0);
    vals[nvals++] = r_opt(has_ngf && ngf.has_h, ngf.h, 4);
    if (has_ngf) {
        ge_ds t = {0};
        ge_ds_cat(&t, ngf.systeme);
        ge_ds_cat(&t, " (");
        ge_ds_cat(&t, ngf.grille);
        ge_ds_ch(&t, ')');
        vals[nvals++] = sv_text_ds(&t);
    } else
        vals[nvals++] = sv_null();
    vals[nvals++] = sv_real(s0->hauteur_instrument);
    vals[nvals++] = sv_text(som[ip].qualite, som[ip].qualite_n);
    vals[nvals++] = sv_int((int64_t)epoques);
    vals[nvals++] = sv_int(recues > 0 ? gc_f64_as_i64(round(100.0 * fixes / (double)recues)) : 0);
    vals[nvals++] = r_opt(hm[0], mv[0], 4);
    vals[nvals++] = r_opt(hm[1], mv[1], 4);
    vals[nvals++] = r_opt(hm[2], mv[2], 4);
    vals[nvals++] = r_opt(hm[3], mv[3], 4);
    vals[nvals++] = r_opt(hm[4], mv[4], 4);
    vals[nvals++] = r_opt(hm[5], mv[5], 1);
    vals[nvals++] = r_opt(hsat, sat, 1);
    vals[nvals++] = base->has_point_de_montage ? sv_text(base->point_de_montage.p, base->point_de_montage.n) : sv_null();
    vals[nvals++] = base->has_id ? sv_int(base->id) : sv_null();
    vals[nvals++] = sv_text(RL_REPERE, strlen(RL_REPERE));
    vals[nvals++] = r_opt(has_l, lg, 3);
    vals[nvals++] = r_opt(has_a, ar, 2);
    ge_ds q = {0};
    ge_ds_cat(&q, "INSERT INTO ");
    quoted(&q, couche, cn);
    ge_ds_cat(&q, " (geom, ");
    size_t nn = 0;
    for (size_t i = 0; i < c.n_champs; i++) {
        if (nn++) ge_ds_cat(&q, ", ");
        quoted(&q, c.champs[i].nom.p, c.champs[i].nom.n);
    }
    for (size_t i = 0; i < N_QUALITE; i++) {
        if (nn++) ge_ds_cat(&q, ", ");
        quoted(&q, QUALITE[i][0], strlen(QUALITE[i][0]));
    }
    ge_ds_cat(&q, ") VALUES (");
    for (size_t i = 0; i < nn + 1; i++) {
        if (i) ge_ds_cat(&q, ", ");
        ge_ds_ch(&q, '?');
        ge_ds_uint(&q, i + 1, 0, false);
    }
    ge_ds_ch(&q, ')');
    ok = sp_begin(p->db, e);
    if (!ok) {
        ge_ds_free(&q);
        goto fin;
    }
    ok = execute(p->db, q.s, q.len, vals, (int)nvals, nullptr, e);
    ge_ds_free(&q);
    int64_t fid = sqlite3_last_insert_rowid(p->db);
    if (ok && c.geometrie != RL_POINT)
        for (size_t i = 0; ok && i < ns; i++) {
            const rl_moyenne *s = &som[i];
            rl_plan pp = rl_projection_forward(RL_L93, s->lat, s->lon);
            rl_altitude a;
            bool ha = rl_altitude_ngf(s->lat, s->lon, s->has_h, s->h, &a) && a.has_h;
            sval v[14] = {sv_text(couche, cn),
                          sv_int(fid),
                          sv_int((int64_t)i),
                          sv_real(s->lat),
                          sv_real(s->lon),
                          r_opt(s->has_h, s->h, 4),
                          r_opt(true, pp.e, 3),
                          r_opt(true, pp.n, 3),
                          r_opt(ha, ha ? a.h : 0, 4),
                          sv_text(s->qualite, s->qualite_n),
                          sv_int((int64_t)s->epoques),
                          r_opt(s->has_sigma_h, s->sigma_h, 4),
                          r_opt(s->has_sigma_v, s->sigma_v, 4),
                          r_opt(s->has_age_max_s, s->age_max_s, 1)};
            const char *sql = "INSERT INTO releve_sommets VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12, ?13, ?14)";
            ok = execute(p->db, sql, strlen(sql), v, 14, nullptr, e);
            for (int k = 0; k < 14; k++) sv_free(&v[k]);
        }
    if (ok) {
        sval v[2] = {maintenant(), sv_text(couche, cn)};
        const char *sql = "UPDATE gpkg_contents SET last_change = ?1 WHERE table_name = ?2";
        ok = execute(p->db, sql, strlen(sql), v, 2, nullptr, e);
        sv_free(&v[0]);
        sv_free(&v[1]);
    }
    for (size_t i = 0; ok && i < nph; i++) {
        ge_ds rel = {0};
        ge_ds_cat(&rel, "photos/");
        ge_ds_catn(&rel, couche, cn);
        ge_ds_ch(&rel, '-');
        ge_ds_int(&rel, fid, 0, false);
        ge_ds_ch(&rel, '-');
        ge_ds_catn(&rel, ph[i].champ.p, ph[i].champ.n);
        ge_ds_ch(&rel, '-');
        ge_ds_catn(&rel, ph[i].nom.p, ph[i].nom.n);
        sval v[5] = {sv_text(couche, cn), sv_int(fid), sv_text(ph[i].champ.p, ph[i].champ.n), sv_text(rel.s, rel.len),
                     (sval){.k = SV_BLOB, .p = rv_xstrndup(ph[i].octets.s ? ph[i].octets.s : "", ph[i].octets.len),
                            .n = ph[i].octets.len}};
        const char *sql = "INSERT INTO releve_photos (couche, fid, champ, nom, contenu) VALUES (?1, ?2, ?3, ?4, ?5)";
        ok = execute(p->db, sql, strlen(sql), v, 5, nullptr, e);
        for (int k = 0; k < 5; k++) sv_free(&v[k]);
        if (ok) {
            ge_ds u = {0};
            ge_ds_cat(&u, "UPDATE ");
            quoted(&u, couche, cn);
            ge_ds_cat(&u, " SET ");
            quoted(&u, ph[i].champ.p, ph[i].champ.n);
            ge_ds_cat(&u, " = ?1 WHERE fid = ?2");
            sval w[2] = {sv_text(rel.s, rel.len), sv_int(fid)};
            ok = execute(p->db, u.s, u.len, w, 2, nullptr, e);
            sv_free(&w[0]);
            ge_ds_free(&u);
        }
        ge_ds_free(&rel);
    }
    if (ok) ok = sp_commit(p->db, e);
    if (!ok) {
        sp_rollback(p->db);
        goto fin;
    }
    size_t pn;
    if (path_parent(p->chemin, p->chemin_n, &pn))
        for (size_t i = 0; ok && i < nph; i++) {
            ge_ds path = {0};
            if (pn) {
                ge_ds_catn(&path, p->chemin, pn);
                if (p->chemin[pn - 1] != '/') ge_ds_ch(&path, '/');
            }
            ge_ds_cat(&path, "photos/");
            ge_ds_catn(&path, couche, cn);
            ge_ds_ch(&path, '-');
            ge_ds_int(&path, fid, 0, false);
            ge_ds_ch(&path, '-');
            ge_ds_catn(&path, ph[i].champ.p, ph[i].champ.n);
            ge_ds_ch(&path, '-');
            ge_ds_catn(&path, ph[i].nom.p, ph[i].nom.n);
            size_t dn;
            if (path_parent(path.s, path.len, &dn)) {
                char *dir = rv_xstrndup(path.s, dn);
                ok = (dn == 0 || create_dir_all(dir, e)) &&
                     write_file(path.s, ph[i].octets.s ? ph[i].octets.s : "", ph[i].octets.len, e);
                free(dir);
            }
            ge_ds_free(&path);
        }
    if (ok) *fid_out = fid;
fin:
    for (size_t i = 0; i < nvals; i++) sv_free(&vals[i]);
    free(vals);
    free(pts);
    for (size_t i = 0; i < nph; i++) {
        str_free(&ph[i].champ);
        str_free(&ph[i].nom);
        ge_ds_free(&ph[i].octets);
    }
    free(ph);
    rj_free(&attrs);
    rl_couche_free(&c);
    return ok;
}

bool rl_projet_supprimer(rl_projet *p, const char *couche, size_t cn, int64_t fid, bool *sup, ge_ds *e)
{
    rl_couche c;
    if (!couche_de(p, couche, cn, &c, e)) return false;
    rl_couche_free(&c);
    if (!begin(p->db, e)) return false;
    ge_ds q = {0};
    ge_ds_cat(&q, "DELETE FROM ");
    quoted(&q, couche, cn);
    ge_ds_cat(&q, " WHERE fid = ?1");
    sval f = sv_int(fid);
    int n = 0;
    bool ok = execute(p->db, q.s, q.len, &f, 1, &n, e);
    ge_ds_free(&q);
    if (ok) {
        sval v[2] = {sv_text(couche, cn), sv_int(fid)};
        const char *s1 = "DELETE FROM releve_sommets WHERE couche = ?1 AND fid = ?2";
        const char *s2 = "DELETE FROM releve_photos WHERE couche = ?1 AND fid = ?2";
        ok = execute(p->db, s1, strlen(s1), v, 2, nullptr, e) && execute(p->db, s2, strlen(s2), v, 2, nullptr, e);
        sv_free(&v[0]);
    }
    if (ok) ok = commit(p->db, e);
    if (!ok) {
        rollback(p->db);
        return false;
    }
    *sup = n > 0;
    return true;
}

/* ---- objets et exports --------------------------------------------------------------------- */
bool rl_projet_objets(rl_projet *p, const char *couche, size_t cn, rj *out, ge_ds *e)
{
    rl_couche c;
    if (!couche_de(p, couche, cn, &c, e)) return false;
    ge_ds q = {0};
    ge_ds_cat(&q, "SELECT * FROM ");
    quoted(&q, couche, cn);
    ge_ds_cat(&q, " ORDER BY fid");
    sqlite3_stmt *st;
    bool ok = prepare(p->db, q.s, q.len, &st, e);
    ge_ds_free(&q);
    if (!ok) {
        rl_couche_free(&c);
        return false;
    }
    rj a = rj_arr();
    int nc = sqlite3_column_count(st), rc;
    while (ok && (rc = sqlite3_step(st)) == SQLITE_ROW) {
        rj m = rj_obj();
        const uint8_t *g = nullptr;
        size_t gn = 0;
        for (int i = 0; i < nc; i++) {
            const char *name = sqlite3_column_name(st, i);
            rj v;
            switch (sqlite3_column_type(st, i)) {
            case SQLITE_NULL: v = rj_null(); break;
            case SQLITE_INTEGER: v = rj_i64(sqlite3_column_int64(st, i)); break;
            case SQLITE_FLOAT: v = rj_f64(sqlite3_column_double(st, i)); break;
            case SQLITE_TEXT: {
                const uint8_t *t = sqlite3_column_text(st, i);
                size_t tn = (size_t)sqlite3_column_bytes(st, i), ol;
                char *u = rv_xmalloc(3 * tn + 1);
                if (gc_utf8_lossy(t, tn, u, 3 * tn + 1, &ol) != 0) ol = 0;
                v = rj_strn(u, ol);
                free(u);
                break;
            }
            default:
                g = sqlite3_column_blob(st, i);
                gn = (size_t)sqlite3_column_bytes(st, i);
                continue;
            }
            rj_set(&m, name, v);
        }
        xy *pts;
        size_t np;
        if (!lire_geom(g ? g : (const uint8_t *)"", g ? gn : 0, &pts, &np, e)) {
            rj_free(&m);
            ok = false;
            break;
        }
        for (size_t i = 0; i < c.n_champs; i++)
            if (c.champs[i].type == RL_CASE) {
                const rj *v = rj_getn(&m, c.champs[i].nom.p, c.champs[i].nom.n);
                int64_t x;
                if (rj_as_i64(v, &x)) rj_setn(&m, c.champs[i].nom.p, c.champs[i].nom.n, rj_bool(x != 0));
            }
        rj fid = rj_clone(rj_get(&m, "fid"));
        rj_remove(&m, "fid", 3);
        rj o = rj_obj();
        rj_set(&o, "fid", fid);
        rj_set(&o, "geometrie", rj_str(GEOMS[c.geometrie]));
        rj co = rj_arr();
        for (size_t i = 0; i < np; i++) {
            rj xy2 = rj_arr();
            rj_push(&xy2, rj_f64(pts[i].lon));
            rj_push(&xy2, rj_f64(pts[i].lat));
            rj_push(&co, xy2);
        }
        free(pts);
        rj_set(&o, "coordonnees", co);
        rj_set(&o, "proprietes", m);
        rj_push(&a, o);
    }
    if (ok && rc != SQLITE_DONE) ok = sq_err(p->db, rc, e);
    sqlite3_finalize(st);
    rl_couche_free(&c);
    if (!ok) {
        rj_free(&a);
        return false;
    }
    *out = a;
    return true;
}

bool rl_projet_geojson(rl_projet *p, const char *couche, size_t cn, ge_ds *out, ge_ds *e)
{
    rj objs;
    if (!rl_projet_objets(p, couche, cn, &objs, e)) return false;
    rj feats = rj_arr();
    for (size_t i = 0; i < objs.a.n; i++) {
        const rj *o = &objs.a.v[i];
        const rj *pts = rj_get(o, "coordonnees");
        const char *g;
        size_t gn;
        bool ligne = rj_as_str(rj_get(o, "geometrie"), &g, &gn) && str_eq(g, gn, "ligne", 5);
        if (pts->a.n == 0 && !ligne) {
            /* Écart voulu (sécurité) : le Rust panique ici (`pts[0]`, défaut 17). */
            rj_free(&feats);
            rj_free(&objs);
            rl_couches_securite = true;
            return fail(e, "géométrie GeoPackage refusée : aucun point");
        }
        rj geometry = rj_obj();
        if (rj_as_str(rj_get(o, "geometrie"), &g, &gn) && str_eq(g, gn, "point", 5)) {
            rj_set(&geometry, "type", rj_str("Point"));
            rj_set(&geometry, "coordinates", rj_clone(&pts->a.v[0]));
        } else if (rj_as_str(rj_get(o, "geometrie"), &g, &gn) && str_eq(g, gn, "ligne", 5)) {
            rj_set(&geometry, "type", rj_str("LineString"));
            rj_set(&geometry, "coordinates", rj_clone(pts));
        } else {
            rj ring = rj_clone(pts);
            rj_push(&ring, rj_clone(&pts->a.v[0]));
            rj rings = rj_arr();
            rj_push(&rings, ring);
            rj_set(&geometry, "type", rj_str("Polygon"));
            rj_set(&geometry, "coordinates", rings);
        }
        rj props = rj_clone(rj_get(o, "proprietes"));
        rj_set(&props, "fid", rj_clone(rj_get(o, "fid")));
        rj f = rj_obj();
        rj_set(&f, "type", rj_str("Feature"));
        rj_set(&f, "geometry", geometry);
        rj_set(&f, "properties", props);
        rj_push(&feats, f);
    }
    rj_free(&objs);
    rj fc = rj_obj();
    rj_set(&fc, "type", rj_str("FeatureCollection"));
    rj_set(&fc, "name", rj_strn(couche, cn));
    rj_set(&fc, "features", feats);
    rj_write_pretty(out, &fc);
    ge_ds_ch(out, '\n');
    rj_free(&fc);
    return true;
}

/* `cellule` : tableur neutralisé, guillemets si besoin. */
static void cellule(ge_ds *d, const char *t, size_t n)
{
    ge_ds s = {0};
    if (n && (t[0] == '=' || t[0] == '+' || t[0] == '-' || t[0] == '@')) ge_ds_ch(&s, '\'');
    ge_ds_catn(&s, t, n);
    bool q = false;
    for (size_t i = 0; i < s.len; i++)
        if (s.s[i] == ';' || s.s[i] == '"' || s.s[i] == '\n' || s.s[i] == '\r') q = true;
    if (q) {
        ge_ds_ch(d, '"');
        for (size_t i = 0; i < s.len; i++) {
            if (s.s[i] == '"') ge_ds_ch(d, '"');
            ge_ds_ch(d, s.s[i]);
        }
        ge_ds_ch(d, '"');
    } else
        ge_ds_catn(d, s.s ? s.s : "", s.len);
    ge_ds_free(&s);
}

bool rl_projet_csv(rl_projet *p, const char *couche, size_t cn, ge_ds *out, ge_ds *e)
{
    rl_couche c;
    if (!couche_de(p, couche, cn, &c, e)) return false;
    size_t nh = 1 + c.n_champs + N_QUALITE;
    rl_str *head = rv_xmalloc(nh * sizeof *head);
    head[0] = (rl_str){(char *)"fid", 3};
    for (size_t i = 0; i < c.n_champs; i++) head[1 + i] = c.champs[i].nom;
    for (size_t i = 0; i < N_QUALITE; i++) head[1 + c.n_champs + i] = (rl_str){(char *)QUALITE[i][0], strlen(QUALITE[i][0])};
    rj objs;
    if (!rl_projet_objets(p, couche, cn, &objs, e)) {
        free(head);
        rl_couche_free(&c);
        return false;
    }
    for (size_t i = 0; i < nh; i++) {
        if (i) ge_ds_ch(out, ';');
        ge_ds_catn(out, head[i].p, head[i].n);
    }
    ge_ds_cat(out, "\r\n");
    for (size_t k = 0; k < objs.a.n; k++) {
        const rj *o = &objs.a.v[k];
        const rj *pr = rj_get(o, "proprietes");
        for (size_t i = 0; i < nh; i++) {
            if (i) ge_ds_ch(out, ';');
            const rj *v = i == 0 ? rj_get(o, "fid") : rj_getn(pr, head[i].p, head[i].n);
            if (v->k == RJ_NULL)
                ;
            else if (v->k == RJ_STR)
                cellule(out, v->s.p, v->s.n);
            else
                rj_write(out, v);
        }
        ge_ds_cat(out, "\r\n");
    }
    rj_free(&objs);
    free(head);
    rl_couche_free(&c);
    return true;
}

bool rl_projet_photos(rl_projet *p, const char *couche, size_t cn, rj *out, ge_ds *e)
{
    rl_couche c;
    if (!couche_de(p, couche, cn, &c, e)) return false;
    rl_couche_free(&c);
    sqlite3_stmt *st;
    const char *sql = "SELECT nom, contenu FROM releve_photos WHERE couche = ?1 ORDER BY fid, champ";
    if (!prepare(p->db, sql, strlen(sql), &st, e)) return false;
    sval k = sv_text(couche, cn);
    bind(st, 1, &k);
    sv_free(&k);
    rj a = rj_arr();
    int rc;
    while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
        rj o = rj_obj();
        const char *nom = (const char *)sqlite3_column_text(st, 0);
        rj_set(&o, "nom", rj_strn(nom ? nom : "", (size_t)sqlite3_column_bytes(st, 0)));
        const uint8_t *b = sqlite3_column_blob(st, 1);
        ge_ds d = {0};
        b64_encode(&d, b ? b : (const uint8_t *)"", (size_t)sqlite3_column_bytes(st, 1));
        rj_set(&o, "contenu_base64", rj_strn(d.s ? d.s : "", d.len));
        ge_ds_free(&d);
        rj_push(&a, o);
    }
    bool ok = rc == SQLITE_DONE || sq_err(p->db, rc, e);
    sqlite3_finalize(st);
    if (!ok) {
        rj_free(&a);
        return false;
    }
    *out = a;
    return true;
}

static void xml_texte(ge_ds *d, const char *s, size_t n)
{
    for (size_t i = 0; i < n; i++) switch (s[i]) {
        case '&': ge_ds_cat(d, "&amp;"); break;
        case '<': ge_ds_cat(d, "&lt;"); break;
        case '>': ge_ds_cat(d, "&gt;"); break;
        case '"': ge_ds_cat(d, "&quot;"); break;
        default: ge_ds_ch(d, s[i]); break;
        }
}

static double as_f64_or0(const rj *v)
{
    double x;
    return rj_as_f64(v, &x) ? x : 0.0;
}

bool rl_projet_kml(rl_projet *p, const char *couche, size_t cn, ge_ds *out, ge_ds *e)
{
    ge_ds_cat(out, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<kml xmlns=\"http://www.opengis.net/kml/2.2\"><Document><name>");
    xml_texte(out, couche, cn);
    ge_ds_cat(out, "</name>\n<description>RGF93 v2b, proche de WGS 84 à environ un mètre</description>\n");
    rj objs;
    if (!rl_projet_objets(p, couche, cn, &objs, e)) return false;
    for (size_t k = 0; k < objs.a.n; k++) {
        const rj *o = &objs.a.v[k];
        const rj *pts = rj_get(o, "coordonnees");
        size_t np = pts->k == RJ_ARR ? pts->a.n : 0;
        if (np == 0) continue;
        double z = as_f64_or0(rj_get(rj_get(o, "proprietes"), "altitude_m"));
        ge_ds *co = rv_xmalloc(np * sizeof *co);
        for (size_t i = 0; i < np; i++) {
            co[i] = (ge_ds){0};
            const rj *pt = &pts->a.v[i];
            double lon = pt->k == RJ_ARR && pt->a.n > 0 ? as_f64_or0(&pt->a.v[0]) : 0.0;
            double lat = pt->k == RJ_ARR && pt->a.n > 1 ? as_f64_or0(&pt->a.v[1]) : 0.0;
            ge_ds_disp(&co[i], lon);
            ge_ds_ch(&co[i], ',');
            ge_ds_disp(&co[i], lat);
            ge_ds_ch(&co[i], ',');
            ge_ds_disp(&co[i], z);
        }
        ge_ds nom = {0};
        ge_ds_cat(&nom, "objet ");
        rj_write(&nom, rj_get(o, "fid"));
        ge_ds_cat(out, "<Placemark><name>");
        xml_texte(out, nom.s, nom.len);
        ge_ds_cat(out, "</name>");
        ge_ds_free(&nom);
        const char *g;
        size_t gn;
        bool isg = rj_as_str(rj_get(o, "geometrie"), &g, &gn);
        if (isg && str_eq(g, gn, "point", 5)) {
            ge_ds_cat(out, "<Point><coordinates>");
            ge_ds_catn(out, co[0].s, co[0].len);
            ge_ds_cat(out, "</coordinates></Point>");
        } else if (isg && str_eq(g, gn, "ligne", 5)) {
            ge_ds_cat(out, "<LineString><coordinates>");
            for (size_t i = 0; i < np; i++) {
                if (i) ge_ds_ch(out, ' ');
                ge_ds_catn(out, co[i].s, co[i].len);
            }
            ge_ds_cat(out, "</coordinates></LineString>");
        } else {
            ge_ds_cat(out, "<Polygon><outerBoundaryIs><LinearRing><coordinates>");
            for (size_t i = 0; i < np; i++) {
                if (i) ge_ds_ch(out, ' ');
                ge_ds_catn(out, co[i].s, co[i].len);
            }
            ge_ds_ch(out, ' ');
            ge_ds_catn(out, co[0].s, co[0].len);
            ge_ds_cat(out, "</coordinates></LinearRing></outerBoundaryIs></Polygon>");
        }
        ge_ds_cat(out, "</Placemark>\n");
        for (size_t i = 0; i < np; i++) ge_ds_free(&co[i]);
        free(co);
    }
    rj_free(&objs);
    ge_ds_cat(out, "</Document></kml>\n");
    return true;
}

bool rl_projet_dxf(rl_projet *p, const char *couche, size_t cn, ge_ds *out, ge_ds *e)
{
    bool graph = cn <= 31;
    for (size_t i = 0; i < cn; i++)
        if (!((unsigned char)couche[i] >= 0x21 && (unsigned char)couche[i] <= 0x7e)) graph = false;
    const char *cal = graph ? couche : "0";
    size_t caln = graph ? cn : 1;
    ge_ds_cat(out, "0\r\nSECTION\r\n2\r\nENTITIES\r\n");
    rj objs;
    if (!rl_projet_objets(p, couche, cn, &objs, e)) return false;
    for (size_t k = 0; k < objs.a.n; k++) {
        const rj *o = &objs.a.v[k];
        double z = as_f64_or0(rj_get(rj_get(o, "proprietes"), "altitude_m"));
        const rj *pts = rj_get(o, "coordonnees");
        size_t np = 0;
        double *en = rv_xmalloc((pts->k == RJ_ARR && pts->a.n ? pts->a.n + 1 : 1) * 2 * sizeof *en);
        if (pts->k == RJ_ARR)
            for (size_t i = 0; i < pts->a.n; i++) {
                const rj *pt = &pts->a.v[i];
                double lon, lat;
                if (pt->k != RJ_ARR || pt->a.n < 2 || !rj_as_f64(&pt->a.v[0], &lon) || !rj_as_f64(&pt->a.v[1], &lat)) continue;
                rl_plan pl = rl_projection_forward(RL_L93, lat, lon);
                en[2 * np] = pl.e;
                en[2 * np + 1] = pl.n;
                np++;
            }
        if (np == 0) {
            free(en);
            continue;
        }
        const char *g;
        size_t gn;
        bool isg = rj_as_str(rj_get(o, "geometrie"), &g, &gn);
        if (isg && str_eq(g, gn, "point", 5)) {
            ge_ds_cat(out, "0\r\nPOINT\r\n8\r\n");
            ge_ds_catn(out, cal, caln);
            ge_ds_cat(out, "\r\n10\r\n");
            ge_ds_disp(out, en[0]);
            ge_ds_cat(out, "\r\n20\r\n");
            ge_ds_disp(out, en[1]);
            ge_ds_cat(out, "\r\n30\r\n");
            ge_ds_disp(out, z);
            ge_ds_cat(out, "\r\n");
        } else {
            size_t na = np;
            if (!(isg && str_eq(g, gn, "ligne", 5))) {
                en[2 * np] = en[0];
                en[2 * np + 1] = en[1];
                na++;
            }
            for (size_t i = 0; i + 1 < na; i++) {
                ge_ds_cat(out, "0\r\nLINE\r\n8\r\n");
                ge_ds_catn(out, cal, caln);
                ge_ds_cat(out, "\r\n10\r\n");
                ge_ds_disp(out, en[2 * i]);
                ge_ds_cat(out, "\r\n20\r\n");
                ge_ds_disp(out, en[2 * i + 1]);
                ge_ds_cat(out, "\r\n30\r\n");
                ge_ds_disp(out, z);
                ge_ds_cat(out, "\r\n11\r\n");
                ge_ds_disp(out, en[2 * i + 2]);
                ge_ds_cat(out, "\r\n21\r\n");
                ge_ds_disp(out, en[2 * i + 3]);
                ge_ds_cat(out, "\r\n31\r\n");
                ge_ds_disp(out, z);
                ge_ds_cat(out, "\r\n");
            }
        }
        free(en);
    }
    rj_free(&objs);
    ge_ds_cat(out, "0\r\nENDSEC\r\n0\r\nEOF\r\n");
    return true;
}

/* ---- Import CSV -------------------------------------------------------------------------- */
typedef struct {
    rl_str *c;
    size_t n;
} ligne_t;

static void ligne_free(ligne_t *l)
{
    for (size_t i = 0; i < l->n; i++) str_free(&l->c[i]);
    free(l->c);
}

static void decouper(ge_sv l, char sep, ligne_t *out)
{
    out->c = nullptr;
    out->n = 0;
    ge_ds cur = {0};
    bool g = false;
    for (size_t i = 0;; i++) {
        bool fin = i == l.n;
        if (!fin && l.p[i] == '"') {
            g = !g;
            continue;
        }
        if (fin || (l.p[i] == sep && !g)) {
            ge_sv t = ge_sv_trim((ge_sv){cur.s ? cur.s : "", cur.len});
            out->c = rv_xrealloc(out->c, (out->n + 1) * sizeof *out->c);
            out->c[out->n++] = str_dup(t.p, t.n);
            cur.len = 0;
            if (cur.s) cur.s[0] = 0;
            if (fin) break;
            continue;
        }
        ge_ds_ch(&cur, l.p[i]);
    }
    ge_ds_free(&cur);
}

static bool cellule_csv(const ligne_t *l, size_t i, rl_str *out, ge_ds *e)
{
    if (i >= l->n) {
        ge_ds_cat(e, "colonne ");
        ge_ds_uint(e, i, 0, false);
        ge_ds_cat(e, " absente de la ligne");
        return false;
    }
    *out = l->c[i];
    return true;
}

static bool nombre_csv(rl_str s, char sep, double *out, ge_ds *e)
{
    ge_ds t = {0};
    for (size_t i = 0; i < s.n; i++) ge_ds_ch(&t, sep == ';' && s.p[i] == ',' ? '.' : s.p[i]);
    ge_sv v = ge_sv_trim((ge_sv){t.s ? t.s : "", t.len});
    double x;
    bool ok = v.n && gc_parse_f64(v.p, v.n, &x);
    ge_ds_free(&t);
    if (!ok) {
        ge_ds_cat(e, "« ");
        ge_ds_catn(e, s.p, s.n);
        ge_ds_cat(e, " » n'est pas un nombre");
        return false;
    }
    if (!isfinite(x)) {
        ge_ds_cat(e, "« ");
        ge_ds_catn(e, s.p, s.n);
        ge_ds_cat(e, " » n'est pas un nombre fini");
        return false;
    }
    *out = x;
    return true;
}

static bool lire_csv(const char *texte, size_t tn, char *sep, ligne_t **out, size_t *nl, ge_ds *e)
{
    ge_sv *br = nullptr;
    size_t nb = 0;
    size_t i = 0;
    while (i < tn) {
        size_t j = i;
        while (j < tn && texte[j] != '\n') j++;
        size_t k = j;
        if (k > i && texte[k - 1] == '\r') k--;
        ge_sv t = ge_sv_trim((ge_sv){texte + i, k - i});
        if (t.n) {
            br = rv_xrealloc(br, (nb + 1) * sizeof *br);
            br[nb++] = t;
        }
        i = j + 1;
    }
    if (nb == 0) {
        free(br);
        return fail(e, "CSV vide");
    }
    ge_sv p0 = br[0];
    if (p0.n >= 3 && memcmp(p0.p, "\xEF\xBB\xBF", 3) == 0) {
        p0.p += 3;
        p0.n -= 3;
    }
    *sep = memchr(p0.p, ';', p0.n) ? ';' : ',';
    ligne_t *ls = rv_xmalloc(nb * sizeof *ls);
    decouper(p0, *sep, &ls[0]);
    for (size_t k = 1; k < nb; k++) decouper(br[k], *sep, &ls[k]);
    free(br);
    *out = ls;
    *nl = nb;
    return true;
}

typedef struct {
    double lat, lon;
    bool has_alt;
    double alt;
    rj attrs;
} pret_t;

static bool col_of(const ligne_t *head, const char *nom, size_t n, size_t *out, ge_ds *e)
{
    for (size_t i = 0; i < head->n; i++)
        if (str_eq(head->c[i].p, head->c[i].n, nom, n)) {
            *out = i;
            return true;
        }
    ge_ds_cat(e, "colonne « ");
    ge_ds_catn(e, nom, n);
    ge_ds_cat(e, " » absente");
    return false;
}

/* `poser_importe` : un point, dans la transaction de l'import. */
static bool poser_importe(rl_projet *p, const char *couche, size_t cn, const pret_t *pr, ge_ds *e)
{
    rl_moyenne s;
    memset(&s, 0, sizeof s);
    s.lat = pr->lat;
    s.lon = pr->lon;
    s.qualite = (char *)"importe";
    s.qualite_n = 7;
    rl_base b = {0};
    int64_t fid;
    if (!rl_projet_ajouter(p, couche, cn, &s, 1, &pr->attrs, &b, true, &fid, e)) return false;
    rl_plan pl = rl_projection_forward(RL_L93, pr->lat, pr->lon);
    ge_ds q = {0};
    ge_ds_cat(&q, "UPDATE ");
    quoted(&q, couche, cn);
    ge_ds_cat(&q, " SET e_l93 = ?1, n_l93 = ?2, altitude_m = ?3,\n                 systeme_altitude = ?4, qualite = 'importe' WHERE fid = ?5");
    sval v[5] = {sv_real(round(pl.e * 1000.0) / 1000.0), sv_real(round(pl.n * 1000.0) / 1000.0),
                 pr->has_alt ? sv_real(pr->alt) : sv_null(),
                 pr->has_alt ? sv_text("NGF (import)", 12) : sv_text("", 0), sv_int(fid)};
    bool ok = execute(p->db, q.s, q.len, v, 5, nullptr, e);
    for (int i = 0; i < 5; i++) sv_free(&v[i]);
    ge_ds_free(&q);
    return ok;
}

bool rl_projet_importer(rl_projet *p, const char *couche, size_t cn, const char *texte, size_t tn,
                        const rl_import_csv *imp, size_t *n_out, ge_ds *e)
{
    rl_couche c;
    if (!couche_de(p, couche, cn, &c, e)) return false;
    rl_geometrie geo = c.geometrie;
    rl_couche_free(&c);
    if (geo != RL_POINT) return fail(e, "l'import concerne une couche de points");
    char sep;
    ligne_t *ls;
    size_t nl;
    if (!lire_csv(texte, tn, &sep, &ls, &nl, e)) return false;
    bool ok = true;
    pret_t *prets = nullptr;
    size_t np = 0;
    size_t ie, in_, ia = 0, inom = 0;
    bool has_ia = imp->colonne_alt != nullptr, has_inom = imp->colonne_nom != nullptr;
    if (!col_of(&ls[0], imp->colonne_e, imp->colonne_e_n, &ie, e) || !col_of(&ls[0], imp->colonne_n, imp->colonne_n_n, &in_, e) ||
        (has_ia && !col_of(&ls[0], imp->colonne_alt, imp->colonne_alt_n, &ia, e)) ||
        (has_inom && !col_of(&ls[0], imp->colonne_nom, imp->colonne_nom_n, &inom, e))) {
        ok = false;
        goto fin;
    }
    for (size_t i = 1; i < nl && ok; i++) {
        size_t numero = i + 1;
        const ligne_t *l = &ls[i];
        bool vide = true;
        for (size_t k = 0; k < l->n; k++)
            if (l->c[k].n) vide = false;
        if (vide) continue;
        double val[3];
        size_t idx[3] = {ie, in_, ia};
        int nlire = has_ia ? 3 : 2;
        /* ordre : e, n, puis contrôle de l'emprise, puis alt */
        for (int k = 0; k < nlire && ok; k++) {
            if (k == 2) {
                double lat, lon;
                rl_projection_inverse(imp->projection, val[0], val[1], &lat, &lon);
                if (!(isfinite(lat) && isfinite(lon) && lat >= 41.0 && lat <= 52.0 && lon >= -6.0 && lon <= 11.0)) break;
            }
            rl_str s;
            ge_ds m = {0};
            /* `cellule_csv(…)?` sort de la fermeture avant `map_err` : sans « ligne N : ». */
            if (!cellule_csv(l, idx[k], &s, e))
                ok = false;
            else if (!nombre_csv(s, sep, &val[k], &m)) {
                ge_ds_cat(e, "ligne ");
                ge_ds_uint(e, numero, 0, false);
                ge_ds_cat(e, " : ");
                ge_ds_catn(e, m.s ? m.s : "", m.len);
                ok = false;
            }
            ge_ds_free(&m);
        }
        if (!ok) break;
        double lat, lon;
        rl_projection_inverse(imp->projection, val[0], val[1], &lat, &lon);
        if (!(isfinite(lat) && isfinite(lon) && lat >= 41.0 && lat <= 52.0 && lon >= -6.0 && lon <= 11.0)) {
            char nm[16];
            rl_projection_name(imp->projection, nm);
            ge_ds_cat(e, "ligne ");
            ge_ds_uint(e, numero, 0, false);
            ge_ds_cat(e, " : ");
            ge_ds_disp(e, val[0]);
            ge_ds_cat(e, " ; ");
            ge_ds_disp(e, val[1]);
            ge_ds_cat(e, " hors de l'emprise de ");
            ge_ds_cat(e, nm);
            ge_ds_cat(e, " (France métropolitaine)");
            ok = false;
            break;
        }
        pret_t pr = {.lat = lat, .lon = lon, .has_alt = has_ia, .alt = has_ia ? val[2] : 0.0, .attrs = rj_obj()};
        if (has_inom && imp->champ_nom) {
            rl_str s;
            if (!cellule_csv(l, inom, &s, e)) {
                rj_free(&pr.attrs);
                ok = false;
                break;
            }
            rj_setn(&pr.attrs, imp->champ_nom, imp->champ_nom_n, rj_strn(s.p, s.n));
        }
        prets = rv_xrealloc(prets, (np + 1) * sizeof *prets);
        prets[np++] = pr;
    }
    if (!ok) goto fin;
    if (!exec_c(p->db, "BEGIN", e)) {
        ctx(e, "début de l'import");
        ok = false;
        goto fin;
    }
    size_t n = 0;
    for (size_t i = 0; i < np && ok; i++) {
        if (poser_importe(p, couche, cn, &prets[i], e))
            n++;
        else
            ok = false;
    }
    if (ok) {
        if (!exec_c(p->db, "COMMIT", e)) {
            ctx(e, "fin de l'import");
            ok = false;
        } else
            *n_out = n;
    } else
        rollback(p->db);
fin:
    for (size_t i = 0; i < np; i++) rj_free(&prets[i].attrs);
    free(prets);
    for (size_t i = 0; i < nl; i++) ligne_free(&ls[i]);
    free(ls);
    return ok;
}
