/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * mnet-gnss-net : le programme `gnss-net` du hub (crates/hub/src/bin/gnss_net.rs) en C23, le
 * cœur réseau hors ligne sur fichiers. Lit un RINEX 3 d'observations par base, les éphémérides
 * radiodiffusées et les coordonnées publiées des bases (et, au choix, un ANTEX et la vérité du
 * simulateur) ; fait tourner le cœur réseau de c_port (ge_netrtk, au bit près du Rust) ; écrit le
 * même bilan JSON (serde_json::to_string_pretty, clés triées), le même CSV de corrections, le même
 * résumé sur la sortie d'erreur et le même code de sortie.
 *
 *   mnet-gnss-net --dir <dossier> [options]
 *   mnet-gnss-net --obs <rinex> --obs <rinex> … --nav <nav> --coords <csv> [options]
 *
 * Seuls le coût du calcul (temps) et la mémoire lue dans /proc diffèrent d'un lancement à l'autre
 * (comme pour le Rust).
 */
/* POSIX.1-2008 (opendir, stat, clock_gettime) : déclaré ici, sans compter sur -pthread. */
#define _POSIX_C_SOURCE 200809L
#include "gnss_codec/gc_sat.h"
#include "gnss_engine/ge_eph.h"
#include "gnss_engine/ge_models.h"
#include "gnss_engine/ge_netrtk.h"
#include "gnss_engine/ge_products.h"
#include "gnss_engine/ge_simnet.h"
#include "gnss_engine/ge_time.h"

#include "ge_json.h"
#include "ge_text.h"

#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <stdckdint.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "gnet.h"

static const char USAGE[] =
    "usage : gnss-net --dir <dossier> | --obs <rinex>… --nav <nav> --coords <csv> [--approx] [--atx <f>] "
    "[--truth <json>] [--max-km <km>] [--elev <deg>] [--systems G,E] [--start <s> --end <s>] [--l2 declare|suivi] "
    "[--json <f>] [--corrections <csv>]";

/* ================================================================== valeurs JSON */

enum { J_NULL, J_BOOL, J_U64, J_I64, J_F64, J_STR, J_ARR, J_OBJ };

struct jv {
    int t;
    bool b;
    uint64_t u;
    int64_t i;
    double f;
    char *s;
    size_t sl;
    jv **a;
    char **k;
    size_t n, cap;
};

static jv *jnew(int t)
{
    jv *v = calloc(1, sizeof *v);
    if (!v) abort();
    v->t = t;
    return v;
}
jv *jv_null(void) { return jnew(J_NULL); }
jv *jv_bool(bool b)
{
    jv *v = jnew(J_BOOL);
    v->b = b;
    return v;
}
jv *jv_u64(uint64_t u)
{
    jv *v = jnew(J_U64);
    v->u = u;
    return v;
}
jv *jv_i64(int64_t i)
{
    jv *v = jnew(J_I64);
    v->i = i;
    return v;
}
jv *jv_f64(double f)
{
    jv *v = jnew(J_F64);
    v->f = f;
    return v;
}
jv *jv_strn(const char *s, size_t n)
{
    jv *v = jnew(J_STR);
    v->s = malloc(n + 1);
    if (!v->s) abort();
    if (n) memcpy(v->s, s, n);
    v->s[n] = 0;
    v->sl = n;
    return v;
}
jv *jv_str(const char *s) { return jv_strn(s, strlen(s)); }
jv *jv_arr(void) { return jnew(J_ARR); }
jv *jv_obj(void) { return jnew(J_OBJ); }

static void jgrow(jv *v)
{
    if (v->n < v->cap) return;
    size_t nc = v->cap ? v->cap * 2 : 8;
    jv **na = realloc(v->a, nc * sizeof *na);
    if (!na) abort();
    v->a = na;
    if (v->t == J_OBJ) {
        char **nk = realloc(v->k, nc * sizeof *nk);
        if (!nk) abort();
        v->k = nk;
    }
    v->cap = nc;
}

void jv_push(jv *a, jv *x)
{
    jgrow(a);
    a->a[a->n++] = x;
}

void jv_set(jv *o, const char *key, jv *x)
{
    for (size_t i = 0; i < o->n; i++)
        if (!strcmp(o->k[i], key)) {
            jv_free(o->a[i]);
            o->a[i] = x;
            return;
        }
    jgrow(o);
    o->k[o->n] = strdup(key);
    if (!o->k[o->n]) abort();
    o->a[o->n++] = x;
}

const jv *jv_get(const jv *o, const char *key)
{
    static jv null = {.t = J_NULL};
    if (!o || o->t != J_OBJ) return &null;
    for (size_t i = 0; i < o->n; i++)
        if (!strcmp(o->k[i], key)) return o->a[i];
    return &null;
}

/* Value::as_array / as_object : nombre d'éléments (0 pour un scalaire), i-ème valeur. */
size_t jv_len(const jv *v) { return v && (v->t == J_ARR || v->t == J_OBJ) ? v->n : 0; }
const jv *jv_at(const jv *v, size_t i)
{
    static jv null = {.t = J_NULL};
    return v && (v->t == J_ARR || v->t == J_OBJ) && i < v->n ? v->a[i] : &null;
}
bool jv_is_obj(const jv *v) { return v && v->t == J_OBJ; }

void jv_free(jv *v)
{
    if (!v) return;
    for (size_t i = 0; i < v->n; i++) {
        jv_free(v->a[i]);
        if (v->k) free(v->k[i]);
    }
    free(v->a);
    free(v->k);
    free(v->s);
    free(v);
}

/* Value::as_f64 / as_u64 / as_str. */
bool jv_as_f64(const jv *v, double *out)
{
    switch (v->t) {
    case J_F64: *out = v->f; return true;
    case J_U64: *out = (double)v->u; return true;
    case J_I64: *out = (double)v->i; return true;
    default: return false;
    }
}
bool jv_as_u64(const jv *v, uint64_t *out)
{
    if (v->t == J_U64) {
        *out = v->u;
        return true;
    }
    if (v->t == J_I64 && v->i >= 0) {
        *out = (uint64_t)v->i;
        return true;
    }
    return false;
}

static int kcmp(const void *a, const void *b)
{
    const char *x = **(const char *const *const *)a, *y = **(const char *const *const *)b;
    return strcmp(x, y);
}

static void indent(ge_ds *d, size_t depth)
{
    for (size_t i = 0; i < depth; i++) ge_ds_cat(d, "  ");
}

/* serde_json::to_string_pretty (PrettyFormatter, deux espaces ; clés triées comme une BTreeMap). */
void jv_pretty(const jv *v, ge_ds *d, size_t depth)
{
    switch (v->t) {
    case J_NULL: ge_ds_cat(d, "null"); break;
    case J_BOOL: ge_ds_cat(d, v->b ? "true" : "false"); break;
    case J_U64: ge_ds_uint(d, v->u, 0, false); break;
    case J_I64: ge_ds_int(d, v->i, 0, false); break;
    case J_F64: ge_json_f64(d, v->f); break;
    case J_STR: ge_json_str(d, v->s, v->sl); break;
    case J_ARR:
        if (!v->n) {
            ge_ds_cat(d, "[]");
            break;
        }
        ge_ds_cat(d, "[\n");
        for (size_t i = 0; i < v->n; i++) {
            if (i) ge_ds_cat(d, ",\n");
            indent(d, depth + 1);
            jv_pretty(v->a[i], d, depth + 1);
        }
        ge_ds_ch(d, '\n');
        indent(d, depth);
        ge_ds_ch(d, ']');
        break;
    default: {
        if (!v->n) {
            ge_ds_cat(d, "{}");
            break;
        }
        /* ordre des octets des clés (BTreeMap<String, Value>) */
        const char ***ord = malloc(v->n * sizeof *ord);
        size_t *idx = malloc(v->n * sizeof *idx);
        if (!ord || !idx) abort();
        for (size_t i = 0; i < v->n; i++) ord[i] = (const char **)&v->k[i];
        qsort(ord, v->n, sizeof *ord, kcmp);
        for (size_t i = 0; i < v->n; i++) idx[i] = (size_t)(ord[i] - (const char **)v->k);
        ge_ds_cat(d, "{\n");
        for (size_t i = 0; i < v->n; i++) {
            if (i) ge_ds_cat(d, ",\n");
            indent(d, depth + 1);
            ge_json_str(d, v->k[idx[i]], strlen(v->k[idx[i]]));
            ge_ds_cat(d, ": ");
            jv_pretty(v->a[idx[i]], d, depth + 1);
        }
        ge_ds_ch(d, '\n');
        indent(d, depth);
        ge_ds_ch(d, '}');
        free(ord);
        free(idx);
    }
    }
}

/* ================================================================== erreurs, fichiers */

/* Message d'une io::Error : « {strerror} (os error N) ». */
static void io_err(ge_ds *e, int en)
{
    ge_ds_cat(e, strerror(en));
    ge_ds_cat(e, " (os error ");
    ge_ds_int(e, en, 0, false);
    ge_ds_ch(e, ')');
}

/* std::fs::read : octets (alloués), ou faux et l'erreur. */
static bool read_bytes(const char *path, char **out, size_t *n, ge_ds *err)
{
    *out = nullptr;
    *n = 0;
    FILE *f = fopen(path, "rb");
    if (!f) {
        io_err(err, errno);
        return false;
    }
    char *t = nullptr;
    size_t cap = 0, len = 0;
    for (;;) {
        if (len == cap) {
            size_t nc;
            if (ckd_mul(&nc, cap ? cap : (size_t)65536, (size_t)2)) {
                free(t);
                fclose(f);
                io_err(err, ENOMEM);
                return false;
            }
            char *q = realloc(t, nc + 1);
            if (!q) {
                free(t);
                fclose(f);
                io_err(err, ENOMEM);
                return false;
            }
            t = q;
            cap = nc;
        }
        size_t k = fread(t + len, 1, cap - len, f);
        len += k;
        if (k == 0) break;
    }
    if (ferror(f)) {
        int en = errno ? errno : EIO;
        free(t);
        fclose(f);
        io_err(err, en);
        return false;
    }
    if (fclose(f) != 0) {
        free(t);
        io_err(err, errno);
        return false;
    }
    t[len] = 0;
    *out = t;
    *n = len;
    return true;
}

