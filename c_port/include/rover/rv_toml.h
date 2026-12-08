/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Lecture TOML à la manière de toml_edit 0.22.27 / toml 0.8.23 (lot D) : grammaire (winnow,
 * mêmes retours en arrière et mêmes coupures), construction du document (ParseState : tables
 * implicites, clés pointées, tableaux de tables, ordre d'insertion), étendues (« spans ») des
 * clés, des valeurs et des tables, rendu des erreurs « TOML parse error at line L, column C ».
 *
 * Les erreurs de syntaxe rendent un message propre au C (voir le README : seule leur présence
 * est comparée) ; les erreurs de désérialisation (rv_config) ont le texte exact. */
#ifndef RV_TOML_H
#define RV_TOML_H

#include <stddef.h>
#include <stdint.h>

#include "c_port/compat.h"
#include "../../engine/src/ge_text.h"

/* TV_NULL : `null` d'une valeur JSON lue comme une configuration (rv_config_from_json), jamais
 * produit par la lecture TOML. */
typedef enum { TV_NONE, TV_STR, TV_INT, TV_FLOAT, TV_BOOL, TV_DATETIME, TV_ARRAY, TV_ITABLE, TV_TABLE, TV_AOT, TV_NULL } tv_kind;

typedef struct tt tt;
typedef struct tv tv;

typedef struct {
    bool has;
    size_t a, b;
} tspan;

struct tv {
    tv_kind k;
    tspan span;
    char *s; /* TV_STR (UTF-8, possédée) */
    size_t n;
    int64_t i;
    double f;
    bool b;
    tv *items; /* TV_ARRAY, TV_AOT (éléments TV_TABLE) */
    size_t n_items, cap_items;
    tt *t; /* TV_TABLE, TV_ITABLE */
    bool big;   /* TV_INT au-delà de i64 (JSON seulement) : valeur dans u */
    uint64_t u;
};

typedef struct {
    char *k;
    size_t kn;
    tspan kspan;
    tv v;
} tkv;

struct tt {
    tkv *kv;
    size_t n, cap;
    bool implicit, dotted;
    tspan span;
};

typedef struct {
    tt *root;
    const char *raw;
    size_t raw_n;
} tdoc;

/* Lecture : vrai et *doc, ou faux et un message d'erreur de syntaxe dans err. */
[[nodiscard]] bool rv_toml_parse(const char *s, size_t n, tdoc *doc, ge_ds *err);
void rv_toml_free(tdoc *doc);

/* Rendu d'une erreur de toml_edit (`TomlError::fmt`) : contexte si une étendue est connue. */
void rv_toml_render(ge_ds *out, const char *raw, size_t raw_n, tspan span, const char *msg, size_t msg_n);

#endif
