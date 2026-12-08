/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
#include "nom_hub.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Lit un point de code UTF-8 strict (ni surlong, ni substitut, ni au-delà de U+10FFFF) ; rend sa
 * longueur en octets, 0 si la suite est invalide. */
static size_t lire_cp(const unsigned char *s, size_t n, uint32_t *cp)
{
	if (n == 0)
		return 0;
	unsigned char b = s[0];
	if (b < 0x80) {
		*cp = b;
		return 1;
	}
	size_t w;
	uint32_t v, min;
	if (b >= 0xC2 && b <= 0xDF) {
		w = 2, v = b & 0x1F, min = 0x80;
	} else if (b >= 0xE0 && b <= 0xEF) {
		w = 3, v = b & 0x0F, min = 0x800;
	} else if (b >= 0xF0 && b <= 0xF4) {
		w = 4, v = b & 0x07, min = 0x10000;
	} else {
		return 0;
	}
	if (n < w)
		return 0;
	for (size_t i = 1; i < w; i++) {
		if ((s[i] & 0xC0) != 0x80)
			return 0;
		v = (v << 6) | (s[i] & 0x3F);
	}
	if (v < min || v > 0x10FFFF || (v >= 0xD800 && v <= 0xDFFF))
		return 0;
	*cp = v;
	return w;
}

static bool controle(uint32_t c)
{
	return c < 0x20 || (c >= 0x7F && c <= 0x9F);
}

/* Blancs Unicode (propriété White_Space), hors contrôles et séparateurs refusés. */
static bool blanc(uint32_t c)
{
	return c == 0x20 || c == 0xA0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200A) || c == 0x202F ||
	       c == 0x205F || c == 0x3000;
}

static bool refuse(uint32_t c)
{
	return c == 0x2028 || c == 0x2029 || c == 0x200E || c == 0x200F || (c >= 0x202A && c <= 0x202E) ||
	       (c >= 0x2066 && c <= 0x2069);
}

mh_nom_res mh_nom_hub_nettoyer(const char *s, size_t n, char **out)
{
	*out = nullptr;
	if (!s && n)
		return MH_NOM_INVALIDE;
	/* Le résultat n'est jamais plus long que l'entrée. */
	char *r = malloc(n + 1);
	if (!r)
		return MH_NOM_MEMOIRE;
	const unsigned char *u = (const unsigned char *)s;
	size_t o = 0, chars = 0;
	bool espace_due = false;
	for (size_t i = 0; i < n;) {
		uint32_t c;
		size_t w = lire_cp(u + i, n - i, &c);
		if (w == 0 || refuse(c)) {
			free(r);
			return MH_NOM_INVALIDE;
		}
		if (controle(c)) {
			i += w;
			continue;
		}
		if (blanc(c)) {
			espace_due = o > 0; /* rien en tête */
			i += w;
			continue;
		}
		if (espace_due) {
			r[o++] = ' ';
			chars++;
			espace_due = false;
		}
		memcpy(r + o, u + i, w);
		o += w;
		chars++;
		i += w;
	}
	if (o == 0) {
		free(r);
		return MH_NOM_VIDE;
	}
	if (chars > MH_NOM_HUB_MAX) {
		free(r);
		return MH_NOM_TROP_LONG;
	}
	r[o] = '\0';
	*out = r;
	return MH_NOM_OK;
}

const char *mh_nom_hub_raison(mh_nom_res r)
{
	switch (r) {
	case MH_NOM_OK:
		return "nom accepté";
	case MH_NOM_VIDE:
		return "nom vide : retour au nom par défaut";
	case MH_NOM_TROP_LONG:
		return "nom trop long (60 caractères au plus)";
	case MH_NOM_INVALIDE:
		return "caractère refusé dans le nom";
	case MH_NOM_MEMOIRE:
		return "mémoire épuisée";
	}
	return "nom refusé";
}
