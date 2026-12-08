/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Demande de nouvelle moyenne par la Station (src/demande_moyenne.c, propre au hub C, contrat 23) :
 * corps de la Station (motifs de la liste fermée, commentaire, champ inconnu, base d'un autre
 * jeton, clé en double, JSON illisible, corps trop gros), textes saisis, débit, droits.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "demande_moyenne.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static mh_dm_err lire(const char *s, mh_dm_demande *d)
{
	char champ[65];
	return mh_dm_lire(s, strlen(s), "QVNT", d, champ);
}

static void corps(void)
{
	mh_dm_demande d;
	const char *motifs[4] = {"antenna_moved", "antenna_replaced", "receiver_replaced", "other"};
	for (int i = 0; i < 4; i++) {
		char b[160];
		snprintf(b, sizeof b, "{\"mountpoint\":\"QVNT\",\"reason\":\"%s\"}", motifs[i]);
		CHECK(lire(b, &d) == MH_DM_OK && d.motif == (mh_dm_motif)i && !d.commentaire);
		mh_dm_free(&d);
	}
	CHECK(lire("{\"mountpoint\":\"QVNT\",\"reason\":\"other\",\"comment\":\"mât déplacé de 2 m\"}", &d) == MH_DM_OK &&
	      d.commentaire && !strcmp(d.commentaire, "mât déplacé de 2 m") && d.commentaire_len == strlen("mât déplacé de 2 m"));
	mh_dm_free(&d);
	CHECK(lire("{\"mountpoint\":\"QVNT\",\"reason\":\"other\",\"comment\":null}", &d) == MH_DM_OK && !d.commentaire);
	CHECK(lire("{\"mountpoint\":\"QVNT\",\"reason\":\"other\",\"comment\":\"   \"}", &d) == MH_DM_OK && !d.commentaire);
	/* Motif hors de la liste, absent, mauvaise casse, pas une chaîne. */
	CHECK(lire("{\"mountpoint\":\"QVNT\",\"reason\":\"moved\"}", &d) == MH_DM_E_MOTIF);
	CHECK(lire("{\"mountpoint\":\"QVNT\"}", &d) == MH_DM_E_MOTIF);
	CHECK(lire("{\"mountpoint\":\"QVNT\",\"reason\":\"Antenna_moved\"}", &d) == MH_DM_E_MOTIF);
	CHECK(lire("{\"mountpoint\":\"QVNT\",\"reason\":3}", &d) == MH_DM_E_MOTIF);
	/* Commentaire : pas une chaîne, plusieurs lignes, caractère de commande, trop long. */
	CHECK(lire("{\"mountpoint\":\"QVNT\",\"reason\":\"other\",\"comment\":5}", &d) == MH_DM_E_COMMENTAIRE);
	CHECK(lire("{\"mountpoint\":\"QVNT\",\"reason\":\"other\",\"comment\":\"a\\nb\"}", &d) == MH_DM_E_COMMENTAIRE);
	CHECK(lire("{\"mountpoint\":\"QVNT\",\"reason\":\"other\",\"comment\":\"a\\u0085b\"}", &d) == MH_DM_E_COMMENTAIRE);
	CHECK(lire("{\"mountpoint\":\"QVNT\",\"reason\":\"other\",\"comment\":\"a\\u001bb\"}", &d) == MH_DM_E_COMMENTAIRE);
	char longue[400];
	int n = snprintf(longue, sizeof longue, "{\"mountpoint\":\"QVNT\",\"reason\":\"other\",\"comment\":\"");
	for (int i = 0; i < 281; i++)
		longue[n++] = 'x';
	strcpy(longue + n, "\"}");
	CHECK(lire(longue, &d) == MH_DM_E_COMMENTAIRE);
	longue[n - 1] = '"';
	strcpy(longue + n - 1, "\"}");
	CHECK(lire(longue, &d) == MH_DM_OK && d.commentaire_len == 280);
	mh_dm_free(&d);
	/* Base d'un autre jeton, absente, pas une chaîne. */
	CHECK(lire("{\"mountpoint\":\"AUTR\",\"reason\":\"other\"}", &d) == MH_DM_E_IDENTITE);
	CHECK(lire("{\"reason\":\"other\"}", &d) == MH_DM_E_IDENTITE);
	CHECK(lire("{\"mountpoint\":7,\"reason\":\"other\"}", &d) == MH_DM_E_IDENTITE);
	CHECK(lire("{\"mountpoint\":\"QVNT \",\"reason\":\"other\"}", &d) == MH_DM_E_IDENTITE);
	/* Champ inconnu (nommé), avant la base. */
	char champ[65];
	const char *inconnu = "{\"mountpoint\":\"AUTR\",\"hours\":24,\"reason\":\"other\"}";
	CHECK(mh_dm_lire(inconnu, strlen(inconnu), "QVNT", &d, champ) == MH_DM_E_CHAMP &&
	      !strcmp(champ, "hours"));
	/* JSON : illisible, pas un objet, clé en double, octet nul échappé. */
	CHECK(lire("{", &d) == MH_DM_E_JSON);
	CHECK(lire("[]", &d) == MH_DM_E_JSON);
	CHECK(lire("", &d) == MH_DM_E_JSON);
	CHECK(lire("{\"mountpoint\":\"QVNT\",\"reason\":\"other\",\"reason\":\"other\"}", &d) == MH_DM_E_JSON);
	CHECK(lire("{\"mountpoint\":\"QVNT\",\"reason\":\"other\",\"comment\":\"a\\u0000b\"}", &d) == MH_DM_E_JSON);
	/* Corps trop gros. */
	char *gros = malloc(MH_DM_CORPS_MAX + 2);
	CHECK(gros != nullptr);
	if (gros) {
		memset(gros, ' ', MH_DM_CORPS_MAX + 1);
		CHECK(mh_dm_lire(gros, MH_DM_CORPS_MAX + 1, "QVNT", &d, nullptr) == MH_DM_E_TROP_GROS);
		free(gros);
	}
	/* Codes et statuts du contrat. */
	CHECK(!strcmp(mh_dm_code(MH_DM_E_MOTIF), "invalid_reason") && mh_dm_statut(MH_DM_E_MOTIF) == 422);
	CHECK(!strcmp(mh_dm_code(MH_DM_E_COMMENTAIRE), "invalid_comment") && mh_dm_statut(MH_DM_E_COMMENTAIRE) == 422);
	CHECK(!strcmp(mh_dm_code(MH_DM_E_IDENTITE), "payload_identity") && mh_dm_statut(MH_DM_E_IDENTITE) == 403);
	CHECK(!strcmp(mh_dm_code(MH_DM_E_CHAMP), "payload_fields") && mh_dm_statut(MH_DM_E_CHAMP) == 422);
	CHECK(!strcmp(mh_dm_code(MH_DM_E_JSON), "invalid_json") && mh_dm_statut(MH_DM_E_JSON) == 400);
	CHECK(!strcmp(mh_dm_code(MH_DM_E_TROP_GROS), "payload_too_large") && mh_dm_statut(MH_DM_E_TROP_GROS) == 413);
}

