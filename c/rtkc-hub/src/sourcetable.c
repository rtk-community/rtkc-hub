/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Lecture de la sourcetable d'un caster SSR (crate ntrip : fetch_sourcetable, read_head,
 * read_sourcetable_body, parse_str_line) et classement des flux (api/engine.rs : str_category,
 * ssr_sourcetable).
 *
 * L'analyse est faite par des fonctions pures et incrémentales (fuzzées : fuzz/fuzz_engine.c) ; le
 * transport est une boucle libevent propre à la requête (TCP, ou TLS par bufferevent_openssl),
 * conduite pas à pas avec les délais du Rust : connexion 10 s, négociation TLS 10 s, en-têtes 15 s,
 * corps 60 s, le tout dans le délai global de la route (30 s).
 */
#include <arpa/inet.h>
#include <errno.h>
#include <event2/buffer.h>
#include <event2/bufferevent.h>
#include <event2/bufferevent_ssl.h>
#include <event2/event.h>
#include <netdb.h>
#include <openssl/err.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gnss_codec/gc_classify.h"
#include <sys/socket.h>
#include <time.h>

#include "engine.h"
#include "gnss_codec/gc_rs.h"
#include "text.h"

#include "mh_common.h"

#ifndef MH_NTRIP_VERSION
/* CARGO_PKG_VERSION de la crate ntrip (version de l'espace de travail). */
#define MH_NTRIP_VERSION MH_VERSION
#endif
/* ntrip::INTERNAL_USER_AGENT */
#define AGENT "NTRIP RtkcHub-internal/" MH_NTRIP_VERSION

/* MAX_LINE, MAX_SOURCETABLE */
#define MAX_LINE ((size_t)8 * 1024)
#define MAX_SOURCETABLE ((size_t)8 << 20)

/* ---------------------------------------------------------------- outils de texte */

/* String::from_utf8_lossy puis trim_end_matches(['\r', '\n']) */
static void lossy_line(const char *s, size_t n, mh_buf *out)
{
	while (n && (s[n - 1] == '\r' || s[n - 1] == '\n'))
		n--;
	/* les octets finaux CR/LF sont ASCII : les retirer avant ou après la conversion revient au même,
	 * sauf qu'une séquence invalide suivie de CR reste invalide dans les deux cas */
	if (mh_buf_reserve(out, 3 * n + 1) != 0)
		return;
	size_t ol;
	if (gc_utf8_lossy((const uint8_t *)s, n, out->data + out->len, out->cap - out->len, &ol) != 0) {
		out->failed = true;
		return;
	}
	out->len += ol;
	out->data[out->len] = '\0';
}

static bool starts(const char *s, size_t n, const char *p)
{
	size_t k = strlen(p);
	return n >= k && !memcmp(s, p, k);
}

static bool contains(const char *s, size_t n, const char *p)
{
	size_t k = strlen(p);
	for (size_t i = 0; i + k <= n; i++)
		if (!memcmp(s + i, p, k))
			return true;
	return false;
}

/* str::parse::<usize>() / u16 : « + » facultatif, chiffres décimaux, sans dépassement. */
static bool parse_uint(const char *s, size_t n, uint64_t max, uint64_t *out)
{
	if (n && s[0] == '+') {
		s++;
		n--;
	}
	if (!n)
		return false;
	uint64_t v = 0;
	for (size_t i = 0; i < n; i++) {
		if (s[i] < '0' || s[i] > '9')
			return false;
		unsigned d = (unsigned)(s[i] - '0');
		if (v > (max - d) / 10)
			return false;
		v = v * 10 + d;
	}
	*out = v;
	return true;
}

/* usize::from_str_radix(s, 16) */
static bool parse_hex(const char *s, size_t n, uint64_t *out)
{
	if (n && s[0] == '+') {
		s++;
		n--;
	}
	if (!n)
		return false;
	uint64_t v = 0;
	for (size_t i = 0; i < n; i++) {
		char c = s[i];
		int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
		if (d < 0 || v > (UINT64_MAX >> 4))
			return false;
		v = (v << 4) | (uint64_t)d;
	}
	*out = v;
	return true;
}

/* read_line_limited(r, max) sur un tampon : 1 et la ligne [0, *ll) (fin de ligne comprise) en
 * consommant *used octets ; 0 il en faut plus ; 2 fin de flux sans octet (None) ; -1 ligne trop
 * longue. */
static int take_line(const char *b, size_t n, bool eof, size_t max, size_t *used)
{
	size_t lim = n < max ? n : max;
	const char *nl = memchr(b, '\n', lim);
	if (nl) {
		*used = (size_t)(nl - b) + 1;
		return 1;
	}
	if (n >= max)
		return -1;
	if (!eof)
		return 0;
	if (!n)
		return 2;
	*used = n;
	return 1;
}

static void err_line(mh_buf *err, size_t max)
{
	mh_buf_putf(err, "réponse inattendue du caster : ligne de plus de %zu octets", max);
}

/* ---------------------------------------------------------------- en-tête (read_head) */

