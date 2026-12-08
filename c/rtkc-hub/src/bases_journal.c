/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Journal des bases (bases_journal.h) : réglage lu en base, écriture d'un évènement.
 */
#include <stdlib.h>
#include <string.h>

#include "bases_journal.h"
#include "comptes.h"
#include "json.h"
#include "log.h"
#include "outils_routes.h"

#include "mh_common.h"

int mh_bases_reglages_charger(mh_db *db, mh_bases_reglages *r, bool *illisible)
{
	*r = (mh_bases_reglages){0};
	*illisible = false;
	const char *v[1] = {MH_BASES_REGLAGES_CLE};
	PGresult *res = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	if (!mh_db_ok(res)) {
		PQclear(res);
		return -1;
	}
	if (PQntuples(res) == 1 && !PQgetisnull(res, 0, 0))
		*illisible = !mh_bases_reglages_lire(PQgetvalue(res, 0, 0), (size_t)PQgetlength(res, 0, 0), r);
	PQclear(res);
	return 0;
}

void mh_base_journal_noter(mh_db *db, const char *mp, size_t mpl, const char *kind, int64_t actor,
			   const char *message, json_t *details)
{
	mh_bases_reglages r;
	bool illisible;
	mh_buf d;
	mh_buf_init(&d, 0);
	if (mh_bases_reglages_charger(db, &r, &illisible) != 0 || !r.journal || memchr(mp, 0, mpl))
		goto out;
	if (!details)
		details = json_object();
	if (!details || mh_json_dump(details, &d) != 0)
		goto out;
	char *m = strndup(mp, mpl);
	if (!m)
		goto out;
	char act[32];
	if (actor > 0)
		mh_i64s(actor, act);
	const char *v[5] = {m, kind, actor > 0 ? act : nullptr, message, d.data};
	static const unsigned t[5] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_INT8, MH_OID_TEXT, MH_OID_JSONB};
	PGresult *res = mh_qt(db,
			      "INSERT INTO base_journal (mountpoint, kind, actor, message, details)"
			      " SELECT $1, $2, $3, $4, $5 WHERE EXISTS (SELECT 1 FROM bases WHERE mountpoint = $1)",
			      5, v, nullptr, t);
	if (!mh_db_ok(res))
		mh_warn("journal des bases : évènement %s de %s non noté", kind, m);
	PQclear(res);
	free(m);
out:
	json_decref(details);
	mh_buf_free(&d);
}