static void textes(void)
{
	CHECK(mh_dm_texte(nullptr, 0, 10, false) == 0);
	CHECK(mh_dm_texte(" \t", 2, 10, true) == 0);
	CHECK(mh_dm_texte("a\tb", 3, 10, false) == -1);
	CHECK(mh_dm_texte("a\tb", 3, 10, true) == 1);
	CHECK(mh_dm_texte("a\nb", 3, 10, true) == 1);
	CHECK(mh_dm_texte("a\rb", 3, 10, true) == -1);
	CHECK(mh_dm_texte("\x7f", 1, 10, true) == -1);
	CHECK(mh_dm_texte("\xc3\xa9", 2, 10, false) == 1);
	CHECK(mh_dm_texte("\xc3", 1, 10, false) == -1);
	CHECK(mh_dm_texte("\xed\xa0\x80", 3, 10, false) == -1); /* demi-code UTF-16 */
	CHECK(mh_dm_texte("\xc0\xaf", 2, 10, false) == -1);     /* forme trop longue */
	CHECK(mh_dm_texte("abcdef", 6, 5, false) == -1);
	CHECK(mh_dm_texte("abcde", 5, 5, false) == 1);
}

static void debit(void)
{
	CHECK(mh_dm_attente(0, 0) == 0);
	CHECK(mh_dm_attente(2, 3599) == 0);
	CHECK(mh_dm_attente(3, 0) == 3600);
	CHECK(mh_dm_attente(3, 3000) == 600);
	CHECK(mh_dm_attente(3, 3599) == 1);
	CHECK(mh_dm_attente(3, 3600) == 1);
	CHECK(mh_dm_attente(9, -5) == 3600);
}

static void droits(void)
{
	CHECK(mh_dm_peut_decider(MH_ROLE_OPERATOR, false));
	CHECK(mh_dm_peut_decider(MH_ROLE_ADMIN, false));
	CHECK(!mh_dm_peut_decider(MH_ROLE_ADMIN, true));
	CHECK(!mh_dm_peut_decider(MH_ROLE_OWNER, false));
	CHECK(!mh_dm_peut_decider(MH_ROLE_VIEWER, false));
	CHECK(!mh_dm_peut_decider(MH_ROLE_NONE, false));
	CHECK(mh_dm_peut_lire(MH_ROLE_OWNER, false, true));
	CHECK(!mh_dm_peut_lire(MH_ROLE_OWNER, false, false));
	CHECK(!mh_dm_peut_lire(MH_ROLE_VIEWER, false, true));
	CHECK(mh_dm_peut_lire(MH_ROLE_OPERATOR, false, false));
	CHECK(!mh_dm_peut_lire(MH_ROLE_ADMIN, true, true));
}

int main(void)
{
	corps();
	textes();
	debit();
	droits();
	printf("test-demande-moyenne : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
