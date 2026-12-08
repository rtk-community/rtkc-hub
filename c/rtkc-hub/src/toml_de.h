/*
 * Lecture d'un document TOML comme `toml::from_str` (crates toml 1.2.3, toml_parser 1.1.7,
 * toml_datetime 1.1.3) : même arbre (tables triées comme la BTreeMap de toml, portées de chaque
 * clé et de chaque valeur), même première erreur (texte et portée), même rendu de l'erreur
 * (« TOML parse error at line L, column C » et le soulignement).
 *
 * Adapté de toml-rs (https://github.com/toml-rs/toml), Copyright (c) Individual contributors,
 * sous licence MIT OR Apache-2.0 (inscrit à THIRD_PARTY.md, à remplacer par notre version).
 */
#ifndef MH_TOML_DE_H
#define MH_TOML_DE_H

#include "compat.h"
#include <stddef.h>
#include <stdint.h>

#include "buf.h"

typedef __int128_t tv_i128;
typedef __uint128_t tv_u128;

typedef enum { TV_STR, TV_INT, TV_FLOAT, TV_BOOL, TV_DATETIME, TV_ARRAY, TV_TABLE } tv_kind;

typedef struct tv tv;

typedef struct {
	char *k; /* clé décodée */
	size_t kl;
	size_t ks, ke; /* portée de la clé */
	tv *v;
} tv_ent;

struct tv {
	tv_kind kind;
	size_t s, e; /* portée de la valeur */
	/* TV_STR : texte décodé ; TV_INT, TV_FLOAT : texte du nombre sans « _ » ni préfixe de base ;
	 * TV_DATETIME : texte brut */
	char *str;
	size_t len;
	unsigned radix; /* TV_INT */
	bool b;         /* TV_BOOL */
	tv **items;     /* TV_ARRAY */
	size_t n, cap;
	bool aot; /* tableau de tables ([[…]]) */
	tv_ent *ents; /* TV_TABLE, triées par clé (octets) */
	size_t ne, ecap;
	bool implicit, dotted, inl;
};

/* Erreur de toml : message, et portée (has_span) dans le texte. */
typedef struct {
	mh_buf msg;
	bool has_span;
	size_t s, e;
} toml_err;

/* 0 et la table racine (à libérer par tv_free), ou -1 et la première erreur dans *err
 * (err->msg initialisé par l'appelant). Le texte est de l'UTF-8 valide. */
NODISCARD int toml_parse(const char *src, size_t n, tv **root, toml_err *err);
void tv_free(tv *v);
/* Entrée d'une table par clé, ou nullptr. */
const tv_ent *tv_get(const tv *t, const char *k);
/* Display de toml::de::Error : rendu complet (finit par « \n »). */
void toml_err_render(const char *src, size_t n, const toml_err *err, mh_buf *out);

/* Conversions de DeInteger (from_str_radix de Rust) : vrai si le texte tient dans le type. */
NODISCARD bool tv_int_i64(const tv *v, int64_t *out);
NODISCARD bool tv_int_u64(const tv *v, uint64_t *out);
NODISCARD bool tv_int_i128(const tv *v, tv_i128 *out);
NODISCARD bool tv_int_u128(const tv *v, tv_u128 *out);
/* Display d'un entier 128 bits. */
void tv_i128_display(tv_i128 v, mh_buf *out);
void tv_u128_display(tv_u128 v, mh_buf *out);
/* DeFloat::to_f64 : faux si le texte ne se lit pas (ou dépasse sans être « inf »). */
NODISCARD bool tv_float_f64(const tv *v, double *out);

#endif
