/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Rendu Markdown → HTML : portage en C de pulldown-cmark 0.12.2 (licence MIT, © Google, Raph Levien
 * et contributeurs), réduit à ce qu'emploie le hub Rust (crates/hub/src/api/help.rs) :
 * Parser::new_ext(md, Options::ENABLE_TABLES) puis html::push_html, sans la fonctionnalité simd.
 *
 * Copyright 2015 Google Inc. All rights reserved. Licence MIT : texte complet dans THIRD_PARTY.md.
 *
 * Organisation (celle de pulldown-cmark, fonction pour fonction, mêmes noms) :
 *   1. outils (vecteurs, UTF-8, classes de caractères) ;
 *   2. scanners.rs (balayages d'octets), LineStart ;
 *   3. tree.rs (arbre en tableau : fils, frère, épine des ancêtres) ;
 *   4. firstpass.rs (blocs, puis éléments en ligne « possibles » de chaque ligne) ;
 *   5. parse.rs (résolution des éléments en ligne, appelée paresseusement par l'itérateur
 *      d'événements : liens, images, code, HTML en ligne, emphase par l'algorithme des
 *      délimiteurs) ;
 *   6. html.rs et pulldown-cmark-escape (écriture et échappement).
 * Les extensions désactivées par le hub (notes, barré, listes de tâches, typographie, titres à
 * attributs, métadonnées, mathématiques, listes de définitions, alertes GFM) sont retirées : leurs
 * branches ne peuvent pas être prises avec ENABLE_TABLES seul.
 *
 * Mémoire : tout ce qu'alloue un rendu appartient à la structure `md` et est libéré à la fin
 * (md_free). Une allocation impossible ou au-delà de MH_MD_MEM_MAX abandonne le rendu par longjmp
 * vers mh_markdown_html, seule sortie (les fonctions internes n'ont donc pas de cas d'échec).
 * Aucune récursion : l'arbre est parcouru avec l'épine explicite, comme dans le Rust.
 *
 * Comportement « release » du Rust : les soustractions de positions de pulldown-cmark qui peuvent
 * passer sous zéro (cas pathologiques d'indentation par tabulations) tournent en arithmétique
 * modulaire comme un binaire Rust optimisé ; une lecture hors du texte qui ferait paniquer le Rust
 * est ici bornée (tranche vide).
 */
#include <setjmp.h>
#include <stdckdint.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "markdown.h"
#include "md_tables.h"
#include "text.h"

#include "mh_common.h"

#define NONE SIZE_MAX
/* pulldown-cmark : parse.rs, LINK_MAX_NESTED_PARENS ; firstpass.rs, MAX_AUTOCOMPLETED_CELLS */
#define LINK_MAX_NESTED_PARENS 32
#define MAX_AUTOCOMPLETED_CELLS ((size_t)1 << 18)

/* ===================================================================== 1. outils */

typedef size_t tix; /* TreeIndex ; 0 = None */

typedef struct {
	const char *p;
	size_t n;
} str;

static const str S_EMPTY = {"", 0};

enum body {
	/* éléments en ligne à résoudre */
	B_MAYBE_EMPH,
	B_MAYBE_CODE,
	B_MAYBE_HTML,
	B_MAYBE_LINK_OPEN,
	B_MAYBE_LINK_CLOSE,
	B_MAYBE_IMAGE,
	/* éléments en ligne résolus */
	B_EMPH,
	B_STRONG,
	B_CODE,
	B_LINK,
	B_IMAGE,
	B_INLINE_HTML,
	B_OWNED_INLINE_HTML,
	B_SYNTH_TEXT,
	B_SYNTH_CHAR,
	B_HTML,
	B_TEXT,
	B_SOFTBREAK,
	B_HARDBREAK,
	/* racine (valeur par défaut) puis blocs */
	B_ROOT,
	B_PARAGRAPH,
	B_RULE,
	B_HEADING,
	B_FENCED_CODE,
	B_INDENT_CODE,
	B_HTML_BLOCK,
	B_BLOCKQUOTE,
	B_LIST,
	B_LIST_ITEM,
	B_TABLE,
	B_TABLE_HEAD,
	B_TABLE_ROW,
	B_TABLE_CELL,
};

/* Item (parse.rs). Champs de ItemBody selon `body` :
 *   MAYBE_EMPH : a = longueur restante de la suite, f1 = peut ouvrir, f2 = peut fermer ;
 *   MAYBE_CODE : a = nombre d'accents graves, f1 = précédé d'une barre oblique inverse ;
 *   MAYBE_LINK_CLOSE : f1 = peut être une référence ; TEXT : f1 = échappé par « \ » ;
 *   HARDBREAK : f1 = barre oblique inverse ; CODE, SYNTH_TEXT, OWNED_INLINE_HTML,
 *   FENCED_CODE : a = indice de chaîne ; SYNTH_CHAR : a = caractère ; LINK, IMAGE : a = indice
 *   de lien ; HEADING : a = niveau ; LIST : f1 = serrée, ch = marqueur, num = premier numéro ;
 *   LIST_ITEM : a = indentation ; TABLE : a = indice d'alignements. */
typedef struct {
	size_t start, end;
	size_t a;
	uint64_t num;
	uint8_t body;
	uint8_t ch;
	bool f1, f2;
} item;

typedef struct {
	tix child, next;
	item it;
} node;

typedef struct {
	bool email;
	str url, title;
} link;

typedef struct {
	size_t off, n;
} align_ref;

typedef struct {
	str key; /* étiquette repliée (UniCase) */
	str dest;
	str title;
	bool has_title;
} refdef;

typedef struct {
	tix start;
	size_t count, run_length;
	uint8_t c;
	bool both;
} inline_el;

enum { LS_LINK, LS_IMAGE, LS_DISABLED };
typedef struct {
	tix node;
	int ty;
} link_el;

typedef struct {
	size_t count;
	tix *v;
	size_t head, n, cap;
} code_q;

typedef struct md {
	const uint8_t *t;
	size_t n;
	jmp_buf jb;
	size_t mem;
	/* arbre */
	node *nodes;
	size_t nn, ncap;
	tix *spine;
	size_t ns, scap;
	tix cur;
	/* premier passage */
	size_t begin_list_item; /* NONE = None */
	bool last_line_blank;
	/* allocations */
	str *cows;
	size_t ncows, cowcap;
	link *links;
	size_t nlinks, linkcap;
	uint8_t *aligns;
	size_t naligns, aligncap;
	align_ref *arefs;
	size_t narefs, arefcap;
	uint8_t *tmp_align;
	size_t ntmp_align, tmp_aligncap;
	refdef *defs;
	size_t ndefs, defcap;
	size_t *hash;
	size_t hashcap;
	char **owned;
	size_t nowned, ownedcap;
	/* passage en ligne */
	size_t link_ref_expansion_limit;
	inline_el *istack;
	size_t nistack, istackcap;
	size_t lower_bounds[9];
	link_el *lstack;
	size_t nlstack, lstackcap, disabled_ix;
	code_q *cq;
	size_t ncq, cqcap;
	bool cq_seen_first;
	size_t g_cdata, g_processing, g_declaration, g_comment;
} md;

#define NODE(x) (p->nodes[(x)])

[[noreturn]] static void fail(md *p)
{
	longjmp(p->jb, 1);
}

/* Agrandit un vecteur (*data, *cap éléments de `es` octets) pour `need` éléments. */
static void grow(md *p, void **data, size_t *cap, size_t es, size_t need)
{
	if (need <= *cap)
		return;
	size_t nc = *cap ? *cap : 16;
	while (nc < need)
		if (ckd_mul(&nc, nc, (size_t)2))
			fail(p);
	size_t bytes, old = *cap * es;
	if (ckd_mul(&bytes, nc, es) || bytes - old > MH_MD_MEM_MAX - p->mem)
		fail(p);
	void *d = realloc(*data, bytes);
	if (!d)
		fail(p);
	p->mem += bytes - old;
	*data = d;
	*cap = nc;
}

#define GROW(p, v, cnt, cap, need) grow((p), (void **)&(v), &(cap), sizeof *(v), (need))

/* Chaîne en construction (String du Rust), confiée à `owned` par sb_done. */
typedef struct {
	char *d;
	size_t n, cap;
} sbuf;

static void sb_put(md *p, sbuf *s, const void *d, size_t n)
{
	if (!n)
		return;
	size_t need;
	if (ckd_add(&need, s->n, n))
		fail(p);
	GROW(p, s->d, s->n, s->cap, need);
	memcpy(s->d + s->n, d, n);
	s->n += n;
}

static void sb_putc(md *p, sbuf *s, char c)
{
	sb_put(p, s, &c, 1);
}

static void sb_putstr(md *p, sbuf *s, str x)
{
	sb_put(p, s, x.p, x.n);
}

/* Le tampon passe à `md` (libéré par md_free) ; rend la chaîne. */
static str sb_done(md *p, sbuf *s)
{
	if (!s->d)
		return S_EMPTY;
	GROW(p, p->owned, p->nowned, p->ownedcap, p->nowned + 1);
	p->owned[p->nowned++] = s->d;
	str r = {s->d, s->n};
	s->d = nullptr;
	s->n = s->cap = 0;
	return r;
}

/* Abandon d'une chaîne en construction (chemin sans résultat). */
static void sb_drop(md *p, sbuf *s)
{
	if (s->d) {
		p->mem -= s->cap;
		free(s->d);
	}
	s->d = nullptr;
	s->n = s->cap = 0;
}

static str own_copy(md *p, const void *d, size_t n)
{
	sbuf s = {};
	sb_put(p, &s, d, n);
	return sb_done(p, &s);
}

static str tslice(const md *p, size_t a, size_t b)
{
	if (b > p->n)
		b = p->n;
	if (a >= b)
		return S_EMPTY;
	return (str){(const char *)p->t + a, b - a};
}

/* Décodage UTF-8 (Rust ne voit que de l'UTF-8 valide ; ici une séquence invalide compte pour un
 * octet U+FFFD, sans lecture hors bornes). */
static uint32_t dec_fwd(const uint8_t *s, size_t n, size_t *len)
{
	uint8_t c = s[0];
	size_t k;
	uint32_t v, min;
	if (c < 0x80) {
		*len = 1;
		return c;
	} else if (c >= 0xc2 && c < 0xe0) {
		k = 1;
		v = c & 0x1fu;
		min = 0x80;
	} else if (c >= 0xe0 && c < 0xf0) {
		k = 2;
		v = c & 0x0fu;
		min = 0x800;
	} else if (c >= 0xf0 && c < 0xf5) {
		k = 3;
		v = c & 0x07u;
		min = 0x10000;
	} else {
		*len = 1;
		return 0xfffd;
	}
	if (k >= n) {
		*len = 1;
		return 0xfffd;
	}
	for (size_t i = 1; i <= k; i++) {
		if ((s[i] & 0xc0) != 0x80) {
			*len = 1;
			return 0xfffd;
		}
		v = (v << 6) | (s[i] & 0x3fu);
	}
	if (v < min || v > 0x10ffff || (v >= 0xd800 && v < 0xe000)) {
		*len = 1;
		return 0xfffd;
	}
	*len = k + 1;
	return v;
}

/* Dernier caractère de s[0..n) (n > 0). */
static uint32_t dec_back(const uint8_t *s, size_t n)
{
	size_t b = n - 1;
	for (size_t k = 0; k < 3 && b > 0 && (s[b] & 0xc0) == 0x80; k++)
		b--;
	size_t len;
	uint32_t cp = dec_fwd(s + b, n - b, &len);
	if (b + len != n)
		return 0xfffd;
	return cp;
}

static size_t enc_utf8(uint32_t c, char out[4])
{
	if (c < 0x80) {
		out[0] = (char)c;
		return 1;
	}
	if (c < 0x800) {
		out[0] = (char)(0xc0 | (c >> 6));
		out[1] = (char)(0x80 | (c & 0x3f));
		return 2;
	}
	if (c < 0x10000) {
		out[0] = (char)(0xe0 | (c >> 12));
		out[1] = (char)(0x80 | ((c >> 6) & 0x3f));
		out[2] = (char)(0x80 | (c & 0x3f));
		return 3;
	}
	out[0] = (char)(0xf0 | (c >> 18));
	out[1] = (char)(0x80 | ((c >> 12) & 0x3f));
	out[2] = (char)(0x80 | ((c >> 6) & 0x3f));
	out[3] = (char)(0x80 | (c & 0x3f));
	return 4;
}

/* puncttable.rs */
static bool is_ascii_punctuation(uint8_t c)
{
	return c < 128 && (md_punct_ascii[c / 16] & (1u << (c & 15))) != 0;
}

static bool is_punctuation(uint32_t cp)
{
	if (cp < 128)
		return is_ascii_punctuation((uint8_t)cp);
	if (cp > 0x1FBCA)
		return false;
	uint16_t high = (uint16_t)(cp / 16);
	size_t lo = 0, hi = MD_N_PUNCT;
	while (lo < hi) {
		size_t mid = lo + (hi - lo) / 2;
		if (md_punct_tab[mid] < high)
			lo = mid + 1;
		else if (md_punct_tab[mid] > high)
			hi = mid;
		else
			return (md_punct_masks[mid] & (1u << (cp & 15))) != 0;
	}
	return false;
}

static bool is_ascii_whitespace(uint8_t c)
{
	return (c >= 0x09 && c <= 0x0d) || c == ' ';
}

static bool is_ascii_whitespace_no_nl(uint8_t c)
{
	return c == '\t' || c == 0x0b || c == 0x0c || c == ' ';
}

static bool is_ascii_alpha(uint8_t c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static bool is_digit(uint8_t c)
{
	return c >= '0' && c <= '9';
}

static bool is_ascii_alphanumeric(uint8_t c)
{
	return is_digit(c) || is_ascii_alpha(c);
}

/* ===================================================================== 2. scanners.rs */

static size_t scan_ch(const uint8_t *d, size_t n, uint8_t c)
{
	return n && d[0] == c ? 1 : 0;
}

static size_t scan_ch_repeat(const uint8_t *d, size_t n, uint8_t c)
{
	size_t i = 0;
	while (i < n && d[i] == c)
		i++;
	return i;
}

static size_t scan_rev_ch(const uint8_t *d, size_t n, uint8_t c)
{
	size_t i = 0;
	while (i < n && d[n - 1 - i] == c)
		i++;
	return i;
}

static size_t scan_whitespace_no_nl(const uint8_t *d, size_t n)
{
	size_t i = 0;
	while (i < n && is_ascii_whitespace_no_nl(d[i]))
		i++;
	return i;
}

static size_t scan_rev_ws_no_nl(const uint8_t *d, size_t n)
{
	size_t i = 0;
	while (i < n && is_ascii_whitespace_no_nl(d[n - 1 - i]))
		i++;
	return i;
}

static size_t scan_eol(const uint8_t *d, size_t n)
{
	if (!n)
		return 0;
	if (d[0] == '\n')
		return 1;
	if (d[0] == '\r')
		return n > 1 && d[1] == '\n' ? 2 : 1;
	return NONE;
}

static size_t scan_blank_line(const uint8_t *d, size_t n)
{
	size_t i = scan_whitespace_no_nl(d, n);
	size_t e = scan_eol(d + i, n - i);
	return e == NONE ? NONE : i + e;
}

static size_t scan_nextline(const uint8_t *d, size_t n)
{
	const uint8_t *x = n ? memchr(d, '\n', n) : nullptr;
	return x ? (size_t)(x - d) + 1 : n;
}

static size_t scan_closing_code_fence(const uint8_t *d, size_t n, uint8_t fc, size_t nfc)
{
	if (!n)
		return 0;
	size_t i = scan_ch_repeat(d, n, fc);
	if (i < nfc)
		return NONE;
	i += scan_ch_repeat(d + i, n - i, ' ');
	return scan_eol(d + i, n - i) == NONE ? NONE : i;
}

/* calc_indent : rend les espaces, *offset l'indice (sémantique exacte du Rust). */
static size_t calc_indent(const uint8_t *d, size_t n, size_t max, size_t *offset)
{
	size_t spaces = 0, off = 0;
	for (size_t i = 0; i < n; i++) {
		off = i;
		if (d[i] == ' ') {
			spaces++;
			if (spaces == max)
				break;
		} else if (d[i] == '\t') {
			size_t ns = spaces + 4 - (spaces & 3);
			if (ns > max)
				break;
			spaces = ns;
		} else {
			break;
		}
	}
	*offset = off;
	return spaces;
}

/* scan_hrule : vrai (Ok) ou faux (Err), *out = la valeur. */
static bool scan_hrule(const uint8_t *d, size_t n, size_t *out)
{
	*out = 0;
	if (n < 3)
		return false;
	uint8_t c = d[0];
	if (!(c == '*' || c == '-' || c == '_'))
		return false;
	size_t cnt = 0, i = 0;
	while (i < n) {
		uint8_t x = d[i];
		if (x == '\n' || x == '\r') {
			size_t e = scan_eol(d + i, n - i);
			i += e == NONE ? 0 : e;
			break;
		} else if (x == c) {
			cnt++;
		} else if (x != ' ' && x != '\t') {
			*out = i;
			return false;
		}
		i++;
	}
	*out = i;
	return cnt >= 3;
}

/* Niveau 1 à 6, ou 0. */
static unsigned scan_atx_heading(const uint8_t *d, size_t n)
{
	size_t level = scan_ch_repeat(d, n, '#');
	if (level >= n || is_ascii_whitespace(d[level]))
		return level >= 1 && level <= 6 ? (unsigned)level : 0;
	return 0;
}

static size_t scan_setext_heading(const uint8_t *d, size_t n, unsigned *level)
{
	if (!n)
		return NONE;
	uint8_t c = d[0];
	if (c == '=')
		*level = 1;
	else if (c == '-')
		*level = 2;
	else
		return NONE;
	size_t i = 1 + scan_ch_repeat(d + 1, n - 1, c);
	size_t b = scan_blank_line(d + i, n - i);
	return b == NONE ? NONE : i + b;
}

enum { AL_NONE, AL_LEFT, AL_CENTER, AL_RIGHT };

/* scan_table_head : octets lus (0 : pas une ligne de séparation) ; alignements dans tmp_align. */
static size_t scan_table_head(md *p, const uint8_t *d, size_t n)
{
	p->ntmp_align = 0;
	size_t i;
	size_t spaces = calc_indent(d, n, 4, &i);
	if (spaces > 3 || i == n)
		return 0;
	uint8_t active = AL_NONE;
	bool start_col = true, found_pipe = false, found_hyphen = false, found_hyphen_in_col = false;
	if (d[i] == '|') {
		i++;
		found_pipe = true;
	}
	size_t from = i;
	for (size_t k = from; k < n; k++) {
		size_t e = scan_eol(d + i, n - i);
		if (e != NONE) {
			i += e;
			break;
		}
		switch (d[k]) {
		case ' ':
			break;
		case ':':
			if (start_col && active == AL_NONE)
				active = AL_LEFT;
			else if (!start_col && active == AL_LEFT)
				active = AL_CENTER;
			else if (!start_col && active == AL_NONE)
				active = AL_RIGHT;
			start_col = false;
			break;
		case '-':
			start_col = false;
			found_hyphen = true;
			found_hyphen_in_col = true;
			break;
		case '|':
			start_col = true;
			found_pipe = true;
			GROW(p, p->tmp_align, p->ntmp_align, p->tmp_aligncap, p->ntmp_align + 1);
			p->tmp_align[p->ntmp_align++] = active;
			active = AL_NONE;
			if (!found_hyphen_in_col) {
				p->ntmp_align = 0;
				return 0;
			}
			found_hyphen_in_col = false;
			break;
		default:
			p->ntmp_align = 0;
			return 0;
		}
		i++;
	}
	if (!start_col) {
		GROW(p, p->tmp_align, p->ntmp_align, p->tmp_aligncap, p->ntmp_align + 1);
		p->tmp_align[p->ntmp_align++] = active;
	}
	if (!found_pipe || !found_hyphen) {
		p->ntmp_align = 0;
		return 0;
	}
	return i;
}

static size_t scan_code_fence(const uint8_t *d, size_t n, uint8_t *ch)
{
	if (!n)
		return NONE;
	uint8_t c = d[0];
	if (!(c == '`' || c == '~'))
		return NONE;
	size_t i = 1 + scan_ch_repeat(d + 1, n - 1, c);
	if (i < 3)
		return NONE;
	if (c == '`') {
		size_t nl = scan_nextline(d + i, n - i);
		if (memchr(d + i, '`', nl))
			return NONE;
	}
	*ch = c;
	return i;
}

static size_t scan_blockquote_start(const uint8_t *d, size_t n)
{
	if (n && d[0] == '>')
		return n > 1 && d[1] == ' ' ? 2 : 1;
	return NONE;
}

/* parse_decimal : valeur, *count chiffres lus (arrêt avant débordement de usize). */
static size_t parse_decimal(const uint8_t *d, size_t n, size_t limit, size_t *count)
{
	size_t acc = 0, cnt = 0;
	for (size_t i = 0; i < n && i < limit && is_digit(d[i]); i++) {
		size_t v;
		if (ckd_mul(&v, acc, (size_t)10) || ckd_add(&v, v, (size_t)(d[i] - '0')))
			break;
		acc = v;
		cnt++;
	}
	*count = cnt;
	return acc;
}

static size_t parse_hex(const uint8_t *d, size_t n, size_t limit, size_t *count)
{
	size_t acc = 0, cnt = 0;
	for (size_t i = 0; i < n && i < limit; i++) {
		uint8_t c = d[i];
		size_t digit;
		if (is_digit(c)) {
			digit = (size_t)(c - '0');
		} else {
			c |= 0x20;
			if (c >= 'a' && c <= 'f')
				digit = (size_t)(c - 'a' + 10);
			else
				break;
		}
		size_t v;
		if (ckd_mul(&v, acc, (size_t)16) || ckd_add(&v, v, digit))
			break;
		acc = v;
		cnt++;
	}
	*count = cnt;
	return acc;
}

/* scan_listitem : (octets, marqueur, numéro) ; faux si ce n'est pas un élément de liste. */
static bool scan_listitem(const uint8_t *d, size_t n, size_t *len, uint8_t *delim, size_t *index)
{
	if (!n)
		return false;
	uint8_t c = d[0];
	size_t w, start = 0;
	if (c == '-' || c == '+' || c == '*') {
		w = 1;
	} else if (is_digit(c)) {
		size_t l;
		start = parse_decimal(d, n, 9, &l);
		if (l >= n)
			return false;
		c = d[l];
		if (!(c == '.' || c == ')'))
			return false;
		w = l + 1;
	} else {
		return false;
	}
	size_t postn;
	size_t postindent = calc_indent(d + w, n - w, 5, &postn);
	if (postindent == 0) {
		if (scan_eol(d + w, n - w) == NONE)
			return false;
		postindent++;
	} else if (postindent > 4) {
		postn = 1;
		postindent = 1;
	}
	if (scan_blank_line(d + w, n - w) != NONE) {
		postn = 0;
		postindent = 1;
	}
	(void)postindent;
	*len = w + postn;
	*delim = c;
	*index = start;
	return true;
}

static int ent_cmp(const char *name, const uint8_t *k, size_t kn)
{
	size_t nl = strlen(name);
	int r = memcmp(name, k, nl < kn ? nl : kn);
	if (r)
		return r;
	return nl < kn ? -1 : nl > kn ? 1 : 0;
}

static const char *get_entity(const uint8_t *k, size_t kn)
{
	size_t lo = 0, hi = MD_N_ENTITIES;
	while (lo < hi) {
		size_t mid = lo + (hi - lo) / 2;
		int r = ent_cmp(md_entities[mid].name, k, kn);
		if (r < 0)
			lo = mid + 1;
		else if (r > 0)
			hi = mid;
		else
			return md_entities[mid].value;
	}
	return nullptr;
}

/* scan_entity : octets lus (0 : pas une entité) ; la valeur dans *val (tampon de 4 octets
 * `tmp` pour une entité numérique). */
static size_t scan_entity(const uint8_t *d, size_t n, str *val, char tmp[4])
{
	size_t end = 1;
	if (end < n && d[end] == '#') {
		end++;
		size_t cnt, cp;
		if (end < n && (d[end] | 0x20) == 'x') {
			end++;
			cp = parse_hex(d + end, n - end, 6, &cnt);
		} else {
			cp = parse_decimal(d + end, n - end, 7, &cnt);
		}
		end += cnt;
		if (cnt == 0 || !scan_ch(d + end, n - end, ';'))
			return 0;
		uint32_t c = (cp == 0 || cp > 0x10ffff || (cp >= 0xd800 && cp < 0xe000)) ? 0xfffd
											  : (uint32_t)cp;
		val->n = enc_utf8(c, tmp);
		val->p = tmp;
		return end + 1;
	}
	while (end < n && is_ascii_alphanumeric(d[end]))
		end++;
	if (scan_ch(d + end, n - end, ';')) {
		const char *v = get_entity(d + 1, end - 1);
		if (v) {
			val->p = v;
			val->n = strlen(v);
			return end + 1;
		}
	}
	return 0;
}

/* scan_link_dest sur data[0..dn) à partir de start : octets lus (NONE : échec), *dest. */
static size_t scan_link_dest(const uint8_t *data, size_t dn, size_t start, size_t max_next, str *dest)
{
	const uint8_t *b = data + start;
	size_t n = dn - start;
	size_t i = scan_ch(b, n, '<');
	if (i) {
		while (i < n) {
			uint8_t c = b[i];
			if (c == '\n' || c == '\r' || c == '<')
				return NONE;
			if (c == '>') {
				*dest = (str){(const char *)data + start + 1, i - 1};
				return i + 1;
			}
			if (c == '\\' && i + 1 < n && is_ascii_punctuation(b[i + 1]))
				i++;
			i++;
		}
		return NONE;
	}
	size_t nest = 0;
	while (i < n) {
		uint8_t c = b[i];
		if (c <= 0x20)
			break;
		if (c == '(') {
			if (nest > max_next)
				return NONE;
			nest++;
		} else if (c == ')') {
			if (nest == 0)
				break;
			nest--;
		} else if (c == '\\' && i + 1 < n && is_ascii_punctuation(b[i + 1])) {
			i++;
		}
		i++;
	}
	if (nest != 0)
		return NONE;
	*dest = (str){(const char *)b, i};
	return i;
}

/* ---- LineStart */

typedef struct {
	const uint8_t *b;
	size_t n, ix, tab_start, spaces_remaining, min_hrule_offset;
} line_start;

static line_start ls_new(const uint8_t *b, size_t n)
{
	return (line_start){b, n, 0, 0, 0, 0};
}

static size_t ls_scan_space_inner(line_start *ls, size_t n_space)
{
	size_t from_rem = ls->spaces_remaining < n_space ? ls->spaces_remaining : n_space;
	ls->spaces_remaining -= from_rem;
	n_space -= from_rem;
	while (n_space > 0 && ls->ix < ls->n) {
		uint8_t c = ls->b[ls->ix];
		if (c == ' ') {
			ls->ix++;
			n_space--;
		} else if (c == '\t') {
			size_t spaces = 4 - (ls->ix - ls->tab_start) % 4;
			ls->ix++;
			ls->tab_start = ls->ix;
			size_t k = spaces < n_space ? spaces : n_space;
			n_space -= k;
			ls->spaces_remaining = spaces - k;
		} else {
			break;
		}
	}
	return n_space;
}

static bool ls_scan_space(line_start *ls, size_t n)
{
	return ls_scan_space_inner(ls, n) == 0;
}

static size_t ls_scan_space_upto(line_start *ls, size_t n)
{
	return n - ls_scan_space_inner(ls, n);
}

static void ls_scan_all_space(line_start *ls)
{
	ls->spaces_remaining = 0;
	while (ls->ix < ls->n && (ls->b[ls->ix] == ' ' || ls->b[ls->ix] == '\t'))
		ls->ix++;
}

static bool ls_is_at_eol(const line_start *ls)
{
	return ls->ix >= ls->n || ls->b[ls->ix] == '\r' || ls->b[ls->ix] == '\n';
}

static bool ls_scan_ch(line_start *ls, uint8_t c)
{
	if (ls->ix < ls->n && ls->b[ls->ix] == c) {
		ls->ix++;
		return true;
	}
	return false;
}

static bool ls_scan_blockquote_marker(line_start *ls)
{
	if (ls_scan_ch(ls, '>')) {
		(void)ls_scan_space(ls, 1);
		return true;
	}
	return false;
}

static void ls_finish_list_marker(line_start *ls, size_t *indent)
{
	line_start save = *ls;
	if (scan_blank_line(ls->b + ls->ix, ls->n - ls->ix) != NONE)
		return;
	size_t post = ls_scan_space_upto(ls, 4);
	if (post < 4)
		*indent += post;
	else
		*ls = save;
}

static bool ls_scan_list_marker_with_indent(line_start *ls, size_t indent, uint8_t *ch, uint64_t *index,
					    size_t *out_indent)
{
	line_start save = *ls;
	if (ls->ix < ls->n) {
		uint8_t c = ls->b[ls->ix];
		if (c == '-' || c == '+' || c == '*') {
			if (ls->ix >= ls->min_hrule_offset) {
				size_t mo;
				if (!scan_hrule(ls->b + ls->ix, ls->n - ls->ix, &mo)) {
					ls->min_hrule_offset = mo;
				} else {
					*ls = save;
					return false;
				}
			}
			ls->ix++;
			if (ls_scan_space(ls, 1) || ls_is_at_eol(ls)) {
				*ch = c;
				*index = 0;
				*out_indent = indent + 2;
				ls_finish_list_marker(ls, out_indent);
				return true;
			}
		} else if (is_digit(c)) {
			size_t sx = ls->ix, j = ls->ix + 1;
			uint64_t val = (uint64_t)(c - '0');
			while (j < ls->n && j - sx < 10) {
				uint8_t d = ls->b[j];
				j++;
				if (is_digit(d)) {
					val = val * 10 + (uint64_t)(d - '0');
				} else if (d == ')' || d == '.') {
					ls->ix = j;
					if (ls_scan_space(ls, 1) || ls_is_at_eol(ls)) {
						*ch = d;
						*index = val;
						*out_indent = indent + 1 + j - sx;
						ls_finish_list_marker(ls, out_indent);
						return true;
					}
					break;
				} else {
					break;
				}
			}
		}
	}
	*ls = save;
	return false;
}

/* ---- HTML (scanners.rs) */

static const char *const HTML_TAGS[62] = {
	"address", "article", "aside", "base", "basefont", "blockquote", "body", "caption", "center",
	"col", "colgroup", "dd", "details", "dialog", "dir", "div", "dl", "dt", "fieldset",
	"figcaption", "figure", "footer", "form", "frame", "frameset", "h1", "h2", "h3", "h4", "h5",
	"h6", "head", "header", "hr", "html", "iframe", "legend", "li", "link", "main", "menu",
	"menuitem", "nav", "noframes", "ol", "optgroup", "option", "p", "param", "search", "section",
	"summary", "table", "tbody", "td", "tfoot", "th", "thead", "title", "tr", "track", "ul",
};

static bool is_html_tag(const uint8_t *tag, size_t n)
{
	for (size_t k = 0; k < 62; k++) {
		const char *t = HTML_TAGS[k];
		size_t tl = strlen(t);
		if (tl != n)
			continue;
		size_t i = 0;
		while (i < n && (uint8_t)t[i] == (tag[i] | 0x20))
			i++;
		if (i == n)
			return true;
	}
	return false;
}

static bool starts_html_block_type_6(const uint8_t *d, size_t n)
{
	size_t i = scan_ch(d, n, '/');
	const uint8_t *t = d + i;
	size_t tn = n - i;
	size_t k = 0;
	while (k < tn && is_ascii_alphanumeric(t[k]))
		k++;
	if (!is_html_tag(t, k))
		return false;
	t += k;
	tn -= k;
	return tn == 0 || t[0] == ' ' || t[0] == '\t' || t[0] == '\r' || t[0] == '\n' || t[0] == '>' ||
	       (tn >= 2 && t[0] == '/' && t[1] == '>');
}

static bool ieq(const uint8_t *a, const char *b, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		uint8_t x = a[i], y = (uint8_t)b[i];
		if (x >= 'A' && x <= 'Z')
			x = (uint8_t)(x + 32);
		if (y >= 'A' && y <= 'Z')
			y = (uint8_t)(y + 32);
		if (x != y)
			return false;
	}
	return true;
}

static const char *get_html_end_tag(const uint8_t *d, size_t n)
{
	static const char *const beg[4] = {"pre", "style", "script", "textarea"};
	static const char *const endt[4] = {"</pre>", "</style>", "</script>", "</textarea>"};
	for (size_t k = 0; k < 4; k++) {
		size_t tl = strlen(beg[k]);
		if (n < tl)
			break;
		if (!ieq(d, beg[k], tl))
			continue;
		if (n == tl)
			return endt[k];
		uint8_t s = d[tl];
		if (is_ascii_whitespace(s) || s == '>')
			return endt[k];
	}
	if (n >= 3 && !memcmp(d, "!--", 3))
		return "-->";
	if (n >= 1 && d[0] == '?')
		return "?>";
	if (n >= 8 && !memcmp(d, "![CDATA[", 8))
		return "]]>";
	if (n > 1 && d[0] == '!' && is_ascii_alpha(d[1]))
		return ">";
	return nullptr;
}

static size_t scan_containers(md *p, line_start *ls);

/* Gestionnaire de fin de ligne du HTML en ligne (parse.rs, scan_inline_html) : préfixes de
 * conteneurs ; `p` nul : pas de gestionnaire (bloc HTML de type 7). */
static size_t nl_handler(md *p, const uint8_t *d, size_t n)
{
	line_start ls = ls_new(d, n);
	(void)scan_containers(p, &ls);
	return ls.ix;
}

static size_t scan_ws_with_handler(md *p, const uint8_t *d, size_t n, size_t i, sbuf *buf, size_t *bix,
				   bool use_buf)
{
	while (i < n) {
		if (!is_ascii_whitespace(d[i]))
			return i;
		size_t e = scan_eol(d + i, n - i);
		if (e != NONE) {
			if (!p)
				return NONE;
			i += e;
			size_t sk = nl_handler(p, d + i, n - i);
			if (use_buf && sk > 0) {
				sb_put(p, buf, d + *bix, i - *bix);
				*bix = i + sk;
			}
			i += sk;
		} else {
			i++;
		}
	}
	return i;
}

static size_t scan_attribute_value(md *p, const uint8_t *d, size_t n, size_t i, sbuf *buf, size_t *bix)
{
	if (i >= n)
		return NONE;
	uint8_t c = d[i];
	if (c == '"' || c == '\'') {
		i++;
		while (i < n) {
			if (d[i] == c)
				return i + 1;
			size_t e = scan_eol(d + i, n - i);
			if (e != NONE) {
				if (!p)
					return NONE;
				i += e;
				size_t sk = nl_handler(p, d + i, n - i);
				if (sk > 0) {
					sb_put(p, buf, d + *bix, i - *bix);
					*bix = i + sk;
				}
				i += sk;
			} else {
				i++;
			}
		}
		return NONE;
	}
	if (c == ' ' || c == '=' || c == '>' || c == '<' || c == '`' || c == '\n' || c == '\r')
		return NONE;
	while (i < n) {
		uint8_t x = d[i];
		if (x == '\'' || x == '"' || x == ' ' || x == '=' || x == '>' || x == '<' || x == '`' ||
		    x == '\n' || x == '\r')
			break;
		i++;
	}
	return i;
}

static size_t scan_attribute(md *p, const uint8_t *d, size_t n, size_t ix, sbuf *buf, size_t *bix)
{
	if (ix >= n)
		return NONE;
	uint8_t c = d[ix];
	if (!(is_ascii_alpha(c) || c == '_' || c == ':'))
		return NONE;
	ix++;
	while (ix < n && (is_ascii_alphanumeric(d[ix]) || d[ix] == '_' || d[ix] == '.' || d[ix] == ':' ||
			  d[ix] == '-'))
		ix++;
	size_t after = ix;
	ix = scan_ws_with_handler(p, d, n, ix, buf, bix, false);
	if (ix == NONE)
		return NONE;
	if (scan_ch(d + ix, n - ix, '=')) {
		ix = scan_ws_with_handler(p, d, n, after, buf, bix, true);
		if (ix == NONE)
			return NONE;
		ix++;
		ix = scan_ws_with_handler(p, d, n, ix, buf, bix, true);
		if (ix == NONE)
			return NONE;
		return scan_attribute_value(p, d, n, ix, buf, bix);
	}
	return after;
}

/* scan_html_block_inner : octets lus (NONE : échec) ; *span reçoit le texte sans les préfixes de
 * conteneurs quand une fin de ligne en a sauté (sinon vide). `p` nul : sans gestionnaire. */
static size_t scan_html_block_inner(md *p, const uint8_t *d, size_t n, str *span)
{
	sbuf buf = {};
	size_t last = 0;
	*span = S_EMPTY;
	if (n < 1)
		return NONE;
	size_t ctb = scan_ch(d + 1, n - 1, '/');
	size_t l = 0;
	while (1 + ctb + l < n && is_ascii_alpha(d[1 + ctb + l]))
		l++;
	if (l == 0)
		return NONE;
	size_t i = 1 + ctb + l;
	while (i < n && (d[i] == '-' || is_ascii_alphanumeric(d[i])))
		i++;
	if (ctb == 0) {
		for (;;) {
			size_t old_i = i;
			for (;;) {
				i += scan_whitespace_no_nl(d + i, n - i);
				size_t e = scan_eol(d + i, n - i);
				if (e == NONE)
					break;
				if (e == 0 || !p)
					goto none;
				i += e;
				size_t sk = nl_handler(p, d + i, n - i);
				if (sk > 0) {
					sb_put(p, &buf, d + last, i - last);
					i += sk;
					last = i;
				}
			}
			if (i < n && (d[i] == '/' || d[i] == '>'))
				break;
			if (old_i == i)
				goto none;
			i = scan_attribute(p, d, n, i, &buf, &last);
			if (i == NONE)
				goto none;
		}
	}
	i += scan_whitespace_no_nl(d + i, n - i);
	if (ctb == 0)
		i += scan_ch(d + i, n - i, '/');
	if (!scan_ch(d + i, n - i, '>'))
		goto none;
	i++;
	if (buf.n) {
		sb_put(p, &buf, d + last, i - last);
		*span = sb_done(p, &buf);
	} else {
		sb_drop(p, &buf);
	}
	return i;
none:
	if (p)
		sb_drop(p, &buf);
	return NONE;
}

static bool scan_html_type_7(const uint8_t *d, size_t n)
{
	str span;
	size_t i = scan_html_block_inner(nullptr, d, n, &span);
	if (i == NONE)
		return false;
	return scan_blank_line(d + i, n - i) != NONE;
}

/* scan_autolink sur t[0..tn) : fin (NONE : échec), *uri, *email. */
static size_t scan_uri(const uint8_t *t, size_t tn, size_t s, str *uri)
{
	const uint8_t *b = t + s;
	size_t n = tn - s;
	if (!n || !is_ascii_alpha(b[0]))
		return NONE;
	size_t i = 1;
	while (i < n) {
		uint8_t c = b[i];
		i++;
		if (is_ascii_alphanumeric(c) || c == '.' || c == '-' || c == '+')
			continue;
		if (c == ':')
			break;
		return NONE;
	}
	if (!(i >= 3 && i <= 33))
		return NONE;
	while (i < n) {
		uint8_t c = b[i];
		if (c == '>') {
			*uri = (str){(const char *)b, i};
			return s + i + 1;
		}
		if (c <= ' ' || c == '<')
			return NONE;
		i++;
	}
	return NONE;
}

static size_t scan_email(const uint8_t *t, size_t tn, size_t s, str *uri)
{
	const uint8_t *b = t + s;
	size_t n = tn - s;
	size_t i = 0;
	bool at = false;
	while (i < n) {
		uint8_t c = b[i];
		i++;
		if (is_ascii_alphanumeric(c) || (c && strchr(".!#$%&'*+/=?^_`{|}~-", c)))
			continue;
		if (c == '@' && i > 1) {
			at = true;
			break;
		}
		return NONE;
	}
	(void)at;
	for (;;) {
		size_t ls = i;
		bool fresh = true;
		while (i < n) {
			uint8_t c = b[i];
			if (is_ascii_alphanumeric(c)) {
			} else if (c == '-') {
				if (fresh)
					return NONE;
			} else {
				break;
			}
			fresh = false;
			i++;
		}
		if (i == ls || i - ls > 63 || b[i - 1] == '-')
			return NONE;
		if (!scan_ch(b + i, n - i, '.'))
			break;
		i++;
	}
	if (!scan_ch(b + i, n - i, '>'))
		return NONE;
	*uri = (str){(const char *)b, i};
	return s + i + 1;
}

static size_t scan_autolink(const uint8_t *t, size_t tn, size_t s, str *uri, bool *email)
{
	size_t r = scan_uri(t, tn, s, uri);
	if (r != NONE) {
		*email = false;
		return r;
	}
	r = scan_email(t, tn, s, uri);
	*email = true;
	return r;
}

static size_t scan_inline_html_comment(md *p, const uint8_t *b, size_t n, size_t ix)
{
	if (ix >= n)
		return NONE;
	uint8_t c = b[ix];
	ix++;
	if (c == '-' && ix > p->g_comment) {
		if (ix >= n || b[ix] != '-')
			return NONE;
		ix--;
		for (;;) {
			const uint8_t *x = ix < n ? memchr(b + ix, '-', n - ix) : nullptr;
			if (!x)
				break;
			ix = (size_t)(x - b) + 1;
			p->g_comment = ix;
			if (scan_ch(b + ix, n - ix, '-') && scan_ch(b + ix + 1, n - ix - 1, '>'))
				return ix + 2;
		}
		return NONE;
	}
	if (c == '[' && n - ix >= 6 && !memcmp(b + ix, "CDATA[", 6) && ix > p->g_cdata) {
		ix += 6;
		const uint8_t *x = ix < n ? memchr(b + ix, ']', n - ix) : nullptr;
		ix = x ? (size_t)(x - b) : n;
		size_t cb = scan_ch_repeat(b + ix, n - ix, ']');
		ix += cb;
		if (cb == 0 || !scan_ch(b + ix, n - ix, '>')) {
			p->g_cdata = ix;
			return NONE;
		}
		return ix + 1;
	}
	if (is_ascii_alpha(c) && ix > p->g_declaration) {
		const uint8_t *x = ix < n ? memchr(b + ix, '>', n - ix) : nullptr;
		ix = x ? (size_t)(x - b) : n;
		if (!scan_ch(b + ix, n - ix, '>')) {
			p->g_declaration = ix;
			return NONE;
		}
		return ix + 1;
	}
	return NONE;
}

static size_t scan_inline_html_processing(md *p, const uint8_t *b, size_t n, size_t ix)
{
	if (ix <= p->g_processing)
		return NONE;
	for (;;) {
		const uint8_t *x = ix < n ? memchr(b + ix, '?', n - ix) : nullptr;
		if (!x)
			break;
		ix = (size_t)(x - b) + 1;
		if (scan_ch(b + ix, n - ix, '>'))
			return ix + 1;
	}
	p->g_processing = ix;
	return NONE;
}

/* unescape (scanners.rs) */
static str unescape(md *p, str in, bool in_table)
{
	const uint8_t *b = (const uint8_t *)in.p;
	size_t n = in.n, mark = 0, i = 0;
	sbuf r = {};
	while (i < n) {
		uint8_t c = b[i];
		if (c == '\\' && in_table && i + 2 < n && b[i + 1] == '\\' && b[i + 2] == '|') {
			sb_put(p, &r, b + mark, i - mark);
			mark = i + 2;
			i += 3;
		} else if (c == '\\' && i + 1 < n && is_ascii_punctuation(b[i + 1])) {
			sb_put(p, &r, b + mark, i - mark);
			mark = i + 1;
			i += 2;
		} else if (c == '&') {
			str v;
			char tmp[4];
			size_t en = scan_entity(b + i, n - i, &v, tmp);
			if (en) {
				sb_put(p, &r, b + mark, i - mark);
				sb_putstr(p, &r, v);
				i += en;
				mark = i;
			} else {
				i++;
			}
		} else if (c == '\r') {
			sb_put(p, &r, b + mark, i - mark);
			i++;
			mark = i;
		} else {
			i++;
		}
	}
	if (mark == 0) {
		sb_drop(p, &r);
		return in;
	}
	sb_put(p, &r, b + mark, n - mark);
	if (!r.d)
		return S_EMPTY;
	return sb_done(p, &r);
}

/* ===================================================================== 3. tree.rs */

static tix create_node(md *p, item it)
{
	GROW(p, p->nodes, p->nn, p->ncap, p->nn + 1);
	p->nodes[p->nn] = (node){0, 0, it};
	return p->nn++;
}

static tix tree_append(md *p, item it)
{
	tix ix = create_node(p, it);
	if (p->cur)
		NODE(p->cur).next = ix;
	else if (p->ns)
		NODE(p->spine[p->ns - 1]).child = ix;
	p->cur = ix;
	return ix;
}

static tix tree_push(md *p)
{
	tix c = p->cur;
	GROW(p, p->spine, p->ns, p->scap, p->ns + 1);
	p->spine[p->ns++] = c;
	p->cur = NODE(c).child;
	return c;
}

static tix tree_pop(md *p)
{
	if (!p->ns)
		return 0;
	tix ix = p->spine[--p->ns];
	p->cur = ix;
	return ix;
}

static void tree_remove_node(md *p)
{
	if (!p->ns)
		return;
	tix ix = p->spine[--p->ns];
	p->cur = ix;
	if (p->nn > 1)
		p->nn--;
	NODE(ix).child = 0;
}

static tix peek_up(const md *p)
{
	return p->ns ? p->spine[p->ns - 1] : 0;
}

static tix peek_grandparent(const md *p)
{
	return p->ns >= 2 ? p->spine[p->ns - 2] : 0;
}

static void tree_append_text(md *p, size_t start, size_t end, bool bs)
{
	if (end > start) {
		if (p->cur && NODE(p->cur).it.body == B_TEXT && NODE(p->cur).it.end == start) {
			NODE(p->cur).it.end = end;
			return;
		}
		(void)tree_append(p, (item){.start = start, .end = end, .body = B_TEXT, .f1 = bs});
	}
}

static bool is_inline(uint8_t b)
{
	return b < B_ROOT;
}

static bool is_maybe_inline(uint8_t b)
{
	return b <= B_MAYBE_IMAGE;
}

static bool is_block(uint8_t b)
{
	return !is_inline(b);
}

static bool is_in_table(const md *p)
{
	for (size_t k = p->ns; k-- > 0;) {
		uint8_t b = NODE(p->spine[k]).it.body;
		if (b == B_TABLE)
			return true;
		if (!(is_inline(b) || b == B_TABLE_HEAD || b == B_TABLE_ROW || b == B_TABLE_CELL))
			return false;
	}
	return false;
}

/* parse.rs, scan_containers */
static size_t scan_containers(md *p, line_start *ls)
{
	size_t i = 0;
	for (size_t k = 0; k < p->ns; k++) {
		const item *it = &NODE(p->spine[k]).it;
		if (it->body == B_BLOCKQUOTE) {
			line_start save = *ls;
			(void)ls_scan_space(ls, 3);
			if (!ls_scan_blockquote_marker(ls)) {
				*ls = save;
				break;
			}
		} else if (it->body == B_LIST_ITEM) {
			line_start save = *ls;
			if (!ls_scan_space(ls, it->a) && !ls_is_at_eol(ls)) {
				*ls = save;
				break;
			}
		}
		i++;
	}
	return i;
}

/* ===================================================================== allocations */

static size_t allocate_cow(md *p, str s)
{
	GROW(p, p->cows, p->ncows, p->cowcap, p->ncows + 1);
	p->cows[p->ncows] = s;
	return p->ncows++;
}

static size_t allocate_link(md *p, bool email, str url, str title)
{
	GROW(p, p->links, p->nlinks, p->linkcap, p->nlinks + 1);
	p->links[p->nlinks] = (link){email, url, title};
	return p->nlinks++;
}

static size_t allocate_alignment(md *p)
{
	GROW(p, p->aligns, p->naligns, p->aligncap, p->naligns + p->ntmp_align);
	if (p->ntmp_align)
		memcpy(p->aligns + p->naligns, p->tmp_align, p->ntmp_align);
	GROW(p, p->arefs, p->narefs, p->arefcap, p->narefs + 1);
	p->arefs[p->narefs] = (align_ref){p->naligns, p->ntmp_align};
	p->naligns += p->ntmp_align;
	return p->narefs++;
}

/* Repliement de casse d'UniCase (unicase 2.10) : la clé de comparaison des étiquettes. */
static str fold_label(md *p, str s)
{
	sbuf b = {};
	const uint8_t *d = (const uint8_t *)s.p;
	size_t i = 0;
	while (i < s.n) {
		size_t len;
		uint32_t cp = dec_fwd(d + i, s.n - i, &len);
		char tmp[4];
		if (cp < 0x80) {
			uint8_t c = (uint8_t)cp;
			if (c >= 'A' && c <= 'Z')
				c = (uint8_t)(c + 32);
			sb_putc(p, &b, (char)c);
		} else {
			size_t lo = 0, hi = MD_N_FOLD;
			bool found = false;
			while (lo < hi) {
				size_t mid = lo + (hi - lo) / 2;
				if (md_fold[mid][0] < cp) {
					lo = mid + 1;
				} else if (md_fold[mid][0] > cp) {
					hi = mid;
				} else {
					for (size_t k = 1; k < 4 && md_fold[mid][k]; k++)
						sb_put(p, &b, tmp, enc_utf8(md_fold[mid][k], tmp));
					found = true;
					break;
				}
			}
			if (!found) {
				if (cp == 0xfffd && len == 1)
					sb_put(p, &b, d + i, 1); /* octet invalide : gardé tel quel */
				else
					sb_put(p, &b, tmp, enc_utf8(cp, tmp));
			}
		}
		i += len;
	}
	return sb_done(p, &b);
}

static uint64_t hash_str(str s)
{
	uint64_t h = 1469598103934665603u;
	for (size_t i = 0; i < s.n; i++) {
		h ^= (uint8_t)s.p[i];
		h *= 1099511628211u;
	}
	return h;
}

static const refdef *refdef_get(md *p, str folded)
{
	if (!p->hashcap)
		return nullptr;
	size_t m = p->hashcap - 1;
	for (size_t h = (size_t)hash_str(folded) & m;; h = (h + 1) & m) {
		size_t v = p->hash[h];
		if (v == 0)
			return nullptr;
		const refdef *d = &p->defs[v - 1];
		if (d->key.n == folded.n && !memcmp(d->key.p, folded.p, folded.n))
			return d;
	}
}

/* refdefs.entry(label).or_insert(def) */
static void refdef_insert(md *p, str label, str dest, str title, bool has_title)
{
	str key = fold_label(p, label);
	if (refdef_get(p, key))
		return;
	if ((p->ndefs + 1) * 2 > p->hashcap) {
		size_t nc = p->hashcap ? p->hashcap * 2 : 64, bytes;
		if (ckd_mul(&bytes, nc, sizeof(size_t)) || bytes > MH_MD_MEM_MAX - p->mem)
			fail(p);
		size_t *nh = calloc(nc, sizeof(size_t));
		if (!nh)
			fail(p);
		p->mem += bytes;
		for (size_t k = 0; k < p->ndefs; k++) {
			size_t h = (size_t)hash_str(p->defs[k].key) & (nc - 1);
			while (nh[h])
				h = (h + 1) & (nc - 1);
			nh[h] = k + 1;
		}
		if (p->hash)
			p->mem -= p->hashcap * sizeof(size_t);
		free(p->hash);
		p->hash = nh;
		p->hashcap = nc;
	}
	GROW(p, p->defs, p->ndefs, p->defcap, p->ndefs + 1);
	p->defs[p->ndefs] = (refdef){key, dest, title, has_title};
	size_t h = (size_t)hash_str(key) & (p->hashcap - 1);
	while (p->hash[h])
		h = (h + 1) & (p->hashcap - 1);
	p->hash[h] = ++p->ndefs;
}

/* ===================================================================== linklabel.rs */

enum { LB_NONE, LB_CONTAINERS, LB_REFDEF };

static bool fp_scan_paragraph_interrupt(md *p, const uint8_t *d, size_t n, bool cc);

/* Gestionnaire de saut de ligne de scan_link_label_rest : octets à sauter, ou NONE (échec). */
static size_t label_lb(md *p, int kind, const uint8_t *d, size_t n)
{
	if (kind == LB_NONE)
		return NONE;
	line_start ls = ls_new(d, n);
	if (kind == LB_CONTAINERS) {
		(void)scan_containers(p, &ls);
		return ls.ix;
	}
	bool cc = scan_containers(p, &ls) == p->ns;
	if (ls_scan_space(&ls, 4))
		return ls.ix;
	size_t bs = ls.ix;
	unsigned lvl;
	if (fp_scan_paragraph_interrupt(p, d + bs, n - bs, cc) ||
	    (cc && scan_setext_heading(d + bs, n - bs, &lvl) != NONE))
		return NONE;
	return bs;
}

static bool is_label_trim(uint8_t c)
{
	return c == ' ' || c == '\r' || c == '\n' || c == '\t';
}

/* scan_link_label_rest sur t[0..n) : octets lus (NONE : échec), *label. */
static size_t scan_link_label_rest(md *p, const uint8_t *t, size_t n, int lb, bool in_table, str *label)
{
	size_t ix = 0, codepoints = 0, mark = 0;
	bool only_ws = true;
	sbuf lab = {};
	for (;;) {
		if (codepoints >= 1000 || ix >= n)
			goto none;
		uint8_t c = t[ix];
		if (c == '[')
			goto none;
		if (c == ']')
			break;
		if (c == '|' && in_table && ix != 0 && t[ix - 1] == '\\') {
			sb_put(p, &lab, t + mark, ix - 1 - mark);
			sb_putc(p, &lab, '|');
			ix++;
			only_ws = false;
			mark = ix;
		} else if (c == '\\' && in_table && ix + 1 < n && t[ix + 1] == '|') {
			sb_put(p, &lab, t + mark, ix - mark);
			sb_putc(p, &lab, '|');
			ix += 2;
			codepoints++;
			only_ws = false;
			mark = ix;
		} else if (c == '\\' && (ix + 1 >= n || is_ascii_punctuation(t[ix + 1]))) {
			if (ix + 1 >= n)
				goto none;
			ix += 2;
			codepoints += 2;
			only_ws = false;
		} else if (is_ascii_whitespace(c)) {
			size_t ws = 0, lbs = 0, wstart = ix;
			while (ix < n && is_ascii_whitespace(t[ix])) {
				size_t e = scan_eol(t + ix, n - ix);
				if (e != NONE) {
					lbs++;
					if (lbs > 1)
						goto none;
					ix += e;
					size_t sk = label_lb(p, lb, t + ix, n - ix);
					if (sk == NONE)
						goto none;
					ix += sk;
					ws += 2;
				} else {
					ws += t[ix] == ' ' ? 1 : 2;
					ix++;
				}
			}
			if (ws > 1) {
				sb_put(p, &lab, t + mark, wstart - mark);
				sb_putc(p, &lab, ' ');
				mark = ix;
				codepoints += ix - wstart;
			} else {
				codepoints++;
			}
		} else {
			only_ws = false;
			ix++;
			if (c & 0x80)
				codepoints++;
		}
	}
	if (only_ws)
		goto none;
	if (mark == 0) {
		size_t a = 0, z = ix;
		while (a < z && is_label_trim(t[a]))
			a++;
		while (z > a && is_label_trim(t[z - 1]))
			z--;
		sb_drop(p, &lab);
		*label = (str){(const char *)t + a, z - a};
	} else {
		sb_put(p, &lab, t + mark, ix - mark);
		size_t a = 0, z = lab.n;
		while (z > 0 && is_label_trim((uint8_t)lab.d[z - 1]))
			z--;
		while (a < z && is_label_trim((uint8_t)lab.d[a]))
			a++;
		str s = sb_done(p, &lab);
		*label = (str){s.p + a, z - a};
	}
	return ix + 1;
none:
	sb_drop(p, &lab);
	return NONE;
}

/* ===================================================================== 4. firstpass.rs */

enum { TM_SCAN, TM_ACTIVE, TM_DISABLED };

static const bool LUT[256] = {
	['\n'] = true, ['\r'] = true, ['*'] = true, ['_'] = true, ['&'] = true, ['\\'] = true,
	['['] = true,  [']'] = true,  ['<'] = true, ['!'] = true, ['`'] = true, ['|'] = true,
};

static void surgerize_tight_list(md *p, tix list_ix)
{
	tix li = NODE(list_ix).child;
	while (li) {
		tix first = NODE(li).child;
		if (first) {
			if (NODE(first).it.body == B_PARAGRAPH)
				NODE(li).child = NODE(first).child;
			tix lc = first, repoint_prev = 0;
			while (lc) {
				tix repoint;
				if (NODE(lc).it.body == B_PARAGRAPH) {
					tix cf = NODE(lc).child;
					if (cf) {
						if (repoint_prev)
							NODE(repoint_prev).next = cf;
						tix last = cf;
						while (NODE(last).next)
							last = NODE(last).next;
						repoint = last;
					} else {
						repoint = lc;
					}
				} else {
					repoint = lc;
				}
				repoint_prev = repoint;
				NODE(repoint).next = NODE(lc).next;
				lc = NODE(lc).next;
			}
		}
		li = NODE(li).next;
	}
}

static void fp_pop(md *p, size_t ix)
{
	tix c = tree_pop(p);
	if (!c)
		return;
	NODE(c).it.end = ix;
	if (NODE(c).it.body == B_LIST && NODE(c).it.f1) {
		surgerize_tight_list(p, c);
		p->begin_list_item = NONE;
	}
}

static void fp_finish_empty_list_item(md *p)
{
	if (p->begin_list_item != NONE && p->last_line_blank) {
		tix up = peek_up(p);
		if (up && NODE(up).it.body == B_LIST_ITEM)
			fp_pop(p, p->begin_list_item);
	}
	p->begin_list_item = NONE;
}

static void fp_finish_list(md *p, size_t ix)
{
	fp_finish_empty_list_item(p);
	tix up = peek_up(p);
	if (up && NODE(up).it.body == B_LIST)
		fp_pop(p, ix);
	if (p->last_line_blank) {
		tix gp = peek_grandparent(p);
		if (gp && NODE(gp).it.body == B_LIST)
			NODE(gp).it.f1 = false;
		p->last_line_blank = false;
	}
}

static void fp_continue_list(md *p, size_t start, uint8_t ch, uint64_t index)
{
	fp_finish_empty_list_item(p);
	tix up = peek_up(p);
	if (up) {
		if (NODE(up).it.body == B_LIST && NODE(up).it.ch == ch) {
			if (p->last_line_blank) {
				NODE(up).it.f1 = false;
				p->last_line_blank = false;
			}
			return;
		}
		fp_finish_list(p, start);
	}
	(void)tree_append(p, (item){.start = start, .body = B_LIST, .f1 = true, .ch = ch, .num = index});
	(void)tree_push(p);
	p->last_line_blank = false;
}

static bool scan_paragraph_interrupt_no_table(md *p, const uint8_t *d, size_t n, bool cc)
{
	size_t x;
	uint8_t ch;
	if (scan_eol(d, n) != NONE || scan_hrule(d, n, &x) || scan_atx_heading(d, n) ||
	    scan_code_fence(d, n, &ch) != NONE || scan_blockquote_start(d, n) != NONE)
		return true;
	size_t ix, index;
	uint8_t delim;
	if (scan_listitem(d, n, &ix, &delim, &index)) {
		if (!cc || is_in_table(p) ||
		    ((delim == '*' || delim == '-' || delim == '+' || index == 1) &&
		     scan_blank_line(d + ix, n - ix) == NONE))
			return true;
	}
	return n && d[0] == '<' && (get_html_end_tag(d + 1, n - 1) || starts_html_block_type_6(d + 1, n - 1));
}

static size_t count_header_cols(const uint8_t *b, size_t n, size_t pipes, size_t start, size_t last_pipe_ix)
{
	start += scan_whitespace_no_nl(b + start, n - start);
	if (start < n && b[start] == '|')
		pipes--;
	size_t a = last_pipe_ix + 1 <= n ? last_pipe_ix + 1 : n;
	if (scan_blank_line(b + a, n - a) != NONE)
		return pipes;
	return pipes + 1;
}

static bool fp_scan_paragraph_interrupt(md *p, const uint8_t *d, size_t n, bool cc)
{
	if (scan_paragraph_interrupt_no_table(p, d, n, cc))
		return true;
	if (!n || d[0] != '|')
		return false;
	size_t pipes = 0, next_line_ix = 0, last_pipe = 0;
	bool bsesc = false;
	for (size_t i = 0; i < n; i++) {
		uint8_t c = d[i];
		if (c == '\\') {
			bsesc = true;
			continue;
		}
		if (c == '|' && !bsesc) {
			pipes++;
			last_pipe = i;
		} else if (c == '\r' || c == '\n') {
			next_line_ix = i + scan_eol(d + i, n - i);
			break;
		}
		bsesc = false;
	}
	if (next_line_ix == 0)
		return false;
	line_start ls = ls_new(d + next_line_ix, n - next_line_ix);
	if (scan_containers(p, &ls) != p->ns)
		return false;
	size_t thi = next_line_ix + ls.ix;
	size_t thb = scan_table_head(p, d + thi, n - thi);
	if (thb == 0)
		return false;
	return p->ntmp_align == count_header_cols(d, n, pipes, 0, last_pipe);
}

static bool delim_run_can_open(md *p, size_t start, size_t ix, size_t run_len, int mode)
{
	const uint8_t *t = p->t;
	size_t after = ix + run_len, len;
	if (after >= p->n)
		return false;
	uint32_t next = dec_fwd(t + after, p->n - after, &len);
	if (mh_uni_space(next))
		return false;
	if (ix == start)
		return true;
	if (mode == TM_ACTIVE) {
		if (t[ix - 1] == '|' && !(ix - start >= 2 && t[ix - 2] == '\\'))
			return true;
		if (next == '|')
			return false;
	}
	if (t[ix] == '*' && !is_punctuation(next))
		return true;
	uint32_t prev = dec_back(t + start, ix - start);
	return mh_uni_space(prev) || is_punctuation(prev);
}

static bool delim_run_can_close(md *p, size_t start, size_t ix, size_t run_len, int mode)
{
	const uint8_t *t = p->t;
	if (ix == start)
		return false;
	uint32_t prev = dec_back(t + start, ix - start);
	if (mh_uni_space(prev))
		return false;
	size_t after = ix + run_len, len;
	if (after >= p->n)
		return true;
	uint32_t next = dec_fwd(t + after, p->n - after, &len);
	if (mode == TM_ACTIVE) {
		if (t[ix - 1] == '|' && !(ix - start >= 2 && t[ix - 2] == '\\'))
			return false;
		if (next == '|')
			return true;
	}
	if (t[ix] == '*' && !is_punctuation(prev))
		return true;
	return mh_uni_space(next) || is_punctuation(next);
}

/* parse_line : indice après la ligne ; *brk reçoit l'élément de coupure (*has_brk). */
static size_t fp_parse_line(md *p, size_t start, int mode, item *brk, bool *has_brk)
{
	const uint8_t *b = p->t;
	size_t blen = p->n;
	size_t pipes = 0, last_pipe_ix = start, begin_text = start;
	bool bse = false;
	*has_brk = false;
	size_t ix = start, final_ix;
	while (ix < blen) {
		uint8_t c = b[ix];
		if (!LUT[c]) {
			ix++;
			continue;
		}
		size_t skip = 0;
		switch (c) {
		case '\n':
		case '\r': {
			if (mode == TM_ACTIVE) {
				final_ix = ix;
				goto no_brk;
			}
			size_t i = ix;
			size_t eol = scan_eol(b + ix, blen - ix);
			size_t end_ix = ix + eol;
			size_t tb = scan_rev_ch(b, ix, '\\');
			if (tb % 2 == 1 && end_ix < blen) {
				i -= 1;
				tree_append_text(p, begin_text, i, bse);
				*brk = (item){.start = i, .end = end_ix, .body = B_HARDBREAK, .f1 = true};
				*has_brk = true;
				return end_ix;
			}
			if (mode == TM_SCAN && pipes > 0) {
				size_t nli = ix + eol;
				line_start ls = ls_new(b + nli, blen - nli);
				if (scan_containers(p, &ls) == p->ns) {
					size_t thi = nli + ls.ix;
					size_t thb = scan_table_head(p, b + thi, blen - thi);
					if (thb > 0) {
						size_t hc = count_header_cols(b, blen, pipes, start, last_pipe_ix);
						if (p->ntmp_align == hc) {
							size_t ai = allocate_alignment(p);
							*brk = (item){.start = i, .end = thi + thb, .body = B_TABLE, .a = ai};
							*has_brk = true;
							return thi + thb;
						}
					}
				}
			}
			size_t tw = scan_rev_ws_no_nl(b, ix);
			if (tw >= 2) {
				i -= tw;
				tree_append_text(p, begin_text, i, bse);
				*brk = (item){.start = i, .end = end_ix, .body = B_HARDBREAK, .f1 = false};
				*has_brk = true;
				return end_ix;
			}
			tree_append_text(p, begin_text, ix - tw, bse);
			*brk = (item){.start = i, .end = end_ix, .body = B_SOFTBREAK};
			*has_brk = true;
			return end_ix;
		}
		case '\\':
			if (ix + 1 < blen && is_ascii_punctuation(b[ix + 1])) {
				tree_append_text(p, begin_text, ix, bse);
				if (b[ix + 1] == '`') {
					size_t count = 1 + scan_ch_repeat(b + ix + 2, blen - ix - 2, '`');
					(void)tree_append(p, (item){.start = ix + 1, .end = ix + count + 1,
								    .body = B_MAYBE_CODE, .a = count, .f1 = true});
					begin_text = ix + 1 + count;
					bse = false;
					skip = count;
				} else if (b[ix + 1] == '|' && mode == TM_ACTIVE) {
					begin_text = ix + 1;
					bse = false;
					skip = 1;
				} else if (ix + 2 < blen && b[ix + 1] == '\\' && b[ix + 2] == '|' && mode == TM_ACTIVE) {
					begin_text = ix + 2;
					bse = true;
					skip = 2;
				} else {
					begin_text = ix + 1;
					bse = true;
					skip = 1;
				}
			}
			break;
		case '*':
		case '_': {
			size_t count = 1 + scan_ch_repeat(b + ix + 1, blen - ix - 1, c);
			bool co = delim_run_can_open(p, start, ix, count, mode);
			bool cl = delim_run_can_close(p, start, ix, count, mode);
			if (co || cl) {
				tree_append_text(p, begin_text, ix, bse);
				bse = false;
				for (size_t k = 0; k < count; k++)
					(void)tree_append(p, (item){.start = ix + k, .end = ix + k + 1,
								    .body = B_MAYBE_EMPH, .a = count - k, .f1 = co,
								    .f2 = cl});
				begin_text = ix + count;
			}
			skip = count - 1;
			break;
		}
		case '`': {
			tree_append_text(p, begin_text, ix, bse);
			bse = false;
			size_t count = 1 + scan_ch_repeat(b + ix + 1, blen - ix - 1, '`');
			(void)tree_append(p, (item){.start = ix, .end = ix + count, .body = B_MAYBE_CODE, .a = count});
			begin_text = ix + count;
			skip = count - 1;
			break;
		}
		case '<':
			if (ix + 1 < blen && b[ix + 1] == '\\')
				break;
			tree_append_text(p, begin_text, ix, bse);
			bse = false;
			(void)tree_append(p, (item){.start = ix, .end = ix + 1, .body = B_MAYBE_HTML});
			begin_text = ix + 1;
			break;
		case '!':
			if (ix + 1 < blen && b[ix + 1] == '[') {
				tree_append_text(p, begin_text, ix, bse);
				bse = false;
				(void)tree_append(p, (item){.start = ix, .end = ix + 2, .body = B_MAYBE_IMAGE});
				begin_text = ix + 2;
				skip = 1;
			}
			break;
		case '[':
			tree_append_text(p, begin_text, ix, bse);
			bse = false;
			(void)tree_append(p, (item){.start = ix, .end = ix + 1, .body = B_MAYBE_LINK_OPEN});
			begin_text = ix + 1;
			break;
		case ']':
			tree_append_text(p, begin_text, ix, bse);
			bse = false;
			(void)tree_append(p, (item){.start = ix, .end = ix + 1, .body = B_MAYBE_LINK_CLOSE, .f1 = true});
			begin_text = ix + 1;
			break;
		case '&': {
			str v;
			char tmp[4];
			size_t en = scan_entity(b + ix, blen - ix, &v, tmp);
			if (en) {
				tree_append_text(p, begin_text, ix, bse);
				bse = false;
				str val = v.p == tmp ? own_copy(p, tmp, v.n) : v;
				size_t cw = allocate_cow(p, val);
				(void)tree_append(p, (item){.start = ix, .end = ix + en, .body = B_SYNTH_TEXT, .a = cw});
				begin_text = ix + en;
				skip = en - 1;
			}
			break;
		}
		case '|':
			if (ix != 0 && b[ix - 1] == '\\') {
			} else if (mode == TM_ACTIVE) {
				final_ix = ix;
				goto no_brk;
			} else {
				last_pipe_ix = ix;
				pipes++;
			}
			break;
		default:
			break;
		}
		ix += skip + 1;
	}
	final_ix = ix > blen ? blen : ix;
no_brk:;
	size_t tw = begin_text < final_ix ? scan_rev_ws_no_nl(b + begin_text, final_ix - begin_text) : 0;
	tree_append_text(p, begin_text, final_ix - tw, bse);
	return final_ix;
}

static void append_code_text(md *p, size_t rs, size_t start, size_t end)
{
	if (rs > 0) {
		size_t cw = allocate_cow(p, (str){"   ", rs});
		(void)tree_append(p, (item){.start = start, .end = start, .body = B_SYNTH_TEXT, .a = cw});
	}
	if (end >= 2 && p->t[end - 2] == '\r') {
		tree_append_text(p, start, end - 2, false);
		tree_append_text(p, end - 1, end, false);
	} else {
		tree_append_text(p, start, end, false);
	}
}

static void append_html_line(md *p, size_t rs, size_t start, size_t end)
{
	if (rs > 0) {
		size_t cw = allocate_cow(p, (str){"   ", rs});
		(void)tree_append(p, (item){.start = start, .end = start, .body = B_SYNTH_TEXT, .a = cw});
	}
	if (end >= 2 && p->t[end - 2] == '\r') {
		(void)tree_append(p, (item){.start = start, .end = end - 2, .body = B_HTML});
		(void)tree_append(p, (item){.start = end - 1, .end = end, .body = B_HTML});
	} else {
		(void)tree_append(p, (item){.start = start, .end = end, .body = B_HTML});
	}
}

static bool contains(const uint8_t *h, size_t hn, const char *needle)
{
	size_t nl = strlen(needle);
	if (nl > hn)
		return false;
	for (size_t i = 0; i + nl <= hn; i++)
		if (h[i] == (uint8_t)needle[0] && !memcmp(h + i, needle, nl))
			return true;
	return false;
}

static size_t fp_parse_html_block_type_1_to_5(md *p, size_t start_ix, const char *end_tag, size_t rs, size_t indent)
{
	(void)tree_append(p, (item){.start = start_ix, .body = B_HTML_BLOCK});
	(void)tree_push(p);
	const uint8_t *b = p->t;
	size_t ix = start_ix, end_ix;
	for (;;) {
		size_t lsi = ix;
		ix += scan_nextline(b + ix, p->n - ix);
		append_html_line(p, rs > indent ? rs : indent, lsi, ix);
		line_start ls = ls_new(b + ix, p->n - ix);
		size_t nc = scan_containers(p, &ls);
		if (nc < p->ns) {
			end_ix = ix;
			break;
		}
		if (contains(b + lsi, ix - lsi, end_tag)) {
			end_ix = ix;
			break;
		}
		size_t nl = ix + ls.ix;
		if (nl == p->n) {
			end_ix = nl;
			break;
		}
		ix = nl;
		rs = ls.spaces_remaining;
		indent = 0;
	}
	fp_pop(p, end_ix);
	return ix;
}

static size_t fp_parse_html_block_type_6_or_7(md *p, size_t start_ix, size_t rs, size_t indent)
{
	(void)tree_append(p, (item){.start = start_ix, .body = B_HTML_BLOCK});
	(void)tree_push(p);
	const uint8_t *b = p->t;
	size_t ix = start_ix, end_ix;
	for (;;) {
		size_t lsi = ix;
		ix += scan_nextline(b + ix, p->n - ix);
		append_html_line(p, rs > indent ? rs : indent, lsi, ix);
		line_start ls = ls_new(b + ix, p->n - ix);
		size_t nc = scan_containers(p, &ls);
		if (nc < p->ns || ls_is_at_eol(&ls)) {
			end_ix = ix;
			break;
		}
		size_t nl = ix + ls.ix;
		if (nl == p->n || scan_blank_line(b + nl, p->n - nl) != NONE) {
			end_ix = nl;
			break;
		}
		ix = nl;
		rs = ls.spaces_remaining;
		indent = 0;
	}
	fp_pop(p, end_ix);
	return ix;
}

static size_t fp_parse_indented_code_block(md *p, size_t start_ix, size_t rs)
{
	(void)tree_append(p, (item){.start = start_ix, .body = B_INDENT_CODE});
	(void)tree_push(p);
	const uint8_t *b = p->t;
	tix lnc = 0;
	size_t lni = 0, end_ix = 0;
	p->last_line_blank = false;
	size_t ix = start_ix;
	for (;;) {
		size_t lsi = ix;
		ix += scan_nextline(b + ix, p->n - ix);
		append_code_text(p, rs, lsi, ix);
		if (!p->last_line_blank) {
			lnc = p->cur;
			lni = ix;
			end_ix = ix;
		}
		line_start ls = ls_new(b + ix, p->n - ix);
		size_t nc = scan_containers(p, &ls);
		if (nc < p->ns || !(ls_scan_space(&ls, 4) || ls_is_at_eol(&ls)))
			break;
		size_t nl = ix + ls.ix;
		if (nl == p->n)
			break;
		ix = nl;
		rs = ls.spaces_remaining;
		p->last_line_blank = scan_blank_line(b + ix, p->n - ix) != NONE;
	}
	if (lnc) {
		NODE(lnc).next = 0;
		NODE(lnc).it.end = lni;
	}
	fp_pop(p, end_ix);
	return ix;
}

static size_t fp_parse_fenced_code_block(md *p, size_t start_ix, size_t indent, uint8_t fc, size_t nfc)
{
	const uint8_t *b = p->t;
	size_t n = p->n;
	size_t info_start = start_ix + nfc;
	info_start += scan_whitespace_no_nl(b + info_start, n - info_start);
	size_t ix = info_start + scan_nextline(b + info_start, n - info_start);
	size_t info_end = ix;
	while (info_end > info_start && is_ascii_whitespace(b[info_end - 1]))
		info_end--;
	str info = unescape(p, tslice(p, info_start, info_end), is_in_table(p));
	size_t cw = allocate_cow(p, info);
	(void)tree_append(p, (item){.start = start_ix, .body = B_FENCED_CODE, .a = cw});
	(void)tree_push(p);
	for (;;) {
		line_start ls = ls_new(b + ix, n - ix);
		size_t nc = scan_containers(p, &ls);
		if (nc < p->ns) {
			fp_pop(p, ix);
			return ix;
		}
		(void)ls_scan_space(&ls, indent);
		line_start cl = ls;
		if (!ls_scan_space(&cl, 4 - indent)) {
			size_t close_ix = ix + cl.ix;
			size_t c = scan_closing_code_fence(b + close_ix, n - close_ix, fc, nfc);
			if (c != NONE) {
				ix = close_ix + c;
				fp_pop(p, ix);
				size_t bl = scan_blank_line(b + ix, n - ix);
				return ix + (bl == NONE ? 0 : bl);
			}
		}
		size_t rs = ls.spaces_remaining;
		ix += ls.ix;
		size_t nx = ix + scan_nextline(b + ix, n - ix);
		append_code_text(p, rs, ix, nx);
		ix = nx;
	}
}

static size_t fp_parse_atx_heading(md *p, size_t start, unsigned level)
{
	const uint8_t *b = p->t;
	size_t n = p->n;
	size_t ix = start;
	tix h = tree_append(p, (item){.start = start, .body = B_ROOT});
	ix += level;
	size_t eol = scan_eol(b + ix, n - ix);
	if (eol != NONE) {
		NODE(h).it.end = ix + eol;
		NODE(h).it.body = B_HEADING;
		NODE(h).it.a = level;
		return ix + eol;
	}
	ix += scan_whitespace_no_nl(b + ix, n - ix);
	size_t hs = ix;
	tix hn = tree_push(p);
	item lb;
	bool hb;
	ix = fp_parse_line(p, ix, TM_DISABLED, &lb, &hb);
	if (hb && lb.body == B_HARDBREAK && lb.f1)
		tree_append_text(p, lb.start, lb.end, false);
	size_t end = ix, content_end = ix;
	NODE(hn).it.end = end;
	bool empty = false;
	if (p->cur) {
		const uint8_t *ht = b + hs;
		size_t hl = content_end - hs;
		size_t limit = hl;
		while (limit > 0 && (ht[limit - 1] == '\n' || ht[limit - 1] == '\r' || ht[limit - 1] == ' '))
			limit--;
		size_t closer = limit;
		while (closer > 0 && ht[closer - 1] == '#')
			closer--;
		if (closer == 0) {
			limit = closer;
		} else {
			size_t sp = scan_rev_ch(ht, closer, ' ');
			if (sp > 0)
				limit = closer - sp;
		}
		NODE(p->cur).it.end = limit + hs;
		if (limit == 0)
			empty = true;
	}
	if (empty)
		tree_remove_node(p);
	else
		(void)tree_pop(p);
	NODE(h).it.body = B_HEADING;
	NODE(h).it.a = level;
	return end;
}

static bool fp_parse_refdef_label(md *p, size_t start, size_t *len, str *label)
{
	size_t r = scan_link_label_rest(p, p->t + start, p->n - start, LB_REFDEF, is_in_table(p), label);
	if (r == NONE)
		return false;
	*len = r;
	return true;
}

/* scan_refdef_space : vrai et (*out, *newlines), ou faux. */
static bool fp_scan_refdef_space(md *p, size_t i, size_t *out, size_t *newlines)
{
	const uint8_t *b = p->t;
	size_t n = p->n, nl = 0;
	for (;;) {
		i += scan_whitespace_no_nl(b + i, n - i);
		size_t e = scan_eol(b + i, n - i);
		if (e == NONE)
			break;
		i += e;
		nl++;
		if (nl > 1)
			return false;
		line_start ls = ls_new(b + i, n - i);
		bool cc = scan_containers(p, &ls) == p->ns;
		if (!ls_scan_space(&ls, 4)) {
			size_t s = i + ls.ix;
			unsigned lvl;
			if (fp_scan_paragraph_interrupt(p, b + s, n - s, cc) ||
			    scan_setext_heading(b + s, n - s, &lvl) != NONE)
				return false;
		}
		i += ls.ix;
	}
	*out = i;
	*newlines = nl;
	return true;
}

static bool fp_scan_refdef_title(md *p, size_t at, size_t *len, str *title)
{
	const uint8_t *s = p->t + at;
	size_t sn = p->n - at;
	if (!sn)
		return false;
	uint8_t close;
	if (s[0] == '\'')
		close = '\'';
	else if (s[0] == '"')
		close = '"';
	else if (s[0] == '(')
		close = ')';
	else
		return false;
	size_t bc = 1, linestart = 1;
	sbuf lb = {};
	bool have = false;
	while (bc < sn) {
		uint8_t c = s[bc];
		if (c == '(' && close == ')') {
			goto none;
		} else if (c == '\n' || c == '\r') {
			have = true;
			sb_put(p, &lb, s + linestart, bc - linestart);
			sb_putc(p, &lb, '\n');
			bc++;
			if (c == '\r' && bc < sn && s[bc] == '\n')
				bc++;
			line_start ls = ls_new(s + bc, sn - bc);
			bool cc = scan_containers(p, &ls) == p->ns;
			if (!ls_scan_space(&ls, 4)) {
				size_t x = bc + ls.ix;
				unsigned lvl;
				if (fp_scan_paragraph_interrupt(p, s + x, sn - x, cc) ||
				    scan_setext_heading(s + x, sn - x, &lvl) != NONE)
					goto none;
			}
			ls_scan_all_space(&ls);
			bc += ls.ix;
			linestart = bc;
			if (scan_blank_line(s + bc, sn - bc) != NONE)
				goto none;
		} else if (c == '\\') {
			bc++;
			if (bc < sn && s[bc] != '\r' && s[bc] != '\n')
				bc++;
		} else if (c == close) {
			if (have) {
				sb_put(p, &lb, s + linestart, bc - linestart);
				*title = sb_done(p, &lb);
			} else {
				*title = (str){(const char *)s + linestart, bc - linestart};
			}
			*len = bc + 1;
			return true;
		} else {
			bc++;
		}
	}
none:
	sb_drop(p, &lb);
	return false;
}

/* scan_refdef : vrai et (*len, *dest, *title, *has_title). */
static bool fp_scan_refdef(md *p, size_t start, size_t *len, str *dest, str *title, bool *has_title)
{
	size_t i, nls;
	if (!fp_scan_refdef_space(p, start, &i, &nls))
		return false;
	str d;
	size_t dl = scan_link_dest(p->t, p->n, i, LINK_MAX_NESTED_PARENS, &d);
	if (dl == NONE || dl == 0)
		return false;
	*dest = unescape(p, d, is_in_table(p));
	i += dl;
	*len = i - start;
	*has_title = false;
	*title = S_EMPTY;
	size_t ni, nl2;
	if (!fp_scan_refdef_space(p, i, &ni, &nl2))
		return true;
	if (i == p->n)
		nl2++;
	if (ni == i && nl2 == 0)
		return false;
	if (nl2 > 1)
		return true;
	i = ni;
	size_t tl;
	str t;
	if (fp_scan_refdef_title(p, i, &tl, &t)) {
		i += tl;
		if (scan_blank_line(p->t + i, p->n - i) != NONE) {
			*len = i - start;
			*title = unescape(p, t, is_in_table(p));
			*has_title = true;
			return true;
		}
	}
	return nl2 > 0;
}

static bool fp_parse_refdef_total(md *p, size_t start, size_t *bytecount)
{
	if (!scan_ch(p->t + start, p->n - start, '['))
		return false;
	size_t i;
	str label;
	if (!fp_parse_refdef_label(p, start + 1, &i, &label))
		return false;
	i += 1;
	if (!scan_ch(p->t + start + i, p->n - start - i, ':'))
		return false;
	i += 1;
	size_t bc;
	str dest, title;
	bool ht;
	if (!fp_scan_refdef(p, start + i, &bc, &dest, &title, &ht))
		return false;
	refdef_insert(p, label, dest, title, ht);
	*bytecount = bc + i;
	return true;
}

static size_t fp_parse_table_row_inner(md *p, size_t ix, size_t row_cells, size_t *missing, tix *row_out)
{
	const uint8_t *b = p->t;
	size_t n = p->n, cells = 0;
	tix final_cell = 0, old_cur = p->cur;
	tix row = tree_append(p, (item){.start = ix, .body = B_TABLE_ROW});
	(void)tree_push(p);
	for (;;) {
		ix += scan_ch(b + ix, n - ix, '|');
		size_t sx = ix;
		ix += scan_whitespace_no_nl(b + ix, n - ix);
		size_t e = scan_eol(b + ix, n - ix);
		if (e != NONE) {
			ix += e;
			break;
		}
		tix cell = tree_append(p, (item){.start = sx, .end = ix, .body = B_TABLE_CELL});
		(void)tree_push(p);
		item d;
		bool hd;
		size_t nx = fp_parse_line(p, ix, TM_ACTIVE, &d, &hd);
		NODE(cell).it.end = nx;
		(void)tree_pop(p);
		ix = nx;
		cells++;
		if (cells == row_cells)
			final_cell = cell;
	}
	if (old_cur && cells == 0) {
		fp_pop(p, ix);
		NODE(old_cur).next = 0;
		return NONE;
	}
	for (size_t k = cells; k < row_cells; k++) {
		if (*missing >= MAX_AUTOCOMPLETED_CELLS)
			return NONE;
		(*missing)++;
		(void)tree_append(p, (item){.start = ix, .end = ix, .body = B_TABLE_CELL});
	}
	if (final_cell)
		NODE(final_cell).next = 0;
	fp_pop(p, ix);
	*row_out = row;
	return ix;
}

static size_t fp_parse_table_row(md *p, size_t ix, size_t row_cells, size_t *missing)
{
	line_start ls = ls_new(p->t + ix, p->n - ix);
	bool cc = scan_containers(p, &ls) == p->ns;
	if (!cc)
		return NONE;
	ls_scan_all_space(&ls);
	ix += ls.ix;
	if (scan_paragraph_interrupt_no_table(p, p->t + ix, p->n - ix, cc))
		return NONE;
	tix row;
	return fp_parse_table_row_inner(p, ix, row_cells, missing, &row);
}

static size_t fp_parse_table(md *p, size_t cols, size_t head_start, size_t body_start)
{
	size_t missing = 0;
	tix thead;
	if (fp_parse_table_row_inner(p, head_start, cols, &missing, &thead) == NONE)
		return NONE;
	NODE(thead).it.body = B_TABLE_HEAD;
	size_t ix = body_start;
	for (;;) {
		size_t nx = fp_parse_table_row(p, ix, cols, &missing);
		if (nx == NONE)
			break;
		ix = nx;
	}
	fp_pop(p, ix);
	return ix;
}

static size_t fp_parse_setext_heading(md *p, size_t ix, tix node_ix, bool has_trailing)
{
	unsigned level;
	size_t nn = scan_setext_heading(p->t + ix, p->n - ix, &level);
	if (nn == NONE)
		return NONE;
	if (p->cur) {
		tix parent = peek_up(p);
		size_t hs = NODE(parent).it.start;
		size_t content_end = NODE(p->cur).it.end;
		size_t new_end = content_end;
		if (!has_trailing && content_end > hs)
			new_end = content_end - scan_rev_ws_no_nl(p->t + hs, content_end - hs);
		NODE(p->cur).it.end = new_end;
	}
	NODE(node_ix).it.body = B_HEADING;
	NODE(node_ix).it.a = level;
	return ix + nn;
}

static size_t fp_parse_paragraph(md *p, size_t start_ix)
{
	const uint8_t *b = p->t;
	size_t n = p->n;
	fp_finish_list(p, start_ix);
	tix node_ix = tree_append(p, (item){.start = start_ix, .body = B_PARAGRAPH});
	(void)tree_push(p);
	size_t ix = start_ix;
	for (;;) {
		int mode = ix == start_ix ? TM_SCAN : TM_DISABLED;
		item brk;
		bool hb;
		size_t next_ix = fp_parse_line(p, ix, mode, &brk, &hb);
		if (hb && brk.body == B_TABLE) {
			size_t cols = p->arefs[brk.a].n;
			NODE(node_ix).it.body = B_TABLE;
			NODE(node_ix).it.a = brk.a;
			NODE(node_ix).child = 0;
			(void)tree_pop(p);
			(void)tree_push(p);
			size_t r = fp_parse_table(p, cols, ix, next_ix);
			if (r != NONE)
				return r;
		}
		ix = next_ix;
		line_start ls = ls_new(b + ix, n - ix);
		bool cc = scan_containers(p, &ls) == p->ns;
		size_t tbp = NONE;
		if (hb && brk.body == B_HARDBREAK && brk.f1 && brk.start < n && b[brk.start] == '\\')
			tbp = brk.start;
		if (!ls_scan_space(&ls, 4)) {
			size_t ixn = ix + ls.ix;
			if (cc) {
				size_t sx = fp_parse_setext_heading(p, ixn, node_ix, tbp != NONE);
				if (sx != NONE) {
					if (tbp != NONE)
						tree_append_text(p, tbp, tbp + 1, false);
					fp_pop(p, sx);
					return sx;
				}
			}
			if (fp_scan_paragraph_interrupt(p, b + ixn, n - ixn, cc)) {
				if (tbp != NONE)
					tree_append_text(p, tbp, tbp + 1, false);
				break;
			}
		}
		ls_scan_all_space(&ls);
		if (ls_is_at_eol(&ls)) {
			if (tbp != NONE)
				tree_append_text(p, tbp, tbp + 1, false);
			break;
		}
		ix = next_ix + ls.ix;
		if (hb)
			(void)tree_append(p, brk);
	}
	fp_pop(p, ix);
	return ix;
}

static size_t fp_parse_block(md *p, size_t start_ix)
{
	const uint8_t *b = p->t;
	size_t n = p->n;
	line_start ls = ls_new(b + start_ix, n - start_ix);
	size_t i = scan_containers(p, &ls);
	for (size_t k = i, cnt = p->ns; k < cnt; k++)
		fp_pop(p, start_ix);

	for (;;) {
		line_start save = ls;
		size_t outer = ls_scan_space_upto(&ls, 4);
		if (outer >= 4) {
			ls = save;
			break;
		}
		size_t cs = start_ix + ls.ix;
		uint8_t ch;
		uint64_t index;
		size_t indent;
		if (ls_scan_list_marker_with_indent(&ls, outer, &ch, &index, &indent)) {
			size_t after = start_ix + ls.ix;
			fp_continue_list(p, cs - outer, ch, index);
			(void)tree_append(p, (item){.start = cs - outer, .end = after, .body = B_LIST_ITEM, .a = indent});
			(void)tree_push(p);
			size_t bl = scan_blank_line(b + after, n - after);
			if (bl != NONE) {
				p->begin_list_item = after + bl;
				return after + bl;
			}
		} else if (ls_scan_blockquote_marker(&ls)) {
			fp_finish_list(p, start_ix);
			(void)tree_append(p, (item){.start = cs, .body = B_BLOCKQUOTE});
			(void)tree_push(p);
		} else {
			ls = save;
			break;
		}
	}

	size_t ix = start_ix + ls.ix;
	size_t bl = scan_blank_line(b + ix, n - ix);
	if (bl != NONE) {
		tix up = peek_up(p);
		if (up) {
			item *it = &NODE(up).it;
			if (it->body == B_BLOCKQUOTE) {
			} else if (it->body == B_LIST_ITEM && p->begin_list_item != NONE) {
				p->last_line_blank = true;
				it->a = 0;
			} else {
				p->last_line_blank = true;
			}
		} else {
			p->last_line_blank = true;
		}
		return ix + bl;
	}

	size_t remaining_space = ls.spaces_remaining;
	size_t indent = ls_scan_space_upto(&ls, 4);
	if (indent == 4) {
		fp_finish_list(p, start_ix);
		size_t ix2 = start_ix + ls.ix;
		return fp_parse_indented_code_block(p, ix2, ls.spaces_remaining);
	}
	ix = start_ix + ls.ix;

	if (ix < n && b[ix] == '<') {
		const char *et = get_html_end_tag(b + ix + 1, n - ix - 1);
		if (et) {
			fp_finish_list(p, start_ix);
			return fp_parse_html_block_type_1_to_5(p, ix, et, remaining_space, indent);
		}
		if (starts_html_block_type_6(b + ix + 1, n - ix - 1) || scan_html_type_7(b + ix, n - ix)) {
			fp_finish_list(p, start_ix);
			return fp_parse_html_block_type_6_or_7(p, ix, remaining_space, indent);
		}
	}

	size_t hr;
	if (scan_hrule(b + ix, n - ix, &hr)) {
		fp_finish_list(p, start_ix);
		(void)tree_append(p, (item){.start = ix, .end = ix + hr, .body = B_RULE});
		return ix + hr;
	}

	unsigned atx = scan_atx_heading(b + ix, n - ix);
	if (atx) {
		fp_finish_list(p, start_ix);
		return fp_parse_atx_heading(p, ix, atx);
	}

	uint8_t fch;
	size_t fn = scan_code_fence(b + ix, n - ix, &fch);
	if (fn != NONE) {
		fp_finish_list(p, start_ix);
		return fp_parse_fenced_code_block(p, ix, indent, fch, fn);
	}

	for (;;) {
		size_t bc;
		if (!fp_parse_refdef_total(p, start_ix + ls.ix, &bc))
			break;
		size_t cs = start_ix + ls.ix;
		size_t ix3 = cs + bc;
		size_t nl = scan_blank_line(b + ix3, n - ix3);
		if (nl != NONE) {
			ix3 += nl;
			line_start lz = ls_new(b + ix3, n - ix3);
			bool cc = scan_containers(p, &lz) == p->ns;
			if (!ls_scan_space(&lz, 4) && fp_scan_paragraph_interrupt(p, b + ix3 + lz.ix, n - ix3 - lz.ix, cc)) {
				fp_finish_list(p, start_ix);
				return ix3;
			}
			ls = lz;
			ls_scan_all_space(&ls);
			start_ix = ix3;
		} else {
			fp_finish_list(p, start_ix);
			return ix3;
		}
	}

	ix = start_ix + ls.ix;
	return fp_parse_paragraph(p, ix);
}

static void run_first_pass(md *p)
{
	(void)create_node(p, (item){.body = B_ROOT});
	size_t ix = 0;
	while (ix < p->n)
		ix = fp_parse_block(p, ix);
	while (p->ns > 0)
		fp_pop(p, ix);
}

/* ===================================================================== 5. parse.rs (en ligne) */

static tix scan_nodes_to_ix(md *p, tix nd, size_t ix)
{
	while (nd && NODE(nd).it.end <= ix)
		nd = NODE(nd).next;
	return nd;
}

/* ---- pile des liens */

static void lstack_push(md *p, tix nd, int ty)
{
	GROW(p, p->lstack, p->nlstack, p->lstackcap, p->nlstack + 1);
	p->lstack[p->nlstack++] = (link_el){nd, ty};
}

static bool lstack_pop(md *p, link_el *out)
{
	if (!p->nlstack)
		return false;
	*out = p->lstack[--p->nlstack];
	if (p->disabled_ix > p->nlstack)
		p->disabled_ix = p->nlstack;
	return true;
}

static void lstack_clear(md *p)
{
	p->nlstack = 0;
	p->disabled_ix = 0;
}

static void lstack_disable_all_links(md *p)
{
	for (size_t k = p->disabled_ix; k < p->nlstack; k++)
		if (p->lstack[k].ty == LS_LINK)
			p->lstack[k].ty = LS_DISABLED;
	p->disabled_ix = p->nlstack;
}

/* ---- CodeDelims */

static void cq_clear(md *p)
{
	for (size_t k = 0; k < p->ncq; k++) {
		p->mem -= p->cq[k].cap * sizeof(tix);
		free(p->cq[k].v);
	}
	p->ncq = 0;
	p->cq_seen_first = false;
}

static void cq_insert(md *p, size_t count, tix ix)
{
	if (!p->cq_seen_first) {
		p->cq_seen_first = true;
		return;
	}
	code_q *q = nullptr;
	for (size_t k = 0; k < p->ncq; k++)
		if (p->cq[k].count == count) {
			q = &p->cq[k];
			break;
		}
	if (!q) {
		GROW(p, p->cq, p->ncq, p->cqcap, p->ncq + 1);
		q = &p->cq[p->ncq++];
		*q = (code_q){count, nullptr, 0, 0, 0};
	}
	GROW(p, q->v, q->n, q->cap, q->n + 1);
	q->v[q->n++] = ix;
}

static tix cq_find(md *p, tix open_ix, size_t count)
{
	code_q *q = nullptr;
	for (size_t k = 0; k < p->ncq; k++)
		if (p->cq[k].count == count) {
			q = &p->cq[k];
			break;
		}
	if (!q)
		return 0;
	while (q->head < q->n) {
		tix ix = q->v[q->head++];
		if (ix > open_ix)
			return ix;
	}
	return 0;
}

/* ---- InlineStack */

enum { UNDERSCORE_NOT_BOTH = 0, ASTERISK_NOT_BOTH = 1, ASTERISK_BASE = 2, TILDES = 5, UNDERSCORE_BASE = 6 };

static void istack_pop_all(md *p)
{
	for (size_t k = 0; k < p->nistack; k++) {
		inline_el *el = &p->istack[k];
		for (size_t i = 0; i < el->count; i++)
			NODE(el->start + i).it = (item){.start = NODE(el->start + i).it.start,
						       .end = NODE(el->start + i).it.end, .body = B_TEXT};
	}
	p->nistack = 0;
	memset(p->lower_bounds, 0, sizeof p->lower_bounds);
}

static size_t get_lowerbound(md *p, uint8_t c, size_t count, bool both)
{
	if (c == '_') {
		size_t m = p->lower_bounds[UNDERSCORE_BASE + count % 3];
		if (both)
			return m;
		size_t o = p->lower_bounds[UNDERSCORE_NOT_BOTH];
		return m < o ? m : o;
	}
	size_t m = p->lower_bounds[ASTERISK_BASE + count % 3];
	if (both)
		return m;
	size_t o = p->lower_bounds[ASTERISK_NOT_BOTH];
	return m < o ? m : o;
}

static void set_lowerbound(md *p, uint8_t c, size_t count, bool both, size_t nb)
{
	if (c == '_') {
		if (both)
			p->lower_bounds[UNDERSCORE_BASE + count % 3] = nb;
		else
			p->lower_bounds[UNDERSCORE_NOT_BOTH] = nb;
	} else {
		p->lower_bounds[ASTERISK_BASE + count % 3] = nb;
		if (!both)
			p->lower_bounds[ASTERISK_NOT_BOTH] = nb;
	}
}

static void set_text(md *p, tix x)
{
	NODE(x).it.body = B_TEXT;
	NODE(x).it.f1 = false;
}

static bool istack_find_match(md *p, uint8_t c, size_t run_length, bool both, inline_el *out)
{
	size_t lb = get_lowerbound(p, c, run_length, both);
	if (lb > p->nistack)
		lb = p->nistack;
	for (size_t k = p->nistack; k-- > lb;) {
		inline_el el = p->istack[k];
		if (el.c == c && ((!both && !el.both) || (run_length + el.run_length) % 3 != 0 || run_length % 3 == 0)) {
			for (size_t j = k + 1; j < p->nistack; j++)
				for (size_t i = 0; i < p->istack[j].count; i++)
					set_text(p, p->istack[j].start + i);
			p->nistack = k;
			for (size_t q = 0; q < 9; q++)
				if (p->lower_bounds[q] > k)
					p->lower_bounds[q] = k;
			*out = el;
			return true;
		}
	}
	set_lowerbound(p, c, run_length, both, p->nistack);
	return false;
}

static void istack_push(md *p, inline_el el)
{
	GROW(p, p->istack, p->nistack, p->istackcap, p->nistack + 1);
	p->istack[p->nistack++] = el;
}

/* ---- résolution */

static void make_code_span(md *p, tix open, tix close, bool preceding_backslash)
{
	const uint8_t *b = p->t;
	size_t span_start = NODE(open).it.end, span_end = NODE(close).it.start;
	sbuf buf = {};
	bool have = false;
	size_t start_ix = span_start, ix = span_start;
	bool in_table = is_in_table(p);
	while (ix < span_end) {
		uint8_t c = b[ix];
		if (c == '\r' || c == '\n') {
			have = true;
			if (ix > start_ix)
				sb_put(p, &buf, b + start_ix, ix - start_ix);
			sb_putc(p, &buf, ' ');
			ix++;
			line_start ls = ls_new(b + ix, p->n - ix);
			(void)scan_containers(p, &ls);
			ix += ls.ix;
			start_ix = ix;
		} else if (c == '\\' && ix + 1 < p->n && b[ix + 1] == '|' && in_table) {
			have = true;
			if (ix > start_ix)
				sb_put(p, &buf, b + start_ix, ix - start_ix);
			sb_putc(p, &buf, '|');
			ix += 2;
			start_ix = ix;
		} else {
			ix++;
		}
	}
	str s;
	if (have) {
		if (span_end > start_ix)
			sb_put(p, &buf, b + start_ix, span_end - start_ix);
		s = (str){buf.d, buf.n};
	} else {
		s = tslice(p, span_start, span_end);
	}
	bool opening = s.n && s.p[0] == ' ';
	bool closing = s.n && s.p[s.n - 1] == ' ';
	bool all_spaces = true;
	for (size_t k = 0; k < s.n; k++)
		if (s.p[k] != ' ') {
			all_spaces = false;
			break;
		}
	str cow;
	if (!all_spaces && opening && closing) {
		if (have) {
			str o = sb_done(p, &buf);
			cow = (str){o.p + 1, o.n - 2};
		} else {
			size_t lo = span_start + 1;
			size_t hi = span_end - 1 > lo ? span_end - 1 : lo;
			cow = tslice(p, lo, hi);
		}
	} else if (have) {
		cow = sb_done(p, &buf);
	} else {
		cow = s;
	}
	size_t cw = allocate_cow(p, cow);
	if (preceding_backslash) {
		NODE(open).it.body = B_TEXT;
		NODE(open).it.f1 = true;
		NODE(open).it.end = NODE(open).it.start + 1;
		NODE(open).next = close;
		NODE(close).it.body = B_CODE;
		NODE(close).it.a = cw;
		NODE(close).it.start = NODE(open).it.start + 1;
	} else {
		NODE(open).it.body = B_CODE;
		NODE(open).it.a = cw;
		NODE(open).it.end = NODE(close).it.end;
		NODE(open).next = NODE(close).next;
	}
}

/* scan_inline_html sur bytes[0..be) à ix : fin (NONE : échec), *span (vide : InlineHtml). */
static size_t scan_inline_html(md *p, size_t be, size_t ix, str *span)
{
	const uint8_t *b = p->t;
	*span = S_EMPTY;
	if (ix >= be)
		return NONE;
	uint8_t c = b[ix];
	if (c == '!')
		return scan_inline_html_comment(p, b, be, ix + 1);
	if (c == '?')
		return scan_inline_html_processing(p, b, be, ix + 1);
	size_t i = scan_html_block_inner(p, b + ix - 1, be - (ix - 1), span);
	if (i == NONE)
		return NONE;
	return i + ix - 1;
}

/* scan_link_title (parse.rs) : octets lus (NONE), *title. */
static size_t scan_link_title(md *p, size_t be, size_t start_ix, tix nd, str *title)
{
	const uint8_t *b = p->t;
	if (start_ix >= be)
		return NONE;
	uint8_t open = b[start_ix];
	if (!(open == '\'' || open == '"' || open == '('))
		return NONE;
	uint8_t close = open == '(' ? ')' : open;
	sbuf t = {};
	size_t mark = start_ix + 1, i = start_ix + 1;
	bool in_table = is_in_table(p);
	while (i < be) {
		uint8_t c = b[i];
		if (c == close) {
			if (i > mark)
				sb_put(p, &t, b + mark, i - mark);
			*title = t.d ? sb_done(p, &t) : S_EMPTY;
			return i - start_ix + 1;
		}
		if (c == open) {
			sb_drop(p, &t);
			return NONE;
		}
		if (c == '\n' || c == '\r') {
			tix x = scan_nodes_to_ix(p, nd, i + 1);
			if (x && NODE(x).it.start > i) {
				sb_put(p, &t, b + mark, i - mark);
				sb_putc(p, &t, '\n');
				i = NODE(x).it.start;
				mark = i;
				continue;
			}
		}
		if (c == '&') {
			str v;
			char tmp[4];
			size_t en = scan_entity(b + i, be - i, &v, tmp);
			if (en) {
				sb_put(p, &t, b + mark, i - mark);
				sb_putstr(p, &t, v);
				i += en;
				mark = i;
				continue;
			}
		}
		if (in_table && c == '\\' && i + 2 < be && b[i + 1] == '\\' && b[i + 2] == '|') {
			sb_put(p, &t, b + mark, i - mark);
			i += 2;
			mark = i;
		}
		if (c == '\\' && i + 1 < be && is_ascii_punctuation(b[i + 1])) {
			sb_put(p, &t, b + mark, i - mark);
			i += 1;
			mark = i;
		}
		i++;
	}
	sb_drop(p, &t);
	return NONE;
}

static void scan_separator(md *p, size_t be, size_t *ix)
{
	const uint8_t *b = p->t;
	*ix += scan_whitespace_no_nl(b + *ix, be - *ix);
	size_t e = scan_eol(b + *ix, be - *ix);
	if (e != NONE) {
		*ix += e;
		line_start ls = ls_new(b + *ix, be - *ix);
		(void)scan_containers(p, &ls);
		*ix += ls.ix;
	}
	*ix += scan_whitespace_no_nl(b + *ix, be - *ix);
}

/* scan_inline_link : vrai et (*out_ix, *url, *title). */
static bool scan_inline_link(md *p, size_t be, size_t ix, tix nd, size_t *out_ix, str *url, str *title)
{
	if (ix > be || !scan_ch(p->t + ix, be - ix, '('))
		return false;
	ix++;
	scan_separator(p, be, &ix);
	str d;
	size_t dl = scan_link_dest(p->t, be, ix, LINK_MAX_NESTED_PARENS, &d);
	if (dl == NONE)
		return false;
	*url = unescape(p, d, is_in_table(p));
	ix += dl;
	scan_separator(p, be, &ix);
	str t;
	size_t tl = scan_link_title(p, be, ix, nd, &t);
	if (tl != NONE) {
		ix += tl;
		scan_separator(p, be, &ix);
		*title = t;
	} else {
		*title = S_EMPTY;
	}
	if (!scan_ch(p->t + ix, be - ix, ')'))
		return false;
	*out_ix = ix + 1;
	return true;
}

/* scan_link_label (parse.rs) sur t[0..n) : octets lus (NONE), *label. */
static size_t scan_link_label(md *p, const uint8_t *t, size_t n, str *label)
{
	if (n < 2 || t[0] != '[')
		return NONE;
	size_t r = scan_link_label_rest(p, t + 1, n - 1, LB_CONTAINERS, is_in_table(p), label);
	return r == NONE ? NONE : r + 1;
}

enum { RS_LABEL, RS_COLLAPSED, RS_FAILED };

static int scan_reference(md *p, size_t be, tix cur, str *label, size_t *end_ix, tix *next_node)
{
	if (!cur)
		return RS_FAILED;
	size_t start = NODE(cur).it.start;
	if (start >= be)
		return RS_FAILED;
	const uint8_t *tail = p->t + start;
	size_t tn = be - start;
	if (tn >= 2 && tail[0] == '[' && tail[1] == ']') {
		tix closing = NODE(cur).next;
		*next_node = closing ? NODE(closing).next : 0;
		return RS_COLLAPSED;
	}
	size_t r = scan_link_label(p, tail, tn, label);
	if (r == NONE)
		return RS_FAILED;
	*end_ix = start + r;
	return RS_LABEL;
}

static bool fetch_link(md *p, str label, str *url, str *title)
{
	if (p->link_ref_expansion_limit == 0)
		return false;
	str key = fold_label(p, label);
	const refdef *d = refdef_get(p, key);
	if (!d)
		return false;
	*title = d->has_title ? d->title : S_EMPTY;
	*url = d->dest;
	size_t sub = url->n + title->n;
	p->link_ref_expansion_limit = p->link_ref_expansion_limit > sub ? p->link_ref_expansion_limit - sub : 0;
	return true;
}

static void handle_inline_pass1(md *p)
{
	tix cur = p->cur, prev = 0;
	size_t be = NODE(peek_up(p)).it.end;
	if (be > p->n)
		be = p->n;
	while (cur) {
		tix cur_ix = cur;
		switch (NODE(cur_ix).it.body) {
		case B_MAYBE_HTML: {
			tix next = NODE(cur_ix).next;
			str uri;
			bool email;
			size_t ix = next ? scan_autolink(p->t, be, NODE(next).it.start, &uri, &email) : NONE;
			if (ix != NONE) {
				tix nd = scan_nodes_to_ix(p, next, ix);
				tix tn = create_node(p, (item){.start = NODE(cur_ix).it.start + 1, .end = ix - 1, .body = B_TEXT});
				size_t li = allocate_link(p, email, uri, S_EMPTY);
				NODE(cur_ix).it.body = B_LINK;
				NODE(cur_ix).it.a = li;
				NODE(cur_ix).it.end = ix;
				NODE(cur_ix).next = nd;
				NODE(cur_ix).child = tn;
				prev = cur;
				cur = nd;
				if (cur && NODE(cur).it.start < ix)
					NODE(cur).it.start = ix;
				continue;
			}
			str span;
			ix = next ? scan_inline_html(p, be, NODE(next).it.start, &span) : NONE;
			if (ix != NONE) {
				tix nd = scan_nodes_to_ix(p, next, ix);
				if (span.n) {
					NODE(cur_ix).it.body = B_OWNED_INLINE_HTML;
					NODE(cur_ix).it.a = allocate_cow(p, span);
				} else {
					NODE(cur_ix).it.body = B_INLINE_HTML;
				}
				NODE(cur_ix).it.end = ix;
				NODE(cur_ix).next = nd;
				prev = cur;
				cur = nd;
				if (cur && NODE(cur).it.start < ix)
					NODE(cur).it.start = ix;
				continue;
			}
			set_text(p, cur_ix);
			break;
		}
		case B_MAYBE_CODE: {
			size_t search = NODE(cur_ix).it.a;
			bool pbs = NODE(cur_ix).it.f1;
			if (pbs) {
				search--;
				if (search == 0) {
					set_text(p, cur_ix);
					prev = cur;
					cur = NODE(cur_ix).next;
					continue;
				}
			}
			if (p->ncq) {
				tix sc = cq_find(p, cur_ix, search);
				if (sc)
					make_code_span(p, cur_ix, sc, pbs);
				else
					set_text(p, cur_ix);
			} else {
				tix scan = search > 0 ? NODE(cur_ix).next : 0;
				while (scan) {
					if (NODE(scan).it.body == B_MAYBE_CODE) {
						size_t dc = NODE(scan).it.a;
						if (search == dc) {
							make_code_span(p, cur_ix, scan, pbs);
							cq_clear(p);
							break;
						}
						cq_insert(p, dc, scan);
					}
					if (is_block(NODE(scan).it.body)) {
						scan = 0;
						break;
					}
					scan = NODE(scan).next;
				}
				if (!scan)
					set_text(p, cur_ix);
			}
			break;
		}
		case B_MAYBE_LINK_OPEN:
			set_text(p, cur_ix);
			lstack_push(p, cur_ix, LS_LINK);
			break;
		case B_MAYBE_IMAGE:
			set_text(p, cur_ix);
			lstack_push(p, cur_ix, LS_IMAGE);
			break;
		case B_MAYBE_LINK_CLOSE: {
			bool could_be_ref = NODE(cur_ix).it.f1;
			set_text(p, cur_ix);
			link_el tos;
			if (!lstack_pop(p, &tos))
				break;
			if (tos.ty == LS_DISABLED)
				continue;
			tix next = NODE(cur_ix).next;
			size_t next_ix;
			str url, title;
			if (scan_inline_link(p, be, NODE(cur_ix).it.end, next, &next_ix, &url, &title)) {
				tix next_node = scan_nodes_to_ix(p, next, next_ix);
				if (prev)
					NODE(prev).next = 0;
				cur = tos.node;
				cur_ix = tos.node;
				size_t li = allocate_link(p, false, url, title);
				NODE(cur_ix).it.body = tos.ty == LS_IMAGE ? B_IMAGE : B_LINK;
				NODE(cur_ix).it.a = li;
				NODE(cur_ix).child = NODE(cur_ix).next;
				NODE(cur_ix).next = next_node;
				NODE(cur_ix).it.end = next_ix;
				if (next_node && NODE(next_node).it.start < next_ix)
					NODE(next_node).it.start = next_ix;
				if (tos.ty == LS_LINK)
					lstack_disable_all_links(p);
				break;
			}
			str rlabel = S_EMPTY;
			size_t rend = 0;
			tix rnext = 0;
			int sr = scan_reference(p, be, next, &rlabel, &rend, &rnext);
			tix node_after_link;
			if (sr == RS_LABEL) {
				tix rcn = scan_nodes_to_ix(p, next, rend - 1);
				if (!rcn)
					continue;
				NODE(rcn).it.body = B_MAYBE_LINK_CLOSE;
				NODE(rcn).it.f1 = false;
				node_after_link = NODE(rcn).next;
			} else if (sr == RS_COLLAPSED) {
				if (!could_be_ref)
					continue;
				node_after_link = rnext;
			} else {
				if (!could_be_ref)
					continue;
				node_after_link = next;
			}
			bool have = false;
			str label = S_EMPTY;
			size_t lend = 0;
			if (sr == RS_LABEL) {
				have = true;
				label = rlabel;
				lend = rend;
			} else {
				size_t ls_ = NODE(tos.node).it.end - 1;
				size_t le = NODE(cur_ix).it.end;
				str l;
				size_t r = ls_ < le && le <= p->n ? scan_link_label(p, p->t + ls_, le - ls_, &l) : NONE;
				if (r != NONE && ls_ + r == le) {
					have = true;
					label = l;
					lend = le;
				}
			}
			if (have) {
				str u, ti;
				if (fetch_link(p, label, &u, &ti)) {
					size_t li = allocate_link(p, false, u, ti);
					NODE(tos.node).it.body = tos.ty == LS_IMAGE ? B_IMAGE : B_LINK;
					NODE(tos.node).it.a = li;
					tix label_node = NODE(tos.node).next;
					NODE(tos.node).next = node_after_link;
					if (label_node != cur) {
						NODE(tos.node).child = label_node;
						if (prev)
							NODE(prev).next = 0;
					}
					NODE(tos.node).it.end = lend;
					cur = tos.node;
					cur_ix = tos.node;
					if (tos.ty == LS_LINK)
						lstack_disable_all_links(p);
				}
			}
			break;
		}
		default:
			if (is_block(NODE(cur_ix).it.body))
				lstack_clear(p);
			break;
		}
		prev = cur;
		cur = NODE(cur_ix).next;
	}
	lstack_clear(p);
	cq_clear(p);
}

static void handle_emphasis_and_hard_break(md *p)
{
	tix prev = 0, cur = p->cur;
	while (cur) {
		tix cur_ix = cur;
		item *it = &NODE(cur_ix).it;
		if (it->body == B_MAYBE_EMPH) {
			size_t count = it->a, run_length = it->a;
			bool co = it->f1, cl = it->f2;
			uint8_t c = p->t[it->start];
			bool both = co && cl;
			if (cl) {
				inline_el el;
				while (istack_find_match(p, c, run_length, both, &el)) {
					if (prev)
						NODE(prev).next = 0;
					size_t mc = count < el.count ? count : el.count;
					tix end = cur_ix - 1, start = el.start + el.count;
					while (start > el.start + el.count - mc) {
						size_t inc = start > el.start + el.count - mc + 1 ? 2 : 1;
						tix root = start - inc;
						end = end + inc;
						NODE(root).it.body = inc == 2 ? B_STRONG : B_EMPH;
						NODE(root).it.end = NODE(end).it.end;
						NODE(root).child = start;
						NODE(root).next = 0;
						start = root;
					}
					tix prev_ix = el.start + el.count - mc;
					prev = prev_ix;
					cur = NODE(cur_ix + mc - 1).next;
					NODE(prev_ix).next = cur;
					if (el.count > mc)
						istack_push(p, (inline_el){el.start, el.count - mc, el.run_length, el.c, el.both});
					count -= mc;
					if (count > 0)
						cur_ix = cur;
					else
						break;
				}
			}
			if (count > 0) {
				if (co) {
					istack_push(p, (inline_el){cur_ix, count, run_length, c, both});
				} else {
					for (size_t i = 0; i < count; i++)
						set_text(p, cur_ix + i);
				}
				tix prev_ix = cur_ix + count - 1;
				prev = prev_ix;
				cur = NODE(prev_ix).next;
			}
		} else if (it->body == B_HARDBREAK && it->f1) {
			if (!NODE(cur_ix).next) {
				it->body = B_SYNTH_CHAR;
				it->a = '\\';
			}
			prev = cur;
			cur = NODE(cur_ix).next;
		} else {
			prev = cur;
			if (is_block(it->body))
				istack_pop_all(p);
			cur = NODE(cur_ix).next;
		}
	}
	istack_pop_all(p);
}

static void handle_inline(md *p)
{
	handle_inline_pass1(p);
	handle_emphasis_and_hard_break(p);
}

/* ===================================================================== 6. html.rs */

enum { EV_START, EV_END, EV_TEXT, EV_CODE, EV_HTML, EV_INLINE_HTML, EV_SOFT, EV_HARD, EV_RULE };

typedef struct {
	int kind;
	item it; /* EV_START, EV_END */
	str s;   /* EV_TEXT, EV_CODE, EV_HTML */
	char tmp[4];
} event;

static str cow(md *p, size_t i)
{
	return i < p->ncows ? p->cows[i] : S_EMPTY;
}

static void item_to_event(md *p, item it, event *ev)
{
	switch (it.body) {
	case B_TEXT:
	case B_HTML:
	case B_INLINE_HTML:
		ev->kind = it.body == B_TEXT ? EV_TEXT : it.body == B_HTML ? EV_HTML : EV_INLINE_HTML;
		ev->s = tslice(p, it.start, it.end);
		return;
	case B_CODE:
		ev->kind = EV_CODE;
		ev->s = cow(p, it.a);
		return;
	case B_SYNTH_TEXT:
		ev->kind = EV_TEXT;
		ev->s = cow(p, it.a);
		return;
	case B_OWNED_INLINE_HTML:
		ev->kind = EV_INLINE_HTML;
		ev->s = cow(p, it.a);
		return;
	case B_SYNTH_CHAR:
		ev->kind = EV_TEXT;
		ev->s.n = enc_utf8((uint32_t)it.a, ev->tmp);
		ev->s.p = ev->tmp;
		return;
	case B_SOFTBREAK:
		ev->kind = EV_SOFT;
		return;
	case B_HARDBREAK:
		ev->kind = EV_HARD;
		return;
	case B_RULE:
		ev->kind = EV_RULE;
		return;
	case B_HTML_BLOCK:
	case B_PARAGRAPH:
	case B_EMPH:
	case B_STRONG:
	case B_LINK:
	case B_IMAGE:
	case B_HEADING:
	case B_FENCED_CODE:
	case B_INDENT_CODE:
	case B_BLOCKQUOTE:
	case B_LIST:
	case B_LIST_ITEM:
	case B_TABLE_HEAD:
	case B_TABLE_CELL:
	case B_TABLE_ROW:
	case B_TABLE:
		ev->kind = EV_START;
		ev->it = it;
		return;
	default:
		/* Inatteignable (le Rust panique) : rendu comme du texte. */
		ev->kind = EV_TEXT;
		ev->s = tslice(p, it.start, it.end);
		return;
	}
}

static bool md_next(md *p, event *ev)
{
	if (!p->cur) {
		tix ix = tree_pop(p);
		if (!ix)
			return false;
		ev->kind = EV_END;
		ev->it = NODE(ix).it;
		p->cur = NODE(ix).next;
		return true;
	}
	tix cur_ix = p->cur;
	if (is_maybe_inline(NODE(cur_ix).it.body))
		handle_inline(p);
	item it = NODE(cur_ix).it;
	item_to_event(p, it, ev);
	if (ev->kind == EV_START)
		(void)tree_push(p);
	else
		p->cur = NODE(cur_ix).next;
	return true;
}

/* ---- pulldown-cmark-escape */

static const uint8_t HREF_SAFE[128] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
	0, 1, 0, 1, 1, 1, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 1, 0, 1,
	1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 1, 1,
	0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 1, 0,
};

static void escape_href(mh_buf *w, str s)
{
	static const char hex[] = "0123456789ABCDEF";
	size_t mark = 0;
	for (size_t i = 0; i < s.n; i++) {
		uint8_t c = (uint8_t)s.p[i];
		if (c >= 0x80 || !HREF_SAFE[c]) {
			mh_buf_put(w, s.p + mark, i - mark);
			if (c == '&') {
				mh_buf_puts(w, "&amp;");
			} else if (c == '\'') {
				mh_buf_puts(w, "&#x27;");
			} else {
				char e[3] = {'%', hex[c >> 4], hex[c & 15]};
				mh_buf_put(w, e, 3);
			}
			mark = i + 1;
		}
	}
	mh_buf_put(w, s.p + mark, s.n - mark);
}

static void escape_html_t(mh_buf *w, str s, bool body)
{
	size_t mark = 0;
	for (size_t i = 0; i < s.n; i++) {
		const char *e;
		switch (s.p[i]) {
		case '&':
			e = "&amp;";
			break;
		case '<':
			e = "&lt;";
			break;
		case '>':
			e = "&gt;";
			break;
		case '"':
			e = body ? nullptr : "&quot;";
			break;
		case '\'':
			e = body ? nullptr : "&#39;";
			break;
		default:
			e = nullptr;
		}
		if (e) {
			mh_buf_put(w, s.p + mark, i - mark);
			mh_buf_puts(w, e);
			mark = i + 1;
		}
	}
	mh_buf_put(w, s.p + mark, s.n - mark);
}

typedef struct {
	md *p;
	mh_buf *w;
	bool end_newline;
	bool head; /* TableState::Head */
	align_ref aligns;
	size_t cell;
} writer;

static void w_write(writer *h, const char *s)
{
	size_t n = strlen(s);
	mh_buf_put(h->w, s, n);
	if (n)
		h->end_newline = s[n - 1] == '\n';
}

static void w_text_end(writer *h, str s)
{
	h->end_newline = s.n && s.p[s.n - 1] == '\n';
}

/* raw_text (alt d'une image) : consomme jusqu'à la fin de l'image. */
static void w_raw_text(writer *h)
{
	size_t nest = 0;
	event ev;
	while (md_next(h->p, &ev)) {
		switch (ev.kind) {
		case EV_START:
			nest++;
			break;
		case EV_END:
			if (nest == 0)
				return;
			nest--;
			break;
		case EV_HTML:
			break;
		case EV_INLINE_HTML:
		case EV_TEXT:
		case EV_CODE:
			escape_html_t(h->w, ev.s, false);
			w_text_end(h, ev.s);
			break;
		case EV_SOFT:
		case EV_HARD:
		case EV_RULE:
			w_write(h, " ");
			break;
		}
	}
}

static void w_start(writer *h, const item *it)
{
	md *p = h->p;
	char num[32];
	switch (it->body) {
	case B_HTML_BLOCK:
		break;
	case B_PARAGRAPH:
		w_write(h, h->end_newline ? "<p>" : "\n<p>");
		break;
	case B_HEADING:
		snprintf(num, sizeof num, "%sh%u>", h->end_newline ? "<" : "\n<", (unsigned)it->a);
		w_write(h, num);
		break;
	case B_TABLE:
		h->aligns = it->a < p->narefs ? p->arefs[it->a] : (align_ref){0, 0};
		w_write(h, "<table>");
		break;
	case B_TABLE_HEAD:
		h->head = true;
		h->cell = 0;
		w_write(h, "<thead><tr>");
		break;
	case B_TABLE_ROW:
		h->cell = 0;
		w_write(h, "<tr>");
		break;
	case B_TABLE_CELL: {
		w_write(h, h->head ? "<th" : "<td");
		uint8_t al = h->cell < h->aligns.n ? p->aligns[h->aligns.off + h->cell] : AL_NONE;
		w_write(h, al == AL_LEFT     ? " style=\"text-align: left\">"
			   : al == AL_CENTER ? " style=\"text-align: center\">"
			   : al == AL_RIGHT  ? " style=\"text-align: right\">"
					     : ">");
		break;
	}
	case B_BLOCKQUOTE:
		w_write(h, h->end_newline ? "<blockquote>\n" : "\n<blockquote>\n");
		break;
	case B_FENCED_CODE:
	case B_INDENT_CODE:
		if (!h->end_newline)
			w_write(h, "\n");
		if (it->body == B_FENCED_CODE) {
			str info = cow(p, it->a);
			const char *sp = info.n ? memchr(info.p, ' ', info.n) : nullptr;
			str lang = {info.p, sp ? (size_t)(sp - info.p) : info.n};
			if (!lang.n) {
				w_write(h, "<pre><code>");
			} else {
				w_write(h, "<pre><code class=\"language-");
				escape_html_t(h->w, lang, false);
				w_write(h, "\">");
			}
		} else {
			w_write(h, "<pre><code>");
		}
		break;
	case B_LIST:
		if (it->ch == '.' || it->ch == ')') {
			if (it->num == 1) {
				w_write(h, h->end_newline ? "<ol>\n" : "\n<ol>\n");
			} else {
				w_write(h, h->end_newline ? "<ol start=\"" : "\n<ol start=\"");
				snprintf(num, sizeof num, "%llu", (unsigned long long)it->num);
				w_write(h, num);
				w_write(h, "\">\n");
			}
		} else {
			w_write(h, h->end_newline ? "<ul>\n" : "\n<ul>\n");
		}
		break;
	case B_LIST_ITEM:
		w_write(h, h->end_newline ? "<li>" : "\n<li>");
		break;
	case B_EMPH:
		w_write(h, "<em>");
		break;
	case B_STRONG:
		w_write(h, "<strong>");
		break;
	case B_LINK: {
		link l = it->a < p->nlinks ? p->links[it->a] : (link){false, S_EMPTY, S_EMPTY};
		w_write(h, l.email ? "<a href=\"mailto:" : "<a href=\"");
		escape_href(h->w, l.url);
		if (l.title.n) {
			w_write(h, "\" title=\"");
			escape_html_t(h->w, l.title, false);
		}
		w_write(h, "\">");
		break;
	}
	case B_IMAGE: {
		link l = it->a < p->nlinks ? p->links[it->a] : (link){false, S_EMPTY, S_EMPTY};
		w_write(h, "<img src=\"");
		escape_href(h->w, l.url);
		w_write(h, "\" alt=\"");
		w_raw_text(h);
		if (l.title.n) {
			w_write(h, "\" title=\"");
			escape_html_t(h->w, l.title, false);
		}
		w_write(h, "\" />");
		break;
	}
	default:
		break;
	}
}

static void w_end(writer *h, const item *it)
{
	char num[16];
	switch (it->body) {
	case B_PARAGRAPH:
		w_write(h, "</p>\n");
		break;
	case B_HEADING:
		snprintf(num, sizeof num, "</h%u>\n", (unsigned)it->a);
		w_write(h, num);
		break;
	case B_TABLE:
		w_write(h, "</tbody></table>\n");
		break;
	case B_TABLE_HEAD:
		w_write(h, "</tr></thead><tbody>\n");
		h->head = false;
		break;
	case B_TABLE_ROW:
		w_write(h, "</tr>\n");
		break;
	case B_TABLE_CELL:
		w_write(h, h->head ? "</th>" : "</td>");
		h->cell++;
		break;
	case B_BLOCKQUOTE:
		w_write(h, "</blockquote>\n");
		break;
	case B_FENCED_CODE:
	case B_INDENT_CODE:
		w_write(h, "</code></pre>\n");
		break;
	case B_LIST:
		w_write(h, it->ch == '.' || it->ch == ')' ? "</ol>\n" : "</ul>\n");
		break;
	case B_LIST_ITEM:
		w_write(h, "</li>\n");
		break;
	case B_EMPH:
		w_write(h, "</em>");
		break;
	case B_STRONG:
		w_write(h, "</strong>");
		break;
	case B_LINK:
		w_write(h, "</a>");
		break;
	default:
		break;
	}
}

static void html_run(md *p, mh_buf *out)
{
	writer h = {p, out, true, true, {0, 0}, 0};
	event ev;
	while (md_next(p, &ev)) {
		switch (ev.kind) {
		case EV_START:
			w_start(&h, &ev.it);
			break;
		case EV_END:
			w_end(&h, &ev.it);
			break;
		case EV_TEXT:
			escape_html_t(out, ev.s, true);
			w_text_end(&h, ev.s);
			break;
		case EV_CODE:
			w_write(&h, "<code>");
			escape_html_t(out, ev.s, true);
			w_write(&h, "</code>");
			break;
		case EV_HTML:
		case EV_INLINE_HTML:
			mh_buf_put(out, ev.s.p, ev.s.n);
			if (ev.s.n)
				h.end_newline = ev.s.p[ev.s.n - 1] == '\n';
			break;
		case EV_SOFT:
			w_write(&h, "\n");
			break;
		case EV_HARD:
			w_write(&h, "<br />\n");
			break;
		case EV_RULE:
			w_write(&h, h.end_newline ? "<hr />\n" : "\n<hr />\n");
			break;
		}
		if (mh_buf_failed(out))
			return;
	}
}

static void md_free(md *p)
{
	free(p->nodes);
	free(p->spine);
	free(p->cows);
	free(p->links);
	free(p->aligns);
	free(p->arefs);
	free(p->tmp_align);
	free(p->defs);
	free(p->hash);
	for (size_t k = 0; k < p->nowned; k++)
		free(p->owned[k]);
	free(p->owned);
	free(p->istack);
	free(p->lstack);
	for (size_t k = 0; k < p->ncq; k++)
		free(p->cq[k].v);
	free(p->cq);
}

/* Tout le rendu, hors de la fonction qui pose setjmp (aucune variable locale à protéger). */
[[gnu::noinline]] static void md_work(md *p, mh_buf *out)
{
	run_first_pass(p);
	/* tree.reset() */
	p->cur = p->nn > 1 ? 1 : 0;
	p->ns = 0;
	html_run(p, out);
}

static int md_guarded(md *p, mh_buf *out)
{
	if (setjmp(p->jb) != 0)
		return -1;
	md_work(p, out);
	return 0;
}

int mh_markdown_html(const char *text, size_t n, mh_buf *out)
{
	md *p = calloc(1, sizeof *p);
	if (!p)
		return -1;
	p->t = (const uint8_t *)text;
	p->n = n;
	p->begin_list_item = NONE;
	p->link_ref_expansion_limit = n > 100000 ? n : 100000;
	int rc = md_guarded(p, out);
	if (rc == 0 && mh_buf_failed(out))
		rc = -1;
	md_free(p);
	free(p);
	return rc;
}
