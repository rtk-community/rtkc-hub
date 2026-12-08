/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * GET /api/v1/ssr/history, PROPRE AU HUB C (ROUTES_C_SEUL de tools/routes_rust.py ; le hub Rust
 * répond 404). Voir donnees_ssr.h et docs/api.md. Personnel seulement, comme GET /ssr.
 *
 * Réponse : {enabled, since, hours, source_id, step_s,
 *            from    : début de la fenêtre (UTC, à la minute),
 *            sources : [{source_id, name,
 *                        points : [{at (début du pas, UTC), n (minutes relevées dans le pas),
 *                                   radial, along, cross, clock (moyennes du pas, m, 4 décimales)}]}]
 *                      trié par source puis par date ; une source sans point n'est pas rendue}
 */
#include <stdio.h>
#include <string.h>

#include "collecte.h"
#include "donnees_ssr.h"
#include "outils_routes.h"

#include "mh_common.h"

#define SSRH_DEBUT "(date_trunc('minute', now()) - make_interval(hours => $1))"

#define SQL_SSRH                                                                                                      \
	"WITH d AS (SELECT source_id,"                                                                                \
	"                  to_timestamp(floor(extract(epoch FROM minute) / $2) * $2) AS at,"                          \
	"                  count(*) AS n, avg(radial) AS r, avg(along) AS a, avg(cross_track) AS x, avg(clock) AS k"   \
	"             FROM ssr_deviation"                                                                             \
	"            WHERE minute > " SSRH_DEBUT " AND ($3::bigint IS NULL OR source_id = $3)"                        \
	"            GROUP BY 1, 2),"                                                                                 \
	" p AS (SELECT d.source_id, json_agg(json_build_object("                                                      \
	"         'at', to_char(d.at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), 'n', d.n,"                  \
	"         'radial', round(d.r::numeric, 4), 'along', round(d.a::numeric, 4),"                                 \
	"         'cross', round(d.x::numeric, 4), 'clock', round(d.k::numeric, 4)) ORDER BY d.at) AS points"          \
	"        FROM d GROUP BY d.source_id)"                                                                        \
	" SELECT json_build_object("                                                                                  \
	"  'from', to_char(" SSRH_DEBUT " AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'),"                     \
	"  'sources', COALESCE((SELECT json_agg(json_build_object('source_id', p.source_id, 'name', s.name,"          \
	"                                                         'points', p.points) ORDER BY p.source_id)"           \
	"                         FROM p LEFT JOIN ssr_sources s ON s.id = p.source_id), '[]'::json))"

/* GET /api/v1/ssr/history */
void mh_h_c_seul_ssr_history(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_ssrh_params p;
	json_t *doc = nullptr;
	if (mh_auth_user(c, db, &u) != 0)
		goto fin;
	if (!mh_staff(c, &u) || mh_ssrh_params_lire(c, &p) != 0)
		goto done;
	const mh_collecte_def *d = mh_collecte_trouver("ssr_ecarts", 10);
	bool actif = false;
	char depuis[32], err[256];
	if (!d || mh_collecte_etat(db, d, &actif, depuis, err, sizeof err) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	char h[32], pas[32], src[32];
	snprintf(h, sizeof h, "%lld", (long long)p.heures);
	snprintf(pas, sizeof pas, "%lld", (long long)p.pas_s);
	snprintf(src, sizeof src, "%lld", (long long)p.source_id);
	const char *v[3] = {h, pas, p.source_id ? src : nullptr};
	static const unsigned t[3] = {MH_OID_INT4, MH_OID_INT4, MH_OID_INT8};
	if (!(doc = mh_json_cell(c, mh_qt(db, SQL_SSRH, 3, v, nullptr, t))))
		goto done;
	json_t *out = json_pack("{s:b,s:o,s:I,s:o,s:I}", "enabled", actif, "since",
				actif && depuis[0] ? json_string(depuis) : json_null(), "hours", (json_int_t)p.heures,
				"source_id", p.source_id ? json_integer(p.source_id) : json_null(), "step_s",
				(json_int_t)p.pas_s);
	if (!out || json_object_update(out, doc) != 0) {
		json_decref(out);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	mh_resp_json(c, 200, out);
done:
	json_decref(doc);
	mh_user_free(&u);
fin:
	mh_db_release(c->app->db, db);
}
