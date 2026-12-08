/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * serde sur un document TOML (toml 1.2.3 : ValueDeserializer, TableMapAccess, ArraySeqAccess ;
 * visiteurs de serde_core 1.0.229 et de serde_derive). Voir serde_toml.h.
 *
 * Règles reprises :
 *   - deserialize_any d'un entier : i64, sinon u64, sinon i128, sinon u128, sinon « integer
 *     number overflowed » ; d'un réel : to_f64, sinon « floating-point number overflowed » ;
 *     date : visit_map (clé `$__toml_private_datetime`) ; tableau : visit_seq ; table : visit_map ;
 *   - une erreur sans portée prend celle de la valeur en cours (map_err de ValueDeserializer),
 *     celle de la clé pour l'identifiant d'un champ (next_key_seed) ;
 *   - u16, u32, u64, usize : visit_i64 hors bornes → invalid_value(Signed), visit_u64 hors
 *     bornes → invalid_value(Unsigned), visit_i128/u128 → invalid_type(Other(« integer `N` as
 *     i128 »)) ; f64 : i64 et u64 convertis (as f64) ;
 *   - structure : table (champs dans l'ordre des clés, triées) ou tableau (champs dans l'ordre,
 *     éléments en trop ignorés, premier champ manquant sans défaut → invalid_length).
 */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "serde_toml.h"
#include "text.h"

typedef struct {
	toml_err *err;
	mh_toml_elem_cb cb;
	void *arg;
} ctx;

__attribute__((format(printf, 2, 3))) static int fail(ctx *c, const char *fmt, ...)
{
	mh_buf_reset(&c->err->msg);
	va_list ap;
	va_start(ap, fmt);
	mh_buf_vputf(&c->err->msg, fmt, ap);
	va_end(ap);
	c->err->has_span = false;
	return -1;
}

/* map_err : portée de `v` si l'erreur n'en a pas encore. */
static int spanned(ctx *c, int rc, size_t s, size_t e)
{
	if (rc != 0 && !c->err->has_span) {
		c->err->has_span = true;
		c->err->s = s;
		c->err->e = e;
	}
	return rc;
}

typedef enum { N_I64, N_U64, N_I128, N_U128, N_OVER } int_kind;

static int_kind int_class(const tv *v, int64_t *i, uint64_t *u, tv_i128 *i128, tv_u128 *u128)
{
	if (tv_int_i64(v, i))
		return N_I64;
	if (tv_int_u64(v, u))
		return N_U64;
	if (tv_int_i128(v, i128))
		return N_I128;
	if (tv_int_u128(v, u128))
		return N_U128;
	return N_OVER;
}

/* Unexpected de la valeur pour invalid_type ; -1 (erreur posée) si deserialize_any échoue
 * avant le visiteur (dépassement). */
static int unexpected(ctx *c, const tv *v, mh_buf *out)
{
	switch (v->kind) {
	case TV_STR:
		mh_buf_puts(out, "string \"");
		mh_str_debug(v->str ? v->str : "", v->len, out);
		mh_buf_putc(out, '"');
		return 0;
	case TV_INT: {
		int64_t i;
		uint64_t u;
		tv_i128 a;
		tv_u128 b;
		switch (int_class(v, &i, &u, &a, &b)) {
		case N_I64:
			mh_buf_putf(out, "integer `%lld`", (long long)i);
			return 0;
		case N_U64:
			mh_buf_putf(out, "integer `%llu`", (unsigned long long)u);
			return 0;
		case N_I128:
			mh_buf_puts(out, "integer `");
			tv_i128_display(a, out);
			mh_buf_puts(out, "` as i128");
			return 0;
		case N_U128:
			mh_buf_puts(out, "integer `");
			tv_u128_display(b, out);
			mh_buf_puts(out, "` as u128");
			return 0;
		case N_OVER:
			break;
		}
		return fail(c, "integer number overflowed");
	}
	case TV_FLOAT: {
		double d;
		if (!tv_float_f64(v, &d))
			return fail(c, "floating-point number overflowed");
		/* Unexpected::Float : WithDecimalPoint */
		mh_buf_puts(out, "floating point `");
		size_t at = out->len;
		mh_f64_display(d, out);
		if (isfinite(d) && !memchr(out->data ? out->data + at : "", '.', out->len - at))
			mh_buf_puts(out, ".0");
		mh_buf_putc(out, '`');
		return 0;
	}
	case TV_BOOL:
		mh_buf_puts(out, v->b ? "boolean `true`" : "boolean `false`");
		return 0;
	case TV_ARRAY:
		mh_buf_puts(out, "sequence");
		return 0;
	case TV_DATETIME:
	case TV_TABLE:
		mh_buf_puts(out, "map");
		return 0;
	}
	return 0;
}

static int invalid_type(ctx *c, const tv *v, const char *expected)
{
	mh_buf u;
	mh_buf_init(&u, 0);
	int rc = unexpected(c, v, &u);
	if (rc == 0)
		rc = fail(c, "invalid type: %.*s, expected %s", (int)u.len, u.data ? u.data : "", expected);
	mh_buf_free(&u);
	return rc;
}

