/*
 * Rapports d'erreur (crates/hub/src/reports.rs) : expurgation des textes (scrub : secrets dans
 * les adresses, jetons et mots de passe, phrases NMEA, adresses IPv4 publiques), du contexte
 * (scrub_context), empreinte de regroupement (fingerprint). Comparé à l'oracle Rust
 * (tools/compare_reports.py). Les textes sont de l'UTF-8 valide.
 */
#include "reports.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <openssl/evp.h>

#include "json.h"
#include "text.h"

#include "mh_common.h"

/* Caractère UTF-8 à s[0..n) : point de code et longueur. */
static uint32_t dec(const char *s, size_t n, size_t *len)
{
	const unsigned char *u = (const unsigned char *)s;
	unsigned char c = u[0];
	size_t k = c < 0x80 ? 0 : c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3;
	if (k >= n) {
		*len = 1;
		return 0xfffd;
	}
	uint32_t v = k == 0 ? c : k == 1 ? (c & 0x1fu) : k == 2 ? (c & 0x0fu) : (c & 0x07u);
	for (size_t i = 1; i <= k; i++)
		v = (v << 6) | (u[i] & 0x3fu);
	*len = k + 1;
	return v;
}

static bool is_ws(uint32_t c)
{
	return mh_uni_space(c);
}

static bool is_digit(char c)
{
	return c >= '0' && c <= '9';
}

