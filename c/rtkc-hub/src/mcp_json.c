/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * serde_json::Value du serveur MCP : voir mcp_json.h. La lecture suit de.rs (deserialize_any,
 * SeqAccess, MapAccess, parse_integer et la suite sans float_roundtrip) et read.rs (SliceRead :
 * positions, chaînes, échappements) de serde_json 1.0.154, pas à pas.
 */
#include "mcp_json.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"

/* ------------------------------------------------------------------ valeurs */

static mj *mk(mj_kind k)
{
	mj *v = calloc(1, sizeof *v);
	if (v)
		v->k = k;
	return v;
}

mj *mj_null(void) { return mk(MJ_NULL); }
mj *mj_arr(void) { return mk(MJ_ARR); }
mj *mj_obj(void) { return mk(MJ_OBJ); }

mj *mj_bool(bool b)
{
	mj *v = mk(MJ_BOOL);
	if (v)
		v->b = b;
	return v;
}

mj *mj_int(int64_t i)
{
	mj *v = mk(i < 0 ? MJ_I64 : MJ_U64);
	if (v) {
		v->i = i;
		v->u = i < 0 ? 0 : (uint64_t)i;
	}
	return v;
}

mj *mj_strn(const char *s, size_t n)
{
	mj *v = mk(MJ_STR);
	if (!v)
		return nullptr;
	v->s = malloc(n + 1);
	if (!v->s) {
		free(v);
		return nullptr;
	}
	if (n)
		memcpy(v->s, s, n);
	v->s[n] = 0;
	v->sl = n;
	return v;
}

mj *mj_str(const char *s) { return mj_strn(s, strlen(s)); }

void mj_free(mj *v)
{
	if (!v)
		return;
	for (size_t i = 0; i < v->n; i++) {
		mj_free(v->a[i]);
		if (v->keys)
			free(v->keys[i]);
	}
	free(v->a);
	free(v->keys);
	free(v->klen);
	free(v->s);
	free(v);
}

static bool grow(mj *v)
{
	if (v->n < v->cap)
		return true;
	size_t nc = v->cap ? v->cap * 2 : 4;
	mj **a = realloc(v->a, nc * sizeof *a);
	if (!a)
		return false;
	v->a = a;
	if (v->k == MJ_OBJ) {
		char **k = realloc(v->keys, nc * sizeof *k);
		if (!k)
			return false;
		v->keys = k;
		size_t *l = realloc(v->klen, nc * sizeof *l);
		if (!l)
			return false;
		v->klen = l;
	}
	v->cap = nc;
	return true;
}

bool mj_push(mj *a, mj *x)
{
	if (!x || !grow(a)) {
		mj_free(x);
		return false;
	}
	a->a[a->n++] = x;
	return true;
}

/* ordre des octets d'une String (BTreeMap) */
static int keycmp(const char *a, size_t an, const char *b, size_t bn)
{
	int c = memcmp(a, b, an < bn ? an : bn);
	return c ? c : an < bn ? -1 : an > bn ? 1 : 0;
}

static bool set_n(mj *o, const char *key, size_t kn, mj *x)
{
	if (!x)
		return false;
	size_t lo = 0, hi = o->n;
	while (lo < hi) {
		size_t mid = (lo + hi) / 2;
		int c = keycmp(o->keys[mid], o->klen[mid], key, kn);
		if (c == 0) {
			mj_free(o->a[mid]);
			o->a[mid] = x;
			return true;
		}
		if (c < 0)
			lo = mid + 1;
		else
			hi = mid;
	}
	char *k = malloc(kn + 1);
	if (!k || !grow(o)) {
		free(k);
		mj_free(x);
		return false;
	}
	if (kn)
		memcpy(k, key, kn);
	k[kn] = 0;
	memmove(o->a + lo + 1, o->a + lo, (o->n - lo) * sizeof *o->a);
	memmove(o->keys + lo + 1, o->keys + lo, (o->n - lo) * sizeof *o->keys);
	memmove(o->klen + lo + 1, o->klen + lo, (o->n - lo) * sizeof *o->klen);
	o->a[lo] = x;
	o->keys[lo] = k;
	o->klen[lo] = kn;
	o->n++;
	return true;
}

bool mj_set(mj *o, const char *key, mj *x) { return set_n(o, key, strlen(key), x); }

