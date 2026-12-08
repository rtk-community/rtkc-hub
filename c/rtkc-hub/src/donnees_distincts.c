/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * GET /api/v1/stats/rovers/distinct, PROPRE AU HUB C (ROUTES_C_SEUL de tools/routes_rust.py ; le
 * hub Rust répond 404). Voir donnees_distincts.h et docs/api.md.
 *
 * Réponse : {enabled, since, days, mountpoint, from,
 *            distinct_rovers : nombre d'empreintes différentes depuis `from` (0 h UTC il y a
 *                              days − 1 jours), null si la collecte est éteinte,
 *            served_hours    : heures de connexion des rovers dans la fenêtre (1 décimale),
 *            sessions        : sessions de rover qui touchent la fenêtre}
 */
#include <stdio.h>
#include <string.h>

#include "collecte.h"
#include "donnees_distincts.h"
#include "outils_routes.h"
#include "routes_bases.h"

#include "mh_common.h"

#define DISTINCTS_DEBUT "(date_trunc('day', now() AT TIME ZONE 'UTC') AT TIME ZONE 'UTC' - make_interval(days => $1 - 1))"

#define SQL_DISTINCTS                                                                                                 \
	"SELECT json_build_object("                                                                                   \
	"  'from', to_char(" DISTINCTS_DEBUT " AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'),"                \
	"  'distinct_rovers', (SELECT count(DISTINCT ident) FROM rover_ids_daily"                                     \
	"                       WHERE day >= " DISTINCTS_DEBUT " AND ($2::text IS NULL OR mountpoint = $2)),"         \
	"  'served_hours', (SELECT round((COALESCE(sum(extract(epoch FROM LEAST(COALESCE(ended_at, now()), now())"    \
	"        - GREATEST(started_at, " DISTINCTS_DEBUT "))), 0) / 3600)::numeric, 1) FROM s),"                      \
	"  'sessions', (SELECT count(*) FROM s))"

/* Sessions de rover qui touchent la fenêtre : sous-requête commune (CTE) en tête. */
#define SQL_DISTINCTS_TOUT                                                                                            \
	"WITH s AS (SELECT started_at, ended_at FROM sessions"                                                        \
	"            WHERE kind = 'client' AND started_at < now()"                                                    \
	"              AND COALESCE(ended_at, now()) > " DISTINCTS_DEBUT                                              \
	"              AND ($2::text IS NULL OR COALESCE(virtual_mountpoint, mountpoint) = $2)) " SQL_DISTINCTS

/* GET /api/v1/stats/rovers/distinct */
void mh_h_c_seul_stats_rovers_distinct(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_distincts_params p = {0};
	json_t *doc = nullptr, *out = nullptr;
	if (mh_auth_user(c, db, &u) != 0)
		goto fin;
	if (mh_distincts_params_lire(c, &p) != 0)
		goto done;
	if (u.role == MH_ROLE_OWNER) {
		if (!p.mountpoint) {
			mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
			goto done;
		}
		if (mh_bases_check_owner(c, db, &u, p.mountpoint, strlen(p.mountpoint)) != 0)
			goto done;
	}
	const mh_collecte_def *d = mh_collecte_trouver("rovers_distincts", 16);
	bool actif = false;
	char depuis[32], err[256];
	if (!d || mh_collecte_etat(db, d, &actif, depuis, err, sizeof err) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	char j[32];
	snprintf(j, sizeof j, "%lld", (long long)p.jours);
	const char *v[2] = {j, p.mountpoint};
	static const unsigned t[2] = {MH_OID_INT4, MH_OID_TEXT};
	if (!(doc = mh_json_cell(c, mh_qt(db, SQL_DISTINCTS_TOUT, 2, v, nullptr, t))))
		goto done;
	out = json_pack("{s:b,s:o,s:I,s:o,s:O,s:o,s:O,s:O}", "enabled", actif, "since",
			actif && depuis[0] ? json_string(depuis) : json_null(), "days", (json_int_t)p.jours, "mountpoint",
			p.mountpoint ? json_string(p.mountpoint) : json_null(), "from", json_object_get(doc, "from"),
			"distinct_rovers", actif ? json_incref(json_object_get(doc, "distinct_rovers")) : json_null(),
			"served_hours", json_object_get(doc, "served_hours"), "sessions", json_object_get(doc, "sessions"));
	if (!out) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	mh_resp_json(c, 200, out);
done:
	json_decref(doc);
	mh_distincts_params_free(&p);
	mh_user_free(&u);
fin:
	mh_db_release(c->app->db, db);
}
