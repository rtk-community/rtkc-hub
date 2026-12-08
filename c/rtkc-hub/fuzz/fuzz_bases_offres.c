/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : note saisie avec une proposition de mise à jour (ou une réponse du
 * propriétaire), nom du plan créé à l'acceptation, droits (src/bases_offres.c, propre au hub C).
 * Entrée : premier octet = longueur du nom de la base, puis le nom, puis la note. Propriétés :
 * jamais de plantage ni de lecture hors de l'entrée ; une note gardée n'a ni octet nul ni retour
 * chariot et tient dans MH_OFFRE_NOTE_MAX ; le nom du plan n'a aucun caractère de commande ; un
 * compte IA n'a jamais aucun droit.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "bases_offres.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size < 1)
		return 0;
	size_t mpl = data[0] % 32;
	if (mpl > size - 1)
		mpl = size - 1;
	const char *mp = (const char *)data + 1;
	size_t nl = size - 1 - mpl;
	char *n = calloc(nl ? nl : 1, 1);
	if (!n)
		return 0;
	if (nl)
		memcpy(n, mp + mpl, nl);
	int r = mh_offre_note(n, nl);
	if (r < -1 || r > 1 || (r == 1 && (memchr(n, 0, nl) || memchr(n, '\r', nl) || nl > MH_OFFRE_NOTE_MAX)))
		abort();
	mh_buf b;
	mh_buf_init(&b, 0);
	if (mh_offre_nom((int64_t)data[0] - 128, mp, mpl, n, nl, &b) == 0) {
		if (b.len == 0 || b.data[b.len - 1] != 0)
			abort();
		for (size_t i = 0; i + 1 < b.len; i++) {
			unsigned char c = (unsigned char)b.data[i];
			if (c < 0x20 || c == 0x7F)
				abort();
		}
	}
	mh_buf_free(&b);
	mh_role role = (mh_role)((int)(data[0] % 5) - 1);
	for (int a = 0; a < 4; a++)
		if (mh_offre_droit((mh_offre_action)a, role, true, data[0] & 1, data[0] & 2) != MH_OFFRE_INTERDIT)
			abort();
	free(n);
	return 0;
}