mj *mj_clone(const mj *v)
{
	if (!v)
		return nullptr;
	mj *c = mk(v->k);
	if (!c)
		return nullptr;
	c->b = v->b;
	c->u = v->u;
	c->i = v->i;
	c->f = v->f;
	if (v->k == MJ_STR) {
		mj *s = mj_strn(v->s, v->sl);
		free(c);
		return s;
	}
	for (size_t i = 0; i < v->n; i++) {
		bool ok = v->k == MJ_OBJ ? set_n(c, v->keys[i], v->klen[i], mj_clone(v->a[i]))
					 : mj_push(c, mj_clone(v->a[i]));
		if (!ok) {
			mj_free(c);
			return nullptr;
		}
	}
	return c;
}

const mj *mj_get(const mj *v, const char *key)
{
	if (!v || v->k != MJ_OBJ)
		return nullptr;
	size_t kn = strlen(key);
	for (size_t i = 0; i < v->n; i++)
		if (keycmp(v->keys[i], v->klen[i], key, kn) == 0)
			return v->a[i];
	return nullptr;
}

const char *mj_as_str(const mj *v, size_t *n)
{
	if (!v || v->k != MJ_STR)
		return nullptr;
	if (n)
		*n = v->sl;
	return v->s;
}

/* ------------------------------------------------------------------ écriture */

static void indent(mh_buf *out, size_t d)
{
	for (size_t i = 0; i < d; i++)
		mh_buf_puts(out, "  ");
}

static void write_v(const mj *v, mh_buf *out, bool pretty, size_t d)
{
	switch (v->k) {
	case MJ_NULL:
		mh_buf_puts(out, "null");
		return;
	case MJ_BOOL:
		mh_buf_puts(out, v->b ? "true" : "false");
		return;
	case MJ_U64:
		mh_buf_putf(out, "%llu", (unsigned long long)v->u);
		return;
	case MJ_I64:
		mh_buf_putf(out, "%lld", (long long)v->i);
		return;
	case MJ_F64:
		mh_json_put_f64(v->f, out);
		return;
	case MJ_STR:
		mh_json_put_str(v->s, v->sl, out);
		return;
	case MJ_ARR:
	case MJ_OBJ: {
		bool obj = v->k == MJ_OBJ;
		mh_buf_putc(out, obj ? '{' : '[');
		for (size_t i = 0; i < v->n; i++) {
			if (i)
				mh_buf_putc(out, ',');
			if (pretty) {
				mh_buf_putc(out, '\n');
				indent(out, d + 1);
			}
			if (obj) {
				mh_json_put_str(v->keys[i], v->klen[i], out);
				mh_buf_puts(out, pretty ? ": " : ":");
			}
			write_v(v->a[i], out, pretty, d + 1);
		}
		if (pretty && v->n) {
			mh_buf_putc(out, '\n');
			indent(out, d);
		}
		mh_buf_putc(out, obj ? '}' : ']');
		return;
	}
	}
}

void mj_write(const mj *v, mh_buf *out) { write_v(v, out, false, 0); }
void mj_write_pretty(const mj *v, mh_buf *out) { write_v(v, out, true, 0); }

/* ------------------------------------------------------------------ lecture (serde_json) */

typedef struct {
	const uint8_t *p;
	size_t n, i;
	bool failed, oom;
	size_t pos;
	const char *code;
	int depth; /* remaining_depth */
} sj;

#define EOF_LIST "EOF while parsing a list"
#define EOF_OBJECT "EOF while parsing an object"
#define EOF_STRING "EOF while parsing a string"
#define EOF_VALUE "EOF while parsing a value"
#define EXP_COLON "expected `:`"
#define EXP_LIST_COMMA "expected `,` or `]`"
#define EXP_OBJ_COMMA "expected `,` or `}`"
#define EXP_IDENT "expected ident"
#define EXP_VALUE "expected value"
#define INV_ESCAPE "invalid escape"
#define INV_NUMBER "invalid number"
#define OUT_OF_RANGE "number out of range"
#define CTRL_CHAR "control character (\\u0000-\\u001F) found while parsing a string"
#define KEY_STRING "key must be a string"
#define LONE_SURROGATE "lone leading surrogate in hex escape"
#define TRAILING_COMMA "trailing comma"
#define TRAILING_CHARS "trailing characters"
#define END_HEX "unexpected end of hex escape"
#define RECURSION "recursion limit exceeded"

static bool fail_at(sj *j, const char *code, size_t at)
{
	if (!j->failed) {
		j->failed = true;
		j->pos = at;
		j->code = code;
	}
	return false;
}

