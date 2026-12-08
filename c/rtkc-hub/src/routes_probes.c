/*
 * Rovers de contrôle (crates/hub/src/service_probe_api.rs : list, results, create, update,
 * remove) : réglages, dernier état et historique, saisie contrôlée comme le Rust.
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "castercfg.h"
#include "json.h"
#include "log.h"
#include "outils_routes.h"
#include "query.h"
#include "routes.h"
#include "sql_rust.h"
#include "text.h"

#include "mh_common.h"

#define MAX_ENABLED 16

/* service_probe::public_host */
static json_t *public_host(const mh_config *cfg)
{
	const char *h = nullptr;
	size_t hn = 0;
	if (cfg->public_caster_host) {
		h = cfg->public_caster_host;
		hn = strlen(h);
	} else if (cfg->public_url) {
		/* split("://").nth(1) : entre le premier « :// » et le suivant */
		const char *u = cfg->public_url, *p = strstr(u, "://");
		if (p) {
			const char *rest = p + 3, *q = strstr(rest, "://");
			size_t rn = q ? (size_t)(q - rest) : strlen(rest);
			if (rn && rest[0] == '[') {
				const char *e = memchr(rest + 1, ']', rn - 1);
				h = rest + 1;
				hn = e ? (size_t)(e - h) : rn - 1;
			} else {
				size_t k = 0;
				while (k < rn && rest[k] != '/' && rest[k] != ':')
					k++;
				h = rest;
				hn = k;
			}
		}
	}
	if (!h)
		return nullptr;
	size_t a, n;
	mh_trim_unicode(h, hn, &a, &n);
	return n ? json_stringn(h + a, n) : nullptr;
}

/* GET /api/v1/service-probes */
void mh_h_service_probe_api_list(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (!mh_staff(c, &u))
		goto done;
	json_t *probes = mh_json_cell(c, mh_q(db, SQL_SP_LIST, 0, nullptr, nullptr));
	if (!probes)
		goto done;
	const mh_config *cfg = &c->app->cfg;
	json_t *host = public_host(cfg), *port = json_null();
	if (host)
		port = json_integer(cfg->has_public_caster_port ? cfg->public_caster_port : cfg->caster_port);
	mh_resp_json(c, 200,
		     json_pack("{s:o, s:{s:o, s:o}, s:i}", "probes", probes, "public_caster", "host",
			       host ? host : json_null(), "port", port, "max_enabled", MAX_ENABLED));
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/service-probes/{id}/results */
void mh_h_service_probe_api_results(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_qfield q[2] = {{.name = "hours", .type = MH_Q_I32}, {.name = "limit", .type = MH_Q_I64}};
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	int64_t id;
	if (mh_path_id(c, "id", &id) != 0 || mh_query(c, q, 2) != 0 || !mh_staff(c, &u))
		goto done;
	char ids[32];
	mh_i64s(id, ids);
	const char *v1[1] = {ids};
	static const unsigned t1[1] = {MH_OID_INT8};
	PGresult *r = mh_qt(db, SQL_SP_KNOWN, 1, v1, nullptr, t1);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	bool known = PQntuples(r) > 0;
	PQclear(r);
	if (!known) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	int64_t hours = q[0].present ? q[0].i : 24, limit = q[1].present ? q[1].i : 500;
	hours = hours < 1 ? 1 : hours > 24 * 31 ? 24 * 31 : hours;
	limit = limit < 1 ? 1 : limit > 2000 ? 2000 : limit;
	char hs[32], ls[32];
	mh_i64s(hours, hs);
	mh_i64s(limit, ls);
	const char *v[3] = {ids, hs, ls};
	static const unsigned t[3] = {MH_OID_INT8, MH_OID_INT4, MH_OID_INT8};
	mh_json_reply(c, mh_qt(db, SQL_SP_RESULTS, 3, v, nullptr, t));
done:
	mh_user_free(&u);
out:
	mh_qfields_free(q, 2);
	mh_db_release(c->app->db, db);
}

/* check_name : lettres, chiffres, « _ » et « - », 40 octets au plus */
static bool check_name(mh_ctx *c, const char *s, size_t n)
{
	bool ok = n > 0 && n <= 40;
	for (size_t i = 0; ok && i < n; i++)
		ok = (s[i] >= 'a' && s[i] <= 'z') || (s[i] >= 'A' && s[i] <= 'Z') || (s[i] >= '0' && s[i] <= '9') ||
		     s[i] == '_' || s[i] == '-';
	if (!ok)
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
			     "nom : lettres, chiffres, « _ » et « - », 40 caractères au plus", 0);
	return ok;
}

static bool check_mountpoint(mh_ctx *c, const char *s, size_t n)
{
	if (mh_valid_mountpoint(s, n))
		return true;
	mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "point de montage invalide", 0);
	return false;
}

static bool in(double x, double lo, double hi)
{
	return x >= lo && x <= hi;
}

