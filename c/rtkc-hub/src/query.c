/*
 * Extracteur Query d'axum 0.8 (serde_urlencoded 0.7 + form_urlencoded 1.2 + serde_path_to_error)
 * pour une structure plate de champs facultatifs (Option<String>, Option<bool>, Option<i64>) :
 *
 *   - « a=1&b=2 » découpé sur « & » (morceaux vides sautés), clé et valeur sur le premier « = »
 *     (pas de « = » : valeur vide) ; « + » → espace, %XX décodés (un « % » invalide reste tel
 *     quel), puis UTF-8 « avec pertes » (from_utf8_lossy : U+FFFD par sous-suite invalide) ;
 *   - champ inconnu ignoré ; champ connu en double : « duplicate field `x` » ;
 *   - Option<T> : présent dès que la clé l'est (valeur vide comprise) ; bool par str::parse
 *     (« provided string was not `true` or `false` ») ; i64 et u64 par str::parse (messages de
 *     ParseIntError) ; f64 par str::parse (grammaire de core::num::dec2flt, messages de
 *     ParseFloatError) ;
 *   - refus : 400 text/plain « Failed to deserialize query string: <champ>: <message> ».
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "query.h"
#include "text.h"

#include "mh_common.h"

static int hexval(unsigned char c)
{
	return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* Décodage form_urlencoded d'un morceau puis UTF-8 avec pertes. */
static void decode(const char *p, size_t n, mh_buf *out)
{
	mh_buf raw;
	mh_buf_init(&raw, 0);
	for (size_t i = 0; i < n; i++) {
		char c = p[i];
		if (c == '%' && i + 2 < n) {
			int h1 = hexval((unsigned char)p[i + 1]), h2 = hexval((unsigned char)p[i + 2]);
			if (h1 >= 0 && h2 >= 0) {
				mh_buf_putc(&raw, (char)(h1 * 16 + h2));
				i += 2;
				continue;
			}
		}
		mh_buf_putc(&raw, c == '+' ? ' ' : c);
	}
	mh_utf8_lossy(raw.data ? raw.data : "", raw.len, out);
	mh_buf_free(&raw);
}

/* i64::from_str */
/* i64 / i32 ::from_str (max : INT64_MAX ou INT32_MAX) */
static const char *parse_int(const char *s, size_t n, int64_t max, int64_t *out)
{
	if (n == 0)
		return "cannot parse integer from empty string";
	size_t i = 0;
	bool neg = false;
	if (s[0] == '+' || s[0] == '-') {
		neg = s[0] == '-';
		i = 1;
		if (n == 1)
			return "invalid digit found in string";
	}
	uint64_t v = 0;
	uint64_t lim = neg ? (uint64_t)max + 1 : (uint64_t)max;
	/* comme core::num : chiffre contrôlé d'abord, puis arrêt au premier débordement (la suite
	 * du texte n'est pas lue) */
	for (; i < n; i++) {
		if (s[i] < '0' || s[i] > '9')
			return "invalid digit found in string";
		if (ckd_mul(&v, v, (uint64_t)10) || ckd_add(&v, v, (uint64_t)(s[i] - '0')) || v > lim)
			return neg ? "number too small to fit in target type" : "number too large to fit in target type";
	}
	*out = neg ? (v == (uint64_t)INT64_MAX + 1 ? INT64_MIN : -(int64_t)v) : (int64_t)v;
	return nullptr;
}


/* u64::from_str */
static const char *parse_u64(const char *s, size_t n, uint64_t *out)
{
	if (n == 0)
		return "cannot parse integer from empty string";
	size_t i = 0;
	if (s[0] == '+' || s[0] == '-') {
		if (n == 1 || s[0] == '-')
			return "invalid digit found in string";
		i = 1;
	}
	uint64_t v = 0;
	for (; i < n; i++) {
		if (s[i] < '0' || s[i] > '9')
			return "invalid digit found in string";
		if (ckd_mul(&v, v, (uint64_t)10) || ckd_add(&v, v, (uint64_t)(s[i] - '0')))
			return "number too large to fit in target type";
	}
	*out = v;
	return nullptr;
}

static bool ieq(const char *s, size_t n, const char *lit)
{
	size_t l = strlen(lit);
	if (n != l)
		return false;
	for (size_t i = 0; i < n; i++) {
		char a = s[i];
		if (a >= 'A' && a <= 'Z')
			a = (char)(a - 'A' + 'a');
		if (a != lit[i])
			return false;
	}
	return true;
}

/* f64::from_str (core::num::dec2flt) : signe facultatif, puis « inf », « infinity » ou « nan »
 * (casse indifférente), ou chiffres [. chiffres] [e|E [signe] chiffres] avec au moins un chiffre
 * avant l'exposant. Valeur arrondie au plus près (strtod de la glibc, exact comme dec2flt) sur un
 * texte déjà validé. */