/* `error` : position de l'octet suivant ; `peek_error` : un octet plus loin. */
static bool err(sj *j, const char *code) { return fail_at(j, code, j->i); }
static bool peek_err(sj *j, const char *code) { return fail_at(j, code, j->i + 1 < j->n ? j->i + 1 : j->n); }

static bool oom(sj *j)
{
	j->oom = true;
	j->failed = true;
	return false;
}

static int peek(const sj *j) { return j->i < j->n ? j->p[j->i] : -1; }
static int peek0(const sj *j) { return j->i < j->n ? j->p[j->i] : 0; }

static int ws(sj *j)
{
	while (j->i < j->n) {
		uint8_t c = j->p[j->i];
		if (c == ' ' || c == '\n' || c == '\t' || c == '\r')
			j->i++;
		else
			return c;
	}
	return -1;
}

static bool parse_ident(sj *j, const char *rest)
{
	for (const char *q = rest; *q; q++) {
		if (j->i >= j->n)
			return err(j, EOF_VALUE);
		if (j->p[j->i++] != (uint8_t)*q)
			return err(j, EXP_IDENT);
	}
	return true;
}

/* ---- nombres ---- */

static bool ovf_u64(uint64_t a, uint64_t b) { return a >= UINT64_MAX / 10 && (a > UINT64_MAX / 10 || b > UINT64_MAX % 10); }
static bool ovf_i32(int32_t a, int32_t b) { return a >= INT32_MAX / 10 && (a > INT32_MAX / 10 || b > INT32_MAX % 10); }

static double pow10_of(int64_t e)
{
	char b[24];
	snprintf(b, sizeof b, "1e%lld", (long long)e);
	return strtod(b, nullptr);
}

static bool f64_from_parts(sj *j, bool positive, uint64_t sig, int32_t exponent, double *out)
{
	double f = (double)sig;
	for (;;) {
		int64_t a = exponent == INT32_MIN ? (int64_t)INT32_MIN : exponent < 0 ? -(int64_t)exponent : exponent;
		if (a >= 0 && a <= 308) {
			double pw = pow10_of(a);
			if (exponent >= 0) {
				f *= pw;
				if (isinf(f))
					return err(j, OUT_OF_RANGE);
			} else
				f /= pw;
			break;
		}
		if (f == 0.0)
			break;
		if (exponent >= 0)
			return err(j, OUT_OF_RANGE);
		f /= 1e308;
		exponent += 308;
	}
	*out = positive ? f : -f;
	return true;
}

static int32_t sat_add(int32_t a, int64_t b)
{
	int64_t r = (int64_t)a + b;
	return r > INT32_MAX ? INT32_MAX : r < INT32_MIN ? INT32_MIN : (int32_t)r;
}

static int32_t wrap_add(int32_t a, int32_t b) { return (int32_t)(uint32_t)((uint32_t)a + (uint32_t)b); }

static bool parse_exponent(sj *j, bool positive, uint64_t sig, int32_t starting, double *out)
{
	j->i++;
	bool pos_exp = true;
	int c = peek0(j);
	if (c == '+')
		j->i++;
	else if (c == '-') {
		j->i++;
		pos_exp = false;
	}
	if (j->i >= j->n)
		return err(j, EOF_VALUE);
	c = j->p[j->i++];
	if (c < '0' || c > '9')
		return err(j, INV_NUMBER);
	int32_t exp = c - '0';
	while ((c = peek0(j)) >= '0' && c <= '9') {
		j->i++;
		int32_t dg = c - '0';
		if (ovf_i32(exp, dg)) {
			if (sig != 0 && pos_exp)
				return err(j, OUT_OF_RANGE);
			while ((c = peek0(j)) >= '0' && c <= '9')
				j->i++;
			*out = positive ? 0.0 : -0.0;
			return true;
		}
		exp = exp * 10 + dg;
	}
	int32_t fin = pos_exp ? sat_add(starting, exp) : sat_add(starting, -(int64_t)exp);
	return f64_from_parts(j, positive, sig, fin, out);
}

