/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Météo GNSS : pièces des routes SINEX-TRO (routes_tro.c) reprises par le contrôle EPN
 * (routes_epn.c). Propre au hub C.
 */
#ifndef MH_ROUTES_TRO_H
#define MH_ROUTES_TRO_H

#include "db.h"
#include "routes.h"
#include "tro.h"

/* Compte du personnel (ou administrateur si `admin`) : connexion à rendre, ou nul (réponse écrite). */
mh_db *mh_tro_entree(mh_ctx *c, bool admin, int64_t *id);
/* Base connue ? 1 oui, 0 non (404 écrite), -1 erreur (réponse écrite). */
int mh_tro_base_connue(mh_ctx *c, mh_db *db, const char *mp);
/* Délais totaux (ZHD de Saastamoinen + ZWD du PPP) d'une base pour un jour UTC « AAAA-MM-JJ »
 * (déjà vérifié), triés, un par seconde au plus, et la moyenne des positions des solutions (NAN
 * sans solution). 0 (*n peut valoir 0), ou -1 (réponse d'erreur écrite). *pts à libérer. */
int mh_tro_points_jour(mh_ctx *c, mh_db *db, const char *mp, const char *date, mh_tro_point **pts, size_t *n,
		       double moy[3]);

#endif
