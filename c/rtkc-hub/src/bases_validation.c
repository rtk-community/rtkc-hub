/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Validation des bases (règles pures, voir bases_validation.h).
 */
#include <string.h>

#include "bases_validation.h"

static bool est(const char *s, const char *lit)
{
	return s && !strcmp(s, lit);
}

static bool en_service(const char *s)
{
	return est(s, "active") || est(s, "degraded");
}

bool mh_bases_en_pause(const char *etat)
{
	return est(etat, "quarantine") || est(etat, "archived");
}

bool mh_bases_validee(const char *courant, const char *avant)
{
	return en_service(courant) || (mh_bases_en_pause(courant) && en_service(avant));
}

const char *mh_bases_reprise(const char *courant, const char *avant)
{
	if (!mh_bases_en_pause(courant))
		return nullptr;
	return en_service(avant) ? (est(avant, "active") ? "active" : "degraded") : "validation";
}

const char *mh_bases_transition_refus(const char *courant, const char *avant, const char *cible, bool peut_valider)
{
	if (!en_service(cible) || mh_bases_validee(courant, avant))
		return nullptr;
	if (est(courant, "validation")) {
		if (!est(cible, "active"))
			return "base à valider : validez-la d'abord (état « active »)";
		return peut_valider ? nullptr : "base à valider : seule l'équipe la valide";
	}
	return "base jamais validée : remettez-la « à valider » (état « validation »), puis validez-la";
}
