/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Essais du nettoyage du nom du hub (src/nom_hub.c). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nom_hub.h"

static int checks, failures;

#define CHECK(c)                                                                         \
	do {                                                                             \
		checks++;                                                                \
		if (!(c)) {                                                              \
			failures++;                                                      \
			fprintf(stderr, "ÉCHEC %s:%d : %s\n", __FILE__, __LINE__, #c); \
		}                                                                        \
	} while (0)

/* Nettoie `e` et compare à `attendu` (nul : résultat sans texte). */
static void cas(const char *e, size_t n, mh_nom_res res, const char *attendu)
{
	char *o = (char *)1;
	mh_nom_res r = mh_nom_hub_nettoyer(e, n, &o);
	CHECK(r == res);
	if (attendu) {
		CHECK(o && !strcmp(o, attendu));
	} else {
		CHECK(o == nullptr);
	}
	if (r != MH_NOM_OK)
		CHECK(o == nullptr);
	free(o);
}

#define CAS(e, res, attendu) cas(e, sizeof(e) - 1, res, attendu)

int main(void)
{
	CAS("Hub de RTK Community", MH_NOM_OK, "Hub de RTK Community");
	CAS("Réseau Bocage", MH_NOM_OK, "Réseau Bocage");
	/* Blancs en tête et en fin ôtés, suites réduites à une espace, contrôles ôtés. */
	CAS("  Réseau \t\n  Bocage  ", MH_NOM_OK, "Réseau Bocage");
	CAS("\xC2\xA0Hub\xE3\x80\x80Nord\xE2\x80\xAF", MH_NOM_OK, "Hub Nord");
	CAS("Hu\x01" "b\x7F", MH_NOM_OK, "Hub");
	CAS("Hu\xC2\x85" "b", MH_NOM_OK, "Hub"); /* U+0085, contrôle C1 */
	/* Vide après nettoyage : nom par défaut. */
	CAS("", MH_NOM_VIDE, nullptr);
	CAS("   \t\r\n\xC2\xA0", MH_NOM_VIDE, nullptr);
	cas(nullptr, 0, MH_NOM_VIDE, nullptr);
	cas(nullptr, 3, MH_NOM_INVALIDE, nullptr);
	/* Octet nul au milieu : contrôle ôté, pas de coupure. */
	cas("Hu\0b", 4, MH_NOM_OK, "Hub");
	/* Longueur : 60 caractères acceptés, 61 refusés ; comptée en caractères, pas en octets. */
	char l[200];
	memset(l, 'a', 60);
	cas(l, 60, MH_NOM_OK, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
	memset(l, 'a', 61);
	cas(l, 61, MH_NOM_TROP_LONG, nullptr);
	for (int i = 0; i < 60; i++)
		memcpy(l + 2 * i, "\xC3\xA9", 2); /* é */
	{
		char *o = nullptr;
		CHECK(mh_nom_hub_nettoyer(l, 120, &o) == MH_NOM_OK && o && strlen(o) == 120);
		free(o);
	}
	memcpy(l + 120, "\xC3\xA9", 2);
	cas(l, 122, MH_NOM_TROP_LONG, nullptr);
	/* Blancs de fin non comptés. */
	memset(l, 'a', 60);
	memset(l + 60, ' ', 30);
	{
		char *o = nullptr;
		CHECK(mh_nom_hub_nettoyer(l, 90, &o) == MH_NOM_OK && o && strlen(o) == 60);
		free(o);
	}
	/* UTF-8 invalide : refusé. */
	CAS("Hub\xC3", MH_NOM_INVALIDE, nullptr);      /* coupé */
	CAS("Hub\xC0\xAF", MH_NOM_INVALIDE, nullptr);  /* surlong */
	CAS("\xED\xA0\x80", MH_NOM_INVALIDE, nullptr); /* substitut */
	CAS("\xF4\x90\x80\x80", MH_NOM_INVALIDE, nullptr); /* au-delà de U+10FFFF */
	CAS("\xFF", MH_NOM_INVALIDE, nullptr);
	CAS("Hub\x80", MH_NOM_INVALIDE, nullptr);
	/* Contrôles de direction et séparateurs : refusés (nom trompeur). */
	CAS("Hub\xE2\x80\xAE" "evil", MH_NOM_INVALIDE, nullptr); /* U+202E */
	CAS("Hub\xE2\x81\xA6" "x", MH_NOM_INVALIDE, nullptr);     /* U+2066 */
	CAS("Hub\xE2\x80\x8F", MH_NOM_INVALIDE, nullptr);         /* U+200F */
	CAS("Hub\xE2\x80\xA8" "x", MH_NOM_INVALIDE, nullptr);     /* U+2028 */
	/* Caractères de 4 octets acceptés. */
	CAS("Hub \xF0\x9F\x9B\xB0", MH_NOM_OK, "Hub \xF0\x9F\x9B\xB0");
	/* Raisons : jamais nulles. */
	for (int r = MH_NOM_OK; r <= MH_NOM_MEMOIRE; r++)
		CHECK(mh_nom_hub_raison((mh_nom_res)r) != nullptr);
	CHECK(!strcmp(MH_NOM_HUB_DEFAUT, "RTKC Hub"));
	printf("test_nom_hub : %d vérifications, %d échecs\n", checks, failures);
	return failures ? 1 : 0;
}
