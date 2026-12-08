/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Outils de chemins et de texte au comportement de Rust : voir hostfs.h. */
#include "hostfs.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <unistd.h>

#include "buf.h"
#include "http.h"
#include "text.h"

#include "mh_common.h"

char *mh_hf_read(const char *path, size_t *n)
{
	if (n)
		*n = 0;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return nullptr;
	mh_buf b;
	mh_buf_init(&b, (size_t)64 * 1024 * 1024);
	char tmp[8192];
	bool bad = false;
	for (;;) {
		ssize_t k = read(fd, tmp, sizeof tmp);
		if (k < 0) {
			if (errno == EINTR)
				continue;
			bad = true;
			break;
		}
		if (k == 0)
			break;
		mh_buf_put(&b, tmp, (size_t)k);
	}
	if (close(fd) != 0)
		bad = true;
	if (bad || mh_buf_failed(&b) || !mh_utf8_valid(b.data ? b.data : "", b.len)) {
		mh_buf_free(&b);
		return nullptr;
	}
	size_t l = 0;
	char *s = mh_buf_steal(&b, &l);
	if (!s)
		s = calloc(1, 1);
	if (s && n)
		*n = l;
	return s;
}

char *mh_hf_join(const char *a, const char *b)
{
	if (b[0] == '/' || !a[0])
		return strdup(b);
	size_t al = strlen(a), bl = strlen(b);
	bool sep = a[al - 1] != '/';
	char *r = malloc(al + bl + 2);
	if (!r)
		return nullptr;
	memcpy(r, a, al);
	if (sep)
		r[al++] = '/';
	memcpy(r + al, b, bl + 1);
	return r;
}

char *mh_hf_norm(const char *p, size_t *count)
{
	size_t n = strlen(p), c = 0;
	char *r = malloc(n + 2);
	if (!r)
		return nullptr;
	size_t o = 0, i = 0;
	bool abs = n > 0 && p[0] == '/';
	if (abs) {
		r[o++] = '/';
		c++;
	}
	bool first = true;
	while (i < n) {
		while (i < n && p[i] == '/')
			i++;
		size_t j = i;
		while (j < n && p[j] != '/')
			j++;
		if (j > i) {
			bool dot = j - i == 1 && p[i] == '.';
			/* « . » gardé seulement en tête d'un chemin relatif */
			if (!dot || (first && !abs)) {
				if (o > 0 && r[o - 1] != '/')
					r[o++] = '/';
				memcpy(r + o, p + i, j - i);
				o += j - i;
				c++;
			}
			first = false;
		}
		i = j;
	}
	r[o] = 0;
	if (count)
		*count = c;
	return r;
}

/* Composant suivant d'un chemin normalisé (après le « / » de tête). */
static bool next_comp(const char **s, mh_sl *c)
{
	while (**s == '/')
		(*s)++;
	if (!**s)
		return false;
	const char *e = strchr(*s, '/');
	size_t l = e ? (size_t)(e - *s) : strlen(*s);
	*c = (mh_sl){*s, l};
	*s += l;
	return true;
}

char *mh_hf_strip_prefix(const char *p, const char *prefix)
{
	char *a = mh_hf_norm(p, nullptr), *b = mh_hf_norm(prefix, nullptr);
	char *r = nullptr;
	if (!a || !b)
		goto out;
	if ((a[0] == '/') != (b[0] == '/'))
		goto out;
	const char *x = a, *y = b;
	mh_sl ca, cb;
	for (;;) {
		const char *save = x;
		if (!next_comp(&y, &cb)) {
			x = save;
			break;
		}
		if (!next_comp(&x, &ca) || ca.n != cb.n || memcmp(ca.p, cb.p, ca.n))
			goto out;
	}
	while (*x == '/')
		x++;
	r = strdup(x);
out:
	free(a);
	free(b);
	return r;
}

bool mh_hf_starts_with(const char *p, const char *prefix)
{
	char *r = mh_hf_strip_prefix(p, prefix);
	free(r);
	return r != nullptr;
}

bool mh_hf_ordinary(const char *p)
{
	if (p[0] != '/')
		return false;
	for (const char *s = p; *s;) {
		while (*s == '/')
			s++;
		const char *e = s;
		while (*e && *e != '/')
			e++;
		size_t l = (size_t)(e - s);
		if (l == 2 && s[0] == '.' && s[1] == '.')
			return false;
		s = e;
	}
	return true;
}

