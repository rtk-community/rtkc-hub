#include "text.h"

#include <stdio.h>
#include <string.h>

#include "mh_common.h"

bool mh_uni_space(uint32_t c)
{
	return (c >= 0x09 && c <= 0x0d) || c == 0x20 || c == 0x85 || c == 0xa0 || c == 0x1680 ||
	       (c >= 0x2000 && c <= 0x200a) || c == 0x2028 || c == 0x2029 || c == 0x202f ||
	       c == 0x205f || c == 0x3000;
}

static size_t dec_fwd(const unsigned char *s, size_t n, uint32_t *cp)
{
	unsigned char c = s[0];
	size_t k = c < 0x80 ? 0 : c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3;
	if (k >= n) {
		*cp = 0xfffd;
		return 1;
	}
	uint32_t v = k == 0 ? c : k == 1 ? (c & 0x1fu) : k == 2 ? (c & 0x0fu) : (c & 0x07u);
	for (size_t i = 1; i <= k; i++)
		v = (v << 6) | (s[i] & 0x3fu);
	*cp = v;
	return k + 1;
}

void mh_trim_unicode(const char *str, size_t n, size_t *start, size_t *len)
{
	const unsigned char *s = (const unsigned char *)str;
	size_t a = 0, z = n;
	while (a < z) {
		uint32_t cp;
		size_t k = dec_fwd(s + a, z - a, &cp);
		if (!mh_uni_space(cp))
			break;
		a += k;
	}
	while (z > a) {
		size_t b = z - 1;
		while (b > a && (s[b] & 0xc0) == 0x80)
			b--;
		uint32_t cp;
		dec_fwd(s + b, z - b, &cp);
		if (!mh_uni_space(cp))
			break;
		z = b;
	}
	*start = a;
	*len = z - a;
}

size_t mh_utf8_chars(const char *s, size_t n)
{
	size_t c = 0;
	for (size_t i = 0; i < n; i++)
		c += ((unsigned char)s[i] & 0xc0) != 0x80;
	return c;
}

void mh_form_encode(const char *s, size_t n, mh_buf *out)
{
	static const char hex[] = "0123456789ABCDEF";
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
		    c == '*' || c == '-' || c == '.' || c == '_')
			mh_buf_putc(out, (char)c);
		else if (c == ' ')
			mh_buf_putc(out, '+');
		else {
			char e[3] = {'%', hex[c >> 4], hex[c & 15]};
			mh_buf_put(out, e, 3);
		}
	}
}

int mh_pg_ts_rfc3339(const char *pg, bool z, char out[64])
{
	/* « AAAA-MM-JJ HH:MM:SS[.ffffff]+00 » (TimeZone UTC, DateStyle ISO) */
	int y, mo, d, h, mi, s;
	int used = 0;
	if (sscanf(pg, "%4d-%2d-%2d %2d:%2d:%2d%n", &y, &mo, &d, &h, &mi, &s, &used) != 6)
		return -1;
	const char *p = pg + used;
	long us = 0;
	if (*p == '.') {
		p++;
		int digits = 0;
		while (*p >= '0' && *p <= '9') {
			if (digits < 6)
				us = us * 10 + (*p - '0');
			digits++;
			p++;
		}
		for (; digits < 6; digits++)
			us *= 10;
	}
	if (strcmp(p, "+00") != 0)
		return -1;
	char frac[16] = "";
	long ns = us * 1000;
	if (ns == 0)
		frac[0] = '\0';
	else if (ns % 1000000 == 0)
		snprintf(frac, sizeof frac, ".%03ld", ns / 1000000);
	else
		snprintf(frac, sizeof frac, ".%06ld", us);
	snprintf(out, 64, "%04d-%02d-%02dT%02d:%02d:%02d%s%s", y, mo, d, h, mi, s, frac,
		 z ? "Z" : "+00:00");
	return 0;
}

/* String::from_utf8_lossy : U+FFFD par sous-suite maximale invalide. */
void mh_utf8_lossy(const char *p, size_t len, mh_buf *out)
{
	const unsigned char *s = (const unsigned char *)p;
	size_t i = 0;
	while (i < len) {
		unsigned char c = s[i];
		size_t need;
		unsigned char lo = 0x80, hi = 0xbf;
		if (c < 0x80) {
			mh_buf_putc(out, (char)c);
			i++;
			continue;
		} else if (c >= 0xc2 && c <= 0xdf) {
			need = 1;
		} else if (c >= 0xe0 && c <= 0xef) {
			need = 2;
			if (c == 0xe0)
				lo = 0xa0;
			if (c == 0xed)
				hi = 0x9f;
		} else if (c >= 0xf0 && c <= 0xf4) {
			need = 3;
			if (c == 0xf0)
				lo = 0x90;
			if (c == 0xf4)
				hi = 0x8f;
		} else {
			mh_buf_puts(out, "\xef\xbf\xbd");
			i++;
			continue;
		}
		size_t k = 1;
		for (; k <= need && i + k < len; k++) {
			unsigned char b = s[i + k];
			unsigned char l = k == 1 ? lo : 0x80, h = k == 1 ? hi : 0xbf;
			if (b < l || b > h)
				break;
		}
		if (k == need + 1) {
			mh_buf_put(out, s + i, need + 1);
			i += need + 1;
		} else {
			mh_buf_puts(out, "\xef\xbf\xbd"); /* sous-suite maximale invalide */
			i += k;
		}
	}
}
