/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef MH_AGE_TELEMETRIE_H
#define MH_AGE_TELEMETRIE_H
#include <stdint.h>

static inline bool mh_age_telemetrie(int64_t ns, int32_t nns, int64_t os, int32_t ons, double *valeur)
{
	/* Borner les secondes avant toute conversion en nanosecondes.
	 * Conserver la précision à la milliseconde des échantillons acceptés. */
	double secondes = (double)ns - (double)os;
	if (secondes < -4 || secondes > 3602) {
		*valeur = secondes;
		return false;
	}
	int64_t dns = (ns - os) * 1000000000 + ((int64_t)nns - ons);
	double age = (double)(dns / 1000000) / 1000.0;
	*valeur = age;
	return age >= -2.0 && age <= 3600.0;
}

#endif