int mh_srctab_head_parse(const char *buf, size_t n, bool eof, mh_srctab_head *h, size_t *used, mh_buf *err)
{
	/* état : h->status == -1 au départ (première ligne attendue), puis en-têtes */
	size_t pos = 0;
	*used = 0;
	mh_buf line;
	mh_buf_init(&line, 0);
	int rc = 0;
	for (;;) {
		size_t u;
		int t = take_line(buf + pos, n - pos, eof, MAX_LINE, &u);
		if (t == 0)
			break;
		if (t == -1) {
			err_line(err, MAX_LINE);
			rc = -1;
			break;
		}
		if (t == 2) {
			mh_buf_puts(err, "réponse inattendue du caster : connexion fermée par le caster");
			rc = -1;
			break;
		}
		line.len = 0;
		if (line.data)
			line.data[0] = '\0';
		lossy_line(buf + pos, u, &line);
		pos += u;
		*used = pos;
		if (mh_buf_failed(&line)) {
			mh_buf_puts(err, "mémoire");
			rc = -1;
			break;
		}
		const char *l = line.data ? line.data : "";
		size_t ln = line.len;
		if (h->status < 0) {
			*h = (mh_srctab_head){0};
			if (starts(l, ln, "ICY 200")) {
				h->status = 200;
				rc = 1;
				break;
			}
			if (starts(l, ln, "SOURCETABLE 200")) {
				h->status = 200;
				h->sourcetable = true;
			} else if (starts(l, ln, "HTTP/1.")) {
				h->http11 = starts(l, ln, "HTTP/1.1 ");
				/* rest.get(2..5).and_then(|s| s.parse().ok()) */
				const char *rest = l + 7;
				size_t rn = ln - 7;
				uint64_t st = 0;
				bool bound = rn >= 5 && ((unsigned char)rest[2] & 0xc0) != 0x80 &&
					     (rn == 5 || ((unsigned char)rest[5] & 0xc0) != 0x80);
				if (!(bound && parse_uint(rest + 2, 3, 65535, &st)))
					st = 0;
				h->status = (int)st;
			} else if (starts(l, ln, "ERROR - Bad Password") || contains(l, ln, "401")) {
				mh_buf_puts(err, "authentification refusée (401)");
				rc = -1;
				break;
			} else if (starts(l, ln, "ERROR - Mount Point Taken")) {
				mh_buf_puts(err, "point de montage déjà alimenté (409)");
				rc = -1;
				break;
			} else {
				mh_buf_puts(err, "réponse inattendue du caster : ");
				mh_buf_put(err, l, ln);
				rc = -1;
				break;
			}
			continue;
		}
		if (!ln) {
			rc = 1;
			break;
		}
		const char *col = memchr(l, ':', ln);
		if (!col)
			continue;
		size_t ka, kl, va, vl;
		mh_trim_unicode(l, (size_t)(col - l), &ka, &kl);
		mh_trim_unicode(col + 1, ln - (size_t)(col - l) - 1, &va, &vl);
		const char *k = l + ka, *v = col + 1 + va;
		bool tr = kl == 17, cl = kl == 14, ct = kl == 12;
		const char *names[3] = {"transfer-encoding", "content-length", "content-type"};
		int which = -1;
		for (int w = 0; w < 3 && which < 0; w++) {
			if (!((w == 0 && tr) || (w == 1 && cl) || (w == 2 && ct)))
				continue;
			bool eq = true;
			for (size_t i = 0; i < kl && eq; i++) {
				char ch = k[i];
				if (ch >= 'A' && ch <= 'Z')
					ch = (char)(ch + 32);
				eq = ch == names[w][i];
			}
			if (eq)
				which = w;
		}
		if (which == 0) {
			bool ch = vl == 7;
			for (size_t i = 0; i < vl && ch; i++) {
				char x = v[i];
				if (x >= 'A' && x <= 'Z')
					x = (char)(x + 32);
				ch = x == "chunked"[i];
			}
			h->chunked = ch;
		} else if (which == 1) {
			uint64_t cv;
			h->has_length = parse_uint(v, vl, SIZE_MAX, &cv);
			h->content_length = h->has_length ? (size_t)cv : 0;
		} else if (which == 2 && contains(v, vl, "sourcetable")) {
			h->sourcetable = true;
		}
	}
	mh_buf_free(&line);
	return rc;
}

/* ---------------------------------------------------------------- corps (read_sourcetable_body) */

/* « ENDSOURCETABLE » en début de ligne dans b (has_end_marker) */
static bool has_end_marker(const char *b, size_t n)
{
	static const char END[] = "ENDSOURCETABLE";
	size_t k = sizeof END - 1;
	for (size_t i = 0; i + k <= n; i++)
		if (!memcmp(b + i, END, k) && (i == 0 || b[i - 1] == '\n'))
			return true;
	return false;
}


static void too_big(mh_buf *err)
{
	mh_buf_putf(err, "réponse inattendue du caster : sourcetable de plus de %zu octets", MAX_SOURCETABLE);
}

