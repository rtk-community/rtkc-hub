/*
 * Étape 2 (suite) : séries d'une base (api/bases.rs : qc_series, sky, rtk_series, hybrid_series,
 * network_series, positions) et monitoring du ciel et des flux (bases::monitoring). Le JSON est
 * composé par PostgreSQL ; le C lie les mêmes paramètres, de mêmes types, que sqlx.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "outils_routes.h"
#include "query.h"
#include "routes_bases.h"
#include "score_base.h"
#include "sql_rust.h"
#include "text.h"

#include "mh_common.h"

/* Début commun : compte, Path<String> « mp », Query<SeriesQuery> (hours: Option<f64>), puis
 * check_owner pour un propriétaire. 0, ou -1 et la réponse écrite. */
typedef struct {
	mh_db *db;
	mh_user u;
	bool have_user;
	const char *mp;
	size_t mpl;
	bool hours_present, signal;
	double hours;
} serie;

static int serie_options(mh_ctx *c, serie *s, bool qc)
{
	memset(s, 0, sizeof *s);
	s->db = mh_db_or_500(c);
	if (!s->db)
		return -1;
	if (mh_auth_user(c, s->db, &s->u) != 0)
		return -1;
	s->have_user = true;
	if (!(s->mp = mh_bases_path(c, "mp", &s->mpl)))
		return -1;
	mh_qfield q[] = {{.name = "hours", .type = MH_Q_F64}, {.name = "signal", .type = MH_Q_BOOL}};
	if (mh_query(c, q, qc ? 2 : 1) != 0)
		return -1;
	s->hours_present = q[0].present;
	s->hours = q[0].f;
	s->signal = qc && q[1].present && q[1].b;
	mh_qfields_free(q, qc ? 2 : 1);
	if (s->u.role == MH_ROLE_OWNER && mh_bases_check_owner(c, s->db, &s->u, s->mp, s->mpl) != 0)
		return -1;
	return mh_nul_500(c, s->mp, s->mpl) ? -1 : 0;
}

static int serie_debut(mh_ctx *c, serie *s)
{
	return serie_options(c, s, false);
}

static void serie_fin(mh_ctx *c, serie *s)
{
	if (s->have_user)
		mh_user_free(&s->u);
	if (s->db)
		mh_db_release(c->app->db, s->db);
}

/* f64::clamp (NaN reste NaN) */
static double clampf(double v, double lo, double hi)
{
	if (isnan(v))
		return v;
	return v < lo ? lo : v > hi ? hi : v;
}

/* f64::max (NaN ignoré) */
static double maxf(double a, double b)
{
	if (isnan(a))
		return b;
	if (isnan(b))
		return a;
	return a > b ? a : b;
}

/* { "mountpoint": mp, "bucket_s": bucket, "points": v } */
static void points(mh_ctx *c, const serie *s, double bucket, PGresult *r)
{
	json_t *v = mh_json_cell(c, r);
	if (!v)
		return;
	json_t *o = json_object();
	if (!o || json_object_set_new(o, "mountpoint", json_stringn(s->mp, s->mpl)) ||
	    json_object_set_new(o, "bucket_s", json_real(bucket)) || json_object_set_new(o, "points", v)) {
		json_decref(o);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		return;
	}
	mh_resp_json(c, 200, o);
}

enum { QC, RTK, HYBRID };

static void serie_generique(mh_ctx *c, int genre)
{
	serie s;
	if (serie_options(c, &s, genre == QC) != 0)
		goto out;
	if (s.signal) {
		/* Une seule base, après les contrôles ordinaires de visibilité. Une
		 * minute absente ne doit jamais être remplie par la précédente. */
		const char *param[] = {s.mp};
		static const unsigned types[] = {MH_OID_TEXT};
		points(c, &s, 60.0, mh_qt(s.db,
			"SELECT coalesce(json_agg(t ORDER BY t.at), '[]'::json) FROM ("
			"SELECT at, window_s, epochs, crc_errors, bands, pos_dev_m, latency_ms_avg "
			"FROM stream_qc WHERE mountpoint=$1 AND at > now()-interval '14 minutes' "
			"ORDER BY at DESC LIMIT 12) t",
			1, param, nullptr, types));
		goto out;
	}
	double hours = clampf(s.hours_present ? s.hours : 6.0, 0.1, 24.0 * 31.0);
	double bucket;
	if (genre == QC)
		bucket = hours <= 6.0 ? 10.0 : ceil(hours * 3600.0 / 720.0);
	else
		bucket = ceil(maxf(hours * 3600.0 / 720.0, 30.0));
	char secs[40], bs[40];
	mh_f64s(hours * 3600.0, secs);
	mh_f64s(bucket, bs);
	const char *v[3] = {s.mp, secs, bs};
	static const unsigned t[3] = {MH_OID_TEXT, MH_OID_FLOAT8, MH_OID_FLOAT8};
	PGresult *r = genre == QC    ? mh_qt(s.db, SQL_QC_SERIES, 3, v, nullptr, t)
		      : genre == RTK ? mh_qt(s.db, SQL_RTK_SERIES, 3, v, nullptr, t)
				     : mh_qt(s.db, SQL_HYBRID_SERIES, 3, v, nullptr, t);
	points(c, &s, bucket, r);
out:
	serie_fin(c, &s);
}

