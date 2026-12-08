/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * OSNMA en lecture seule, PROPRE AU HUB C (ROUTES_C_SEUL de tools/routes_rust.py ; le hub Rust répond
 * 404). Voir osnma_hub.h.
 *
 *   GET /api/v1/osnma   tout compte connecté (un propriétaire : ses bases)
 *
 * Source : la dernière télémétrie de chaque base (table `telemetry`, moins d'un jour) ; seules les
 * bases dont la dernière télémétrie porte la clé `osnma` (Station dont le réglage est actif) sont
 * rendues. Rien n'est écrit par cette route.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "comptes.h"
#include "db.h"
#include "osnma_hub.h"
#include "outils_routes.h"
#include "routes.h"
#include "station.h"

#include "mh_common.h"

/* Au-delà, la télémétrie est jugée ancienne (envoi toutes les 60 s environ) : l'état est dit périmé. */
enum { STALE_S = 300 };

void mh_osnma_telemetrie(mh_db *db, const char *mountpoint, const json_t *osnma)
{
	char key[200];
	snprintf(key, sizeof key, "osnma:%s", mountpoint);
	char msg[400];
	char *data = nullptr;
	mh_osnma_niveau niv = osnma ? mh_osnma_alerte(osnma, mountpoint, msg, sizeof msg, &data) : MH_OSNMA_NONE;
	if (niv == MH_OSNMA_NONE) {
		(void)mh_alert_resolve(db, key);
	} else {
		(void)mh_alert_raise_data(db, key, niv == MH_OSNMA_CRITICAL ? "critical" : "warning", "osnma", mountpoint, msg,
					  data);
	}
	free(data);
}

/* GET /api/v1/osnma */
void mh_h_c_seul_osnma(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	PGresult *r = mh_q(db,
			   "SELECT DISTINCT ON (t.mountpoint) t.mountpoint,\n"
			   "       to_char(t.at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'),\n"
			   "       floor(extract(epoch FROM now() - t.at))::bigint, t.data->'osnma', b.owner_id\n"
			   "  FROM telemetry t JOIN bases b ON b.mountpoint = t.mountpoint\n"
			   " WHERE b.state <> 'archived' AND t.at > now() - interval '1 day'\n"
			   " ORDER BY t.mountpoint, t.at DESC",
			   0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto fin;
	}
	json_t *items = json_array();
	long n_service = 0, n_alerte = 0, n_non = 0, n_autre = 0, n_perime = 0;
	for (int i = 0; items && i < PQntuples(r); i++) {
		if (PQgetisnull(r, i, 3))
			continue;
		if (u.role == MH_ROLE_OWNER &&
		    (PQgetisnull(r, i, 4) || strtoll(PQgetvalue(r, i, 4), nullptr, 10) != u.id))
			continue;
		json_t *o = json_loads(PQgetvalue(r, i, 3), 0, nullptr);
		if (!o || mh_osnma_check(o, nullptr) != 0) {
			json_decref(o);
			continue;
		}
		long long age = strtoll(PQgetvalue(r, i, 2), nullptr, 10);
		bool perime = age > STALE_S;
		const char *state = json_string_value(json_object_get(o, "state"));
		if (perime)
			n_perime++;
		else if (json_is_true(json_object_get(json_object_get(o, "alert"), "active")))
			n_alerte++;
		else if (!strcmp(state, "en_service"))
			n_service++;
		else if (!strcmp(state, "non_disponible"))
			n_non++;
		else
			n_autre++;
		json_t *it = json_pack("{s:s, s:s, s:I, s:b, s:o}", "mountpoint", PQgetvalue(r, i, 0), "observed_at_utc",
				       PQgetvalue(r, i, 1), "age_s", (json_int_t)age, "stale", perime, "osnma", o);
		if (!it || json_array_append_new(items, it) != 0) {
			json_decref(items);
			items = nullptr;
		}
	}
	PQclear(r);
	json_t *doc = items ? json_pack("{s:o, s:{s:i, s:i, s:i, s:i, s:i}, s:i}", "items", items, "counts", "authenticating",
					(int)n_service, "alert", (int)n_alerte, "not_available", (int)n_non, "other",
					(int)n_autre, "stale", (int)n_perime, "stale_after_s", (int)STALE_S)
			    : nullptr;
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
fin:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}