const char *mh_parse_f64(const char *s, size_t n, double *out)
{
	if (n == 0)
		return "cannot parse float from empty string";
	size_t i = 0;
	bool neg = false;
	if (s[0] == '+' || s[0] == '-') {
		neg = s[0] == '-';
		i = 1;
	}
	if (ieq(s + i, n - i, "inf") || ieq(s + i, n - i, "infinity")) {
		*out = neg ? -HUGE_VAL : HUGE_VAL;
		return nullptr;
	}
	if (ieq(s + i, n - i, "nan")) {
		*out = neg ? -NAN : NAN;
		return nullptr;
	}
	size_t digits = 0, j = i;
	while (j < n && s[j] >= '0' && s[j] <= '9')
		j++, digits++;
	if (j < n && s[j] == '.') {
		j++;
		while (j < n && s[j] >= '0' && s[j] <= '9')
			j++, digits++;
	}
	if (digits == 0)
		return "invalid float literal";
	if (j < n && (s[j] == 'e' || s[j] == 'E')) {
		j++;
		if (j < n && (s[j] == '+' || s[j] == '-'))
			j++;
		size_t e = 0;
		while (j < n && s[j] >= '0' && s[j] <= '9')
			j++, e++;
		if (e == 0)
			return "invalid float literal";
	}
	if (j != n)
		return "invalid float literal";
	char *tmp = malloc(n + 1);
	if (!tmp)
		return "invalid float literal";
	memcpy(tmp, s, n);
	tmp[n] = 0;
	*out = strtod(tmp, nullptr); /* ERANGE : ±inf ou 0 arrondi, comme dec2flt */
	free(tmp);
	return nullptr;
}

static void reject(mh_ctx *c, const char *field, const char *msg)
{
	char m[512];
	if (field)
		snprintf(m, sizeof m, "Failed to deserialize query string: %s: %s", field, msg);
	else
		snprintf(m, sizeof m, "Failed to deserialize query string: %s", msg);
	mh_resp_text(c, 400, "text/plain; charset=utf-8", m, strlen(m));
}

static int query(mh_ctx *c, mh_qfield *f, size_t nf, bool deny)
{
	mh_slice q = c->req->query;
	const char *p = q.p ? q.p : "";
	size_t n = q.p ? q.n : 0, a = 0;
	int rc = 0;
	for (size_t i = 0; i <= n && rc == 0; i++) {
		if (i < n && p[i] != '&')
			continue;
		size_t len = i - a;
		const char *part = p + a;
		a = i + 1;
		if (len == 0)
			continue;
		const char *eq = memchr(part, '=', len);
		size_t kl = eq ? (size_t)(eq - part) : len;
		mh_buf key, val;
		mh_buf_init(&key, 0);
		mh_buf_init(&val, 0);
		decode(part, kl, &key);
		if (eq)
			decode(eq + 1, len - kl - 1, &val);
		bool known = false;
		for (size_t k = 0; k < nf; k++)
			known = known || (strlen(f[k].name) == key.len && (key.len == 0 || !memcmp(f[k].name, key.data, key.len)));
		if (deny && !known) {
			/* #[serde(deny_unknown_fields)] : unknown_field, chemin = la clé (serde_path_to_error) */
			mh_buf m;
			mh_buf_init(&m, 0);
			mh_buf_putf(&m, "unknown field `%.*s`, ", (int)key.len, key.data ? key.data : "");
			if (nf == 0)
				mh_buf_puts(&m, "there are no fields");
			else
				mh_buf_puts(&m, nf <= 2 ? "expected " : "expected one of ");
			for (size_t k = 0; k < nf; k++) {
				if (k > 0)
					mh_buf_puts(&m, nf == 2 ? " or " : ", ");
				mh_buf_putf(&m, "`%s`", f[k].name);
			}
			if (mh_buf_failed(&m))
				reject(c, key.data ? key.data : "", "unknown field");
			else
				reject(c, key.data ? key.data : "", m.data);
			mh_buf_free(&m);
			mh_buf_free(&key);
			mh_buf_free(&val);
			return -1;
		}
		for (size_t k = 0; k < nf; k++) {
			if (!key.data || strlen(f[k].name) != key.len || memcmp(f[k].name, key.data, key.len))
				continue;
			if (f[k].present) {
				char m[128];
				snprintf(m, sizeof m, "duplicate field `%s`", f[k].name);
				reject(c, nullptr, m);
				rc = -1;
				break;
			}
			f[k].present = true;
			const char *v = val.data ? val.data : "";
			if (f[k].type == MH_Q_STR) {
				f[k].s = mh_buf_steal(&val, &f[k].len);
				if (!f[k].s)
					f[k].s = strdup("");
			} else if (f[k].type == MH_Q_BOOL) {
				if (!strcmp(v, "true") && val.len == 4)
					f[k].b = true;
				else if (!strcmp(v, "false") && val.len == 5)
					f[k].b = false;
				else {
					reject(c, f[k].name, "provided string was not `true` or `false`");
					rc = -1;
				}
			} else if (f[k].type == MH_Q_U64 || f[k].type == MH_Q_F64) {
				const char *e = f[k].type == MH_Q_U64 ? parse_u64(v, val.len, &f[k].u)
								      : mh_parse_f64(v, val.len, &f[k].f);
				if (e) {
					reject(c, f[k].name, e);
					rc = -1;
				}
			} else {
				const char *e = parse_int(v, val.len, f[k].type == MH_Q_I32 ? INT32_MAX : INT64_MAX, &f[k].i);
				if (e) {
					reject(c, f[k].name, e);
					rc = -1;
				}
			}
			break;
		}
		mh_buf_free(&key);
		mh_buf_free(&val);
	}
	return rc;
}

int mh_query(mh_ctx *c, mh_qfield *f, size_t nf)
{
	return query(c, f, nf, false);
}

int mh_query_deny(mh_ctx *c, mh_qfield *f, size_t nf)
{
	return query(c, f, nf, true);
}

void mh_qfields_free(mh_qfield *f, size_t nf)
{
	for (size_t i = 0; i < nf; i++) {
		free(f[i].s);
		f[i].s = nullptr;
	}
}
