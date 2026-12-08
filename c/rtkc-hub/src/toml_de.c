/*
 * Lecture TOML comme `toml::from_str` : voir toml_de.h.
 *
 * Adapté de toml-rs (https://github.com/toml-rs/toml) : toml_parser 1.1.7 (src/lexer/mod.rs,
 * src/parser/document.rs, src/parser/event.rs, src/decoder/{scalar,string,ws}.rs), toml 1.2.3
 * (src/de/parser/{document,key,value,array,inline_table}.rs, src/de/error.rs) et toml_datetime
 * 1.1.3 (src/datetime.rs, FromStr). Copyright (c) Individual contributors. Licence MIT OR
 * Apache-2.0 : texte complet de la licence MIT ci-dessous.
 *
 *   Permission is hereby granted, free of charge, to any person obtaining a copy of this software
 *   and associated documentation files (the "Software"), to deal in the Software without
 *   restriction, including without limitation the rights to use, copy, modify, merge, publish,
 *   distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the
 *   Software is furnished to do so, subject to the following conditions:
 *
 *   The above copyright notice and this permission notice shall be included in all copies or
 *   substantial portions of the Software.
 *
 *   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED,
 *   INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR
 *   PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE
 *   FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
 *   OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
 *   DEALINGS IN THE SOFTWARE.
 *
 * Seule la première erreur compte (toml::from_str ne rend qu'elle) : les erreurs suivantes sont
 * ignorées ; l'analyse suit pourtant le même chemin que l'original jusqu'à la fin de la passe
 * (lexème, événements), puis la construction de l'arbre s'arrête à la première erreur.
 */
#include "toml_de.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "text.h"

/* ---------- Erreurs ---------- */

typedef struct {
	toml_err *err;
	bool set;
} sink;

/* exp : attendus déjà rendus (« `]` », « key », « » pour une liste vide), ou nullptr. */
static void rep(sink *k, const char *desc, const char *exp, bool has, size_t s, size_t e)
{
	if (k->set)
		return;
	k->set = true;
	mh_buf_reset(&k->err->msg);
	mh_buf_puts(&k->err->msg, desc);
	if (exp) {
		mh_buf_puts(&k->err->msg, ", expected ");
		mh_buf_puts(&k->err->msg, exp[0] ? exp : "nothing");
	}
	k->err->has_span = has;
	k->err->s = s;
	k->err->e = e;
}

/* ---------- Lexèmes ---------- */

enum {
	K_DOT,
	K_EQ,
	K_COMMA,
	K_LSQ,
	K_RSQ,
	K_LCB,
	K_RCB,
	K_WS,
	K_COMMENT,
	K_NL,
	K_LIT,
	K_BASIC,
	K_MLLIT,
	K_MLBASIC,
	K_ATOM,
	K_EOF
};

/* Encodages (Option<Encoding>) */
enum { ENC_NONE, ENC_LIT, ENC_BASIC, ENC_MLLIT, ENC_MLBASIC };

typedef struct {
	unsigned char k;
	size_t s, e;
} tok;

typedef struct {
	tok *t;
	size_t n, cap;
	bool oom;
} toks;

static void tpush(toks *v, unsigned char k, size_t s, size_t e)
{
	if (v->oom)
		return;
	if (v->n == v->cap) {
		size_t nc = v->cap ? v->cap * 2 : 64;
		tok *nt = realloc(v->t, nc * sizeof *nt);
		if (!nt) {
			v->oom = true;
			return;
		}
		v->t = nt;
		v->cap = nc;
	}
	v->t[v->n++] = (tok){k, s, e};
}

/* Premier indice ≥ i d'un octet de `set` (n si aucun). */
static size_t find_any(const unsigned char *s, size_t i, size_t n, const char *set)
{
	for (; i < n; i++)
		if (strchr(set, s[i]) && s[i])
			return i;
	return n;
}

static bool starts(const unsigned char *s, size_t i, size_t n, const char *p)
{
	size_t l = strlen(p);
	return i + l <= n && memcmp(s + i, p, l) == 0;
}

/* Fin d'un atome (le guillemet n'en est pas une : ouverture manquante) */
static bool token_start(unsigned char c)
{
	return c && strchr(".=,[]{} \t#\r\n", c);
}

static void lex(const unsigned char *s, size_t n, toks *out)
{
	size_t i = 0;
	if (n >= 3 && s[0] == 0xEF && s[1] == 0xBB && s[2] == 0xBF)
		i = 3;
	while (i < n) {
		size_t st = i;
		unsigned char c = s[i];
		switch (c) {
		case '.': tpush(out, K_DOT, i, i + 1); i++; continue;
		case '=': tpush(out, K_EQ, i, i + 1); i++; continue;
		case ',': tpush(out, K_COMMA, i, i + 1); i++; continue;
		case '[': tpush(out, K_LSQ, i, i + 1); i++; continue;
		case ']': tpush(out, K_RSQ, i, i + 1); i++; continue;
		case '{': tpush(out, K_LCB, i, i + 1); i++; continue;
		case '}': tpush(out, K_RCB, i, i + 1); i++; continue;
		case '\n': tpush(out, K_NL, i, i + 1); i++; continue;
		case ' ':
		case '\t':
			while (i < n && (s[i] == ' ' || s[i] == '\t'))
				i++;
			tpush(out, K_WS, st, i);
			continue;
		case '#':
			while (i < n && s[i] != '\r' && s[i] != '\n')
				i++;
			tpush(out, K_COMMENT, st, i);
			continue;
		case '\r':
			i += (i + 1 < n && s[i + 1] == '\n') ? 2 : 1;
			tpush(out, K_NL, st, i);
			continue;
		case '\'':
			if (starts(s, i, n, "'''")) {
				i += 3;
				size_t j = i;
				while (j + 3 <= n && memcmp(s + j, "'''", 3) != 0)
					j++;
				i = (j + 3 <= n) ? j + 3 : n;
				if (i < n && s[i] == '\'') {
					i++;
					if (i < n && s[i] == '\'')
						i++;
				}
				tpush(out, K_MLLIT, st, i);
			} else {
				i++;
				size_t j = find_any(s, i, n, "'\n");
				i = (j < n && s[j] == '\'') ? j + 1 : j;
				tpush(out, K_LIT, st, i);
			}
			continue;
		case '"':
			if (starts(s, i, n, "\"\"\"")) {
				i += 3;
				for (;;) {
					/* premier « """ » ou « \ » */
					size_t j = i;
					while (j < n && s[j] != '\\' && !(s[j] == '"' && j + 3 <= n && memcmp(s + j, "\"\"\"", 3) == 0))
						j++;
					if (j >= n) {
						i = n;
						break;
					}
					if (s[j] == '"') {
						i = j + 3;
						break;
					}
					i = j + 1;
					if (i < n && (s[i] == '\\' || s[i] == '"'))
						i++;
				}
				if (i < n && s[i] == '"') {
					i++;
					if (i < n && s[i] == '"')
						i++;
				}
				tpush(out, K_MLBASIC, st, i);
			} else {
				i++;
				for (;;) {
					size_t j = find_any(s, i, n, "\"\\\n");
					if (j >= n) {
						i = n;
						break;
					}
					if (s[j] == '"') {
						i = j + 1;
						break;
					}
					if (s[j] == '\\') {
						i = j + 1;
						if (i < n && (s[i] == '\\' || s[i] == '"'))
							i++;
						continue;
					}
					i = j;
					break;
				}
				tpush(out, K_BASIC, st, i);
			}
			continue;
		default:
			while (i < n && !token_start(s[i]))
				i++;
			tpush(out, K_ATOM, st, i);
			continue;
		}
	}
	tpush(out, K_EOF, i, i);
}

/* ---------- Événements ---------- */

enum {
	E_STO,
	E_STC,
	E_ATO,
	E_ATC,
	E_ITO,
	E_ITC,
	E_AO,
	E_AC,
	E_KEY,
	E_KSEP,
	E_KVSEP,
	E_SCALAR,
	E_VSEP,
	E_WS,
	E_COMMENT,
	E_NL,
	E_ERR
};

typedef struct {
	unsigned char k, enc;
	size_t s, e;
} evt;

typedef struct {
	const unsigned char *src;
	size_t n;
	tok *t;
	size_t nt, p;
	evt *ev;
	size_t nev, cev;
	bool oom;
	sink *k;
	int64_t depth;
	uint64_t key_depth;
} P;

#define LIMIT 80

static void epush(P *x, unsigned char k, unsigned char enc, size_t s, size_t e)
{
	if (x->oom)
		return;
	if (x->nev == x->cev) {
		size_t nc = x->cev ? x->cev * 2 : 64;
		evt *ne = realloc(x->ev, nc * sizeof *ne);
		if (!ne) {
			x->oom = true;
			return;
		}
		x->ev = ne;
		x->cev = nc;
	}
	x->ev[x->nev++] = (evt){k, enc, s, e};
}

/* ValidateWhitespace : commentaire et fin de ligne. */
static void v_comment(P *x, size_t s, size_t e)
{
	for (size_t i = s; i < e; i++) {
		unsigned char b = x->src[i];
		if (!(b == 0x09 || (b >= 0x20 && b <= 0x7E) || b >= 0x80)) {
			rep(x->k, "invalid comment character", "printable characters", true, i, i);
			break;
		}
	}
}

/* Récepteur : RecursionGuard puis ValidateWhitespace puis le vecteur d'événements. */
static void r_ev(P *x, unsigned char k, size_t s, size_t e) { epush(x, k, ENC_NONE, s, e); }
static void r_std_close(P *x, size_t s, size_t e)
{
	x->key_depth = 0;
	r_ev(x, E_STC, s, e);
}
static void r_arr_tab_close(P *x, size_t s, size_t e)
{
	x->key_depth = 0;
	r_ev(x, E_ATC, s, e);
}
static void depth_err(P *x, size_t s, size_t e)
{
	rep(x->k, "cannot recurse further; max recursion depth met", nullptr, true, s, e);
}
static bool r_inline_open(P *x, size_t s, size_t e)
{
	r_ev(x, E_ITO, s, e);
	x->depth++;
	bool within = x->depth <= LIMIT;
	if (!within)
		depth_err(x, s, e);
	return within;
}
static void r_inline_close(P *x, size_t s, size_t e)
{
	x->depth--;
	r_ev(x, E_ITC, s, e);
}
static bool r_array_open(P *x, size_t s, size_t e)
{
	r_ev(x, E_AO, s, e);
	x->depth++;
	bool within = x->depth <= LIMIT;
	if (!within)
		depth_err(x, s, e);
	return within;
}
static void r_array_close(P *x, size_t s, size_t e)
{
	x->depth--;
	r_ev(x, E_AC, s, e);
}
static void r_key(P *x, size_t s, size_t e, unsigned char enc)
{
	uint64_t d = x->key_depth++;
	if (d <= LIMIT) {
		epush(x, E_KEY, enc, s, e);
	} else {
		if (d == LIMIT + 1)
			depth_err(x, s, e);
		r_ev(x, E_ERR, s, e);
	}
}
static void r_key_sep(P *x, size_t s, size_t e)
{
	r_ev(x, x->key_depth <= LIMIT ? E_KSEP : E_ERR, s, e);
}
static void r_kv_sep(P *x, size_t s, size_t e)
{
	x->key_depth = 0;
	r_ev(x, E_KVSEP, s, e);
}
static void r_scalar(P *x, size_t s, size_t e, unsigned char enc) { epush(x, E_SCALAR, enc, s, e); }
static void r_comment(P *x, size_t s, size_t e)
{
	if (x->src[s] != '#')
		rep(x->k, "missing comment start", "`#`", true, s, s);
	v_comment(x, s, e);
	r_ev(x, E_COMMENT, s, e);
}
static void r_newline(P *x, size_t s, size_t e)
{
	if (e - s == 1 && x->src[s] == '\r')
		rep(x->k, "carriage return must be followed by newline", "newline", true, e, e);
	r_ev(x, E_NL, s, e);
}