/* String::from_utf8_lossy : U+FFFD par sous-suite maximale invalide. */
void gnet_utf8_lossy(const char *p, size_t len, ge_ds *out)
{
    const unsigned char *s = (const unsigned char *)p;
    size_t i = 0;
    while (i < len) {
        unsigned char c = s[i];
        size_t need;
        unsigned char lo = 0x80, hi = 0xbf;
        if (c < 0x80) {
            ge_ds_ch(out, (char)c);
            i++;
            continue;
        } else if (c >= 0xc2 && c <= 0xdf) {
            need = 1;
        } else if (c >= 0xe0 && c <= 0xef) {
            need = 2;
            if (c == 0xe0) lo = 0xa0;
            if (c == 0xed) hi = 0x9f;
        } else if (c >= 0xf0 && c <= 0xf4) {
            need = 3;
            if (c == 0xf0) lo = 0x90;
            if (c == 0xf4) hi = 0x8f;
        } else {
            ge_ds_cat(out, "\xef\xbf\xbd");
            i++;
            continue;
        }
        size_t j = 1;
        bool ok = true;
        for (; j <= need; j++) {
            if (i + j >= len) {
                ok = false;
                break;
            }
            unsigned char x = s[i + j];
            unsigned char l = j == 1 ? lo : 0x80, h = j == 1 ? hi : 0xbf;
            if (x < l || x > h) {
                ok = false;
                break;
            }
        }
        if (ok) {
            ge_ds_catn(out, p + i, need + 1);
            i += need + 1;
        } else {
            ge_ds_cat(out, "\xef\xbf\xbd");
            i += j;
        }
    }
}

/* textfile::read_lossy : texte (UTF-8, alloué) ou faux et l'io::Error. */
static bool read_lossy(const char *path, char **out, size_t *n, ge_ds *err)
{
    char *raw;
    size_t rn;
    if (!read_bytes(path, &raw, &rn, err)) return false;
    if (ge_utf8_valid(raw, rn)) {
        *out = raw;
        *n = rn;
        return true;
    }
    ge_ds d = {0};
    gnet_utf8_lossy(raw, rn, &d);
    free(raw);
    if (d.oom) {
        ge_ds_free(&d);
        io_err(err, ENOMEM);
        return false;
    }
    if (!d.s) ge_ds_cat(&d, "");
    *out = d.s;
    *n = d.len;
    return true;
}

static bool exists(const char *p)
{
    struct stat st;
    return stat(p, &st) == 0;
}

/* Path::join(d, f) puis to_string_lossy. */
static char *join(const char *d, const char *f)
{
    size_t dl = strlen(d), fl = strlen(f);
    char *r = malloc(dl + fl + 2);
    if (!r) abort();
    if (f[0] == '/' || dl == 0) {
        memcpy(r, f, fl + 1);
        return r;
    }
    memcpy(r, d, dl);
    size_t o = dl;
    if (d[dl - 1] != '/') r[o++] = '/';
    memcpy(r + o, f, fl + 1);
    return r;
}

/* ================================================================== options */

static char *xstrdup(const char *s)
{
    char *r = strdup(s);
    if (!r) abort();
    return r;
}

static void push(char ***v, size_t *n, const char *s)
{
    char **nv = realloc(*v, (*n + 1) * sizeof **v);
    if (!nv) abort();
    *v = nv;
    (*v)[(*n)++] = xstrdup(s);
}

void gnet_args_free(gnet_args *p)
{
    for (size_t i = 0; i < p->n_obs; i++) free(p->obs[i]);
    for (size_t i = 0; i < p->n_nav; i++) free(p->nav[i]);
    free(p->obs);
    free(p->nav);
    free(p->coords);
    free(p->atx);
    free(p->truth);
    free(p->systems);
    free(p->json);
    free(p->corrections);
    memset(p, 0, sizeof *p);
}

static bool number(const char *name, const char *v, double *out, ge_ds *err)
{
    double x;
    if (ge_parse_f64(ge_sv_cstr(v), &x) && isfinite(x)) {
        *out = x;
        return true;
    }
    ge_ds_cat(err, name);
    ge_ds_cat(err, " : nombre attendu, lu « ");
    ge_ds_cat(err, v);
    ge_ds_cat(err, " »");
    return false;
}

static int cmp_path(const void *a, const void *b)
{
    /* PathBuf::cmp dans un même dossier : noms comparés octet à octet */
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

/* Path::extension == "obs" (nom qui ne commence pas par « . » seul). */
static bool ext_obs(const char *name)
{
    const char *dot = strrchr(name, '.');
    return dot && dot != name && !strcmp(dot + 1, "obs");
}

int gnet_parse_args(int argc, char *const *argv, gnet_args *p, ge_ds *err)
{
    memset(p, 0, sizeof *p);
    char *dir = nullptr;
    int i = 0;
    while (i < argc) {
        const char *name = argv[i];
        if (!strcmp(name, "--approx")) {
            p->approx = true;
            i++;
            continue;
        }
        if (i + 1 >= argc) {
            ge_ds_cat(err, name);
            ge_ds_cat(err, " : valeur manquante\n");
            ge_ds_cat(err, USAGE);
            goto fail;
        }
        const char *v = argv[i + 1];
        if (!strcmp(name, "--dir")) {
            free(dir);
            dir = xstrdup(v);
        } else if (!strcmp(name, "--obs")) {
            push(&p->obs, &p->n_obs, v);
        } else if (!strcmp(name, "--nav")) {
            push(&p->nav, &p->n_nav, v);
        } else if (!strcmp(name, "--coords")) {
            free(p->coords);
            p->coords = xstrdup(v);
        } else if (!strcmp(name, "--atx")) {
            free(p->atx);
            p->atx = xstrdup(v);
        } else if (!strcmp(name, "--truth")) {
            free(p->truth);
            p->truth = xstrdup(v);
        } else if (!strcmp(name, "--max-km")) {
            if (!number(name, v, &p->max_km, err)) goto fail;
            p->has_max_km = true;
        } else if (!strcmp(name, "--elev")) {
            if (!number(name, v, &p->elev, err)) goto fail;
            p->has_elev = true;
        } else if (!strcmp(name, "--systems")) {
            free(p->systems);
            p->systems = xstrdup(v);
        } else if (!strcmp(name, "--start")) {
            if (!number(name, v, &p->start, err)) goto fail;
            p->has_start = true;
        } else if (!strcmp(name, "--end")) {
            if (!number(name, v, &p->end, err)) goto fail;
            p->has_end = true;
        } else if (!strcmp(name, "--l2")) {
            if (!strcmp(v, "declare")) {
                p->l2_by_tracking = false;
            } else if (!strcmp(v, "suivi")) {
                p->l2_by_tracking = true;
            } else {
                ge_ds_cat(err, "--l2 : « declare » ou « suivi » attendu, lu « ");
                ge_ds_cat(err, v);
                ge_ds_cat(err, " »");
                goto fail;
            }
            p->has_l2 = true;
        } else if (!strcmp(name, "--json")) {
            free(p->json);
            p->json = xstrdup(v);
        } else if (!strcmp(name, "--corrections")) {
            free(p->corrections);
            p->corrections = xstrdup(v);
        } else {
            ge_ds_cat(err, "option inconnue : ");
            ge_ds_cat(err, name);
            ge_ds_ch(err, '\n');
            ge_ds_cat(err, USAGE);
            goto fail;
        }
        i += 2;
    }
    if (dir) {
        DIR *d = opendir(dir);
        if (!d) {
            ge_ds_cat(err, dir);
            ge_ds_cat(err, " : ");
            io_err(err, errno);
            goto fail;
        }
        char **found = nullptr;
        size_t nf = 0;
        struct dirent *e;
        while ((e = readdir(d))) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            if (ext_obs(e->d_name)) {
                char *j = join(dir, e->d_name);
                ge_ds lossy = {0};
                gnet_utf8_lossy(j, strlen(j), &lossy);
                free(j);
                push(&found, &nf, lossy.s ? lossy.s : "");
                ge_ds_free(&lossy);
            }
        }
        if (closedir(d) != 0) {
            /* rien : les entrées sont lues */
        }
        if (nf) qsort(found, nf, sizeof *found, cmp_path);
        for (size_t k = 0; k < nf; k++) {
            push(&p->obs, &p->n_obs, found[k]);
            free(found[k]);
        }
        free(found);
        if (!p->n_nav) {
            char *f = join(dir, "brdc.nav");
            push(&p->nav, &p->n_nav, f);
            free(f);
        }
        if (!p->coords) p->coords = join(dir, "coordonnees.csv");
        char *t = join(dir, "truth.json");
        if (!p->truth && exists(t)) {
            p->truth = t;
            t = nullptr;
        }
        free(t);
    }
    if (p->n_obs < 2) {
        ge_ds_cat(err, "il faut au moins deux bases (--obs)\n");
        ge_ds_cat(err, USAGE);
        goto fail;
    }
    if (!p->n_nav) {
        ge_ds_cat(err, "éphémérides manquantes (--nav)\n");
        ge_ds_cat(err, USAGE);
        goto fail;
    }
    if (!p->coords && !p->approx) {
        ge_ds_cat(err, "coordonnées manquantes (--coords, ou --approx pour un essai)\n");
        ge_ds_cat(err, USAGE);
        goto fail;
    }
    free(dir);
    return 0;
fail:
    free(dir);
    gnet_args_free(p);
    return -1;
}

/* ================================================================== textes */

/* Point de code suivant (UTF-8 valide supposé ; octet invalide : lui-même). */
static uint32_t next_cp(const char *s, size_t n, size_t *i)
{
    const unsigned char *u = (const unsigned char *)s;
    unsigned char c = u[*i];
    size_t k = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
    if (*i + k > n) k = 1;
    uint32_t v = k == 1 ? c : (uint32_t)(c & (k == 2 ? 0x1F : k == 3 ? 0x0F : 0x07));
    for (size_t j = 1; j < k; j++) v = (v << 6) | (u[*i + j] & 0x3Fu);
    *i += k;
    return v;
}

