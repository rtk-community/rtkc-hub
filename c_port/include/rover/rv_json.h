/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Valeur JSON à la manière de `serde_json::Value` 1.0.154 sans `preserve_order` (lot D) :
 * objets rangés par clé (ordre des octets, comme `BTreeMap<String, Value>`), nombres entiers non
 * signés, signés ou flottants (`Number`), lecture par `serde_json::from_str::<Value>` (mêmes
 * erreurs, mêmes positions « at line L column C », même lecture des flottants sans
 * `float_roundtrip`), écriture compacte de `Value::to_string()` (flottants au format zmij).
 *
 * Mémoire : un manque de mémoire arrête le programme (comme l'allocateur de Rust). */
#ifndef RV_JSON_H
#define RV_JSON_H

#include <stddef.h>
#include <stdint.h>

#include "c_port/compat.h"
#include "../../engine/src/ge_text.h"

typedef enum { RJ_NULL, RJ_BOOL, RJ_U64, RJ_I64, RJ_F64, RJ_STR, RJ_ARR, RJ_OBJ } rj_kind;

typedef struct rj rj;
typedef struct rj_kv rj_kv;

struct rj {
    rj_kind k;
    union {
        bool b;
        uint64_t u;
        int64_t i; /* RJ_I64 : toujours < 0 (comme `N::NegInt`) */
        double f;  /* RJ_F64 : toujours fini */
        struct {
            char *p; /* terminée par un NUL (non compté) */
            size_t n;
        } s;
        struct {
            rj *v;
            size_t n, cap;
        } a;
        struct {
            rj_kv *kv; /* rangées par clé */
            size_t n, cap;
        } o;
    };
};

struct rj_kv {
    char *k;
    size_t kn;
    rj v;
};

/* ---- Mémoire (arrêt sur manque) ---- */
void *rv_xmalloc(size_t n);
void *rv_xrealloc(void *p, size_t n);
char *rv_xstrndup(const char *p, size_t n);
/* Contenu d'une chaîne dynamique (arrêt si elle a manqué de mémoire). */
char *rv_ds_take(ge_ds *d, size_t *len);

/* ---- Construction ---- */
rj rj_null(void);
rj rj_bool(bool b);
rj rj_u64(uint64_t u);
/* `Value::from(i64)` : positif → entier non signé. */
rj rj_i64(int64_t i);
/* `json!(f64)` : non fini → null. */
rj rj_f64(double f);
rj rj_strn(const char *p, size_t n);
rj rj_str(const char *s);
rj rj_arr(void);
rj rj_obj(void);
/* Ajoute (prend possession de v). */
void rj_push(rj *arr, rj v);
/* Insère ou remplace (prend possession de v), comme `Map::insert`. */
void rj_set(rj *obj, const char *key, rj v);
void rj_setn(rj *obj, const char *key, size_t kn, rj v);
/* Retire une clé ; vrai si elle était là. */
bool rj_remove(rj *obj, const char *key, size_t kn);
rj rj_clone(const rj *v);
void rj_free(rj *v);

/* ---- Lecture (indexation `v[k]` : null si absent ou pas un objet) ---- */
const rj *rj_get(const rj *v, const char *key);
const rj *rj_getn(const rj *v, const char *key, size_t kn);
bool rj_is_null(const rj *v);
/* `as_f64`, `as_u64`, `as_i64`, `as_bool`, `as_str` : faux si le type ne convient pas. */
bool rj_as_f64(const rj *v, double *out);
bool rj_as_u64(const rj *v, uint64_t *out);
bool rj_as_i64(const rj *v, int64_t *out);
bool rj_as_bool(const rj *v, bool *out);
bool rj_as_str(const rj *v, const char **p, size_t *n);
/* Égalité de `Value` (`PartialEq`). */
bool rj_eq(const rj *a, const rj *b);

/* ---- Texte ---- */
/* `serde_json::from_str::<Value>` : vrai et *out, ou faux et le message (`Display` de l'erreur). */
[[nodiscard]] bool rj_parse(const char *p, size_t n, rj *out, ge_ds *err);
/* `Value::to_string()` (compact). */
void rj_write(ge_ds *d, const rj *v);
/* Chaîne JSON échappée comme serde_json. */
void rj_write_str(ge_ds *d, const char *p, size_t n);
/* Nombre flottant au format de serde_json (`null` si non fini). */
void rj_write_f64(ge_ds *d, double f);
/* `serde_json::to_string_pretty` (retraits de deux espaces). */
void rj_write_pretty(ge_ds *d, const rj *v);
/* `Value::to_string()` dans une chaîne allouée (à libérer). */
char *rj_to_string(const rj *v, size_t *len);

/* ---- Désérialisation typée (`serde_json::from_value`) ---- */
/* Texte de `serde::de::Unexpected` pour une valeur : « map », « string \"x\" »,
 * « floating point `1.5` », « integer `3` », « boolean `true` », « null » (unit), « sequence ». */
void rj_unexpected(ge_ds *d, const rj *v);
/* `f64` : nombre quelconque. Message « invalid type: …, expected f64 » sinon. */
bool rj_de_f64(const rj *v, double *out, ge_ds *err);
/* Entier non signé borné par max (`u8`, `u16`, `u32`, `u64`, `usize`), nom du type pour le
 * message. */
bool rj_de_uint(const rj *v, uint64_t max, const char *ty, uint64_t *out, ge_ds *err);
bool rj_de_bool(const rj *v, bool *out, ge_ds *err);
/* `String` : la chaîne (empruntée). */
bool rj_de_str(const rj *v, const char **p, size_t *n, ge_ds *err);

#endif
