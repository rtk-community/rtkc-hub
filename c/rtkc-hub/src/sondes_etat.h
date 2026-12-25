/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef MH_SONDES_ETAT_H
#define MH_SONDES_ETAT_H
#include <inttypes.h>
#include <stdio.h>
#include "db.h"

static inline bool mh_altitude_sonde(double alt)
{
	return alt >= -500.0 && alt <= 9000.0;
}

static inline bool mh_eteindre_sondes(mh_db *db)
{
	PGresult *r = mh_q(db, "UPDATE vbs_probes SET vbs_active=NULL, served_kind=NULL"
			      " WHERE vbs_active IS NOT NULL OR served_kind IS NOT NULL", 0, nullptr, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	return ok;
}

static inline bool mh_journal_sonde(mh_db *db, int64_t uid, const char *action, int64_t id)
{
	char acteur[24], cible[24];
	snprintf(acteur, sizeof acteur, "%" PRId64, uid);
	snprintf(cible, sizeof cible, "%" PRId64, id);
	const char *v[] = {acteur, action, cible};
	PGresult *r = mh_q(db, "INSERT INTO moderation_log (actor,action,target,details)"
			      " VALUES (NULLIF($1::bigint,0),$2,$3,'{}'::jsonb)", 3, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	return ok;
}
#endif
