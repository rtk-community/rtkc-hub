// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Rapport de la reprise : voir rapport.h.

#define _POSIX_C_SOURCE 200809L

#include "reprise/rapport.h"

#include <stdarg.h>
#include <stdckdint.h>
#include <stdlib.h>
#include <string.h>

enum { ECHAPPER_MAX = 200, DETAIL_MAX = 1024 };

[[nodiscard]] const char *reprise_statut_nom(enum reprise_statut s)
{
	switch (s) {
	case REPRISE_IDENTIQUE:
		return "IDENTIQUE";
	case REPRISE_CONVERTI:
		return "CONVERTI";
	case REPRISE_REMARQUE:
		return "REMARQUE";
	case REPRISE_SANS_EQUIVALENT:
		return "SANS-ÉQUIVALENT";
	case REPRISE_INCONNU:
		return "INCONNU";
	case REPRISE_REFUSE:
		return "REFUSÉ";
	case REPRISE_DIFFERENT:
		return "DIFFÉRENT";
	case REPRISE_ABSENT:
		return "ABSENT";
	case REPRISE_EN_PLUS:
		return "EN-PLUS";
	case REPRISE_NB_STATUTS:
		break;
	}
	return "?";
}

[[nodiscard]] bool reprise_statut_ecart(enum reprise_statut s)
{
	return s != REPRISE_IDENTIQUE && s != REPRISE_CONVERTI && s != REPRISE_REMARQUE;
}

[[nodiscard]] char *reprise_echapper(const char *d, size_t n)
{
	bool coupe = n > ECHAPPER_MAX;
	if (coupe) {
		n = ECHAPPER_MAX;
	}
	char *s = malloc(n * 4 + 8);
	if (s == nullptr) {
		return nullptr;
	}
	size_t j = 0;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)d[i];
		if (c == '\\') {
			s[j++] = '\\';
			s[j++] = '\\';
		} else if (c >= 0x20 && c < 0x7F) {
			s[j++] = (char)c;
		} else {
			static const char hex[] = "0123456789abcdef";
			s[j++] = '\\';
			s[j++] = 'x';
			s[j++] = hex[c >> 4];
			s[j++] = hex[c & 0x0F];
		}
	}
	if (coupe) {
		memcpy(s + j, "\xe2\x80\xa6", 3); // « … »
		j += 3;
	}
	s[j] = '\0';
	return s;
}

void rapport_ajouter(struct reprise_rapport *r, enum reprise_statut s, const char *rubrique, const char *objet,
		     const char *format, ...)
{
	char detail[DETAIL_MAX];
	va_list ap;
	va_start(ap, format);
	vsnprintf(detail, sizeof detail, format, ap);
	va_end(ap);

	if (r->nb == r->capacite) {
		size_t c;
		if (ckd_mul(&c, r->capacite == 0 ? (size_t)32 : r->capacite, (size_t)2)) {
			r->memoire_epuisee = true;
			return;
		}
		struct reprise_element *nv = realloc(r->elements, c * sizeof *nv);
		if (nv == nullptr) {
			r->memoire_epuisee = true;
			return;
		}
		r->elements = nv;
		r->capacite = c;
	}
	struct reprise_element e = {
		.statut = s,
		.rubrique = strdup(rubrique),
		.objet = reprise_echapper(objet, strlen(objet)),
		.detail = strdup(detail),
	};
	if (e.rubrique == nullptr || e.objet == nullptr || e.detail == nullptr) {
		free(e.rubrique);
		free(e.objet);
		free(e.detail);
		r->memoire_epuisee = true;
		return;
	}
	r->elements[r->nb++] = e;
	r->compte[s]++;
}

[[nodiscard]] size_t rapport_ecarts(const struct reprise_rapport *r)
{
	size_t n = r->memoire_epuisee ? 1 : 0;
	for (int s = 0; s < REPRISE_NB_STATUTS; s++) {
		if (reprise_statut_ecart((enum reprise_statut)s)) {
			n += r->compte[s];
		}
	}
	return n;
}

void rapport_ecrire(const struct reprise_rapport *r, FILE *f, bool tous)
{
	for (size_t k = 0; k < r->nb; k++) {
		const struct reprise_element *e = &r->elements[k];
		if (!tous && e->statut == REPRISE_IDENTIQUE) {
			continue;
		}
		fprintf(f, "[%s] %s « %s » : %s\n", reprise_statut_nom(e->statut), e->rubrique, e->objet, e->detail);
	}
	if (r->memoire_epuisee) {
		fprintf(f, "[INCOMPLET] mémoire épuisée : des éléments manquent à ce rapport\n");
	}
}

void rapport_totaux(const struct reprise_rapport *r, FILE *f)
{
	for (int s = 0; s < REPRISE_NB_STATUTS; s++) {
		fprintf(f, "  %-16s %zu%s\n", reprise_statut_nom((enum reprise_statut)s), r->compte[s],
			reprise_statut_ecart((enum reprise_statut)s) && r->compte[s] > 0 ? "   <- écart" : "");
	}
}

void rapport_liberer(struct reprise_rapport *r)
{
	for (size_t k = 0; k < r->nb; k++) {
		free(r->elements[k].rubrique);
		free(r->elements[k].objet);
		free(r->elements[k].detail);
	}
	free(r->elements);
	*r = (struct reprise_rapport){};
}
