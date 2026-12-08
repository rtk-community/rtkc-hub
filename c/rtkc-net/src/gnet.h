/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* mnet-gnss-net (gnss_net.rs) : interface interne, pour les essais et le fuzzing. */
#ifndef GNET_H
#define GNET_H

#include <stddef.h>
#include <stdint.h>

#include "gnss_codec/gc_common.h"

#include "ge_text.h"

typedef struct jv jv;
jv *jv_null(void);
jv *jv_bool(bool b);
jv *jv_u64(uint64_t u);
jv *jv_i64(int64_t i);
jv *jv_f64(double f);
jv *jv_str(const char *s);
jv *jv_strn(const char *s, size_t n);
jv *jv_arr(void);
jv *jv_obj(void);
void jv_push(jv *a, jv *x);
void jv_set(jv *o, const char *key, jv *x);
const jv *jv_get(const jv *o, const char *key);
void jv_free(jv *v);
size_t jv_len(const jv *v);
const jv *jv_at(const jv *v, size_t i);
bool jv_is_obj(const jv *v);
bool jv_as_f64(const jv *v, double *out);
bool jv_as_u64(const jv *v, uint64_t *out);
/* serde_json::to_string_pretty. */
void jv_pretty(const jv *v, ge_ds *d, size_t depth);

/* `Args`. */
typedef struct {
    char **obs, **nav;
    size_t n_obs, n_nav;
    char *coords, *atx, *truth, *systems, *json, *corrections;
    bool approx;
    bool has_max_km, has_elev, has_start, has_end, has_l2;
    double max_km, elev, start, end;
    bool l2_by_tracking;
} gnet_args;

typedef struct {
    char *name;
    double xyz[3];
} gnet_coord;

/* parse_args : 0, ou -1 et le message d'anyhow dans `err`. */
[[nodiscard]] int gnet_parse_args(int argc, char *const *argv, gnet_args *p, ge_ds *err);
void gnet_args_free(gnet_args *p);
[[nodiscard]] int gnet_parse_systems(const char *s, gc_constellation *out, size_t *n, ge_ds *err);
/* parse_coords : triées par nom (BTreeMap), noms en code4. */
[[nodiscard]] int gnet_parse_coords(const char *text, size_t n, gnet_coord **out, size_t *nout, ge_ds *err);
void gnet_coords_free(gnet_coord *c, size_t n);
void gnet_code4(const char *s, size_t n, ge_ds *out);
void gnet_utf8_lossy(const char *p, size_t len, ge_ds *out);
/* run : bilan (à libérer) et verdict d'acceptation, ou -1 et le message. */
[[nodiscard]] int gnet_run(const gnet_args *p, jv **report, bool *accepted, ge_ds *err);
/* summary : résumé en clair du bilan. */
void gnet_summary(const jv *r, ge_ds *s);
/* Erreur de serde_json pour un fichier de vérité : 0 s'il serait accepté, -1 et le message
 * exact (« … at line L column C ») dans `msg`, -2 en cas de mémoire épuisée. */
[[nodiscard]] int gnet_truth_serde_check(const uint8_t *b, size_t n, ge_ds *msg);
/* f64 au format de zmij (flottants des messages de serde_json). */
void gnet_zmij(ge_ds *d, double v);
/* main du programme (code de sortie). */
int gnet_main(int argc, char **argv);

#endif
