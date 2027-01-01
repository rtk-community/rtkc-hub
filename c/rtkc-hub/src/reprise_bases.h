/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef MH_REPRISE_BASES_H
#define MH_REPRISE_BASES_H
#include "config.h"
#include "db.h"

/* Administration locale. L’entrée standard contient le TSV complet. */
[[nodiscard]] int mh_reprise_bases(mh_db *db, const mh_config *cfg, bool appliquer);
#endif