/* Avance d'un pas : 1 fini, 0 il faut plus d'octets, -1 erreur. */
int mh_srctab_body_step(const char *buf, size_t n, bool eof, const mh_srctab_head *h, mh_srctab_body *s, mh_buf *body,
		       size_t *used, mh_buf *err)
{
	size_t pos = 0;
	*used = 0;
	mh_buf line;
	mh_buf_init(&line, 0);
	int rc = 0;
	if (h->chunked) {
		for (;;) {
			if (s->stage == 2) {
				size_t take = n - pos < s->left ? n - pos : s->left;
				mh_buf_put(body, buf + pos, take);
				pos += take;
				s->left -= take;
				*used = pos;
				if (s->left) {
					if (eof) {
						mh_buf_puts(err, "early eof"); /* tokio : read_exact */
						rc = -1;
					}
					break;
				}
				size_t from = s->start >= 16 ? s->start - 16 : 0;
				s->stage = 1;
				if (has_end_marker(body->data + from, body->len - from)) {
					rc = 1;
					break;
				}
				continue;
			}
			size_t u;
			int t = take_line(buf + pos, n - pos, eof, 1024, &u);
			if (t == 0)
				break;
			if (t == -1) {
				err_line(err, 1024);
				rc = -1;
				break;
			}
			if (t == 2) {
				rc = 1;
				break;
			}
			line.len = 0;
			lossy_line(buf + pos, u, &line);
			pos += u;
			*used = pos;
			if (mh_buf_failed(&line)) {
				mh_buf_puts(err, "mémoire");
				rc = -1;
				break;
			}
			size_t a, l;
			mh_trim_unicode(line.data ? line.data : "", line.len, &a, &l);
			if (!l)
				continue;
			const char *tl = line.data + a;
			const char *semi = memchr(tl, ';', l);
			size_t fa, fl;
			mh_trim_unicode(tl, semi ? (size_t)(semi - tl) : l, &fa, &fl);
			uint64_t size;
			if (!parse_hex(tl + fa, fl, &size)) {
				mh_buf_puts(err, "réponse inattendue du caster : taille de bloc invalide : ");
				mh_buf_put(err, tl, l);
				rc = -1;
				break;
			}
			if (size == 0) {
				rc = 1;
				break;
			}
			if (size > MAX_SOURCETABLE - body->len) {
				too_big(err);
				rc = -1;
				break;
			}
			s->stage = 2;
			s->left = (size_t)size;
			s->start = body->len;
		}
	} else if (h->has_length) {
		if (h->content_length > MAX_SOURCETABLE) {
			too_big(err);
			rc = -1;
		} else {
			size_t want = h->content_length - body->len;
			size_t take = n < want ? n : want;
			mh_buf_put(body, buf, take);
			pos = take;
			*used = pos;
			if (body->len == h->content_length) {
				rc = 1;
			} else if (eof) {
				/* RFC 9112 § 6.3, point 6 : le corps HTTP/1.1 délimité par sa taille est incomplet. */
				if (h->http11) {
					mh_buf_putf(err, "sourcetable tronquée : %zu octets reçus sur %zu annoncés",
					            body->len, h->content_length);
					rc = -1;
				} else {
					/* Compatibilité avec les anciennes sourcetables. */
					rc = 1;
				}
			}
		}
	} else {
		for (;;) {
			size_t u;
			int t = take_line(buf + pos, n - pos, eof, MAX_LINE, &u);
			if (t == 0)
				break;
			if (t == -1) {
				err_line(err, MAX_LINE);
				rc = -1;
				break;
			}
			if (t == 2) {
				rc = 1;
				break;
			}
			line.len = 0;
			lossy_line(buf + pos, u, &line);
			pos += u;
			*used = pos;
			if (mh_buf_failed(&line)) {
				mh_buf_puts(err, "mémoire");
				rc = -1;
				break;
			}
			if (body->len + line.len + 1 > MAX_SOURCETABLE) {
				too_big(err);
				rc = -1;
				break;
			}
			mh_buf_put(body, line.data ? line.data : "", line.len);
			mh_buf_putc(body, '\n');
			if (starts(line.data ? line.data : "", line.len, "ENDSOURCETABLE")) {
				rc = 1;
				break;
			}
		}
	}
	mh_buf_free(&line);
	if (rc >= 0 && mh_buf_failed(body)) {
		mh_buf_puts(err, "mémoire");
		rc = -1;
	}
	return rc;
}

int mh_srctab_body_parse(const char *buf, size_t n, bool eof, const mh_srctab_head *h, mh_buf *body, mh_buf *err)
{
	/* Analyse en une fois (essais, fuzz) : le tampon entier, fin de flux comprise si `eof`. */
	mh_srctab_body s = {.stage = 1};
	size_t used;
	return mh_srctab_body_step(buf, n, eof, h, &s, body, &used, err);
}

/* ---------------------------------------------------------------- lignes STR et classement */

bool mh_srctab_parse_str_line(const char *line, size_t n, mh_strline *out)
{
	size_t a, l;
	mh_trim_unicode(line, n, &a, &l);
	const char *s = line + a;
	*out = (mh_strline){0};
	size_t nf = 0, st = 0;
	for (size_t i = 0; i <= l; i++) {
		if (i == l || s[i] == ';') {
			if (nf < 19) {
				out->f[nf] = s + st;
				out->fl[nf] = i - st;
			}
			nf++;
			st = i + 1;
		}
	}
	if (nf < 12 || out->fl[0] != 3 || memcmp(out->f[0], "STR", 3))
		return false;
	out->nf = nf;
	for (size_t k = nf < 19 ? nf : 19; k < 19; k++) {
		out->f[k] = "";
		out->fl[k] = 0;
	}
	return true;
}

