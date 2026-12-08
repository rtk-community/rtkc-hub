/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Réglage de conservation lu en base (voir conservation_db.h). Propre au hub C.
 */
#include <stdio.h>
#include <string.h>

#include "conservation_db.h"

int mh_db_conservation(mh_db *db, int64_t retention_days, mh_conservation *out, int32_t *reglage, bool *illisible,
		       char *err, size_t el)
{
	*reglage = 0;
	*illisible = false;
	const char *v[1] = {MH_CONSERVATION_CLE};
	PGresult *r = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	if (!mh_db_ok(r)) {
		snprintf(err, el, "%s", r ? PQresultErrorMessage(r) : "base injoignable");
		PQclear(r);
		return -1;
	}
	if (PQntuples(r) > 0 && !PQgetisnull(r, 0, 0)) {
		const char *s = PQgetvalue(r, 0, 0);
		int32_t j;
		if (mh_conservation_reglage_lire(s, strlen(s), &j))
			*reglage = j;
		else
			*illisible = true;
	}
	PQclear(r);
	mh_conservation_calculer(retention_days, *reglage, out);
	return 0;
}