/* check_position */
static bool check_position(mh_ctx *c, const mh_field *lat, const mh_field *lon, const mh_field *alt)
{
	const char *m = nullptr;
	if (!lat->present && !lon->present) {
		if (alt->present)
			m = "altitude sans position : donner aussi la latitude et la longitude";
	} else if (lat->present && lon->present) {
		if (!(in(lat->d, -90.0, 90.0) && in(lon->d, -180.0, 180.0) &&
		      (!alt->present || in(alt->d, -1000.0, 10000.0))))
			m = "position invalide";
	} else {
		m = "position : latitude et longitude vont ensemble";
	}
	if (m)
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, m, 0);
	return !m;
}

static bool check_interval(mh_ctx *c, int64_t i)
{
	if (i >= 30 && i <= 3600)
		return true;
	mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "intervalle : de 30 à 3600 secondes", 0);
	return false;
}

/* check_capacity : 0, ou -1 et l'erreur écrite */
static int check_capacity(mh_ctx *c, mh_db *db, const char *except)
{
	const char *v[1] = {except};
	static const unsigned t[1] = {MH_OID_INT8};
	PGresult *r = mh_qt(db, SQL_SP_CAPACITY, 1, v, nullptr, t);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		mh_db_error(c, r);
		PQclear(r);
		return -1;
	}
	int64_t n = mh_db_i64(r, 0, 0);
	PQclear(r);
	if (n >= MAX_ENABLED) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "16 rovers de contrôle actifs au plus", 0);
		return -1;
	}
	return 0;
}

static const char *b2s(bool b)
{
	return b ? "true" : "false";
}

/* POST /api/v1/service-probes */
void mh_h_service_probe_api_create(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[8] = {{.name = "name", .type = MH_T_STR},       {.name = "mountpoint", .type = MH_T_STR},
			 {.name = "lat", .type = MH_T_OPT_F64},     {.name = "lon", .type = MH_T_OPT_F64},
			 {.name = "alt", .type = MH_T_OPT_F64},     {.name = "via_public", .type = MH_T_OPT_BOOL},
			 {.name = "enabled", .type = MH_T_OPT_BOOL}, {.name = "interval_s", .type = MH_T_OPT_I32}};
	char *name = nullptr, *mp = nullptr;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_body(c, "NewProbe", f, 8) != 0 || !mh_require(c, &u, MH_ROLE_OPERATOR))
		goto done;
	size_t na, nn, ma, mn;
	mh_trim_unicode(f[0].s, f[0].len, &na, &nn);
	mh_trim_unicode(f[1].s, f[1].len, &ma, &mn);
	if (!check_name(c, f[0].s + na, nn) || !check_mountpoint(c, f[1].s + ma, mn) ||
	    !check_position(c, &f[2], &f[3], &f[4]))
		goto done;
	int64_t interval = f[7].present ? f[7].i : 60;
	if (!check_interval(c, interval))
		goto done;
	bool enabled = f[6].present ? f[6].b : true;
	if (enabled && check_capacity(c, db, nullptr) != 0)
		goto done;
	name = strndup(f[0].s + na, nn);
	mp = strndup(f[1].s + ma, mn);
	if (!name || !mp || memchr(mp, 0, mn)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "texte illisible", 0);
		goto done;
	}
	char la[40], lo[40], al[40], is[32];
	if (f[2].present)
		mh_f64s(f[2].d, la);
	if (f[3].present)
		mh_f64s(f[3].d, lo);
	mh_f64s(f[4].present ? f[4].d : 100.0, al);
	mh_i64s(interval, is);
	const char *v[8] = {name,
			    mp,
			    f[2].present ? la : nullptr,
			    f[3].present ? lo : nullptr,
			    f[2].present ? al : nullptr,
			    b2s(f[5].present ? f[5].b : true),
			    b2s(enabled),
			    is};
	static const unsigned t[8] = {MH_OID_TEXT,   MH_OID_TEXT, MH_OID_FLOAT8, MH_OID_FLOAT8,
				      MH_OID_FLOAT8, MH_OID_BOOL, MH_OID_BOOL,   MH_OID_INT4};
	PGresult *r = mh_qt(db, SQL_SP_INSERT, 8, v, nullptr, t);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		/* service_probe_api::unique : nom déjà pris → 409, sinon erreur interne */
		const char *st = r ? PQresultErrorField(r, PG_DIAG_SQLSTATE) : nullptr;
		if (st && !strcmp(st, "23505"))
			mh_api_error(c, MH_E_CONFLICT, nullptr, "un rover de contrôle porte déjà ce nom", 0);
		else
			mh_api_error(c, MH_E_INTERNAL, nullptr, r ? PQresultErrorMessage(r) : "base injoignable", 0);
		PQclear(r);
		goto done;
	}
	int64_t id = mh_db_i64(r, 0, 0);
	PQclear(r);
	mh_resp_json(c, 200, json_pack("{s:I, s:s}", "id", (json_int_t)id, "name", name));
done:
	mh_user_free(&u);
out:
	free(name);
	free(mp);
	mh_fields_free(f, 8);
	mh_db_release(c->app->db, db);
}

