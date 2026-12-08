/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Retrait d'un message aux rovers (src/rover_messages.c, propre au hub C) : lecture du réglage
 * (éteint par défaut : toute valeur douteuse est refusée) et texte de l'événement de retrait
 * (extrait coupé à la frontière d'un caractère, UTF-8 toujours valide, sans caractère de commande).
 * Le côté base (routes, purge à 182 jours, effacement à l'extinction) est essayé par
 * tools/essai_retrait_messages.py.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "rover_messages.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static bool lit(const char *s, bool *a)
{
	return mh_rmsg_reglage_lire(s, strlen(s), a);
}

static void reglage(void)
{
	bool a = false;
	CHECK(lit("{\"enabled\": true}", &a) && a);
	CHECK(lit("{\"enabled\":false}", &a) && !a);
	CHECK(lit("{\"enabled\": true, \"autre\": 1}", &a) && a);
	const char *mauvais[] = {"",
				 "{}",
				 "{\"enabled\": 1}",
				 "{\"enabled\": \"true\"}",
				 "{\"enabled\": null}",
				 "[true]",
				 "true",
				 "{\"enabled\": true, \"enabled\": false}",
				 "{\"enabled\": tru",
				 "{\"Enabled\": true}"};
	for (size_t i = 0; i < sizeof mauvais / sizeof mauvais[0]; i++) {
		a = true;
		CHECK(!lit(mauvais[i], &a) && a); /* refusé, valeur inchangée */
	}
	/* octet nul, trop long */
	a = false;
	CHECK(!mh_rmsg_reglage_lire("{\"enabled\": true}\0", 18, &a) && !a);
	char long_[MH_RMSG_REGLAGE_MAX + 40];
	memset(long_, ' ', sizeof long_);
	memcpy(long_, "{\"enabled\": true}", 17);
	CHECK(!mh_rmsg_reglage_lire(long_, sizeof long_, &a) && !a);
	CHECK(mh_rmsg_reglage_lire(long_, MH_RMSG_REGLAGE_MAX, &a) && a);
	CHECK(!mh_rmsg_reglage_lire(nullptr, 0, &a));
}

/* UTF-8 strict (mêmes règles que le décodeur du fichier). */
static bool utf8_valide(const unsigned char *p, size_t n)
{
	for (size_t i = 0; i < n;) {
		unsigned char b = p[i];
		size_t l = b < 0x80 ? 1 : b >= 0xC2 && b <= 0xDF ? 2 : b >= 0xE0 && b <= 0xEF ? 3 : b >= 0xF0 && b <= 0xF4 ? 4 : 0;
		if (l == 0 || i + l > n)
			return false;
		uint32_t c = l == 1 ? b : l == 2 ? b & 0x1Fu : l == 3 ? b & 0x0Fu : b & 0x07u;
		for (size_t k = 1; k < l; k++) {
			if ((p[i + k] & 0xC0) != 0x80)
				return false;
			c = (c << 6) | (p[i + k] & 0x3Fu);
		}
		if ((l == 2 && c < 0x80) || (l == 3 && c < 0x800) || (l == 4 && c < 0x10000) || c > 0x10FFFF ||
		    (c >= 0xD800 && c <= 0xDFFF))
			return false;
		if (c < 0x20 || c == 0x7F || (c >= 0x80 && c < 0xA0))
			return false;
		i += l;
	}
	return true;
}

static void avis_egal(const char *msg, size_t n, const char *attendu)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	mh_rmsg_avis(msg, n, &b);
	mh_buf_puts(&b, "");
	CHECK(!mh_buf_failed(&b) && b.data && !strcmp(b.data, attendu));
	if (b.data && strcmp(b.data, attendu))
		fprintf(stderr, "  obtenu : %s\n  attendu : %s\n", b.data, attendu);
	CHECK(b.data && utf8_valide((const unsigned char *)b.data, strlen(b.data)));
	mh_buf_free(&b);
}

#define AVIS(m, a) avis_egal((m), strlen(m), (a))
#define DEBUT "Message de l’opérateur retiré : « "

static void avis(void)
{
	AVIS("maintenance ce soir", DEBUT "maintenance ce soir »");
	AVIS("", DEBUT " »");
	/* caractères de commande remplacés par une espace */
	AVIS("ligne 1\nligne 2\t!", DEBUT "ligne 1 ligne 2 ! »");
	avis_egal("a\0b", 3, DEBUT "a b »");
	/* octets invalides : « ? » */
	AVIS("\xff\xfe ok", DEBUT "?? ok »");
	AVIS("\xc3", DEBUT "? »");          /* suite coupée */
	AVIS("\xc0\xaf", DEBUT "?? »");     /* forme trop longue */
	AVIS("\xed\xa0\x80", DEBUT "??? »"); /* moitié de paire de substitution */
	AVIS("\xf4\x90\x80\x80", DEBUT "???? »"); /* au-delà de U+10FFFF */
	AVIS("\xc2\x85", DEBUT "  »");     /* U+0085, commande C1 */
	/* 80 caractères gardés, coupe à la frontière d'un caractère, « … » */
	char m[400] = "";
	for (int i = 0; i < 100; i++)
		strcat(m, "é");
	char att[600] = DEBUT;
	for (int i = 0; i < 80; i++)
		strcat(att, "é");
	strcat(att, "… »");
	AVIS(m, att);
	/* exactement 80 : pas de « … » */
	char m80[400] = "", att80[600] = DEBUT;
	for (int i = 0; i < 80; i++) {
		strcat(m80, "€");
		strcat(att80, "€");
	}
	strcat(att80, " »");
	AVIS(m80, att80);
	/* emoji (4 octets) */
	AVIS("base 🛰 coupée", DEBUT "base 🛰 coupée »");
	/* entrée nulle */
	mh_buf b;
	mh_buf_init(&b, 0);
	mh_rmsg_avis(nullptr, 5, &b);
	mh_buf_puts(&b, "");
	CHECK(b.data && !strcmp(b.data, DEBUT " »"));
	mh_buf_free(&b);
}

int main(void)
{
	reglage();
	avis();
	printf("test_rover_messages : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