static bool parse_decimal(sj *j, bool positive, uint64_t sig, int32_t before, double *out)
{
	j->i++;
	int32_t after = 0;
	int c;
	while ((c = peek0(j)) >= '0' && c <= '9') {
		uint64_t dg = (uint64_t)(c - '0');
		if (ovf_u64(sig, dg)) {
			int32_t e = wrap_add(before, after);
			while ((c = peek0(j)) >= '0' && c <= '9')
				j->i++;
			c = peek0(j);
			if (c == 'e' || c == 'E')
				return parse_exponent(j, positive, sig, e, out);
			return f64_from_parts(j, positive, sig, e, out);
		}
		j->i++;
		sig = sig * 10 + dg;
		after--;
	}
	if (after == 0)
		return peek(j) >= 0 ? peek_err(j, INV_NUMBER) : peek_err(j, EOF_VALUE);
	int32_t e = wrap_add(before, after);
	c = peek0(j);
	if (c == 'e' || c == 'E')
		return parse_exponent(j, positive, sig, e, out);
	return f64_from_parts(j, positive, sig, e, out);
}

static bool parse_long_integer(sj *j, bool positive, uint64_t sig, double *out)
{
	int32_t e = 0;
	for (;;) {
		int c = peek0(j);
		if (c >= '0' && c <= '9') {
			j->i++;
			e = wrap_add(e, 1);
		} else if (c == '.')
			return parse_decimal(j, positive, sig, e, out);
		else if (c == 'e' || c == 'E')
			return parse_exponent(j, positive, sig, e, out);
		else
			return f64_from_parts(j, positive, sig, e, out);
	}
}

static bool parse_number(sj *j, bool positive, uint64_t sig, mj *v)
{
	int c = peek0(j);
	if (c == '.') {
		v->k = MJ_F64;
		return parse_decimal(j, positive, sig, 0, &v->f);
	}
	if (c == 'e' || c == 'E') {
		v->k = MJ_F64;
		return parse_exponent(j, positive, sig, 0, &v->f);
	}
	if (positive) {
		v->k = MJ_U64;
		v->u = sig;
	} else {
		int64_t neg = (int64_t)(0 - sig);
		if (neg >= 0) {
			v->k = MJ_F64;
			v->f = -(double)sig;
		} else {
			v->k = MJ_I64;
			v->i = neg;
		}
	}
	return true;
}

static bool parse_integer(sj *j, bool positive, mj *v)
{
	if (j->i >= j->n)
		return err(j, EOF_VALUE);
	int c = j->p[j->i++];
	if (c == '0') {
		int d = peek0(j);
		if (d >= '0' && d <= '9')
			return peek_err(j, INV_NUMBER);
		return parse_number(j, positive, 0, v);
	}
	if (c < '1' || c > '9')
		return err(j, INV_NUMBER);
	uint64_t sig = (uint64_t)(c - '0');
	for (;;) {
		int d = peek0(j);
		if (d >= '0' && d <= '9') {
			uint64_t dg = (uint64_t)(d - '0');
			if (ovf_u64(sig, dg)) {
				v->k = MJ_F64;
				return parse_long_integer(j, positive, sig, &v->f);
			}
			j->i++;
			sig = sig * 10 + dg;
		} else
			return parse_number(j, positive, sig, v);
	}
}

/* ---- chaînes ---- */