/* close_alert : alerte « service:probe:<nom> » résolue, alert_open remis à faux (erreurs ignorées) */
static void close_alert(mh_db *db, const char *ids, const char *name)
{
	mh_buf k;
	mh_buf_init(&k, 0);
	mh_buf_putf(&k, "service:probe:%s", name);
	if (!mh_buf_failed(&k))
		(void)!mh_alert_resolve(db, k.data);
	mh_buf_free(&k);
	const char *v[1] = {ids};
	static const unsigned t[1] = {MH_OID_INT8};
	PQclear(mh_qt(db, SQL_SP_ALERT_CLOSED, 1, v, nullptr, t));
}

/* PATCH /api/v1/service-probes/{id} */
void mh_h_service_probe_api_update(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[8] = {{.name = "mountpoint", .type = MH_T_OPT_STR},
			 {.name = "lat", .type = MH_T_OPT_F64},
			 {.name = "lon", .type = MH_T_OPT_F64},
			 {.name = "alt", .type = MH_T_OPT_F64},
			 {.name = "clear_position", .type = MH_T_BOOL, .dflt = true},
			 {.name = "via_public", .type = MH_T_OPT_BOOL},
			 {.name = "enabled", .type = MH_T_OPT_BOOL},
			 {.name = "interval_s", .type = MH_T_OPT_I32}};
	char *mp = nullptr;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	int64_t id;
	if (mh_path_id(c, "id", &id) != 0 || mh_body(c, "ProbePatch", f, 8) != 0 ||
	    !mh_require(c, &u, MH_ROLE_OPERATOR))
		goto done;
	size_t ma = 0, mn = 0;
	if (f[0].present) {
		mh_trim_unicode(f[0].s, f[0].len, &ma, &mn);
		if (!check_mountpoint(c, f[0].s + ma, mn))
			goto done;
	}
	bool clear = f[4].present && f[4].b;
	if (clear && (f[1].present || f[2].present || f[3].present)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "clear_position ne se combine pas avec une position", 0);
		goto done;
	}
	if (f[1].present || f[2].present) {
		if (!check_position(c, &f[1], &f[2], &f[3]))
			goto done;
	} else if (f[3].present && !in(f[3].d, -1000.0, 10000.0)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "altitude invalide", 0);
		goto done;
	}
	if (f[7].present && !check_interval(c, f[7].i))
		goto done;
	char ids[32];
	mh_i64s(id, ids);
	if (f[6].present && f[6].b && check_capacity(c, db, ids) != 0)
		goto done;
	if (f[0].present && (!(mp = strndup(f[0].s + ma, mn)) || memchr(mp, 0, mn))) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "texte illisible", 0);
		goto done;
	}
	char la[40], lo[40], al[40], is[32];
	if (f[1].present)
		mh_f64s(f[1].d, la);
	if (f[2].present)
		mh_f64s(f[2].d, lo);
	if (f[3].present)
		mh_f64s(f[3].d, al);
	if (f[7].present)
		mh_i64s(f[7].i, is);
	const char *v[9] = {ids,
			    mp,
			    f[1].present ? la : nullptr,
			    f[2].present ? lo : nullptr,
			    f[3].present ? al : nullptr,
			    b2s(clear),
			    f[5].present ? b2s(f[5].b) : nullptr,
			    f[6].present ? b2s(f[6].b) : nullptr,
			    f[7].present ? is : nullptr};
	static const unsigned t[9] = {MH_OID_INT8,   MH_OID_TEXT, MH_OID_FLOAT8, MH_OID_FLOAT8, MH_OID_FLOAT8,
				      MH_OID_BOOL,   MH_OID_BOOL, MH_OID_BOOL,   MH_OID_INT4};
	PGresult *r = mh_qt(db, SQL_SP_PATCH, 9, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	if (PQntuples(r) == 0) {
		PQclear(r);
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	char *name = strdup(PQgetvalue(r, 0, 0));
	PQclear(r);
	if (!name) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	if (f[6].present && !f[6].b)
		close_alert(db, ids, name);
	mh_resp_json(c, 200, json_pack("{s:I, s:s}", "id", (json_int_t)id, "name", name));
	free(name);
done:
	mh_user_free(&u);
out:
	free(mp);
	mh_fields_free(f, 8);
	mh_db_release(c->app->db, db);
}

/* DELETE /api/v1/service-probes/{id} */
void mh_h_service_probe_api_remove(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	int64_t id;
	if (mh_path_id(c, "id", &id) != 0 || !mh_require(c, &u, MH_ROLE_OPERATOR))
		goto done;
	char ids[32];
	mh_i64s(id, ids);
	const char *v[1] = {ids};
	static const unsigned t[1] = {MH_OID_INT8};
	PGresult *r = mh_qt(db, SQL_SP_DELETE, 1, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	if (PQntuples(r) == 0) {
		PQclear(r);
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	char *name = strdup(PQgetvalue(r, 0, 0));
	PQclear(r);
	if (name)
		close_alert(db, ids, name);
	free(name);
	mh_resp_json(c, 200, json_pack("{s:I, s:b}", "id", (json_int_t)id, "deleted", 1));
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}
