/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * GET /api/v1/stats/rtcm/counts, PROPRE AU HUB C (ROUTES_C_SEUL de tools/routes_rust.py ; le hub
 * Rust répond 404). Voir donnees_rtcm.h et docs/api.md.
 *
 * Réponse : {enabled, since, hours, mountpoint,
 *            from        : début de la fenêtre (heure entière, UTC),
 *            observed_s  : secondes de flux analysées par mh-qc dans la fenêtre (toutes bases
 *                          additionnées sans mountpoint),
 *            messages, bytes : totaux (octets de trame complète : en-tête, charge et CRC),
 *            messages_per_hour : messages × 3600 / observed_s (null si rien d'observé),
 *            by_type : [{type, n, bytes, bytes_pct (part des octets, %, 1 décimale),
 *                        per_hour (n × 3600 / observed_s),
 *                        cadence_s (observed_s / n, avec mountpoint seulement, sinon null)}]
 *                      trié par type}
 * Sans mountpoint, per_hour se lit « par heure de flux analysée, en moyenne sur les bases ».
 */
#include <stdio.h>
#include <string.h>

#include "collecte.h"
#include "donnees_rtcm.h"
#include "outils_routes.h"
#include "routes_bases.h"

#include "mh_common.h"

#define RTCM_DEBUT "(date_trunc('hour', now()) - make_interval(hours => $1 - 1))"

#define SQL_RTCM                                                                                                      \
	"WITH o AS (SELECT COALESCE(sum(seconds), 0)::float8 AS s FROM rtcm_observed"                                 \
	"            WHERE hour >= " RTCM_DEBUT " AND ($2::text IS NULL OR mountpoint = $2)),"                        \
	" t AS (SELECT type, sum(n)::bigint AS n, sum(bytes)::bigint AS b FROM rtcm_counts"                           \
	"        WHERE hour >= " RTCM_DEBUT " AND ($2::text IS NULL OR mountpoint = $2) GROUP BY type),"              \
	" g AS (SELECT COALESCE(sum(n), 0)::bigint AS n, COALESCE(sum(b), 0)::bigint AS b FROM t)"                     \
	" SELECT json_build_object("                                                                                  \
	"  'from', to_char(" RTCM_DEBUT " AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'),"                     \
	"  'observed_s', (SELECT s::bigint FROM o),"                                                                  \
	"  'messages', g.n, 'bytes', g.b,"                                                                            \
	"  'messages_per_hour', (SELECT CASE WHEN s > 0 THEN round((g.n * 3600 / s)::numeric, 1) END FROM o),"        \
	"  'by_type', COALESCE((SELECT json_agg(json_build_object("                                                   \
	"     'type', t.type, 'n', t.n, 'bytes', t.b,"                                                                \
	"     'bytes_pct', CASE WHEN g.b > 0 THEN round((t.b * 100.0 / g.b)::numeric, 1) ELSE 0 END,"                 \
	"     'per_hour', CASE WHEN o.s > 0 THEN round((t.n * 3600 / o.s)::numeric, 1) END,"                          \
	"     'cadence_s', CASE WHEN $2::text IS NOT NULL AND t.n > 0 AND o.s > 0"                                    \
	"                  THEN round((o.s / t.n)::numeric, 2) END) ORDER BY t.type) FROM t, o), '[]'::json))"         \
	" FROM g"

/* GET /api/v1/stats/rtcm/counts */
void mh_h_c_seul_stats_rtcm_counts(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_rtcm_params p = {0};
	json_t *doc = nullptr;
	if (mh_auth_user(c, db, &u) != 0)
		goto fin;
	if (mh_rtcm_params_lire(c, &p) != 0)
		goto done;
	if (u.role == MH_ROLE_OWNER) {
		if (!p.mountpoint) {
			mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
			goto done;
		}
		if (mh_bases_check_owner(c, db, &u, p.mountpoint, strlen(p.mountpoint)) != 0)
			goto done;
	}
	const mh_collecte_def *d = mh_collecte_trouver("rtcm", 4);
	bool actif = false;
	char depuis[32], err[256];
	if (!d || mh_collecte_etat(db, d, &actif, depuis, err, sizeof err) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	char h[32];
	snprintf(h, sizeof h, "%lld", (long long)p.heures);
	const char *v[2] = {h, p.mountpoint};
	static const unsigned t[2] = {MH_OID_INT4, MH_OID_TEXT};
	if (!(doc = mh_json_cell(c, mh_qt(db, SQL_RTCM, 2, v, nullptr, t))))
		goto done;
	/* Les champs propres à la réponse en tête, puis ceux de la base. */
	json_t *out = json_pack("{s:b,s:o,s:I,s:o}", "enabled", actif, "since",
				actif && depuis[0] ? json_string(depuis) : json_null(), "hours", (json_int_t)p.heures,
				"mountpoint", p.mountpoint ? json_string(p.mountpoint) : json_null());
	if (!out || json_object_update(out, doc) != 0) {
		json_decref(out);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	mh_resp_json(c, 200, out);
done:
	json_decref(doc);
	mh_rtcm_params_free(&p);
	mh_user_free(&u);
fin:
	mh_db_release(c->app->db, db);
}