/* ---------- Analyse (toml_parser::parser::document) ---------- */

static const tok *next_tok(P *x) { return x->p < x->nt ? &x->t[x->p++] : nullptr; }
static const tok *first_tok(P *x) { return x->p < x->nt ? &x->t[x->p] : nullptr; }
static const tok *next_if(P *x, int kind)
{
	const tok *f = first_tok(x);
	return f && f->k == kind ? next_tok(x) : nullptr;
}
static void seek_back(P *x)
{
	if (x->p == 0 || x->p - 1 >= x->nt)
		x->p = x->nt;
	else
		x->p--;
}
static bool skip_kind(int k) { return k == K_WS || k == K_COMMENT || k == K_NL || k == K_EOF; }
/* previous_tokens().find(pas blanc, commentaire, fin de ligne ni fin) : portée, ou 0..0. */
static void prev_span(P *x, size_t *s, size_t *e)
{
	for (size_t i = x->p; i > 0; i--) {
		const tok *t = &x->t[i - 1];
		if (!skip_kind(t->k)) {
			*s = t->s;
			*e = t->e;
			return;
		}
	}
	*s = *e = 0;
}

static unsigned char enc_of(int k)
{
	switch (k) {
	case K_LIT: return ENC_LIT;
	case K_BASIC: return ENC_BASIC;
	case K_MLLIT: return ENC_MLLIT;
	case K_MLBASIC: return ENC_MLBASIC;
	default: return ENC_NONE;
	}
}

static void p_value(P *x);
static void on_comment(P *x, const tok *c);
static void ignore_to_newline(P *x);

static void opt_ws(P *x)
{
	const tok *w = next_if(x, K_WS);
	if (w)
		r_ev(x, E_WS, w->s, w->e);
}

static bool opt_dot_keys(P *x)
{
	opt_ws(x);
	bool success = true;
	const tok *dot;
	while ((dot = next_if(x, K_DOT))) {
		r_key_sep(x, dot->s, dot->e);
		const tok *c;
		bool got = false;
		while ((c = next_tok(x))) {
			int k = c->k;
			if (k == K_EQ || k == K_COMMA || k == K_LSQ || k == K_RSQ || k == K_LCB || k == K_RCB ||
			    k == K_COMMENT || k == K_NL || k == K_EOF) {
				r_key(x, c->s, c->s, ENC_NONE);
				seek_back(x);
				return false;
			}
			if (k == K_WS) {
				r_ev(x, E_WS, c->s, c->e);
				continue;
			}
			if (k == K_DOT) {
				r_key(x, c->s, c->s, ENC_NONE);
				r_key_sep(x, c->s, c->e);
				continue;
			}
			r_key(x, c->s, c->e, enc_of(k));
			opt_ws(x);
			got = true;
			break;
		}
		if (!got) {
			r_key(x, dot->e, dot->e, ENC_NONE);
		}
	}
	return success;
}

static bool p_key(P *x, const char *invalid)
{
	const tok *c;
	while ((c = next_tok(x))) {
		int k = c->k;
		if (k == K_RSQ || k == K_COMMENT || k == K_EQ || k == K_COMMA || k == K_LSQ || k == K_LCB ||
		    k == K_RCB || k == K_NL || k == K_EOF) {
			r_key(x, c->s, c->s, ENC_NONE);
			seek_back(x);
			return false;
		}
		if (k == K_WS) {
			r_ev(x, E_WS, c->s, c->e);
			continue;
		}
		if (k == K_DOT) {
			r_key(x, c->s, c->s, ENC_NONE);
			r_key_sep(x, c->s, c->e);
			continue;
		}
		r_key(x, c->s, c->e, enc_of(k));
		return opt_dot_keys(x);
	}
	size_t s, e;
	prev_span(x, &s, &e);
	rep(x->k, invalid, "key", true, e, e);
	return false;
}

static void ws_comment_newline(P *x)
{
	const tok *c;
	while ((c = next_tok(x))) {
		int k = c->k;
		if (k == K_COMMENT) {
			on_comment(x, c);
			break;
		}
		if (k == K_WS) {
			r_ev(x, E_WS, c->s, c->e);
			continue;
		}
		if (k == K_NL) {
			r_newline(x, c->s, c->e);
			break;
		}
		if (k == K_EOF)
			break;
		rep(x->k, "unexpected key or value", "newline, `#`", true, c->s, c->s);
		r_ev(x, E_ERR, c->s, c->e);
		ignore_to_newline(x);
		break;
	}
}

static void on_comment(P *x, const tok *c)
{
	r_comment(x, c->s, c->e);
	const tok *t = next_tok(x);
	if (!t)
		return;
	if (t->k == K_NL) {
		r_newline(x, t->s, t->e);
	} else if (t->k != K_EOF) {
		rep(x->k, "unexpected content between comment and newline", "newline", true, t->s, t->s);
		r_ev(x, E_ERR, t->s, t->e);
		ignore_to_newline(x);
	}
}

static void ignore_to_newline(P *x)
{
	const tok *c;
	while ((c = next_tok(x))) {
		int k = c->k;
		if (k == K_COMMENT) {
			on_comment(x, c);
			break;
		}
		if (k == K_WS) {
			r_ev(x, E_WS, c->s, c->e);
		} else if (k == K_NL) {
			r_newline(x, c->s, c->e);
			break;
		} else if (k == K_EOF) {
			break;
		} else {
			r_ev(x, E_ERR, c->s, c->e);
		}
	}
}

/* rend vrai et la portée de la fermeture trouvée */
static bool ignore_to_value_close(P *x, int closing, size_t *cs, size_t *ce)
{
	size_t arr = 0, inl = 0;
	const tok *c;
	while ((c = next_tok(x))) {
		int k = c->k;
		switch (k) {
		case K_COMMENT: on_comment(x, c); break;
		case K_WS: r_ev(x, E_WS, c->s, c->e); break;
		case K_NL: r_newline(x, c->s, c->e); break;
		case K_LSQ:
			r_ev(x, E_ERR, c->s, c->e);
			arr++;
			break;
		case K_RSQ:
			if (arr == 0 && k == closing) {
				*cs = c->s;
				*ce = c->e;
				return true;
			}
			r_ev(x, E_ERR, c->s, c->e);
			arr = arr ? arr - 1 : 0;
			break;
		case K_LCB:
			r_ev(x, E_ERR, c->s, c->e);
			inl++;
			break;
		case K_RCB:
			if (inl == 0 && k == closing) {
				*cs = c->s;
				*ce = c->e;
				return true;
			}
			r_ev(x, E_ERR, c->s, c->e);
			inl = inl ? inl - 1 : 0;
			break;
		case K_EOF: return false;
		default: r_ev(x, E_ERR, c->s, c->e); break;
		}
	}
	return false;
}

static void on_scalar_tok(P *x, const tok *sc)
{
	size_t s = sc->s, e = sc->e;
	unsigned char enc = enc_of(sc->k);
	if (sc->k == K_DOT || sc->k == K_ATOM) {
		const tok *nx;
		while ((nx = first_tok(x))) {
			int k = nx->k;
			if (k == K_WS) {
				if (x->p + 1 < x->nt && x->t[x->p + 1].k == K_ATOM) {
					e = x->t[x->p + 1].e;
					x->p += 2;
					continue;
				}
				break;
			}
			if (k == K_DOT || k == K_ATOM) {
				e = nx->e;
				x->p++;
				continue;
			}
			break;
		}
	}
	r_scalar(x, s, e, enc);
}

static void on_array_open(P *x, const tok *open);

static void on_inline_table_open(P *x, const tok *open)
{
	if (!r_inline_open(x, open->s, open->e)) {
		size_t cs, ce;
		if (ignore_to_value_close(x, K_RCB, &cs, &ce))
			r_inline_close(x, cs, ce);
		return;
	}
	enum { NK, NE, NV, NC } st = NK;
	static const char *const expd[] = {"key", "`=`", "value", "`,`"};
	const tok *c;
	while ((c = next_tok(x))) {
		int k = c->k;
		switch (k) {
		case K_COMMENT: on_comment(x, c); break;
		case K_WS: r_ev(x, E_WS, c->s, c->e); break;
		case K_NL: r_newline(x, c->s, c->e); break;
		case K_EOF: goto fin;
		case K_COMMA:
			if (st == NC) {
				r_ev(x, E_VSEP, c->s, c->e);
				st = NK;
			} else {
				rep(x->k, "extra comma in inline table", expd[st], true, c->s, c->s);
				r_ev(x, E_ERR, c->s, c->e);
			}
			break;
		case K_EQ:
			if (st == NK) {
				r_key(x, c->s, c->s, ENC_NONE);
				r_kv_sep(x, c->s, c->e);
				st = NV;
			} else if (st == NE) {
				r_kv_sep(x, c->s, c->e);
				st = NV;
			} else {
				rep(x->k, "extra assignment between key-value pairs", expd[st], true, c->s, c->s);
				r_ev(x, E_ERR, c->s, c->e);
			}
			break;
		case K_LCB:
			if (st == NK || st == NC) {
				rep(x->k, "missing key for inline table element", expd[st], true, c->s, c->s);
				r_ev(x, E_ERR, c->s, c->e);
				size_t cs, ce;
				if (ignore_to_value_close(x, K_RCB, &cs, &ce))
					r_ev(x, E_ERR, cs, ce);
			} else if (st == NE) {
				rep(x->k, "missing assignment between key-value pairs", expd[st], true, c->s, c->s);
				on_inline_table_open(x, c);
				st = NC;
			} else {
				on_inline_table_open(x, c);
				st = NC;
			}
			break;
		case K_RCB:
			if (st == NE) {
				r_kv_sep(x, c->s, c->s);
				r_scalar(x, c->s, c->s, ENC_LIT);
			} else if (st == NV) {
				r_scalar(x, c->s, c->s, ENC_LIT);
			}
			r_inline_close(x, c->s, c->e);
			return;
		case K_LSQ:
			if (st == NK || st == NC) {
				rep(x->k, "missing key for inline table element", expd[st], true, c->s, c->s);
				r_ev(x, E_ERR, c->s, c->e);
				size_t cs, ce;
				if (ignore_to_value_close(x, K_RSQ, &cs, &ce))
					r_ev(x, E_ERR, cs, ce);
			} else if (st == NE) {
				rep(x->k, "missing assignment between key-value pairs", expd[st], true, c->s, c->s);
				on_array_open(x, c);
				st = NC;
			} else {
				on_array_open(x, c);
				st = NC;
			}
			break;
		case K_RSQ:
			if (st == NV) {
				rep(x->k, "missing array opening", "`[`", true, c->s, c->s);
				(void)r_array_open(x, c->s, c->s);
				r_array_close(x, c->s, c->e);
				st = NC;
			} else {
				rep(x->k, "invalid inline table element", expd[st], true, c->s, c->s);
				r_ev(x, E_ERR, c->s, c->e);
			}
			break;
		default: /* chaînes, point, atome */
			if (st == NK || st == NC) {
				if (st == NC)
					rep(x->k, "missing comma between key-value pairs", expd[st], true, c->s, c->s);
				if (k == K_DOT) {
					r_key(x, c->s, c->s, ENC_NONE);
					seek_back(x);
					(void)opt_dot_keys(x);
				} else {
					r_key(x, c->s, c->e, enc_of(k));
					(void)opt_dot_keys(x);
				}
				st = NE;
			} else if (st == NE) {
				rep(x->k, "missing assignment between key-value pairs", expd[st], true, c->s, c->s);
				on_scalar_tok(x, c);
				st = NC;
			} else {
				on_scalar_tok(x, c);
				st = NC;
			}
			break;
		}
	}
fin:;
	size_t s, e;
	prev_span(x, &s, &e);
	if (st == NE) {
		r_kv_sep(x, e, e);
		r_scalar(x, e, e, ENC_LIT);
	} else if (st == NV) {
		r_scalar(x, e, e, ENC_LIT);
	}
	rep(x->k, "unclosed inline table", "`}`", true, e, e);
	r_inline_close(x, e, e);
}