/* Messages de format_details : m.trim().split('(').next()?.trim().parse::<u16>().ok() */
static size_t messages(const mh_strline *s, uint16_t *v, size_t cap)
{
	const char *d = s->f[4];
	size_t n = s->fl[4], k = 0, st = 0;
	for (size_t i = 0; i <= n; i++) {
		if (i < n && d[i] != ',')
			continue;
		size_t a, l;
		mh_trim_unicode(d + st, i - st, &a, &l);
		const char *m = d + st + a;
		const char *p = memchr(m, '(', l);
		size_t a2, l2;
		mh_trim_unicode(m, p ? (size_t)(p - m) : l, &a2, &l2);
		uint64_t x;
		if (parse_uint(m + a2, l2, 65535, &x) && k < cap)
			v[k++] = (uint16_t)x;
		st = i + 1;
	}
	return k;
}

/* La période STR est exprimée en secondes. Garder les périodes représentables à la
 * milliseconde, avec le point décimal indépendant de la locale du serveur. */
static int64_t period_ms(const char *s, size_t n)
{
	size_t a, len;
	mh_trim_unicode(s, n, &a, &len);
	s += a;
	const char *dot = memchr(s, '.', len);
	uint64_t seconds, millis = 0;
	if (!parse_uint(s, dot ? (size_t)(dot - s) : len, UINT32_MAX, &seconds))
		return -1;
	if (dot) {
		const char *fraction = dot + 1;
		size_t digits = (size_t)(s + len - fraction);
		if (!digits)
			return -1;
		while (digits > 3 && fraction[digits - 1] == '0')
			digits--;
		if (digits > 3 || fraction[0] == '+' || !parse_uint(fraction, digits, 999, &millis))
			return -1;
		for (size_t i = digits; i < 3; i++)
			millis *= 10;
	}
	uint64_t ms = seconds * 1000 + millis;
	return ms ? (int64_t)ms : -1;
}

/* Le combiné IGS SSR du Hub est porté par le type RTCM 4076. */
static bool format_igs_ssr(const mh_strline *str)
{
	return str->fl[3] == sizeof "IGS SSR" - 1 && starts(str->f[3], str->fl[3], "IGS SSR");
}

/* Comparer uniquement une liste explicite. Le classement SSR, lui, peut exploiter
 * une liste partielle. Ici un élément illisible empêche de conclure à un écart. */
static json_t *announcements(const mh_strline *str)
{
	const char *d = str->f[4];
	bool igs = format_igs_ssr(str);
	size_t n = str->fl[4], start = 0;
	/* Zéro : type absent. Moins un : type annoncé, période inconnue ou contradictoire. */
	int64_t periods[4096] = {0};
	for (size_t i = 0; i <= n; i++) {
		if (i < n && d[i] != ',')
			continue;
		size_t a, len;
		mh_trim_unicode(d + start, i - start, &a, &len);
		const char *token = d + start + a;
		const char *paren = memchr(token, '(', len);
		int64_t ms = -1;
		if (paren) {
			size_t type_len = (size_t)(paren - token);
			const char *period = paren + 1;
			size_t period_len = len - type_len - 1;
			if (period_len < 2 || period[period_len - 1] != ')' ||
			    memchr(period, '(', period_len - 1) || memchr(period, ')', period_len - 1))
				return json_null();
			ms = period_ms(period, period_len - 1);
			len = type_len;
		}
		mh_trim_unicode(token, len, &a, &len);
		uint64_t type;
		if (!parse_uint(token + a, len, 4095, &type) || !type || (igs && type != 4076))
			return json_null();
		periods[type] = !periods[type] || periods[type] == ms ? ms : -1;
		start = i + 1;
	}
	json_t *types = json_array(), *timings = json_object();
	if (!types || !timings)
		goto mem;
	for (size_t i = 1; i < sizeof periods / sizeof periods[0]; i++) {
		if (!periods[i])
			continue;
		if (json_array_append_new(types, json_integer((json_int_t)i)) != 0)
			goto mem;
		if (periods[i] > 0) {
			char key[sizeof "4095"];
			snprintf(key, sizeof key, "%u", (unsigned)i);
			if (json_object_set_new(timings, key, json_integer(periods[i])) != 0)
				goto mem;
		}
	}
	return json_pack("{s:o,s:o}", "announced_types", types, "announced_period_ms", timings);
mem:
	json_decref(types);
	json_decref(timings);
	return nullptr;
}

json_t *mh_srctab_announcements(const char *body, size_t n, const char *mp, size_t mpl)
{
	mh_strline found = {0};
	for (size_t i = 0; i < n;) {
		const char *line = body + i;
		const char *nl = memchr(line, '\n', n - i);
		size_t end = nl ? (size_t)(nl - body) : n;
		size_t a, len;
		mh_trim_unicode(line, end - i, &a, &len);
		line += a;
		if (len == sizeof "ENDSOURCETABLE" - 1 && starts(line, len, "ENDSOURCETABLE"))
			return found.nf ? announcements(&found) : json_null();
		if (len > 4 && starts(line, len, "STR;")) {
			const char *sep = memchr(line + 4, ';', len - 4);
			size_t name_len = sep ? (size_t)(sep - (line + 4)) : len - 4;
			if (name_len == mpl && !memcmp(line + 4, mp, mpl)) {
				if (found.nf || !mh_srctab_parse_str_line(line, len, &found))
					return json_null();
				/* Les numéros comparés sont ceux des en-têtes RTCM 3. */
				if (!starts(found.f[3], found.fl[3], "RTCM 3") &&
				    !starts(found.f[3], found.fl[3], "RTCM3") && !format_igs_ssr(&found))
					return json_null();
			}
		}
		i = end + 1;
	}
	return json_null();
}

