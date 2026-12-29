/*
 * Reproduction de serde_json 1.0 (SliceRead, Deserializer::deserialize_struct, MapAccess,
 * ignore_value) et de serde_path_to_error, pour des structures plates. Positions des erreurs :
 * `error` = position de l'octet courant (index), `peek_error` = index + 1 (borné à la longueur),
 * ligne et colonne comptées en octets comme serde_json (position_of_index).
 *
 * Écarts connus (C plus strict ou message approché, jamais plus permissif) : échappements \u
 * avec substituts (surrogates) mal formés (refusés, message approché). Les réels de
 * « invalid type: floating point … » sont écrits comme serde_json, par zmij (float_display).
 */
#include "serde.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "chrono.h"
#include "reports.h"
#include "http.h"
#include "json.h"

#include "mh_common.h"

typedef struct {
	const unsigned char *s;
	size_t n, i;
	mh_buf *err;
	bool data;        /* erreur de données (sinon de syntaxe) */
	int rem;          /* remaining_depth de serde_json (128 au départ) */
	/* Chemin en cours (serde_path_to_error) : « set.qc_enabled », « mountpoints[2] »… */
	mh_buf path; /* borné par la taille du corps (256 Kio) */
	size_t known;
	bool nopath; /* serde_json seul : jamais de chemin dans le message */
} rd;

/* Chemin de serde_path_to_error : segments « clé » (Map), « [i] » (Seq) et « ? » (clé pas
 * encore lue : erreur pendant next_key_seed). Le chemin n'est écrit que s'il contient au moins
 * un segment connu (Path::is_only_unknown). `known` compte les segments connus. */
typedef struct {
	size_t len, known;
} mark;

static mark push_seg(rd *r, const char *k, size_t kl, bool known)
{
	mark old = {r->path.len, r->known};
	if (r->path.len)
		mh_buf_putc(&r->path, '.');
	mh_buf_put(&r->path, k, kl);
	r->known += known;
	return old;
}

static mark push_key(rd *r, const char *k, size_t kl)
{
	return push_seg(r, k, kl, true);
}

static mark push_unknown(rd *r)
{
	return push_seg(r, "?", 1, false);
}

static mark push_idx(rd *r, size_t k)
{
	mark old = {r->path.len, r->known};
	mh_buf_putf(&r->path, "[%zu]", k);
	r->known++;
	return old;
}

/* Retour au segment parent (le tampon ne fait que raccourcir : jamais d'échec). */
static void pop(rd *r, mark old)
{
	if (old.len <= r->path.len) {
		r->path.len = old.len;
		if (r->path.data)
			r->path.data[old.len] = '\0';
	}
	r->known = old.known;
}

/* Champs d'une structure lue ; PATCH /bases en a 34. */
#define CHAMPS_MAX 48
enum { E_OK = 0, E_FAIL = -1 };

static void at(const rd *r, size_t idx, size_t *line, size_t *col)
{
	size_t start = 0, l = 1;
	for (size_t k = 0; k < idx; k++)
		if (r->s[k] == '\n') {
			l++;
			start = k + 1;
		}
	*line = l;
	*col = idx - start;
}

#include "str_debug_table.h"

/* <str as Debug> sans les guillemets : UTF-8 valide en entrée (texte décodé par parse_str). */
static void str_debug(const char *p, size_t n, mh_buf *out)
{
	const unsigned char *u = (const unsigned char *)p;
	for (size_t i = 0; i < n;) {
		unsigned char c = u[i];
		size_t w = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
		if (w > n - i)
			w = n - i;
		uint32_t cp = w == 1 ? c
			      : w == 2 ? (uint32_t)(c & 0x1F) << 6 | (u[i + 1] & 0x3F)
			      : w == 3 ? (uint32_t)(c & 0x0F) << 12 | (uint32_t)(u[i + 1] & 0x3F) << 6 | (u[i + 2] & 0x3F)
				       : (uint32_t)(c & 0x07) << 18 | (uint32_t)(u[i + 1] & 0x3F) << 12 |
						 (uint32_t)(u[i + 2] & 0x3F) << 6 | (u[i + 3] & 0x3F);
		const char *e = cp == 0 ? "\\0" : cp == '\t' ? "\\t" : cp == '\r' ? "\\r" : cp == '\n' ? "\\n"
			      : cp == '"' ? "\\\"" : cp == '\\' ? "\\\\" : nullptr;
		if (e) {
			mh_buf_puts(out, e);
		} else {
			size_t lo = 0, hi = sizeof STR_DEBUG_ESC / sizeof STR_DEBUG_ESC[0];
			while (lo < hi) {
				size_t mid = (lo + hi) / 2;
				if (STR_DEBUG_ESC[mid][1] < cp)
					lo = mid + 1;
				else
					hi = mid;
			}
			if (lo < sizeof STR_DEBUG_ESC / sizeof STR_DEBUG_ESC[0] && STR_DEBUG_ESC[lo][0] <= cp)
				mh_buf_putf(out, "\\u{%x}", (unsigned)cp);
			else
				mh_buf_put(out, p + i, w);
		}
		i += w;
	}
}

void mh_str_debug(const char *p, size_t n, mh_buf *out)
{
	str_debug(p, n, out);
}

static int fail_at(rd *r, size_t idx, bool data, const char *fmt, ...)
	__attribute__((format(printf, 4, 5)));
static int fail_at(rd *r, size_t idx, bool data, const char *fmt, ...)
{
	if (r->err->len)
		return E_FAIL; /* première erreur seulement */
	size_t line, col;
	at(r, idx, &line, &col);
	if (r->known && !r->nopath) {
		mh_buf_put(r->err, r->path.data ? r->path.data : "", r->path.len);
		mh_buf_puts(r->err, ": ");
	}
	va_list ap;
	va_start(ap, fmt);
	mh_buf_vputf(r->err, fmt, ap);
	va_end(ap);
	mh_buf_putf(r->err, " at line %zu column %zu", line, col);
	r->data = data;
	return E_FAIL;
}

#define ERR(r, msg) fail_at((r), (r)->i, false, "%s", (msg))
#define PEEK_ERR(r, msg) fail_at((r), (r)->i + 1 < (r)->n ? (r)->i + 1 : (r)->n, false, "%s", (msg))

static int peek_ws(rd *r)
{
	while (r->i < r->n && (r->s[r->i] == ' ' || r->s[r->i] == '\n' || r->s[r->i] == '\t' ||
			       r->s[r->i] == '\r'))
		r->i++;
	return r->i < r->n ? r->s[r->i] : -1;
}

static int parse_ident(rd *r, const char *rest)
{
	for (; *rest; rest++) {
		if (r->i >= r->n)
			return ERR(r, "EOF while parsing a value");
		if (r->s[r->i++] != (unsigned char)*rest)
			return ERR(r, "expected ident");
	}
	return E_OK;
}

