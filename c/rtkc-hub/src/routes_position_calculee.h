/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Position calculée par la Station : tâche périodique (routes_position_calculee.c). */
#ifndef MH_ROUTES_POSITION_CALCULEE_H
#define MH_ROUTES_POSITION_CALCULEE_H

#include <stddef.h>

#include "config.h"
#include "db.h"

/* Purge (400 jours) et contrôle des envois en attente. 0, ou -1 et `err`. */
NODISCARD int mh_pc_tour(mh_db *db, const mh_config *cfg, char *err, size_t el);

#endif
