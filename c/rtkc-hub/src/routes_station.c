/*
 * API des stations v1, lectures (crates/hub/src/api/station.rs : meta, status, stream_health,
 * generations, ginan_view, position_check, reference_vs_declared, suggested_delta,
 * position_history, events, metadata, operation). Aucune coordonnée dans les réponses.
 */
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <openssl/evp.h>

#include "fleet.h"
#include "gnss_codec/gc_geo.h"
#include "json.h"
#include "log.h"
#include "osnma_hub.h"
#include "outils_routes.h"
#include "query.h"
#include "quotas.h"
#include "routes.h"
#include "routes_bases.h"
#include "sql_point_reference.h"
#include "sql_rust.h"
#include "station.h"
#include "tls.h"
#include "text.h"
#include "vbs.h"

#include "mh_common.h"

/* station::reply : 200 et l'enveloppe des stations ; prend `v`. */
static void reply(mh_ctx *c, json_t *v)
{
	if (!v) {
		mh_station_error(c, 500, "internal", "mémoire", -1);
		return;
	}
	mh_station_reply(c, 200, v);
}

/* Connexion, station authentifiée, puis portée : nullptr si une réponse est écrite. */
static mh_db *open_station(mh_ctx *c, mh_station *s)
{
	memset(s, 0, sizeof *s);
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return nullptr;
	if (mh_station_auth(c, db, s) != 0) {
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	return db;
}

static void close_station(mh_ctx *c, mh_db *db, mh_station *s)
{
	mh_station_free(s);
	if (db)
		mh_db_release(c->app->db, db);
}

/* ---- cellules ---- */
static bool isnull(const PGresult *r, int i, int k)
{
	return PQgetisnull(r, i, k) != 0;
}

static double f8(const PGresult *r, int i, int k)
{
	return strtod(PQgetvalue(r, i, k), nullptr);
}

static json_t *jint(const PGresult *r, int i, int k)
{
	return isnull(r, i, k) ? json_null() : json_integer(mh_db_i64(r, i, k));
}

static json_t *jstr(const PGresult *r, int i, int k)
{
	return isnull(r, i, k) ? json_null() : json_stringn(PQgetvalue(r, i, k), (size_t)PQgetlength(r, i, k));
}

/* Value lue comme serde_json ; null si la cellule est NULL ; nullptr si illisible. */
static json_t *jval(const PGresult *r, int i, int k)
{
	if (isnull(r, i, k))
		return json_null();
	return mh_json_parse_serde(PQgetvalue(r, i, k), (size_t)PQgetlength(r, i, k));
}

static json_t *jround(const PGresult *r, int i, int k, int d)
{
	return mh_round_json(!isnull(r, i, k), isnull(r, i, k) ? 0.0 : f8(r, i, k), d);
}

/* utc(t) d'un horodatage de PostgreSQL ; null si NULL. */
static json_t *jutc(const PGresult *r, int i, int k)
{
	if (isnull(r, i, k))
		return json_null();
	int64_t s;
	int32_t ns;
	char t[48];
	if (!mh_pg_ts(PQgetvalue(r, i, k), &s, &ns) || !mh_utc_fmt(s, ns, t))
		return nullptr;
	return json_string(t);
}

/* station::enu */
static json_t *enu3(const PGresult *r, int i, int ke, int kn, int ku)
{
	if (isnull(r, i, ke) || isnull(r, i, kn) || isnull(r, i, ku))
		return json_null();
	return json_pack("[o, o, o]", jround(r, i, ke, 4), jround(r, i, kn, 4), jround(r, i, ku, 4));
}

/* Ajoute les champs de `m` (pris) à `env` ; nullptr si une valeur manque. */
static json_t *merge(json_t *env, json_t *m)
{
	if (!env || !m || json_object_update(env, m) != 0) {
		json_decref(env);
		json_decref(m);
		return nullptr;
	}
	json_decref(m);
	return env;
}

/* ------------------------------------------------------------------ document 1 */

/* rover::meta_entry */
static json_t *rover_meta(mh_db *db, const mh_config *cfg)
{
	json_t *f = json_pack("[s, s, s, s, s, s]", "bases", "advice", "websocket", "devices", "session", "events");
	if (f && cfg->archive_days > 0 && json_array_append_new(f, json_string("rinex")) != 0) {
		json_decref(f);
		f = nullptr;
	}
	return json_pack("{s:[s, s], s:o, s:{s:i, s:s, s:o}, s:{s:s, s:s, s:s}, s:{s:f, s:f}}", "levels", "public",
			 "device", "features", f, "ntrip", "port", 2101, "near_mountpoint", "NEAR", "vbs_mountpoint",
			 mh_vbs_actif(db, cfg) ? json_string(cfg->vbs_mountpoint) : json_null(), "websocket", "path",
			 "/api/v1/rover/ntrip/{mountpoint}", "ticket", "/api/v1/rover/ws-ticket", "subprotocol",
			 "ntrip.v2.rtkc", "quotas", "per_address_per_min", 60.0, "per_device_per_min", 30.0);
}

/* GET /api/v1/meta */
void mh_h_station_meta(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	char inst[64], srv[96];
	if (mh_station_instance(c, db, inst) != 0)
		goto out;
	snprintf(srv, sizeof srv, "rtkc-hub %s", c->app->version);
	char *key = mh_updates_public_key(c, db);
	json_t *v = json_pack(
		"{s:s, s:s, s:s, s:s, s:[s], s:[], s:[s, s, s, s, s, s], s:[s, s, s, s, s, s, s, s, s, s, s], s:i, s:f, "
		"s:o, s:o, s:o, s:[s]}",
		"api_version", "1.0", "server", srv, "hub_instance_id", inst, "time_scale", "UTC", "supported", "v1",
		"deprecated", "station_scopes", "status:read", "telemetry:write", "reference:declare", "metadata:write",
		"operations:read", "receiver:update", "station_routes", "status", "generations", "position-check",
		"position-check/history", "stream-advice", "events", "metadata", "telemetry", "reference-change", "update",
		"receiver-update", "idempotency_retention_s", 86400, "station_quota_per_min", c->app->cfg.station_quota_per_min,
		"rover", rover_meta(db, &c->app->cfg), "update_signing_key", key ? json_string(key) : json_null(),
		"update_key_rotations", mh_updates_key_rotations(db), "station_features", "ssr_mode");
	free(key);
	reply(c, v);
out:
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ document 3 */

/* station::last_received : ms Unix par type → dates UTC ; prend `v`. */
static json_t *last_received(json_t *v)
{
	if (!json_is_object(v)) {
		json_decref(v);
		return json_null();
	}
	json_t *o = json_object();
	const char *k;
	json_t *x;
	json_object_foreach(v, k, x)
	{
		int64_t s;
		int32_t ns;
		char t[48];
		if (!json_is_integer(x) || !mh_from_millis((int64_t)json_integer_value(x), &s, &ns) || !mh_utc_fmt(s, ns, t))
			continue;
		if (o && json_object_set_new(o, k, json_string(t)) != 0) {
			json_decref(o);
			o = nullptr;
		}
	}
	json_decref(v);
	return o;
}

/* Chaîne RFC 3339 d'un instantané → instant. */
static bool snap_ts(json_t *snap, const char *k, int64_t *s, int32_t *ns)
{
	json_t *v = json_is_object(snap) ? json_object_get(snap, k) : nullptr;
	return json_is_string(v) && mh_rfc3339(json_string_value(v), json_string_length(v), s, ns);
}

static json_t *snap_get(json_t *snap, const char *k)
{
	json_t *v = json_is_object(snap) ? json_object_get(snap, k) : nullptr;
	return v ? json_incref(v) : json_null();
}

static int64_t snap_i64(json_t *snap, const char *k)
{
	json_t *v = json_is_object(snap) ? json_object_get(snap, k) : nullptr;
	return json_is_integer(v) ? (int64_t)json_integer_value(v) : 0;
}

static json_t *utc_or_null(bool some, int64_t s, int32_t ns)
{
	char t[48];
	return some && mh_utc_fmt(s, ns, t) ? json_string(t) : json_null();
}

/* station::status_body : nullptr et l'erreur écrite. */
static json_t *status_body(mh_ctx *c, mh_db *db, const char *mp)
{
	char inst[64];
	if (mh_station_instance(c, db, inst) != 0)
		return nullptr;
	const char *v[1] = {mp};
	static const unsigned t[1] = {MH_OID_TEXT};
	PGresult *r = mh_qt(db, SQL_ST_STATUS_QC, 1, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		return nullptr;
	}
	if (PQntuples(r) != 1) {
		PQclear(r);
		mh_station_error(c, 409, "no_observation",
				 "aucune fenêtre d'analyse pour cette source (QC inactif ou flux absent)", 30);
		return nullptr;
	}
	json_t *snap = jval(r, 0, 17), *out = nullptr;
	int64_t os, ls;
	int32_t ons, lns;
	if (!snap || !mh_pg_ts(PQgetvalue(r, 0, 0), &os, &ons))
		goto fail;
	bool has_last = snap_ts(snap, "last_frame_at", &ls, &lns);
	double age = 0;
	if (has_last) {
		/* (observed - l).num_milliseconds() : tronqué vers zéro */
		int64_t dns = (os - ls) * 1000000000 + (ons - lns);
		age = (double)(dns / 1000000) / 1000.0;
		if (age < 0.0)
			age = 0.0; /* f64::max(0.0) */
	}
	bool connected = has_last && age < 30.0;
	int64_t sg = snap_i64(snap, "source_generation"), rg = snap_i64(snap, "reference_generation");
	int64_t ss;
	int32_t sns;
	bool has_since = snap_ts(snap, "source_since", &ss, &sns);
	json_t *refsrc = snap_get(snap, "ref_source");
	json_t *has_ref = json_is_object(snap) ? json_object_get(snap, "has_ref") : nullptr;
	char obs[48];
	if (!mh_utc_fmt(os, ons, obs))
		goto fail;
	json_t *m = json_pack(
		"{s:s, s:o, s:i, s:o, s:{s:b, s:I, s:I, s:o}, "
		"s:{s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:{s:o, s:o, s:i}, s:o, s:o, s:o, s:o}, "
		"s:{s:b, s:b, s:{s:o, s:b, s:I}, s:o}, s:{s:o, s:o}, s:[s, s, s]}",
		"observed_at_utc", obs, "seq", jint(r, 0, 1), "stale_after_s", 30, "state", snap_get(snap, "state"), "source",
		"connected", connected, "generation", (json_int_t)sg, "source_generation", (json_int_t)sg,
		"connected_since_utc", utc_or_null(has_since, ss, sns), "stream", "window_s", jint(r, 0, 2),
		"last_frame_at_utc", utc_or_null(has_last, ls, lns), "age_s", mh_round_json(has_last, age, 3), "bytes",
		jint(r, 0, 3), "frames", jint(r, 0, 4), "crc_errors", jint(r, 0, 5), "epochs", jint(r, 0, 6), "latency_ms",
		"avg", jround(r, 0, 7, 1), "max", jround(r, 0, 8, 1), "gps_utc_offset_s", 18, "types", jval(r, 0, 9),
		"last_received_utc", last_received(isnull(r, 0, 18) ? nullptr : jval(r, 0, 18)), "satellites",
		jval(r, 0, 10), "bands", jval(r, 0, 11), "position", "has_1005", mh_db_bool(r, 0, 12), "has_1033",
		mh_db_bool(r, 0, 13), "reference", "source", refsrc, "present", json_is_true(has_ref),
		"reference_generation", (json_int_t)rg, "delta_1005_vs_reference_m", jround(r, 0, 14, 4), "health", "score",
		jint(r, 0, 15), "detail", jval(r, 0, 16), "features", "agents", "fleet_context", MH_OSNMA_FEATURE);
	out = merge(mh_station_envelope(mp, inst), m);
	if (!out)
		goto fail;
	json_decref(snap);
	PQclear(r);
	return out;
fail:
	json_decref(snap);
	PQclear(r);
	mh_station_error(c, 500, "internal", "valeur illisible", -1);
	return nullptr;
}

/* GET /api/v1/station/status */
void mh_h_station_status(mh_ctx *c)
{
	mh_station s;
	mh_db *db = open_station(c, &s);
	if (!db)
		return;
	if (mh_station_require(c, &s, "status:read")) {
		json_t *v = status_body(c, db, s.mountpoint);
		if (v)
			reply(c, v);
	}
	close_station(c, db, &s);
}

/* GET /api/v1/streams/{mp}/health (comptes humains) */
void mh_h_station_stream_health(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t mpl;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp)
		goto done;
	if (memchr(mp, 0, mpl)) { /* texte lié avec un octet nul : erreur de la base */
		mh_station_unavailable(c, nullptr);
		goto done;
	}
	const char *v[1] = {mp};
	static const unsigned t[1] = {MH_OID_TEXT};
	if (u.role == MH_ROLE_OWNER) {
		PGresult *r = mh_qt(db, SQL_ST_HEALTH_OWNER, 1, v, nullptr, t);
		if (!mh_db_ok(r)) {
			mh_station_unavailable(c, r);
			goto done;
		}
		bool mine = PQntuples(r) == 1 && !isnull(r, 0, 0) && mh_db_i64(r, 0, 0) == u.id;
		PQclear(r);
		if (!mine) {
			mh_station_error(c, 403, "forbidden", "base d'un autre propriétaire", -1);
			goto done;
		}
	}
	PGresult *r = mh_qt(db, SQL_ST_HEALTH_EXISTS, 1, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		goto done;
	}
	bool exists = PQntuples(r) == 1;
	PQclear(r);
	if (!exists) {
		mh_station_error(c, 404, "not_found", "base inconnue", -1);
		goto done;
	}
	json_t *b = status_body(c, db, mp);
	if (b)
		reply(c, b);
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ document 4 */

/* station::ginan_view */
static json_t *ginan_view(mh_ctx *c, mh_db *db, const char *mp)
{
	const char *v[1] = {mp};
	static const unsigned t[1] = {MH_OID_TEXT};
	PGresult *r1 = mh_qt(db, SQL_ST_GINAN_BASE, 1, v, nullptr, t);
	if (!mh_db_ok(r1)) {
		mh_station_unavailable(c, r1);
		return nullptr;
	}
	bool base = PQntuples(r1) == 1 && mh_db_bool(r1, 0, 0);
	PQclear(r1);
	PGresult *r2 = mh_q(db, SQL_ST_GINAN_RUNNING, 0, nullptr, nullptr);
	if (!mh_db_ok(r2) || PQntuples(r2) != 1) {
		mh_station_unavailable(c, r2);
		return nullptr;
	}
	bool running = mh_db_bool(r2, 0, 0);
	PQclear(r2);
	PGresult *r3 = mh_q(db, SQL_ST_GINAN_SKIPPED, 0, nullptr, nullptr);
	if (!mh_db_ok(r3)) {
		mh_station_unavailable(c, r3);
		return nullptr;
	}
	json_t *reason = json_null();
	if (PQntuples(r3) == 1 && !isnull(r3, 0, 0)) {
		json_t *sk = jval(r3, 0, 0);
		size_t i;
		json_t *k;
		if (json_is_array(sk))
			json_array_foreach(sk, i, k)
			{
				json_t *m = json_is_object(k) ? json_object_get(k, "mountpoint") : nullptr;
				if (json_is_string(m) && !strcmp(json_string_value(m), mp) && strlen(mp) == json_string_length(m)) {
					json_t *rs = json_object_get(k, "reason");
					if (json_is_string(rs)) {
						json_decref(reason);
						reason = json_incref(rs);
					}
					break;
				}
			}
		json_decref(sk);
	}
	PQclear(r3);
	return json_pack("{s:b, s:b, s:o}", "base_enabled", base, "running", running, "skipped_reason", reason);
}

/* GET /api/v1/station/generations?limit= */
void mh_h_station_generations(mh_ctx *c)
{
	mh_station s;
	mh_db *db = open_station(c, &s);
	if (!db)
		return;
	mh_qfield q[1] = {{.name = "limit", .type = MH_Q_I64}};
	json_t *list = nullptr;
	if (mh_squery(c, q, 1) != 0 || !mh_station_require(c, &s, "status:read"))
		goto out;
	char inst[64], lim[32];
	int64_t ct[3];
	if (mh_station_instance(c, db, inst) != 0 || mh_station_counters(c, db, s.mountpoint, ct) != 0)
		goto out;
	int64_t limit = q[0].present ? q[0].i : 20;
	limit = limit < 1 ? 1 : limit > 100 ? 100 : limit;
	mh_i64s(limit, lim);
	const char *v[2] = {s.mountpoint, lim};
	static const unsigned t[2] = {MH_OID_TEXT, MH_OID_INT8};
	PGresult *r = mh_qt(db, SQL_ST_GENERATIONS, 2, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		goto out;
	}
	list = json_array();
	for (int i = 0; list && i < PQntuples(r); i++) {
		json_t *g = json_pack("{s:o, s:o, s:o, s:o, s:o, s:o, s:o}", "kind", jstr(r, i, 0), "generation",
				      jint(r, i, 1), "started_at_utc", jutc(r, i, 2), "ended_at_utc", jutc(r, i, 3), "reason",
				      jstr(r, i, 4), "caster_session_id", jint(r, i, 5), "bytes", jint(r, i, 6));
		if (!g || json_array_append_new(list, g) != 0) {
			json_decref(list);
			list = nullptr;
		}
	}
	PQclear(r);
	const char *v1[1] = {s.mountpoint};
	static const unsigned t1[1] = {MH_OID_TEXT};
	PGresult *rs = mh_qt(db, SQL_ST_BASE_STATE, 1, v1, nullptr, t1);
	if (!mh_db_ok(rs)) {
		mh_station_unavailable(c, rs);
		goto out;
	}
	json_t *bs = PQntuples(rs) == 1 ? jstr(rs, 0, 0) : json_null();
	PQclear(rs);
	json_t *gv = ginan_view(c, db, s.mountpoint);
	if (!gv) {
		json_decref(bs);
		goto out;
	}
	json_t *m = json_pack("{s:o, s:i, s:I, s:I, s:o, s:o, s:o}", "observed_at_utc", mh_utc_now_json(),
			      "stale_after_s", 300, "source_generation", (json_int_t)ct[0], "reference_generation",
			      (json_int_t)ct[1], "generations", list, "base_state", bs, "ginan", gv);
	list = nullptr;
	reply(c, merge(mh_station_envelope(s.mountpoint, inst), m));
out:
	json_decref(list);
	mh_qfields_free(q, 1);
	close_station(c, db, &s);
}

/* ------------------------------------------------------------------ document 9 */

/* Instant d'une cellule en microsecondes (pour le max des dates observées). */
static int64_t ts_us(const PGresult *r, int i, int k)
{
	int64_t us = 0;
	if (!mh_pg_ts_epoch_us(PQgetvalue(r, i, k), &us))
		return INT64_MIN;
	return us;
}

/* station::reference_vs_declared. Propre au hub C : la 1005 est à l'antenne, une référence au repère au
 * sol y est donc ramenée ; sans hauteur sûre, rien n'est suggéré (point_reference.h). 1 et l'écart, 0 sans écart, -1 et l'erreur écrite. */
static int reference_vs_declared(mh_ctx *c, mh_db *db, const char *mp, double d[3])
{
	const char *v[1] = {mp};
	static const unsigned t[1] = {MH_OID_TEXT};
	PGresult *r = mh_qt(db, SQL_ST_REF_BASE_POINT, 1, v, nullptr, t);
	if (!mh_db_ok(r) || (PQntuples(r) == 1 && (isnull(r, 0, 1) || isnull(r, 0, 2)))) {
		mh_station_unavailable(c, r); /* f64 attendu : NULL refusé par sqlx */
		return -1;
	}
	if (PQntuples(r) != 1 || (!isnull(r, 0, 3) && !strcmp(PQgetvalue(r, 0, 3), "rtcm1005"))) {
		PQclear(r);
		return 0;
	}
	const double enregistree[3] = {f8(r, 0, 0), f8(r, 0, 1), f8(r, 0, 2)};
	mh_position_antenne pa;
	char refus[300];
	bool comparable = mh_position_antenne_lue(r, 0, 4, enregistree, &pa, refus, sizeof refus);
	PQclear(r);
	if (!comparable)
		return 0;
	gc_ecef ref = {pa.pos[0], pa.pos[1], pa.pos[2]};
	r = mh_qt(db, SQL_ST_REF_1005, 1, v, nullptr, t);
	if (!mh_db_ok(r) || (PQntuples(r) == 1 && (isnull(r, 0, 0) || isnull(r, 0, 1) || isnull(r, 0, 2)))) {
		mh_station_unavailable(c, r);
		return -1;
	}
	if (PQntuples(r) != 1) {
		PQclear(r);
		return 0;
	}
	gc_ecef dec = {f8(r, 0, 0), f8(r, 0, 1), f8(r, 0, 2)};
	PQclear(r);
	gc_enu_delta(dec, ref, &d[0], &d[1], &d[2]);
	return 1;
}

static json_t *enu_vals(const double v[3])
{
	return json_pack("[o, o, o]", mh_round_json(true, v[0], 4), mh_round_json(true, v[1], 4),
			 mh_round_json(true, v[2], 4));
}

/* GET /api/v1/station/position-check */
void mh_h_station_position_check(mh_ctx *c)
{
	mh_station s;
	mh_db *db = open_station(c, &s);
	if (!db)
		return;
	PGresult *rref = nullptr, *net = nullptr, *links = nullptr, *ppp = nullptr, *drift = nullptr;
	json_t *network = nullptr, *rtk = nullptr, *ppp_v = nullptr;
	if (!mh_station_require(c, &s, "status:read"))
		goto out;
	char inst[64];
	int64_t ct[3];
	if (mh_station_instance(c, db, inst) != 0 || mh_station_counters(c, db, s.mountpoint, ct) != 0)
		goto out;
	const char *v[1] = {s.mountpoint};
	static const unsigned t[1] = {MH_OID_TEXT};
	/* Le dernier changement de verdict fait foi, jamais l'heure du recalcul. */
	rref = mh_qt(db, "SELECT b.ref_source, NULLIF(btrim(b.ref_frame), '') "
		     "FROM bases b WHERE b.mountpoint = $1", 1, v, nullptr, t);
	if (!mh_db_ok(rref) || PQntuples(rref) != 1) {
		mh_station_unavailable(c, rref);
		rref = nullptr;
		goto out;
	}
	net = mh_qt(db, "SELECT n.updated_at,n.verdict,n.de,n.dn,n.du,n.prior_weight,n.n_links,"
		    " n.component_size,n.identifiable,n.updated_at > now() - interval '10 minutes',"
		    " CASE WHEN e.data->>'verdict'=n.verdict AND e.data->'identifiable'=to_jsonb(n.identifiable)"
		    " THEN e.at END FROM base_network n LEFT JOIN LATERAL ("
		    " SELECT at,data FROM station_events WHERE mountpoint=n.mountpoint "
		    " AND type='position_verdict' ORDER BY seq DESC LIMIT 1) e ON true WHERE n.mountpoint=$1",
		    1, v, nullptr, t);
	if (!mh_db_ok(net)) {
		mh_station_unavailable(c, net);
		net = nullptr;
		goto out;
	}
	links = mh_qt(db, SQL_ST_PC_LINKS, 1, v, nullptr, t);
	if (!mh_db_ok(links)) {
		mh_station_unavailable(c, links);
		links = nullptr;
		goto out;
	}
	ppp = mh_qt(db, SQL_ST_PC_PPP, 1, v, nullptr, t);
	if (!mh_db_ok(ppp)) {
		mh_station_unavailable(c, ppp);
		ppp = nullptr;
		goto out;
	}
	drift = mh_qt(db, SQL_ST_PC_DRIFT, 1, v, nullptr, t);
	if (!mh_db_ok(drift) || PQntuples(drift) != 1) {
		mh_station_unavailable(c, drift);
		drift = nullptr;
		goto out;
	}
	int64_t obs_us = INT64_MIN;
	bool any_obs = false;
	const char *verdict = "unknown";
	bool has_net = PQntuples(net) == 1;
	if (has_net) {
		int64_t u = ts_us(net, 0, 0);
		obs_us = u;
		any_obs = true;
		bool ident = mh_db_bool(net, 0, 8);
		if (mh_db_bool(net, 0, 9))
			verdict = ident ? PQgetvalue(net, 0, 1) : "ambiguous";
		network = json_pack("{s:s, s:b, s:o, s:o, s:o, s:o, s:o}", "verdict", ident ? PQgetvalue(net, 0, 1) : "ambiguous",
				    "identifiable", ident, "stations_linked", jint(net, 0, 7), "links", jint(net, 0, 6),
				    "offset_enu_m", enu3(net, 0, 2, 3, 4), "final_weight", jround(net, 0, 5, 3),
				    "observed_at_utc", jutc(net, 0, 0));
	} else {
		network = json_null();
	}
	rtk = json_array();
	for (int i = 0; rtk && i < PQntuples(links); i++) {
		int64_t u = ts_us(links, i, 3);
		if (!any_obs || u > obs_us)
			obs_us = u;
		any_obs = true;
		int64_t ne = mh_db_i64(links, i, 8), nf = mh_db_i64(links, i, 9);
		json_t *sig = json_null();
		static const char pre[] = "signaux communs : ";
		if (!isnull(links, i, 10) && !strncmp(PQgetvalue(links, i, 10), pre, sizeof pre - 1)) {
			json_decref(sig);
			sig = json_string(PQgetvalue(links, i, 10) + sizeof pre - 1);
		}
		json_t *o = json_pack("{s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o}", "reference", jstr(links, i, 0), "baseline_km",
				      jround(links, i, 1, 2), "status", jstr(links, i, 2), "fixed_ratio",
				      ne > 0 ? mh_round_json(true, (double)nf / (double)ne, 3) : json_null(), "offset_enu_m",
				      enu3(links, i, 4, 5, 6), "sigma_u_m", jround(links, i, 7, 4), "common_signals", sig,
				      "observed_at_utc", jutc(links, i, 3));
		if (!o || json_array_append_new(rtk, o) != 0) {
			json_decref(rtk);
			rtk = nullptr;
		}
	}
	if (PQntuples(ppp) == 1) {
		int64_t u = ts_us(ppp, 0, 1);
		if (!any_obs || u > obs_us)
			obs_us = u;
		any_obs = true;
		ppp_v = json_pack("{s:o, s:o, s:o, s:o}", "status", jstr(ppp, 0, 0), "offset_enu_m", enu3(ppp, 0, 2, 3, 4),
				  "sigma_u_m", jround(ppp, 0, 5, 4), "observed_at_utc", jutc(ppp, 0, 1));
	} else {
		ppp_v = json_null();
	}
	int64_t k = mh_db_i64(drift, 0, 4);
	bool has_span = !isnull(drift, 0, 3);
	double span = has_span ? f8(drift, 0, 3) : 0.0;
	json_t *drift_v = k >= 6 && span > 6.0
				  ? json_pack("{s:o, s:o, s:o, s:o}", "e", jround(drift, 0, 0, 2), "n", jround(drift, 0, 1, 2),
					      "u", jround(drift, 0, 2, 2), "over_hours", mh_round_json(has_span, span, 1))
				  : json_null();
	/* suggested_delta */
	bool has_nd = has_net && !strcmp(verdict, "moved") && mh_db_bool(net, 0, 8);
	double nd[3] = {0, 0, 0}, rd[3];
	if (has_nd)
		for (int j = 0; j < 3; j++)
			nd[j] = f8(net, 0, 2 + j);
	int rr = reference_vs_declared(c, db, s.mountpoint, rd);
	if (rr < 0) {
		json_decref(drift_v);
		goto out;
	}
	bool has_rd = rr == 1 && sqrt(((0.0 + rd[0] * rd[0]) + rd[1] * rd[1]) + rd[2] * rd[2]) >= 0.01;
	json_t *sugg = json_null(), *basis = json_null();
	if (has_nd || has_rd) {
		double tot[3];
		for (int j = 0; j < 3; j++)
			tot[j] = has_nd && has_rd ? nd[j] + rd[j] : has_nd ? nd[j] : rd[j];
		json_decref(sugg);
		json_decref(basis);
		sugg = enu_vals(tot);
		basis = json_string(has_nd && has_rd ? "network+hub_reference" : has_nd ? "network" : "hub_reference");
	}
	json_t *obs;
	if (any_obs) {
		int64_t sec = obs_us / 1000000 - (obs_us % 1000000 < 0);
		char tt[48];
		obs = mh_utc_fmt(sec, (int32_t)((obs_us - sec * 1000000) * 1000), tt) ? json_string(tt) : json_null();
	} else {
		obs = mh_utc_now_json();
	}
	json_t *m = json_pack("{s:o, s:i, s:{s:o, s:I, s:I, s:I}, s:s, s:{s:o, s:o, s:o}, s:o, s:o, s:o, s:b, s:{s:s, s:s}}",
			      "observed_at_utc", obs, "stale_after_s", 600, "reference", "source", jstr(rref, 0, 0),
			      "generation", (json_int_t)ct[1], "reference_generation", (json_int_t)ct[1],
			      "source_generation", (json_int_t)ct[0], "verdict", verdict, "methods", "network", network,
			      "rtk_links", rtk, "ppp", ppp_v, "drift_mm_per_day", drift_v, "suggested_delta_enu_m", sugg,
			      "suggested_delta_basis", basis, "accuracy_qualified", false, "frame", "offsets_relative_to",
			      "reference retenue par le hub (1005 de la station sauf adoption)", "axes",
			      "est, nord, haut locaux à la station (m)");
	if (m && !isnull(rref, 0, 1))
		json_object_set_new(json_object_get(m, "reference"), "ref_frame", jstr(rref, 0, 1));
	if (m && has_net && !isnull(net, 0, 10)) {
		json_t *since = jutc(net, 0, 10);
		if (json_is_string(since))
			json_object_set_new(m, "since_utc", since);
		else
			json_decref(since);
	}
	network = rtk = ppp_v = nullptr;
	reply(c, merge(mh_station_envelope(s.mountpoint, inst), m));
out:
	json_decref(network);
	json_decref(rtk);
	json_decref(ppp_v);
	PQclear(rref);
	PQclear(net);
	PQclear(links);
	PQclear(ppp);
	PQclear(drift);
	close_station(c, db, &s);
}

/* GET /api/v1/station/position-check/history?hours= */
void mh_h_station_position_history(mh_ctx *c)
{
	mh_station s;
	mh_db *db = open_station(c, &s);
	if (!db)
		return;
	mh_qfield q[1] = {{.name = "hours", .type = MH_Q_F64}};
	json_t *pts = nullptr;
	if (mh_squery(c, q, 1) != 0 || !mh_station_require(c, &s, "status:read"))
		goto out;
	char inst[64];
	int64_t ct[3];
	if (mh_station_instance(c, db, inst) != 0 || mh_station_counters(c, db, s.mountpoint, ct) != 0)
		goto out;
	double h = q[0].present ? q[0].f : 168.0;
	if (!isnan(h)) /* f64::clamp garde NaN */
		h = h < 1.0 ? 1.0 : h > 744.0 ? 744.0 : h;
	char secs[40];
	mh_f64s(h * 3600.0, secs);
	const char *v[2] = {s.mountpoint, secs};
	static const unsigned t[2] = {MH_OID_TEXT, MH_OID_FLOAT8};
	PGresult *r = mh_qt(db, SQL_ST_HISTORY, 2, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		goto out;
	}
	pts = json_array();
	for (int i = 0; pts && i < PQntuples(r); i++) {
		json_t *p = json_pack("{s:o, s:o, s:o, s:o}", "at_utc", jutc(r, i, 0), "offset_enu_m", enu3(r, i, 1, 2, 3),
				      "verdict", jstr(r, i, 4), "samples", jint(r, i, 5));
		if (!p || json_array_append_new(pts, p) != 0) {
			json_decref(pts);
			pts = nullptr;
		}
	}
	PQclear(r);
	json_t *m = json_pack("{s:o, s:i, s:I, s:o, s:i, s:o}", "observed_at_utc", mh_utc_now_json(), "stale_after_s", 1800,
			      "reference_generation", (json_int_t)ct[1], "hours", isfinite(h) ? json_real(h) : json_null(),
			      "bucket_s", 3600, "points", pts);
	pts = nullptr;
	reply(c, merge(mh_station_envelope(s.mountpoint, inst), m));
out:
	json_decref(pts);
	mh_qfields_free(q, 1);
	close_station(c, db, &s);
}

/* ------------------------------------------------------------------ document 11 */

/* GET /api/v1/station/events?after=&wait_s= : lecture longue. Le Rust attend dans une tâche
 * asynchrone (une vérification par seconde jusqu'à l'échéance) ; ici le gestionnaire rend son fil de
 * travail et sa connexion à la base entre deux vérifications (mh_ctx_wait), et le serveur le rappelle
 * une seconde plus tard avec l'état ci-dessous : jeton, quota et paramètres ne sont vus qu'une fois. */
typedef struct {
	mh_station s;
	char inst[64];
	int64_t after;
	double deadline;
} ev_wait;

static void ev_wait_free(void *p)
{
	ev_wait *w = p;
	if (!w)
		return;
	mh_station_free(&w->s);
	free(w);
}

void mh_h_station_events(mh_ctx *c)
{
	ev_wait *w = c->wait_state;
	bool premier = w == nullptr;
	mh_db *db;
	mh_qfield q[2] = {{.name = "after", .type = MH_Q_I64}, {.name = "wait_s", .type = MH_Q_U64}};
	if (premier) {
		w = calloc(1, sizeof *w);
		if (!w) {
			mh_station_unavailable(c, nullptr);
			return;
		}
		db = open_station(c, &w->s);
		if (!db) {
			free(w);
			return;
		}
		if (mh_squery(c, q, 2) != 0 || !mh_station_require(c, &w->s, "status:read"))
			goto fini;
		if (mh_station_instance(c, db, w->inst) != 0)
			goto fini;
		w->after = q[0].present ? q[0].i : 0;
		if (w->after < 0)
			w->after = 0;
		uint64_t wait = q[1].present ? q[1].u : 30;
		if (wait > 60)
			wait = 60;
		w->deadline = mh_now_s() + (double)wait;
	} else {
		db = mh_db_or_500(c);
		if (!db)
			return; /* l'état est libéré par le serveur, la réponse étant faite */
	}
	const char *v[1] = {w->s.mountpoint};
	static const unsigned t[1] = {MH_OID_TEXT};
	int64_t ct[3];
	if (mh_station_counters(c, db, w->s.mountpoint, ct) != 0)
		goto fini;
	PGresult *r = mh_qt(db, SQL_ST_EVENTS_MIN, 1, v, nullptr, t);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		mh_station_unavailable(c, r);
		goto fini;
	}
	int64_t last = ct[2], oldest = isnull(r, 0, 0) ? last + 1 : mh_db_i64(r, 0, 0);
	PQclear(r);
	if (w->after > last || w->after + 1 < oldest) {
		char m[256];
		if (w->after > last)
			snprintf(m, sizeof m,
				 "curseur au-delà du dernier événement (%" PRId64
				 ") : autre instance du hub ou base de données restaurée",
				 last);
		else
			snprintf(m, sizeof m,
				 "événements antérieurs à %" PRId64 " purgés (plus ancien disponible : %" PRId64
				 ") : resynchronisation nécessaire",
				 oldest, oldest);
		mh_station_error_details(c, w->after > last ? 409 : 410, w->after > last ? "cursor_ahead" : "events_expired",
					 m, -1,
					 json_pack("{s:I, s:I, s:s}", "oldest_available_seq", (json_int_t)oldest,
						   "last_seq", (json_int_t)last, "hub_instance_id", w->inst));
		goto fini;
	}
	if (last > w->after || mh_now_s() >= w->deadline) {
		char as[32];
		mh_i64s(w->after, as);
		const char *v2[2] = {w->s.mountpoint, as};
		static const unsigned t2[2] = {MH_OID_TEXT, MH_OID_INT8};
		PGresult *e = mh_qt(db, SQL_ST_EVENTS, 2, v2, nullptr, t2);
		if (!mh_db_ok(e)) {
			mh_station_unavailable(c, e);
			goto fini;
		}
		int64_t next = w->after;
		json_t *list = json_array();
		for (int i = 0; list && i < PQntuples(e); i++) {
			next = mh_db_i64(e, i, 0);
			json_t *ev = json_pack("{s:o, s:o, s:o, s:o, s:o, s:o}", "seq", jint(e, i, 0), "at_utc",
					       jutc(e, i, 1), "type", jstr(e, i, 2), "severity", jstr(e, i, 3), "message",
					       jstr(e, i, 4), "data", jval(e, i, 5));
			if (!ev || json_array_append_new(list, ev) != 0) {
				json_decref(list);
				list = nullptr;
			}
		}
		PQclear(e);
		json_t *m = json_pack("{s:o, s:i, s:I, s:I, s:i, s:o, s:I}", "observed_at_utc", mh_utc_now_json(),
				      "stale_after_s", 120, "oldest_available_seq", (json_int_t)oldest, "last_seq",
				      (json_int_t)last, "retention_days", 30, "events", list, "next_after",
				      (json_int_t)next);
		reply(c, merge(mh_station_envelope(w->s.mountpoint, w->inst), m));
		goto fini;
	}
	/* Pas encore d'événement ni d'échéance : rappel dans une seconde. */
	mh_qfields_free(q, 2);
	mh_db_release(c->app->db, db);
	mh_ctx_wait(c, w, ev_wait_free, 1.0);
	return;
fini:
	mh_qfields_free(q, 2);
	mh_db_release(c->app->db, db);
	if (premier)
		ev_wait_free(w);
}

/* ------------------------------------------------------------------ document 12 */

static json_t *pick(json_t *recv, const char *k)
{
	json_t *v = json_is_object(recv) ? json_object_get(recv, k) : nullptr;
	return v ? json_incref(v) : json_null();
}

/* GET /api/v1/station/metadata */
void mh_h_station_metadata(mh_ctx *c)
{
	mh_station s;
	mh_db *db = open_station(c, &s);
	if (!db)
		return;
	json_t *recv = nullptr;
	if (!mh_station_require(c, &s, "status:read"))
		goto out;
	char inst[64];
	int64_t ct[3];
	if (mh_station_instance(c, db, inst) != 0 || mh_station_counters(c, db, s.mountpoint, ct) != 0)
		goto out;
	const char *v[1] = {s.mountpoint};
	static const unsigned t[1] = {MH_OID_TEXT};
	PGresult *r = mh_qt(db, SQL_ST_META_RECEIVER, 1, v, nullptr, t);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		mh_station_unavailable(c, r);
		goto out;
	}
	recv = jval(r, 0, 0);
	PQclear(r);
	r = mh_qt(db, SQL_ST_META_DECLARED, 1, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		goto out;
	}
	json_t *decl = PQntuples(r) == 1 ? json_pack("{s:o, s:o, s:o}", "doc", jval(r, 0, 0), "revision", jint(r, 0, 1),
						     "updated_at_utc", jutc(r, 0, 2))
					 : json_null();
	PQclear(r);
	json_t *m = json_pack("{s:o, s:i, s:I, s:o, s:{s:o, s:o, s:o, s:o, s:o, s:o}}", "observed_at_utc",
			      mh_utc_now_json(), "stale_after_s", 1200, "generation", (json_int_t)ct[0], "declared", decl,
			      "from_rtcm_1033", "antenna", pick(recv, "antenna"), "antenna_serial",
			      pick(recv, "antenna_serial"), "antenna_setup_id", pick(recv, "setup_id"), "receiver",
			      pick(recv, "receiver"), "firmware", pick(recv, "firmware"), "receiver_serial",
			      pick(recv, "receiver_serial"));
	reply(c, merge(mh_station_envelope(s.mountpoint, inst), m));
out:
	json_decref(recv);
	close_station(c, db, &s);
}