const char *mh_str_category(const mh_strline *s)
{
	/* fmt = format.to_ascii_uppercase() */
	const char *f = s->f[3];
	size_t fn = s->fl[3];
	bool ssr_fmt = false, rtcm3 = false;
	for (size_t i = 0; i + 3 <= fn; i++) {
		char a = f[i], b = f[i + 1], c = f[i + 2];
		a = (char)(a >= 'a' && a <= 'z' ? a - 32 : a);
		b = (char)(b >= 'a' && b <= 'z' ? b - 32 : b);
		c = (char)(c >= 'a' && c <= 'z' ? c - 32 : c);
		if (a == 'S' && b == 'S' && c == 'R')
			ssr_fmt = true;
	}
	/* fmt.replace(' ', "").starts_with("RTCM3") */
	{
		static const char want[] = "RTCM3";
		size_t k = 0;
		for (size_t i = 0; i < fn && k < 5; i++) {
			char ch = f[i];
			if (ch == ' ')
				continue;
			ch = (char)(ch >= 'a' && ch <= 'z' ? ch - 32 : ch);
			if (ch != want[k])
				break;
			k++;
		}
		rtcm3 = k == 5;
	}
	/* au plus une entrée par virgule : la liste tient dans le texte */
	size_t cap = s->fl[4] / 1 + 1;
	uint16_t stackv[64];
	uint16_t *v = cap <= 64 ? stackv : malloc(cap * sizeof *v);
	if (!v)
		return "autre";
	size_t n = messages(s, v, cap);
	bool any_ssr = false, any_obs = false, any_eph = false;
	for (size_t i = 0; i < n; i++) {
		uint16_t m = v[i];
		any_ssr |= gc_type_ssr_ou_igs(m);
		any_obs |= gc_type_observation(m);
		any_eph |= m == 1019 || m == 1020 || m == 1041 || m == 1042 || m == 1044 || m == 1045 || m == 1046;
	}
	if (v != stackv)
		free(v);
	if (ssr_fmt || any_ssr)
		return "ssr";
	if (any_obs)
		return "obs";
	if (any_eph)
		return "eph";
	if (n == 0 && rtcm3)
		return "obs";
	return "autre";
}

static int rank(const char *cat)
{
	return !strcmp(cat, "ssr") ? 0 : !strcmp(cat, "eph") ? 1 : !strcmp(cat, "obs") ? 2 : 3;
}

typedef struct {
	json_t *v;
	int rank;
	const char *mp;
	size_t mpl, idx;
} item;

static int item_cmp(const void *pa, const void *pb)
{
	const item *a = pa, *b = pb;
	if (a->rank != b->rank)
		return a->rank < b->rank ? -1 : 1;
	size_t m = a->mpl < b->mpl ? a->mpl : b->mpl;
	int c = memcmp(a->mp, b->mp, m);
	if (c)
		return c;
	if (a->mpl != b->mpl)
		return a->mpl < b->mpl ? -1 : 1;
	/* tri stable (sort_by) */
	return a->idx < b->idx ? -1 : a->idx > b->idx;
}

json_t *mh_srctab_streams(const char *body, size_t n)
{
	item *it = nullptr;
	size_t ni = 0, cap = 0;
	bool ok = true;
	/* str::lines : coupure sur « \n » (le « \r » final est retiré par le trim de parse_str_line) */
	for (size_t st = 0; st < n && ok;) {
		const char *nl = memchr(body + st, '\n', n - st);
		size_t e = nl ? (size_t)(nl - body) : n;
		mh_strline s;
		if (mh_srctab_parse_str_line(body + st, e - st, &s)) {
			if (ni == cap) {
				size_t nc = cap ? cap * 2 : 64;
				item *x = realloc(it, nc * sizeof *x);
				if (!x) {
					ok = false;
					break;
				}
				it = x;
				cap = nc;
			}
			const char *cat = mh_str_category(&s);
			json_t *o = json_object();
			static const struct {
				const char *k;
				int f;
			} keys[] = {{"mountpoint", 1}, {"identifier", 2}, {"format", 3},  {"messages", 4},
				    {"nav_system", 6}, {"network", 7},	  {"country", 8}, {"generator", 13},
				    {"authentication", 15}};
			for (size_t k = 0; o && k < sizeof keys / sizeof keys[0]; k++)
				if (json_object_set_new(o, keys[k].k, json_stringn(s.f[keys[k].f], s.fl[keys[k].f])) != 0) {
					json_decref(o);
					o = nullptr;
				}
			if (o && json_object_set_new(o, "category", json_string(cat)) != 0) {
				json_decref(o);
				o = nullptr;
			}
			if (!o) {
				ok = false;
				break;
			}
			it[ni] = (item){o, rank(cat), s.f[1], s.fl[1], ni};
			ni++;
		}
		st = nl ? e + 1 : n;
	}
	json_t *arr = ok ? json_array() : nullptr;
	if (arr) {
		if (ni)
			qsort(it, ni, sizeof *it, item_cmp);
		for (size_t i = 0; i < ni; i++) {
			if (json_array_append_new(arr, it[i].v) != 0) {
				json_decref(arr);
				arr = nullptr;
				for (size_t j = i + 1; j < ni; j++)
					json_decref(it[j].v);
				break;
			}
		}
	} else {
		for (size_t i = 0; i < ni; i++)
			json_decref(it[i].v);
	}
	free(it);
	return arr;
}

