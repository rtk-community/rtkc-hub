/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Rovers simultanés, PROPRE AU HUB C (ROUTES_C_SEUL de tools/routes_rust.py ; le hub Rust répond
 * 404). Voir donnees_simultanes.h et docs/api.md.
 *
 * Nombre de rovers d'une minute = somme, sur les points de montage, de traffic.clients_max (le
 * plus grand nombre de clients relevé pendant la minute sur ce point de montage). Une minute sans
 * ligne n'est pas rendue : aucun client relevé, ou relevé arrêté.
 *
 * GET /api/v1/stats/network/concurrent :
 *   {hours, step_min, mountpoint,
 *    clients_by_minute : [{at, clients}] (at = début de la tranche, UTC ; clients = le plus haut
 *                        de la tranche),
 *    peak       : {at, clients} sur la fenêtre (la première minute du plus haut), ou null,
 *    peak_today : {at, clients} depuis 0 h UTC, quelle que soit la fenêtre, ou null}
 * Sur tout le réseau (sans point de montage), les sommes par minute sont lues dans traffic_minutes
 * (migration 0186), même résultat.
 *
 * GET /api/v1/stats/network/peaks :
 *   {days, mountpoint, peaks : [{day, rovers_max, at}] par jour UTC, du plus ancien au plus récent ;
 *    jour sans ligne absent}
 */
#include <stdio.h>
#include <string.h>

#include "donnees_simultanes.h"
#include "outils_routes.h"
#include "routes_bases.h"

#include "mh_common.h"

#define SIMULT_AT(x) "to_char(" x " AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"')"

#define SQL_SIMULT                                                                                                    \
	"WITH m AS (SELECT minute, sum(clients_max)::bigint AS clients FROM traffic"                                  \
	"            WHERE minute > now() - make_interval(hours => $1) AND ($3::text IS NULL OR mountpoint = $3)"     \
	"            GROUP BY minute),"                                                                               \
	" j AS (SELECT minute, sum(clients_max)::bigint AS clients FROM traffic"                                      \
	"        WHERE minute >= date_trunc('day', now() AT TIME ZONE 'UTC') AT TIME ZONE 'UTC'"                       \
	"          AND ($3::text IS NULL OR mountpoint = $3) GROUP BY minute)"                                        \
	" SELECT json_build_object("                                                                                  \
	"  'clients_by_minute', COALESCE((SELECT json_agg(json_build_object('at', " SIMULT_AT("p.at") ","             \
	"        'clients', p.clients) ORDER BY p.at) FROM ("                                                         \
	"      SELECT to_timestamp(floor(extract(epoch FROM minute)::float8 / ($2 * 60)) * ($2 * 60)) AS at,"         \
	"             max(clients) AS clients FROM m GROUP BY 1) p), '[]'::json),"                                    \
	"  'peak', (SELECT json_build_object('at', " SIMULT_AT("minute") ", 'clients', clients)"                      \
	"             FROM m ORDER BY clients DESC, minute LIMIT 1),"                                                 \
	"  'peak_today', (SELECT json_build_object('at', " SIMULT_AT("minute") ", 'clients', clients)"                \
	"             FROM j ORDER BY clients DESC, minute LIMIT 1))"

#define SQL_PICS                                                                                                      \
	"WITH m AS (SELECT minute, sum(clients_max)::bigint AS clients FROM traffic"                                  \
	"            WHERE minute >= date_trunc('day', now() AT TIME ZONE 'UTC') AT TIME ZONE 'UTC'"                   \
	"                            - make_interval(days => $1 - 1)"                                                \
	"              AND ($2::text IS NULL OR mountpoint = $2) GROUP BY minute)"                                    \
	" SELECT COALESCE(json_agg(json_build_object('day', d, 'rovers_max', clients, 'at', " SIMULT_AT("minute") ")" \
	"        ORDER BY d), '[]'::json)"                                                                            \
	"   FROM (SELECT DISTINCT ON (d) to_char(minute AT TIME ZONE 'UTC', 'YYYY-MM-DD') AS d, minute, clients"      \
	"           FROM m ORDER BY d, clients DESC, minute) x"

/* Même chose sur tout le réseau (sans point de montage), lu dans les cumuls par minute
 * (traffic_minutes, migration 0186, tenus par la base) au lieu de chaque ligne de traffic : même
 * résultat, au bit près (clients = somme des clients_max de la minute). */
