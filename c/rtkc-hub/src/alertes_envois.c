/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Historique des envois des notifications d'alerte : bornes et réglage (voir alertes_envois.h).
 * Propre au hub C.
 */
#include "alertes_envois.h"
#include "conservation.h"

bool mh_envois_jours_valides(int64_t j)
{
	return j >= MH_ENVOIS_MIN_JOURS && j <= MH_ENVOIS_MAX_JOURS;
}

int32_t mh_envois_jours(int64_t reglage, int32_t plafond)
{
	int32_t j = mh_envois_jours_valides(reglage) ? (int32_t)reglage : MH_ENVOIS_DEFAUT_JOURS;
	return plafond >= 1 && plafond < j ? plafond : j;
}

const char *mh_envoi_canal_nom(mh_envoi_canal c)
{
	switch (c) {
	case MH_ENVOI_COURRIEL:
		return "email";
	case MH_ENVOI_TELEGRAM:
		return "telegram";
	case MH_ENVOI_WEBHOOK:
		return "webhook";
	}
	return "webhook";
}

bool mh_envois_reglage_lire(const char *txt, size_t n, int32_t *jours)
{
	/* Même forme que le plafond de conservation, mêmes bornes (1 à 182). */
	return mh_conservation_reglage_lire(txt, n, jours);
}