static int hexv(unsigned char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

static int hex4(rd *r, unsigned *out)
{
	if (r->n - r->i < 4) {
		r->i = r->n;
		return ERR(r, "EOF while parsing a string");
	}
	unsigned v = 0;
	for (int k = 0; k < 4; k++) {
		int h = hexv(r->s[r->i++]);
		if (h < 0)
			return ERR(r, "invalid escape");
		v = v * 16 + (unsigned)h;
	}
	*out = v;
	return E_OK;
}

static void put_utf8(mh_buf *b, unsigned cp)
{
	char t[4];
	size_t k;
	if (cp < 0x80) {
		t[0] = (char)cp;
		k = 1;
	} else if (cp < 0x800) {
		t[0] = (char)(0xc0 | (cp >> 6));
		t[1] = (char)(0x80 | (cp & 0x3f));
		k = 2;
	} else if (cp < 0x10000) {
		t[0] = (char)(0xe0 | (cp >> 12));
		t[1] = (char)(0x80 | ((cp >> 6) & 0x3f));
		t[2] = (char)(0x80 | (cp & 0x3f));
		k = 3;
	} else {
		t[0] = (char)(0xf0 | (cp >> 18));
		t[1] = (char)(0x80 | ((cp >> 12) & 0x3f));
		t[2] = (char)(0x80 | ((cp >> 6) & 0x3f));
		t[3] = (char)(0x80 | (cp & 0x3f));
		k = 4;
	}
	mh_buf_put(b, t, k);
}

/* Chaîne après le « " » ouvrant (déjà mangé). `out` NULL : ignorée (pas de contrôle UTF-8,
 * comme ignore_str). Sinon validée (parse_str). */
static int parse_str(rd *r, mh_buf *out)
{
	for (;;) {
		if (r->i >= r->n)
			return ERR(r, "EOF while parsing a string");
		unsigned char c = r->s[r->i];
		if (c == '"') {
			r->i++;
			if (out && mh_buf_failed(out))
				return ERR(r, "out of memory");
			if (out && !mh_utf8_valid(out->data ? out->data : "", out->len))
				return ERR(r, "invalid unicode code point");
			return E_OK;
		}
		if (c < 0x20) {
			r->i++;
			return ERR(r, "control character (\\u0000-\\u001F) found while parsing a string");
		}
		if (c != '\\') {
			if (out)
				mh_buf_putc(out, (char)c);
			r->i++;
			continue;
		}
		r->i++;
		if (r->i >= r->n)
			return ERR(r, "EOF while parsing a string");
		unsigned char e = r->s[r->i++];
		char lit = 0;
		switch (e) {
		case '"': lit = '"'; break;
		case '\\': lit = '\\'; break;
		case '/': lit = '/'; break;
		case 'b': lit = '\b'; break;
		case 'f': lit = '\f'; break;
		case 'n': lit = '\n'; break;
		case 'r': lit = '\r'; break;
		case 't': lit = '\t'; break;
		case 'u': {
			unsigned v;
			if (hex4(r, &v))
				return E_FAIL;
			if (v >= 0xdc00 && v <= 0xdfff) {
				if (out)
					return ERR(r, "lone leading surrogate in hex escape");
				continue;
			}
			if (v >= 0xd800 && v <= 0xdbff) {
				if (r->i + 1 < r->n && r->s[r->i] == '\\' && r->s[r->i + 1] == 'u') {
					r->i += 2;
					unsigned lo;
					if (hex4(r, &lo))
						return E_FAIL;
					if (lo < 0xdc00 || lo > 0xdfff) {
						if (out)
							return ERR(r, "lone leading surrogate in hex escape");
						continue;
					}
					if (out)
						put_utf8(out, 0x10000 + ((v - 0xd800) << 10) + (lo - 0xdc00));
					continue;
				}
				if (out) {
					if (r->i < r->n)
						r->i++;
					return ERR(r, "unexpected end of hex escape");
				}
				continue;
			}
			if (out)
				put_utf8(out, v);
			continue;
		}
		default:
			return ERR(r, "invalid escape");
		}
		if (out)
			mh_buf_putc(out, lit);
	}
}

/* Nombre (ignore_integer / ignore_decimal / ignore_exponent), signe déjà mangé si `neg`.
 * Rend aussi sa valeur pour les messages « invalid type ». */
typedef struct {
	bool is_float, neg, big;
	uint64_t u;
	double f;
} num;

static int parse_number(rd *r, bool neg, num *out)
{
	size_t start = r->i;
	memset(out, 0, sizeof *out);
	out->neg = neg;
	if (r->i >= r->n)
		return ERR(r, "EOF while parsing a value");
	unsigned char c = r->s[r->i++];
	if (c == '0') {
		if (r->i < r->n && r->s[r->i] >= '0' && r->s[r->i] <= '9')
			return PEEK_ERR(r, "invalid number");
	} else if (c >= '1' && c <= '9') {
		uint64_t v = (uint64_t)(c - '0');
		while (r->i < r->n && r->s[r->i] >= '0' && r->s[r->i] <= '9') {
			unsigned d = (unsigned)(r->s[r->i] - '0');
			uint64_t t;
			if (ckd_mul(&t, v, (uint64_t)10) || ckd_add(&t, t, (uint64_t)d))
				out->big = true;
			else
				v = t;
			r->i++;
		}
		out->u = v;
	} else {
		return ERR(r, "invalid number");
	}
	if (r->i < r->n && r->s[r->i] == '.') {
		r->i++;
		bool digit = false;
		while (r->i < r->n && r->s[r->i] >= '0' && r->s[r->i] <= '9') {
			r->i++;
			digit = true;
		}
		if (!digit)
			return PEEK_ERR(r, "invalid number");
		out->is_float = true;
	}
	if (r->i < r->n && (r->s[r->i] == 'e' || r->s[r->i] == 'E')) {
		r->i++;
		if (r->i < r->n && (r->s[r->i] == '+' || r->s[r->i] == '-'))
			r->i++;
		if (r->i >= r->n || !(r->s[r->i] >= '0' && r->s[r->i] <= '9')) {
			if (r->i < r->n)
				r->i++;
			return ERR(r, "invalid number");
		}
		r->i++;
		while (r->i < r->n && r->s[r->i] >= '0' && r->s[r->i] <= '9')
			r->i++;
		out->is_float = true;
	}
	if (out->is_float || out->big || (neg && out->u > (uint64_t)INT64_MAX + 1) ||
	    (neg && out->u == 0)) {
		char tmp[512];
		size_t len = r->i - start;
		if (len >= sizeof tmp - 2)
			len = sizeof tmp - 2;
		tmp[0] = '-';
		memcpy(tmp + 1, r->s + start, len);
		tmp[len + 1] = '\0';
		out->f = strtod(neg ? tmp : tmp + 1, nullptr);
		if (isinf(out->f))
			return ERR(r, "number out of range");
		out->is_float = true;
	}
	return E_OK;
}

/* ignore_value : valeur quelconque, sans profondeur maximale (pile explicite). */
static int ignore_value(rd *r)
{
	char stack[4096];
	size_t depth = 0;
	for (;;) {
		int p = peek_ws(r);
		if (p < 0)
			return PEEK_ERR(r, "EOF while parsing a value");
		bool opened = false;
		num nv;
		switch (p) {
		case 'n': r->i++; if (parse_ident(r, "ull")) return E_FAIL; break;
		case 't': r->i++; if (parse_ident(r, "rue")) return E_FAIL; break;
		case 'f': r->i++; if (parse_ident(r, "alse")) return E_FAIL; break;
		case '-': r->i++; if (parse_number(r, true, &nv)) return E_FAIL; break;
		case '"': r->i++; if (parse_str(r, nullptr)) return E_FAIL; break;
		case '[':
		case '{':
			if (depth >= sizeof stack)
				return ERR(r, "recursion limit exceeded");
			stack[depth++] = (char)p;
			r->i++;
			opened = true;
			break;
		default:
			if (p >= '0' && p <= '9') {
				if (parse_number(r, false, &nv))
					return E_FAIL;
				break;
			}
			return PEEK_ERR(r, "expected value");
		}
		bool accept_comma = !opened;
		if (!opened && depth == 0)
			return E_OK;
		for (;;) {
			char frame = stack[depth - 1];
			int q = peek_ws(r);
			if (q == ',' && accept_comma) {
				r->i++;
				break;
			}
			if ((q == ']' && frame == '[') || (q == '}' && frame == '{')) {
				r->i++;
				depth--;
				if (depth == 0)
					return E_OK;
				accept_comma = true;
				continue;
			}
			if (q < 0)
				return PEEK_ERR(r, frame == '[' ? "EOF while parsing a list"
								: "EOF while parsing an object");
			if (accept_comma)
				return PEEK_ERR(r, frame == '[' ? "expected `,` or `]`" : "expected `,` or `}`");
			break;
		}
		if (stack[depth - 1] == '{') {
			int q = peek_ws(r);
			if (q == '"')
				r->i++;
			else if (q < 0)
				return PEEK_ERR(r, "EOF while parsing an object");
			else
				return PEEK_ERR(r, "key must be a string");
			if (parse_str(r, nullptr))
				return E_FAIL;
			q = peek_ws(r);
			if (q == ':')
				r->i++;
			else if (q < 0)
				return PEEK_ERR(r, "EOF while parsing an object");
			else
				return PEEK_ERR(r, "expected `:`");
		}
	}
}

/* Texte « Unexpected » de serde pour la valeur à la position courante (peek_invalid_type) ;
 * la valeur est consommée sauf « [ » et « { ». */
/* Unexpected::Float dans les messages de serde_json 1.0.157 (JsonUnexpected, error.rs) : réel
 * écrit par zmij 1.0.23 (mh_json_put_f64 : le plus court qui relit la valeur, notation fixe
 * pour un exposant de -5 à 15, sinon « 1.8446744073709552e+19 », « 1e-7 »), et non pas le
 * Display de Rust (WithDecimalPoint de serde). inf, -inf et NaN comme zmij (« inf », « -inf »,
 * « NaN »). Relevé par l'oracle de gnss-sim flotte (entier JSON au-delà de u64). */
static void float_display(double f, char *t, size_t n)
{
	if (isnan(f)) {
		snprintf(t, n, "NaN");
		return;
	}
	if (isinf(f)) {
		snprintf(t, n, "%sinf", f < 0 ? "-" : "");
		return;
	}
	mh_buf b;
	mh_buf_init(&b, 0);
	mh_json_put_f64(f, &b);
	snprintf(t, n, "%.*s", (int)b.len, b.data ? b.data : "");
	mh_buf_free(&b);
}

static int invalid_type(rd *r, const char *expected)
{
	int p = peek_ws(r);
	char what[600];
	num nv;
	switch (p) {
	case 'n': r->i++; if (parse_ident(r, "ull")) return E_FAIL; snprintf(what, sizeof what, "null"); break;
	case 't': r->i++; if (parse_ident(r, "rue")) return E_FAIL; snprintf(what, sizeof what, "boolean `true`"); break;
	case 'f': r->i++; if (parse_ident(r, "alse")) return E_FAIL; snprintf(what, sizeof what, "boolean `false`"); break;
	case '[': snprintf(what, sizeof what, "sequence"); break;
	case '{': snprintf(what, sizeof what, "map"); break;
	case '"': {
		r->i++;
		mh_buf s;
		mh_buf_init(&s, 0);
		if (parse_str(r, &s)) {
			mh_buf_free(&s);
			return E_FAIL;
		}
		/* Debug de &str (Unexpected::Str) : chaîne entière, \0 \t \r \n \" \\, et \u{…} pour
		 * les scalaires que Rust juge non imprimables (src/str_debug_table.h). */
		mh_buf q;
		mh_buf_init(&q, 0);
		str_debug(s.data ? s.data : "", s.len, &q);
		mh_buf_putc(&q, 0);
		int rc = fail_at(r, r->i, true, "invalid type: string \"%s\", expected %s",
				 mh_buf_failed(&q) ? "" : q.data, expected);
		if (mh_buf_failed(&q))
			r->err->failed = true;
		mh_buf_free(&q);
		mh_buf_free(&s);
		return rc;
	}
	default:
		if (p == '-' || (p >= '0' && p <= '9')) {
			bool neg = p == '-';
			if (neg)
				r->i++;
			if (parse_number(r, neg, &nv))
				return E_FAIL;
			if (nv.is_float) {
				char t[400];
				float_display(nv.f, t, sizeof t);
				snprintf(what, sizeof what, "floating point `%s`", t);
			} else if (neg) {
				snprintf(what, sizeof what, "integer `-%" PRIu64 "`", nv.u);
			} else {
				snprintf(what, sizeof what, "integer `%" PRIu64 "`", nv.u);
			}
			break;
		}
		if (p < 0)
			return PEEK_ERR(r, "EOF while parsing a value");
		return PEEK_ERR(r, "expected value");
	}
	return fail_at(r, r->i, true, "invalid type: %s, expected %s", what, expected);
}

static int parse_struct(rd *r, mh_field *f, size_t nf, const char *sname, bool deny);

/* Entier ou réel déjà lu (début `start`, signe compris) en valeur JSON, comme
 * serde_json::Value : entier i64 (ou u64 au-delà, en réel faute de mieux dans jansson), réel
 * relu par l'algorithme de serde_json (json.c, sans float_roundtrip). */
static json_t *number_json(rd *r, size_t start, const num *nv)
{
	if (!nv->is_float) {
		if (nv->neg)
			return json_integer(nv->u == (uint64_t)INT64_MAX + 1 ? INT64_MIN : -(json_int_t)nv->u);
		if (nv->u <= (uint64_t)INT64_MAX)
			return json_integer((json_int_t)nv->u);
	}
	return mh_json_parse_serde((const char *)r->s + start, r->i - start);
}

/* serde_json::Value (deserialize_any) : mêmes refus et messages ; limite de récursion de
 * serde_json (remaining_depth, partagée avec les structures englobantes). `*out` à libérer. */
static int json_value(rd *r, json_t **out)
{
	*out = nullptr;
	int p = peek_ws(r);
	if (p < 0)
		return PEEK_ERR(r, "EOF while parsing a value");
	switch (p) {
	case 'n': r->i++; if (parse_ident(r, "ull")) return E_FAIL; *out = json_null(); return E_OK;
	case 't': r->i++; if (parse_ident(r, "rue")) return E_FAIL; *out = json_true(); return E_OK;
	case 'f': r->i++; if (parse_ident(r, "alse")) return E_FAIL; *out = json_false(); return E_OK;
	case '"': {
		r->i++;
		mh_buf s;
		mh_buf_init(&s, 0);
		int rc = parse_str(r, &s);
		if (rc == E_OK && !(*out = json_stringn(s.data ? s.data : "", s.len)))
			rc = ERR(r, "out of memory");
		mh_buf_free(&s);
		return rc;
	}
	case '[':
	case '{': {
		if (--r->rem == 0)
			return PEEK_ERR(r, "recursion limit exceeded");
		r->i++;
		bool obj = p == '{';
		json_t *v = obj ? json_object() : json_array();
		if (!v)
			return ERR(r, "out of memory");
		bool first = true;
		int rc = E_OK;
		for (;;) {
			/* objet : erreurs de next_key_seed avec le segment « ? » */
			mark km = obj ? push_unknown(r) : (mark){r->path.len, r->known};
			int q = peek_ws(r);
			if (q == (obj ? '}' : ']')) {
				pop(r, km);
				break;
			}
			if (q == ',' && !first) {
				r->i++;
				q = peek_ws(r);
				if (q == (obj ? '}' : ']')) {
					rc = PEEK_ERR(r, "trailing comma");
					break;
				}
				if (q < 0) {
					rc = PEEK_ERR(r, "EOF while parsing a value");
					break;
				}
			} else if (q < 0) {
				rc = PEEK_ERR(r, obj ? "EOF while parsing an object" : "EOF while parsing a list");
				break;
			} else if (!first) {
				rc = PEEK_ERR(r, obj ? "expected `,` or `}`" : "expected `,` or `]`");
				break;
			}
			first = false;
			json_t *x = nullptr;
			if (obj) {
				if (q != '"') {
					rc = PEEK_ERR(r, "key must be a string");
					break;
				}
				r->i++;
				mh_buf k;
				mh_buf_init(&k, 0);
				if (parse_str(r, &k)) {
					mh_buf_free(&k);
					rc = E_FAIL;
					break;
				}
				pop(r, km);
				int c = peek_ws(r);
				if (c == ':')
					r->i++;
				else
					rc = PEEK_ERR(r, c < 0 ? "EOF while parsing an object" : "expected `:`");
				if (rc == E_OK) {
					mark vm = push_key(r, k.data ? k.data : "", k.len);
					rc = json_value(r, &x);
					pop(r, vm);
				}
				/* clé en double : la dernière gagne (Map::insert) */
				if (rc == E_OK && json_object_setn_new(v, k.data ? k.data : "", k.len, x) != 0)
					rc = ERR(r, "out of memory");
				mh_buf_free(&k);
			} else {
				mark em = push_idx(r, json_array_size(v));
				rc = json_value(r, &x);
				pop(r, em);
				if (rc == E_OK && json_array_append_new(v, x) != 0)
					rc = ERR(r, "out of memory");
			}
			if (rc != E_OK)
				break;
		}
		r->rem++;
		if (rc != E_OK) {
			json_decref(v);
			return rc;
		}
		r->i++; /* end_seq / end_map */
		*out = v;
		return E_OK;
	}
	default:
		if (p == '-' || (p >= '0' && p <= '9')) {
			size_t start = r->i;
			bool neg = p == '-';
			if (neg)
				r->i++;
			num nv;
			if (parse_number(r, neg, &nv))
				return E_FAIL;
			if (!(*out = number_json(r, start, &nv)))
				return ERR(r, "number out of range");
			return E_OK;
		}
		return PEEK_ERR(r, "expected value");
	}
}

/* Vec<String> (deserialize_seq, VecVisitor, end_seq) après le « [ » déjà mangé. */
static int string_seq(rd *r, mh_field *f)
{
	size_t cap = 0;
	for (size_t k = 0;; k++) {
		int p = peek_ws(r);
		if (p == ']')
			break;
		if (k > 0) {
			if (p < 0)
				return PEEK_ERR(r, "EOF while parsing a list");
			if (p != ',')
				return PEEK_ERR(r, "expected `,` or `]`");
			r->i++;
			p = peek_ws(r);
			if (p == ']')
				return PEEK_ERR(r, "trailing comma");
		}
		if (p < 0)
			return PEEK_ERR(r, k > 0 ? "EOF while parsing a value" : "EOF while parsing a list");
		mark old = push_idx(r, k);
		if (p != '"') {
			int rc = invalid_type(r, "a string");
			pop(r, old);
			return rc;
		}
		r->i++;
		mh_buf s;
		mh_buf_init(&s, 0);
		if (parse_str(r, &s)) {
			mh_buf_free(&s);
			pop(r, old);
			return E_FAIL;
		}
		pop(r, old);
		if (f->nsv == cap) {
			size_t nc = cap ? cap * 2 : 8;
			char **nv = realloc(f->sv, nc * sizeof *nv);
			if (nv)
				f->sv = nv;
			size_t *nl = nv ? realloc(f->svl, nc * sizeof *nl) : nullptr;
			if (nl)
				f->svl = nl;
			if (!nv || !nl) {
				mh_buf_free(&s);
				return ERR(r, "out of memory");
			}
			cap = nc;
		}
		f->svl[f->nsv] = s.len;
		f->sv[f->nsv] = s.data ? mh_buf_steal(&s, nullptr) : strdup("");
		if (!f->sv[f->nsv])
			return ERR(r, "out of memory");
		f->nsv++;
	}
	r->i++;
	return E_OK;
}


/* Entier non signé borné (u8, u16, u32) comme serde : refus de type, puis de valeur. */
static int unsigned_value(rd *r, const char *tn, uint64_t lim, int64_t *out)
{
	int p = peek_ws(r);
	if (!(p == '-' || (p >= '0' && p <= '9')))
		return invalid_type(r, tn);
	bool neg = p == '-';
	size_t save = r->i;
	if (neg)
		r->i++;
	num nv;
	if (parse_number(r, neg, &nv))
		return E_FAIL;
	if (nv.is_float) {
		r->i = save;
		return invalid_type(r, tn);
	}
	if (neg && nv.u != 0)
		return fail_at(r, r->i, true, "invalid value: integer `-%" PRIu64 "`, expected %s", nv.u, tn);
	if (nv.u > lim)
		return fail_at(r, r->i, true, "invalid value: integer `%" PRIu64 "`, expected %s", nv.u, tn);
	*out = (int64_t)nv.u;
	return E_OK;
}

/* Fin d'un tableau de taille fixe (end_seq) : « ] », sinon virgule finale ou caractères en trop. */
static int seq_end(rd *r)
{
	int p = peek_ws(r);
	if (p == ']') {
		r->i++;
		return E_OK;
	}
	if (p == ',') {
		r->i++;
		if (peek_ws(r) == ']')
			return PEEK_ERR(r, "trailing comma");
		return PEEK_ERR(r, "trailing characters");
	}
	if (p < 0)
		return PEEK_ERR(r, "EOF while parsing a list");
	return PEEK_ERR(r, "trailing characters");
}

/* BTreeSet<u16> : tableau JSON trié sans doublon dans f->j. */
static void bits_set(mh_field *f, unsigned v)
{
	if (!f->j)
		f->j = json_array();
	size_t n = json_array_size(f->j), k = 0;
	while (k < n && (unsigned)json_integer_value(json_array_get(f->j, k)) < v)
		k++;
	if (k < n && (unsigned)json_integer_value(json_array_get(f->j, k)) == v)
		return;
	json_array_insert_new(f->j, k, json_integer((json_int_t)v));
}

/* BTreeMap<u16, u32> : clés « nombre entre guillemets » (MapKey::deserialize_number de
 * serde_json), valeurs u32 ; la dernière valeur d'une clé gagne. Objet {clé texte : valeur}. */
static int u16_map(rd *r, mh_field *f)
{
	json_decref(f->j);
	f->j = json_object();
	if (!f->j)
		return ERR(r, "out of memory");
	bool first = true;
	for (;;) {
		int p = peek_ws(r);
		if (p == '}')
			break;
		if (p < 0)
			return PEEK_ERR(r, "EOF while parsing an object");
		if (!first) {
			if (p != ',')
				return PEEK_ERR(r, "expected `,` or `}`");
			r->i++;
			p = peek_ws(r);
			if (p == '}')
				return PEEK_ERR(r, "trailing comma");
			if (p < 0)
				return PEEK_ERR(r, "EOF while parsing a value");
		}
		if (p != '"')
			return PEEK_ERR(r, "key must be a string");
		first = false;
		mark km = push_unknown(r);
		r->i++; /* « " » */
		int q = r->i < r->n ? r->s[r->i] : -1;
		if (!(q == '-' || (q >= '0' && q <= '9'))) {
			int rc = fail_at(r, r->i, false, "invalid value: expected key to be a number in quotes");
			pop(r, km);
			return rc;
		}
		/* serde_path_to_error : le segment est le texte du nombre lu. */
		size_t ks = r->i, ke = ks;
		while (ke < r->n && strchr("-+.0123456789eE", r->s[ke]) && r->s[ke])
			ke++;
		pop(r, km);
		km = push_key(r, (const char *)r->s + ks, ke - ks);
		int64_t key;
		int rc = unsigned_value(r, "u16", UINT16_MAX, &key);
		if (rc) {
			pop(r, km);
			return E_FAIL;
		}
		if (r->i >= r->n || r->s[r->i] != '"') {
			rc = PEEK_ERR(r, "expected `\"`");
			pop(r, km);
			return rc;
		}
		r->i++;
		pop(r, km);
		q = peek_ws(r);
		if (q != ':')
			return PEEK_ERR(r, q < 0 ? "EOF while parsing an object" : "expected `:`");
		r->i++;
		char ktxt[16];
		snprintf(ktxt, sizeof ktxt, "%" PRId64, key);
		mark old = push_key(r, (const char *)r->s + ks, ke - ks);
		int64_t v;
		rc = unsigned_value(r, "u32", UINT32_MAX, &v);
		pop(r, old);
		if (rc)
			return E_FAIL;
		json_object_set_new(f->j, ktxt, json_integer(v));
	}
	r->i++;
	return E_OK;
}

/* Valeur d'un champ typé (deserialize_str, deserialize_option, i64, i32, f64, bool, Vec<String>,
 * Value, sous-structure). */
static void fields_init(mh_field *f, size_t nf);

/* Résultats d'une sous-structure lue, en objet JSON (MH_T_STRUCTVEC). */
static json_t *fields_json(const mh_field *f, size_t nf)
{
	json_t *o = json_object();
	for (size_t k = 0; o && k < nf; k++) {
		if (!f[k].present)
			continue;
		json_t *v = nullptr;
		switch (f[k].type) {
		case MH_T_STR:
		case MH_T_OPT_STR:
		case MH_T_OPT_UUID:
		case MH_T_UUID:
			v = json_stringn(f[k].s ? f[k].s : "", f[k].len);
			break;
		case MH_T_STRVEC:
		case MH_T_OPT_STRVEC:
			v = json_array();
			for (size_t i = 0; v && i < f[k].nsv; i++)
				if (json_array_append_new(v, json_stringn(f[k].sv[i], f[k].svl[i])) != 0) {
					json_decref(v);
					v = nullptr;
				}
			break;
		case MH_T_UTC:
		case MH_T_OPT_UTC:
			v = json_pack("{s:I, s:i}", "s", (json_int_t)f[k].i, "ns", (int)f[k].ns);
			break;
		case MH_T_BOOL:
		case MH_T_OPT_BOOL:
			v = json_boolean(f[k].b);
			break;
		case MH_T_F64:
		case MH_T_OPT_F64:
			v = json_real(f[k].d);
			break;
		case MH_T_VALUE:
		case MH_T_OPT_VALUE:
		case MH_T_OPT_VALUEVEC:
		case MH_T_STRUCTVEC:
		case MH_T_U32VEC:
			v = json_incref(f[k].j);
			break;
		case MH_T_U64:
			v = f[k].u > (uint64_t)INT64_MAX ? json_real((double)f[k].u) : json_integer((json_int_t)f[k].u);
			break;
		case MH_T_U16:
		case MH_T_USIZE:
		case MH_T_OPT_USIZE:
		case MH_T_OPT_U32:
		case MH_T_OPT_U64:
			v = json_integer((json_int_t)f[k].u); /* u64 rangé tel quel (relu en uint64_t) */
			break;
		case MH_T_USIZEVEC:
			v = json_incref(f[k].j);
			break;
		case MH_T_F64X2:
			v = json_pack("[f, f]", f[k].dv[0], f[k].dv[1]);
			break;
		default:
			v = json_integer((json_int_t)f[k].i);
			break;
		}
		if (!v || json_object_set_new(o, f[k].name, v) != 0) {
			json_decref(o);
			o = nullptr;
		}
	}
	return o;
}

json_t *mh_fields_json(const mh_field *f, size_t nf)
{
	return fields_json(f, nf);
}

/* Variante d'une énumération (deserialize_identifier). */
static int enum_ident(rd *r, mh_field *f)
{
	int p = peek_ws(r);
	if (p != '"')
		return invalid_type(r, "variant identifier");
	r->i++;
	mh_buf s;
	mh_buf_init(&s, 0);
	if (parse_str(r, &s)) {
		mh_buf_free(&s);
		return E_FAIL;
	}
	for (size_t k = 0; k < f->nvariants; k++)
		if (strlen(f->variants[k]) == s.len && (s.len == 0 || !memcmp(f->variants[k], s.data, s.len))) {
			mh_buf_free(&s);
			f->i = (int64_t)k;
			return E_OK;
		}
	/* serde : unknown_variant (« expected one of `a`, `b` » ; deux : « `a` or `b` ») */
	mh_buf m;
	mh_buf_init(&m, 0);
	if (f->nvariants == 0) {
		mh_buf_puts(&m, "there are no variants");
	} else {
		mh_buf_puts(&m, f->nvariants <= 2 ? "expected " : "expected one of ");
		for (size_t k = 0; k < f->nvariants; k++) {
			if (k > 0)
				mh_buf_puts(&m, f->nvariants == 2 ? " or " : ", ");
			mh_buf_putf(&m, "`%s`", f->variants[k]);
		}
	}
	int rc = fail_at(r, r->i, true, "unknown variant `%.*s`, %.*s", (int)s.len, s.data ? s.data : "",
			 (int)m.len, m.data ? m.data : "");
	mh_buf_free(&m);
	mh_buf_free(&s);
	return rc;
}

/* deserialize_enum de serde_json pour des variantes unitaires : « "x" » ou « {"x": null} ». */
static int enum_value(rd *r, mh_field *f)
{
	int p = peek_ws(r);
	if (p == '"') {
		if (enum_ident(r, f))
			return E_FAIL;
		f->present = true;
		return E_OK;
	}
	if (p != '{')
		return PEEK_ERR(r, p < 0 ? "EOF while parsing a value" : "expected value");
	if (--r->rem == 0)
		return PEEK_ERR(r, "recursion limit exceeded");
	r->i++;
	/* variante lue comme une clé d'objet : « key must be a string » sinon */
	int k0 = peek_ws(r);
	int rc = k0 == '"' || k0 == '}' ? enum_ident(r, f)
		 : PEEK_ERR(r, k0 < 0 ? "EOF while parsing an object" : "key must be a string");
	if (rc == E_OK) {
		int q = peek_ws(r);
		if (q == ':')
			r->i++;
		else
			rc = PEEK_ERR(r, q < 0 ? "EOF while parsing an object" : "expected `:`");
	}
	if (rc == E_OK) {
		/* unit_variant : () (deserialize_unit), chemin « champ.variante » */
		const char *vn = f->variants[f->i];
		mark old = push_key(r, vn, strlen(vn));
		int q = peek_ws(r);
		if (q == 'n') {
			r->i++;
			rc = parse_ident(r, "ull");
		} else if (q < 0) {
			rc = PEEK_ERR(r, "EOF while parsing a value");
		} else {
			rc = invalid_type(r, "unit");
		}
		pop(r, old);
	}
	r->rem++;
	if (rc != E_OK)
		return rc;
	int q = peek_ws(r);
	if (q == '}') {
		r->i++;
		f->present = true;
		return E_OK;
	}
	return ERR(r, q < 0 ? "EOF while parsing an object" : "expected value");
}

/* Entier non signé sur 64 bits (u64, usize) comme serde_json : refus de type, puis de valeur. */
static int u64_value(rd *r, const char *tn, uint64_t *out)
{
	int p = peek_ws(r);
	if (!(p == '-' || (p >= '0' && p <= '9')))
		return invalid_type(r, tn);
	bool neg = p == '-';
	size_t save = r->i;
	if (neg)
		r->i++;
	num nv;
	if (parse_number(r, neg, &nv))
		return E_FAIL;
	if (nv.is_float) {
		r->i = save;
		return invalid_type(r, tn);
	}
	if (neg && nv.u != 0)
		return fail_at(r, r->i, true, "invalid value: integer `-%" PRIu64 "`, expected %s", nv.u, tn);
	*out = nv.u;
	return E_OK;
}

static int field_value(rd *r, mh_field *f)
{
	int p = peek_ws(r);
	bool opt = f->type == MH_T_OPT_STR || f->type == MH_T_OPT_I64 || f->type == MH_T_OPT_I32 ||
		   f->type == MH_T_OPT_F64 || f->type == MH_T_OPT_BOOL || f->type == MH_T_OPT_STRVEC ||
		   f->type == MH_T_OPT_VALUE || f->type == MH_T_OPT_VALUEVEC || f->type == MH_T_OPT_STRUCT || f->type == MH_T_OPT_U8 ||
		   f->type == MH_T_OPT_F64X3 || f->type == MH_T_OPT_UTC || f->type == MH_T_OPT_UUID ||
		   f->type == MH_T_OPT_USIZE || f->type == MH_T_OPT_U32 || f->type == MH_T_OPT_U64;
	if (opt && p == 'n') {
		r->i++;
		if (parse_ident(r, "ull"))
			return E_FAIL;
		f->present = false;
		f->null = true;
		return E_OK;
	}
	if (p < 0)
		return PEEK_ERR(r, "EOF while parsing a value");
	switch (f->type) {
	case MH_T_STR:
	case MH_T_OPT_STR: {
		if (p != '"')
			return invalid_type(r, "a string");
		r->i++;
		mh_buf s;
		mh_buf_init(&s, 0);
		if (parse_str(r, &s)) {
			mh_buf_free(&s);
			return E_FAIL;
		}
		free(f->s);
		f->len = s.len;
		f->s = s.data ? mh_buf_steal(&s, nullptr) : strdup("");
		f->present = f->s != nullptr;
		return f->s ? E_OK : E_FAIL;
	}
	case MH_T_ENUM:
		return enum_value(r, f);
	case MH_T_U64: {
		/* u64 : refus de type (réel, texte…), puis de valeur (négatif) */
		if (!(p == '-' || (p >= '0' && p <= '9')))
			return invalid_type(r, "u64");
		bool neg = p == '-';
		size_t save = r->i;
		if (neg)
			r->i++;
		num nv;
		if (parse_number(r, neg, &nv))
			return E_FAIL;
		if (nv.is_float) {
			r->i = save;
			return invalid_type(r, "u64");
		}
		if (neg && nv.u != 0)
			return fail_at(r, r->i, true, "invalid value: integer `-%" PRIu64 "`, expected u64", nv.u);
		f->u = nv.u;
		f->present = true;
		return E_OK;
	}
	case MH_T_U32VEC: {
		if (p != '[')
			return invalid_type(r, "a sequence");
		if (--r->rem == 0)
			return PEEK_ERR(r, "recursion limit exceeded");
		r->i++;
		json_decref(f->j);
		f->j = json_array();
		int rc = f->j ? E_OK : ERR(r, "out of memory");
		for (size_t k = 0; rc == E_OK; k++) {
			int q = peek_ws(r);
			if (q == ']')
				break;
			if (k > 0) {
				if (q < 0) {
					rc = PEEK_ERR(r, "EOF while parsing a list");
					break;
				}
				if (q != ',') {
					rc = PEEK_ERR(r, "expected `,` or `]`");
					break;
				}
				r->i++;
				q = peek_ws(r);
				if (q == ']') {
					rc = PEEK_ERR(r, "trailing comma");
					break;
				}
			}
			if (q < 0) {
				rc = PEEK_ERR(r, k > 0 ? "EOF while parsing a value" : "EOF while parsing a list");
				break;
			}
			mark old = push_idx(r, k);
			int64_t v;
			rc = unsigned_value(r, "u32", UINT32_MAX, &v);
			pop(r, old);
			if (rc == E_OK && json_array_append_new(f->j, json_integer((json_int_t)v)) != 0)
				rc = ERR(r, "out of memory");
		}
		if (rc == E_OK)
			r->i++;
		r->rem++;
		f->present = rc == E_OK;
		return rc;
	}
	case MH_T_UUID:
	case MH_T_OPT_UUID: {
		/* uuid : UuidReadableVisitor::visit_str, « UUID parsing failed: … » */
		if (p != '"')
			return invalid_type(r, "a formatted UUID string");
		r->i++;
		mh_buf s;
		mh_buf_init(&s, 0);
		if (parse_str(r, &s)) {
			mh_buf_free(&s);
			return E_FAIL;
		}
		char u[37];
		if (!mh_uuid_canon(s.data ? s.data : "", s.len, u)) {
			mh_buf m;
			mh_buf_init(&m, 0);
			mh_uuid_error(s.data ? s.data : "", s.len, &m);
			int rc = fail_at(r, r->i, true, "UUID parsing failed: %.*s", (int)m.len, m.data ? m.data : "");
			mh_buf_free(&m);
			mh_buf_free(&s);
			return rc;
		}
		mh_buf_free(&s);
		free(f->s);
		f->s = strdup(u);
		f->len = 36;
		f->present = f->s != nullptr;
		return f->s ? E_OK : E_FAIL;
	}
	case MH_T_STRUCTVEC: {
		/* Vec<T> : deserialize_seq, chaque élément lu comme la sous-structure */
		if (p != '[')
			return invalid_type(r, "a sequence");
		if (--r->rem == 0)
			return PEEK_ERR(r, "recursion limit exceeded");
		r->i++;
		json_t *arr = json_array();
		int rc = arr ? E_OK : ERR(r, "out of memory");
		for (size_t k = 0; rc == E_OK; k++) {
			int q = peek_ws(r);
			if (q == ']')
				break;
			if (k > 0) {
				if (q < 0) {
					rc = PEEK_ERR(r, "EOF while parsing a list");
					break;
				}
				if (q != ',') {
					rc = PEEK_ERR(r, "expected `,` or `]`");
					break;
				}
				r->i++;
				q = peek_ws(r);
				if (q == ']') {
					rc = PEEK_ERR(r, "trailing comma");
					break;
				}
			}
			if (q < 0) {
				rc = PEEK_ERR(r, k > 0 ? "EOF while parsing a value" : "EOF while parsing a list");
				break;
			}
			mark old = push_idx(r, k);
			fields_init(f->sub, f->nsub);
			rc = parse_struct(r, f->sub, f->nsub, f->sub_name, f->deny);
			pop(r, old);
			if (rc == E_OK) {
				json_t *o = fields_json(f->sub, f->nsub);
				if (!o || json_array_append_new(arr, o) != 0)
					rc = ERR(r, "out of memory");
			}
			mh_fields_free(f->sub, f->nsub);
		}
		if (rc == E_OK)
			r->i++;
		r->rem++;
		if (rc != E_OK) {
			json_decref(arr);
			return rc;
		}
		json_decref(f->j);
		f->j = arr;
		f->present = true;
		return E_OK;
	}
	case MH_T_UTC:
	case MH_T_OPT_UTC: {
		/* chrono : DateTimeVisitor::visit_str, erreur de serde_json à la fin de la chaîne */
		if (p != '"')
			return invalid_type(r, "an RFC 3339 formatted date and time string");
		r->i++;
		mh_buf s;
		mh_buf_init(&s, 0);
		if (parse_str(r, &s)) {
			mh_buf_free(&s);
			return E_FAIL;
		}
		const char *e = mh_chrono_parse(s.data ? s.data : "", s.len, &f->i, &f->ns);
		mh_buf_free(&s);
		if (e)
			return fail_at(r, r->i, true, "%s", e);
		f->present = true;
		return E_OK;
	}
	case MH_T_I64:
	case MH_T_OPT_I64:
	case MH_T_I32:
	case MH_T_OPT_I32: {
		bool i32 = f->type == MH_T_OPT_I32 || f->type == MH_T_I32;
		if (!(p == '-' || (p >= '0' && p <= '9')))
			return invalid_type(r, i32 ? "i32" : "i64");
		bool neg = p == '-';
		size_t save = r->i;
		if (neg)
			r->i++;
		num nv;
		if (parse_number(r, neg, &nv))
			return E_FAIL;
		if (nv.is_float) {
			r->i = save;
			return invalid_type(r, i32 ? "i32" : "i64");
		}
		uint64_t lim = i32 ? (uint64_t)INT32_MAX : (uint64_t)INT64_MAX;
		if (!neg && nv.u > lim)
			return fail_at(r, r->i, true, "invalid value: integer `%" PRIu64 "`, expected %s",
				       nv.u, i32 ? "i32" : "i64");
		if (neg && i32 && nv.u > (uint64_t)INT32_MAX + 1)
			return fail_at(r, r->i, true, "invalid value: integer `-%" PRIu64 "`, expected i32",
				       nv.u);
		f->i = neg ? (nv.u == (uint64_t)INT64_MAX + 1 ? INT64_MIN : -(int64_t)nv.u)
			   : (int64_t)nv.u;
		f->present = true;
		return E_OK;
	}
	case MH_T_F64:
	case MH_T_OPT_F64: {
		if (!(p == '-' || (p >= '0' && p <= '9')))
			return invalid_type(r, "f64");
		size_t start = r->i;
		bool neg = p == '-';
		if (neg)
			r->i++;
		num nv;
		if (parse_number(r, neg, &nv))
			return E_FAIL;
		json_t *v = number_json(r, start, &nv);
		if (!v)
			return ERR(r, "number out of range");
		f->d = json_number_value(v);
		json_decref(v);
		f->present = true;
		return E_OK;
	}
	case MH_T_BOOL:
	case MH_T_OPT_BOOL:
		if (p == 't') {
			r->i++;
			if (parse_ident(r, "rue"))
				return E_FAIL;
			f->b = true;
		} else if (p == 'f') {
			r->i++;
			if (parse_ident(r, "alse"))
				return E_FAIL;
			f->b = false;
		} else {
			return invalid_type(r, "a boolean");
		}
		f->present = true;
		return E_OK;
	case MH_T_STRVEC:
	case MH_T_OPT_STRVEC: {
		if (p != '[')
			return invalid_type(r, "a sequence");
		if (--r->rem == 0)
			return PEEK_ERR(r, "recursion limit exceeded");
		r->i++;
		int rc = string_seq(r, f);
		r->rem++;
		f->present = rc == E_OK;
		return rc;
	}
	case MH_T_OPT_VALUEVEC:
		if (p != '[')
			return invalid_type(r, "a sequence");
		[[fallthrough]];
	case MH_T_VALUE:
	case MH_T_OPT_VALUE: {
		json_decref(f->j);
		f->j = nullptr;
		int rc = json_value(r, &f->j);
		f->present = rc == E_OK;
		return rc;
	}
	case MH_T_STRUCT:
	case MH_T_OPT_STRUCT: {
		int rc = parse_struct(r, f->sub, f->nsub, f->sub_name, f->deny);
		f->present = rc == E_OK;
		return rc;
	}
	case MH_T_U32:
	case MH_T_U8:
	case MH_T_OPT_U8: {
		const char *tn = f->type == MH_T_U32 ? "u32" : "u8";
		uint64_t lim = f->type == MH_T_U32 ? UINT32_MAX : UINT8_MAX;
		int64_t v;
		if (unsigned_value(r, tn, lim, &v))
			return E_FAIL;
		f->i = v;
		f->present = true;
		return E_OK;
	}
	case MH_T_OPT_F64X3: {
		if (p != '[')
			return invalid_type(r, "an array of length 3");
		if (--r->rem == 0)
			return PEEK_ERR(r, "recursion limit exceeded");
		r->i++;
		json_decref(f->j);
		f->j = json_array();
		int rc = f->j ? E_OK : ERR(r, "out of memory");
		for (size_t k = 0; k < 3 && rc == E_OK; k++) {
			int q = peek_ws(r);
			if (k > 0 && q == ',') {
				r->i++;
				q = peek_ws(r);
				if (q == ']') {
					rc = PEEK_ERR(r, "trailing comma");
					break;
				}
			} else if (k > 0 && q != ']') {
				rc = PEEK_ERR(r, q < 0 ? "EOF while parsing a list" : "expected `,` or `]`");
				break;
			}
			if (q == ']') { /* invalid_length après end_seq */
				r->i++;
				rc = fail_at(r, r->i, true, "invalid length %zu, expected an array of length 3", k);
				break;
			}
			if (q < 0) {
				rc = PEEK_ERR(r, k > 0 ? "EOF while parsing a value" : "EOF while parsing a list");
				break;
			}
			mark old = push_idx(r, k);
			mh_field e = {.type = MH_T_F64};
			rc = field_value(r, &e);
			pop(r, old);
			if (rc == E_OK)
				json_array_append_new(f->j, json_real(e.d));
		}
		if (rc == E_OK)
			rc = seq_end(r);
		r->rem++;
		f->present = rc == E_OK;
		return rc;
	}
	case MH_T_U16SET: {
		if (p != '[')
			return invalid_type(r, "a sequence");
		if (--r->rem == 0)
			return PEEK_ERR(r, "recursion limit exceeded");
		r->i++;
		int rc = E_OK;
		for (size_t k = 0;; k++) {
			int q = peek_ws(r);
			if (q == ']')
				break;
			if (k > 0) {
				if (q < 0) {
					rc = PEEK_ERR(r, "EOF while parsing a list");
					break;
				}
				if (q != ',') {
					rc = PEEK_ERR(r, "expected `,` or `]`");
					break;
				}
				r->i++;
				q = peek_ws(r);
				if (q == ']') {
					rc = PEEK_ERR(r, "trailing comma");
					break;
				}
			}
			if (q < 0) {
				rc = PEEK_ERR(r, k > 0 ? "EOF while parsing a value" : "EOF while parsing a list");
				break;
			}
			mark old = push_idx(r, k);
			int64_t v;
			rc = unsigned_value(r, "u16", UINT16_MAX, &v);
			pop(r, old);
			if (rc)
				break;
			bits_set(f, (unsigned)v);
		}
		if (rc == E_OK)
			r->i++;
		r->rem++;
		f->present = rc == E_OK;
		return rc;
	}
	case MH_T_U16:
	case MH_T_OPT_U32: {
		int64_t v;
		if (unsigned_value(r, f->type == MH_T_U16 ? "u16" : "u32", f->type == MH_T_U16 ? UINT16_MAX : UINT32_MAX, &v))
			return E_FAIL;
		f->u = (uint64_t)v;
		f->present = true;
		return E_OK;
	}
	case MH_T_USIZE:
	case MH_T_OPT_USIZE:
	case MH_T_OPT_U64:
		if (u64_value(r, f->type == MH_T_OPT_U64 ? "u64" : "usize", &f->u))
			return E_FAIL;
		f->present = true;
		return E_OK;
	case MH_T_USIZEVEC: {
		if (p != '[')
			return invalid_type(r, "a sequence");
		if (--r->rem == 0)
			return PEEK_ERR(r, "recursion limit exceeded");
		r->i++;
		json_decref(f->j);
		f->j = json_array();
		int rc = f->j ? E_OK : ERR(r, "out of memory");
		for (size_t k = 0; rc == E_OK; k++) {
			int q = peek_ws(r);
			if (q == ']')
				break;
			if (k > 0) {
				if (q < 0) {
					rc = PEEK_ERR(r, "EOF while parsing a list");
					break;
				}
				if (q != ',') {
					rc = PEEK_ERR(r, "expected `,` or `]`");
					break;
				}
				r->i++;
				q = peek_ws(r);
				if (q == ']') {
					rc = PEEK_ERR(r, "trailing comma");
					break;
				}
			}
			if (q < 0) {
				rc = PEEK_ERR(r, k > 0 ? "EOF while parsing a value" : "EOF while parsing a list");
				break;
			}
			mark old = push_idx(r, k);
			uint64_t v;
			rc = u64_value(r, "usize", &v);
			pop(r, old);
			if (rc == E_OK && json_array_append_new(f->j, json_integer((json_int_t)v)) != 0)
				rc = ERR(r, "out of memory");
		}
		if (rc == E_OK)
			r->i++;
		r->rem++;
		f->present = rc == E_OK;
		return rc;
	}
	case MH_T_F64X2: {
		if (p != '[')
			return invalid_type(r, "an array of length 2");
		if (--r->rem == 0)
			return PEEK_ERR(r, "recursion limit exceeded");
		r->i++;
		int rc = E_OK;
		for (size_t k = 0; k < 2 && rc == E_OK; k++) {
			int q = peek_ws(r);
			if (k > 0 && q == ',') {
				r->i++;
				q = peek_ws(r);
				if (q == ']') {
					rc = PEEK_ERR(r, "trailing comma");
					break;
				}
			} else if (k > 0 && q != ']') {
				rc = PEEK_ERR(r, q < 0 ? "EOF while parsing a list" : "expected `,` or `]`");
				break;
			}
			if (q == ']') { /* invalid_length après end_seq */
				r->i++;
				rc = fail_at(r, r->i, true, "invalid length %zu, expected an array of length 2", k);
				break;
			}
			if (q < 0) {
				rc = PEEK_ERR(r, k > 0 ? "EOF while parsing a value" : "EOF while parsing a list");
				break;
			}
			mark old = push_idx(r, k);
			mh_field e = {.type = MH_T_F64};
			rc = field_value(r, &e);
			pop(r, old);
			if (rc == E_OK)
				f->dv[k] = e.d;
		}
		if (rc == E_OK)
			rc = seq_end(r);
		r->rem++;
		f->present = rc == E_OK;
		return rc;
	}
	case MH_T_U16U32MAP: {
		if (p != '{')
			return invalid_type(r, "a map");
		if (--r->rem == 0)
			return PEEK_ERR(r, "recursion limit exceeded");
		r->i++;
		int rc = u16_map(r, f);
		r->rem++;
		f->present = rc == E_OK;
		return rc;
	}
	}
	return E_FAIL;
}

static bool required(const mh_field *f)
{
	return !f->dflt && (f->type == MH_T_STR || f->type == MH_T_I64 || f->type == MH_T_BOOL ||
			    f->type == MH_T_STRUCT || f->type == MH_T_F64 || f->type == MH_T_U32 ||
			    f->type == MH_T_U8 || f->type == MH_T_STRVEC || f->type == MH_T_UTC ||
			    f->type == MH_T_STRUCTVEC || f->type == MH_T_I32 || f->type == MH_T_U64 ||
			    f->type == MH_T_UUID || f->type == MH_T_U32VEC || f->type == MH_T_ENUM ||
			    f->type == MH_T_VALUE || f->type == MH_T_U16 || f->type == MH_T_USIZE ||
			    f->type == MH_T_USIZEVEC || f->type == MH_T_F64X2);
}

/* serde : unknown_field (« expected one of `a`, `b` … »). */
static void one_of(const mh_field *f, size_t nf, mh_buf *out)
{
	if (nf == 0) {
		mh_buf_puts(out, "there are no fields");
		return;
	}
	mh_buf_puts(out, nf == 1 ? "expected " : nf == 2 ? "expected " : "expected one of ");
	for (size_t k = 0; k < nf; k++) {
		if (k > 0)
			mh_buf_puts(out, nf == 2 ? " or " : ", ");
		mh_buf_putf(out, "`%s`", f[k].name);
	}
}

static int visit_map(rd *r, mh_field *f, size_t nf, bool deny);

typedef struct {
	json_t *pairs; /* [[clé, valeur], …] : clés inconnues gardées (flatten) */
	int (*cb)(const json_t *pairs, void *arg, mh_buf *msg);
	void *arg;
} flat_ctx;

static int visit_map_ex(rd *r, mh_field *f, size_t nf, bool deny, flat_ctx *fl);

static int visit_map(rd *r, mh_field *f, size_t nf, bool deny)
{
	return visit_map_ex(r, f, nf, deny, nullptr);
}

static int visit_map_ex(rd *r, mh_field *f, size_t nf, bool deny, flat_ctx *fl)
{
	bool seen[CHAMPS_MAX] = {false};
	bool first = true;
	for (;;) {
		/* next_key_seed : erreurs avec le segment « ? » (clé pas encore lue). */
		mark km = push_unknown(r);
		int p = peek_ws(r);
		if (p < 0)
			return PEEK_ERR(r, "EOF while parsing an object");
		if (p == '}') {
			pop(r, km);
			break;
		}
		if (first) {
			first = false;
			if (p != '"')
				return PEEK_ERR(r, "key must be a string");
		} else if (p == ',') {
			r->i++;
			int q = peek_ws(r);
			if (q == '}')
				return PEEK_ERR(r, "trailing comma");
			if (q < 0)
				return PEEK_ERR(r, "EOF while parsing a value");
			if (q != '"')
				return PEEK_ERR(r, "key must be a string");
		} else {
			return PEEK_ERR(r, "expected `,` or `}`");
		}
		r->i++; /* « " » */
		mh_buf key;
		mh_buf_init(&key, 0);
		if (parse_str(r, &key)) {
			mh_buf_free(&key);
			return E_FAIL;
		}
		mh_field *fld = nullptr;
		size_t idx = 0;
		for (size_t k = 0; k < nf; k++)
			if (strlen(f[k].name) == key.len && !memcmp(f[k].name, key.data ? key.data : "", key.len)) {
				fld = &f[k];
				idx = k;
			}
		if (!fld && deny) {
			/* deny_unknown_fields : erreur du visiteur de l'identifiant (clé lue), position
			 * fixée par deserialize_struct après les blancs qu'end_map a mangés. */
			mh_buf m;
			mh_buf_init(&m, 0);
			one_of(f, nf, &m);
			pop(r, km);
			km = push_key(r, key.data ? key.data : "", key.len);
			peek_ws(r);
			int rc = fail_at(r, r->i, true, "unknown field `%.*s`, %s", (int)key.len,
					 key.data ? key.data : "", m.data ? m.data : "");
			mh_buf_free(&m);
			mh_buf_free(&key);
			pop(r, km);
			return rc;
		}
		pop(r, km);
		if (fld && seen[idx]) {
			mh_buf_free(&key);
			/* duplicate_field : erreur de structure, position fixée après les blancs
			 * qu'end_map a mangés. */
			peek_ws(r);
			return fail_at(r, r->i, true, "duplicate field `%s`", fld->name);
		}
		int q = peek_ws(r);
		if (q != ':') {
			mh_buf_free(&key);
			return PEEK_ERR(r, q < 0 ? "EOF while parsing an object" : "expected `:`");
		}
		r->i++;
		/* serde_path_to_error : le chemin est la clé (champ connu ou ignoré). */
		mark old = push_key(r, key.data ? key.data : "", key.len);
		int rc;
		if (fld || !fl) {
			rc = fld ? field_value(r, fld) : ignore_value(r);
		} else {
			/* flatten : valeur gardée comme Content (deserialize_any) */
			json_t *x = nullptr;
			rc = json_value(r, &x);
			json_t *pr = rc == E_OK ? json_array() : nullptr;
			if (rc == E_OK && (!pr || json_array_append_new(pr, json_stringn(key.data ? key.data : "", key.len)) ||
					   json_array_append_new(pr, x) || json_array_append_new(fl->pairs, pr))) {
				rc = ERR(r, "out of memory");
			} else if (rc != E_OK) {
				json_decref(x);
			}
		}
		pop(r, old);
		mh_buf_free(&key);
		if (rc)
			return E_FAIL;
		if (fld)
			seen[idx] = true;
	}
	r->i++; /* « } » */
	for (size_t k = 0; k < nf; k++)
		if (!seen[k] && required(&f[k]))
			return fail_at(r, r->i, true, "missing field `%s`", f[k].name);
	if (fl) {
		mh_buf m;
		mh_buf_init(&m, 0);
		if (fl->cb(fl->pairs, fl->arg, &m) != 0) {
			size_t known = r->known;
			r->known = 0; /* erreur levée hors de toute clé : sans chemin */
			int rc = fail_at(r, r->i, true, "%.*s", (int)m.len, m.data ? m.data : "");
			r->known = known;
			mh_buf_free(&m);
			return rc;
		}
		mh_buf_free(&m);
	}
	return E_OK;
}

static int visit_seq(rd *r, mh_field *f, size_t nf, const char *sname)
{
	while (nf && f[nf - 1].c_seul)
		nf--;
	for (size_t k = 0; k < nf; k++) {
		int p = peek_ws(r);
		if (p < 0)
			return PEEK_ERR(r, "EOF while parsing a list");
		if (p == ']') {
			/* Fin de liste : les champs #[serde(default)] restants prennent leur défaut ;
			 * sinon invalid_length, après end_seq (« ] » mangé). */
			/* serde derive : le premier champ manquant sans défaut donne son rang. */
			size_t j = k;
			while (j < nf && f[j].dflt)
				j++;
			if (j == nf)
				break;
			r->i++;
			return fail_at(r, r->i, true, "invalid length %zu, expected struct %s with %zu element%s",
				       j, sname, nf, nf == 1 ? "" : "s");
		}
		if (k > 0) {
			if (p != ',')
				return PEEK_ERR(r, "expected `,` or `]`");
			r->i++;
			int q = peek_ws(r);
			if (q == ']')
				return PEEK_ERR(r, "trailing comma");
			if (q < 0)
				return PEEK_ERR(r, "EOF while parsing a value");
		}
		mark old = push_idx(r, k);
		int rc = field_value(r, &f[k]);
		pop(r, old);
		if (rc)
			return E_FAIL;
	}
	int p = peek_ws(r);
	if (p == ']') {
		r->i++;
		return E_OK;
	}
	if (p == ',') {
		r->i++;
		if (peek_ws(r) == ']')
			return PEEK_ERR(r, "trailing comma");
		return PEEK_ERR(r, "trailing characters");
	}
	if (p < 0)
		return PEEK_ERR(r, "EOF while parsing a list");
	return PEEK_ERR(r, "trailing characters");
}

/* deserialize_struct : objet ou liste ; sinon « invalid type: …, expected struct X ». */
static int parse_struct(rd *r, mh_field *f, size_t nf, const char *sname, bool deny)
{
	int p = peek_ws(r);
	if (p < 0)
		return PEEK_ERR(r, "EOF while parsing a value");
	if (p == '{' || p == '[') {
		if (nf > CHAMPS_MAX)
			return ERR(r, "too many fields");
		if (--r->rem == 0)
			return PEEK_ERR(r, "recursion limit exceeded");
		r->i++;
		int rc = p == '{' ? visit_map(r, f, nf, deny) : visit_seq(r, f, nf, sname);
		r->rem++;
		return rc;
	}
	char expected[128];
	snprintf(expected, sizeof expected, "struct %s", sname);
	return invalid_type(r, expected);
}

static void fields_init(mh_field *f, size_t nf)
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
			fields_init(f[k].sub, f[k].nsub);
	}
}