static bool is_alnum(char c)
{
	return is_digit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static char lower(char c)
{
	return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
}

static bool ends_with_ci(const char *s, size_t n, const char *suf)
{
	size_t m = strlen(suf);
	if (n < m)
		return false;
	for (size_t i = 0; i < m; i++)
		if (lower(s[n - m + i]) != suf[i])
			return false;
	return true;
}

static bool eq_ci(const char *s, size_t n, const char *w)
{
	return strlen(w) == n && ends_with_ci(s, n, w);
}

static bool contains(const char *s, size_t n, const char *w)
{
	size_t m = strlen(w);
	for (size_t i = 0; i + m <= n; i++)
		if (!memcmp(s + i, w, m))
			return true;
	return false;
}

/* ---- mask_url_secrets ---- */

static bool url_stop(uint32_t c)
{
	return is_ws(c) || (c < 0x80 && strchr("&#)\"'<>,;", (int)c) && c != 0);
}

static const char *const URL_KEYS[9] = {"password", "passwd", "pwd", "pass", "secret", "token", "key", "mdp", "user"};

static void mask_url_secrets(const char *s, size_t n, mh_buf *out)
{
	mh_buf a;
	mh_buf_init(&a, 0);
	size_t i = 0;
	for (;;) {
		/* rest.find("://") */
		size_t f = SIZE_MAX;
		for (size_t k = i; k + 3 <= n; k++)
			if (s[k] == ':' && s[k + 1] == '/' && s[k + 2] == '/') {
				f = k;
				break;
			}
		if (f == SIZE_MAX)
			break;
		mh_buf_put(&a, s + i, f + 3 - i);
		i = f + 3;
		size_t end = n;
		for (size_t k = i; k < n;) {
			size_t l;
			uint32_t c = dec(s + k, n - k, &l);
			if (url_stop(c) || c == '/' || c == '?') {
				end = k;
				break;
			}
			k += l;
		}
		size_t at = SIZE_MAX;
		for (size_t k = i; k < end; k++)
			if (s[k] == '@')
				at = k;
		if (at != SIZE_MAX) {
			mh_buf_puts(&a, "[masqué]@");
			i = at + 1;
		}
	}
	mh_buf_put(&a, s + i, n - i);
	/* Paramètres sensibles après « ? » ou « & » */
	const char *src = a.data ? a.data : "";
	size_t m = a.len;
	i = 0;
	while (i < m) {
		char c = src[i];
		size_t l;
		dec(src + i, m - i, &l);
		mh_buf_put(out, src + i, l);
		i += l;
		if (c != '?' && c != '&')
			continue;
		const char *eqp = memchr(src + i, '=', m - i);
		if (!eqp)
			continue;
		size_t eq = (size_t)(eqp - (src + i));
		bool ok = eq > 0;
		for (size_t k = 0; ok && k < eq; k++) {
			/* k.chars().all(alnum | _ | -) sur le texte en minuscules ASCII */
			char ch = src[i + k];
			ok = is_alnum(ch) || ch == '_' || ch == '-';
		}
		bool key = false;
		for (size_t k = 0; ok && !key && k < 9; k++)
			key = ends_with_ci(src + i, eq, URL_KEYS[k]);
		if (!ok || !key)
			continue;
		mh_buf_put(out, src + i, eq + 1);
		i += eq + 1;
		size_t v = m - i;
		for (size_t k = i; k < m;) {
			size_t l2;
			uint32_t cp = dec(src + k, m - k, &l2);
			if (url_stop(cp)) {
				v = k - i;
				break;
			}
			k += l2;
		}
		if (v > 0)
			mh_buf_puts(out, "[masqué]");
		i += v;
	}
	mh_buf_free(&a);
}

/* ---- mask_token_like ---- */

static bool tok_sep(uint32_t c)
{
	return is_ws(c) || c == '"' || c == '\'' || c == ',' || c == ';';
}

static const char *const KEYS[9] = {"password", "passwd", "pwd", "pass", "secret", "token", "mdp", "motdepasse", "key"};

static bool key_suffix(const char *k, size_t n)
{
	for (size_t i = 0; i < 9; i++)
		if (ends_with_ci(k, n, KEYS[i]))
			return true;
	return false;
}

static void mask_token_like(const char *s, size_t n, mh_buf *out)
{
	bool mask_next = false;
	size_t i = 0;
	while (i < n) {
		/* split_inclusive : mot jusqu'au séparateur compris */
		size_t j = i, core_end = n, w_end = n;
		while (j < n) {
			size_t l;
			uint32_t c = dec(s + j, n - j, &l);
			if (tok_sep(c)) {
				core_end = j;
				w_end = j + l;
				break;
			}
			j += l;
		}
		const char *core = s + i;
		size_t cl = core_end - i;
		const char *tail = s + core_end;
		size_t tl = w_end - core_end;
		bool basic = eq_ci(core, cl, "basic") || eq_ci(core, cl, "bearer");
		bool is_token = contains(core, cl, "st1.") || contains(core, cl, "rv1.") || contains(core, cl, "ra1.");
		if (mask_next && cl > 0 && !basic) {
			mh_buf_puts(out, "[masqué]");
			mh_buf_put(out, tail, tl);
			mask_next = false;
			i = w_end;
			continue;
		}
		if (is_token) {
			mh_buf_puts(out, "[jeton masqué]");
		} else if (basic || ends_with_ci(core, cl, "authorization:")) {
			mh_buf_put(out, core, cl);
			mask_next = true;
		} else {
			const char *eq = memchr(core, '=', cl);
			if (!eq)
				eq = memchr(core, ':', cl);
			if (eq) {
				size_t kl = (size_t)(eq - core);
				if (key_suffix(core, kl) && cl > kl + 1) {
					mh_buf_put(out, core, kl + 1);
					mh_buf_puts(out, "[masqué]");
				} else if (key_suffix(core, kl)) {
					mh_buf_put(out, core, cl);
					mask_next = true;
				} else {
					mh_buf_put(out, core, cl);
				}
			} else {
				mh_buf_put(out, core, cl);
			}
		}
		mh_buf_put(out, tail, tl);
		i = w_end;
	}
}

/* ---- mask_nmea ---- */

static bool boundary(const char *s, size_t n, size_t i)
{
	return i == n || (i < n && ((unsigned char)s[i] & 0xc0) != 0x80);
}

static void mask_nmea(const char *s, size_t n, mh_buf *out)
{
	size_t i = 0;
	for (;;) {
		const char *d = memchr(s + i, '$', n - i);
		if (!d)
			break;
		size_t p = (size_t)(d - s);
		mh_buf_put(out, s + i, p - i);
		size_t end = n;
		for (size_t k = p; k < n; k++)
			if (s[k] == '\r' || s[k] == '\n' || s[k] == ' ') {
				end = k;
				break;
			}
		const char *sen = s + p;
		size_t sl = end - p;
		/* sentence.get(1..6) : bornes sur des frontières de caractères */
		bool kind_ok = sl >= 6 && boundary(sen, sl, 1) && boundary(sen, sl, 6);
		bool upper = kind_ok;
		for (size_t k = 1; upper && k < 6; k++)
			upper = sen[k] >= 'A' && sen[k] <= 'Z';
		if (kind_ok && sl > 6 && upper && memchr(sen, ',', sl)) {
			mh_buf_puts(out, "[phrase ");
			mh_buf_put(out, sen + 1, 5);
			mh_buf_puts(out, " masquée]");
		} else {
			mh_buf_put(out, sen, sl);
		}
		i = end;
	}
	mh_buf_put(out, s + i, n - i);
}

/* ---- mask_public_ipv4 ---- */

static bool private_v4(const int a[4])
{
	return a[0] == 10 || a[0] == 127 || (a[0] == 172 && a[1] >= 16 && a[1] <= 31) || (a[0] == 192 && a[1] == 168) ||
	       (a[0] == 100 && a[1] >= 64 && a[1] <= 127);
}

/* u8::from_str : chiffres (« + » permis), 0 à 255 */
static bool parse_u8(const char *s, size_t n, int *out)
{
	size_t i = 0;
	if (n && s[0] == '+')
		i = 1;
	if (i >= n)
		return false;
	int v = 0;
	for (; i < n; i++) {
		if (!is_digit(s[i]))
			return false;
		v = v * 10 + (s[i] - '0');
		if (v > 255)
			return false;
	}
	*out = v;
	return true;
}

static void mask_public_ipv4(const char *s, size_t n, mh_buf *out)
{
	size_t i = 0;
	while (i < n) {
		size_t pos = SIZE_MAX;
		for (size_t k = i; k < n; k++)
			if (is_digit(s[k])) {
				pos = k;
				break;
			}
		if (pos == SIZE_MAX) {
			mh_buf_put(out, s + i, n - i);
			break;
		}
		/* caractère précédent (dernier caractère de rest[..pos]) */
		bool before_ok = pos == i;
		if (!before_ok) {
			size_t b = pos - 1;
			while (b > i && ((unsigned char)s[b] & 0xc0) == 0x80)
				b--;
			char c = s[b];
			bool ascii = ((unsigned char)c) < 0x80;
			before_ok = !(ascii && (is_alnum(c) || c == '.'));
		}
		size_t end = pos;
		while (end < n && (is_digit(s[end]) || s[end] == '.'))
			end++;
		const char *cand = s + pos;
		size_t cl = end - pos;
		/* cand.split('.') : 4 parties non vides de 3 caractères au plus */
		size_t starts[5], np = 0, st = 0;
		bool ok = true;
		for (size_t k = 0; k <= cl; k++)
			if (k == cl || cand[k] == '.') {
				if (np < 4) {
					starts[np] = st;
				}
				size_t len = k - st;
				if (len == 0 || len > 3)
					ok = false;
				np++;
				st = k + 1;
			}
		int a[4];
		if (before_ok && ok && np == 4) {
			bool parsed = true;
			for (size_t k = 0; k < 4 && parsed; k++) {
				size_t e = k < 3 ? starts[k + 1] - 1 : cl;
				parsed = parse_u8(cand + starts[k], e - starts[k], &a[k]);
			}
			if (parsed) {
				mh_buf_put(out, s + i, pos - i);
				if (private_v4(a))
					mh_buf_put(out, cand, cl);
				else
					mh_buf_puts(out, "[adresse masquée]");
				i = end;
				continue;
			}
		}
		size_t adv = cl > 0 ? cl : 1;
		mh_buf_put(out, s + i, pos + adv - i);
		i = pos + adv;
	}
}

void mh_report_scrub(const char *s, size_t n, mh_buf *out)
{
	mh_buf a, b, c, d;
	mh_buf_init(&a, 0);
	mh_buf_init(&b, 0);
	mh_buf_init(&c, 0);
	mh_buf_init(&d, 0);
	/* chars().filter(!is_control || \n || \t) */
	for (size_t i = 0; i < n;) {
		size_t l;
		uint32_t cp = dec(s + i, n - i, &l);
		bool ctl = cp < 0x20 || (cp >= 0x7f && cp <= 0x9f);
		if (!ctl || cp == '\n' || cp == '\t')
			mh_buf_put(&a, s + i, l);
		i += l;
	}
	mask_url_secrets(a.data ? a.data : "", a.len, &b);
	mask_token_like(b.data ? b.data : "", b.len, &c);
	mask_nmea(c.data ? c.data : "", c.len, &d);
	mask_public_ipv4(d.data ? d.data : "", d.len, out);
	if (mh_buf_failed(&a) || mh_buf_failed(&b) || mh_buf_failed(&c) || mh_buf_failed(&d))
		out->failed = true;
	mh_buf_free(&a);
	mh_buf_free(&b);
	mh_buf_free(&c);
	mh_buf_free(&d);
}

void mh_report_short(const char *s, size_t n, size_t max, mh_buf *out)
{
	size_t cut = 0, chars = 0;
	while (cut < n && chars < max) {
		size_t l;
		dec(s + cut, n - cut, &l);
		cut += l;
		chars++;
	}
	mh_report_scrub(s, cut, out);
}

static json_t *scrubbed(const char *s, size_t n, size_t max)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	if (max)
		mh_report_short(s, n, max, &b);
	else
		mh_report_scrub(s, n, &b);
	json_t *v = mh_buf_failed(&b) ? nullptr : json_stringn(b.data ? b.data : "", b.len);
	mh_buf_free(&b);
	return v;
}