mh_sl mh_hf_trim(mh_sl s)
{
	size_t a, l;
	mh_trim_unicode(s.p, s.n, &a, &l);
	return (mh_sl){s.p + a, l};
}

static size_t cp_len(const unsigned char *u, size_t n, size_t i, uint32_t *cp)
{
	unsigned char c = u[i];
	size_t k = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
	if (i + k > n)
		k = n - i;
	uint32_t v = k == 1 ? c : (uint32_t)(c & (k == 2 ? 0x1F : k == 3 ? 0x0F : 0x07));
	for (size_t j = 1; j < k; j++)
		v = (v << 6) | (u[i + j] & 0x3Fu);
	*cp = v;
	return k;
}

size_t mh_hf_words(mh_sl s, mh_sl *w, size_t max)
{
	const unsigned char *u = (const unsigned char *)s.p;
	size_t i = 0, k = 0;
	while (i < s.n) {
		uint32_t cp;
		size_t l = cp_len(u, s.n, i, &cp);
		if (mh_uni_space(cp)) {
			i += l;
			continue;
		}
		size_t st = i;
		while (i < s.n) {
			l = cp_len(u, s.n, i, &cp);
			if (mh_uni_space(cp))
				break;
			i += l;
		}
		if (k < max)
			w[k] = (mh_sl){s.p + st, i - st};
		k++;
	}
	return k;
}

bool mh_hf_line(mh_sl *rest, mh_sl *line)
{
	if (rest->n == 0)
		return false;
	const char *e = memchr(rest->p, '\n', rest->n);
	size_t l = e ? (size_t)(e - rest->p) : rest->n;
	*line = (mh_sl){rest->p, l};
	if (e && l > 0 && rest->p[l - 1] == '\r')
		line->n--;
	size_t adv = e ? l + 1 : l;
	rest->p += adv;
	rest->n -= adv;
	return true;
}

static bool uint_radix(mh_sl s, unsigned radix, uint64_t max, uint64_t *v)
{
	size_t i = 0;
	if (s.n > 0 && s.p[0] == '+')
		i = 1;
	if (i >= s.n)
		return false;
	uint64_t r = 0;
	for (; i < s.n; i++) {
		char c = s.p[i];
		unsigned d = c >= '0' && c <= '9'		 ? (unsigned)(c - '0')
			     : radix == 16 && c >= 'a' && c <= 'f' ? (unsigned)(c - 'a' + 10)
			     : radix == 16 && c >= 'A' && c <= 'F' ? (unsigned)(c - 'A' + 10)
								   : 99;
		if (d >= radix)
			return false;
		if (ckd_mul(&r, r, (uint64_t)radix) || ckd_add(&r, r, (uint64_t)d) || r > max)
			return false;
	}
	*v = r;
	return true;
}

bool mh_hf_u64(mh_sl s, uint64_t *v)
{
	return uint_radix(s, 10, UINT64_MAX, v);
}

bool mh_hf_u32(mh_sl s, uint32_t *v)
{
	uint64_t x;
	if (!uint_radix(s, 10, UINT32_MAX, &x))
		return false;
	*v = (uint32_t)x;
	return true;
}

bool mh_hf_hex(mh_sl s, uint64_t *v)
{
	return uint_radix(s, 16, UINT64_MAX, v);
}

static bool ieq(const char *s, size_t n, const char *w)
{
	size_t l = strlen(w);
	if (n != l)
		return false;
	for (size_t i = 0; i < n; i++) {
		char c = s[i];
		if (c >= 'A' && c <= 'Z')
			c = (char)(c - 'A' + 'a');
		if (c != w[i])
			return false;
	}
	return true;
}