static int serde_struct(const char *body, size_t n, const char *sname, mh_field *f, size_t nf, mh_buf *err,
			bool deny);

int mh_serde_struct(const char *body, size_t n, const char *sname, mh_field *f, size_t nf,
		    mh_buf *err)
{
	return serde_struct(body, n, sname, f, nf, err, false);
}

int mh_serde_struct_deny(const char *body, size_t n, const char *sname, mh_field *f, size_t nf, mh_buf *err)
{
	return serde_struct(body, n, sname, f, nf, err, true);
}

static int serde_struct(const char *body, size_t n, const char *sname, mh_field *f, size_t nf, mh_buf *err,
			bool deny)
{
	rd r = {.s = (const unsigned char *)body, .n = n, .i = 0, .err = err, .data = false, .known = 0};
	mh_buf_init(&r.path, 0);
	r.rem = 128; /* remaining_depth de serde_json */
	fields_init(f, nf);
	mh_buf_reset(err);
	int rc = parse_struct(&r, f, nf, sname, deny);
	if (rc == E_OK) {
		/* Deserializer::end : rien d'autre que des blancs. */
		if (peek_ws(&r) >= 0)
			rc = PEEK_ERR(&r, "trailing characters");
	}
	mh_buf_free(&r.path);
	if (rc != E_OK) {
		/* Texte d'axum : JsonDataError ou JsonSyntaxError. */
		mh_buf msg;
		mh_buf_init(&msg, 0);
		mh_buf_puts(&msg, r.data ? "Failed to deserialize the JSON body into the target type: "
					 : "Failed to parse the request body as JSON: ");
		mh_buf_put(&msg, err->data ? err->data : "", err->len);
		mh_buf_reset(err);
		mh_buf_put(err, msg.data, msg.len);
		mh_buf_free(&msg);
		mh_fields_free(f, nf);
		return E_FAIL;
	}
	return E_OK;
}

