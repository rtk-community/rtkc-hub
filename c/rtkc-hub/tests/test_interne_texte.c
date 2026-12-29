/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Citation d'un texte venu d'une Station ou d'un rover (src/interne_texte.c). */
#include "interne_citation.h"

static int echecs, controles;

static void cas(const char *s, size_t n, size_t max, const char *attendu)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	int rc = mh_interne_citer(s, n, max, &b);
	const char *t = b.data ? b.data : "";
	controles++;
	if (rc != 0 || b.len != strlen(attendu) || memcmp(t, attendu, b.len) != 0) {
		echecs++;
		fprintf(stderr, "ÉCHEC : « %.*s » au lieu de « %s »\n", (int)b.len, t, attendu);
	}
	mh_buf_free(&b);
	citation_verifier(s, n, max);
}
#define CAS(s, max, attendu) cas(s, sizeof(s) - 1, max, attendu)

int main(void)
{
	CAS("", 10, "");
	CAS("Sous-préfecture de l’Aa", 60, "Sous-préfecture de l’Aa");
	/* Une ligne, blancs réduits. */
	CAS("  a\r\n\tb\xC2\xA0 c \n", 60, "a b c");
	CAS("a\0b", 60, "a b");
	CAS("\x1B[31mrouge\x7F", 60, "[31mrouge");
	/* Balises : gardées telles quelles, la page les échappe. */
	CAS("<b onclick=x>&", 60, "<b onclick=x>&");
	/* Un texte ne ferme pas la citation. */
	CAS("fin » puis « suite", 60, "fin \" puis \" suite");
	/* Lecture renversée (U+202E), marques invisibles (U+200B, U+FEFF, U+2066, U+E0041). */
	CAS("ab\xE2\x80\xAE" "cd\xE2\x80\x8B" "e\xEF\xBB\xBF" "f\xE2\x81\xA6" "g\xF3\xA0\x81\x81" "h", 60, "abcdefgh");
	/* Pas de l'UTF-8. */
	CAS("a\xFF" "b\xC3", 60, "a\xEF\xBF\xBD" "b\xEF\xBF\xBD");
	/* Coupe, en caractères et non en octets ; pas de « … » si rien ne manque. */
	CAS("éééé", 4, "éééé");
	CAS("éééé  ", 4, "éééé");
	CAS("ééééé", 4, "éééé…");
	CAS("éé ééé", 4, "éé é…");
	CAS("ééé éé", 4, "ééé…");
	CAS("abc", 0, "…");
	/* Tirages au hasard : surtout des octets qui comptent. */
	static const char *const MORCEAUX[] = {" ", "\n", "«", "»", "é", "x", "\xE2\x80\xAE", "\xFF", "\xC3", "\xF0\x9F", "…", "\"", "\0"};
	unsigned g = 20261227;
	for (int i = 0; i < 20000; i++) {
		char t[256];
		size_t n = 0;
		g = g * 1103515245u + 12345u;
		for (unsigned k = (g >> 16) % 40; k; k--) {
			g = g * 1103515245u + 12345u;
			const char *m = MORCEAUX[(g >> 16) % (sizeof MORCEAUX / sizeof *MORCEAUX)];
			size_t l = *m ? strlen(m) : 1;
			memcpy(t + n, m, l);
			n += l;
		}
		citation_verifier(t, n, (g >> 8) % 30);
		controles++;
	}
	printf("citation : %d contrôles, %d échec(s)\n", controles, echecs);
	return echecs ? 1 : 0;
}