bool mh_hf_f64(mh_sl s, double *out)
{
	const char *p = s.p;
	size_t n = s.n, i = 0;
	if (n == 0)
		return false;
	bool neg = false;
	if (p[0] == '+' || p[0] == '-') {
		neg = p[0] == '-';
		i = 1;
	}
	if (ieq(p + i, n - i, "inf") || ieq(p + i, n - i, "infinity")) {
		*out = neg ? -HUGE_VAL : HUGE_VAL;
		return true;
	}
	if (ieq(p + i, n - i, "nan")) {
		*out = NAN;
		return true;
	}
	size_t digits = 0, j = i;
	while (j < n && p[j] >= '0' && p[j] <= '9')
		j++, digits++;
	if (j < n && p[j] == '.') {
		j++;
		while (j < n && p[j] >= '0' && p[j] <= '9')
			j++, digits++;
	}
	if (digits == 0)
		return false;
	if (j < n && (p[j] == 'e' || p[j] == 'E')) {
		j++;
		if (j < n && (p[j] == '+' || p[j] == '-'))
			j++;
		size_t e = 0;
		while (j < n && p[j] >= '0' && p[j] <= '9')
			j++, e++;
		if (e == 0)
			return false;
	}
	if (j != n)
		return false;
	char *tmp = malloc(n + 1);
	if (!tmp)
		return false;
	memcpy(tmp, p, n);
	tmp[n] = 0;
	errno = 0;
	char *end;
	double v = strtod(tmp, &end);
	bool ok = end == tmp + n;
	free(tmp);
	/* débordement : ±inf, sous-dépassement : 0 ou dénormal (comme Rust) ; ERANGE ignoré */
	if (ok)
		*out = v;
	return ok;
}

bool mh_hf_close(int fd)
{
	return close(fd) == 0;
}

double mh_hf_mono(void)
{
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		abort();
	return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

void mh_hf_now(int64_t *s, long *ns)
{
	struct timespec ts;
	if (clock_gettime(CLOCK_REALTIME, &ts) != 0)
		abort();
	*s = (int64_t)ts.tv_sec;
	*ns = ts.tv_nsec;
}

/* Pile de composants à résoudre : chaîne « a/b/c » consommée par la tête. */
char *mh_hf_canonicalize(const char *p)
{
	mh_buf res, todo;
	mh_buf_init(&res, 0);
	mh_buf_init(&todo, 0);
	if (p[0] != '/') {
		char cwd[4096];
		if (!getcwd(cwd, sizeof cwd))
			goto fail;
		mh_buf_puts(&todo, cwd);
		mh_buf_putc(&todo, '/');
	}
	mh_buf_puts(&todo, p);
	int links = 0;
	size_t pos = 0;
	while (!mh_buf_failed(&todo) && pos < todo.len) {
		while (pos < todo.len && todo.data[pos] == '/')
			pos++;
		size_t e = pos;
		while (e < todo.len && todo.data[e] != '/')
			e++;
		size_t l = e - pos;
		if (l == 0)
			break;
		const char *c = todo.data + pos;
		if (l == 1 && c[0] == '.') {
			pos = e;
			continue;
		}
		if (l == 2 && c[0] == '.' && c[1] == '.') {
			while (res.len > 0 && res.data[res.len - 1] != '/')
				res.len--;
			if (res.len > 0)
				res.len--;
			if (res.data)
				res.data[res.len] = 0;
			pos = e;
			continue;
		}
		size_t keep = res.len;
		mh_buf_putc(&res, '/');
		mh_buf_put(&res, c, l);
		if (mh_buf_failed(&res))
			goto fail;
		struct stat st;
		if (lstat(res.data, &st) != 0)
			goto fail;
		if (S_ISLNK(st.st_mode)) {
			if (++links > 40)
				goto fail;
			char tgt[4096];
			ssize_t tl = readlink(res.data, tgt, sizeof tgt);
			if (tl < 0 || (size_t)tl >= sizeof tgt)
				goto fail;
			/* reste à résoudre : la cible puis ce qui suivait */
			mh_buf nt;
			mh_buf_init(&nt, 0);
			mh_buf_put(&nt, tgt, (size_t)tl);
			mh_buf_putc(&nt, '/');
			mh_buf_put(&nt, todo.data + e, todo.len - e);
			if (mh_buf_failed(&nt)) {
				mh_buf_free(&nt);
				goto fail;
			}
			mh_buf_free(&todo);
			todo = nt;
			pos = 0;
			res.len = tgt[0] == '/' ? 0 : keep;
			if (res.data)
				res.data[res.len] = 0;
			continue;
		}
		pos = e;
	}
	if (mh_buf_failed(&todo) || mh_buf_failed(&res))
		goto fail;
	mh_buf_free(&todo);
	if (res.len == 0) {
		mh_buf_free(&res);
		return strdup("/");
	}
	size_t rl;
	return mh_buf_steal(&res, &rl);
fail:
	mh_buf_free(&res);
	mh_buf_free(&todo);
	return nullptr;
}