/* ---------------------------------------------------------------- transport (libevent) */

typedef struct {
	struct event_base *base;
	struct bufferevent *bev;
	struct event *timer, *wev;
	bool fired, timeout, connected, eof, error, tls, writable;
	int err_no;
	unsigned long ssl_err;
} drv;

static void on_read(struct bufferevent *b, void *arg)
{
	(void)b;
	drv *d = arg;
	d->fired = true;
	event_base_loopbreak(d->base);
}

static void on_event(struct bufferevent *b, short what, void *arg)
{
	drv *d = arg;
	d->fired = true;
	if (what & BEV_EVENT_CONNECTED) {
		d->connected = true;
	} else if (what & BEV_EVENT_EOF) {
		d->eof = true;
	} else if (what & BEV_EVENT_ERROR) {
		d->error = true;
		d->err_no = EVUTIL_SOCKET_ERROR();
		if (d->tls)
			d->ssl_err = bufferevent_get_openssl_error(b);
	}
	event_base_loopbreak(d->base);
}

static void on_writable(evutil_socket_t fd, short what, void *arg)
{
	(void)fd;
	(void)what;
	drv *d = arg;
	d->fired = d->writable = true;
	event_base_loopbreak(d->base);
}

static void on_timer(evutil_socket_t fd, short what, void *arg)
{
	(void)fd;
	(void)what;
	drv *d = arg;
	d->timeout = true;
	event_base_loopbreak(d->base);
}

static double now_s(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

/* Attend un événement jusqu'à `deadline` (horloge monotone) : 0 (événement), 1 (délai). */
static int wait_until(drv *d, double deadline)
{
	d->fired = d->timeout = false;
	for (;;) {
		double left = deadline - now_s();
		if (left <= 0)
			return 1;
		struct timeval tv = {(time_t)left, (suseconds_t)((left - (double)(time_t)left) * 1e6)};
		if (event_add(d->timer, &tv) != 0)
			return 1;
		event_base_loop(d->base, EVLOOP_ONCE);
		event_del(d->timer);
		if (d->fired)
			return 0;
		if (d->timeout)
			return 1;
	}
}

/* io::Error d'un code système : « Connection refused (os error 111) » */
static void os_error(mh_buf *err, int e)
{
	char m[256];
	if (strerror_r(e, m, sizeof m) != 0)
		snprintf(m, sizeof m, "Unknown error %d", e);
	mh_buf_putf(err, "%s (os error %d)", m, e);
}

/* Erreur de lecture (connexion coupée, TLS) en message de NtripError::Io. */
static void read_error(drv *d, mh_buf *err)
{
	if (d->tls && d->ssl_err) {
		char m[256];
		ERR_error_string_n(d->ssl_err, m, sizeof m);
		mh_buf_putf(err, "%s", m);
	} else if (d->tls && !d->err_no) {
		/* fin de flux TLS sans close_notify (rustls) */
		mh_buf_puts(err, "peer closed connection without sending TLS close_notify: "
				 "https://docs.rs/rustls/latest/rustls/manual/_03_howto/index.html#unexpected-eof");
	} else {
		os_error(err, d->err_no);
	}
}

/* ssr::extra_ca puis tls_config : autorité privée ajoutée au magasin du contexte. 0, ou -1 et le
 * message (NtripError::Tls). */
static int load_extra_ca(SSL_CTX *ctx, mh_buf *err)
{
	const char *p = getenv("SSR_TLS_CA_FILE");
	if (!p || !*p)
		return 0;
	FILE *fp = fopen(p, "rb");
	if (!fp)
		return 0; /* lecture impossible : avertissement du Rust, autorités publiques seules */
	X509_STORE *st = SSL_CTX_get_cert_store(ctx);
	int n = 0;
	for (;;) {
		X509 *x = PEM_read_X509(fp, nullptr, nullptr, nullptr);
		if (!x)
			break;
		if (X509_STORE_add_cert(st, x) != 1) {
			X509_free(x);
			fclose(fp);
			ERR_clear_error();
			mh_buf_puts(err, "TLS : AC refusée");
			return -1;
		}
		X509_free(x);
		n++;
	}
	ERR_clear_error();
	fclose(fp);
	if (!n) {
		mh_buf_puts(err, "TLS : aucun certificat dans l'AC fournie");
		return -1;
	}
	return 0;
}

/* Connexion TCP non bloquante à une adresse (événement d'écriture de libevent) : 0 et le
 * descripteur, -1 et le code d'erreur, 1 délai (`deadline`). */
static int tcp_connect(drv *d, const struct addrinfo *a, double deadline, evutil_socket_t *out, int *e)
{
	evutil_socket_t fd = socket(a->ai_family, a->ai_socktype | SOCK_CLOEXEC, a->ai_protocol);
	if (fd < 0) {
		*e = errno;
		return -1;
	}
	if (evutil_make_socket_nonblocking(fd) != 0) {
		*e = errno;
		evutil_closesocket(fd);
		return -1;
	}
	if (connect(fd, a->ai_addr, a->ai_addrlen) == 0) {
		*out = fd;
		return 0;
	}
	if (errno != EINPROGRESS) {
		*e = errno;
		evutil_closesocket(fd);
		return -1;
	}
	d->wev = event_new(d->base, fd, EV_WRITE, on_writable, d);
	if (!d->wev || event_add(d->wev, nullptr) != 0) {
		*e = ENOMEM;
		if (d->wev)
			event_free(d->wev);
		d->wev = nullptr;
		evutil_closesocket(fd);
		return -1;
	}
	d->writable = false;
	int rc = 0;
	while (!d->writable) {
		if (wait_until(d, deadline)) {
			rc = 1;
			break;
		}
	}
	event_free(d->wev);
	d->wev = nullptr;
	if (rc == 1) {
		evutil_closesocket(fd);
		return 1;
	}
	int so = 0;
	socklen_t sl = sizeof so;
	if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &so, &sl) != 0)
		so = errno;
	if (so) {
		*e = so;
		evutil_closesocket(fd);
		return -1;
	}
	*out = fd;
	return 0;
}

