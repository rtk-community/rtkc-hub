// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community

#define _POSIX_C_SOURCE 200809L

#include "commun/erreur.h"

#include <openssl/crypto.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

void erreur_effacer(struct erreur *e)
{
	OPENSSL_cleanse(e->texte, sizeof e->texte);
	e->ligne = 0;
	e->colonne = 0;
	e->texte[0] = '\0';
}

void utf8_retirer_coupure(char *texte)
{
	size_t n = strlen(texte);
	size_t debut = n;
	// Remonte au premier octet du dernier caractère (au plus 3 octets de suite).
	while (debut > 0 && n - debut < 4 && ((unsigned char)texte[debut - 1] & 0xC0U) == 0x80U) {
		debut--;
	}
	if (debut == 0) {
		return;
	}
	unsigned char tete = (unsigned char)texte[debut - 1];
	size_t attendu;
	if (tete < 0x80U) {
		return; // ASCII : rien de coupé
	} else if ((tete & 0xE0U) == 0xC0U) {
		attendu = 2;
	} else if ((tete & 0xF0U) == 0xE0U) {
		attendu = 3;
	} else if ((tete & 0xF8U) == 0xF0U) {
		attendu = 4;
	} else {
		attendu = 0; // octet de tête invalide : on le retire aussi
	}
	if (n - (debut - 1) != attendu) {
		texte[debut - 1] = '\0';
	}
}

[[gnu::format(printf, 4, 0)]] static void fixer(struct erreur *e, unsigned long ligne,
						 unsigned long colonne, const char *format, va_list ap)
{
	OPENSSL_cleanse(e->texte, sizeof e->texte);
	e->ligne = ligne;
	e->colonne = colonne;
	int n = vsnprintf(e->texte, sizeof e->texte, format, ap);
	if (n < 0) {
		e->texte[0] = '\0';
	}
	utf8_retirer_coupure(e->texte);
	if (e->texte[0] == '\0') {
		// Un message vide ne doit jamais passer pour « pas d'erreur ».
		snprintf(e->texte, sizeof e->texte, "erreur");
	}
}

void erreur_fixer(struct erreur *e, unsigned long ligne, const char *format, ...)
{
	va_list ap;
	va_start(ap, format);
	fixer(e, ligne, 0, format, ap);
	va_end(ap);
}

void erreur_fixer_position(struct erreur *e, unsigned long ligne, unsigned long colonne,
			   const char *format, ...)
{
	va_list ap;
	va_start(ap, format);
	fixer(e, ligne, colonne, format, ap);
	va_end(ap);
}

[[nodiscard]] bool erreur_presente(const struct erreur *e)
{
	return e->texte[0] != '\0';
}