int mh_serde_struct_plain(const char *body, size_t n, const char *sname, mh_field *f, size_t nf, bool deny,
			  mh_buf *err)
{
	rd r = {.s = (const unsigned char *)body, .n = n, .i = 0, .err = err, .data = false, .known = 0, .nopath = true};
	mh_buf_init(&r.path, 0);
	r.rem = 128;
	fields_init(f, nf);
	mh_buf_reset(err);
	int rc = parse_struct(&r, f, nf, sname, deny);
	if (rc == E_OK && peek_ws(&r) >= 0)
		rc = PEEK_ERR(&r, "trailing characters");
	mh_buf_free(&r.path);
	if (rc != E_OK) {
		mh_fields_free(f, nf);
		return E_FAIL;
	}
	return E_OK;
}

int mh_serde_struct_flat(const char *body, size_t n, const char *sname, mh_field *f, size_t nf,
			 int (*cb)(const json_t *pairs, void *arg, mh_buf *msg), void *arg, mh_buf *err)
{
	rd r = {.s = (const unsigned char *)body, .n = n, .i = 0, .err = err, .data = false, .known = 0};
	mh_buf_init(&r.path, 0);
	r.rem = 128;
	fields_init(f, nf);
	mh_buf_reset(err);
	flat_ctx fl = {.pairs = json_array(), .cb = cb, .arg = arg};
	int rc;
	int p = peek_ws(&r);
	if (!fl.pairs) {
		rc = ERR(&r, "out of memory");
	} else if (p < 0) {
		rc = PEEK_ERR(&r, "EOF while parsing a value");
	} else if (p != '{') {
		/* deserialize_map : « invalid type: …, expected struct X » */
		char expected[128];
		snprintf(expected, sizeof expected, "struct %s", sname);
		rc = invalid_type(&r, expected);
	} else if (nf > CHAMPS_MAX) {
		rc = ERR(&r, "too many fields");
	} else if (--r.rem == 0) {
		rc = PEEK_ERR(&r, "recursion limit exceeded");
	} else {
		r.i++;
		rc = visit_map_ex(&r, f, nf, false, &fl);
		r.rem++;
	}
	if (rc == E_OK && peek_ws(&r) >= 0)
		rc = PEEK_ERR(&r, "trailing characters");
	json_decref(fl.pairs);
	mh_buf_free(&r.path);
	if (rc != E_OK) {
		mh_buf msg;
		mh_buf_init(&msg, 0);
		mh_buf_puts(&msg, r.data ? "Failed to deserialize the JSON body into the target type: "
					 : "Failed to parse the request body as JSON: ");
		mh_buf_put(&msg, err->data ? err->data : "", err->len);
		mh_buf_reset(err);
		mh_buf_put(err, msg.data, msg.len);
		mh_buf_free(&msg);
		mh_fields_free(f, nf);
		return E_FAIL;
	}
	return E_OK;
}

