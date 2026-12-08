/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Adresses du serveur MCP : lecteur WHATWG réduit, tel que le crate url 2.x l'applique (voir
 * mcp_url.h). Jeux de caractères codés (url::parser) :
 *   FRAGMENT = contrôles C0, DEL et non ASCII, espace " < > `
 *   QUERY    = contrôles, espace " # < >   (SPECIAL_QUERY : et ')
 *   PATH     = FRAGMENT, # ? { }
 *   USERINFO = PATH, / : ; = @ [ \ ] ^ |
 */
#include "mcp_url.h"

#include <arpa/inet.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *dup_n(const char *s, size_t n)
{
	char *r = malloc(n + 1);
	if (!r)
		return nullptr;
	if (n)
		memcpy(r, s, n);
	r[n] = 0;
	return r;
}

static char *steal(mh_buf *b)
{
	if (mh_buf_failed(b)) {
		mh_buf_free(b);
		return nullptr;
	}
	size_t l;
	char *s = b->data ? mh_buf_steal(b, &l) : dup_n("", 0);
	mh_buf_free(b);
	return s;
}

void mu_free(mu_url *u)
{
	free(u->scheme);
	free(u->user);
	free(u->pass);
	free(u->host);
	free(u->path);
	free(u->query);
	free(u->frag);
	memset(u, 0, sizeof *u);
}

int mu_copy(const mu_url *s, mu_url *d)
{
	*d = *s;
	d->scheme = dup_n(s->scheme, strlen(s->scheme));
	d->user = dup_n(s->user, strlen(s->user));
	d->pass = dup_n(s->pass, strlen(s->pass));
	d->host = s->host ? dup_n(s->host, strlen(s->host)) : nullptr;
	d->path = dup_n(s->path, strlen(s->path));
	d->query = s->query ? dup_n(s->query, strlen(s->query)) : nullptr;
	d->frag = s->frag ? dup_n(s->frag, strlen(s->frag)) : nullptr;
	if (!d->scheme || !d->user || !d->pass || (s->host && !d->host) || !d->path || (s->query && !d->query) ||
	    (s->frag && !d->frag)) {
		mu_free(d);
		return -1;
	}
	return 0;
}

static bool is_special(const char *s)
{
	return !strcmp(s, "http") || !strcmp(s, "https") || !strcmp(s, "ws") || !strcmp(s, "wss") ||
	       !strcmp(s, "ftp") || !strcmp(s, "file");
}

static int default_port(const char *s)
{
	if (!strcmp(s, "http") || !strcmp(s, "ws"))
		return 80;
	if (!strcmp(s, "https") || !strcmp(s, "wss"))
		return 443;
	if (!strcmp(s, "ftp"))
		return 21;
	return -1;
}

int mu_port_or_default(const mu_url *u) { return u->port >= 0 ? u->port : default_port(u->scheme); }

enum { SET_FRAGMENT = 1, SET_QUERY, SET_SQUERY, SET_PATH, SET_USERINFO, SET_C0 };

static bool in_set(unsigned char c, int set)
{
	if (c < 0x20 || c >= 0x7f)
		return true;
	switch (set) {
	case SET_C0:
		return false;
	case SET_FRAGMENT:
		return c == ' ' || c == '"' || c == '<' || c == '>' || c == '`';
	case SET_QUERY:
		return c == ' ' || c == '"' || c == '#' || c == '<' || c == '>';
	case SET_SQUERY:
		return c == ' ' || c == '"' || c == '#' || c == '<' || c == '>' || c == '\'';
	case SET_PATH:
		return in_set(c, SET_FRAGMENT) || c == '#' || c == '?' || c == '{' || c == '}';
	default:
		return in_set(c, SET_PATH) || c == '/' || c == ':' || c == ';' || c == '=' || c == '@' || c == '[' ||
		       c == '\\' || c == ']' || c == '^' || c == '|';
	}
}

static void enc(const char *s, size_t n, int set, mh_buf *out)
{
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if (in_set(c, set))
			mh_buf_putf(out, "%%%02X", c);
		else
			mh_buf_putc(out, (char)c);
	}
}

void mu_form_encode(const char *s, size_t n, mh_buf *out)
{
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '*' ||
		    c == '-' || c == '.' || c == '_')
			mh_buf_putc(out, (char)c);
		else if (c == ' ')
			mh_buf_putc(out, '+');
		else
			mh_buf_putf(out, "%%%02X", c);
	}
}