static void put_cp(ge_ds *d, uint32_t c)
{
    char b[4];
    size_t n;
    if (c < 0x80) {
        b[0] = (char)c;
        n = 1;
    } else if (c < 0x800) {
        b[0] = (char)(0xC0 | (c >> 6));
        b[1] = (char)(0x80 | (c & 0x3F));
        n = 2;
    } else if (c < 0x10000) {
        b[0] = (char)(0xE0 | (c >> 12));
        b[1] = (char)(0x80 | ((c >> 6) & 0x3F));
        b[2] = (char)(0x80 | (c & 0x3F));
        n = 3;
    } else {
        b[0] = (char)(0xF0 | (c >> 18));
        b[1] = (char)(0x80 | ((c >> 12) & 0x3F));
        b[2] = (char)(0x80 | ((c >> 6) & 0x3F));
        b[3] = (char)(0x80 | (c & 0x3F));
        n = 4;
    }
    ge_ds_catn(d, b, n);
}

/* char::to_uppercase pour l'ASCII, le latin-1 et le latin étendu A (ß → « SS ») ; les autres
 * caractères gardés (voir le README : écart sur les noms de station hors de ces blocs). */
static void upper_cp(ge_ds *d, uint32_t c)
{
    if (c >= 'a' && c <= 'z') {
        put_cp(d, c - 32);
    } else if (c == 0xDF) {
        ge_ds_cat(d, "SS");
    } else if ((c >= 0xE0 && c <= 0xFE && c != 0xF7)) {
        put_cp(d, c - 32);
    } else if (c == 0xFF) {
        put_cp(d, 0x178);
    } else if (c == 0xB5) {
        put_cp(d, 0x39C);
    } else if (c >= 0x100 && c <= 0x17F && c != 0x130 && c != 0x131 && c != 0x138 && c != 0x149 && c != 0x17F) {
        /* paires majuscule/minuscule : minuscule impaire sauf dans 0x139..0x148 et 0x179..0x17E */
        bool odd_lower = !((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E));
        if (odd_lower ? (c & 1) : !(c & 1)) put_cp(d, c - 1);
        else put_cp(d, c);
    } else if (c == 0x131) {
        put_cp(d, 'I');
    } else if (c == 0x17F) {
        put_cp(d, 'S');
    } else {
        put_cp(d, c);
    }
}

/* code4 : trim, quatre premiers caractères, en majuscules. */
void gnet_code4(const char *s, size_t n, ge_ds *out)
{
    ge_sv t = ge_sv_trim(ge_sv_of(s, n));
    size_t i = 0, k = 0;
    while (i < t.n && k < 4) {
        uint32_t c = next_cp(t.p, t.n, &i);
        upper_cp(out, c);
        k++;
    }
    if (!out->s) ge_ds_cat(out, "");
}

int gnet_parse_systems(const char *s, gc_constellation *out, size_t *n, ge_ds *err)
{
    *n = 0;
    size_t i = 0, sl = strlen(s);
    while (i < sl) {
        size_t st = i;
        uint32_t c = next_cp(s, sl, &i);
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'))) continue;
        uint32_t up = c >= 'a' ? c - 32 : c;
        gc_constellation sys;
        if (gc_sys_from_letter(up, &sys) != GC_OK || sys == GC_GLONASS) {
            ge_ds_cat(err, "constellation non traitée : ");
            ge_ds_catn(err, s + st, i - st);
            return -1;
        }
        bool dup = false;
        for (size_t k = 0; k < *n; k++)
            if (out[k] == sys) dup = true;
        if (!dup && *n < GE_NET_MAX_SYS) out[(*n)++] = sys;
    }
    if (!*n) {
        ge_ds_cat(err, "aucune constellation dans « ");
        ge_ds_cat(err, s);
        ge_ds_cat(err, " »");
        return -1;
    }
    return 0;
}

static int coord_cmp(const void *a, const void *b)
{
    return strcmp(((const gnet_coord *)a)->name, ((const gnet_coord *)b)->name);
}

void gnet_coords_free(gnet_coord *c, size_t n)
{
    for (size_t i = 0; i < n; i++) free(c[i].name);
    free(c);
}

int gnet_parse_coords(const char *text, size_t n, gnet_coord **out, size_t *nout, ge_ds *err)
{
    *out = nullptr;
    *nout = 0;
    gnet_coord *c = nullptr;
    size_t nc = 0;
    ge_lines it;
    ge_lines_init(&it, text, n);
    ge_sv line;
    while (ge_lines_next(&it, &line)) {
        const char *hash = memchr(line.p, '#', line.n);
        ge_sv l = ge_sv_trim(ge_sv_of(line.p, hash ? (size_t)(hash - line.p) : line.n));
        if (!l.n) continue;
        /* split(',') puis trim */
        ge_sv f[4];
        size_t nf = 0, pos = 0;
        ge_sv first = {0};
        double xyz[3];
        size_t nx = 0;
        while (pos <= l.n) {
            const char *comma = memchr(l.p + pos, ',', l.n - pos);
            size_t e = comma ? (size_t)(comma - l.p) : l.n;
            ge_sv fld = ge_sv_trim(ge_sv_of(l.p + pos, e - pos));
            if (nf == 0) first = fld;
            else if (nf <= 3) {
                double v;
                if (ge_parse_f64(fld, &v) && nx < 3) xyz[nx++] = v;
            }
            if (nf < 4) f[nf] = fld;
            nf++;
            if (!comma) break;
            pos = e + 1;
        }
        (void)f;
        /* f[0].to_lowercase() == « station » ou « nom » (ASCII : aucun autre caractère ne s'y
         * réduit) */
        char low[16];
        if (first.n < sizeof low) {
            for (size_t k = 0; k < first.n; k++) {
                char ch = first.p[k];
                low[k] = ch >= 'A' && ch <= 'Z' ? (char)(ch + 32) : ch;
            }
            low[first.n] = 0;
            if (!strcmp(low, "station") || !strcmp(low, "nom")) continue;
        }
        if (nx != 3) {
            ge_ds_cat(err, "coordonnées illisibles : « ");
            ge_ds_catn(err, l.p, l.n);
            ge_ds_cat(err, " » (attendu : station,x,y,z)");
            gnet_coords_free(c, nc);
            return -1;
        }
        ge_ds code = {0};
        gnet_code4(first.p, first.n, &code);
        size_t k = 0;
        while (k < nc && strcmp(c[k].name, code.s)) k++;
        if (k == nc) {
            gnet_coord *ncv = realloc(c, (nc + 1) * sizeof *c);
            if (!ncv) abort();
            c = ncv;
            c[nc].name = code.s;
            nc++;
        } else {
            ge_ds_free(&code);
        }
        memcpy(c[k].xyz, xyz, sizeof xyz);
    }
    if (nc) qsort(c, nc, sizeof *c, coord_cmp);
    *out = c;
    *nout = nc;
    return 0;
}

/* Debug d'une chaîne (format!("{:?}")) : guillemets, \" \\ \n \r \t \0, autres contrôles en
 * \u{x}. */
static void debug_str(ge_ds *d, const char *s)
{
    ge_ds_ch(d, '"');
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        switch (*p) {
        case '"': ge_ds_cat(d, "\\\""); break;
        case '\\': ge_ds_cat(d, "\\\\"); break;
        case '\n': ge_ds_cat(d, "\\n"); break;
        case '\r': ge_ds_cat(d, "\\r"); break;
        case '\t': ge_ds_cat(d, "\\t"); break;
        default:
            if (*p < 0x20 || *p == 0x7f) {
                char b[16];
                snprintf(b, sizeof b, "\\u{%x}", *p);
                ge_ds_cat(d, b);
            } else {
                ge_ds_ch(d, (char)*p);
            }
        }
    }
    ge_ds_ch(d, '"');
}

/* ================================================================== calcul */

typedef struct {
    char *file;
    char *name;
    ge_rinex_obs rinex;
    ge_net_station station;
    char *receiver;
    bool coords_published;
    const ge_antenna_model *model; /* calibration trouvée dans l'ANTEX */
} base;

static double gps_seconds(ge_epoch t)
{
    int64_t w;
    double tow;
    ge_epoch_to_gps(t, &w, &tow);
    return (double)w * 604800.0 + tow;
}

static double pct(uint64_t part, uint64_t total)
{
    return total == 0 ? 0.0 : 100.0 * (double)part / (double)total;
}

/* Mémoire du processus (Mo) : VmRSS et VmHWM de /proc/self/status. */
static bool memory_mb(double *rss, double *hwm)
{
    char *t;
    size_t n;
    ge_ds e = {0};
    bool ok = read_bytes("/proc/self/status", &t, &n, &e);
    ge_ds_free(&e);
    if (!ok) return false;
    bool got[2] = {false, false};
    ge_lines it;
    ge_lines_init(&it, t, n);
    ge_sv l;
    while (ge_lines_next(&it, &l)) {
        for (int k = 0; k < 2; k++) {
            const char *key = k ? "VmHWM:" : "VmRSS:";
            if (got[k] || !ge_sv_starts_with(l, key)) continue;
            ge_ws_iter w = ge_ws(l);
            ge_sv tok;
            double kb;
            if (ge_ws_next(&w, &tok) && ge_ws_next(&w, &tok) && ge_parse_f64(tok, &kb)) {
                *(k ? hwm : rss) = kb / 1024.0;
                got[k] = true;
            }
        }
    }
    free(t);
    return got[0] && got[1];
}

static const char *l2_letter(ge_l2_code c) { return c == GE_L2_PY ? "W" : "C"; }

static const char *sys_name(gc_constellation s)
{
    static const char *const n[GC_N_CONSTELLATIONS] = {"gps", "glonass", "galileo", "sbas", "qzss", "beidou", "navic"};
    return (int)s >= 0 && (int)s < GC_N_CONSTELLATIONS ? n[s] : "";
}

static jv *systems_json(const gc_constellation *s, size_t n)
{
    jv *a = jv_arr();
    for (size_t i = 0; i < n; i++) jv_push(a, jv_str(sys_name(s[i])));
    return a;
}

