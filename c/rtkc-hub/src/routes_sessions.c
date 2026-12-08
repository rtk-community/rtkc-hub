/*
 * Étape 2 : sessions du caster (api/ops.rs : sessions, drop_session). Les sessions sont écrites en
 * base par la collecte (mh-poller, poller.c) ; la coupure passe par l'API du caster (/drop).
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "comptes.h"
#include "json.h"
#include "mapi.h"
#include "query.h"
#include "routes.h"

#include "mh_common.h"

/* GET /api/v1/sessions?active&kind&mountpoint&limit */
void mh_h_ops_sessions(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_qfield q[4] = {{.name = "active", .type = MH_Q_BOOL},
			  {.name = "kind", .type = MH_Q_STR},
			  {.name = "mountpoint", .type = MH_Q_STR},
			  {.name = "limit", .type = MH_Q_I64}};
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_query(c, q, 4) != 0)
		goto done;
	if (u.role == MH_ROLE_OWNER) { /* require_staff */
		mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
		goto fields;
	}
	for (int k = 1; k < 3; k++)
		if (q[k].present && memchr(q[k].s, 0, q[k].len)) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, "octet nul dans un texte", 0);
			goto fields;
		}
	int64_t l = q[3].present ? q[3].i : 500;
	l = l < 1 ? 1 : l > 5000 ? 5000 : l;
	char lim[32];
	mh_i64s(l, lim);
	const char *v[4] = {q[0].present ? (q[0].b ? "true" : "false") : nullptr, q[1].present ? q[1].s : nullptr,
			    q[2].present ? q[2].s : nullptr, lim};
	PGresult *r = mh_q(db,
			   "SELECT COALESCE(json_agg(t), '[]'::json) FROM (\n"
			   "           SELECT id, caster_id, kind, mountpoint, virtual_mountpoint, ip, port, user_agent, started_at, last_seen_at, ended_at,\n"
			   "                  received_bytes, sent_bytes, round(lat::numeric, 3) AS lat, round(lon::numeric, 3) AS lon, distance_km, rtt_us,\n"
			   "                  extract(epoch FROM (COALESCE(ended_at, now()) - started_at))::bigint AS duration_s\n"
			   "             FROM sessions\n"
			   "            WHERE ($1::bool IS NULL OR (ended_at IS NULL) = $1) AND ($2::text IS NULL OR kind = $2)\n"
			   "              AND ($3::text IS NULL OR mountpoint = $3 OR virtual_mountpoint = $3)\n"
			   "            ORDER BY started_at DESC LIMIT $4) t",
			   4, v, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		mh_db_error(c, r);
	} else {
		json_t *j = mh_json_parse_serde(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0));
		if (j)
			mh_resp_json(c, 200, j);
		else
			mh_api_error(c, MH_E_INTERNAL, nullptr, "JSON de la base illisible", 0);
	}
	PQclear(r);
fields:
	mh_qfields_free(q, 4);
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* DELETE /api/v1/sessions/{caster_id} */
void mh_h_ops_drop_session(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0) {
		mh_db_release(c->app->db, db);
		return;
	}
	int64_t id;
	if (mh_path_id(c, "caster_id", &id) != 0)
		goto done;
	if (u.role < MH_ROLE_OPERATOR) {
		mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
		goto done;
	}
	char ids[32];
	mh_i64s(id, ids);
	const char *v[1] = {ids};
	PGresult *r = mh_q(db, "SELECT id FROM sessions WHERE caster_id = $1 AND ended_at IS NULL", 1, v, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	bool open = PQntuples(r) > 0;
	PQclear(r);
	/* La connexion est rendue avant l'appel au caster (jusqu'à 10 s). */
	mh_db_release(c->app->db, db);
	db = nullptr;
	if (!open) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	json_t *res;
	char err[512];
	if (mh_mapi_drop(&c->app->cfg, id, &res, err, sizeof err) != 0) {
		mh_api_error(c, MH_E_CASTER, nullptr, err, 0);
		goto done;
	}
	mh_resp_json(c, 200, json_pack("{s:I, s:o}", "caster_id", (json_int_t)id, "result", res));
done:
	mh_user_free(&u);
	if (db)
		mh_db_release(c->app->db, db);
}
