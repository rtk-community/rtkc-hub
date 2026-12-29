// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef MH_HOTE_MUETTE_H
#define MH_HOTE_MUETTE_H
#include <stdint.h>
#define MH_HOTE_MUET_S 600

/* -1 garde une éventuelle alerte pendant la grâce, 0 résout, 1 signale un agent qui s'est tu, 2 un
 * agent réglé qui n'a encore jamais rien envoyé. */
static inline int mh_hote_muette(bool configure, bool inventaire, int64_t depuis_ms, double age_s)
{
	if (!configure || age_s <= MH_HOTE_MUET_S)
		return 0;
	return depuis_ms < MH_HOTE_MUET_S * 1000 ? -1 : inventaire ? 1 : 2;
}
#endif