static jv *ar_json(const ge_ar_config *c)
{
    jv *o = jv_obj();
    jv_set(o, "enabled", jv_bool(c->enabled));
    jv_set(o, "ratio_threshold", jv_f64(c->ratio_threshold));
    jv_set(o, "min_success_rate", jv_f64(c->min_success_rate));
    jv_set(o, "consistency_alpha", jv_f64(c->consistency_alpha));
    jv_set(o, "consistency_tolerance_cycles", jv_f64(c->consistency_tolerance_cycles));
    jv_set(o, "max_resid_sigma", jv_f64(c->max_resid_sigma));
    jv_set(o, "max_exclusions", jv_u64(c->max_exclusions));
    jv_set(o, "max_search_iter", jv_u64(c->max_search_iter));
    jv_set(o, "min_elevation_deg", jv_f64(c->min_elevation_deg));
    jv_set(o, "min_arc_epochs", jv_u64(c->min_arc_epochs));
    jv_set(o, "min_arc_step_s", jv_f64(c->min_arc_step_s));
    jv_set(o, "min_amb", jv_u64(c->min_amb));
    jv_set(o, "max_pos_var_ratio", jv_f64(c->max_pos_var_ratio));
    jv_set(o, "max_pos_sigma_h_m", jv_f64(c->max_pos_sigma_h_m));
    jv_set(o, "max_pos_sigma_u_m", jv_f64(c->max_pos_sigma_u_m));
    jv_set(o, "max_var_cycles2", jv_f64(c->max_var_cycles2));
    jv_set(o, "hold", jv_bool(c->hold));
    jv_set(o, "hold_min_epochs", jv_u64(c->hold_min_epochs));
    jv_set(o, "hold_sigma_cycles", jv_f64(c->hold_sigma_cycles));
    jv_set(o, "systems", systems_json(c->systems, c->n_systems));
    return o;
}

static jv *config_json(const ge_net_config *c)
{
    jv *o = jv_obj();
    jv_set(o, "systems", systems_json(c->systems, c->n_systems));
    jv_set(o, "elevation_mask_deg", jv_f64(c->elevation_mask_deg));
    jv_set(o, "max_link_km", jv_f64(c->max_link_km));
    jv *so = jv_arr();
    for (size_t i = 0; i < c->n_surveillance_only; i++)
        jv_push(so, jv_strn(c->surveillance_only[i].s, c->surveillance_only[i].n));
    jv_set(o, "surveillance_only", so);
    jv *sl = jv_arr();
    for (size_t i = 0; i < c->n_surveillance_links; i++) {
        jv *p = jv_arr();
        jv_push(p, jv_strn(c->surveillance_links[i].a.s, c->surveillance_links[i].a.n));
        jv_push(p, jv_strn(c->surveillance_links[i].b.s, c->surveillance_links[i].b.n));
        jv_push(sl, p);
    }
    jv_set(o, "surveillance_links", sl);
    jv_set(o, "sigma_phase_m", jv_f64(c->sigma_phase_m));
    jv_set(o, "sigma_code_m", jv_f64(c->sigma_code_m));
    jv_set(o, "orbit_sigma_m", jv_f64(c->orbit_sigma_m));
    jv_set(o, "corr_time_s", jv_f64(c->corr_time_s));
    jv_set(o, "wl_min_epochs", jv_u64(c->wl_min_epochs));
    jv_set(o, "wl_min_span_s", jv_f64(c->wl_min_span_s));
    jv_set(o, "nl_min_span_s", jv_f64(c->nl_min_span_s));
    jv_set(o, "nl_hold_span_s", jv_f64(c->nl_hold_span_s));
    jv_set(o, "wl_monitor", jv_bool(c->wl_monitor));
    jv_set(o, "wl", ar_json(&c->wl));
    jv_set(o, "nl", ar_json(&c->nl));
    jv_set(o, "zwd_sigma_m", jv_f64(c->zwd_sigma_m));
    jv_set(o, "zwd_diff_sigma_m", jv_f64(c->zwd_diff_sigma_m));
    jv_set(o, "zwd_diff_per_m", jv_f64(c->zwd_diff_per_m));
    jv_set(o, "zwd_diff_per_height_m", jv_f64(c->zwd_diff_per_height_m));
    jv_set(o, "zwd_walk", jv_f64(c->zwd_walk));
    jv_set(o, "gf_slip_m", jv_f64(c->gf_slip_m));
    jv_set(o, "gf_slip_rate", jv_f64(c->gf_slip_rate));
    jv_set(o, "max_gap_s", jv_f64(c->max_gap_s));
    jv_set(o, "nl_release_m", jv_f64(c->nl_release_m));
    jv_set(o, "l2_by_tracking", jv_bool(c->l2_by_tracking));
    return o;
}

static jv *fopt(bool has, double v) { return has ? jv_f64(v) : jv_null(); }

static jv *link_stats_json(const ge_link_stats *s)
{
    jv *o = jv_obj();
    jv_set(o, "epochs", jv_u64(s->epochs));
    jv_set(o, "sat_epochs", jv_u64(s->sat_epochs));
    jv_set(o, "wl_sat_epochs", jv_u64(s->wl_sat_epochs));
    jv_set(o, "nl_sat_epochs", jv_u64(s->nl_sat_epochs));
    jv_set(o, "closed_sat_epochs", jv_u64(s->closed_sat_epochs));
    jv_set(o, "first_wl_s", fopt(s->has_first_wl_s, s->first_wl_s));
    jv_set(o, "first_nl_s", fopt(s->has_first_nl_s, s->first_nl_s));
    jv_set(o, "wl_fixed", jv_u64(s->wl_fixed));
    jv_set(o, "nl_fixed", jv_u64(s->nl_fixed));
    jv_set(o, "slips", jv_u64(s->slips));
    jv_set(o, "wl_released", jv_u64(s->wl_released));
    jv_set(o, "nl_released", jv_u64(s->nl_released));
    jv_set(o, "closure_resets", jv_u64(s->closure_resets));
    jv *r = jv_obj();
    for (int k = 0; k < GE_NET_N_REFUSAL_KINDS; k++)
        if (s->nl_refusals[k]) jv_set(r, ge_refusal_kind_name((ge_ar_refusal_kind)k), jv_u64(s->nl_refusals[k]));
    jv_set(o, "nl_refusals", r);
    return o;
}

static jv *truth_json(const ge_truth_stats *t)
{
    jv *o = jv_obj();
    jv_set(o, "wl_checked", jv_u64(t->wl_checked));
    jv_set(o, "wl_wrong", jv_u64(t->wl_wrong));
    jv_set(o, "nl_checked", jv_u64(t->nl_checked));
    jv_set(o, "nl_wrong", jv_u64(t->nl_wrong));
    jv_set(o, "nl_wrong_closed", jv_u64(t->nl_wrong_closed));
    jv_set(o, "corrections", jv_u64(t->corrections));
    jv_set(o, "iono_rms_m", jv_f64(t->iono_rms_m));
    jv_set(o, "iono_max_m", jv_f64(t->iono_max_m));
    jv_set(o, "nondisp_rms_m", jv_f64(t->nondisp_rms_m));
    jv_set(o, "nondisp_max_m", jv_f64(t->nondisp_max_m));
    jv_set(o, "iono_truth_rms_m", jv_f64(t->iono_truth_rms_m));
    jv_set(o, "nondisp_truth_rms_m", jv_f64(t->nondisp_truth_rms_m));
    jv_set(o, "iono_max_sigma", jv_f64(t->iono_max_sigma));
    jv_set(o, "nondisp_max_sigma", jv_f64(t->nondisp_max_sigma));
    jv_set(o, "iono_chi2", jv_f64(t->iono_chi2));
    jv_set(o, "nondisp_chi2", jv_f64(t->nondisp_chi2));
    return o;
}

/* by_sys : { lettre : [voie large, voie étroite] } (BTreeMap<Sys> puis clés en lettres). */
static jv *by_sys(const bool *has, const uint64_t (*v)[2])
{
    jv *o = jv_obj();
    for (int s = 0; s < GE_NET_MAX_SYS; s++) {
        if (!has[s]) continue;
        char k[2] = {gc_sys_letter((gc_constellation)s), 0};
        jv *a = jv_arr();
        jv_push(a, jv_u64(v[s][0]));
        jv_push(a, jv_u64(v[s][1]));
        jv_set(o, k, a);
    }
    return o;
}

/* Bandes et codes de phase déclarés par l'en-tête (phase_bands, phase_codes). */
static void bands_codes(const ge_rinex_obs_header *h, ge_net_station *st)
{
    for (size_t i = 0; i < h->n_obs_types; i++) {
        const ge_obs_types *t = &h->obs_types[i];
        int sys = (int)t->sys;
        uint32_t mask = 0;
        if (sys < 0 || sys >= GE_NET_MAX_SYS) continue;
        for (size_t j = 0; j < t->n; j++) {
            const ge_string *c = &t->types[j];
            if (c->len < 2 || c->s[0] != 'L') continue;
            unsigned char dg = (unsigned char)c->s[1];
            if (dg < '0' || dg > '9') continue;
            uint8_t b = (uint8_t)(dg - '0');
            mask |= 1u << b;
            if (c->len <= 2) continue;
            ge_phase_codes *pc = nullptr;
            for (size_t k = 0; k < st->n_phase_codes; k++)
                if (st->phase_codes[k].sys == t->sys && st->phase_codes[k].band == b) pc = &st->phase_codes[k];
            if (!pc) {
                if (st->n_phase_codes >= GE_NET_MAX_PHASE_CODES) continue;
                pc = &st->phase_codes[st->n_phase_codes++];
                *pc = (ge_phase_codes){.sys = t->sys, .band = b};
            }
            unsigned char a = (unsigned char)c->s[2];
            if (a < 128) pc->chars[a / 64] |= UINT64_C(1) << (a % 64);
        }
        if (mask) {
            st->has_bands[sys] = true;
            st->bands[sys] = mask;
        }
    }
}

static char *trimmed(const ge_string *s)
{
    ge_sv t = ge_sv_trim(ge_sv_of(s->s ? s->s : "", s->len));
    char *r = malloc(t.n + 1);
    if (!r) abort();
    if (t.n) memcpy(r, t.p, t.n);
    r[t.n] = 0;
    return r;
}