/* Entier non signé (u16, u32, u64, usize : `max`). */
static int unsigned_value(ctx *c, const tv *v, const char *tn, uint64_t max, uint64_t *out)
{
	if (v->kind != TV_INT)
		return invalid_type(c, v, tn);
	int64_t i;
	uint64_t u;
	tv_i128 a;
	tv_u128 b;
	switch (int_class(v, &i, &u, &a, &b)) {
	case N_I64:
		if (i < 0 || (uint64_t)i > max)
			return fail(c, "invalid value: integer `%lld`, expected %s", (long long)i, tn);
		*out = (uint64_t)i;
		return 0;
	case N_U64:
		if (u > max)
			return fail(c, "invalid value: integer `%llu`, expected %s", (unsigned long long)u, tn);
		*out = u;
		return 0;
	default:
		return invalid_type(c, v, tn);
	}
}

static int f64_value(ctx *c, const tv *v, double *out)
{
	if (v->kind == TV_FLOAT) {
		if (!tv_float_f64(v, out))
			return fail(c, "floating-point number overflowed");
		return 0;
	}
	if (v->kind == TV_INT) {
		int64_t i;
		uint64_t u;
		tv_i128 a;
		tv_u128 b;
		switch (int_class(v, &i, &u, &a, &b)) {
		case N_I64:
			*out = (double)i;
			return 0;
		case N_U64:
			*out = (double)u;
			return 0;
		default:
			break;
		}
	}
	return invalid_type(c, v, "f64");
}

static int read_struct(ctx *c, const tv *v, const char *sname, mh_field *f, size_t nf, bool deny);

static bool required(const mh_field *f)
{
	return !f->dflt && (f->type == MH_T_STR || f->type == MH_T_BOOL || f->type == MH_T_U16 ||
			    f->type == MH_T_U64 || f->type == MH_T_USIZE || f->type == MH_T_F64 ||
			    f->type == MH_T_USIZEVEC || f->type == MH_T_F64X2 || f->type == MH_T_STRUCT ||
			    f->type == MH_T_STRUCTVEC);
}

static void init_fields(mh_field *f, size_t nf)
{
	for (size_t k = 0; k < nf; k++) {
		f[k].present = false;
		f[k].null = false;
		f[k].s = nullptr;
		f[k].len = 0;
		f[k].sv = nullptr;
		f[k].svl = nullptr;
		f[k].nsv = 0;
		f[k].j = nullptr;
		if (f[k].sub)
			init_fields(f[k].sub, f[k].nsub);
	}
}

/* Valeur d'un champ (sans la portée : posée par l'appelant). */
static int field_value(ctx *c, const tv *v, mh_field *f)
{
	switch (f->type) {
	case MH_T_STR:
	case MH_T_OPT_STR:
		if (v->kind != TV_STR)
			return invalid_type(c, v, "a string");
		free(f->s);
		f->s = malloc(v->len + 1);
		if (!f->s)
			return fail(c, "out of memory");
		if (v->len)
			memcpy(f->s, v->str, v->len);
		f->s[v->len] = 0;
		f->len = v->len;
		break;
	case MH_T_BOOL:
		if (v->kind != TV_BOOL)
			return invalid_type(c, v, "a boolean");
		f->b = v->b;
		break;
	case MH_T_U16:
		if (unsigned_value(c, v, "u16", UINT16_MAX, &f->u))
			return -1;
		break;
	case MH_T_OPT_U32:
		if (unsigned_value(c, v, "u32", UINT32_MAX, &f->u))
			return -1;
		break;
	case MH_T_U64:
	case MH_T_OPT_U64:
		if (unsigned_value(c, v, "u64", UINT64_MAX, &f->u))
			return -1;
		break;
	case MH_T_USIZE:
	case MH_T_OPT_USIZE:
		if (unsigned_value(c, v, "usize", UINT64_MAX, &f->u))
			return -1;
		break;
	case MH_T_F64:
	case MH_T_OPT_F64:
		if (f64_value(c, v, &f->d))
			return -1;
		break;
	case MH_T_USIZEVEC: {
		if (v->kind != TV_ARRAY)
			return invalid_type(c, v, "a sequence");
		json_t *a = json_array();
		if (!a)
			return fail(c, "out of memory");
		for (size_t k = 0; k < v->n; k++) {
			uint64_t u = 0;
			int rc = spanned(c, unsigned_value(c, v->items[k], "usize", UINT64_MAX, &u), v->items[k]->s,
					 v->items[k]->e);
			json_int_t ji;
			memcpy(&ji, &u, sizeof ji);
			if (rc == 0 && json_array_append_new(a, json_integer(ji)) != 0)
				rc = fail(c, "out of memory");
			if (rc) {
				json_decref(a);
				return -1;
			}
		}
		json_decref(f->j);
		f->j = a;
		break;
	}
	case MH_T_F64X2: {
		if (v->kind != TV_ARRAY)
			return invalid_type(c, v, "an array of length 2");
		for (size_t k = 0; k < 2; k++) {
			if (k >= v->n)
				return fail(c, "invalid length %zu, expected an array of length 2", k);
			if (spanned(c, f64_value(c, v->items[k], &f->dv[k]), v->items[k]->s, v->items[k]->e))
				return -1;
		}
		break;
	}
	case MH_T_STRUCT:
		if (read_struct(c, v, f->sub_name, f->sub, f->nsub, f->deny))
			return -1;
		break;
	case MH_T_STRUCTVEC: {
		if (v->kind != TV_ARRAY)
			return invalid_type(c, v, "a sequence");
		for (size_t k = 0; k < v->n; k++) {
			init_fields(f->sub, f->nsub);
			int rc = spanned(c, read_struct(c, v->items[k], f->sub_name, f->sub, f->nsub, f->deny),
					 v->items[k]->s, v->items[k]->e);
			if (rc == 0 && c->cb && c->cb(f, f->sub, f->nsub, c->arg) != 0)
				rc = fail(c, "out of memory");
			mh_fields_free(f->sub, f->nsub);
			if (rc)
				return -1;
		}
		break;
	}
	default:
		return fail(c, "type de champ non pris en charge");
	}
	f->present = true;
	return 0;
}

