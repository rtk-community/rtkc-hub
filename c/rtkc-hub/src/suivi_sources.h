/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef MH_SUIVI_SOURCES_H
#define MH_SUIVI_SOURCES_H
#include <stdint.h>

static inline bool resoudre_flux(bool *premiere, bool down)
{
	bool resoudre = *premiere || down;
	*premiere = false;
	return resoudre;
}

static inline bool recharger_eph(bool ok, bool ligne, bool complete)
{
	return ok && (!ligne || complete);
}

static inline bool mesure_recente(int64_t now, int64_t date, uint32_t fenetre)
{
	return date > 0 && now - date >= -30000 && now - date <= 3000 * (int64_t)fenetre;
}
#endif
