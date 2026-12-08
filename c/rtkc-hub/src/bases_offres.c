/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* « Proposer au propriétaire » une mise à jour (bases_offres.h). */
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

#include "bases_offres.h"

mh_offre_verdict mh_offre_droit(mh_offre_action a, mh_role role, bool agent, bool proprietaire, bool en_attente)
{
	if (agent)
		return MH_OFFRE_INTERDIT;
	switch (a) {
	case MH_OFFRE_PROPOSER:
		return role >= MH_ROLE_OPERATOR ? MH_OFFRE_PERMIS : MH_OFFRE_INTERDIT;
	case MH_OFFRE_RETIRER:
		if (role < MH_ROLE_OPERATOR)
			return MH_OFFRE_INTERDIT;
		return en_attente ? MH_OFFRE_PERMIS : MH_OFFRE_DEJA_TRAITEE;
	case MH_OFFRE_ACCEPTER:
	case MH_OFFRE_REFUSER:
		if (!proprietaire || role == MH_ROLE_NONE)
			return MH_OFFRE_INTERDIT;
		return en_attente ? MH_OFFRE_PERMIS : MH_OFFRE_DEJA_TRAITEE;
	}
	return MH_OFFRE_INTERDIT;
}

/* Longueur de la séquence UTF-8 valide qui commence en s[i] (1 à 4), ou 0. */
static size_t utf8_seq(const unsigned char *s, size_t n, size_t i)
{
	unsigned char c = s[i];
	if (c < 0x80)
		return 1;
	size_t l;
	unsigned min, cp;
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

int mh_offre_note(const char *s, size_t n)
{
	if (!s || n == 0)
		return 0;
	if (n > MH_OFFRE_NOTE_MAX)
		return -1;
	const unsigned char *u = (const unsigned char *)s;
	bool visible = false;
	for (size_t i = 0; i < n;) {
		size_t l = utf8_seq(u, n, i);
		if (!l)
			return -1;
		if (l == 1) {
			unsigned char c = u[i];
			if ((c < 0x20 && c != '\n' && c != '\t') || c == 0x7F)
				return -1;
			if (c > 0x20)
				visible = true;
		} else {
			/* C1 (U+0080 à U+009F) : caractères de commande. */
			if (l == 2 && u[i] == 0xC2 && u[i + 1] < 0xA0)
				return -1;
			visible = true;
		}
		i += l;
	}
	return visible ? 1 : 0;
}

int mh_offre_plan(int64_t maintenant_s, mh_plan *p)
{
	memset(p, 0, sizeof *p);
	p->b = calloc(1, sizeof *p->b);
	if (!p->b)
		return -1;
	p->nb = 1;
	p->b[0].at_s = maintenant_s;
	p->b[0].at_ns = 0;
	p->window_min = MH_OFFRE_FENETRE_MIN;
	p->jitter_min = 0;
	return 0;
}

static void propre(mh_buf *out, const char *s, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		mh_buf_putc(out, c < 0x20 || c == 0x7F ? '?' : (char)c);
	}
}

int mh_offre_nom(int64_t id, const char *mp, size_t mpl, const char *version, size_t vl, mh_buf *out)
{
	mh_buf_putf(out, "Proposition n° %" PRId64 " acceptée : ", id);
	propre(out, mp, mpl);
	mh_buf_puts(out, ", ");
	propre(out, version, vl);
	mh_buf_putc(out, 0);
	return mh_buf_failed(out) ? -1 : 0;
}