static void on_array_open(P *x, const tok *open)
{
	if (!r_array_open(x, open->s, open->e)) {
		size_t cs, ce;
		if (ignore_to_value_close(x, K_RSQ, &cs, &ce))
			r_array_close(x, cs, ce);
		return;
	}
	bool needs_value = true;
	const tok *c;
	while ((c = next_tok(x))) {
		int k = c->k;
		switch (k) {
		case K_COMMENT: on_comment(x, c); break;
		case K_WS: r_ev(x, E_WS, c->s, c->e); break;
		case K_NL: r_newline(x, c->s, c->e); break;
		case K_EOF: goto fin;
		case K_COMMA:
			if (needs_value) {
				rep(x->k, "extra comma in array", "value", true, c->s, c->e);
				r_ev(x, E_ERR, c->s, c->e);
			} else {
				r_ev(x, E_VSEP, c->s, c->e);
				needs_value = true;
			}
			break;
		case K_EQ:
			rep(x->k, "unexpected `=` in array", "value, `]`", true, c->s, c->e);
			r_ev(x, E_ERR, c->s, c->e);
			break;
		case K_RSQ: r_array_close(x, c->s, c->e); return;
		default:
			if (!needs_value) {
				rep(x->k, "missing comma between array elements", "`,`", true, c->s, c->s);
				r_ev(x, E_VSEP, c->s, c->s);
			}
			if (k == K_LCB) {
				on_inline_table_open(x, c);
			} else if (k == K_RCB) {
				rep(x->k, "missing inline table opening", "`{`", true, c->s, c->s);
				(void)r_inline_open(x, c->s, c->s);
				r_inline_close(x, c->s, c->e);
			} else if (k == K_LSQ) {
				on_array_open(x, c);
			} else {
				on_scalar_tok(x, c);
			}
			needs_value = false;
			break;
		}
	}
fin:;
	size_t s, e;
	prev_span(x, &s, &e);
	rep(x->k, "unclosed array", "`]`", true, e, e);
	r_array_close(x, e, e);
}

static void p_value(P *x)
{
	const tok *c;
	for (;;) {
		c = next_tok(x);
		if (!c) {
			size_t s, e;
			prev_span(x, &s, &e);
			rep(x->k, "missing value", "value", true, e, e);
			return;
		}
		if (c->k != K_EQ)
			break;
		rep(x->k, "extra `=`", "", true, c->s, c->e);
		r_ev(x, E_ERR, c->s, c->e);
	}
	switch (c->k) {
	case K_COMMENT:
	case K_COMMA:
	case K_NL:
	case K_EOF:
	case K_WS:
		r_scalar(x, c->s, c->s, ENC_NONE);
		seek_back(x);
		break;
	case K_LCB: on_inline_table_open(x, c); break;
	case K_RCB:
		rep(x->k, "missing inline table opening", "`{`", true, c->s, c->s);
		(void)r_inline_open(x, c->s, c->s);
		r_inline_close(x, c->s, c->e);
		break;
	case K_LSQ: on_array_open(x, c); break;
	case K_RSQ:
		rep(x->k, "missing array opening", "`[`", true, c->s, c->s);
		(void)r_array_open(x, c->s, c->s);
		r_array_close(x, c->s, c->e);
		break;
	default: on_scalar_tok(x, c); break;
	}
}

static void on_key_val_sep(P *x, const tok *eq)
{
	r_kv_sep(x, eq->s, eq->e);
	opt_ws(x);
	p_value(x);
	ws_comment_newline(x);
}

static void on_expression_key(P *x, const tok *kt, unsigned char enc)
{
	r_key(x, kt->s, kt->e, enc);
	(void)opt_dot_keys(x);
	opt_ws(x);
	const tok *eq = next_if(x, K_EQ);
	if (!eq) {
		const tok *pk = first_tok(x);
		if (pk)
			rep(x->k, "key with no value", "`=`", true, pk->s, pk->s);
		ignore_to_newline(x);
		return;
	}
	on_key_val_sep(x, eq);
}

static void on_expression_dot(P *x, const tok *dot)
{
	r_key(x, dot->s, dot->s, ENC_NONE);
	seek_back(x);
	(void)opt_dot_keys(x);
	opt_ws(x);
	const tok *eq = next_if(x, K_EQ);
	if (!eq) {
		const tok *pk = first_tok(x);
		if (pk)
			rep(x->k, "missing value for key", "`=`", true, pk->s, pk->s);
		ignore_to_newline(x);
		return;
	}
	on_key_val_sep(x, eq);
}

static void on_table(P *x, const tok *open)
{
	bool is_arr = false;
	const tok *o2 = next_if(x, K_LSQ);
	if (o2) {
		r_ev(x, E_ATO, open->s, o2->e);
		is_arr = true;
	} else {
		r_ev(x, E_STO, open->s, open->e);
	}
	opt_ws(x);
	bool valid_key = p_key(x, "invalid table");
	opt_ws(x);
	bool success = false;
	const tok *cl = next_if(x, K_RSQ);
	if (cl) {
		if (is_arr) {
			const tok *c2 = next_if(x, K_RSQ);
			if (c2) {
				r_arr_tab_close(x, cl->s, c2->e);
				success = true;
			} else {
				rep(x->k, "unclosed array table", "`]`", true, cl->e, cl->e);
			}
		} else {
			r_std_close(x, cl->s, cl->e);
			success = true;
		}
	} else if (valid_key) {
		const tok *last = open;
		for (size_t i = x->p; i > 0; i--)
			if (x->t[i - 1].k != K_WS) {
				last = &x->t[i - 1];
				break;
			}
		rep(x->k, is_arr ? "unclosed array table" : "unclosed table", is_arr ? "`]]`" : "`]`", true, last->e,
		    last->e);
	}
	if (success)
		ws_comment_newline(x);
	else
		ignore_to_newline(x);
}

static void p_document(P *x)
{
	const tok *c;
	while ((c = next_tok(x))) {
		int k = c->k;
		switch (k) {
		case K_LSQ: on_table(x, c); break;
		case K_RSQ:
			rep(x->k, "missing table open", "`[`", true, c->s, c->s);
			r_ev(x, E_ERR, c->s, c->e);
			ignore_to_newline(x);
			break;
		case K_LIT:
		case K_BASIC:
		case K_MLLIT:
		case K_MLBASIC:
		case K_ATOM: on_expression_key(x, c, enc_of(k)); break;
		case K_EQ:
			r_key(x, c->s, c->s, ENC_NONE);
			on_key_val_sep(x, c);
			break;
		case K_DOT: on_expression_dot(x, c); break;
		case K_COMMA:
		case K_RCB:
		case K_LCB:
			rep(x->k, "invalid key-value pair", "key", true, c->s, c->s);
			r_ev(x, E_ERR, c->s, c->e);
			ignore_to_newline(x);
			break;
		case K_WS: r_ev(x, E_WS, c->s, c->e); break;
		case K_NL: r_newline(x, c->s, c->e); break;
		case K_COMMENT: on_comment(x, c); break;
		case K_EOF: return;
		}
	}
}

static void p_eof(P *x)
{
	const tok *c = next_tok(x);
	if (!c || c->k == K_EOF)
		return;
	rep(x->k, "unexpected content", "", true, c->s, c->s);
	r_ev(x, E_ERR, c->s, c->e);
	while ((c = next_tok(x)))
		if (c->k != K_EOF)
			r_ev(x, E_ERR, c->s, c->e);
}

/* ---------- Décodage des clés et des scalaires (toml_parser::decoder) ---------- */

typedef struct {
	mh_buf out;
	sink *k;
	size_t base; /* début du texte brut (rebase_spans) */
} dec;

static void drep(dec *d, const char *desc, const char *exp, size_t s, size_t e)
{
	rep(d->k, desc, exp, true, d->base + s, d->base + e);
}

static void put_cp(mh_buf *b, uint32_t c)
{
	if (c < 0x80) {
		mh_buf_putc(b, (char)c);
	} else if (c < 0x800) {
		mh_buf_putc(b, (char)(0xC0 | (c >> 6)));
		mh_buf_putc(b, (char)(0x80 | (c & 0x3F)));
	} else if (c < 0x10000) {
		mh_buf_putc(b, (char)(0xE0 | (c >> 12)));
		mh_buf_putc(b, (char)(0x80 | ((c >> 6) & 0x3F)));
		mh_buf_putc(b, (char)(0x80 | (c & 0x3F)));
	} else {
		mh_buf_putc(b, (char)(0xF0 | (c >> 18)));
		mh_buf_putc(b, (char)(0x80 | ((c >> 12) & 0x3F)));
		mh_buf_putc(b, (char)(0x80 | ((c >> 6) & 0x3F)));
		mh_buf_putc(b, (char)(0x80 | (c & 0x3F)));
	}
}

/* longueur du caractère UTF-8 commençant en s[i] (texte valide) */
static size_t ulen(unsigned char c) { return c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4; }

static bool literal_char(unsigned char b) { return b == 9 || (b >= 0x20 && b <= 0x26) || (b >= 0x28 && b <= 0x7E) || b >= 0x80; }
static bool basic_unescaped(unsigned char b) { return b == ' ' || b == '\t' || b == 0x21 || (b >= 0x23 && b <= 0x5B) || (b >= 0x5D && b <= 0x7E) || b >= 0x80; }
static bool hexdig(unsigned char b) { return (b >= '0' && b <= '9') || (b >= 'A' && b <= 'F') || (b >= 'a' && b <= 'f'); }

static void dec_literal(dec *d, const unsigned char *r, size_t n)
{
	size_t a = 0, b = n;
	if (n > 0 && r[0] == '\'')
		a = 1;
	else
		drep(d, "invalid literal string", "`'`", 0, 0);
	if (b > a && r[b - 1] == '\'')
		b--;
	else
		drep(d, "invalid literal string", "`'`", n, n);
	for (size_t i = a; i < b; i++)
		if (!literal_char(r[i])) {
			drep(d, "invalid literal string", "non-single-quote visible characters", i, i);
			break;
		}
	mh_buf_put(&d->out, r + a, b - a);
}

static size_t strip_nl(const unsigned char *r, size_t a, size_t b)
{
	if (a < b && r[a] == '\n')
		return a + 1;
	if (a + 1 < b && r[a] == '\r' && r[a + 1] == '\n')
		return a + 2;
	return a;
}

