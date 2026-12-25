/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef MH_ACCORD_BASE_H
#define MH_ACCORD_BASE_H
#include "routes_meteo_commun.h"

/* Le retrait et sa journalisation doivent voir aussi les anciens accords. */
static inline bool mh_accord_base(mh_db *db, const char *mp, bool archive)
{
	const char *v[] = {MH_METEO_CLE_ACCORD, mp, archive ? "t" : "f"};
	PGresult *r = mh_q(db, "SELECT 1 FROM settings WHERE key=$1 || $2 AND value='{\"enabled\":true}'::jsonb"
			      " AND ($3::bool OR EXISTS (SELECT 1 FROM bases WHERE mountpoint=$2 AND state<>'archived'))",
			   3, v, nullptr);
	bool ok = mh_db_ok(r) && PQntuples(r) == 1;
	PQclear(r);
	return ok;
}

static inline PGresult *mh_proprietaire_accord(mh_db *db, const char *mp, bool on)
{
	const char *v[] = {mp, on ? "t" : "f"};
	return mh_q(db, "SELECT owner_id FROM bases WHERE mountpoint=$1 AND origin='local'"
			" AND (NOT $2::bool OR state<>'archived')", 2, v, nullptr);
}
#endif
