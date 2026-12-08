/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* En-têtes de cache et de compression des fichiers Vigie (vigie_entetes.h). */
#include <string.h>

#include "vigie_entetes.h"

static bool blanc(char c)
{
	return c == ' ' || c == '\t';
}

static bool egal_casse(const char *a, size_t n, const char *b)
{
	if (strlen(b) != n)
		return false;
	for (size_t i = 0; i < n; i++) {
		char x = a[i];
		if (x >= 'A' && x <= 'Z')
			x = (char)(x - 'A' + 'a');
		if (x != b[i])
			return false;
	}
	return true;
}

/* Poids « q=… » (RFC 9110 § 12.4.2 : 0 à 1, trois décimales au plus) : 1 s'il est positif, 0 s'il
 * est nul, -1 s'il est illisible. */
static int poids(const char *s, size_t n)
{
	if (n < 1 || n > 5)
		return -1;
	if (s[0] == '1') {
		for (size_t i = 1; i < n; i++)
			if (!(i == 1 ? s[i] == '.' : s[i] == '0'))
				return -1;
		return 1;
	}
	if (s[0] != '0')
		return -1;
	bool positif = false;
	for (size_t i = 1; i < n; i++) {
		if (i == 1 ? s[i] != '.' : !(s[i] >= '0' && s[i] <= '9'))
			return -1;
		positif = positif || (i > 1 && s[i] != '0');
	}
	return positif ? 1 : 0;
}

bool mh_accepte_gzip(const char *s, size_t n)
{
	if (!s)
		return false;
	int gzip = -2, etoile = -2; /* -2 : pas nommé */
	size_t i = 0;
	while (i <= n) {
		size_t j = i;
		while (j < n && s[j] != ',')
			j++;
		/* élément [i, j) : codage, puis paramètres « ; nom=valeur » */
		size_t a = i;
		while (a < j && blanc(s[a]))
			a++;
		size_t b = a;
		while (b < j && s[b] != ';' && !blanc(s[b]))
			b++;
		int q = 1;
		size_t p = b;
		while (p < j) {
			while (p < j && (blanc(s[p]) || s[p] == ';'))
				p++;
			size_t f = p;
			while (f < j && s[f] != ';')
				f++;
			size_t e = f;
			while (e > p && blanc(s[e - 1]))
				e--;
			/* q=… ; tout autre paramètre est ignoré */
			if (e - p >= 2 && (s[p] == 'q' || s[p] == 'Q') && s[p + 1] == '=') {
				int w = poids(s + p + 2, e - p - 2);
				q = w < 0 ? 0 : w; /* illisible : refusé */
			}
			p = f;
		}
		if (b > a) {
			if (egal_casse(s + a, b - a, "gzip") || egal_casse(s + a, b - a, "x-gzip"))
				gzip = gzip == 1 ? 1 : q;
			else if (b - a == 1 && s[a] == '*')
				etoile = etoile == 1 ? 1 : q;
		}
		i = j + 1;
	}
	if (gzip != -2)
		return gzip == 1;
	return etoile == 1;
}

bool mh_etag_correspond(const char *s, size_t n, const char *etag)
{
	if (!s || !etag)
		return false;
	size_t el = strlen(etag), i = 0;
	while (i < n && (blanc(s[i]) || s[i] == ','))
		i++;
	if (i < n && s[i] == '*') {
		size_t k = i + 1;
		while (k < n && blanc(s[k]))
			k++;
		return k == n;
	}
	bool trouve = false;
	while (i < n) {
		if (n - i >= 2 && s[i] == 'W' && s[i + 1] == '/')
			i += 2;
		if (i >= n || s[i] != '"')
			return false;
		size_t d = i++;
		while (i < n && s[i] != '"') {
			unsigned char ch = (unsigned char)s[i];
			if (!(ch == 0x21 || (ch >= 0x23 && ch != 0x7f))) /* etagc (RFC 9110 § 8.8.3) */
				return false;
			i++;
		}
		if (i >= n)
			return false;
		i++;
		if (i - d == el && !memcmp(s + d, etag, el))
			trouve = true;
		while (i < n && blanc(s[i]))
			i++;
		if (i < n && s[i] != ',')
			return false;
		while (i < n && (blanc(s[i]) || s[i] == ','))
			i++;
	}
	return trouve;
}
