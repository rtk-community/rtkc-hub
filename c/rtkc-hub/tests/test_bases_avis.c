/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * « Prévenir le propriétaire » (src/bases_avis.c, propre au hub C) : messages acceptés et refusés,
 * texte du courriel (aucun saut de ligne dans l'objet, message gardé tel quel dans le corps).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bases_avis.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static bool ok(const char *s)
{
	return mh_avis_message_ok(s, strlen(s));
}

int main(void)
{
	CHECK(ok("Votre base ne diffuse plus depuis 7 h."));
	CHECK(ok("Ligne 1\nLigne 2\tavec tabulation"));
	CHECK(ok("Élévation à vérifier — merci ✓"));
	CHECK(ok("x"));
	CHECK(!ok(""));
	CHECK(!ok("   \n\t "));		     /* rien de visible */
	CHECK(!ok("ligne\r\nsuivante"));	     /* retour chariot : commande */
	CHECK(!ok("cloche \a"));
	CHECK(!ok("suppr \x7f"));
	CHECK(!ok("C1 \xc2\x85"));		     /* NEL */
	CHECK(!ok("mauvais \xc3"));		     /* UTF-8 tronqué */
	CHECK(!ok("mauvais \xc0\xaf"));	     /* forme trop longue */
	CHECK(!ok("mauvais \xed\xa0\x80"));	     /* demi-substitut */
	CHECK(!ok("mauvais \xf4\x90\x80\x80"));	     /* au-delà de U+10FFFF */
	CHECK(!mh_avis_message_ok("a\0b", 3));	     /* octet nul */
	CHECK(!mh_avis_message_ok(nullptr, 0));
	char grand[MH_AVIS_MAX + 2];
	memset(grand, 'a', sizeof grand);
	CHECK(mh_avis_message_ok(grand, MH_AVIS_MAX));
	CHECK(!mh_avis_message_ok(grand, MH_AVIS_MAX + 1));

	mh_buf o, c;
	mh_buf_init(&o, 0);
	mh_buf_init(&c, 0);
	const char *msg = "Votre base ne diffuse plus.\nPouvez-vous vérifier l'alimentation ?";
	CHECK(mh_avis_courriel("QV\r\nNT", 6, "equipe\0x", 8, msg, strlen(msg), "https://hub.exemple.invalid", &o, &c) == 0);
	CHECK(!strcmp(o.data, "[Hub de RTK Community] base QV??NT : message de l'équipe du réseau"));
	CHECK(strlen(o.data) == o.len - 1 && !strpbrk(o.data, "\r\n"));
	CHECK(strstr(c.data, "compte « equipe?x »") != nullptr);
	CHECK(strstr(c.data, msg) != nullptr);
	CHECK(strstr(c.data, "Détail de la base : https://hub.exemple.invalid\n") != nullptr);
	CHECK(strlen(c.data) == c.len - 1);
	mh_buf_free(&o);
	mh_buf_free(&c);
	mh_buf_init(&o, 0);
	mh_buf_init(&c, 0);
	CHECK(mh_avis_courriel("QVNT", 4, "a", 1, "m", 1, nullptr, &o, &c) == 0 && strstr(c.data, "(adresse du hub)"));
	mh_buf_free(&o);
	mh_buf_free(&c);
	printf("bases_avis : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
