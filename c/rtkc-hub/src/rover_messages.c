/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Retrait d'un message aux rovers : fonctions pures (voir rover_messages.h). Propre au hub C.
 */
#include <jansson.h>
#include <stdint.h>
#include <string.h>

#include "rover_messages.h"

bool mh_rmsg_reglage_lire(const char *txt, size_t n, bool *actif)
{
	if (!txt || n == 0 || n > MH_RMSG_REGLAGE_MAX || memchr(txt, '\0', n))
		return false;
	json_error_t e;
	json_t *v = json_loadb(txt, n, JSON_REJECT_DUPLICATES, &e);
	bool ok = false;
	if (json_is_object(v)) {
		json_t *a = json_object_get(v, "enabled");
		if (json_is_boolean(a)) {
			*actif = json_is_true(a);
			ok = true;
		}
	}
	json_decref(v);
	return ok;
}

/* Longueur de la suite UTF-8 valide qui commence en p[0..n) et son point de code ; 0 si invalide
 * (suite trop courte, octet de suite attendu absent, forme trop longue, moitié de paire de
 * substitution, au-delà de U+10FFFF). */
static size_t suite_utf8(const unsigned char *p, size_t n, uint32_t *cp)
{
	unsigned char b = p[0];
	size_t l;
	uint32_t c, min;
	if (b < 0x80) {
		*cp = b;
		return 1;
	}
	if (b >= 0xC2 && b <= 0xDF) {
		l = 2;
		c = b & 0x1Fu;
		min = 0x80;
	} else if (b >= 0xE0 && b <= 0xEF) {
		l = 3;
		c = b & 0x0Fu;
		min = 0x800;
	} else if (b >= 0xF0 && b <= 0xF4) {
		l = 4;
		c = b & 0x07u;
		min = 0x10000;
	} else {
		return 0;
	}
	if (n < l)
		return 0;
	for (size_t i = 1; i < l; i++) {
		if ((p[i] & 0xC0) != 0x80)
			return 0;
		c = (c << 6) | (p[i] & 0x3Fu);
	}
	if (c < min || c > 0x10FFFF || (c >= 0xD800 && c <= 0xDFFF))
		return 0;
	*cp = c;
	return l;
}

void mh_rmsg_avis(const char *msg, size_t n, mh_buf *out)
{
	mh_buf_puts(out, "Message de l’opérateur retiré : « ");
	const unsigned char *p = (const unsigned char *)msg;
	size_t i = 0, pris = 0;
	while (p && i < n && pris < MH_RMSG_EXTRAIT) {
		uint32_t cp = 0;
		size_t l = suite_utf8(p + i, n - i, &cp);
		if (l == 0) {
			mh_buf_putc(out, '?');
			i++;
		} else if (cp < 0x20 || cp == 0x7F || (cp >= 0x80 && cp < 0xA0)) {
			mh_buf_putc(out, ' '); /* caractère de commande : espace */
			i += l;
		} else {
			mh_buf_put(out, p + i, l);
			i += l;
		}
		pris++;
	}
	if (p && i < n)
		mh_buf_puts(out, "…");
	mh_buf_puts(out, " »");
}