int mh_serde_value(const char *body, size_t n, json_t **out, mh_buf *err)
{
	rd r = {.s = (const unsigned char *)body, .n = n, .i = 0, .err = err, .data = false, .known = 0};
	mh_buf_init(&r.path, 0);
	r.rem = 128;
	*out = nullptr;
	mh_buf_reset(err);
	int rc = json_value(&r, out);
	if (rc == E_OK && peek_ws(&r) >= 0)
		rc = PEEK_ERR(&r, "trailing characters");
	mh_buf_free(&r.path);
	if (rc != E_OK) {
		json_decref(*out);
		*out = nullptr;
		mh_buf msg;
		mh_buf_init(&msg, 0);
		mh_buf_puts(&msg, r.data ? "Failed to deserialize the JSON body into the target type: "
					 : "Failed to parse the request body as JSON: ");
		mh_buf_put(&msg, err->data ? err->data : "", err->len);
		mh_buf_reset(err);
		mh_buf_put(err, msg.data, msg.len);
		mh_buf_free(&msg);
		return E_FAIL;
	}
	return E_OK;
}

/* ------------------------------------------------------------------ from_value
 *
 * serde_json::from_value::<T>(Value) (serde_json/src/value/de.rs et serde derive) sur une valeur
 * déjà lue (mh_json_parse_serde) : objets parcourus dans l'ordre d'une BTreeMap (clés triées
 * octet par octet), messages sans position ni chemin. Types pris en charge : ceux des règles du
 * relais transformateur (Rules, CoordinateTransformation). */