static void dec_ml_literal(dec *d, const unsigned char *r, size_t n)
{
	size_t a = 0, b = n;
	if (n >= 3 && memcmp(r, "'''", 3) == 0)
		a = 3;
	else
		drep(d, "invalid multi-line literal string", "`'`", 0, 0);
	a = strip_nl(r, a, b);
	if (b >= a + 3 && memcmp(r + b - 3, "'''", 3) == 0) {
		b -= 3;
	} else {
		drep(d, "invalid multi-line literal string", "`'`", n, n);
		while (b > a && r[b - 1] == '\'')
			b--;
	}
	for (size_t i = a; i < b; i++) {
		unsigned char c = r[i];
		if (c == '\'' || c == '\n')
			continue;
		if (c == '\r') {
			if (!(i + 1 < b && r[i + 1] == '\n')) {
				drep(d, "carriage return must be followed by newline", "newline", i + 1, i + 1);
				break;
			}
		} else if (!literal_char(c)) {
			drep(d, "invalid multi-line literal string", "non-single-quote characters", i, i);
			break;
		}
	}
	mh_buf_put(&d->out, r + a, b - a);
}

static const char ESCAPES[] = "`b`, `e`, `f`, `n`, `r`, `\\`, `\"`, `x`, `u`, `U`";

/* séquence après « \ » (en r[*i]) */
static void escape_seq(dec *d, const unsigned char *r, size_t b, size_t *i)
{
	if (*i >= b) {
		drep(d, "missing escaped value", ESCAPES, *i, *i);
		mh_buf_putc(&d->out, '\\');
		return;
	}
	unsigned char c = r[*i];
	size_t nd = 0;
	switch (c) {
	case 'b': mh_buf_putc(&d->out, 8); (*i)++; return;
	case 'e': mh_buf_putc(&d->out, 0x1b); (*i)++; return;
	case 'f': mh_buf_putc(&d->out, 0xc); (*i)++; return;
	case 'n': mh_buf_putc(&d->out, '\n'); (*i)++; return;
	case 'r': mh_buf_putc(&d->out, '\r'); (*i)++; return;
	case 't': mh_buf_putc(&d->out, '\t'); (*i)++; return;
	case '\\': mh_buf_putc(&d->out, '\\'); (*i)++; return;
	case '"': mh_buf_putc(&d->out, '"'); (*i)++; return;
	case 'x': nd = 2; break;
	case 'u': nd = 4; break;
	case 'U': nd = 8; break;
	default:
		drep(d, "missing escaped value", ESCAPES, *i, *i);
		mh_buf_putc(&d->out, '\\');
		return;
	}
	(*i)++;
	size_t st = *i, k = 0;
	while (k < nd && st + k < b && hexdig(r[st + k]))
		k++;
	*i = st + k;
	if (k != nd) {
		drep(d, "too few unicode value digits", "unicode hexadecimal value", *i, *i);
		put_cp(&d->out, 0xFFFD);
		return;
	}
	uint32_t v = 0;
	for (size_t j = 0; j < nd; j++) {
		unsigned char h = r[st + j];
		v = v * 16 + (uint32_t)(h <= '9' ? h - '0' : (h | 0x20) - 'a' + 10);
	}
	if (v > 0x10FFFF || (v >= 0xD800 && v <= 0xDFFF)) {
		drep(d, "invalid value", "unicode hexadecimal value", st, st);
		put_cp(&d->out, 0xFFFD);
		return;
	}
	put_cp(&d->out, v);
}

static void dec_basic(dec *d, const unsigned char *r, size_t n)
{
	size_t a = 0, b = n;
	if (n > 0 && r[0] == '"')
		a = 1;
	else
		drep(d, "invalid basic string", "`\"`", 0, 0);
	if (b > a && r[b - 1] == '"')
		b--;
	else
		drep(d, "invalid basic string", "`\"`", n, n);
	size_t i = a;
	while (i < b) {
		size_t j = i;
		while (j < b && basic_unescaped(r[j]))
			j++;
		mh_buf_put(&d->out, r + i, j - i);
		i = j;
		if (i >= b)
			break;
		if (r[i] == '\\') {
			i++;
			escape_seq(d, r, b, &i);
		} else {
			j = i;
			while (j < b && !(basic_unescaped(r[j]) || r[j] == '\\'))
				j++;
			drep(d, "invalid basic string", "non-double-quote visible characters, `\\`", i, j);
			mh_buf_put(&d->out, r + i, j - i);
			i = j;
		}
	}
}

static void mlb_escaped_nl(dec *d, const unsigned char *r, size_t b, size_t *i)
{
	while (*i < b && (r[*i] == ' ' || r[*i] == '\t'))
		(*i)++;
	if (*i < b && r[*i] == '\n') {
		(*i)++;
	} else if (*i < b && r[*i] == '\r') {
		(*i)++;
		if (*i < b && r[*i] == '\n')
			(*i)++;
		else
			drep(d, "carriage return must be followed by newline", "newline", *i, *i);
	} else {
		drep(d, "invalid multi-line basic string", "newline", *i, *i);
	}
	for (;;) {
		size_t st = *i;
		while (*i < b && (r[*i] == ' ' || r[*i] == '\t' || r[*i] == '\n'))
			(*i)++;
		if (*i < b && r[*i] == '\r') {
			if (*i + 1 < b && r[*i + 1] == '\n') {
				*i += 2;
			} else {
				drep(d, "carriage return must be followed by newline", "newline", *i + 1, *i + 1);
				*i += 1;
			}
		}
		if (*i == st)
			break;
	}
}

static void dec_ml_basic(dec *d, const unsigned char *r, size_t n)
{
	size_t a = 0, b = n;
	if (n >= 3 && memcmp(r, "\"\"\"", 3) == 0)
		a = 3;
	else
		drep(d, "invalid multi-line basic string", "`\"`", 0, 0);
	a = strip_nl(r, a, b);
	if (b >= a + 3 && memcmp(r + b - 3, "\"\"\"", 3) == 0)
		b -= 3;
	else
		drep(d, "invalid multi-line basic string", "`\"`", n, n);
	size_t i = a;
	for (;;) {
		size_t j = i;
		while (j < b && (basic_unescaped(r[j]) || r[j] == '"' || r[j] == '\n'))
			j++;
		mh_buf_put(&d->out, r + i, j - i);
		i = j;
		if (i >= b)
			break;
		if (r[i] == '\\') {
			i++;
			if (i < b && (r[i] == ' ' || r[i] == '\t' || r[i] == '\r' || r[i] == '\n'))
				mlb_escaped_nl(d, r, b, &i);
			else
				escape_seq(d, r, b, &i);
		} else if (r[i] == '\r') {
			if (i + 1 < b && r[i + 1] == '\n') {
				mh_buf_put(&d->out, "\r\n", 2);
				i += 2;
			} else {
				drep(d, "carriage return must be followed by newline", "newline", i + 1, i + 1);
				mh_buf_putc(&d->out, '\r');
				i += 1;
			}
		} else {
			j = i;
			while (j < b && !(basic_unescaped(r[j]) || r[j] == '"' || r[j] == '\n' || r[j] == '\\' || r[j] == '\r'))
				j++;
			drep(d, "invalid multi-line basic string", "`\\`, characters", i, j);
			mh_buf_put(&d->out, r + i, j - i);
			i = j;
		}
	}
}

static bool unquoted_char(unsigned char b)
{
	return (b >= 'A' && b <= 'Z') || (b >= 'a' && b <= 'z') || (b >= '0' && b <= '9') || b == '-' || b == '_';
}

static void dec_unquoted_key(dec *d, const unsigned char *r, size_t n)
{
	static const char EXP[] = "letters, numbers, `-`, `_`";
	if (n == 0)
		drep(d, "unquoted keys cannot be empty", EXP, 0, 0);
	bool have = false;
	size_t a = 0, b = 0;
	for (size_t i = 0; i < n; i++) {
		if (unquoted_char(r[i]))
			continue;
		if (have) {
			if (i == b) {
				b = i + 1;
			} else {
				drep(d, "invalid unquoted key", EXP, a, b);
				a = i;
				b = i + 1;
			}
		} else {
			have = true;
			a = i;
			b = i + 1;
		}
	}
	if (have)
		drep(d, "invalid unquoted key", EXP, a, b);
	mh_buf_put(&d->out, r, n);
}

static void dec_key(dec *d, const unsigned char *r, size_t n, unsigned char enc)
{
	switch (enc) {
	case ENC_LIT: dec_literal(d, r, n); break;
	case ENC_BASIC: dec_basic(d, r, n); break;
	case ENC_MLLIT:
		drep(d, "keys cannot be multi-line literal strings", "basic string, literal string", 0, n);
		dec_ml_literal(d, r, n);
		break;
	case ENC_MLBASIC:
		drep(d, "keys cannot be multi-line basic strings", "basic string, literal string", 0, n);
		dec_ml_basic(d, r, n);
		break;
	default: dec_unquoted_key(d, r, n); break;
	}
}

/* Genres de scalaires */
enum { SK_STRING, SK_BOOL, SK_DATETIME, SK_FLOAT, SK_INT };

typedef struct {
	int kind;
	bool b;
	unsigned radix;
} skind;

static const char *radix_invalid(unsigned rd)
{
	return rd == 16 ? "invalid hexadecimal number" : rd == 8 ? "invalid octal number" : rd == 2 ? "invalid binary number"
								     : "invalid integer number";
}

static bool contains_space(const unsigned char *r, size_t a, size_t b)
{
	return memchr(r + a, ' ', b - a) != nullptr;
}

static skind decode_invalid(dec *d, const unsigned char *r, size_t n)
{
	bool ends3q = n >= 3 && memcmp(r + n - 3, "'''", 3) == 0;
	bool ends3d = n >= 3 && memcmp(r + n - 3, "\"\"\"", 3) == 0;
	if (ends3q)
		drep(d, "missing opening quote", "`'''`", 0, 0);
	else if (ends3d)
		drep(d, "missing opening quote", "`\"\"\"`", 0, 0);
	else if (n > 0 && r[n - 1] == '\'')
		drep(d, "missing opening quote", "`'`", 0, 0);
	else if (n > 0 && r[n - 1] == '"')
		drep(d, "missing opening quote", "`\"`", 0, 0);
	else
		drep(d, "string values must be quoted", "literal string", 0, n);
	mh_buf_reset(&d->out);
	mh_buf_put(&d->out, r, n);
	return (skind){SK_STRING, false, 0};
}

static void decode_as(dec *d, const unsigned char *sym, size_t n)
{
	mh_buf_reset(&d->out);
	mh_buf_put(&d->out, sym, n);
}

static bool ensure_dec_uint(dec *d, const unsigned char *r, size_t *i, size_t n, bool zero_prefix, const char *inv)
{
	size_t st = *i, digits = 0;
	while (*i < n && ((r[*i] >= '0' && r[*i] <= '9') || r[*i] == '_')) {
		if (r[*i] != '_')
			digits++;
		(*i)++;
	}
	if (digits == 0) {
		drep(d, inv, "digits", st, st);
		return false;
	}
	if (digits > 1 && r[st] == '0' && !zero_prefix) {
		drep(d, "unexpected leading zero", "", st, st + 1);
		return false;
	}
	return true;
}

static bool ensure_float(dec *d, const unsigned char *r, size_t v, size_t n)
{
	bool ok = true;
	size_t i = v;
	ok &= ensure_dec_uint(d, r, &i, n, false, "invalid mantissa");
	if (i < n && r[i] == '.') {
		i++;
		ok &= ensure_dec_uint(d, r, &i, n, true, "invalid fraction");
	}
	if (i < n && (r[i] == 'e' || r[i] == 'E')) {
		i++;
		if (i < n && (r[i] == '+' || r[i] == '-'))
			i++;
		ok &= ensure_dec_uint(d, r, &i, n, true, "invalid exponent");
	}
	if (i < n) {
		drep(d, "invalid float", "", i, n);
		ok = false;
	}
	return ok;
}

