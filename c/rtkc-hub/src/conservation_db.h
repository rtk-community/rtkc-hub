/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Réglage de conservation lu en base (table `settings`, clé « conservation:jours »), propre au hub
 * C (audit de conservation, D1). Partagé par la purge (mh-poller, mh-hubctl) et le back-office.
 */
#ifndef MH_CONSERVATION_DB_H
#define MH_CONSERVATION_DB_H

#include <stddef.h>
#include <stdint.h>

#include "conservation.h"
#include "db.h"

/* Réglage du back-office lu en base, puis durées en vigueur pour `retention_days`. Réglage absent :
 * *reglage = 0 ; illisible : 0 et *illisible vrai. 0, ou -1 si la base refuse (err). */
NODISCARD int mh_db_conservation(mh_db *db, int64_t retention_days, mh_conservation *out, int32_t *reglage,
				 bool *illisible, char *err, size_t el);

#endif
