/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * « Proposer au propriétaire » une mise à jour (src/bases_offres.c, propre au hub C) : qui peut
 * faire quoi (compte IA refusé partout, seul le propriétaire de la base répond), notes acceptées et
 * refusées, plan d'une proposition acceptée, nom du plan.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bases_offres.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static int note(const char *s)
{
	return mh_offre_note(s, strlen(s));
}

static void droits(void)
{
	const mh_role ROLES[5] = {MH_ROLE_NONE, MH_ROLE_VIEWER, MH_ROLE_OWNER, MH_ROLE_OPERATOR, MH_ROLE_ADMIN};
	const mh_offre_action ACTIONS[4] = {MH_OFFRE_PROPOSER, MH_OFFRE_ACCEPTER, MH_OFFRE_REFUSER, MH_OFFRE_RETIRER};
	/* Un compte IA ne peut rien, quels que soient son rôle et la base. */
	for (size_t r = 0; r < 5; r++)
		for (size_t a = 0; a < 4; a++)
			for (int p = 0; p < 2; p++)
				for (int e = 0; e < 2; e++)
					CHECK(mh_offre_droit(ACTIONS[a], ROLES[r], true, p, e) == MH_OFFRE_INTERDIT);
	/* Proposer : opérateur ou administrateur. */
	CHECK(mh_offre_droit(MH_OFFRE_PROPOSER, MH_ROLE_OPERATOR, false, false, true) == MH_OFFRE_PERMIS);
	CHECK(mh_offre_droit(MH_OFFRE_PROPOSER, MH_ROLE_ADMIN, false, false, true) == MH_OFFRE_PERMIS);
	CHECK(mh_offre_droit(MH_OFFRE_PROPOSER, MH_ROLE_OWNER, false, true, true) == MH_OFFRE_INTERDIT);
	CHECK(mh_offre_droit(MH_OFFRE_PROPOSER, MH_ROLE_VIEWER, false, false, true) == MH_OFFRE_INTERDIT);
	CHECK(mh_offre_droit(MH_OFFRE_PROPOSER, MH_ROLE_NONE, false, false, true) == MH_OFFRE_INTERDIT);
	/* Accepter, refuser : le propriétaire de la base seulement, même un administrateur ne répond pas
	 * à sa place. */
	for (size_t a = 1; a <= 2; a++) {
		CHECK(mh_offre_droit(ACTIONS[a], MH_ROLE_OWNER, false, true, true) == MH_OFFRE_PERMIS);
		CHECK(mh_offre_droit(ACTIONS[a], MH_ROLE_OWNER, false, false, true) == MH_OFFRE_INTERDIT);
		CHECK(mh_offre_droit(ACTIONS[a], MH_ROLE_ADMIN, false, false, true) == MH_OFFRE_INTERDIT);
		CHECK(mh_offre_droit(ACTIONS[a], MH_ROLE_OPERATOR, false, false, true) == MH_OFFRE_INTERDIT);
		CHECK(mh_offre_droit(ACTIONS[a], MH_ROLE_ADMIN, false, true, true) == MH_OFFRE_PERMIS);
		CHECK(mh_offre_droit(ACTIONS[a], MH_ROLE_NONE, false, true, true) == MH_OFFRE_INTERDIT);
		CHECK(mh_offre_droit(ACTIONS[a], MH_ROLE_OWNER, false, true, false) == MH_OFFRE_DEJA_TRAITEE);
		/* Les droits passent avant l'état : un autre compte n'apprend pas que c'est déjà traité. */
		CHECK(mh_offre_droit(ACTIONS[a], MH_ROLE_OWNER, false, false, false) == MH_OFFRE_INTERDIT);
	}
	/* Retirer : l'équipe, tant que la proposition attend. */
	CHECK(mh_offre_droit(MH_OFFRE_RETIRER, MH_ROLE_OPERATOR, false, false, true) == MH_OFFRE_PERMIS);
	CHECK(mh_offre_droit(MH_OFFRE_RETIRER, MH_ROLE_ADMIN, false, false, false) == MH_OFFRE_DEJA_TRAITEE);
	CHECK(mh_offre_droit(MH_OFFRE_RETIRER, MH_ROLE_OWNER, false, true, true) == MH_OFFRE_INTERDIT);
	CHECK(mh_offre_droit((mh_offre_action)42, MH_ROLE_ADMIN, false, true, true) == MH_OFFRE_INTERDIT);
}

static void notes(void)
{
	CHECK(note("Correctif de sécurité, à installer avant le 20.") == 1);
	CHECK(note("Ligne 1\nLigne 2\tavec tabulation") == 1);
	CHECK(note("✓") == 1);
	CHECK(note("") == 0);
	CHECK(note("  \n\t ") == 0);
	CHECK(mh_offre_note(nullptr, 0) == 0);
	CHECK(note("retour\r\nchariot") == -1);
	CHECK(note("cloche \a") == -1);
	CHECK(note("suppr \x7f") == -1);
	CHECK(note("C1 \xc2\x85") == -1);
	CHECK(note("tronqué \xc3") == -1);
	CHECK(note("trop long \xc0\xaf") == -1);
	CHECK(note("substitut \xed\xa0\x80") == -1);
	CHECK(note("hors \xf4\x90\x80\x80") == -1);
	CHECK(mh_offre_note("a\0b", 3) == -1);
	char grand[MH_OFFRE_NOTE_MAX + 2];
	memset(grand, 'a', sizeof grand);
	CHECK(mh_offre_note(grand, MH_OFFRE_NOTE_MAX) == 1);
	CHECK(mh_offre_note(grand, MH_OFFRE_NOTE_MAX + 1) == -1);
	/* Blanc au-delà de la taille : refusé (la taille passe avant). */
	memset(grand, ' ', sizeof grand);
	CHECK(mh_offre_note(grand, MH_OFFRE_NOTE_MAX + 1) == -1);
}

static void plan_et_nom(void)
{
	mh_plan p;
	CHECK(mh_offre_plan(1797379200, &p) == 0);
	CHECK(p.nb == 1 && p.b && p.b[0].at_s == 1797379200 && p.b[0].at_ns == 0);
	CHECK(!p.b[0].has_share && !p.b[0].has_min && !p.b[0].has_mps && p.b[0].nmps == 0);
	CHECK(p.window_min == MH_OFFRE_FENETRE_MIN && p.window_min == 120 && p.jitter_min == 0);
	free(p.b);

	mh_buf b;
	mh_buf_init(&b, 0);
	CHECK(mh_offre_nom(12, "QVNT", 4, "2.9.0", 5, &b) == 0);
	CHECK(b.len == strlen(b.data) + 1 && !strcmp(b.data, "Proposition n° 12 acceptée : QVNT, 2.9.0"));
	mh_buf_free(&b);
	mh_buf_init(&b, 0);
	CHECK(mh_offre_nom(-3, "Q\nV\0T", 5, "2.\x7f", 3, &b) == 0);
	CHECK(b.len == strlen(b.data) + 1 && !strcmp(b.data, "Proposition n° -3 acceptée : Q?V?T, 2.?"));
	mh_buf_free(&b);
}

int main(void)
{
	droits();
	notes();
	plan_et_nom();
	printf("test-bases-offres : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