static int hexv(char c)
{
	return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* ---- hôte ---- */

/* Nombre d'une partie d'IPv4 (0x hexadécimal, 0 octal, sinon décimal) : 0, -1 invalide. */
static int ipv4_number(const char *s, size_t n, uint64_t *out)
{
	int base = 10;
	if (n >= 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
		base = 16;
		s += 2;
		n -= 2;
	} else if (n >= 2 && s[0] == '0') {
		base = 8;
		s++;
		n--;
	}
	uint64_t v = 0;
	for (size_t i = 0; i < n; i++) {
		int d = hexv(s[i]);
		if (d < 0 || d >= base)
			return -1;
		v = v * (uint64_t)base + (uint64_t)d;
		if (v > UINT32_MAX * 256ull)
			v = UINT32_MAX * 256ull; /* au-delà de toute borne */
	}
	*out = v;
	return 0;
}

/* ends_in_a_number : dernière partie (après un point final retiré) faite de chiffres ou 0x… */
static bool ends_in_number(const char *s, size_t n)
{
	if (n && s[n - 1] == '.')
		n--;
	size_t st = n;
	while (st > 0 && s[st - 1] != '.')
		st--;
	const char *p = s + st;
	size_t l = n - st;
	if (l == 0)
		return false;
	bool digits = true;
	for (size_t i = 0; i < l; i++)
		if (p[i] < '0' || p[i] > '9')
			digits = false;
	if (digits)
		return true;
	if (l >= 2 && p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
		for (size_t i = 2; i < l; i++)
			if (hexv(p[i]) < 0)
				return false;
		return true;
	}
	return false;
}

static int parse_ipv4(const char *s, size_t n, mh_buf *out)
{
	if (n && s[n - 1] == '.')
		n--;
	uint64_t parts[4];
	size_t np = 0, st = 0;
	for (size_t i = 0; i <= n; i++) {
		if (i == n || s[i] == '.') {
			if (np == 4 || i == st)
				return -1;
			if (ipv4_number(s + st, i - st, &parts[np]) != 0)
				return -1;
			np++;
			st = i + 1;
		}
	}
	for (size_t i = 0; i + 1 < np; i++)
		if (parts[i] > 255)
			return -1;
	uint64_t lim = 1ull << (8 * (5 - np));
	if (parts[np - 1] >= lim)
		return -1;
	uint64_t v = parts[np - 1];
	for (size_t i = 0; i + 1 < np; i++)
		v += parts[i] << (8 * (3 - i));
	mh_buf_putf(out, "%u.%u.%u.%u", (unsigned)(v >> 24) & 255, (unsigned)(v >> 16) & 255, (unsigned)(v >> 8) & 255,
		    (unsigned)v & 255);
	return 0;
}

static int parse_ipv6(const char *s, size_t n, mh_buf *out)
{
	char t[64];
	unsigned char a[16];
	if (n >= sizeof t)
		return -1;
	memcpy(t, s, n);
	t[n] = 0;
	if (inet_pton(AF_INET6, t, a) != 1)
		return -1;
	unsigned p[8];
	for (int i = 0; i < 8; i++)
		p[i] = (unsigned)a[2 * i] << 8 | a[2 * i + 1];
	int best = -1, bl = 0;
	for (int i = 0; i < 8;) {
		if (p[i] == 0) {
			int j = i;
			while (j < 8 && p[j] == 0)
				j++;
			if (j - i > bl && j - i >= 2) {
				best = i;
				bl = j - i;
			}
			i = j;
		} else
			i++;
	}
	mh_buf_putc(out, '[');
	for (int i = 0; i < 8; i++) {
		if (i == best) {
			mh_buf_puts(out, i == 0 ? "::" : ":");
			i += bl - 1;
			continue;
		}
		mh_buf_putf(out, "%x%s", p[i], i < 7 ? ":" : "");
	}
	mh_buf_putc(out, ']');
	return 0;
}

static bool forbidden_host(unsigned char c)
{
	return c == 0 || c == '\t' || c == '\n' || c == '\r' || c == ' ' || c == '#' || c == '/' || c == ':' ||
	       c == '<' || c == '>' || c == '?' || c == '@' || c == '[' || c == '\\' || c == ']' || c == '^' ||
	       c == '|';
}

static int parse_host(const char *s, size_t n, bool special, mh_buf *out)
{
	if (n && s[0] == '[') {
		if (s[n - 1] != ']')
			return -1;
		return parse_ipv6(s + 1, n - 2, out);
	}
	if (!special) {
		for (size_t i = 0; i < n; i++)
			if (forbidden_host((unsigned char)s[i]))
				return -1;
		enc(s, n, SET_C0, out);
		return 0;
	}
	mh_buf d;
	mh_buf_init(&d, 0);
	for (size_t i = 0; i < n; i++) {
		if (s[i] == '%' && i + 2 < n + 0 && hexv(s[i + 1]) >= 0 && hexv(s[i + 2]) >= 0) {
			mh_buf_putc(&d, (char)(hexv(s[i + 1]) * 16 + hexv(s[i + 2])));
			i += 2;
		} else
			mh_buf_putc(&d, s[i]);
	}
	if (mh_buf_failed(&d) || d.len == 0) {
		mh_buf_free(&d);
		return -1;
	}
	for (size_t i = 0; i < d.len; i++) {
		unsigned char c = (unsigned char)d.data[i];
		if (c >= 0x80 || c < 0x20 || c == 0x7f || forbidden_host(c) || c == '%') {
			mh_buf_free(&d); /* non ASCII (IDNA) : refusé, écart connu */
			return -1;
		}
		if (c >= 'A' && c <= 'Z')
			d.data[i] = (char)(c + 32);
	}
	int rc = 0;
	if (ends_in_number(d.data, d.len))
		rc = parse_ipv4(d.data, d.len, out);
	else
		mh_buf_put(out, d.data, d.len);
	mh_buf_free(&d);
	return rc;
}

/* ---- chemin ---- */

static bool is_dot(const char *s, size_t n)
{
	return (n == 1 && s[0] == '.') || (n == 3 && s[0] == '%' && s[1] == '2' && (s[2] == 'e' || s[2] == 'E'));
}

static bool is_dotdot(const char *s, size_t n)
{
	if (n == 2)
		return s[0] == '.' && s[1] == '.';
	if (n == 4)
		return (s[0] == '.' && is_dot(s + 1, 3)) || (is_dot(s, 3) && s[3] == '.');
	if (n == 6)
		return is_dot(s, 3) && is_dot(s + 3, 3);
	return false;
}

/* Segments de `in` ajoutés à la liste (chaque élément codé), « . » et « .. » appliqués. */
typedef struct {
	char **seg;
	size_t n, cap;
} segs;

static void segs_free(segs *g)
{
	for (size_t i = 0; i < g->n; i++)
		free(g->seg[i]);
	free(g->seg);
	g->seg = nullptr;
	g->n = g->cap = 0;
}

static int segs_push(segs *g, const char *s, size_t n)
{
	if (g->n == g->cap) {
		size_t nc = g->cap ? g->cap * 2 : 8;
		char **q = realloc(g->seg, nc * sizeof *q);
		if (!q)
			return -1;
		g->seg = q;
		g->cap = nc;
	}
	g->seg[g->n] = dup_n(s, n);
	if (!g->seg[g->n])
		return -1;
	g->n++;
	return 0;
}

static int path_add(segs *g, const char *in, size_t n, bool special)
{
	size_t st = 0;
	for (size_t i = 0; i <= n; i++) {
		bool sep = i == n || in[i] == '/' || (special && in[i] == '\\');
		if (!sep)
			continue;
		const char *s = in + st;
		size_t l = i - st;
		bool last = i == n;
		if (is_dotdot(s, l)) {
			if (g->n) {
				free(g->seg[g->n - 1]);
				g->n--;
			}
			if (last && segs_push(g, "", 0) != 0)
				return -1;
		} else if (is_dot(s, l)) {
			if (last && segs_push(g, "", 0) != 0)
				return -1;
		} else {
			mh_buf e;
			mh_buf_init(&e, 0);
			enc(s, l, SET_PATH, &e);
			if (mh_buf_failed(&e) || segs_push(g, e.data ? e.data : "", e.len) != 0) {
				mh_buf_free(&e);
				return -1;
			}
			mh_buf_free(&e);
		}
		st = i + 1;
	}
	return 0;
}

static char *segs_join(const segs *g)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	if (g->n == 0)
		mh_buf_putc(&b, '/');
	for (size_t i = 0; i < g->n; i++) {
		mh_buf_putc(&b, '/');
		mh_buf_puts(&b, g->seg[i]);
	}
	return steal(&b);
}