/* ------------------------------------------------------------------ consultation d'une écriture */

static bool lookup_ok(const char *l, size_t n)
{
	if (n == 0 || n > 64)
		return false;
	for (size_t i = 0; i < n; i++) {
		unsigned char ch = (unsigned char)l[i];
		if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '-' ||
		      ch == '_'))
			return false;
	}
	return true;
}

static bool hex_ieq(const char *a, size_t an, const char *b)
{
	size_t bn = strlen(b);
	if (an != bn)
		return false;
	for (size_t i = 0; i < an; i++) {
		char x = a[i], y = b[i];
		if (x >= 'A' && x <= 'Z')
			x = (char)(x - 'A' + 'a');
		if (y >= 'A' && y <= 'Z')
			y = (char)(y - 'A' + 'a');
		if (x != y)
			return false;
	}
	return true;
}

/* GET /api/v1/station/operations/{key}?kind=&body_sha256=&lookup_id=&source_generation=&hub_instance_id= */
void mh_h_station_operation(mh_ctx *c)
{
	mh_station s;
	mh_db *db = open_station(c, &s);
	if (!db)
		return;
	mh_qfield q[5] = {{.name = "kind", .type = MH_Q_STR},
			  {.name = "body_sha256", .type = MH_Q_STR},
			  {.name = "lookup_id", .type = MH_Q_STR},
			  {.name = "source_generation", .type = MH_Q_I64},
			  {.name = "hub_instance_id", .type = MH_Q_STR}};
	bool tx = false;
	size_t kl;
	const char *kp = mh_bases_path(c, "key", &kl);
	if (!kp || mh_squery(c, q, 5) != 0 || !mh_station_require(c, &s, "operations:read"))
		goto out;
	if (q[2].present && !lookup_ok(q[2].s, q[2].len)) {
		mh_station_error(c, 400, "lookup_id_invalid", "lookup_id : 1 à 64 caractères [A-Za-z0-9_-]", -1);
		goto out;
	}
	char inst[64], key[37];
	if (mh_station_instance(c, db, inst) != 0)
		goto out;
	size_t a, l;
	mh_trim_unicode(kp, kl, &a, &l);
	if (!mh_uuid_parse(kp + a, l, key)) {
		mh_station_error(c, 400, "idempotency_key_invalid", "clé d'opération : UUID attendu", -1);
		goto out;
	}
	if (mh_db_begin(db) != 0) {
		mh_station_unavailable(c, nullptr);
		goto out;
	}
	tx = true;
	PGresult *r = mh_q(db, "SET TRANSACTION READ ONLY", 0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		goto out;
	}
	PQclear(r);
	const char *v[2] = {s.mountpoint, key};
	static const unsigned t[2] = {MH_OID_TEXT, 2950u};
	r = mh_qt(db, SQL_ST_OPERATION, 2, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		goto out;
	}
	if (PQntuples(r) != 1) {
		PQclear(r);
		mh_station_error(c, 404, "operation_unknown",
				 "opération inconnue de cette instance (jamais reçue, refusée ou purgée) : résultat incertain",
				 -1);
		goto out;
	}
	const char *kind = PQgetvalue(r, 0, 0), *hash = PQgetvalue(r, 0, 1);
	if (q[4].present && (strlen(inst) != q[4].len || memcmp(inst, q[4].s, q[4].len) != 0)) {
		PQclear(r);
		mh_station_error(c, 409, "instance_mismatch",
				 "autre instance du hub (base restaurée ou réinstallée) : réconciliation explicite nécessaire",
				 -1);
		goto out;
	}
	bool has_gen = !isnull(r, 0, 5);
	if ((q[0].present && (strlen(kind) != q[0].len || memcmp(kind, q[0].s, q[0].len) != 0)) ||
	    (q[1].present && !hex_ieq(q[1].s, q[1].len, hash)) ||
	    (q[3].present && (!has_gen || mh_db_i64(r, 0, 5) != q[3].i))) {
		PQclear(r);
		mh_station_error(c, 409, "operation_mismatch",
				 "cette clé correspond à une autre opération (type ou corps différent)", -1);
		goto out;
	}
	json_t *m = json_pack("{s:o, s:i, s:o, s:s, s:s, s:s, s:o, s:o, s:s, s:o, s:o, s:o, s:i}", "observed_at_utc",
			      mh_utc_now_json(), "stale_after_s", 30, "lookup_id",
			      q[2].present ? json_stringn(q[2].s, q[2].len) : json_null(), "key", key, "kind", kind, "state",
			      has_gen ? "committed" : "committed_unbound", "source_generation", jint(r, 0, 5),
			      "reference_generation", jint(r, 0, 6), "body_sha256", hash, "committed_at_utc", jutc(r, 0, 4),
			      "status_code", jint(r, 0, 2), "result", jval(r, 0, 3), "retention_min_s", 86400);
	PQclear(r);
	tx = false;
	if (mh_db_commit(db) != 0) {
		json_decref(m);
		mh_station_unavailable(c, nullptr);
		goto out;
	}
	reply(c, merge(mh_station_envelope(s.mountpoint, inst), m));
out:
	if (tx)
		mh_db_rollback(db);
	mh_qfields_free(q, 5);
	close_station(c, db, &s);
}