static const char *const PRIVATE_KEYS[19] = {"lat",  "lon",	  "latitude", "longitude",   "position", "pos",  "x_m",
					     "y_m",  "z_m",	  "ecef",     "llh",	     "coordinates", "gga",  "password",
					     "passwd", "secret", "token",    "authorization", "cookie"};

static bool private_key(const char *k, size_t n)
{
	for (size_t i = 0; i < 19; i++) {
		if (eq_ci(k, n, PRIVATE_KEYS[i]))
			return true;
		/* k.ends_with("_" + p) */
		size_t m = strlen(PRIVATE_KEYS[i]);
		if (n >= m + 1 && k[n - m - 1] == '_' && ends_with_ci(k, n, PRIVATE_KEYS[i]))
			return true;
	}
	return false;
}

typedef struct {
	const char *k;
	size_t n;
	json_t *v;
} kv;

static int kv_cmp(const void *a, const void *b)
{
	const kv *x = a, *y = b;
	size_t m = x->n < y->n ? x->n : y->n;
	int c = memcmp(x->k, y->k, m);
	return c ? c : (x->n > y->n) - (x->n < y->n);
}

json_t *mh_report_scrub_context(const json_t *v, size_t depth)
{
	switch (json_typeof(v)) {
	case JSON_OBJECT: {
		if (depth >= 4)
			return json_string("[trop profond]");
		size_t n = json_object_size(v), i = 0;
		kv *a = calloc(n ? n : 1, sizeof *a);
		json_t *o = json_object();
		if (!a || !o) {
			free(a);
			json_decref(o);
			return nullptr;
		}
		const char *key;
		size_t kl;
		json_t *x;
		json_object_keylen_foreach((json_t *)v, key, kl, x)
		{
			a[i++] = (kv){key, kl, x};
		}
		qsort(a, n, sizeof *a, kv_cmp); /* ordre d'un BTreeMap */
		size_t taken = 0;
		for (i = 0; i < n && taken < 50; i++) {
			if (private_key(a[i].k, a[i].n))
				continue;
			taken++;
			json_t *k2 = scrubbed(a[i].k, a[i].n, 0), *v2 = mh_report_scrub_context(a[i].v, depth + 1);
			if (!k2 || !v2 || json_object_setn_new(o, json_string_value(k2), json_string_length(k2), v2) != 0) {
				json_decref(k2);
				free(a);
				json_decref(o);
				return nullptr;
			}
			json_decref(k2);
		}
		free(a);
		return o;
	}
	case JSON_ARRAY: {
		if (depth >= 4)
			return json_string("[trop profond]");
		json_t *o = json_array();
		for (size_t i = 0; o && i < json_array_size(v) && i < 50; i++) {
			json_t *x = mh_report_scrub_context(json_array_get(v, i), depth + 1);
			if (!x || json_array_append_new(o, x) != 0) {
				json_decref(o);
				o = nullptr;
			}
		}
		return o;
	}
	case JSON_STRING:
		return scrubbed(json_string_value(v), json_string_length(v), 500);
	default:
		return json_deep_copy(v);
	}
}