/* Segments d'un chemin écrit (« /a/b » → a, b). */
static int segs_of(segs *g, const char *path)
{
	if (!*path || !strcmp(path, "/"))
		return strcmp(path, "/") == 0 ? 0 : 0;
	const char *p = path[0] == '/' ? path + 1 : path;
	size_t st = 0, n = strlen(p);
	for (size_t i = 0; i <= n; i++)
		if (i == n || p[i] == '/') {
			if (segs_push(g, p + st, i - st) != 0)
				return -1;
			st = i + 1;
		}
	return 0;
}

/* ---- lecteur ---- */

static char *strip(const char *in)
{
	size_t n = strlen(in), a = 0, b = n;
	while (a < b && (unsigned char)in[a] <= 0x20)
		a++;
	while (b > a && (unsigned char)in[b - 1] <= 0x20)
		b--;
	char *r = malloc(b - a + 1);
	if (!r)
		return nullptr;
	size_t k = 0;
	for (size_t i = a; i < b; i++)
		if (in[i] != '\t' && in[i] != '\n' && in[i] != '\r')
			r[k++] = in[i];
	r[k] = 0;
	return r;
}

/* Requête et fragment après la position `p` (pointe sur « ? », « # » ou la fin). */
static int tail_parts(const char *p, bool special, mu_url *u)
{
	const char *h = strchr(p, '#');
	size_t ql = h ? (size_t)(h - p) : strlen(p);
	if (*p == '?') {
		mh_buf q;
		mh_buf_init(&q, 0);
		enc(p + 1, ql - 1, special ? SET_SQUERY : SET_QUERY, &q);
		u->has_query = true;
		u->query = steal(&q);
		if (!u->query)
			return -1;
	}
	if (h) {
		mh_buf f;
		mh_buf_init(&f, 0);
		enc(h + 1, strlen(h + 1), SET_FRAGMENT, &f);
		u->has_frag = true;
		u->frag = steal(&f);
		if (!u->frag)
			return -1;
	}
	return 0;
}

