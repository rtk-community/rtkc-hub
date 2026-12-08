/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : message saisi pour « Prévenir le propriétaire » et texte du courriel
 * (src/bases_avis.c, propre au hub C). Entrée : premier octet = longueur du nom de la base, puis le
 * nom, puis le message. Propriétés : jamais de plantage ni de lecture hors de l'entrée ; un message
 * accepté n'a ni octet nul ni retour chariot ; l'objet n'a jamais de saut de ligne ; le corps
 * contient le message accepté tel quel.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "bases_avis.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size < 1)
		return 0;
	size_t mpl = data[0] % 32;
	if (mpl > size - 1)
		mpl = size - 1;
	const char *mp = (const char *)data + 1;
	size_t ml = size - 1 - mpl;
	char *msg = calloc(ml ? ml : 1, 1);
	if (!msg)
		return 0;
	if (ml)
		memcpy(msg, mp + mpl, ml);
	bool ok = mh_avis_message_ok(msg, ml);
	if (ok && (memchr(msg, 0, ml) || memchr(msg, '\r', ml) || ml > MH_AVIS_MAX))
		abort();
	if (ok) {
		mh_buf o, c;
		mh_buf_init(&o, 0);
		mh_buf_init(&c, 0);
		if (mh_avis_courriel(mp, mpl, mp, mpl, msg, ml, "https://h", &o, &c) == 0) {
			if (memchr(o.data, '\n', o.len) || memchr(o.data, '\r', o.len) || o.data[o.len - 1] != 0)
				abort();
			bool trouve = false;
			for (size_t i = 0; !trouve && i + ml <= c.len; i++)
				trouve = !memcmp(c.data + i, msg, ml);
			if (!trouve)
				abort();
		}
		mh_buf_free(&o);
		mh_buf_free(&c);
	}
	free(msg);
	return 0;
}