#define SIMULT_CUMULS(fenetre) "SELECT minute, clients FROM traffic_minutes WHERE " fenetre
#define SQL_SIMULT_RESEAU                                                                                             \
	"WITH m AS (" SIMULT_CUMULS("minute > now() - make_interval(hours => $1)") "),"                                \
	" j AS (" SIMULT_CUMULS("minute >= date_trunc('day', now() AT TIME ZONE 'UTC') AT TIME ZONE 'UTC'") ")"      \
	" SELECT json_build_object("                                                                                  \
	"  'clients_by_minute', COALESCE((SELECT json_agg(json_build_object('at', " SIMULT_AT("p.at") ","             \
	"        'clients', p.clients) ORDER BY p.at) FROM ("                                                         \
	"      SELECT to_timestamp(floor(extract(epoch FROM minute)::float8 / ($2 * 60)) * ($2 * 60)) AS at,"         \
	"             max(clients) AS clients FROM m GROUP BY 1) p), '[]'::json),"                                    \
	"  'peak', (SELECT json_build_object('at', " SIMULT_AT("minute") ", 'clients', clients)"                      \
	"             FROM m ORDER BY clients DESC, minute LIMIT 1),"                                                 \
	"  'peak_today', (SELECT json_build_object('at', " SIMULT_AT("minute") ", 'clients', clients)"                \
	"             FROM j ORDER BY clients DESC, minute LIMIT 1))"

#define SQL_PICS_RESEAU                                                                                               \
	"WITH m AS (" SIMULT_CUMULS("minute >= date_trunc('day', now() AT TIME ZONE 'UTC') AT TIME ZONE 'UTC'"        \
	"                            - make_interval(days => $1 - 1)") ")"                                            \
	" SELECT COALESCE(json_agg(json_build_object('day', d, 'rovers_max', clients, 'at', " SIMULT_AT("minute") ")" \
	"        ORDER BY d), '[]'::json)"                                                                            \
	"   FROM (SELECT DISTINCT ON (d) to_char(minute AT TIME ZONE 'UTC', 'YYYY-MM-DD') AS d, minute, clients"      \
	"           FROM m ORDER BY d, clients DESC, minute) x"

/* Droits communs : personnel, ou propriétaire de la base demandée. 0, ou -1 et la réponse écrite. */
static int droits(mh_ctx *c, mh_db *db, mh_user *u, const mh_simult_params *p)
{
	if (u->role != MH_ROLE_OWNER)
		return 0;
	if (!p->mountpoint) {
		mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
		return -1;
	}
	return mh_bases_check_owner(c, db, u, p->mountpoint, strlen(p->mountpoint));
}

static void repondre(mh_ctx *c, bool par_jour)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_simult_params p = {0};
	json_t *doc = nullptr, *out = nullptr;
	if (mh_auth_user(c, db, &u) != 0)
		goto fin;
	if (mh_simult_params_lire(c, &p, par_jour) != 0 || droits(c, db, &u, &p) != 0)
		goto done;
	char a[32], b[32];
	snprintf(a, sizeof a, "%lld", (long long)(par_jour ? p.jours : p.heures));
	snprintf(b, sizeof b, "%lld", (long long)p.pas_min);
	json_t *mp = p.mountpoint ? json_string(p.mountpoint) : json_null();
	if (par_jour) {
		const char *v[2] = {a, p.mountpoint};
		static const unsigned t[2] = {MH_OID_INT4, MH_OID_TEXT};
		PGresult *r = p.mountpoint ? mh_qt(db, SQL_PICS, 2, v, nullptr, t) : mh_qt(db, SQL_PICS_RESEAU, 1, v, nullptr, t);
		if (!(doc = mh_json_cell(c, r))) {
			json_decref(mp);
			goto done;
		}
		out = json_pack("{s:I,s:o,s:O}", "days", (json_int_t)p.jours, "mountpoint", mp, "peaks", doc);
	} else {
		const char *v[3] = {a, b, p.mountpoint};
		static const unsigned t[3] = {MH_OID_INT4, MH_OID_INT8, MH_OID_TEXT};
		PGresult *r = p.mountpoint ? mh_qt(db, SQL_SIMULT, 3, v, nullptr, t) : mh_qt(db, SQL_SIMULT_RESEAU, 2, v, nullptr, t);
		if (!(doc = mh_json_cell(c, r))) {
			json_decref(mp);
			goto done;
		}
		out = json_pack("{s:I,s:I,s:o,s:O,s:O,s:O}", "hours", (json_int_t)p.heures, "step_min",
				(json_int_t)p.pas_min, "mountpoint", mp, "clients_by_minute",
				json_object_get(doc, "clients_by_minute"), "peak", json_object_get(doc, "peak"),
				"peak_today", json_object_get(doc, "peak_today"));
	}
	if (!out) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	mh_resp_json(c, 200, out);
done:
	json_decref(doc);
	mh_simult_params_free(&p);
	mh_user_free(&u);
fin:
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/stats/network/concurrent */
void mh_h_c_seul_stats_concurrent(mh_ctx *c)
{
	repondre(c, false);
}

/* GET /api/v1/stats/network/peaks */
void mh_h_c_seul_stats_peaks(mh_ctx *c)
{
	repondre(c, true);
}