/* Autorité (après les barres) puis chemin, requête, fragment. */
static int parse_authority(const char *s, bool special, mu_url *u)
{
	size_t n = strcspn(s, special ? "/\\?#" : "/?#");
	const char *at = nullptr;
	for (size_t i = 0; i < n; i++)
		if (s[i] == '@')
			at = s + i;
	const char *hp = s;
	size_t hn = n;
	if (at) {
		const char *ui = s;
		size_t un = (size_t)(at - s);
		const char *colon = memchr(ui, ':', un);
		mh_buf b;
		mh_buf_init(&b, 0);
		enc(ui, colon ? (size_t)(colon - ui) : un, SET_USERINFO, &b);
		free(u->user);
		u->user = steal(&b);
		mh_buf_init(&b, 0);
		if (colon)
			enc(colon + 1, un - (size_t)(colon - ui) - 1, SET_USERINFO, &b);
		free(u->pass);
		u->pass = steal(&b);
		if (!u->user || !u->pass)
			return -1;
		hp = at + 1;
		hn = n - un - 1;
	}
	/* port : après le dernier « : » hors des crochets */
	const char *pc = nullptr;
	int depth = 0;
	for (size_t i = 0; i < hn; i++) {
		if (hp[i] == '[')
			depth = 1;
		else if (hp[i] == ']')
			depth = 0;
		else if (hp[i] == ':' && !depth)
			pc = hp + i;
	}
	size_t hl = pc ? (size_t)(pc - hp) : hn;
	if (special && hl == 0)
		return -1;
	mh_buf h;
	mh_buf_init(&h, 0);
	if (hl && parse_host(hp, hl, special, &h) != 0) {
		mh_buf_free(&h);
		return -1;
	}
	u->host = steal(&h);
	if (!u->host)
		return -1;
	u->has_host = true;
	u->port = -1;
	if (pc) {
		const char *ps = pc + 1;
		size_t pl = hn - hl - 1;
		if (pl) {
			long v = 0;
			for (size_t i = 0; i < pl; i++) {
				if (ps[i] < '0' || ps[i] > '9')
					return -1;
				v = v * 10 + (ps[i] - '0');
				if (v > 65535)
					return -1;
			}
			u->port = (int)v == default_port(u->scheme) ? -1 : (int)v;
		}
	}
	const char *rest = s + n;
	size_t pn = strcspn(rest, "?#");
	segs g = {0};
	if (path_add(&g, rest, pn, special) != 0) {
		segs_free(&g);
		return -1;
	}
	/* chemin vide : « / » pour un schéma spécial, rien sinon */
	if (pn == 0 && !special)
		u->path = dup_n("", 0);
	else
		u->path = nullptr;
	if (!u->path) {
		/* le premier segment (avant la première barre) est vide : retiré */
		if (g.n && g.seg[0][0] == 0 && pn && (rest[0] == '/' || (special && rest[0] == '\\'))) {
			free(g.seg[0]);
			memmove(g.seg, g.seg + 1, (g.n - 1) * sizeof *g.seg);
			g.n--;
		}
		u->path = segs_join(&g);
	}
	segs_free(&g);
	if (!u->path)
		return -1;
	return tail_parts(rest + pn, special, u);
}

