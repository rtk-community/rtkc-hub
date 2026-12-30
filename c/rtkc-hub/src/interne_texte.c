/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Citation d'un texte venu de l'extérieur (interne_texte.h).
 */
#include <stdint.h>

#include "interne_texte.h"
#include "text.h"

#include "mh_common.h"

static bool blanc(uint32_t c)
{
	return c <= 0x20 || (c >= 0x7F && c <= 0xA0) || c == 0x1680 || (c >= 0x2000 && c <= 0x200A) || c == 0x2028 ||
	       c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x3000;
}

/* Sans dessin, ou qui change le sens de lecture de ce qui suit. */
static bool invisible(uint32_t c)
{
	return c == 0xAD || c == 0x61C || c == 0x180E || (c >= 0x200B && c <= 0x200F) || (c >= 0x202A && c <= 0x202E) ||
	       (c >= 0x2060 && c <= 0x206F) || (c >= 0xFE00 && c <= 0xFE0F) || c == 0xFEFF ||
	       (c >= 0xFFF9 && c <= 0xFFFB) || (c >= 0xE0000 && c <= 0xE0FFF);
}

int mh_interne_citer(const char *s, size_t n, size_t max, mh_buf *out)
{
	mh_buf propre;
	mh_buf_init(&propre, 0);
	mh_utf8_lossy(s, n, &propre);
	const unsigned char *u = (const unsigned char *)propre.data;
	size_t pris = 0;
	bool espace_due = false;
	for (size_t i = 0; i < propre.len;) {
		uint32_t c;
		size_t w = mh_utf8_dec(u + i, propre.len - i, &c);
		if (!w)
			break;
		const char *p = propre.data + i;
		i += w;
		if (invisible(c))
			continue;
		if (blanc(c)) {
			espace_due = pris > 0;
			continue;
		}
		if (pris + espace_due >= max) {
			mh_buf_puts(out, "…");
			break;
		}
		if (espace_due)
			mh_buf_putc(out, ' ');
		pris += 1u + espace_due;
		espace_due = false;
		if (c == 0xAB || c == 0xBB)
			mh_buf_putc(out, '"');
		else
			mh_buf_put(out, p, w);
	}
	int rc = mh_buf_failed(&propre) || mh_buf_failed(out) ? -1 : 0;
	mh_buf_free(&propre);
	return rc;
}