typedef struct {
	const char *k;
	size_t kl;
	json_t *v;
} vkv;

static int vkv_cmp(const void *a, const void *b)
{
	const vkv *x = a, *y = b;
	size_t n = x->kl < y->kl ? x->kl : y->kl;
	int c = memcmp(x->k, y->k, n);
	return c ? c : (x->kl < y->kl ? -1 : x->kl > y->kl);
}

/* Paires d'un objet triées (à libérer). */
static vkv *sorted_pairs(const json_t *o, size_t *n)
{
	size_t m = json_object_size(o), i = 0;
	vkv *a = calloc(m ? m : 1, sizeof *a);
	if (!a)
		return nullptr;
	const char *k;
	size_t kl;
	json_t *v;
	json_object_keylen_foreach((json_t *)o, k, kl, v)
	{
		a[i++] = (vkv){k, kl, v};
	}
	qsort(a, m, sizeof *a, vkv_cmp);
	*n = m;
	return a;
}

/* Unexpected d'une valeur (serde_json : Value::unexpected). */
static void v_unexpected(const json_t *v, mh_buf *out)
{
	switch (json_typeof(v)) {
	case JSON_NULL: mh_buf_puts(out, "null"); break;
	case JSON_TRUE: mh_buf_puts(out, "boolean `true`"); break;
	case JSON_FALSE: mh_buf_puts(out, "boolean `false`"); break;
	case JSON_INTEGER: mh_buf_putf(out, "integer `%" PRId64 "`", (int64_t)json_integer_value(v)); break;
	case JSON_REAL: {
		char t[400];
		float_display(json_real_value(v), t, sizeof t);
		mh_buf_putf(out, "floating point `%s`", t);
		break;
	}
	case JSON_STRING:
		mh_buf_puts(out, "string \"");
		str_debug(json_string_value(v), json_string_length(v), out);
		mh_buf_putc(out, '"');
		break;
	case JSON_ARRAY: mh_buf_puts(out, "sequence"); break;
	case JSON_OBJECT: mh_buf_puts(out, "map"); break;
	}
}