static int finish_empty(mu_url *u)
{
	if (!u->user)
		u->user = dup_n("", 0);
	if (!u->pass)
		u->pass = dup_n("", 0);
	return u->user && u->pass ? 0 : -1;
}

int mu_parse(const char *input, const mu_url *base, mu_url *out)
{
	memset(out, 0, sizeof *out);
	out->port = -1;
	char *s = strip(input);
	if (!s)
		return -1;
	int rc = -1;
	size_t i = 0;
	bool scheme = false;
	if ((s[0] >= 'a' && s[0] <= 'z') || (s[0] >= 'A' && s[0] <= 'Z')) {
		i = 1;
		while ((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= 'A' && s[i] <= 'Z') || (s[i] >= '0' && s[i] <= '9') ||
		       s[i] == '+' || s[i] == '-' || s[i] == '.')
			i++;
		scheme = s[i] == ':';
	}
	if (scheme) {
		out->scheme = dup_n(s, i);
		if (!out->scheme)
			goto done;
		for (char *p = out->scheme; *p; p++)
			if (*p >= 'A' && *p <= 'Z')
				*p = (char)(*p + 32);
		out->special = is_special(out->scheme);
		const char *r = s + i + 1;
		if (out->special) {
			if (!strcmp(out->scheme, "file")) {
				/* file : hôte vide (ou « localhost ») sans hôte au sens de has_host ; les
				 * lettres de lecteur Windows et les adresses file relatives ne sont pas
				 * reprises (jamais une adresse du hub : refusée avant tout envoi) */
				if (base || finish_empty(out) != 0 || !(out->host = dup_n("", 0)))
					goto done;
				const char *p = r;
				if ((p[0] == '/' || p[0] == '\\') && (p[1] == '/' || p[1] == '\\')) {
					p += 2;
					size_t hn = strcspn(p, "/\\?#");
					if (hn) {
						mh_buf h;
						mh_buf_init(&h, 0);
						if (parse_host(p, hn, true, &h) != 0) {
							mh_buf_free(&h);
							goto done;
						}
						char *hs = steal(&h);
						if (!hs)
							goto done;
						if (!strcmp(hs, "localhost"))
							hs[0] = 0;
						free(out->host);
						out->host = hs;
						out->has_host = *hs != 0;
					}
					p += hn;
				}
				size_t pn = strcspn(p, "?#");
				segs g = {0};
				bool lead = pn && (p[0] == '/' || p[0] == '\\');
				if (path_add(&g, lead ? p + 1 : p, lead ? pn - 1 : pn, true) != 0) {
					segs_free(&g);
					goto done;
				}
				out->path = segs_join(&g);
				segs_free(&g);
				if (!out->path || tail_parts(p + pn, true, out) != 0)
					goto done;
				rc = 0;
				goto done;
			}
			if (base && !strcmp(base->scheme, out->scheme) && *r != '/' && *r != '\\') {
				/* « http:chemin » relatif à une base de même schéma */
				char *rel = strdup(r);
				mu_free(out);
				if (!rel)
					goto done;
				rc = mu_parse(rel, base, out);
				free(rel);
				goto done;
			}
			while (*r == '/' || *r == '\\')
				r++;
			if (finish_empty(out) != 0 || parse_authority(r, true, out) != 0)
				goto done;
			rc = 0;
			goto done;
		}
		if (finish_empty(out) != 0)
			goto done;
		if (r[0] == '/' && r[1] == '/') {
			if (parse_authority(r + 2, false, out) != 0)
				goto done;
			rc = 0;
			goto done;
		}
		size_t pn = strcspn(r, "?#");
		if (r[0] == '/') {
			segs g = {0};
			if (path_add(&g, r + 1, pn - 1, false) != 0) {
				segs_free(&g);
				goto done;
			}
			out->path = segs_join(&g);
			segs_free(&g);
		} else {
			out->opaque = true;
			mh_buf p;
			mh_buf_init(&p, 0);
			enc(r, pn, SET_C0, &p);
			out->path = steal(&p);
		}
		if (!out->path || tail_parts(r + pn, false, out) != 0)
			goto done;
		rc = 0;
		goto done;
	}
	/* adresse relative */
	if (!base || base->opaque)
		goto done;
	out->scheme = strdup(base->scheme);
	if (!out->scheme)
		goto done;
	out->special = base->special;
	bool sp = base->special;
	if ((s[0] == '/' || (sp && s[0] == '\\')) && (s[1] == '/' || (sp && s[1] == '\\'))) {
		if (finish_empty(out) != 0 || parse_authority(s + 2, sp, out) != 0)
			goto done;
		rc = 0;
		goto done;
	}
	out->user = strdup(base->user);
	out->pass = strdup(base->pass);
	out->has_host = base->has_host;
	out->host = base->host ? strdup(base->host) : nullptr;
	out->port = base->port;
	if (!out->user || !out->pass || (base->host && !out->host))
		goto done;
	if (s[0] == '?' || s[0] == '#' || s[0] == 0) {
		out->path = strdup(base->path);
		if (!out->path)
			goto done;
		if (s[0] == 0 || s[0] == '#') {
			out->has_query = base->has_query;
			out->query = base->query ? strdup(base->query) : nullptr;
			if (base->query && !out->query)
				goto done;
		}
		if (s[0] == 0) {
			rc = 0;
			goto done;
		}
		if (tail_parts(s, sp, out) != 0)
			goto done;
		rc = 0;
		goto done;
	}
	size_t pn = strcspn(s, "?#");
	segs g = {0};
	if (s[0] == '/' || (sp && s[0] == '\\')) {
		if (path_add(&g, s + 1, pn - 1, sp) != 0) {
			segs_free(&g);
			goto done;
		}
	} else {
		if (segs_of(&g, base->path) != 0) {
			segs_free(&g);
			goto done;
		}
		if (g.n) {
			free(g.seg[g.n - 1]);
			g.n--;
		}
		if (path_add(&g, s, pn, sp) != 0) {
			segs_free(&g);
			goto done;
		}
	}
	out->path = segs_join(&g);
	segs_free(&g);
	if (!out->path || tail_parts(s + pn, sp, out) != 0)
		goto done;
	rc = 0;
done:
	free(s);
	if (rc != 0)
		mu_free(out);
	return rc;
}

