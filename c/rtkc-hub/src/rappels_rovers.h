/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
#ifndef MH_RAPPELS_ROVERS_H
#define MH_RAPPELS_ROVERS_H

#include "db.h"
#include "config.h"

/* Au plus un courrier par tour. 1 accepté par le serveur, 0 aucun, -1 incident. */
int mh_rappel_rover(mh_db_pool *pool, const mh_config *cfg);
#endif
