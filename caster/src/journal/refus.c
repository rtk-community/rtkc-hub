// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community

#define _POSIX_C_SOURCE 200809L

#include "journal/refus.h"

// Addition qui s'arrête au maximum au lieu de repartir de zéro.
static void ajouter(uint64_t *total, uint64_t n)
{
	*total = n > UINT64_MAX - *total ? UINT64_MAX : *total + n;
}

[[nodiscard]] static bool finie(const struct refus_case *c, time_t maintenant)
{
	return maintenant < c->debut || maintenant - c->debut >= REFUS_PERIODE_S;
}

[[nodiscard]] bool limite_refus_passer(struct limite_refus *l, const struct adresse *a, time_t maintenant,
				       uint64_t *tus, uint64_t *autres)
{
	struct adresse cle;
	adresse_cle(a, &cle);
	struct refus_case *libre = nullptr;
	struct refus_case *meme = nullptr;
	for (size_t k = 0; k < REFUS_CASES && meme == nullptr; k++) {
		struct refus_case *c = &l->cases[k];
		if (c->prise && adresse_egale(&c->cle, &cle)) {
			meme = c;
		} else if (libre == nullptr && (!c->prise || finie(c, maintenant))) {
			libre = c;
		}
	}
	*tus = 0;
	*autres = 0;
	if (meme != nullptr) {
		if (!finie(meme, maintenant)) {
			ajouter(&meme->tus, 1);
			return false;
		}
		*tus = meme->tus;
	} else if (libre != nullptr) {
		if (libre->prise) {
			ajouter(&l->tus_autres, libre->tus); // case reprise : ses refus tus ne sont pas perdus
		}
		meme = libre;
		meme->cle = cle;
		meme->prise = true;
	} else {
		ajouter(&l->tus_autres, 1);
		return false;
	}
	meme->debut = maintenant;
	meme->tus = 0;
	*autres = l->tus_autres;
	l->tus_autres = 0;
	return true;
}
