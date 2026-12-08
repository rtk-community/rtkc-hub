/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Historique des envois des notifications d'alerte en base (voir alertes_envois_db.h). Propre au
 * hub C.
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "alertes_envois_db.h"
#include "log.h"

#define SQL_ENVOI_NOTER                                                                            \
	"INSERT INTO alert_deliveries (alert_id, channel, owner, resolution, ok)"                     \
	" SELECT $1::bigint, $2::text, $3::boolean, $4::boolean, $5::boolean"                        \
	" WHERE $5::boolean OR NOT EXISTS (SELECT 1 FROM alert_deliveries WHERE alert_id = $1::bigint" \
	" AND channel = $2::text AND owner = $3::boolean AND resolution = $4::boolean AND NOT ok"      \
	" AND at > now() - interval '1 hour')"

void mh_db_envoi_noter(mh_db *db, int64_t alerte, mh_envoi_canal canal, bool proprietaire, bool resolution, bool ok)
{
	char id[32];
	snprintf(id, sizeof id, "%" PRId64, alerte);
	const char *v[5] = {id, mh_envoi_canal_nom(canal), proprietaire ? "t" : "f", resolution ? "t" : "f",
			    ok ? "t" : "f"};
	PGresult *r = mh_q(db, SQL_ENVOI_NOTER, 5, v, nullptr);
	if (!mh_db_ok(r))
		mh_warn("historique des envois d'alerte : envoi non noté (%s)", r ? PQresultErrorMessage(r) : "base injoignable");
	PQclear(r);
}

int mh_db_envois_reglage(mh_db *db, int32_t *reglage, bool *illisible, char *err, size_t el)
{
	*reglage = 0;
	*illisible = false;
	const char *v[1] = {MH_ENVOIS_CLE};
	PGresult *r = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	if (!mh_db_ok(r)) {
		snprintf(err, el, "%s", r ? PQresultErrorMessage(r) : "base injoignable");
		PQclear(r);
		return -1;
	}
	if (PQntuples(r) > 0 && !PQgetisnull(r, 0, 0)) {
		const char *s = PQgetvalue(r, 0, 0);
		int32_t j;
		if (mh_envois_reglage_lire(s, strlen(s), &j))
			*reglage = j;
		else
			*illisible = true;
	}
	PQclear(r);
	return 0;
}

int mh_db_envois_purger(mh_db *db, int32_t jours, uint64_t *n, char *err, size_t el)
{
	char d[16];
	snprintf(d, sizeof d, "%" PRId32, jours);
	const char *v[1] = {d};
	PGresult *r = mh_q(db, "DELETE FROM alert_deliveries WHERE at < now() - make_interval(days => $1::int)", 1, v,
			   nullptr);
	if (!mh_db_ok(r)) {
		snprintf(err, el, "%s", r ? PQresultErrorMessage(r) : "base injoignable");
		PQclear(r);
		return -1;
	}
	*n += strtoull(PQcmdTuples(r), nullptr, 10);
	PQclear(r);
	return 0;
}