/* GET /api/v1/bases/{mp}/qc?hours */
void mh_h_bases_qc_series(mh_ctx *c)
{
	serie_generique(c, QC);
}

/* GET /api/v1/bases/{mp}/rtk?hours */
void mh_h_bases_rtk_series(mh_ctx *c)
{
	serie_generique(c, RTK);
}

/* GET /api/v1/bases/{mp}/hybrid?hours */
void mh_h_bases_hybrid_series(mh_ctx *c)
{
	serie_generique(c, HYBRID);
}

/* GET /api/v1/bases/{mp}/network?hours */
void mh_h_bases_network_series(mh_ctx *c)
{
	serie s;
	if (serie_debut(c, &s) != 0)
		goto out;
	double hours = clampf(s.hours_present ? s.hours : 24.0, 1.0, 24.0 * 31.0);
	char secs[40];
	mh_f64s(hours * 3600.0, secs);
	const char *v[2] = {s.mp, secs};
	static const unsigned t[2] = {MH_OID_TEXT, MH_OID_FLOAT8};
	mh_json_reply(c, mh_qt(s.db, SQL_NETWORK_SERIES, 2, v, nullptr, t));
out:
	serie_fin(c, &s);
}

/* GET /api/v1/bases/{mp}/sky?hours */
void mh_h_bases_sky(mh_ctx *c)
{
	serie s;
	json_t *o = nullptr, *at = nullptr, *sats = nullptr, *suite = nullptr;
	if (serie_debut(c, &s) != 0)
		goto out;
	double hours = clampf(s.hours_present ? s.hours : 6.0, 0.1, 24.0 * 31.0);
	const char *v1[1] = {s.mp};
	static const unsigned t1[1] = {MH_OID_TEXT};
	PGresult *r = mh_qt(s.db, SQL_SKY_LAST, 1, v1, nullptr, t1);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto out;
	}
	if (PQntuples(r) > 0) {
		char ts[64];
		if (mh_pg_ts_rfc3339(PQgetvalue(r, 0, 0), true, ts) != 0 ||
		    !(sats = mh_json_parse_serde(PQgetvalue(r, 0, 1), (size_t)PQgetlength(r, 0, 1))) ||
		    !(suite = mh_json_parse_serde(PQgetvalue(r, 0, 2), (size_t)PQgetlength(r, 0, 2)))) {
			PQclear(r);
			mh_api_error(c, MH_E_INTERNAL, nullptr, "instantané illisible", 0);
			goto out;
		}
		at = json_string(ts);
	} else {
		at = json_null();
		sats = json_array();
		suite = json_null();
	}
	PQclear(r);
	double bucket = ceil(maxf(hours * 3600.0 / 360.0, 60.0));
	char secs[40], bs[40];
	mh_f64s(hours * 3600.0, secs);
	mh_f64s(bucket, bs);
	const char *v[3] = {s.mp, secs, bs};
	static const unsigned t[3] = {MH_OID_TEXT, MH_OID_FLOAT8, MH_OID_FLOAT8};
	json_t *series = mh_json_cell(c, mh_qt(s.db, SQL_SKY_SERIES, 3, v, nullptr, t));
	if (!series)
		goto out;
	o = json_object();
	if (!o || json_object_set_new(o, "mountpoint", json_stringn(s.mp, s.mpl)) ||
	    json_object_set_new(o, "bucket_s", json_real(bucket)) || json_object_set_new(o, "at", at) ||
	    json_object_set_new(o, "sats", sats) || json_object_set_new(o, "suite", suite) ||
	    json_object_set_new(o, "series", series)) {
		at = sats = suite = nullptr;
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto out;
	}
	at = sats = suite = nullptr;
	mh_resp_json(c, 200, o);
	o = nullptr;
out:
	json_decref(o);
	json_decref(at);
	json_decref(sats);
	json_decref(suite);
	serie_fin(c, &s);
}

/* GET /api/v1/bases/{mp}/positions */
void mh_h_bases_positions(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t mpl;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp || (u.role == MH_ROLE_OWNER && mh_bases_check_owner(c, db, &u, mp, mpl) != 0) ||
	    mh_nul_500(c, mp, mpl))
		goto done;
	const char *v[1] = {mp};
	static const unsigned t[1] = {MH_OID_TEXT};
	mh_json_reply(c, mh_qt(db, SQL_POSITIONS, 1, v, nullptr, t));
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/monitoring */
void mh_h_bases_monitoring(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	char owner[32];
	mh_i64s(u.id, owner);
	const char *v[1] = {u.role == MH_ROLE_OWNER ? owner : nullptr};
	static const unsigned t[1] = {MH_OID_INT8};
	/* Score d'une base muette : null, avec son état (score_base.h, propre au hub C). */
	json_t *mv = mh_json_cell(c, mh_qt(db, SQL_MONITORING, 1, v, nullptr, t));
	if (mv)
		mh_score_repondre(c, db, mv, MH_SCORE_TABLEAU, nullptr);
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}
