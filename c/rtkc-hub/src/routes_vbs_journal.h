/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Durée du journal de vbsd (routes_vbs_journal.c, propre au hub C) : remise d'accord de
 * journal.conf avec le réglage enregistré, au démarrage du back-office. */
#ifndef MH_ROUTES_VBS_JOURNAL_H
#define MH_ROUTES_VBS_JOURNAL_H

#include "config.h"
#include "db.h"

void mh_vbsj_sync_demarrage(mh_db *db, const mh_config *cfg);

#endif