static int hexval(uint8_t c)
{
	return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

static bool decode_hex(sj *j, uint32_t *v)
{
	if (j->n - j->i < 4) {
		j->i = j->n;
		return err(j, EOF_STRING);
	}
	uint32_t r = 0;
	bool bad = false;
	for (size_t k = 0; k < 4; k++) {
		int h = hexval(j->p[j->i + k]);
		if (h < 0)
			bad = true;
		r = r * 16 + (h < 0 ? 0u : (uint32_t)h);
	}
	j->i += 4;
	if (bad)
		return err(j, INV_ESCAPE);
	*v = r;
	return true;
}

static void put_cp(mh_buf *b, uint32_t c)
{
	char t[4];
	size_t k;
	if (c < 0x80) {
		t[0] = (char)c;
		k = 1;
	} else if (c < 0x800) {
		t[0] = (char)(0xc0 | (c >> 6));
		t[1] = (char)(0x80 | (c & 0x3f));
		k = 2;
	} else if (c < 0x10000) {
		t[0] = (char)(0xe0 | (c >> 12));
		t[1] = (char)(0x80 | ((c >> 6) & 0x3f));
		t[2] = (char)(0x80 | (c & 0x3f));
		k = 3;
	} else {
		t[0] = (char)(0xf0 | (c >> 18));
		t[1] = (char)(0x80 | ((c >> 12) & 0x3f));
		t[2] = (char)(0x80 | ((c >> 6) & 0x3f));
		t[3] = (char)(0x80 | (c & 0x3f));
		k = 4;
	}
	mh_buf_put(b, t, k);
}

static bool parse_unicode_escape(sj *j, mh_buf *s)
{
	uint32_t n;
	if (!decode_hex(j, &n))
		return false;
	if (n >= 0xdc00 && n <= 0xdfff)
		return err(j, LONE_SURROGATE);
	if (n < 0xd800 || n > 0xdbff) {
		put_cp(s, n);
		return true;
	}
	uint32_t n1 = n;
	if (j->i >= j->n)
		return err(j, EOF_STRING);
	if (j->p[j->i] != '\\') {
		j->i++;
		return err(j, END_HEX);
	}
	j->i++;
	if (j->i >= j->n)
		return err(j, EOF_STRING);
	if (j->p[j->i] != 'u') {
		j->i++;
		return err(j, END_HEX);
	}
	j->i++;
	uint32_t n2;
	if (!decode_hex(j, &n2))
		return false;
	if (n2 < 0xdc00 || n2 > 0xdfff)
		return err(j, LONE_SURROGATE);
	put_cp(s, (((n1 - 0xd800) << 10) | (n2 - 0xdc00)) + 0x10000);
	return true;
}

static bool parse_escape(sj *j, mh_buf *s)
{
	if (j->i >= j->n)
		return err(j, EOF_STRING);
	uint8_t c = j->p[j->i++];
	switch (c) {
	case '"':
		mh_buf_putc(s, '"');
		return true;
	case '\\':
		mh_buf_putc(s, '\\');
		return true;
	case '/':
		mh_buf_putc(s, '/');
		return true;
	case 'b':
		mh_buf_putc(s, '\b');
		return true;
	case 'f':
		mh_buf_putc(s, '\f');
		return true;
	case 'n':
		mh_buf_putc(s, '\n');
		return true;
	case 'r':
		mh_buf_putc(s, '\r');
		return true;
	case 't':
		mh_buf_putc(s, '\t');
		return true;
	case 'u':
		return parse_unicode_escape(j, s);
	default:
		return err(j, INV_ESCAPE);
	}
}

/* parse_str (après le guillemet ouvrant). StrRead : le texte est de l'UTF-8 valide. */
static bool parse_str(sj *j, mh_buf *s)
{
	for (;;) {
		size_t start = j->i;
		while (j->i < j->n && j->p[j->i] != '"' && j->p[j->i] != '\\' && j->p[j->i] >= 0x20)
			j->i++;
		mh_buf_put(s, j->p + start, j->i - start);
		if (j->i == j->n)
			return err(j, EOF_STRING);
		uint8_t c = j->p[j->i];
		if (c == '"') {
			j->i++;
			break;
		}
		if (c == '\\') {
			j->i++;
			if (!parse_escape(j, s))
				return false;
			continue;
		}
		j->i++;
		return err(j, CTRL_CHAR);
	}
	if (mh_buf_failed(s))
		return oom(j);
	return true;
}

/* ---- valeurs (deserialize_any de Value) ---- */

static mj *de_any(sj *j);

static int has_next_element(sj *j, bool *first)
{
	int c = ws(j);
	if (c < 0)
		return peek_err(j, EOF_LIST), -1;
	if (c == ']')
		return 0;
	if (*first) {
		*first = false;
		return 1;
	}
	if (c == ',') {
		j->i++;
		int d = ws(j);
		if (d == ']')
			return peek_err(j, TRAILING_COMMA), -1;
		if (d < 0)
			return peek_err(j, EOF_VALUE), -1;
		return 1;
	}
	return peek_err(j, EXP_LIST_COMMA), -1;
}

static int has_next_key(sj *j, bool *first)
{
	int c = ws(j);
	if (c < 0)
		return peek_err(j, EOF_OBJECT), -1;
	if (c == '}')
		return 0;
	if (*first) {
		*first = false;
		if (c == '"')
			return 1;
		return peek_err(j, KEY_STRING), -1;
	}
	if (c == ',') {
		j->i++;
		int d = ws(j);
		if (d == '"')
			return 1;
		if (d == '}')
			return peek_err(j, TRAILING_COMMA), -1;
		if (d < 0)
			return peek_err(j, EOF_VALUE), -1;
		return peek_err(j, KEY_STRING), -1;
	}
	return peek_err(j, EXP_OBJ_COMMA), -1;
}

static bool end_seq(sj *j)
{
	int c = ws(j);
	if (c == ']') {
		j->i++;
		return true;
	}
	if (c == ',') {
		j->i++;
		return ws(j) == ']' ? peek_err(j, TRAILING_COMMA) : peek_err(j, TRAILING_CHARS);
	}
	return c >= 0 ? peek_err(j, TRAILING_CHARS) : peek_err(j, EOF_LIST);
}

static bool end_map(sj *j)
{
	int c = ws(j);
	if (c == '}') {
		j->i++;
		return true;
	}
	if (c == ',')
		return peek_err(j, TRAILING_COMMA);
	return c >= 0 ? peek_err(j, TRAILING_CHARS) : peek_err(j, EOF_OBJECT);
}

static mj *seq(sj *j)
{
	mj *a = mj_arr();
	if (!a)
		return oom(j), nullptr;
	bool first = true;
	for (;;) {
		int h = has_next_element(j, &first);
		if (h < 0) {
			mj_free(a);
			return nullptr;
		}
		if (h == 0)
			break;
		mj *x = de_any(j);
		if (!x) {
			mj_free(a);
			return nullptr;
		}
		if (!mj_push(a, x)) {
			mj_free(a);
			return oom(j), nullptr;
		}
	}
	if (!end_seq(j)) {
		mj_free(a);
		return nullptr;
	}
	return a;
}

static mj *map(sj *j)
{
	mj *o = mj_obj();
	if (!o)
		return oom(j), nullptr;
	bool first = true;
	mh_buf key;
	mh_buf_init(&key, 0);
	for (;;) {
		int h = has_next_key(j, &first);
		if (h < 0)
			goto fail;
		if (h == 0)
			break;
		j->i++; /* guillemet */
		mh_buf_reset(&key);
		if (!parse_str(j, &key))
			goto fail;
		int c = ws(j);
		if (c != ':') {
			if (c >= 0)
				peek_err(j, EXP_COLON);
			else
				peek_err(j, EOF_OBJECT);
			goto fail;
		}
		j->i++;
		mj *x = de_any(j);
		if (!x)
			goto fail;
		if (!set_n(o, key.data ? key.data : "", key.len, x)) {
			oom(j);
			goto fail;
		}
	}
	mh_buf_free(&key);
	if (!end_map(j)) {
		mj_free(o);
		return nullptr;
	}
	return o;
fail:
	mh_buf_free(&key);
	mj_free(o);
	return nullptr;
}

static mj *de_any(sj *j)
{
	int c = ws(j);
	if (c < 0)
		return peek_err(j, EOF_VALUE), nullptr;
	switch (c) {
	case 'n':
	case 't':
	case 'f': {
		j->i++;
		if (!parse_ident(j, c == 'n' ? "ull" : c == 't' ? "rue" : "alse"))
			return nullptr;
		mj *v = c == 'n' ? mj_null() : mj_bool(c == 't');
		return v ? v : (oom(j), nullptr);
	}
	case '"': {
		j->i++;
		mh_buf s;
		mh_buf_init(&s, 0);
		if (!parse_str(j, &s)) {
			mh_buf_free(&s);
			return nullptr;
		}
		mj *v = mj_strn(s.data ? s.data : "", s.len);
		mh_buf_free(&s);
		return v ? v : (oom(j), nullptr);
	}
	case '[':
	case '{': {
		if (--j->depth == 0)
			return peek_err(j, RECURSION), nullptr;
		j->i++;
		mj *v = c == '[' ? seq(j) : map(j);
		j->depth++;
		return v;
	}
	default:
		if (c == '-' || (c >= '0' && c <= '9')) {
			mj *v = mk(MJ_U64);
			if (!v)
				return oom(j), nullptr;
			if (c == '-')
				j->i++;
			if (!parse_integer(j, c != '-', v)) {
				free(v);
				return nullptr;
			}
			return v;
		}
		return peek_err(j, EXP_VALUE), nullptr;
	}
}

mj *mj_parse(const char *s, size_t n, mh_buf *err)
{
	sj j = {(const uint8_t *)(s ? s : ""), s ? n : 0, 0, false, false, 0, nullptr, 128};
	mj *v = de_any(&j);
	if (v && ws(&j) >= 0) {
		peek_err(&j, TRAILING_CHARS);
		mj_free(v);
		v = nullptr;
	}
	if (v)
		return v;
	if (j.oom || !j.code)
		return nullptr;
	size_t start = 0, line = 1;
	for (size_t k = 0; k < j.pos; k++)
		if (j.p[k] == '\n') {
			line++;
			start = k + 1;
		}
	mh_buf_putf(err, "%s at line %zu column %zu", j.code, line, j.pos - start);
	return nullptr;
}