static void one_of(const mh_field *f, size_t nf, mh_buf *out)
{
	if (nf == 0) {
		mh_buf_puts(out, "there are no fields");
		return;
	}
	mh_buf_puts(out, nf <= 2 ? "expected " : "expected one of ");
	for (size_t k = 0; k < nf; k++) {
		if (k > 0)
			mh_buf_puts(out, nf == 2 ? " or " : ", ");
		mh_buf_putf(out, "`%s`", f[k].name);
	}
}

static mh_field *find(mh_field *f, size_t nf, const char *k, size_t kl)
{
	for (size_t j = 0; j < nf; j++)
		if (strlen(f[j].name) == kl && !memcmp(f[j].name, k, kl))
			return &f[j];
	return nullptr;
}

static int unknown(ctx *c, const char *k, size_t kl, const mh_field *f, size_t nf)
{
	mh_buf m;
	mh_buf_init(&m, 0);
	one_of(f, nf, &m);
	mh_buf_putc(&m, 0);
	int rc = fail(c, "unknown field `%.*s`, %s", (int)kl, k, mh_buf_failed(&m) ? "" : m.data);
	mh_buf_free(&m);
	return rc;
}

/* deserialize_struct sur une valeur : visit_map, visit_seq, ou invalid_type. Portée posée par
 * l'appelant (celle de `v`). */
static int read_struct(ctx *c, const tv *v, const char *sname, mh_field *f, size_t nf, bool deny)
{
	if (v->kind == TV_DATETIME) {
		/* DatetimeDeserializer : une seule clé, `$__toml_private_datetime` */
		static const char K[] = "$__toml_private_datetime";
		if (deny && !find(f, nf, K, sizeof K - 1))
			return unknown(c, K, sizeof K - 1, f, nf);
		for (size_t k = 0; k < nf; k++)
			if (required(&f[k]))
				return fail(c, "missing field `%s`", f[k].name);
		return 0;
	}
	if (v->kind == TV_TABLE) {
		for (size_t k = 0; k < v->ne; k++) {
			const tv_ent *e = &v->ents[k];
			mh_field *fld = find(f, nf, e->k, e->kl);
			if (!fld) {
				if (deny)
					return spanned(c, unknown(c, e->k, e->kl, f, nf), e->ks, e->ke);
				continue;
			}
			if (spanned(c, field_value(c, e->v, fld), e->v->s, e->v->e))
				return -1;
		}
		for (size_t k = 0; k < nf; k++)
			if (!f[k].present && required(&f[k]))
				return fail(c, "missing field `%s`", f[k].name);
		return 0;
	}
	if (v->kind == TV_ARRAY) {
		for (size_t k = 0; k < nf; k++) {
			if (k >= v->n) {
				size_t j = k;
				while (j < nf && f[j].dflt)
					j++;
				if (j == nf)
					break;
				return fail(c, "invalid length %zu, expected struct %s with %zu element%s", j, sname, nf,
					    nf == 1 ? "" : "s");
			}
			if (spanned(c, field_value(c, v->items[k], &f[k]), v->items[k]->s, v->items[k]->e))
				return -1;
		}
		return 0;
	}
	char exp[160];
	snprintf(exp, sizeof exp, "struct %s", sname);
	return invalid_type(c, v, exp);
}

int mh_toml_struct(const tv *root, const char *sname, mh_field *f, size_t nf, bool deny, mh_toml_elem_cb cb,
		   void *arg, toml_err *err)
{
	ctx c = {err, cb, arg};
	init_fields(f, nf);
	int rc = spanned(&c, read_struct(&c, root, sname, f, nf, deny), root->s, root->e);
	if (rc)
		mh_fields_free(f, nf);
	return rc;
}
