/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include <assert.h>
#include "suivi_sources.h"

int main(void)
{
	bool premiere = true;
	int erreurs = 0;
	if (!resoudre_flux(&premiere, false))
		erreurs++;
	assert(!resoudre_flux(&premiere, false));
	assert(resoudre_flux(&premiere, true));
	assert(!resoudre_flux(&premiere, false));
	if (recharger_eph(false, false, false))
		erreurs++;
	assert(recharger_eph(true, false, false));
	assert(recharger_eph(true, true, true));
	if (recharger_eph(true, true, false))
		erreurs++;
	assert(mesure_recente(60000, 30000, 10));
	assert(mesure_recente(60000, 60001, 10));
	assert(!mesure_recente(60000, 90001, 10));
	if (mesure_recente(60001, 30000, 10))
		erreurs++;
	assert(erreurs == 0);
	return 0;
}