static int v_invalid_type(const json_t *v, const char *expected, mh_buf *err)
{
	mh_buf_puts(err, "invalid type: ");
	v_unexpected(v, err);
	mh_buf_putf(err, ", expected %s", expected);
	return E_FAIL;
}

/* deserialize_u8/u16/u32 : visit_u64, visit_i64 (invalid_value) ; réel : invalid_type. */
static int v_unsigned(const json_t *v, const char *tn, uint64_t lim, int64_t *out, mh_buf *err)
{
	if (!json_is_integer(v))
		return v_invalid_type(v, tn, err);
	json_int_t x = json_integer_value(v);
	if (x < 0 || (uint64_t)x > lim) {
		mh_buf_putf(err, "invalid value: integer `%" PRId64 "`, expected %s", (int64_t)x, tn);
		return E_FAIL;
	}
	*out = (int64_t)x;
	return E_OK;
}

/* deserialize_f64 : tout nombre (as f64). */
static int v_f64(const json_t *v, double *out, mh_buf *err)
{
	if (json_is_integer(v)) {
		*out = (double)json_integer_value(v);
		return E_OK;
	}
	if (json_is_real(v)) {
		*out = json_real_value(v);
		return E_OK;
	}
	return v_invalid_type(v, "f64", err);
}

/* MapKeyDeserializer::deserialize_u16 (deserialize_numeric_key) : la clé relue par un
 * Deserializer::from_str (positions comptées dans la clé seule). */