static bool ensure_no_leading_zero(dec *d, const unsigned char *r, size_t v)
{
	if (r[v] == '0') {
		drep(d, "unexpected leading zero", "", v, v + 1);
		return false;
	}
	return true;
}

static bool radix_ok(unsigned rd, unsigned char c)
{
	switch (rd) {
	case 16: return hexdig(c);
	case 8: return c >= '0' && c <= '7';
	case 2: return c == '0' || c == '1';
	default: return c >= '0' && c <= '9';
	}
}

static bool ensure_radixed(dec *d, const unsigned char *r, size_t v, size_t n, unsigned rd)
{
	bool ok = true;
	if (v < n && (r[v] == '+' || r[v] == '-')) {
		size_t pos = 0;
		while (pos < n && r[pos] != '+' && r[pos] != '-')
			pos++;
		drep(d, "unexpected sign", "", pos, pos + 1);
		ok = false;
		v++;
	}
	for (size_t i = v; i < n; i += ulen(r[i])) {
		if (!radix_ok(rd, r[i]) && r[i] != '_') {
			drep(d, radix_invalid(rd), nullptr, i, i);
			ok = false;
		}
	}
	return ok;
}

static bool is_any_digit(unsigned char b, bool fl)
{
	if (fl)
		return b >= '0' && b <= '9';
	return hexdig(b);
}

static skind decode_float_or_integer(dec *d, const unsigned char *r, size_t v, size_t n, skind kind)
{
	mh_buf_reset(&d->out);
	bool fl = kind.kind == SK_FLOAT;
	size_t i = v;
	while (i < n) {
		const unsigned char *u = memchr(r + i, '_', n - i);
		size_t sep = u ? (size_t)(u - r) : n;
		size_t part_start = i, part_end = sep;
		mh_buf_put(&d->out, r + part_start, part_end - part_start);
		i = sep;
		if (u) {
			i++;
			bool bad = false;
			if (part_end > part_start) {
				if (!is_any_digit(r[part_end - 1], fl))
					bad = true;
			} else if (part_start == v) {
				bad = true;
			}
			if (i < n) {
				if (!is_any_digit(r[i], fl))
					bad = true;
			} else {
				bad = true;
			}
			if (bad)
				drep(d, "`_` may only go between digits", "", part_end, part_end + 1);
		}
	}
	return kind;
}

static bool is_float_rest(const unsigned char *r, size_t a, size_t n)
{
	for (size_t i = a; i < n; i++)
		if (r[i] == '.' || r[i] == 'e' || r[i] == 'E')
			return true;
	return false;
}

static skind decode_dfi(dec *d, const unsigned char *r, size_t v, size_t n)
{
	size_t de = v;
	while (de < n && r[de] >= '0' && r[de] <= '9')
		de++;
	skind ik = {SK_INT, false, 10};
	if (de == n) {
		if (ensure_no_leading_zero(d, r, v))
			return decode_float_or_integer(d, r, 0, n, ik);
		return ik;
	}
	if (r[de] == '-' || r[de] == ':') {
		decode_as(d, r, n);
		return (skind){SK_DATETIME, false, 0};
	}
	if (contains_space(r, de, n))
		return decode_invalid(d, r, n);
	if (is_float_rest(r, de, n)) {
		skind fk = {SK_FLOAT, false, 0};
		if (ensure_float(d, r, v, n))
			return decode_float_or_integer(d, r, 0, n, fk);
		return fk;
	}
	if (r[de] == '_') {
		if (ensure_no_leading_zero(d, r, v))
			return decode_float_or_integer(d, r, 0, n, ik);
		return ik;
	}
	return decode_invalid(d, r, n);
}

static skind decode_zero(dec *d, const unsigned char *r, size_t v, size_t n, bool sgn)
{
	if (n - v == 1)
		return decode_float_or_integer(d, r, 0, n, (skind){SK_INT, false, 10});
	unsigned char rx = r[v + 1];
	unsigned rd;
	const char *lc;
	switch (rx) {
	case 'x': case 'X': rd = 16; lc = "`0x`"; break;
	case 'o': case 'O': rd = 8; lc = "`0o`"; break;
	case 'b': case 'B': rd = 2; lc = "`0b`"; break;
	case 'd': case 'D': rd = 10; lc = nullptr; break;
	default: return decode_dfi(d, r, v, n);
	}
	if (contains_space(r, v, n))
		return decode_invalid(d, r, n);
	if (sgn)
		drep(d, "integers with a radix cannot be signed", "", 0, 1);
	if (lc && (rx == 'X' || rx == 'O' || rx == 'B'))
		drep(d, "radix must be lowercase", lc, v, v + 2);
	if (!lc)
		drep(d, "redundant integer number prefix", "", 0, 2);
	skind k = {SK_INT, false, rd};
	if (ensure_radixed(d, r, v + 2, n, rd))
		return decode_float_or_integer(d, r, v + 2, n, k);
	return k;
}

static skind decode_symbol(dec *d, const unsigned char *r, size_t n, const char *sym, skind kind, const char *exp)
{
	size_t sl = strlen(sym);
	if (!(n == sl && memcmp(r, sym, sl) == 0)) {
		if (contains_space(r, 0, n))
			return decode_invalid(d, r, n);
		drep(d, kind.kind == SK_BOOL ? "invalid boolean" : "invalid float", exp, 0, n);
	}
	decode_as(d, (const unsigned char *)sym, sl);
	return kind;
}

static skind decode_sign(dec *d, const unsigned char *r, size_t n)
{
	size_t v = 1;
	for (;;) {
		if (v >= n)
			return decode_invalid(d, r, n);
		if (r[v] != '+' && r[v] != '-')
			break;
		drep(d, "redundant numeric sign", "", v, v + 1);
		v++;
	}
	unsigned char f = r[v];
	if (f == '_' || (f >= '1' && f <= '9'))
		return decode_dfi(d, r, v, n);
	if (f == '0')
		return decode_zero(d, r, v, n, true);
	if (f == '.') {
		skind fk = {SK_FLOAT, false, 0};
		if (ensure_float(d, r, 0, n))
			return decode_float_or_integer(d, r, 0, n, fk);
		return fk;
	}
	if (f == 'i' || f == 'I' || f == 'n' || f == 'N') {
		const char *sym = (f == 'i' || f == 'I') ? "inf" : "nan";
		if (!(n - v == 3 && memcmp(r + v, sym, 3) == 0)) {
			drep(d, "invalid float", f == 'i' || f == 'I' ? "`inf`" : "`nan`", v, n);
			decode_as(d, (const unsigned char *)sym, 3);
		} else {
			decode_as(d, r, n);
		}
		return (skind){SK_FLOAT, false, 0};
	}
	return decode_invalid(d, r, n);
}

static skind decode_unquoted_scalar(dec *d, const unsigned char *r, size_t n)
{
	if (n == 0)
		return decode_invalid(d, r, n);
	unsigned char f = r[0];
	if (!(f >= '0' && f <= '9') && contains_space(r, 0, n))
		return decode_invalid(d, r, n);
	switch (f) {
	case '+':
	case '-': return decode_sign(d, r, n);
	case '_': return decode_dfi(d, r, 0, n);
	case '0': return decode_zero(d, r, 0, n, false);
	case '.': {
		skind fk = {SK_FLOAT, false, 0};
		if (ensure_float(d, r, 0, n))
			return decode_float_or_integer(d, r, 0, n, fk);
		return fk;
	}
	case 't':
	case 'T': return decode_symbol(d, r, n, "true", (skind){SK_BOOL, true, 0}, "`true`");
	case 'f':
	case 'F': return decode_symbol(d, r, n, "false", (skind){SK_BOOL, false, 0}, "`false`");
	case 'i':
	case 'I': return decode_symbol(d, r, n, "inf", (skind){SK_FLOAT, false, 0}, "`inf`");
	case 'n':
	case 'N': return decode_symbol(d, r, n, "nan", (skind){SK_FLOAT, false, 0}, "`nan`");
	default:
		if (f >= '1' && f <= '9')
			return decode_dfi(d, r, 0, n);
		return decode_invalid(d, r, n);
	}
}

/* ---------- Dates (toml_datetime, FromStr) ---------- */

enum { DT_DIG, DT_DASH, DT_COLON, DT_DOT, DT_T, DT_SPACE, DT_Z, DT_PLUS, DT_UNK };

typedef struct {
	const unsigned char *s;
	size_t i, n;
} dlex;

typedef struct {
	int k;
	size_t a, b;
} dtk;

static bool dnext(dlex *l, dtk *t)
{
	if (l->i >= l->n)
		return false;
	unsigned char c = l->s[l->i];
	size_t a = l->i, e;
	int k;
	if (c >= '0' && c <= '9') {
		e = a;
		while (e < l->n && l->s[e] >= '0' && l->s[e] <= '9')
			e++;
		k = DT_DIG;
	} else {
		e = a + 1;
		switch (c) {
		case '-': k = DT_DASH; break;
		case ':': k = DT_COLON; break;
		case 'T': case 't': k = DT_T; break;
		case ' ': k = DT_SPACE; break;
		case 'Z': case 'z': k = DT_Z; break;
		case '+': k = DT_PLUS; break;
		case '.': k = DT_DOT; break;
		default: k = DT_UNK; e = l->n; break;
		}
	}
	l->i = e;
	*t = (dtk){k, a, e};
	return true;
}

static unsigned long dnum(const unsigned char *s, dtk t)
{
	unsigned long v = 0;
	for (size_t i = t.a; i < t.b && i < t.a + 9; i++)
		v = v * 10 + (unsigned long)(s[i] - '0');
	return v;
}

