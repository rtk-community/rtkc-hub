/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* « Prévenir le propriétaire » d'une base (bases_avis.h). */
#include <string.h>

#include "bases_avis.h"

/* Longueur de la séquence UTF-8 valide qui commence en s[i] (1 à 4), ou 0. */
static size_t utf8_seq(const unsigned char *s, size_t n, size_t i)
{
	unsigned char c = s[i];
	if (c < 0x80)
		return 1;
	size_t l;
	unsigned min;
	unsigned cp;
	if (c >= 0xC2 && c <= 0xDF) {
		l = 2, min = 0x80, cp = c & 0x1Fu;
	} else if (c >= 0xE0 && c <= 0xEF) {
		l = 3, min = 0x800, cp = c & 0x0Fu;
	} else if (c >= 0xF0 && c <= 0xF4) {
		l = 4, min = 0x10000, cp = c & 0x07u;
	} else {
		return 0;
	}
	if (n - i < l)
		return 0;
	for (size_t k = 1; k < l; k++) {
		if ((s[i + k] & 0xC0) != 0x80)
			return 0;
		cp = (cp << 6) | (s[i + k] & 0x3Fu);
	}
	if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
		return 0;
	return l;
}

bool mh_avis_message_ok(const char *s, size_t n)
{
	if (!s || n == 0 || n > MH_AVIS_MAX)
		return false;
	const unsigned char *u = (const unsigned char *)s;
	bool visible = false;
	for (size_t i = 0; i < n;) {
		size_t l = utf8_seq(u, n, i);
		if (!l)
			return false;
		if (l == 1) {
			unsigned char c = u[i];
			if ((c < 0x20 && c != '\n' && c != '\t') || c == 0x7F)
				return false;
			if (c > 0x20)
				visible = true;
		} else {
			/* C1 (U+0080 à U+009F) : caractères de commande. */
			if (l == 2 && u[i] == 0xC2 && u[i + 1] < 0xA0)
				return false;
			visible = true;
		}
		i += l;
	}
	return visible;
}

int mh_avis_courriel(const char *mp, size_t mpl, const char *auteur, size_t al, const char *msg, size_t ml,
		     const char *url, mh_buf *objet, mh_buf *corps)
{
	mh_buf_puts(objet, "[Hub de RTK Community] base ");
	for (size_t i = 0; i < mpl; i++) {
		unsigned char c = (unsigned char)mp[i];
		mh_buf_putc(objet, c < 0x20 || c == 0x7F ? '?' : (char)c);
	}
	mh_buf_puts(objet, " : message de l'équipe du réseau");
	mh_buf_putc(objet, 0);
	mh_buf_puts(corps, "Bonjour,\n\nL'équipe du réseau (compte « ");
	for (size_t i = 0; i < al; i++) {
		unsigned char c = (unsigned char)auteur[i];
		mh_buf_putc(corps, c < 0x20 || c == 0x7F ? '?' : (char)c);
	}
	mh_buf_puts(corps, " ») vous écrit au sujet de votre base ");
	for (size_t i = 0; i < mpl; i++) {
		unsigned char c = (unsigned char)mp[i];
		mh_buf_putc(corps, c < 0x20 || c == 0x7F ? '?' : (char)c);
	}
	mh_buf_puts(corps, " :\n\n");
	mh_buf_put(corps, msg, ml);
	mh_buf_puts(corps, "\n\nCe message vous est envoyé parce que vous êtes propriétaire de cette base dans le "
			   "Hub de RTK Community.\nDétail de la base : ");
	mh_buf_puts(corps, url ? url : "(adresse du hub)");
	mh_buf_puts(corps, "\n");
	mh_buf_putc(corps, 0);
	return mh_buf_failed(objet) || mh_buf_failed(corps) ? -1 : 0;
}