static void status_error(int status, mh_buf *err)
{
	switch (status) {
	case 401:
		mh_buf_puts(err, "authentification refusée (401)");
		break;
	case 404:
		mh_buf_puts(err, "mountpoint inconnu ou inactif : le caster a renvoyé sa sourcetable");
		break;
	case 409:
		mh_buf_puts(err, "point de montage déjà alimenté (409)");
		break;
	default:
		mh_buf_putf(err, "réponse inattendue du caster : statut HTTP %d /", status);
	}
}

/* Connexion TLS par-dessus la bufferevent déjà connectée : 0, 1 (délai global) ou -1 (err). */
static int start_tls(drv *d, SSL_CTX **pctx, const char *h, double outer, mh_buf *err)
{
	SSL_CTX *ctx = *pctx = SSL_CTX_new(TLS_client_method());
	if (!ctx || SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION) != 1 ||
	    SSL_CTX_set_default_verify_paths(ctx) != 1) {
		mh_buf_puts(err, "TLS : contexte");
		return -1;
	}
	SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, nullptr);
	if (load_extra_ca(ctx, err) != 0)
		return -1;
	SSL *ssl = SSL_new(ctx);
	unsigned char ip[16];
	bool is_ip = inet_pton(AF_INET, h, ip) == 1 || inet_pton(AF_INET6, h, ip) == 1;
	if (!ssl || (is_ip ? X509_VERIFY_PARAM_set1_ip_asc(SSL_get0_param(ssl), h) != 1
			   : SSL_set1_host(ssl, h) != 1 || SSL_set_tlsext_host_name(ssl, h) != 1)) {
		SSL_free(ssl);
		mh_buf_putf(err, "TLS : nom de caster invalide : %s", h);
		return -1;
	}
	struct bufferevent *f =
		bufferevent_openssl_filter_new(d->base, d->bev, ssl, BUFFEREVENT_SSL_CONNECTING, BEV_OPT_CLOSE_ON_FREE);
	if (!f) {
		SSL_free(ssl);
		mh_buf_puts(err, "TLS : mémoire");
		return -1;
	}
	d->bev = f;
	d->tls = true;
	bufferevent_setcb(d->bev, on_read, nullptr, on_event, d);
	if (bufferevent_enable(d->bev, EV_READ | EV_WRITE) != 0) {
		mh_buf_puts(err, "TLS : mémoire");
		return -1;
	}
	double dl = now_s() + 10.0;
	while (!d->connected && !d->error && !d->eof) {
		if (wait_until(d, outer < dl ? outer : dl)) {
			if (now_s() >= outer)
				return 1;
			mh_buf_puts(err, "délai dépassé (négociation TLS)");
			return -1;
		}
	}
	if (!d->connected) {
		mh_buf_puts(err, "TLS : ");
		read_error(d, err);
		return -1;
	}
	return 0;
}

/* Lecture de la réponse : 0 (corps complet dans `body`), 1 (délai global) ou -1 (err). */
static int read_reply(drv *d, double outer, mh_buf *body, mh_buf *err)
{
	mh_srctab_head head = {.status = -1};
	mh_srctab_body bs = {.stage = 1};
	int phase = 0; /* 0 en-tête, 1 corps */
	double dl = now_s() + 15.0;
	for (;;) {
		struct evbuffer *ib = bufferevent_get_input(d->bev);
		size_t avail = evbuffer_get_length(ib);
		const char *p = avail ? (const char *)evbuffer_pullup(ib, -1) : "";
		size_t used = 0;
		int r = phase == 0 ? mh_srctab_head_parse(p, avail, d->eof, &head, &used, err)
				   : mh_srctab_body_step(p, avail, d->eof, &head, &bs, body, &used, err);
		if (used)
			evbuffer_drain(ib, used);
		if (r < 0)
			return -1;
		if (r == 0 && d->error) {
			read_error(d, err);
			return -1;
		}
		if (r == 1 && phase == 0) {
			if (head.status != 200) {
				status_error(head.status, err);
				return -1;
			}
			phase = 1;
			dl = now_s() + 60.0;
			continue;
		}
		if (r == 1)
			return 0;
		if (wait_until(d, outer < dl ? outer : dl)) {
			if (now_s() >= outer)
				return 1;
			mh_buf_puts(err, phase == 0 ? "délai dépassé (en-têtes)" : "délai dépassé (sourcetable)");
			return -1;
		}
	}
}