/* nullptr si la date se lit ; sinon le texte de DatetimeParseError. */
static const char *datetime_check(const unsigned char *s, size_t n)
{
	dlex l = {s, 0, n};
	dtk dg, sep;
	bool have_date = false, have_time = false;
	if (!dnext(&l, &dg) || dg.k != DT_DIG)
		return "invalid datetime, expected year or hour";
	if (!dnext(&l, &sep))
		return "invalid datetime, expected `-` (YYYY-MM) or `:` (HH:MM)";
	if (sep.k == DT_DASH) {
		dtk mo, s2, dy;
		if (!dnext(&l, &mo) || mo.k != DT_DIG)
			return "invalid date, expected month";
		if (!dnext(&l, &s2) || s2.k != DT_DASH)
			return "invalid date, expected `-` (MM-DD)";
		if (!dnext(&l, &dy) || dy.k != DT_DIG)
			return "invalid date, expected day";
		if (dg.b - dg.a != 4)
			return "invalid date, expected a four-digit year (YYYY)";
		if (mo.b - mo.a != 2)
			return "invalid date, expected a two-digit month (MM)";
		if (dy.b - dy.a != 2)
			return "invalid date, expected a two-digit day (DD)";
		unsigned long y = dnum(s, dg), m = dnum(s, mo), dd = dnum(s, dy);
		if (m < 1 || m > 12)
			return "invalid date, expected month between 01 and 12";
		bool leap = (y % 4 == 0) && ((y % 100 != 0) || (y % 400 == 0));
		unsigned long mx;
		const char *msg;
		if (m == 2 && leap) {
			mx = 29;
			msg = "invalid date, expected day between 01 and 29";
		} else if (m == 2) {
			mx = 28;
			msg = "invalid date, expected day between 01 and 28";
		} else if (m == 4 || m == 6 || m == 9 || m == 11) {
			mx = 30;
			msg = "invalid date, expected day between 01 and 30";
		} else {
			mx = 31;
			msg = "invalid date, expected day between 01 and 31";
		}
		if (dd < 1 || dd > mx)
			return msg;
		have_date = true;
	} else if (sep.k == DT_COLON) {
		l.i = 0;
	} else {
		return "invalid datetime, expected `-` (YYYY-MM) or `:` (HH:MM)";
	}
	bool partial_time;
	if (have_date) {
		dtk t;
		if (dnext(&l, &t)) {
			if (t.k == DT_T || t.k == DT_SPACE)
				partial_time = true;
			else
				return "invalid date-time, expected `T` between date and time";
		} else {
			partial_time = false;
		}
	} else {
		partial_time = true;
	}
	if (partial_time) {
		dtk h, c1, mi, sec = {0, 0, 0}, ns;
		bool has_sec = false;
		if (!dnext(&l, &h) || h.k != DT_DIG)
			return "invalid time, expected hour";
		if (!dnext(&l, &c1) || c1.k != DT_COLON)
			return "invalid time, expected `:` (HH:MM)";
		if (!dnext(&l, &mi) || mi.k != DT_DIG)
			return "invalid time, expected minute";
		dlex save = l;
		dtk pk;
		if (dnext(&save, &pk) && pk.k == DT_COLON) {
			l = save;
			if (!dnext(&l, &sec) || sec.k != DT_DIG)
				return "invalid time, expected second";
			has_sec = true;
		}
		if (has_sec) {
			save = l;
			if (dnext(&save, &pk) && pk.k == DT_DOT) {
				l = save;
				if (!dnext(&l, &ns) || ns.k != DT_DIG)
					return "invalid time, expected nanosecond";
			}
		}
		if (h.b - h.a != 2)
			return "invalid time, expected a two-digit hour (HH)";
		if (mi.b - mi.a != 2)
			return "invalid time, expected a two-digit minute (MM)";
		if (has_sec && sec.b - sec.a != 2)
			return "invalid time, expected a two-digit second (SS)";
		if (dnum(s, h) > 23)
			return "invalid time, expected hour between 00 and 23";
		if (dnum(s, mi) > 59)
			return "invalid time, expected minute between 00 and 59";
		if (has_sec && dnum(s, sec) > 60)
			return "invalid time, expected second between 00 and 60";
		have_time = true;
	}
	if (have_date && have_time) {
		dtk t;
		if (dnext(&l, &t)) {
			if (t.k == DT_Z) {
			} else if (t.k == DT_PLUS || t.k == DT_DASH) {
				dtk oh, oc, om;
				if (!dnext(&l, &oh) || oh.k != DT_DIG)
					return "invalid offset, expected hour";
				if (!dnext(&l, &oc) || oc.k != DT_COLON)
					return "invalid offset, expected `:` (HH:MM)";
				if (!dnext(&l, &om) || om.k != DT_DIG)
					return "invalid offset, expected minute";
				if (oh.b - oh.a != 2)
					return "invalid offset, expected a two-digit hour (HH)";
				if (om.b - om.a != 2)
					return "invalid offset, expected a two-digit minute (MM)";
				if (dnum(s, oh) > 23)
					return "invalid offset, expected hours between 00 and 23";
				if (dnum(s, om) > 59)
					return "invalid offset, expected minutes between 00 and 59";
			} else {
				return "invalid offset, expected `Z`, +OFFSET, -OFFSET";
			}
		}
	}
	if (l.i < l.n)
		return "invalid datetime";
	return nullptr;
}

/* ---------- Arbre (toml::de::parser) ---------- */

static tv *tv_new(tv_kind k, size_t s, size_t e)
{
	tv *v = calloc(1, sizeof *v);
	if (v) {
		v->kind = k;
		v->s = s;
		v->e = e;
	}
	return v;
}

void tv_free(tv *v)
{
	if (!v)
		return;
	free(v->str);
	for (size_t i = 0; i < v->n; i++)
		tv_free(v->items[i]);
	free(v->items);
	for (size_t i = 0; i < v->ne; i++) {
		free(v->ents[i].k);
		tv_free(v->ents[i].v);
	}
	free(v->ents);
	free(v);
}

static int kcmp(const char *a, size_t al, const char *b, size_t bl)
{
	int c = memcmp(a, b, al < bl ? al : bl);
	if (c)
		return c;
	return al < bl ? -1 : al > bl ? 1 : 0;
}

/* indice de la clé, ou -(point d'insertion)-1 */
static long tfind(const tv *t, const char *k, size_t kl)
{
	size_t lo = 0, hi = t->ne;
	while (lo < hi) {
		size_t m = (lo + hi) / 2;
		int c = kcmp(t->ents[m].k, t->ents[m].kl, k, kl);
		if (c == 0)
			return (long)m;
		if (c < 0)
			lo = m + 1;
		else
			hi = m;
	}
	return -(long)lo - 1;
}

const tv_ent *tv_get(const tv *t, const char *k)
{
	if (!t || t->kind != TV_TABLE)
		return nullptr;
	long i = tfind(t, k, strlen(k));
	return i >= 0 ? &t->ents[i] : nullptr;
}

/* clé avec portée */
typedef struct {
	char *k;
	size_t kl, s, e;
} skey;

typedef struct {
	const unsigned char *src;
	evt *ev;
	size_t nev, p;
	sink *k;
	bool oom;
} B;

static bool tinsert(B *b, tv *t, long at, skey *key, tv *v)
{
	if (t->ne == t->ecap) {
		size_t nc = t->ecap ? t->ecap * 2 : 8;
		tv_ent *ne = realloc(t->ents, nc * sizeof *ne);
		if (!ne) {
			b->oom = true;
			return false;
		}
		t->ents = ne;
		t->ecap = nc;
	}
	size_t i = (size_t)(-at - 1);
	memmove(t->ents + i + 1, t->ents + i, (t->ne - i) * sizeof *t->ents);
	t->ents[i] = (tv_ent){key->k, key->kl, key->s, key->e, v};
	key->k = nullptr;
	t->ne++;
	return true;
}

static bool apush(B *b, tv *a, tv *v)
{
	if (a->n == a->cap) {
		size_t nc = a->cap ? a->cap * 2 : 8;
		tv **ni = realloc(a->items, nc * sizeof *ni);
		if (!ni) {
			b->oom = true;
			return false;
		}
		a->items = ni;
		a->cap = nc;
	}
	a->items[a->n++] = v;
	return true;
}

static bool bad(B *b) { return b->k->set || b->oom; }

static const evt *bnext(B *b) { return b->p < b->nev ? &b->ev[b->p++] : nullptr; }
static const evt *bget(B *b, size_t off) { return b->p + off < b->nev ? &b->ev[b->p + off] : nullptr; }

static void decode_key_ev(B *b, const evt *e, skey *out)
{
	dec d = {.k = b->k, .base = e->s};
	mh_buf_init(&d.out, 0);
	dec_key(&d, b->src + e->s, e->e - e->s, e->enc);
	if (mh_buf_failed(&d.out))
		b->oom = true;
	out->kl = d.out.len;
	out->k = d.out.data ? mh_buf_steal(&d.out, nullptr) : strdup("");
	if (!out->k)
		b->oom = true;
	out->s = e->s;
	out->e = e->e;
	mh_buf_free(&d.out);
}

typedef struct {
	skey *path;
	size_t np, cp;
	skey key;
	bool has_key;
} kpath;

static void kpath_free(kpath *kp)
{
	for (size_t i = 0; i < kp->np; i++)
		free(kp->path[i].k);
	free(kp->path);
	if (kp->has_key)
		free(kp->key.k);
	*kp = (kpath){0};
}

static bool more_key(B *b)
{
	const evt *f = bget(b, 0), *s = bget(b, 1);
	if (f && f->k == E_KSEP)
		return true;
	return f && f->k == E_WS && s && s->k == E_KSEP;
}

static void close_key(B *b, const evt **cur, kpath *kp)
{
	if (!*cur)
		return;
	skey k = {0};
	decode_key_ev(b, *cur, &k);
	*cur = nullptr;
	if (kp->has_key) {
		if (kp->np == kp->cp) {
			size_t nc = kp->cp ? kp->cp * 2 : 4;
			skey *np = realloc(kp->path, nc * sizeof *np);
			if (!np) {
				b->oom = true;
				free(k.k);
				return;
			}
			kp->path = np;
			kp->cp = nc;
		}
		kp->path[kp->np++] = kp->key;
	}
	kp->key = k;
	kp->has_key = true;
}

static void on_key(B *b, const evt *ke, kpath *kp)
{
	*kp = (kpath){0};
	const evt *cur = ke;
	if (more_key(b)) {
		const evt *e;
		while ((e = bnext(b))) {
			if (e->k == E_KEY) {
				cur = e;
				if (!more_key(b))
					break;
			} else if (e->k == E_KSEP) {
				close_key(b, &cur, kp);
			}
		}
	}
	close_key(b, &cur, kp);
	if (LIMIT <= kp->np) {
		rep(b->k, "recursion limit", nullptr, false, 0, 0);
		kpath_free(kp);
	}
}

static const char *type_str(const tv *v)
{
	switch (v->kind) {
	case TV_STR: return "string";
	case TV_INT: return "integer";
	case TV_FLOAT: return "float";
	case TV_BOOL: return "boolean";
	case TV_DATETIME: return "datetime";
	case TV_ARRAY: return "array";
	default: return "table";
	}
}

static tv *b_value(B *b);

static tv *on_scalar_ev(B *b, const evt *e)
{
	dec d = {.k = b->k, .base = e->s};
	mh_buf_init(&d.out, 0);
	const unsigned char *r = b->src + e->s;
	size_t n = e->e - e->s;
	skind k;
	switch (e->enc) {
	case ENC_LIT: dec_literal(&d, r, n); k = (skind){SK_STRING, false, 0}; break;
	case ENC_BASIC: dec_basic(&d, r, n); k = (skind){SK_STRING, false, 0}; break;
	case ENC_MLLIT: dec_ml_literal(&d, r, n); k = (skind){SK_STRING, false, 0}; break;
	case ENC_MLBASIC: dec_ml_basic(&d, r, n); k = (skind){SK_STRING, false, 0}; break;
	default: k = decode_unquoted_scalar(&d, r, n); break;
	}
	tv_kind tk = k.kind == SK_STRING ? TV_STR : k.kind == SK_BOOL ? TV_BOOL : k.kind == SK_DATETIME ? TV_DATETIME
										       : k.kind == SK_FLOAT ? TV_FLOAT
													    : TV_INT;
	if (tk == TV_DATETIME && !b->k->set) {
		const char *m = datetime_check((const unsigned char *)(d.out.data ? d.out.data : ""), d.out.len);
		if (m)
			rep(b->k, m, nullptr, true, e->s, e->e);
	}
	tv *v = tv_new(tk, e->s, e->e);
	if (!v || mh_buf_failed(&d.out)) {
		b->oom = true;
		mh_buf_free(&d.out);
		tv_free(v);
		return nullptr;
	}
	v->b = k.b;
	v->radix = k.radix ? k.radix : 10;
	v->len = d.out.len;
	v->str = d.out.data ? mh_buf_steal(&d.out, nullptr) : strdup("");
	mh_buf_free(&d.out);
	if (!v->str) {
		b->oom = true;
		tv_free(v);
		return nullptr;
	}
	return v;
}

static tv *on_inline_table_ev(B *b, const evt *open);