/* ------------------------------------------------------------------ AC des stations */

/* GET /api/v1/station-ca (opérateur) */
void mh_h_station_station_ca(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	char *ca = nullptr;
	bool has_meta = false;
	mh_tls_meta meta = {0};
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (!mh_require(c, &u, MH_ROLE_OPERATOR))
		goto done;
	const mh_config *cfg = &c->app->cfg;
	size_t cal = 0;
	char fp[100];
	if (!mh_tls_public(cfg->tls_dir, &ca, &cal, fp, &has_meta, &meta)) {
		mh_resp_json(c, 200,
			     json_pack("{s:b, s:s}", "enabled", false, "note", "HTTPS des stations non activé (HUB_TLS_BIND)"));
		goto done;
	}
	/* ServerMeta (tls::public_info, server-bundle.json lu comme serde) : adresses et échéance */
	json_t *sans = json_null(), *na = json_null();
	if (has_meta) {
		json_decref(sans);
		sans = json_array();
		for (size_t i = 0; sans && i < meta.nsans; i++)
			json_array_append_new(sans, json_stringn(meta.sans[i], meta.sansl[i]));
		int64_t ss;
		int32_t ns;
		char tt[48];
		if (meta.not_after > INT64_MIN / 1000 && meta.not_after < INT64_MAX / 1000 &&
		    mh_from_millis(meta.not_after * 1000, &ss, &ns) && mh_utc_fmt(ss, ns, tt))
			na = json_string(tt);
	}
	mh_resp_json(c, 200,
		     json_pack("{s:b, s:o, s:s, s:s%, s:s, s:o, s:o}", "enabled", cfg->tls_bind != nullptr, "listen",
			       cfg->tls_bind ? json_string(cfg->tls_bind) : json_null(), "ca_name",
			       "Hub de RTK Community - AC de station", "ca_pem", ca, cal, "ca_fingerprint_sha256", fp, "server_sans",
			       sans, "server_not_after", na));
done:
	mh_user_free(&u);
out:
	mh_tls_meta_free(&meta);
	free(ca);
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/station/fleet-context (station::fleet_context) : modes communs du réseau, sans le
 * nom des autres bases. */
void mh_h_station_fleet_context(mh_ctx *c)
{
	mh_station s;
	mh_db *db = open_station(c, &s);
	if (!db)
		return;
	char inst[64];
	if (!mh_station_require(c, &s, "status:read") || mh_station_instance(c, db, inst) != 0)
		goto out;
	char err[512];
	json_t *f = mh_fleet_compute(db, &c->app->cfg, err, sizeof err);
	if (!f) {
		mh_warn("contexte du réseau : %s", err);
		mh_station_error(c, 503, "fleet_unavailable", "contexte du réseau indisponible", -1);
		goto out;
	}
	json_t *ctx = mh_fleet_station_context(f, s.mountpoint);
	json_decref(f);
	json_t *m = ctx ? json_pack("{s:o, s:i}", "observed_at_utc", mh_utc_now_json(), "stale_after_s", 300) : nullptr;
	if (m && json_object_update(m, ctx) != 0) {
		json_decref(m);
		m = nullptr;
	}
	json_decref(ctx);
	reply(c, merge(mh_station_envelope(s.mountpoint, inst), m));
out:
	close_station(c, db, &s);
}
