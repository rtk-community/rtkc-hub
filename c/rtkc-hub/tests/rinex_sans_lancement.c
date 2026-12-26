/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Binaire d’essai seulement. Le refus reste limité à la route RINEX. */
#include "fond.h"

static int refuser_lancement(mh_app *app, mh_fond_fn fn, void *arg, void (*liberer)(void *))
{
	(void)app;
	(void)fn;
	liberer(arg);
	return -1;
}

#define mh_fond_lancer refuser_lancement
#include "../src/routes_rover_rinex.c"