static tv *on_array_ev(B *b, const evt *open)
{
	tv *a = tv_new(TV_ARRAY, open->s, open->e);
	if (!a) {
		b->oom = true;
		return nullptr;
	}
	size_t close_e = open->e;
	tv *cur = nullptr;
	const evt *e;
	while (!bad(b) && (e = bnext(b))) {
		close_e = e->e;
		int k = e->k;
		if (k == E_STO || k == E_ATO || k == E_ITC || k == E_KEY || k == E_KSEP || k == E_KVSEP || k == E_STC ||
		    k == E_ATC)
			break;
		if (k == E_ERR || k == E_WS || k == E_COMMENT || k == E_NL)
			continue;
		if (k == E_ITO || k == E_AO || k == E_SCALAR) {
			tv *v = k == E_ITO ? on_inline_table_ev(b, e) : k == E_AO ? on_array_ev(b, e) : on_scalar_ev(b, e);
			tv_free(cur);
			cur = v;
			continue;
		}
		if (k == E_VSEP || k == E_AC) {
			if (cur && !apush(b, a, cur))
				tv_free(cur);
			cur = nullptr;
			if (k == E_AC)
				break;
		}
	}
	tv_free(cur);
	a->e = close_e;
	return a;
}

/* descend_path de inline_table.rs */
static tv *descend_inline(B *b, tv *t, kpath *kp)
{
	for (size_t i = 0; i < kp->np && !bad(b); i++) {
		skey *key = &kp->path[i];
		long at = tfind(t, key->k, key->kl);
		if (at < 0) {
			tv *nt = tv_new(TV_TABLE, key->s, key->e);
			if (!nt) {
				b->oom = true;
				return nullptr;
			}
			nt->implicit = true;
			nt->dotted = true;
			nt->inl = true;
			skey cp = {strdup(key->k), key->kl, key->s, key->e};
			if (!cp.k || !tinsert(b, t, at, &cp, nt)) {
				free(cp.k);
				tv_free(nt);
				b->oom = true;
				return nullptr;
			}
			t = nt;
			continue;
		}
		tv *ex = t->ents[at].v;
		if (ex->kind == TV_TABLE) {
			if (!ex->implicit) {
				rep(b->k, "duplicate key", nullptr, true, key->s, key->e);
				return nullptr;
			}
			t = ex;
		} else {
			char m[96];
			snprintf(m, sizeof m, "cannot extend value of type %s with a dotted key", type_str(ex));
			rep(b->k, m, nullptr, true, key->s, key->e);
			return nullptr;
		}
	}
	return t;
}

static tv *on_inline_table_ev(B *b, const evt *open)
{
	tv *res = tv_new(TV_TABLE, open->s, open->e);
	if (!res) {
		b->oom = true;
		return nullptr;
	}
	res->inl = true;
	size_t close_e = open->e;
	kpath ck = {0};
	bool has_ck = false;
	tv *cv = nullptr;
	const evt *e;
	while (!bad(b) && (e = bnext(b))) {
		close_e = e->e;
		int k = e->k;
		if (k == E_STO || k == E_ATO || k == E_STC || k == E_AC || k == E_ATC || k == E_KSEP)
			break;
		if (k == E_ERR || k == E_WS || k == E_COMMENT || k == E_NL || k == E_KVSEP)
			continue;
		if (k == E_KEY) {
			kpath kp;
			on_key(b, e, &kp);
			if (kp.has_key) {
				if (has_ck)
					kpath_free(&ck);
				ck = kp;
				has_ck = true;
			} else {
				kpath_free(&kp);
			}
			continue;
		}
		if (k == E_ITO || k == E_AO || k == E_SCALAR) {
			tv *v = k == E_ITO ? on_inline_table_ev(b, e) : k == E_AO ? on_array_ev(b, e) : on_scalar_ev(b, e);
			tv_free(cv);
			cv = v;
			continue;
		}
		if (k == E_VSEP || k == E_ITC) {
			if (has_ck && cv && !bad(b)) {
				tv *t = descend_inline(b, res, &ck);
				if (t) {
					bool mixed = t->dotted == (ck.np == 0);
					if (mixed) {
						rep(b->k, "duplicate key", nullptr, true, ck.key.s, ck.key.e);
					} else {
						long at = tfind(t, ck.key.k, ck.key.kl);
						if (at >= 0) {
							rep(b->k, "duplicate key", nullptr, true, ck.key.s, ck.key.e);
						} else if (tinsert(b, t, at, &ck.key, cv)) {
							cv = nullptr;
						}
					}
				}
			}
			if (has_ck)
				kpath_free(&ck);
			has_ck = false;
			tv_free(cv);
			cv = nullptr;
			if (k == E_ITC)
				break;
		}
	}
	if (has_ck)
		kpath_free(&ck);
	tv_free(cv);
	res->e = close_e;
	return res;
}

static tv *b_value(B *b)
{
	const evt *e = bnext(b);
	if (e) {
		if (e->k == E_ITO)
			return on_inline_table_ev(b, e);
		if (e->k == E_AO)
			return on_array_ev(b, e);
		if (e->k == E_SCALAR)
			return on_scalar_ev(b, e);
	}
	tv *v = tv_new(TV_INT, 0, 0);
	if (v) {
		v->str = strdup("");
		v->radix = 10;
	}
	if (!v || !v->str)
		b->oom = true;
	return v;
}

/* descend_path de document.rs */
static tv *descend_doc(B *b, tv *t, kpath *kp, size_t np, bool dotted)
{
	for (size_t i = 0; i < np && !bad(b); i++) {
		skey *key = &kp->path[i];
		long at = tfind(t, key->k, key->kl);
		if (at < 0) {
			tv *nt = tv_new(TV_TABLE, key->s, key->e);
			if (!nt) {
				b->oom = true;
				return nullptr;
			}
			nt->implicit = true;
			nt->dotted = dotted;
			skey cp = {strdup(key->k), key->kl, key->s, key->e};
			if (!cp.k || !tinsert(b, t, at, &cp, nt)) {
				free(cp.k);
				tv_free(nt);
				b->oom = true;
				return nullptr;
			}
			t = nt;
			continue;
		}
		tv *ex = t->ents[at].v;
		if (ex->kind == TV_ARRAY) {
			if (!ex->aot) {
				rep(b->k, "cannot extend value of type array with a dotted key", nullptr, true, key->s, key->e);
				return nullptr;
			}
			tv *last = ex->items[ex->n - 1];
			if (last->kind != TV_TABLE) {
				char m[96];
				snprintf(m, sizeof m, "cannot extend value of type %s with a dotted key", type_str(last));
				rep(b->k, m, nullptr, true, key->s, key->e);
				return nullptr;
			}
			t = last;
		} else if (ex->kind == TV_TABLE) {
			if (ex->inl) {
				rep(b->k, "cannot extend value of type inline table with a dotted key", nullptr, true, key->s,
				    key->e);
				return nullptr;
			}
			if (dotted && ex->implicit)
				ex->dotted = true;
			if (dotted && !ex->implicit) {
				rep(b->k, "duplicate key", nullptr, true, key->s, key->e);
				return nullptr;
			}
			t = ex;
		} else {
			char m[96];
			snprintf(m, sizeof m, "cannot extend value of type %s with a dotted key", type_str(ex));
			rep(b->k, m, nullptr, true, key->s, key->e);
			return nullptr;
		}
	}
	return t;
}

typedef struct {
	kpath kp; /* chemin et clé (has_key) */
	size_t s, e;
	bool is_array;
} theader;

typedef struct {
	tv *root, *cur;
	theader hd;
	bool has_hd;
} dstate;

static void finish_table(B *b, dstate *st)
{
	tv *prev = st->cur;
	st->cur = nullptr;
	if (st->has_hd) {
		theader *h = &st->hd;
		st->has_hd = false;
		if (!h->kp.has_key || bad(b)) {
			tv_free(prev);
			kpath_free(&h->kp);
			return;
		}
		prev->s = h->s;
		prev->e = h->e;
		tv *parent = descend_doc(b, st->root, &h->kp, h->kp.np, false);
		if (!parent) {
			tv_free(prev);
			kpath_free(&h->kp);
			return;
		}
		long at = tfind(parent, h->kp.key.k, h->kp.key.kl);
		if (h->is_array) {
			tv *arr;
			if (at < 0) {
				arr = tv_new(TV_ARRAY, h->s, h->e);
				if (!arr) {
					b->oom = true;
					tv_free(prev);
					kpath_free(&h->kp);
					return;
				}
				arr->aot = true;
				skey ks = h->kp.key;
				h->kp.has_key = false;
				if (!tinsert(b, parent, at, &ks, arr)) {
					free(ks.k);
					tv_free(arr);
					tv_free(prev);
					kpath_free(&h->kp);
					return;
				}
			} else {
				arr = parent->ents[at].v;
			}
			if (arr->kind != TV_ARRAY || !arr->aot) {
				rep(b->k, "duplicate key", nullptr, true, h->kp.key.s, h->kp.key.e);
				tv_free(prev);
				kpath_free(&h->kp);
				return;
			}
			if (!apush(b, arr, prev))
				tv_free(prev);
		} else {
			if (at >= 0) {
				/* BTreeMap::insert : la clé reste, la valeur est remplacée */
				tv_free(parent->ents[at].v);
				parent->ents[at].v = prev;
			} else {
				skey ks = h->kp.key;
				h->kp.has_key = false;
				if (!tinsert(b, parent, at, &ks, prev)) {
					free(ks.k);
					tv_free(prev);
				}
			}
		}
		kpath_free(&h->kp);
	} else {
		tv_free(st->root);
		st->root = prev;
	}
}

static void start_table(B *b, dstate *st, theader *h)
{
	tv *ct = nullptr;
	if (!h->is_array && h->kp.has_key) {
		tv *parent = descend_doc(b, st->root, &h->kp, h->kp.np, false);
		if (parent) {
			long at = tfind(parent, h->kp.key.k, h->kp.key.kl);
			if (at >= 0) {
				tv_ent old = parent->ents[at];
				memmove(parent->ents + at, parent->ents + at + 1, (parent->ne - (size_t)at - 1) * sizeof *parent->ents);
				parent->ne--;
				if (old.v->kind == TV_TABLE && old.v->implicit && !old.v->dotted) {
					ct = old.v;
				} else {
					rep(b->k, "duplicate key", nullptr, true, h->kp.key.s, h->kp.key.e);
					if (old.v->kind == TV_TABLE)
						ct = old.v;
					else
						tv_free(old.v);
				}
				free(old.k);
			}
		}
	}
	if (!ct) {
		ct = tv_new(TV_TABLE, 0, 0);
		if (!ct)
			b->oom = true;
	}
	tv_free(st->cur);
	st->cur = ct;
	if (ct) {
		ct->implicit = false;
		ct->dotted = false;
	}
	st->hd = *h;
	st->has_hd = true;
}

static void on_table_ev(B *b, const evt *open, theader *h)
{
	*h = (theader){.s = open->s, .e = open->e, .is_array = open->k == E_ATO};
	bool have_path = false;
	const evt *e;
	while ((e = bnext(b))) {
		if (e->k == E_ATC || e->k == E_STC) {
			h->e = e->e;
			break;
		}
		if (e->k == E_KEY) {
			if (have_path)
				kpath_free(&h->kp);
			on_key(b, e, &h->kp);
			have_path = true;
		}
	}
}

static void capture_kv(B *b, dstate *st, kpath *kp, tv *v)
{
	bool dotted = kp->np > 0;
	tv *parent = descend_doc(b, st->cur, kp, kp->np, dotted);
	if (!parent) {
		tv_free(v);
		return;
	}
	if (dotted && !parent->implicit) {
		rep(b->k, "duplicate key", nullptr, true, kp->key.s, kp->key.e);
		tv_free(v);
		return;
	}
	long at = tfind(parent, kp->key.k, kp->key.kl);
	if (at >= 0) {
		rep(b->k, "duplicate key", nullptr, true, kp->key.s, kp->key.e);
		tv_free(v);
		return;
	}
	skey ks = kp->key;
	kp->has_key = false;
	if (!tinsert(b, parent, at, &ks, v)) {
		free(ks.k);
		tv_free(v);
	}
}