void mu_write(const mu_url *u, mh_buf *out)
{
	mh_buf_puts(out, u->scheme);
	mh_buf_putc(out, ':');
	if (u->has_host) {
		mh_buf_puts(out, "//");
		if (*u->user || *u->pass) {
			mh_buf_puts(out, u->user);
			if (*u->pass) {
				mh_buf_putc(out, ':');
				mh_buf_puts(out, u->pass);
			}
			mh_buf_putc(out, '@');
		}
		mh_buf_puts(out, u->host);
		if (u->port >= 0)
			mh_buf_putf(out, ":%d", u->port);
	} else if (!strcmp(u->scheme, "file"))
		mh_buf_puts(out, "//"); /* hôte vide */
	else if (!u->opaque && u->path[0] == '/' && u->path[1] == '/')
		/* adresse sans hôte dont le chemin commence par un segment vide : « /. » devant, sans
		 * quoi la relecture y verrait un hôte (url, parse_path_start, « anarchist URL ») */
		mh_buf_puts(out, "/.");
	mh_buf_puts(out, u->path);
	if (u->has_query) {
		mh_buf_putc(out, '?');
		mh_buf_puts(out, u->query);
	}
	if (u->has_frag) {
		mh_buf_putc(out, '#');
		mh_buf_puts(out, u->frag);
	}
}

int mu_append_query(mu_url *u, const char *const *keys, const char *const *vals, const size_t *vlen, size_t n)
{
	mh_buf q;
	mh_buf_init(&q, 0);
	if (u->has_query)
		mh_buf_puts(&q, u->query);
	for (size_t i = 0; i < n; i++) {
		if (q.len)
			mh_buf_putc(&q, '&');
		mu_form_encode(keys[i], strlen(keys[i]), &q);
		mh_buf_putc(&q, '=');
		mu_form_encode(vals[i], vlen[i], &q);
	}
	char *nq = steal(&q);
	if (!nq)
		return -1;
	free(u->query);
	u->query = nq;
	u->has_query = *nq != 0 || (u->has_query && n == 0 && false);
	if (!*nq) {
		free(u->query);
		u->query = nullptr;
		u->has_query = false;
	}
	return 0;
}
