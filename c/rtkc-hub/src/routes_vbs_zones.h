/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Zones de vbsd (routes_vbs_zones.c, propre au hub C) : zones.txt remis d'accord avec le réglage
 * enregistré, au démarrage du back-office. */
#ifndef MH_ROUTES_VBS_ZONES_H
#define MH_ROUTES_VBS_ZONES_H

#include "config.h"
#include "db.h"

void mh_vbsz_sync_demarrage(mh_db *db, const mh_config *cfg);

#endif