void mh_report_fingerprint(const char *origin, const char *software, const char *code, const char *message,
			   char out[25])
{
	mh_buf norm, s;
	mh_buf_init(&norm, 0);
	mh_buf_init(&s, 0);
	size_t n = strlen(message);
	for (size_t i = 0; i < n; i++) {
		if (is_digit(message[i])) {
			if (!(norm.len && norm.data[norm.len - 1] == '#'))
				mh_buf_putc(&norm, '#');
		} else {
			mh_buf_putc(&norm, message[i]);
		}
	}
	/* split_whitespace().join(" ") */
	mh_buf_putf(&s, "%s\x1f%s\x1f%s\x1f", origin, software, code);
	const char *p = norm.data ? norm.data : "";
	size_t m = norm.len, i = 0;
	bool first = true;
	while (i < m) {
		size_t l;
		uint32_t c = dec(p + i, m - i, &l);
		if (is_ws(c)) {
			i += l;
			continue;
		}
		size_t st = i;
		while (i < m) {
			c = dec(p + i, m - i, &l);
			if (is_ws(c))
				break;
			i += l;
		}
		if (!first)
			mh_buf_putc(&s, ' ');
		mh_buf_put(&s, p + st, i - st);
		first = false;
	}
	unsigned char d[32];
	unsigned int dl = 32;
	if (mh_buf_failed(&s) || EVP_Digest(s.data ? s.data : "", s.len, d, &dl, EVP_sha256(), nullptr) != 1)
		memset(d, 0, sizeof d);
	for (size_t k = 0; k < 12; k++)
		snprintf(out + 2 * k, 3, "%02x", d[k]);
	mh_buf_free(&norm);
	mh_buf_free(&s);
}

