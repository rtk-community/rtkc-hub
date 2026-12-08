/*
 * API des stations v1, document 10 : constats sur le flux (crates/hub/src/api/station.rs :
 * stream_advice, advice_findings, telemetry_findings, sigqc_findings, signal_variants).
 * Lecture seule ; les seuils sont ceux du Rust (gnss_engine::sigqc pour la qualité par signal).
 */
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "outils_routes.h"
#include "routes.h"
#include "sql_rust.h"
#include "station.h"
#include "advice.h"
#include "text.h"

#include "mh_common.h"


/* ---- route ---- */

static json_t *cell(const PGresult *r, int i, int k)
{
	if (PQgetisnull(r, i, k))
		return json_null();
	return mh_json_parse_serde(PQgetvalue(r, i, k), (size_t)PQgetlength(r, i, k));
}

/* GET /api/v1/station/stream-advice */
void mh_h_station_stream_advice(mh_ctx *c)
{
	mh_station s;
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	json_t *receiver = nullptr, *declared = nullptr, *suite = nullptr, *sats = nullptr, *tel = nullptr,
	       *findings = nullptr, **others = nullptr;
	size_t nothers = 0;
	PGresult *ro = nullptr;
	if (mh_station_auth(c, db, &s) != 0) {
		mh_db_release(c->app->db, db);
		return;
	}
	if (!mh_station_require(c, &s, "status:read"))
		goto out;
	char inst[64];
	if (mh_station_instance(c, db, inst) != 0)
		goto out;
	const char *v[1] = {s.mountpoint};
	static const unsigned t[1] = {MH_OID_TEXT};
	PGresult *r = mh_qt(db, SQL_ST_ADVICE_BASE, 1, v, nullptr, t);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		mh_station_unavailable(c, r);
		goto out;
	}
	receiver = cell(r, 0, 0);
	declared = PQgetisnull(r, 0, 1) ? nullptr : cell(r, 0, 1);
	PQclear(r);
	r = mh_qt(db, SQL_ST_ADVICE_SKY, 1, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		goto out;
	}
	if (PQntuples(r) != 1) {
		PQclear(r);
		mh_station_error(c, 409, "no_observation", "pas encore d'analyse du flux (module ciel et signaux)", 120);
		goto out;
	}
	int64_t os;
	int32_t ons;
	char obs[48];
	bool ok_obs = mh_pg_ts(PQgetvalue(r, 0, 0), &os, &ons) && mh_utc_fmt(os, ons, obs);
	sats = cell(r, 0, 1);
	suite = cell(r, 0, 2);
	PQclear(r);
	ro = mh_qt(db, SQL_ST_ADVICE_OTHERS, 1, v, nullptr, t);
	if (!mh_db_ok(ro)) {
		mh_station_unavailable(c, ro);
		ro = nullptr;
		goto out;
	}
	nothers = (size_t)PQntuples(ro);
	others = calloc(nothers ? nothers : 1, sizeof *others);
	for (size_t i = 0; others && i < nothers; i++)
		others[i] = cell(ro, (int)i, 0);
	r = mh_qt(db, SQL_ST_ADVICE_TELEMETRY, 1, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		goto out;
	}
	tel = PQntuples(r) == 1 ? cell(r, 0, 0) : nullptr;
	PQclear(r);
	findings = json_array();
	if (!ok_obs || !others || !findings || !receiver || !sats || !suite) {
		mh_station_error(c, 500, "internal", "valeur illisible", -1);
		goto out;
	}
	for (size_t i = 0; i < nothers; i++)
		if (!others[i])
			others[i] = json_null();
	mh_advice_findings(receiver, declared, suite, sats, others, nothers, findings);
	mh_telemetry_findings(tel, findings);
	json_t *m = json_pack("{s:s, s:i, s:i, s:O, s:b}", "observed_at_utc", obs, "stale_after_s", 1200, "window_s", 60,
			      "findings", findings, "informative_only", true);
	json_t *env = mh_station_envelope(s.mountpoint, inst);
	if (!m || !env || json_object_update(env, m) != 0) {
		json_decref(m);
		json_decref(env);
		mh_station_error(c, 500, "internal", "mémoire", -1);
		goto out;
	}
	json_decref(m);
	mh_station_reply(c, 200, env);
out:
	json_decref(receiver);
	json_decref(declared);
	json_decref(suite);
	json_decref(sats);
	json_decref(tel);
	json_decref(findings);
	for (size_t i = 0; others && i < nothers; i++)
		json_decref(others[i]);
	free(others);
	PQclear(ro);
	mh_station_free(&s);
	mh_db_release(c->app->db, db);
}