static tv *b_document(B *b)
{
	dstate st = {0};
	st.cur = tv_new(TV_TABLE, 0, 0);
	if (!st.cur) {
		b->oom = true;
		return nullptr;
	}
	const evt *e;
	while (!bad(b) && (e = bnext(b))) {
		int k = e->k;
		if (k == E_STO || k == E_ATO) {
			finish_table(b, &st);
			theader h;
			on_table_ev(b, e, &h);
			start_table(b, &st, &h);
			if (!st.cur)
				break;
		} else if (k == E_KEY) {
			kpath kp;
			on_key(b, e, &kp);
			if (!kp.has_key) {
				kpath_free(&kp);
				break;
			}
			const evt *nx = bnext(b);
			if (nx && nx->k == E_WS)
				nx = bnext(b);
			if (!nx || nx->k != E_KVSEP) {
				kpath_free(&kp);
				break;
			}
			const evt *f = bget(b, 0);
			if (f && f->k == E_WS)
				(void)bnext(b);
			tv *v = b_value(b);
			if (v && !bad(b))
				capture_kv(b, &st, &kp, v);
			else
				tv_free(v);
			kpath_free(&kp);
		}
	}
	if (!bad(b) && st.cur)
		finish_table(b, &st);
	else {
		tv_free(st.cur);
		if (st.has_hd)
			kpath_free(&st.hd.kp);
	}
	tv *root = st.root;
	if (root) {
		root->s = 0;
		root->e = 0;
	}
	return root;
}

int toml_parse(const char *src, size_t n, tv **root, toml_err *err)
{
	*root = nullptr;
	sink k = {.err = err};
	toks tk = {0};
	const unsigned char *s = (const unsigned char *)src;
	lex(s, n, &tk);
	if (tk.oom) {
		free(tk.t);
		rep(&k, "out of memory", nullptr, false, 0, 0);
		return -1;
	}
	P x = {.src = s, .n = n, .t = tk.t, .nt = tk.n, .k = &k};
	p_document(&x);
	p_eof(&x);
	free(tk.t);
	if (x.oom) {
		free(x.ev);
		rep(&k, "out of memory", nullptr, false, 0, 0);
		return -1;
	}
	if (k.set) {
		free(x.ev);
		return -1;
	}
	B b = {.src = s, .ev = x.ev, .nev = x.nev, .k = &k};
	tv *r = b_document(&b);
	free(x.ev);
	if (b.oom && !k.set)
		rep(&k, "out of memory", nullptr, false, 0, 0);
	if (k.set || !r) {
		tv_free(r);
		if (!k.set)
			rep(&k, "out of memory", nullptr, false, 0, 0);
		return -1;
	}
	*root = r;
	return 0;
}

/* ---------- Rendu de l'erreur ---------- */

static bool utf8_valid(const unsigned char *s, size_t n)
{
	size_t i = 0;
	while (i < n) {
		unsigned char c = s[i];
		size_t l;
		if (c < 0x80) {
			i++;
			continue;
		} else if (c >= 0xC2 && c <= 0xDF) {
			l = 2;
		} else if (c >= 0xE0 && c <= 0xEF) {
			l = 3;
		} else if (c >= 0xF0 && c <= 0xF4) {
			l = 4;
		} else {
			return false;
		}
		if (i + l > n)
			return false;
		for (size_t j = 1; j < l; j++)
			if ((s[i + j] & 0xC0) != 0x80)
				return false;
		i += l;
	}
	return true;
}

void toml_err_render(const char *src, size_t n, const toml_err *err, mh_buf *out)
{
	const unsigned char *in = (const unsigned char *)src;
	if (err->has_span) {
		size_t line, column;
		size_t index = err->s;
		if (n == 0) {
			line = 0;
			column = index;
		} else {
			size_t safe = index < n - 1 ? index : n - 1;
			size_t off = index - safe;
			size_t ls = 0;
			for (size_t i = safe; i > 0; i--)
				if (in[i - 1] == '\n') {
					ls = i;
					break;
				}
			line = 0;
			for (size_t i = 0; i < ls; i++)
				line += in[i] == '\n';
			if (utf8_valid(in + ls, safe + 1 - ls))
				column = mh_utf8_chars((const char *)in + ls, safe + 1 - ls) - 1;
			else
				column = safe - ls;
			column += off;
		}
		/* contenu de la ligne */
		size_t a = 0, l = 0;
		for (size_t i = 0; i < n && l < line; i++)
			if (in[i] == '\n') {
				l++;
				a = i + 1;
			}
		size_t z = a;
		while (z < n && in[z] != '\n')
			z++;
		size_t clen = z - a;
		size_t hl = err->e - err->s;
		size_t room = clen > column ? clen - column : 0;
		if (hl > room)
			hl = room;
		char num[32];
		int gutter = snprintf(num, sizeof num, "%zu", line + 1);
		mh_buf_putf(out, "TOML parse error at line %zu, column %zu\n", line + 1, column + 1);
		for (int i = 0; i <= gutter; i++)
			mh_buf_putc(out, ' ');
		mh_buf_puts(out, "|\n");
		mh_buf_putf(out, "%s | ", num);
		mh_buf_put(out, in + a, clen);
		mh_buf_putc(out, '\n');
		for (int i = 0; i <= gutter; i++)
			mh_buf_putc(out, ' ');
		mh_buf_putc(out, '|');
		for (size_t i = 0; i <= column; i++)
			mh_buf_putc(out, ' ');
		mh_buf_putc(out, '^');
		for (size_t i = 1; i < hl; i++)
			mh_buf_putc(out, '^');
		mh_buf_putc(out, '\n');
	}
	mh_buf_put(out, err->msg.data ? err->msg.data : "", err->msg.len);
	mh_buf_putc(out, '\n');
}

/* ---------- Nombres ---------- */

static int dval(unsigned char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'z')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'Z')
		return c - 'A' + 10;
	return 99;
}

/* from_str_radix : signe facultatif ; neg rendu ; magnitude dans *mag (u128) ; faux si le texte
 * est vide, a un chiffre invalide, ou dépasse u128. */
static bool parse_mag(const tv *v, bool *neg, tv_u128 *mag)
{
	const unsigned char *s = (const unsigned char *)v->str;
	size_t n = v->len, i = 0;
	*neg = false;
	if (n > 0 && (s[0] == '+' || s[0] == '-')) {
		*neg = s[0] == '-';
		i = 1;
		if (n == 1)
			return false;
	}
	if (i >= n)
		return false;
	tv_u128 m = 0;
	tv_u128 lim = ~(tv_u128)0;
	for (; i < n; i++) {
		int dv = dval(s[i]);
		if (dv < 0 || dv >= (int)v->radix)
			return false;
		uint64_t d64 = (uint64_t)dv, r64 = v->radix;
		tv_u128 d = d64, r = r64;
		if (m > (lim - d) / r)
			return false;
		m = m * r + d;
	}
	*mag = m;
	return true;
}

bool tv_int_i64(const tv *v, int64_t *out)
{
	bool neg;
	tv_u128 m;
	if (!parse_mag(v, &neg, &m))
		return false;
	if (neg) {
		if (m > (tv_u128)INT64_MAX + 1)
			return false;
		*out = m == (tv_u128)INT64_MAX + 1 ? INT64_MIN : -(int64_t)m;
	} else {
		if (m > INT64_MAX)
			return false;
		*out = (int64_t)m;
	}
	return true;
}

bool tv_int_u64(const tv *v, uint64_t *out)
{
	bool neg;
	tv_u128 m;
	if (!parse_mag(v, &neg, &m) || neg || m > UINT64_MAX)
		return false;
	*out = (uint64_t)m;
	return true;
}

bool tv_int_i128(const tv *v, tv_i128 *out)
{
	bool neg;
	tv_u128 m;
	if (!parse_mag(v, &neg, &m))
		return false;
	tv_u128 imax = ~(tv_u128)0 >> 1;
	if (neg) {
		if (m > imax + 1)
			return false;
		*out = m == imax + 1 ? (tv_i128)(-(tv_i128)imax - 1) : -(tv_i128)m;
	} else {
		if (m > imax)
			return false;
		*out = (tv_i128)m;
	}
	return true;
}

bool tv_int_u128(const tv *v, tv_u128 *out)
{
	bool neg;
	tv_u128 m;
	if (!parse_mag(v, &neg, &m) || neg)
		return false;
	*out = m;
	return true;
}

void tv_u128_display(tv_u128 v, mh_buf *out)
{
	char t[48];
	size_t i = sizeof t;
	do {
		t[--i] = (char)('0' + (int)(v % 10));
		v /= 10;
	} while (v);
	mh_buf_put(out, t + i, sizeof t - i);
}

void tv_i128_display(tv_i128 v, mh_buf *out)
{
	if (v < 0) {
		mh_buf_putc(out, '-');
		tv_u128_display((tv_u128)0 - (tv_u128)v, out);
	} else {
		tv_u128_display((tv_u128)v, out);
	}
}

bool tv_float_f64(const tv *v, double *out)
{
	/* f64::from_str : signe, « inf », « infinity », « nan » (sans casse), sinon décimal */
	const char *s = v->str;
	size_t n = v->len;
	char tmp[512];
	if (n == 0)
		return false;
	size_t i = (s[0] == '+' || s[0] == '-') ? 1 : 0;
	bool neg = s[0] == '-';
	size_t rl = n - i;
	if (rl == 3 && strncasecmp(s + i, "inf", 3) == 0) {
		*out = neg ? -INFINITY : INFINITY;
		return true;
	}
	if (rl == 8 && strncasecmp(s + i, "infinity", 8) == 0) {
		*out = neg ? -INFINITY : INFINITY;
		return true;
	}
	if (rl == 3 && strncasecmp(s + i, "nan", 3) == 0) {
		*out = neg ? -NAN : NAN;
		return true;
	}
	/* décimal : chiffres, point, exposant ; rien d'autre */
	bool dig = false;
	size_t j = i;
	while (j < n && s[j] >= '0' && s[j] <= '9') {
		j++;
		dig = true;
	}
	if (j < n && s[j] == '.') {
		j++;
		while (j < n && s[j] >= '0' && s[j] <= '9') {
			j++;
			dig = true;
		}
	}
	if (!dig)
		return false;
	if (j < n && (s[j] == 'e' || s[j] == 'E')) {
		j++;
		if (j < n && (s[j] == '+' || s[j] == '-'))
			j++;
		size_t ds = j;
		while (j < n && s[j] >= '0' && s[j] <= '9')
			j++;
		if (j == ds)
			return false;
	}
	if (j != n)
		return false;
	char *buf = n < sizeof tmp ? tmp : malloc(n + 1);
	if (!buf)
		return false;
	memcpy(buf, s, n);
	buf[n] = 0;
	double d = strtod(buf, nullptr);
	if (buf != tmp)
		free(buf);
	/* to_f64 : un résultat infini sans « inf » dans le texte est refusé */
	bool has_inf = false;
	for (size_t q = 0; q + 3 <= v->len; q++)
		if (memcmp(v->str + q, "inf", 3) == 0)
			has_inf = true;
	if (isinf(d) && !has_inf)
		return false;
	*out = d;
	return true;
}
