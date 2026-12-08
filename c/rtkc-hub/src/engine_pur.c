/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fonctions pures du moteur côté hub (sans base ni réseau) : comparées à l'oracle Rust
 * (oracle-gnss, tools/compare_gnss.py) et fuzzées (fuzz/fuzz_engine.c).
 *   - ssr::reserved_accounts + ssr::is_reserved_account, engine::check_auth_env ;
 *   - gnss_engine::frames::RefFrame::parse et ppp::frame_of ;
 *   - valeur JSON d'un réel (serde_json : null s'il n'est pas fini).
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "engine.h"
#include "text.h"

#include "mh_common.h"

json_t *mh_eng_f64(double v)
{
	return isfinite(v) ? json_real(v) : json_null();
}

typedef struct {
	const char *p;
	size_t n;
} sl;

static sl trim(sl s)
{
	size_t a, l;
	mh_trim_unicode(s.p, s.n, &a, &l);
	return (sl){s.p + a, l};
}

static bool ascii_ieq(const char *a, size_t an, const char *b, size_t bn)
{
	if (an != bn)
		return false;
	for (size_t i = 0; i < an; i++) {
		char x = a[i], y = b[i];
		if (x >= 'A' && x <= 'Z')
			x = (char)(x + 32);
		if (y >= 'A' && y <= 'Z')
			y = (char)(y + 32);
		if (x != y)
			return false;
	}
	return true;
}

/* Caractère UTF-8 en s[i] (texte valide ; octet isolé pris seul) : longueur et point de code. */
static size_t utf8_at(const char *s, size_t n, size_t i, uint32_t *cp)
{
	unsigned char ch = (unsigned char)s[i];
	size_t k = ch < 0xc0 ? 1 : ch < 0xe0 ? 2 : ch < 0xf0 ? 3 : 4;
	if (i + k > n)
		k = n - i;
	uint32_t v = k == 1 ? ch : k == 2 ? (ch & 0x1fu) : k == 3 ? (ch & 0x0fu) : (ch & 0x07u);
	for (size_t j = 1; j < k; j++)
		v = (v << 6) | ((unsigned char)s[i + j] & 0x3fu);
	*cp = v;
	return k;
}

/* Prochaine entrée de SSR_RESERVED_ACCOUNTS (séparateurs : « , » et blancs Unicode). */
static bool next_entry(const char *s, size_t n, size_t *i, sl *out)
{
	while (*i < n) {
		size_t st = *i, k = 0;
		uint32_t cp = 0;
		while (*i < n) {
			k = utf8_at(s, n, *i, &cp);
			if (cp == ',' || mh_uni_space(cp))
				break;
			*i += k;
		}
		sl e = trim((sl){s + st, *i - st});
		if (*i < n)
			*i += k;
		if (e.n) {
			*out = e;
			return true;
		}
	}
	return false;
}

bool mh_ssr_is_reserved(const char *user, size_t ul, const char *host, size_t hl, const char *reserved, size_t rl)
{
	sl u = trim((sl){user, ul}), h = trim((sl){host, hl});
	if (!u.n)
		return false;
	size_t i = 0;
	sl e;
	while (next_entry(reserved, rl, &i, &e)) {
		/* entrée et compte en minuscules ASCII ; split_once('@') */
		const char *at = memchr(e.p, '@', e.n);
		if (!at) {
			if (ascii_ieq(e.p, e.n, u.p, u.n))
				return true;
			continue;
		}
		size_t eu = (size_t)(at - e.p), eh = e.n - eu - 1;
		if (!ascii_ieq(e.p, eu, u.p, u.n))
			continue;
		if (ascii_ieq(at + 1, eh, h.p, h.n))
			return true;
		/* host.ends_with(".{h}") */
		if (h.n >= eh + 1 && h.p[h.n - eh - 1] == '.' && ascii_ieq(at + 1, eh, h.p + h.n - eh, eh))
			return true;
	}
	return false;
}

bool mh_ssr_auth_env_ok(const char *v, size_t n)
{
	/* Vide : aucune variable. Sinon SSR_AUTH_… seulement (P-09, comme ssr::auth_env_name_ok). */
	if (n == 0)
		return true;
	return mh_ssr_auth_env_name_ok(v, n);
}

bool mh_ssr_auth_env_name_ok(const char *v, size_t n)
{
	static const char pre[] = "SSR_AUTH_";
	if (n <= sizeof pre - 1 || memcmp(v, pre, sizeof pre - 1) != 0)
		return false;
	for (size_t i = 0; i < n; i++) {
		char ch = v[i];
		if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_'))
			return false;
	}
	return true;
}

int mh_ref_frame_parse(const char *s, size_t n)
{
	char k[64];
	size_t m = 0;
	for (size_t i = 0; i < n; i++) {
		char ch = s[i];
		if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9')))
			continue;
		if (m == sizeof k - 1)
			return 0; /* plus long que tout nom reconnu */
		k[m++] = (ch >= 'a' && ch <= 'z') ? (char)(ch - 32) : ch;
	}
	k[m] = '\0';
	static const char *const itrf[] = {"ITRF2020", "IGS20", "ITRF", "WGS84"};
	static const char *const etrf[] = {"ETRF2000", "ETRS89", "RGF93", "RGF93V2", "RGF93V2B"};
	for (size_t i = 0; i < sizeof itrf / sizeof itrf[0]; i++)
		if (!strcmp(k, itrf[i]))
			return 1;
	for (size_t i = 0; i < sizeof etrf / sizeof etrf[0]; i++)
		if (!strcmp(k, etrf[i]))
			return 2;
	return 0;
}

const char *mh_ppp_frame_of(const char *base)
{
	int f = base ? mh_ref_frame_parse(base, strlen(base)) : 0;
	if (!f) {
		/* ppp::network_frame : REF_FRAME (UTF-8 valide), sinon ETRF2000 */
		const char *e = getenv("REF_FRAME");
		json_t *t = e ? json_string(e) : nullptr;
		f = t ? mh_ref_frame_parse(e, strlen(e)) : 0;
		json_decref(t);
		if (!f)
			f = 2;
	}
	return f == 1 ? "ITRF2020" : "ETRF2000";
}
