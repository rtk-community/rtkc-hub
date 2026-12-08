/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * serde_json::Value pour le serveur MCP (mcp.c) : lecture comme serde_json::from_str::<Value>
 * (1.0.154, sans float_roundtrip ni arbitrary_precision : mêmes valeurs, mêmes messages d'erreur
 * « … at line L column C », même limite de profondeur de 128), et écriture comme to_string et
 * to_string_pretty (clés triées comme une BTreeMap, réels de zmij). Les entiers gardent leur
 * forme : u64, i64 (négatif) ou réel, comme Number.
 */
#ifndef MH_MCP_JSON_H
#define MH_MCP_JSON_H

#include <stddef.h>
#include <stdint.h>

#include "buf.h"
#include "compat.h"

typedef enum { MJ_NULL, MJ_BOOL, MJ_U64, MJ_I64, MJ_F64, MJ_STR, MJ_ARR, MJ_OBJ } mj_kind;

typedef struct mj mj;
struct mj {
	mj_kind k;
	bool b;
	uint64_t u;
	int64_t i;
	double f;
	char *s; /* MJ_STR : octets (UTF-8, NUL possibles), terminé par un NUL */
	size_t sl;
	mj **a;	     /* MJ_ARR : éléments ; MJ_OBJ : valeurs */
	char **keys; /* MJ_OBJ : clés triées (octets), sans doublon */
	size_t *klen;
	size_t n, cap;
};

/* serde_json::from_str::<Value> : la valeur, ou nullptr et le message de serde_json dans `err`
 * (nullptr et `err` vide : mémoire épuisée). */
NODISCARD mj *mj_parse(const char *s, size_t n, mh_buf *err);
void mj_free(mj *v);

/* Constructeurs (nullptr : mémoire épuisée ; mj_set et mj_push prennent `x`, même nul). */
NODISCARD mj *mj_null(void);
NODISCARD mj *mj_bool(bool b);
NODISCARD mj *mj_int(int64_t i);
NODISCARD mj *mj_str(const char *s);
NODISCARD mj *mj_strn(const char *s, size_t n);
NODISCARD mj *mj_arr(void);
NODISCARD mj *mj_obj(void);
NODISCARD mj *mj_clone(const mj *v);
/* Map::insert : remplace la valeur d'une clé déjà là. Faux si la mémoire manque. */
NODISCARD bool mj_set(mj *o, const char *key, mj *x);
NODISCARD bool mj_push(mj *a, mj *x);

/* Value::get(&str) : valeur d'un objet, nullptr sinon. */
const mj *mj_get(const mj *v, const char *key);
/* Value::as_str : chaîne, ou nullptr (longueur dans *n si n non nul). */
const char *mj_as_str(const mj *v, size_t *n);

/* to_string / to_string_pretty. */
void mj_write(const mj *v, mh_buf *out);
void mj_write_pretty(const mj *v, mh_buf *out);

#endif
