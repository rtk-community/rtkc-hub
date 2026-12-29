/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Ce qui est toujours vrai d'un texte cité (src/interne_texte.h) : essai unitaire et fuzz. */
#ifndef MH_ESSAI_INTERNE_CITATION_H
#define MH_ESSAI_INTERNE_CITATION_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "interne_texte.h"
#include "text.h"

#define EXIGE(c)                                                                             \
	do {                                                                                 \
		if (!(c)) {                                                                  \
			fprintf(stderr, "ÉCHEC %s:%d : %s\n", __FILE__, __LINE__, #c);       \
			abort();                                                             \
		}                                                                            \
	} while (0)

static inline void citation_verifier(const char *s, size_t n, size_t max)
{
	mh_buf b, deux, relu;
	mh_buf_init(&b, 0);
	mh_buf_init(&deux, 0);
	mh_buf_init(&relu, 0);
	EXIGE(mh_interne_citer(s, n, max, &b) == 0);
	const char *t = b.data ? b.data : "";
	/* De l'UTF-8 valide : le relire ne le change pas. */
	mh_utf8_lossy(t, b.len, &relu);
	EXIGE(relu.len == b.len && (!b.len || !memcmp(relu.data, t, b.len)));
	/* `max` caractères, et « … » en plus. */
	EXIGE(mh_utf8_chars(t, b.len) <= max + 1);
	/* Une ligne, sans blanc aux bouts ni répété, sans commande, sans renversement, sans « ». */
	bool espace = true;
	for (size_t i = 0; i < b.len;) {
		uint32_t c;
		i += mh_utf8_dec((const unsigned char *)t + i, b.len - i, &c);
		EXIGE(c >= 0x20 && !(c >= 0x7F && c <= 0xA0) && c != 0xAB && c != 0xBB && c != 0x2028 && c != 0x2029);
		EXIGE(!(c >= 0x200B && c <= 0x200F) && !(c >= 0x202A && c <= 0x202E) && !(c >= 0x2060 && c <= 0x206F));
		EXIGE(c != 0x20 || !espace);
		espace = c == 0x20;
	}
	EXIGE(!b.len || !espace);
	/* Citer deux fois ne change plus rien. */
	EXIGE(mh_interne_citer(t, b.len, max + 1, &deux) == 0);
	EXIGE(deux.len == b.len && (!b.len || !memcmp(deux.data, t, b.len)));
	mh_buf_free(&b);
	mh_buf_free(&deux);
	mh_buf_free(&relu);
}

#endif