/* uuid 1.29 : InvalidUuid(input, Any).into_err() puis Display. */
void mh_uuid_error(const char *s, size_t n, mh_buf *out)
{
	if (n == 0 || n > 45) {
		mh_buf_putf(out, "invalid length: found %zu", n);
		return;
	}
	size_t lo = 0, hi = n;
	int fmt = 0; /* 0 Any, 1 Hyphenated, 2 Braced, 3 Urn */
	if (n >= 2 && s[0] == '{' && s[n - 1] == '}') {
		lo = 1;
		hi = n - 1;
		fmt = 2;
	} else if (n >= 9 && eq_ci(s, 9, "urn:uuid:")) {
		lo = 9;
		fmt = 3;
	}
	size_t hyph = 0, gb[4] = {0};
	for (size_t i = lo; i < hi;) {
		size_t l;
		uint32_t c = dec(s + i, hi - i, &l);
		bool hex = c < 0x80 && ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'));
		if (hex) {
		} else if (c == '-') {
			if (fmt == 0)
				fmt = 1;
			if (hyph < 4)
				gb[hyph] = i - lo;
			hyph++;
		} else {
			mh_buf_puts(out, "invalid character: found `");
			mh_buf_put(out, s + i, l);
			mh_buf_putf(out, "` at %zu", i);
			return;
		}
		i += l;
	}
	if (fmt == 0) {
		mh_buf_putf(out, "invalid length: found %zu", n);
		return;
	}
	if (hyph != 4) {
		mh_buf_putf(out, "invalid group count: expected 5, found %zu", hyph + 1);
		return;
	}
	static const size_t BS[5] = {0, 9, 14, 19, 24};
	static const int EXP[5] = {8, 4, 4, 4, 12};
	for (size_t g = 0; g < 4; g++)
		if (gb[g] != BS[g + 1] - 1) {
			mh_buf_putf(out, "invalid group length in group %zu: expected %d, found %zu", g, EXP[g], gb[g] - BS[g]);
			return;
		}
	/* input_str (après les bornes) moins le début du 5ᵉ groupe */
	size_t len = n - BS[4]; /* input_str.len() : chaîne entière */
	mh_buf_putf(out, "invalid group length in group 4: expected 12, found %zu", len);
}

static int hexv(char c)
{
	return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

bool mh_uuid_canon(const char *s, size_t n, char out[37])
{
	const char *h = s;
	bool hyph;
	if (n == 32) {
		hyph = false;
	} else if (n == 36) {
		hyph = true;
	} else if (n == 38 && s[0] == '{' && s[37] == '}') {
		h = s + 1;
		hyph = true;
	} else if (n == 45 && eq_ci(s, 9, "urn:uuid:")) {
		h = s + 9;
		hyph = true;
	} else {
		return false;
	}
	unsigned char b[16];
	size_t i = 0;
	for (size_t k = 0; k < 16; k++) {
		if (hyph && (i == 8 || i == 13 || i == 18 || i == 23)) {
			if (h[i] != '-')
				return false;
			i++;
		}
		int a = hexv(h[i]), c = hexv(h[i + 1]);
		if (a < 0 || c < 0)
			return false;
		b[k] = (unsigned char)(a * 16 + c);
		i += 2;
	}
	snprintf(out, 37, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", b[0], b[1], b[2], b[3],
		 b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
	return true;
}
