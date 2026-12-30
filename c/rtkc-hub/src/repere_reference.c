/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Repère des positions de référence au démarrage du hub (voir repere_reference.h).
 */
#include "repere_reference.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

#include "engine.h"
#include "log.h"

#define SANS_REPERE "COALESCE(btrim(b.ref_frame), '') = ''"

/* Une seule requête, donc tout ou rien. La moyenne PPP a été calculée dans ce même repère, noté « null »
 * avec elle : il y est écrit aussi, sinon la proposition d'adoption tomberait. */
#define SQL_REPERE_DEMARRAGE                                                                       \
	"WITH defaut AS (INSERT INTO settings (key, value) VALUES ('bases:repere_defaut',"          \
	" jsonb_build_object('frame', $1::text)) ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value," \
	" updated_at = now() WHERE settings.value IS DISTINCT FROM EXCLUDED.value),"                \
	" remplies AS (UPDATE bases b SET ref_frame = $1::text WHERE b.ref_x IS NOT NULL AND " SANS_REPERE \
	" RETURNING b.mountpoint),"                                                                 \
	" moyennes AS (UPDATE base_ppp_mean_settings g SET settings = jsonb_set(g.settings, '{frame}',"  \
	" to_jsonb($1::text)) FROM remplies r WHERE g.mountpoint = r.mountpoint"                    \
	" AND g.settings->'frame' = 'null'::jsonb)"                                                 \
	" SELECT (SELECT count(*) FROM remplies), (SELECT count(*) FROM bases b WHERE b.ref_x IS NOT NULL" \
	" AND NOT " SANS_REPERE " AND b.ref_frame <> $1::text)"

void mh_repere_demarrage(mh_db *db)
{
	const char *e = getenv("REF_FRAME"), *repere = mh_ppp_frame_of(nullptr);
	if (e && *e && !mh_ref_frame_parse(e, strlen(e)))
		mh_warn("REF_FRAME=%s : repère inconnu, %s est employé (repères connus : ETRF2000, ITRF2020)", e, repere);
	const char *v[1] = {repere};
	PGresult *r = mh_q(db, SQL_REPERE_DEMARRAGE, 1, v, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		mh_error("repère des bases non écrit (%s) : une base sans repère suit encore REF_FRAME ; nouvel essai au "
			 "prochain démarrage",
			 r ? PQresultErrorMessage(r) : "base injoignable");
	} else {
		int64_t n = mh_db_i64(r, 0, 0), autres = mh_db_i64(r, 0, 1);
		if (n > 0)
			mh_info("repère %s écrit pour %" PRId64 " base(s) qui avaient une position sans repère", repere, n);
		if (autres > 0)
			mh_info("REF_FRAME=%s vaut pour les nouvelles positions ; %" PRId64
				" base(s) gardent leur position dans un autre repère",
				repere, autres);
	}
	PQclear(r);
}
