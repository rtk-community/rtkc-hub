/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : retrait d'un message aux rovers (src/rover_messages.c, propre au hub C).
 * Entrées extérieures : la valeur du réglage lue en base (clé « rovers:messages:retrait ») et le
 * texte d'un message d'opérateur, repris dans l'événement de retrait.
 * Propriétés : jamais de plantage, de lecture hors de l'entrée ni de fuite ; lecture
 * déterministe ; aucune valeur acceptée au-delà de MH_RMSG_REGLAGE_MAX octets ; le texte de
 * l'événement est de l'UTF-8 valide, sans octet nul ni caractère de commande, borné.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "rover_messages.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static bool valide(const unsigned char *p, size_t n)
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
		    (c >= 0xD800 && c <= 0xDFFF) || c < 0x20 || c == 0x7F || (c >= 0x80 && c < 0xA0))
			return false;
		i += l;
	}
	return true;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	char *txt = malloc(size ? size : 1);
	if (!txt)
		return 0;
	if (size)
		memcpy(txt, data, size);
	bool a = false, b = true;
	bool ra = mh_rmsg_reglage_lire(txt, size, &a), rb = mh_rmsg_reglage_lire(txt, size, &b);
	if (ra != rb || (ra && a != b) || (!ra && (a != false || b != true)))
		abort();
	if (ra && size > MH_RMSG_REGLAGE_MAX)
		abort();
	mh_buf out;
	mh_buf_init(&out, 0);
	mh_rmsg_avis(txt, size, &out);
	if (mh_buf_failed(&out) || !out.data || !valide((const unsigned char *)out.data, out.len) ||
	    out.len > 4 * MH_RMSG_EXTRAIT + 64)
		abort();
	mh_buf_free(&out);
	free(txt);
	return 0;
}
