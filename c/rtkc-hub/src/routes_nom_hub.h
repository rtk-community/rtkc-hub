/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Nom du hub gardé dans la base (réglage « hub:name », src/routes_nom_hub.c), pour les autres
 * routes : annonce publique /.well-known/rtkc-hub (src/routes_core.c).
 */
#ifndef MH_ROUTES_NOM_HUB_H
#define MH_ROUTES_NOM_HUB_H

#include "app.h"

/* Nom gardé, revérifié par mh_nom_hub_nettoyer ; sans réglage valable : MH_NOM_HUB_DEFAUT.
 * Chaîne allouée (free), nulle si la base refuse ou manque de mémoire. */
[[nodiscard]] char *mh_nom_hub_garde(mh_app *app);

#endif
