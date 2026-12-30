/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef MH_ROUTES_REGISTER_H
#define MH_ROUTES_REGISTER_H

#include "routes.h"

/* Inscriptions sans compte : marques finies retirées, demandes sans flux effacées après le délai. */
void mh_inscriptions_suivre(mh_app *app);

#endif