int mh_srctab_fetch_sourcetable(const char *host, size_t hl, uint16_t port, bool tls, double outer_s, mh_buf *body,
			       mh_buf *err)
{
	return mh_srctab_fetch_sourcetable_agent(host, hl, port, tls, outer_s, AGENT, body, err);
}

int mh_srctab_fetch_sourcetable_agent(const char *host, size_t hl, uint16_t port, bool tls, double outer_s,
				     const char *agent, mh_buf *body, mh_buf *err)
{
	double outer = now_s() + outer_s;
	/* check_request : le nom du caster (l'agent est sûr, aucun identifiant) */
	for (size_t i = 0; i < hl; i++)
		if ((unsigned char)host[i] < 0x20 || host[i] == 0x7f) {
			mh_buf_puts(err, "requête refusée : le nom du caster contient un caractère interdit (fin de ligne, "
					 "contrôle)");
			return -1;
		}
	char h[256];
	if (hl >= sizeof h) {
		mh_buf_puts(err, "connexion impossible : nom de caster trop long");
		return -1;
	}
	memcpy(h, host, hl);
	h[hl] = '\0';
	drv d = {0};
	SSL_CTX *ctx = nullptr;
	struct addrinfo *res = nullptr;
	int rc = -1;
	d.base = event_base_new();
	if (!d.base || !(d.timer = evtimer_new(d.base, on_timer, &d))) {
		mh_buf_puts(err, "mémoire");
		goto out;
	}
	/* ---- connexion TCP (10 s), adresses essayées dans l'ordre ---- */
	double dl = now_s() + 10.0;
	double lim = outer < dl ? outer : dl;
	char ps[8];
	snprintf(ps, sizeof ps, "%u", (unsigned)port);
	struct addrinfo hints = {.ai_socktype = SOCK_STREAM};
	int g = getaddrinfo(h, ps, &hints, &res);
	if (g != 0 || !res) {
		mh_buf_putf(err, "connexion impossible à %s:%u : ", h, (unsigned)port);
		if (g == EAI_SYSTEM)
			os_error(err, errno);
		else if (g)
			mh_buf_putf(err, "failed to lookup address information: %s", gai_strerror(g));
		else
			mh_buf_puts(err, "could not resolve to any addresses");
		goto out;
	}
	evutil_socket_t fd = -1;
	int last = 0;
	for (struct addrinfo *a = res; a && fd < 0; a = a->ai_next) {
		int t = tcp_connect(&d, a, lim, &fd, &last);
		if (t == 1) {
			if (now_s() >= outer)
				rc = 1;
			else
				mh_buf_puts(err, "délai dépassé (connexion)");
			goto out;
		}
	}
	if (fd < 0) {
		mh_buf_putf(err, "connexion impossible à %s:%u : ", h, (unsigned)port);
		os_error(err, last);
		goto out;
	}
	d.bev = bufferevent_socket_new(d.base, fd, BEV_OPT_CLOSE_ON_FREE);
	if (!d.bev) {
		evutil_closesocket(fd);
		mh_buf_puts(err, "mémoire");
		goto out;
	}
	bufferevent_setcb(d.bev, on_read, nullptr, on_event, &d);
	if (tls && (rc = start_tls(&d, &ctx, h, outer, err)) != 0)
		goto out;
	rc = -1;
	/* ---- requête (sans identifiants : une sourcetable est publique) ---- */
	mh_buf req;
	mh_buf_init(&req, 0);
	mh_buf_putf(&req, "GET / HTTP/1.1\r\nHost: %s\r\nUser-Agent: %s\r\nNtrip-Version: Ntrip/2.0\r\n"
			  "Connection: close\r\n\r\n",
		    h, agent);
	if (mh_buf_failed(&req) || bufferevent_write(d.bev, req.data, req.len) != 0 ||
	    bufferevent_enable(d.bev, EV_READ | EV_WRITE) != 0) {
		mh_buf_free(&req);
		mh_buf_puts(err, "mémoire");
		goto out;
	}
	mh_buf_free(&req);
	rc = read_reply(&d, outer, body, err);
out:
	if (d.bev)
		bufferevent_free(d.bev);
	if (d.timer)
		event_free(d.timer);
	if (d.base)
		event_base_free(d.base);
	if (res)
		freeaddrinfo(res);
	SSL_CTX_free(ctx);
	if (rc != 0)
		return rc;
	/* String::from_utf8_lossy du corps */
	mh_buf lb;
	mh_buf_init(&lb, 0);
	if (mh_buf_reserve(&lb, 3 * body->len + 1) == 0) {
		size_t ol;
		if (gc_utf8_lossy((const uint8_t *)(body->data ? body->data : ""), body->len, lb.data, lb.cap, &ol) == 0) {
			lb.len = ol;
			lb.data[ol] = '\0';
			mh_buf_free(body);
			*body = lb;
			return 0;
		}
	}
	mh_buf_free(&lb);
	mh_buf_puts(err, "mémoire");
	return -1;
}