/* Path::file_stem. */
static void file_stem(const char *f, ge_ds *out)
{
    const char *base = strrchr(f, '/');
    base = base ? base + 1 : f;
    size_t l = strlen(base);
    while (l > 0 && base[l - 1] == '/') l--;
    const char *dot = nullptr;
    for (size_t i = l; i > 0; i--)
        if (base[i - 1] == '.') {
            dot = base + i - 1;
            break;
        }
    size_t sl = dot && dot != base && !(l == 2 && base[0] == '.' && base[1] == '.') ? (size_t)(dot - base) : l;
    ge_ds_catn(out, base, sl);
    if (!out->s) ge_ds_cat(out, "");
}

static int64_t epoch_key(ge_epoch t) { return t.sec * 1000 + (int64_t)round(t.frac * 1000.0); }

typedef struct {
    int64_t k;
    ge_epoch t;
    size_t rank; /* ordre d'arrivée : la première occurrence d'une clé est gardée */
} tkey;

static int tkey_cmp(const void *a, const void *b)
{
    const tkey *x = a, *y = b;
    if (x->k != y->k) return (x->k > y->k) - (x->k < y->k);
    return (x->rank > y->rank) - (x->rank < y->rank);
}

static int dbl_cmp(const void *a, const void *b)
{
    /* f64::total_cmp (jamais de NaN ici : différences d'époques) */
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

static void err_file(ge_ds *err, const char *f, const char *msg, size_t n)
{
    ge_ds_cat(err, f);
    ge_ds_cat(err, " : ");
    ge_ds_catn(err, msg, n);
}

int gnet_run(const gnet_args *p, jv **report, bool *accepted, ge_ds *err)
{
    *report = nullptr;
    *accepted = false;
    int rc = -1;
    gnet_coord *coords = nullptr;
    size_t ncoords = 0;
    ge_antex atx = {0};
    bool has_atx = false;
    ge_nav_store nav;
    ge_nav_store_new(&nav);
    base *bases = nullptr;
    size_t nb = 0;
    char **notes = nullptr;
    size_t nnotes = 0;
    ge_network_truth truth = {0};
    bool has_truth = false;
    ge_net_core core = {0};
    bool has_core = false;
    tkey *times = nullptr;
    size_t nt = 0;
    double *steps = nullptr;
    ge_ds csv = {0};
    if (p->coords) {
        char *t;
        size_t n;
        if (!read_lossy(p->coords, &t, &n, err)) goto out;
        ge_ds e = {0};
        int r = gnet_parse_coords(t, n, &coords, &ncoords, &e);
        free(t);
        if (r != 0) {
            err_file(err, p->coords, e.s ? e.s : "", e.len);
            ge_ds_free(&e);
            goto out;
        }
        ge_ds_free(&e);
    }
    if (p->atx) {
        char *t;
        size_t n;
        if (!read_lossy(p->atx, &t, &n, err)) goto out;
        int r = ge_parse_antex(t, n, &atx);
        free(t);
        if (r != GC_OK) {
            /* parse_antex ne rend d'erreur que sur un fichier qui n'est pas un ANTEX */
            err_file(err, p->atx, "format non reconnu : ANTEX", strlen("format non reconnu : ANTEX"));
            goto out;
        }
        has_atx = true;
    }
    for (size_t i = 0; i < p->n_nav; i++) {
        char *t;
        size_t n, added;
        if (!read_lossy(p->nav[i], &t, &n, err)) goto out;
        ge_string e = {0};
        int r = ge_parse_rinex_nav(t, n, &nav, &added, &e);
        free(t);
        if (r != GC_OK) {
            err_file(err, p->nav[i], e.s ? e.s : "", e.len);
            ge_string_free(&e);
            goto out;
        }
        ge_string_free(&e);
    }
    for (size_t i = 0; i < p->n_obs; i++) {
        const char *f = p->obs[i];
        char *t;
        size_t n;
        if (!read_lossy(f, &t, &n, err)) goto out;
        ge_rinex_obs rx = {0};
        ge_string e = {0};
        int r = ge_parse_rinex_obs(t, n, &rx, &e);
        free(t);
        if (r != GC_OK) {
            err_file(err, f, e.s ? e.s : "", e.len);
            ge_string_free(&e);
            ge_rinex_obs_free(&rx);
            goto out;
        }
        ge_string_free(&e);
        /* fenêtre */
        size_t keep = 0;
        for (size_t k = 0; k < rx.n_epochs; k++) {
            double g = gps_seconds(rx.epochs[k].t);
            bool in = (!p->has_start || g >= p->start) && (!p->has_end || g <= p->end);
            if (in) {
                if (keep != k) rx.epochs[keep] = rx.epochs[k];
                keep++;
            } else {
                ge_epoch_obs_free(&rx.epochs[k]);
            }
        }
        rx.n_epochs = keep;
        const ge_rinex_obs_header *h = &rx.header;
        ge_ds name = {0};
        gnet_code4(h->marker.s ? h->marker.s : "", h->marker.len, &name);
        if (!name.len) {
            ge_ds stem = {0};
            file_stem(f, &stem);
            ge_ds_free(&name);
            gnet_code4(stem.s, stem.len, &name);
            ge_ds_free(&stem);
        }
        const gnet_coord *cx = nullptr;
        for (size_t k = 0; k < ncoords; k++)
            if (!strcmp(coords[k].name, name.s)) cx = &coords[k];
        double marker[3];
        bool published;
        ge_ds note = {0};
        if (cx) {
            memcpy(marker, cx->xyz, sizeof marker);
            published = true;
        } else if (h->has_approx_xyz && p->approx) {
            memcpy(marker, h->approx_xyz, sizeof marker);
            published = false;
        } else {
            ge_ds_cat(&note, name.s);
            ge_ds_cat(&note, " : absente des coordonnées, écartée (");
            ge_ds_cat(&note, f);
            ge_ds_ch(&note, ')');
            goto skip;
        }
        bool dup = false;
        for (size_t k = 0; k < nb; k++)
            if (!strcmp(bases[k].name, name.s)) dup = true;
        if (dup) {
            ge_ds_cat(&note, name.s);
            ge_ds_cat(&note, " : en double, ");
            ge_ds_cat(&note, f);
            ge_ds_cat(&note, " écarté");
            goto skip;
        }
        if (!rx.n_epochs) {
            ge_ds_cat(&note, name.s);
            ge_ds_cat(&note, " : aucune époque dans la fenêtre, écartée");
            goto skip;
        }
        base *nbv = realloc(bases, (nb + 1) * sizeof *bases);
        if (!nbv) abort();
        bases = nbv;
        base *b = &bases[nb++];
        memset(b, 0, sizeof *b);
        b->file = xstrdup(f);
        b->name = name.s;
        name.s = nullptr;
        b->rinex = rx;
        b->coords_published = published;
        b->receiver = trimmed(&b->rinex.header.receiver_type);
        continue;
    skip:
        push(&notes, &nnotes, note.s);
        ge_ds_free(&note);
        ge_ds_free(&name);
        ge_rinex_obs_free(&rx);
    }
    /* Stations (après les réallocations : les pointeurs vers les noms et les récepteurs sont
     * stables) */
    for (size_t i = 0; i < nb; i++) {
        base *b = &bases[i];
        const ge_rinex_obs_header *h = &b->rinex.header;
        double marker[3];
        const gnet_coord *cx = nullptr;
        for (size_t k = 0; k < ncoords; k++)
            if (!strcmp(coords[k].name, b->name)) cx = &coords[k];
        if (cx) memcpy(marker, cx->xyz, sizeof marker);
        else memcpy(marker, h->approx_xyz, sizeof marker);
        ge_net_station_new(&b->station, b->name, strlen(b->name), marker);
        /* En-tête RINEX : (H, E, N) ; le cœur attend (E, N, H). */
        b->station.arp_enu[0] = h->antenna_delta_hen[1];
        b->station.arp_enu[1] = h->antenna_delta_hen[2];
        b->station.arp_enu[2] = h->antenna_delta_hen[0];
        b->station.receiver = b->receiver;
        b->station.receiver_len = strlen(b->receiver);
        bands_codes(h, &b->station);
        b->station.has_l2_tracked = true;
        for (size_t k = 0; k < b->rinex.n_epochs; k++) ge_l2_tracked_add(&b->station.l2_tracked, &b->rinex.epochs[k]);
        if (has_atx) {
            ge_sv ant = ge_sv_trim(ge_sv_of(h->antenna_type.s ? h->antenna_type.s : "", h->antenna_type.len));
            ge_antenna_match how;
            const ge_antenna_model *m =
                ge_antex_receiver_or_no_radome(&atx, ant.p, ant.n, h->antenna_serial.s ? h->antenna_serial.s : "",
                                               h->antenna_serial.len, &how);
            if (m && ant.n) {
                b->model = m;
                b->station.antenna = m;
            }
        }
    }
    if (nb < 2) {
        ge_ds_cat(err, "moins de deux bases utilisables : [");
        for (size_t i = 0; i < nnotes; i++) {
            if (i) ge_ds_cat(err, ", ");
            debug_str(err, notes[i]);
        }
        ge_ds_ch(err, ']');
        goto out;
    }
    bool all_ant = true;
    for (size_t i = 0; i < nb; i++)
        if (!bases[i].station.antenna) all_ant = false;
    bool antennas_applied = has_atx && all_ant;
    if (has_atx && !antennas_applied) {
        for (size_t i = 0; i < nb; i++) {
            if (bases[i].station.antenna) continue;
            ge_ds note = {0};
            ge_sv ant = ge_sv_trim(ge_sv_of(bases[i].rinex.header.antenna_type.s ? bases[i].rinex.header.antenna_type.s : "",
                                            bases[i].rinex.header.antenna_type.len));
            ge_ds_cat(&note, bases[i].name);
            ge_ds_cat(&note, " : antenne « ");
            ge_ds_catn(&note, ant.p, ant.n);
            ge_ds_cat(&note, " » absente de l'ANTEX ; aucune calibration appliquée au réseau");
            push(&notes, &nnotes, note.s ? note.s : "");
            ge_ds_free(&note);
        }
        for (size_t i = 0; i < nb; i++) bases[i].station.antenna = nullptr;
    }
    if (p->truth) {
        char *t;
        size_t n;
        if (!read_bytes(p->truth, &t, &n, err)) goto out;
        /* texte de serde_json d'abord : le moteur lit ce que serde accepte */
        ge_ds se = {0};
        int sr = gnet_truth_serde_check((const uint8_t *)t, n, &se);
        if (sr != 0 || se.oom) {
            free(t);
            if (sr == -2 || se.oom)
                ge_ds_cat(err, "memory allocation failed");
            else
                err_file(err, p->truth, se.s ? se.s : "", se.len);
            ge_ds_free(&se);
            goto out;
        }
        ge_ds_free(&se);
        ge_string e = {0};
        int r = ge_network_truth_from_json((const uint8_t *)t, n, &truth, &e);
        free(t);
        if (r != GC_OK) {
            err_file(err, p->truth, e.s ? e.s : "", e.len);
            ge_string_free(&e);
            goto out;
        }
        ge_string_free(&e);
        has_truth = true;
    }
    ge_net_config cfg;
    ge_net_config_default(&cfg);
    if (p->has_max_km) cfg.max_link_km = p->max_km;
    if (p->has_elev) cfg.elevation_mask_deg = p->elev;
    if (p->has_l2) cfg.l2_by_tracking = p->l2_by_tracking;
    if (p->systems) {
        gc_constellation sys[GE_NET_MAX_SYS];
        size_t ns;
        if (gnet_parse_systems(p->systems, sys, &ns, err) != 0) goto out;
        memcpy(cfg.systems, sys, ns * sizeof *sys);
        cfg.n_systems = ns;
        memcpy(cfg.wl.systems, sys, ns * sizeof *sys);
        cfg.wl.n_systems = ns;
        memcpy(cfg.nl.systems, sys, ns * sizeof *sys);
        cfg.nl.n_systems = ns;
    }
    /* Époques : la réunion des instants de toutes les bases, à la milliseconde (BTreeMap :
     * première occurrence de chaque clé). */
    for (size_t i = 0; i < nb; i++) {
        size_t add = bases[i].rinex.n_epochs, tot;
        if (ckd_add(&tot, nt, add)) abort();
        tkey *nt2 = realloc(times, (tot ? tot : 1) * sizeof *times);
        if (!nt2) abort();
        times = nt2;
        for (size_t k = 0; k < add; k++) {
            times[nt] = (tkey){epoch_key(bases[i].rinex.epochs[k].t), bases[i].rinex.epochs[k].t, nt};
            nt++;
        }
    }
    if (nt) qsort(times, nt, sizeof *times, tkey_cmp);
    {
        size_t u = 0;
        for (size_t i = 0; i < nt; i++)
            if (u == 0 || times[i].k != times[u - 1].k) times[u++] = times[i];
        nt = u;
    }
    steps = malloc((nt ? nt : 1) * sizeof *steps);
    if (!steps) abort();
    size_t nsteps = 0;
    for (size_t i = 0; i + 1 < nt; i++) steps[nsteps++] = ge_epoch_diff(times[i + 1].t, times[i].t);
    if (nsteps) qsort(steps, nsteps, sizeof *steps, dbl_cmp);
    double interval_s = nsteps ? steps[nsteps / 2] : 0.0;
    /* Un trou de trois époques (ou deux minutes à cadence lente) remet un satellite à zéro. */
    cfg.max_gap_s = fmax(cfg.max_gap_s, 3.5 * interval_s);
    ge_net_station *sts = malloc(nb * sizeof *sts);
    if (!sts) abort();
    for (size_t i = 0; i < nb; i++) sts[i] = bases[i].station;
    int cr = ge_net_core_new(&core, &cfg, sts, nb);
    free(sts);
    if (cr != GC_OK) {
        ge_ds_cat(err, "cœur réseau : mémoire");
        goto out;
    }
    has_core = true;
    if (!core.n_links) {
        ge_ds_cat(err, "aucune liaison de moins de ");
        ge_ds_disp(err, core.cfg.max_link_km);
        ge_ds_cat(err, " km entre ces bases");
        goto out;
    }
    ge_epoch truth_start = {0};
    if (has_truth) truth_start = ge_epoch_from_gps(truth.start_gps_week, truth.start_gps_tow);
    ge_truth_stats ts = {0};
    uint64_t failures = 0;
    size_t *cursor = calloc(nb, sizeof *cursor);
    const ge_epoch_obs **obs = calloc(nb, sizeof *obs);
    if (!cursor || !obs) abort();
    if (p->corrections)
        ge_ds_cat(&csv, "gps_s,base_a,base_b,sat,ref,wl,n1,iono_l1_m,non_dispersif_m,sigma_iono_m,"
                        "sigma_non_dispersif_m,ferme\n");
    double rss_before = 0, hwm_before = 0, rss_after = 0, hwm_after = 0;
    bool mem_before = memory_mb(&rss_before, &hwm_before);
    struct timespec c0, c1;
    if (clock_gettime(CLOCK_MONOTONIC, &c0) != 0) abort();
    for (size_t ti = 0; ti < nt; ti++) {
        int64_t k = times[ti].k;
        ge_epoch t = times[ti].t;
        for (size_t i = 0; i < nb; i++) {
            const ge_epoch_obs *e = nullptr;
            if (cursor[i] < bases[i].rinex.n_epochs && epoch_key(bases[i].rinex.epochs[cursor[i]].t) == k) {
                e = &bases[i].rinex.epochs[cursor[i]];
                cursor[i]++;
            }
            obs[i] = e;
        }
        ge_net_epoch out = {0};
        if (ge_net_core_process(&core, t, obs, nb, &nav, &out) != GC_OK) {
            ge_net_epoch_free(&out);
            free(cursor);
            free(obs);
            ge_ds_cat(err, "cœur réseau : mémoire");
            goto out;
        }
        failures += out.n_failures;
        if (has_truth) {
            double dt = ge_epoch_diff(t, truth_start);
            double kt = round(dt / truth.interval_s);
            if (kt >= 0.0 && fabs(dt - kt * truth.interval_s) < 1e-3)
                /* `kt as usize` sature (un pas de vérité minuscule donne un rang immense) */
                ge_truth_stats_compare(&ts, &core, &out, &truth, kt >= 18446744073709551616.0 ? SIZE_MAX : (size_t)kt);
        }
        if (p->corrections) {
            for (size_t li = 0; li < out.n_links; li++) {
                const ge_link_epoch *le = &out.links[li];
                const ge_net_link *l = &core.links[le->link];
                ge_dd_correction *dd = nullptr;
                size_t ndd = 0;
                if (ge_link_epoch_double_differences(le, &dd, &ndd) != GC_OK) abort();
                for (size_t q = 0; q < ndd; q++) {
                    char sa[16], sr[16];
                    gc_sat_format(dd[q].sat, sa, sizeof sa);
                    gc_sat_format(dd[q].reference, sr, sizeof sr);
                    ge_ds_fixed(&csv, gps_seconds(t), 0, 3);
                    ge_ds_ch(&csv, ',');
                    ge_ds_catn(&csv, core.stations[l->a].name, core.stations[l->a].name_len);
                    ge_ds_ch(&csv, ',');
                    ge_ds_catn(&csv, core.stations[l->b].name, core.stations[l->b].name_len);
                    ge_ds_ch(&csv, ',');
                    ge_ds_cat(&csv, sa);
                    ge_ds_ch(&csv, ',');
                    ge_ds_cat(&csv, sr);
                    ge_ds_ch(&csv, ',');
                    ge_ds_int(&csv, dd[q].wl, 0, false);
                    ge_ds_ch(&csv, ',');
                    ge_ds_int(&csv, dd[q].n1, 0, false);
                    double fl[4] = {dd[q].iono_m, dd[q].nondisp_m, dd[q].sigma_iono_m, dd[q].sigma_nondisp_m};
                    for (int z = 0; z < 4; z++) {
                        ge_ds_ch(&csv, ',');
                        ge_ds_fixed(&csv, fl[z], 0, 4);
                    }
                    ge_ds_cat(&csv, dd[q].closed ? ",1\n" : ",0\n");
                }
                free(dd);
            }
        }
        ge_net_epoch_free(&out);
    }
    free(cursor);
    free(obs);
    if (clock_gettime(CLOCK_MONOTONIC, &c1) != 0) abort();
    double cpu_s = (double)(c1.tv_sec - c0.tv_sec) + (double)(c1.tv_nsec - c0.tv_nsec) / 1e9;
    bool mem_after = memory_mb(&rss_after, &hwm_after);
    if (p->corrections) {
        if (csv.oom) abort();
        FILE *f = fopen(p->corrections, "wb");
        if (!f) {
            io_err(err, errno);
            goto out;
        }
        bool ok = (!csv.len || fwrite(csv.s, 1, csv.len, f) == csv.len);
        int en = errno;
        if (fclose(f) != 0 && ok) {
            ok = false;
            en = errno;
        }
        if (!ok) {
            io_err(err, en);
            goto out;
        }
    }
    /* Bilan. */
    jv *r = jv_obj();
    jv *stj = jv_arr();
    for (size_t i = 0; i < nb; i++) {
        const base *b = &bases[i];
        ge_geodetic g = ge_geodetic_from_ecef(b->station.marker);
        jv *o = jv_obj();
        jv_set(o, "name", jv_str(b->name));
        jv_set(o, "file", jv_str(b->file));
        jv_set(o, "receiver", jv_str(b->receiver));
        ge_sv ant = ge_sv_trim(ge_sv_of(b->rinex.header.antenna_type.s ? b->rinex.header.antenna_type.s : "",
                                        b->rinex.header.antenna_type.len));
        jv_set(o, "antenna", jv_strn(ant.p, ant.n));
        jv_set(o, "calibration", b->model ? jv_strn(b->model->name.s ? b->model->name.s : "", b->model->name.len) : jv_null());
        jv_set(o, "coords_published", jv_bool(b->coords_published));
        /* f64::to_degrees : x * (180 / π) */
        jv_set(o, "lat_deg", jv_f64(g.lat * 57.2957795130823208767981548141051703));
        jv_set(o, "lon_deg", jv_f64(g.lon * 57.2957795130823208767981548141051703));
        jv_set(o, "h_m", jv_f64(g.h));
        jv_set(o, "epochs", jv_u64(b->rinex.n_epochs));
        jv_push(stj, o);
    }
    jv_set(r, "stations", stj);
    uint64_t link_epochs = 0;
    jv *lkj = jv_arr();
    for (size_t li = 0; li < core.n_links; li++) {
        const ge_net_link *l = &core.links[li];
        const ge_link_stats *s = &l->stats;
        link_epochs += s->epochs;
        bool in_triangle = false;
        for (size_t q = 0; q < core.n_triangles; q++) {
            const size_t *st3 = core.triangles[q].stations;
            bool ha = st3[0] == l->a || st3[1] == l->a || st3[2] == l->a;
            bool hb = st3[0] == l->b || st3[1] == l->b || st3[2] == l->b;
            if (ha && hb) in_triangle = true;
        }
        ge_string sig = {0};
        if (ge_net_link_signals(l, &sig) != GC_OK) abort();
        jv *o = jv_obj();
        jv_set(o, "a", jv_strn(core.stations[l->a].name, core.stations[l->a].name_len));
        jv_set(o, "b", jv_strn(core.stations[l->b].name, core.stations[l->b].name_len));
        jv_set(o, "km", jv_f64(l->len_m / 1e3));
        jv_set(o, "dh_m", jv_f64(l->dh_m));
        jv_set(o, "signals", jv_strn(sig.s ? sig.s : "", sig.len));
        ge_string_free(&sig);
        jv_set(o, "in_triangle", jv_bool(in_triangle));
        jv_set(o, "wl_pct", jv_f64(pct(s->wl_sat_epochs, s->sat_epochs)));
        jv_set(o, "nl_pct", jv_f64(pct(s->nl_sat_epochs, s->sat_epochs)));
        jv_set(o, "closed_pct", jv_f64(pct(s->closed_sat_epochs, s->sat_epochs)));
        jv_set(o, "stats", link_stats_json(s));
        jv_push(lkj, o);
    }
    jv_set(r, "links", lkj);
    uint64_t tot[6] = {0};
    bool hnm[GE_NET_MAX_SYS] = {0}, htf[GE_NET_MAX_SYS] = {0};
    uint64_t nm[GE_NET_MAX_SYS][2] = {{0}}, tf[GE_NET_MAX_SYS][2] = {{0}};
    jv *trj = jv_arr();
    for (size_t q = 0; q < core.n_triangles; q++) {
        const ge_triangle *t = &core.triangles[q];
        const ge_closure_stats *c = &core.closures[q];
        tot[0] += c->wl_checked;
        tot[1] += c->wl_failed;
        tot[2] += c->nl_checked;
        tot[3] += c->nl_failed;
        tot[4] += c->wl_incomparable;
        tot[5] += c->nl_incomparable;
        for (int sy = 0; sy < GE_NET_MAX_SYS; sy++) {
            if (c->has_no_majority[sy]) {
                hnm[sy] = true;
                nm[sy][0] += c->no_majority[sy][0];
                nm[sy][1] += c->no_majority[sy][1];
            }
            if (c->has_too_few[sy]) {
                htf[sy] = true;
                tf[sy][0] += c->too_few[sy][0];
                tf[sy][1] += c->too_few[sy][1];
            }
        }
        jv *o = jv_obj();
        jv *names = jv_arr(), *km = jv_arr();
        for (int z = 0; z < 3; z++) {
            jv_push(names, jv_strn(core.stations[t->stations[z]].name, core.stations[t->stations[z]].name_len));
            jv_push(km, jv_f64(core.links[t->link[z]].len_m / 1e3));
        }
        jv_set(o, "stations", names);
        jv_set(o, "km", km);
        jv_set(o, "wl_checked", jv_u64(c->wl_checked));
        jv_set(o, "wl_failed", jv_u64(c->wl_failed));
        jv_set(o, "wl_closed_pct", jv_f64(pct(c->wl_checked - c->wl_failed, c->wl_checked)));
        jv_set(o, "nl_checked", jv_u64(c->nl_checked));
        jv_set(o, "nl_failed", jv_u64(c->nl_failed));
        jv_set(o, "nl_closed_pct", jv_f64(pct(c->nl_checked - c->nl_failed, c->nl_checked)));
        jv_set(o, "wl_incomparable", jv_u64(c->wl_incomparable));
        jv_set(o, "nl_incomparable", jv_u64(c->nl_incomparable));
        jv_set(o, "wl_no_majority", jv_u64(ge_closure_stats_no_majority_total(c, GE_STAGE_WIDE_LANE)));
        jv_set(o, "nl_no_majority", jv_u64(ge_closure_stats_no_majority_total(c, GE_STAGE_NARROW_LANE)));
        jv_set(o, "no_majority", by_sys(c->has_no_majority, (const uint64_t (*)[2])c->no_majority));
        jv_set(o, "wl_too_few", jv_u64(ge_closure_stats_too_few_total(c, GE_STAGE_WIDE_LANE)));
        jv_set(o, "nl_too_few", jv_u64(ge_closure_stats_too_few_total(c, GE_STAGE_NARROW_LANE)));
        jv_set(o, "too_few", by_sys(c->has_too_few, (const uint64_t (*)[2])c->too_few));
        jv_push(trj, o);
    }
    jv_set(r, "triangles", trj);
    double epochs = (double)(core.epochs > 1 ? core.epochs : 1);
    bool acc = !has_truth || (ts.wl_wrong == 0 && ts.nl_wrong == 0 && failures == 0 && ts.corrections > 0);
    jv_set(r, "format", jv_str("gnss-net/1"));
    jv_set(r, "engine_version", jv_str(GE_PKG_VERSION));
    jv_set(r, "config", config_json(&core.cfg));
    jv_set(r, "start_gps_s", nt ? jv_f64(gps_seconds(times[0].t)) : jv_null());
    jv_set(r, "end_gps_s", nt ? jv_f64(gps_seconds(times[nt - 1].t)) : jv_null());
    jv_set(r, "interval_s", jv_f64(interval_s));
    jv_set(r, "epochs", jv_u64(core.epochs));
    jv_set(r, "antennas_applied", jv_bool(antennas_applied));
    jv *nj = jv_arr();
    for (size_t i = 0; i < nnotes; i++) jv_push(nj, jv_str(notes[i]));
    jv_set(r, "notes", nj);
    jv *cl = jv_obj();
    jv_set(cl, "wl_checked", jv_u64(tot[0]));
    jv_set(cl, "wl_failed", jv_u64(tot[1]));
    jv_set(cl, "wl_closed_pct", jv_f64(pct(tot[0] - tot[1], tot[0])));
    jv_set(cl, "nl_checked", jv_u64(tot[2]));
    jv_set(cl, "nl_failed", jv_u64(tot[3]));
    jv_set(cl, "nl_closed_pct", jv_f64(pct(tot[2] - tot[3], tot[2])));
    jv_set(cl, "wl_incomparable", jv_u64(tot[4]));
    jv_set(cl, "nl_incomparable", jv_u64(tot[5]));
    uint64_t snm[2] = {0}, stf[2] = {0};
    for (int sy = 0; sy < GE_NET_MAX_SYS; sy++) {
        snm[0] += nm[sy][0];
        snm[1] += nm[sy][1];
        stf[0] += tf[sy][0];
        stf[1] += tf[sy][1];
    }
    jv_set(cl, "wl_no_majority", jv_u64(snm[0]));
    jv_set(cl, "nl_no_majority", jv_u64(snm[1]));
    jv_set(cl, "no_majority", by_sys(hnm, (const uint64_t (*)[2])nm));
    jv_set(cl, "wl_too_few", jv_u64(stf[0]));
    jv_set(cl, "nl_too_few", jv_u64(stf[1]));
    jv_set(cl, "too_few", by_sys(htf, (const uint64_t (*)[2])tf));
    jv_set(cl, "events", jv_u64(failures));
    jv_set(r, "closure", cl);
    jv_set(r, "l2_plan", core.has_l2_plan ? jv_str(l2_letter(core.l2_plan)) : jv_null());
    jv_set(r, "l2_rule", jv_str(core.cfg.l2_by_tracking ? "suivi" : "declare"));
    jv *l2s = jv_obj();
    for (size_t i = 0; i < core.n_stations; i++) {
        bool same = core.has_l2_station[i] == core.has_l2_plan &&
                    (!core.has_l2_plan || core.l2_station[i] == core.l2_plan);
        if (same) continue;
        char *nm2 = strndup(core.stations[i].name, core.stations[i].name_len);
        if (!nm2) abort();
        jv_set(l2s, nm2, core.has_l2_station[i] ? jv_str(l2_letter(core.l2_station[i])) : jv_null());
        free(nm2);
    }
    jv_set(r, "l2_stations", l2s);
    jv *l2t = jv_obj();
    for (size_t i = 0; i < core.n_stations; i++) {
        if (!core.stations[i].has_l2_tracked) continue;
        jv *a = jv_arr();
        jv_push(a, jv_u64(core.stations[i].l2_tracked.l1));
        jv_push(a, jv_u64(core.stations[i].l2_tracked.py));
        jv_push(a, jv_u64(core.stations[i].l2_tracked.civil));
        char *nm2 = strndup(core.stations[i].name, core.stations[i].name_len);
        if (!nm2) abort();
        jv_set(l2t, nm2, a);
        free(nm2);
    }
    jv_set(r, "l2_tracked", l2t);
    jv *bp = jv_obj();
    for (int sy = 0; sy < GE_NET_MAX_SYS; sy++) {
        if (!core.band_plan.has[sy]) continue;
        char kk[2] = {gc_sys_letter((gc_constellation)sy), 0};
        jv *a = jv_arr();
        jv_push(a, jv_u64(core.band_plan.b1[sy]));
        jv_push(a, jv_u64(core.band_plan.b2[sy]));
        jv_set(bp, kk, a);
    }
    jv_set(r, "band_plan", bp);
    jv_set(r, "truth", has_truth ? truth_json(&ts) : jv_null());
    jv_set(r, "accepted", has_truth ? jv_bool(acc) : jv_null());
    jv *cost = jv_obj();
    jv_set(cost, "cpu_s", jv_f64(cpu_s));
    jv_set(cost, "ms_per_epoch", jv_f64(1e3 * cpu_s / epochs));
    jv_set(cost, "us_per_link_epoch", jv_f64(1e6 * cpu_s / (double)(link_epochs > 1 ? link_epochs : 1)));
    jv_set(cost, "stations", jv_u64(nb));
    jv_set(cost, "links", jv_u64(core.n_links));
    jv_set(cost, "triangles", jv_u64(core.n_triangles));
    jv_set(cost, "core_share_pct", jv_f64(interval_s > 0.0 ? 100.0 * cpu_s / (epochs * interval_s) : 0.0));
    jv_set(cost, "rss_before_mb", mem_before ? jv_f64(rss_before) : jv_null());
    jv_set(cost, "rss_after_mb", mem_after ? jv_f64(rss_after) : jv_null());
    jv_set(cost, "rss_peak_mb", mem_after ? jv_f64(hwm_after) : jv_null());
    jv_set(r, "cost", cost);
    *report = r;
    *accepted = acc;
    rc = 0;
out:
    if (has_core) ge_net_core_free(&core);
    free(steps);
    ge_ds_free(&csv);
    for (size_t i = 0; i < nb; i++) {
        free(bases[i].file);
        free(bases[i].name);
        free(bases[i].receiver);
        ge_rinex_obs_free(&bases[i].rinex);
    }
    free(bases);
    for (size_t i = 0; i < nnotes; i++) free(notes[i]);
    free(notes);
    gnet_coords_free(coords, ncoords);
    if (has_atx) ge_antex_free(&atx);
    ge_nav_store_free(&nav);
    if (has_truth) ge_network_truth_free(&truth);
    free(times);
    return rc;
}

/* ================================================================== résumé, programme */

static double jf(const jv *v)
{
    double x;
    return jv_as_f64(v, &x) ? x : 0.0;
}

static uint64_t ju(const jv *v)
{
    uint64_t x;
    return jv_as_u64(v, &x) ? x : 0;
}

static void jstr(ge_ds *d, const jv *v)
{
    if (v->t == J_STR) ge_ds_catn(d, v->s, v->sl);
}

static void first_fix(ge_ds *d, const jv *v)
{
    double x;
    if (jv_as_f64(v, &x)) {
        ge_ds_fixed(d, x, 0, 0);
        ge_ds_cat(d, " s");
    } else {
        ge_ds_cat(d, "jamais");
    }
}

void gnet_summary(const jv *r, ge_ds *s)
{
    const jv *c = jv_get(r, "cost");
    ge_ds_cat(s, "gnss-net : ");
    ge_ds_uint(s, ju(jv_get(c, "stations")), 0, false);
    ge_ds_cat(s, " bases, ");
    ge_ds_uint(s, ju(jv_get(c, "links")), 0, false);
    ge_ds_cat(s, " liaisons, ");
    ge_ds_uint(s, ju(jv_get(c, "triangles")), 0, false);
    ge_ds_cat(s, " triangles, ");
    ge_ds_uint(s, ju(jv_get(r, "epochs")), 0, false);
    ge_ds_cat(s, " époques à ");
    ge_ds_disp(s, jf(jv_get(r, "interval_s")));
    ge_ds_cat(s, " s\n");
    const jv *links = jv_get(r, "links");
    for (size_t i = 0; links->t == J_ARR && i < links->n; i++) {
        const jv *l = links->a[i];
        ge_ds_cat(s, "  ");
        jstr(s, jv_get(l, "a"));
        ge_ds_ch(s, '-');
        jstr(s, jv_get(l, "b"));
        ge_ds_ch(s, ' ');
        ge_ds_fixed(s, jf(jv_get(l, "km")), 6, 1);
        ge_ds_cat(s, " km [");
        jstr(s, jv_get(l, "signals"));
        ge_ds_cat(s, "] : voie large ");
        ge_ds_fixed(s, jf(jv_get(l, "wl_pct")), 3, 0);
        ge_ds_cat(s, " %, étroite ");
        ge_ds_fixed(s, jf(jv_get(l, "nl_pct")), 3, 0);
        ge_ds_cat(s, " %, fermés ");
        ge_ds_fixed(s, jf(jv_get(l, "closed_pct")), 3, 0);
        ge_ds_cat(s, " % ; premières fixations ");
        first_fix(s, jv_get(jv_get(l, "stats"), "first_wl_s"));
        ge_ds_cat(s, " / ");
        first_fix(s, jv_get(jv_get(l, "stats"), "first_nl_s"));
        ge_ds_ch(s, '\n');
    }
    const jv *cl = jv_get(r, "closure");
    static const char *const parts[10] = {"fermetures : voie large ", " contrôlées, ",
                                          " non nulles ; voie étroite ", " contrôlées, ",
                                          " non nulles ; non comparables (paires de fréquences différentes) : ", " et ",
                                          " ; sans majorité (groupe mis en doute) : ", " et ",
                                          " ; trop peu de satellites (moins de trois, non contrôlés) : ", " et "};
    static const char *const keys[10] = {"wl_checked",     "wl_failed",      "nl_checked",     "nl_failed",
                                         "wl_incomparable", "nl_incomparable", "wl_no_majority", "nl_no_majority",
                                         "wl_too_few",     "nl_too_few"};
    for (int k = 0; k < 10; k++) {
        ge_ds_cat(s, parts[k]);
        ge_ds_uint(s, ju(jv_get(cl, keys[k])), 0, false);
    }
    ge_ds_ch(s, '\n');
    const jv *t = jv_get(r, "truth");
    if (t->t == J_OBJ) {
        ge_ds_cat(s, "vérité : entiers faux ");
        ge_ds_uint(s, ju(jv_get(t, "wl_wrong")), 0, false);
        ge_ds_cat(s, " / ");
        ge_ds_uint(s, ju(jv_get(t, "wl_checked")), 0, false);
        ge_ds_cat(s, " (voie large) et ");
        ge_ds_uint(s, ju(jv_get(t, "nl_wrong")), 0, false);
        ge_ds_cat(s, " / ");
        ge_ds_uint(s, ju(jv_get(t, "nl_checked")), 0, false);
        ge_ds_cat(s, " (voie étroite) ; ionosphère ");
        ge_ds_fixed(s, 1e3 * jf(jv_get(t, "iono_rms_m")), 0, 1);
        ge_ds_cat(s, " mm, non dispersif ");
        ge_ds_fixed(s, 1e3 * jf(jv_get(t, "nondisp_rms_m")), 0, 1);
        ge_ds_cat(s, " mm (moyennes quadratiques, ");
        ge_ds_uint(s, ju(jv_get(t, "corrections")), 0, false);
        ge_ds_cat(s, " corrections) : ");
        const jv *a = jv_get(r, "accepted");
        ge_ds_cat(s, a->t == J_BOOL && a->b ? "accepté" : "REFUSÉ");
        ge_ds_ch(s, '\n');
    }
    ge_ds_cat(s, "coût : ");
    ge_ds_fixed(s, jf(jv_get(c, "ms_per_epoch")), 0, 2);
    ge_ds_cat(s, " ms par époque (");
    ge_ds_fixed(s, jf(jv_get(c, "us_per_link_epoch")), 0, 0);
    ge_ds_cat(s, " µs par liaison), ");
    ge_ds_fixed(s, jf(jv_get(c, "core_share_pct")), 0, 2);
    ge_ds_cat(s, " % d'un cœur à cette cadence ; mémoire prise par le calcul ");
    ge_ds_fixed(s, jf(jv_get(c, "rss_after_mb")) - jf(jv_get(c, "rss_before_mb")), 0, 1);
    ge_ds_cat(s, " Mo (");
    ge_ds_fixed(s, jf(jv_get(c, "rss_peak_mb")), 0, 0);
    ge_ds_cat(s, " Mo au plus pour le processus, fichiers lus compris)\n");
    const jv *notes = jv_get(r, "notes");
    for (size_t i = 0; notes->t == J_ARR && i < notes->n; i++) {
        ge_ds_cat(s, "note : ");
        jstr(s, notes->a[i]);
        ge_ds_ch(s, '\n');
    }
}

static int fail(const ge_ds *e)
{
    /* Une ligne, sans trace : le banc `bench/reseau` la relit. */
    /* fwrite : le message peut contenir un NUL (chaîne JSON lue par serde) */
    fputs("gnss-net : ", stderr);
    if (e->len) fwrite(e->s, 1, e->len, stderr);
    fputc('\n', stderr);
    return 2;
}

int gnet_main(int argc, char **argv)
{
    bool help = argc <= 1;
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) help = true;
    if (help) {
        fprintf(stderr, "%s\n", USAGE);
        return 2;
    }
    ge_ds err = {0};
    gnet_args p;
    if (gnet_parse_args(argc - 1, argv + 1, &p, &err) != 0) {
        int rc = fail(&err);
        ge_ds_free(&err);
        return rc;
    }
    jv *r = nullptr;
    bool accepted = false;
    if (gnet_run(&p, &r, &accepted, &err) != 0) {
        int rc = fail(&err);
        ge_ds_free(&err);
        gnet_args_free(&p);
        return rc;
    }
    ge_ds sum = {0}, text = {0};
    gnet_summary(r, &sum);
    if (sum.len) fwrite(sum.s, 1, sum.len, stderr);
    jv_pretty(r, &text, 0);
    jv_free(r);
    int rc = accepted ? 0 : 1;
    if (sum.oom || text.oom) abort();
    if (p.json) {
        FILE *f = fopen(p.json, "wb");
        bool ok = f != nullptr;
        int en = errno;
        if (ok && text.len && fwrite(text.s, 1, text.len, f) != text.len) {
            ok = false;
            en = errno;
        }
        if (f && fclose(f) != 0 && ok) {
            ok = false;
            en = errno;
        }
        if (!ok) {
            io_err(&err, en);
            rc = fail(&err);
        }
    } else {
        fwrite(text.s ? text.s : "", 1, text.len, stdout);
        fputc('\n', stdout);
        if (fflush(stdout) != 0) rc = 2;
    }
    ge_ds_free(&sum);
    ge_ds_free(&text);
    ge_ds_free(&err);
    gnet_args_free(&p);
    return rc;
}

#ifndef GNET_NO_MAIN
int main(int argc, char **argv) { return gnet_main(argc, argv); }
#endif