static int v_numeric_key(const char *k, size_t kl, int64_t *out, mh_buf *err)
{
	if (kl == 0 || !(k[0] == '-' || (k[0] >= '0' && k[0] <= '9'))) {
		mh_buf_puts(err, "invalid value: expected key to be a number in quotes");
		return E_FAIL;
	}
	mh_buf e;
	mh_buf_init(&e, 0);
	rd r = {.s = (const unsigned char *)k, .n = kl, .i = 0, .err = &e, .data = false, .known = 0, .nopath = true};
	mh_buf_init(&r.path, 0);
	r.rem = 128;
	int rc = unsigned_value(&r, "u16", UINT16_MAX, out);
	mh_buf_free(&r.path);
	if (rc != E_OK) {
		mh_buf_put(err, e.data ? e.data : "", e.len);
		mh_buf_free(&e);
		return E_FAIL;
	}
	mh_buf_free(&e);
	if (r.i < r.n) { /* de.peek() : rien ne doit suivre (pas même un blanc) */
		mh_buf_puts(err, "invalid value: expected key to be a number in quotes");
		return E_FAIL;
	}
	return E_OK;
}

static int v_struct(const json_t *v, const char *sname, mh_field *f, size_t nf, bool deny, mh_buf *err);

static bool v_opt(mh_field_type t)
{
	return t == MH_T_OPT_STR || t == MH_T_OPT_F64 || t == MH_T_OPT_U8 || t == MH_T_OPT_F64X3 ||
	       t == MH_T_OPT_STRUCT;
}

static int v_field(const json_t *v, mh_field *f, mh_buf *err)
{
	if (v_opt(f->type) && json_is_null(v)) {
		f->present = false;
		f->null = true;
		return E_OK;
	}
	switch (f->type) {
	case MH_T_STR:
	case MH_T_OPT_STR:
		if (!json_is_string(v))
			return v_invalid_type(v, "a string", err);
		free(f->s);
		f->len = json_string_length(v);
		f->s = malloc(f->len + 1);
		if (!f->s) {
			mh_buf_puts(err, "out of memory");
			return E_FAIL;
		}
		memcpy(f->s, json_string_value(v), f->len + 1);
		f->present = true;
		return E_OK;
	case MH_T_BOOL:
		if (!json_is_boolean(v))
			return v_invalid_type(v, "a boolean", err);
		f->b = json_is_true(v);
		f->present = true;
		return E_OK;
	case MH_T_OPT_F64:
		if (v_f64(v, &f->d, err))
			return E_FAIL;
		f->present = true;
		return E_OK;
	case MH_T_U32:
	case MH_T_U8:
	case MH_T_OPT_U8: {
		bool u8 = f->type != MH_T_U32;
		if (v_unsigned(v, u8 ? "u8" : "u32", u8 ? UINT8_MAX : UINT32_MAX, &f->i, err))
			return E_FAIL;
		f->present = true;
		return E_OK;
	}
	case MH_T_OPT_F64X3: {
		/* [f64; 3] : visit_array, puis « fewer elements » s'il en reste */
		if (!json_is_array(v))
			return v_invalid_type(v, "an array of length 3", err);
		size_t len = json_array_size(v);
		json_decref(f->j);
		f->j = json_array();
		if (!f->j) {
			mh_buf_puts(err, "out of memory");
			return E_FAIL;
		}
		for (size_t k = 0; k < 3; k++) {
			if (k >= len) {
				mh_buf_putf(err, "invalid length %zu, expected an array of length 3", k);
				return E_FAIL;
			}
			double d;
			if (v_f64(json_array_get(v, k), &d, err))
				return E_FAIL;
			json_array_append_new(f->j, json_real(d));
		}
		if (len > 3) {
			mh_buf_putf(err, "invalid length %zu, expected fewer elements in array", len);
			return E_FAIL;
		}
		f->present = true;
		return E_OK;
	}
	case MH_T_U16SET: {
		if (!json_is_array(v))
			return v_invalid_type(v, "a sequence", err);
		json_decref(f->j);
		f->j = json_array();
		if (!f->j) {
			mh_buf_puts(err, "out of memory");
			return E_FAIL;
		}
		size_t k;
		json_t *e;
		json_array_foreach(v, k, e)
		{
			int64_t x;
			if (v_unsigned(e, "u16", UINT16_MAX, &x, err))
				return E_FAIL;
			bits_set(f, (unsigned)x);
		}
		f->present = true;
		return E_OK;
	}
	case MH_T_U16U32MAP: {
		if (!json_is_object(v))
			return v_invalid_type(v, "a map", err);
		json_decref(f->j);
		f->j = json_object();
		size_t n = 0;
		vkv *a = f->j ? sorted_pairs(v, &n) : nullptr;
		if (!a) {
			mh_buf_puts(err, "out of memory");
			return E_FAIL;
		}
		int rc = E_OK;
		for (size_t k = 0; k < n && rc == E_OK; k++) {
			int64_t key, val;
			rc = v_numeric_key(a[k].k, a[k].kl, &key, err);
			if (rc == E_OK)
				rc = v_unsigned(a[k].v, "u32", UINT32_MAX, &val, err);
			if (rc == E_OK) {
				char kt[16];
				snprintf(kt, sizeof kt, "%" PRId64, key);
				json_object_set_new(f->j, kt, json_integer((json_int_t)val));
			}
		}
		free(a);
		if (rc == E_OK)
			f->present = true;
		return rc;
	}
	case MH_T_STRUCT:
	case MH_T_OPT_STRUCT:
		if (v_struct(v, f->sub_name, f->sub, f->nsub, f->deny, err))
			return E_FAIL;
		f->present = true;
		return E_OK;
	default:
		mh_buf_puts(err, "type de champ non pris en charge (from_value)");
		return E_FAIL;
	}
}

/* deserialize_struct sur une Value : objet (visit_map) ou tableau (visit_seq), sinon
 * invalid_type « struct X ». */
static int v_struct(const json_t *v, const char *sname, mh_field *f, size_t nf, bool deny, mh_buf *err)
{
	if (json_is_object(v)) {
		size_t n = 0;
		vkv *a = sorted_pairs(v, &n);
		if (!a) {
			mh_buf_puts(err, "out of memory");
			return E_FAIL;
		}
		int rc = E_OK;
		for (size_t k = 0; k < n && rc == E_OK; k++) {
			mh_field *g = nullptr;
			for (size_t j = 0; j < nf && !g; j++)
				if (strlen(f[j].name) == a[k].kl && !memcmp(f[j].name, a[k].k, a[k].kl))
					g = &f[j];
			if (!g) {
				if (deny) {
					mh_buf_puts(err, "unknown field `");
					mh_buf_put(err, a[k].k, a[k].kl);
					mh_buf_puts(err, "`, ");
					one_of(f, nf, err);
					rc = E_FAIL;
				}
				continue; /* champ ignoré */
			}
			rc = v_field(a[k].v, g, err);
		}
		free(a);
		if (rc)
			return E_FAIL;
		for (size_t j = 0; j < nf; j++)
			if (!f[j].present && !f[j].null && required(&f[j])) {
				mh_buf_putf(err, "missing field `%s`", f[j].name);
				return E_FAIL;
			}
		return E_OK;
	}
	if (json_is_array(v)) {
		size_t len = json_array_size(v);
		while (nf && f[nf - 1].c_seul)
			nf--;
		for (size_t k = 0; k < nf; k++) {
			if (k >= len) {
				bool all_default = true;
				for (size_t j = k; j < nf; j++)
					all_default = all_default && f[j].dflt;
				if (all_default)
					break;
				mh_buf_putf(err, "invalid length %zu, expected struct %s with %zu element%s", k, sname, nf,
					    nf == 1 ? "" : "s");
				return E_FAIL;
			}
			if (v_field(json_array_get(v, k), &f[k], err))
				return E_FAIL;
		}
		if (len > nf) {
			mh_buf_putf(err, "invalid length %zu, expected fewer elements in array", len);
			return E_FAIL;
		}
		return E_OK;
	}
	char expected[128];
	snprintf(expected, sizeof expected, "struct %s", sname);
	return v_invalid_type(v, expected, err);
}

int mh_serde_struct_value(const json_t *v, const char *sname, mh_field *f, size_t nf, bool deny, mh_buf *err)
{
	fields_init(f, nf);
	mh_buf_reset(err);
	if (v_struct(v, sname, f, nf, deny, err) != E_OK) {
		mh_fields_free(f, nf);
		return E_FAIL;
	}
	return E_OK;
}

int mh_serde_value_plain(const char *body, size_t n, json_t **out, mh_buf *err)
{
	rd r = {.s = (const unsigned char *)body, .n = n, .i = 0, .err = err, .data = false, .known = 0, .nopath = true};
	mh_buf_init(&r.path, 0);
	r.rem = 128;
	*out = nullptr;
	mh_buf_reset(err);
	int rc = json_value(&r, out);
	if (rc == E_OK && peek_ws(&r) >= 0)
		rc = PEEK_ERR(&r, "trailing characters");
	mh_buf_free(&r.path);
	if (rc != E_OK) {
		json_decref(*out);
		*out = nullptr;
		return E_FAIL;
	}
	return E_OK;
}

void mh_fields_free(mh_field *f, size_t nf)
{
	for (size_t k = 0; k < nf; k++) {
		if (f[k].s) {
			mh_wipe(f[k].s, f[k].len);
			free(f[k].s);
		}
		f[k].s = nullptr;
		for (size_t j = 0; j < f[k].nsv; j++)
			free(f[k].sv[j]);
		free(f[k].sv);
		free(f[k].svl);
		f[k].sv = nullptr;
		f[k].svl = nullptr;
		f[k].nsv = 0;
		json_decref(f[k].j);
		f[k].j = nullptr;
		if (f[k].sub)
			mh_fields_free(f[k].sub, f[k].nsub);
		f[k].present = false;
	}
}

bool mh_json_content_type(const char *v, size_t n)
{
	/* mime : type/sous-type[+suffixe][; paramètres], casse ignorée. */
	size_t e = 0;
	while (e < n && v[e] != ';')
		e++;
	while (e > 0 && (v[e - 1] == ' ' || v[e - 1] == '\t'))
		e--;
	size_t s = 0;
	while (s < e && (v[s] == ' ' || v[s] == '\t'))
		s++;
	mh_slice t = {v + s, e - s};
	if (t.n < 12 || strncasecmp(t.p, "application/", 12) != 0)
		return false;
	mh_slice sub = {t.p + 12, t.n - 12};
	if (mh_slice_ieq(sub, "json"))
		return true;
	return sub.n > 5 && !strncasecmp(sub.p + sub.n - 5, "+json", 5);
}
