/*
 * Rapports d'erreur (crates/hub/src/api/reports.rs, document 15) : réception (station, appareil
 * ou anonyme, quota par heure), groupes, export expurgé, suivi par empreinte. Expurgation et
 * empreinte : reports.c (comparées à l'oracle).
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <openssl/evp.h>

#include "json.h"
#include "log.h"
#include "outils_routes.h"
#include "query.h"
#include "quotas.h"
#include "reports.h"
#include "routes.h"
#include "routes_bases.h"
#include "routes_upd.h"
#include "rover_devices.h"
#include "sql_rust.h"
#include "station.h"
#include "text.h"

#include "mh_common.h"

#define ANON_PER_HOUR 10.0
#define AUTH_PER_HOUR 120.0
#define MH_OID_UUID 2950u

static double mono(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static void hex6(const char *s, size_t n, size_t bytes, char *out)
{
	unsigned char d[32];
	unsigned int dl = 32;
	if (EVP_Digest(n ? s : "", n, d, &dl, EVP_sha256(), nullptr) != 1)
		memset(d, 0, sizeof d);
	for (size_t i = 0; i < bytes; i++)
		snprintf(out + 2 * i, 3, "%02x", d[i]);
}

/* POST /api/v1/reports : jeton de station (st1), d'appareil (rv1), ou aucun. */
void mh_h_reports_post(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_station s = {0};
	mh_device d;
	mh_field f[10] = {{.name = "report_id", .type = MH_T_OPT_UUID, .dflt = true},
			  {.name = "software", .type = MH_T_STR},
			  {.name = "version", .type = MH_T_STR, .dflt = true},
			  {.name = "platform", .type = MH_T_STR, .dflt = true},
			  {.name = "level", .type = MH_T_STR},
			  {.name = "code", .type = MH_T_STR, .dflt = true},
			  {.name = "message", .type = MH_T_STR},
			  {.name = "context", .type = MH_T_OPT_VALUE, .dflt = true},
			  {.name = "occurred_at_utc", .type = MH_T_OPT_STR, .dflt = true},
			  {.name = "origin", .type = MH_T_OPT_STR, .dflt = true}};
	bool parsed = false, station = false;
	mh_buf reporter, err, sw, ver, pf, code, msg, ctxs;
	mh_buf_init(&reporter, 0);
	mh_buf_init(&err, 0);
	mh_buf_init(&sw, 0);
	mh_buf_init(&ver, 0);
	mh_buf_init(&pf, 0);
	mh_buf_init(&code, 0);
	mh_buf_init(&msg, 0);
	mh_buf_init(&ctxs, 0);
	json_t *ctx = nullptr;
	/* en-tête Authorization (to_str), « Bearer » puis trim */
	const mh_slice *ah = mh_header_str(c, "authorization");
	const char *tok = "";
	size_t tl = 0;
	if (ah && ah->n >= 7 && !memcmp(ah->p, "Bearer ", 7)) {
		size_t a, l;
		mh_trim_unicode(ah->p + 7, ah->n - 7, &a, &l);
		tok = ah->p + 7 + a;
		tl = l;
	}
	const char *origin;
	double per_hour;
	if (tl >= 4 && !memcmp(tok, "st1.", 4)) {
		if (mh_station_auth(c, db, &s) != 0)
			goto out;
		station = true;
		origin = "station";
		mh_buf_puts(&reporter, s.mountpoint);
		per_hour = AUTH_PER_HOUR;
	} else if (tl >= 4 && !memcmp(tok, "rv1.", 4)) {
		int dr = mh_device_auth(c, db, &d);
		if (dr == 0)
			mh_station_error(c, 401, "token_missing", "jeton absent", -1);
		if (dr != 1)
			goto out;
		origin = "rover";
		mh_buf_putf(&reporter, "device:%s", d.id);
		per_hour = AUTH_PER_HOUR;
	} else if (ah && ah->n > 0) {
		mh_station_error(c, 401, "token_format",
				 "jeton de station (st1) ou d'appareil (rv1) attendu, ou aucun en-tête", -1);
		goto out;
	} else {
		/* ip_tag : jamais l'adresse elle-même, une empreinte courte */
		char ip[64], h[13];
		mh_client_ip_text(c, ip);
		hex6(ip, strlen(ip), 6, h);
		mh_buf_putf(&reporter, "anon:%s", h);
		origin = "anonymous";
		per_hour = ANON_PER_HOUR;
	}
	mh_buf key;
	mh_buf_init(&key, 0);
	mh_buf_puts(&key, "rep:");
	mh_buf_put(&key, reporter.data ? reporter.data : "", reporter.len);
	uint64_t wait = mh_buf_failed(&key) ? 0 : mh_limiter_check_per_hour(mh_limiter(), key.data, per_hour, mono());
	mh_buf_free(&key);
	if (wait) {
		char m[96];
		snprintf(m, sizeof m, "%g rapports par heure au plus", per_hour);
		mh_station_error(c, 429, "quota_exceeded", m, (long)wait);
		goto out;
	}
	if (c->body_len > 32 * 1024) {
		mh_station_error(c, 413, "too_large", "rapport de 32 Kio au plus", -1);
		goto out;
	}
	if (mh_serde_struct_plain(c->body, c->body_len, "ReportBody", f, 10, true, &err) != 0) {
		mh_buf m;
		mh_buf_init(&m, 0);
		mh_buf_puts(&m, "rapport invalide : ");
		mh_buf_put(&m, err.data ? err.data : "", err.len);
		mh_station_error(c, 400, "invalid_body", mh_buf_failed(&m) ? "rapport invalide" : m.data, -1);
		mh_buf_free(&m);
		goto out;
	}
	parsed = true;
	const char *level;
	if (f[4].len == 5 && !memcmp(f[4].s, "error", 5))
		level = "error";
	else if (f[4].len == 7 && !memcmp(f[4].s, "warning", 7))
		level = "warning";
	else {
		mh_station_error(c, 422, "invalid_level", "level : error ou warning", -1);
		goto out;
	}
	size_t a1, l1, a2, l2;
	mh_trim_unicode(f[1].s, f[1].len, &a1, &l1);
	mh_trim_unicode(f[6].s, f[6].len, &a2, &l2);
	if (l1 == 0 || l2 == 0) {
		mh_station_error(c, 422, "invalid_body", "software et message obligatoires", -1);
		goto out;
	}
	if (!strcmp(origin, "anonymous"))
		origin = f[9].present && f[9].len == 5 && !memcmp(f[9].s, "rover", 5) ? "rover" : "app";
	ctx = f[7].present ? json_incref(f[7].j) : json_object();
	if (!ctx || mh_json_dump(ctx, &ctxs) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto out;
	}
	if (ctxs.len > MH_REPORT_MAX_CONTEXT) {
		mh_station_error(c, 422, "context_too_large", "contexte de 8192 octets au plus", -1);
		goto out;
	}
	json_t *context = mh_report_scrub_context(ctx, 0);
	if (!context) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto out;
	}
	int64_t ts;
	int32_t tn;
	if (f[8].present && json_is_object(context) && mh_rfc3339(f[8].s, f[8].len, &ts, &tn))
		json_object_set_new(context, "occurred_at_utc", json_stringn(f[8].s, f[8].len));
	mh_report_short(f[1].s, f[1].len, 64, &sw);
	if (f[2].present)
		mh_report_short(f[2].s, f[2].len, 64, &ver);
	if (f[3].present)
		mh_report_short(f[3].s, f[3].len, 64, &pf);
	if (f[5].present)
		mh_report_short(f[5].s, f[5].len, 128, &code);
	mh_report_short(f[6].s, f[6].len, MH_REPORT_MAX_MESSAGE, &msg);
	mh_buf_puts(&sw, "");
	mh_buf_puts(&ver, "");
	mh_buf_puts(&pf, "");
	mh_buf_puts(&code, "");
	mh_buf_puts(&msg, "");
	mh_buf_reset(&ctxs);
	int dr = mh_json_dump(context, &ctxs);
	json_decref(context);
	if (dr != 0 || mh_buf_failed(&sw) || mh_buf_failed(&ver) || mh_buf_failed(&pf) || mh_buf_failed(&code) ||
	    mh_buf_failed(&msg) || mh_buf_failed(&reporter)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto out;
	}
	if (memchr(sw.data, 0, sw.len) || memchr(ver.data, 0, ver.len) || memchr(pf.data, 0, pf.len) ||
	    memchr(code.data, 0, code.len) || memchr(msg.data, 0, msg.len) || memchr(reporter.data, 0, reporter.len)) {
		mh_station_unavailable(c, nullptr);
		goto out;
	}
	char fp[25];
	mh_report_fingerprint(origin, sw.data, code.data, msg.data, fp);
	const char *v[11] = {origin, reporter.data, sw.data, ver.data, pf.data, level, code.data, msg.data, ctxs.data, fp,
			     f[0].present ? f[0].s : nullptr};
	static const unsigned t[11] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT,  MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT,
				       MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB, MH_OID_TEXT, MH_OID_UUID};
	PGresult *r = mh_qt(db, SQL_REP_RECORD, 11, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		goto out;
	}
	PQclear(r);
	mh_station_reply(c, 202, json_pack("{s:b, s:s}", "accepted", 1, "fingerprint", fp));
out:
	if (station)
		mh_station_free(&s);
	if (parsed)
		mh_fields_free(f, 10);
	json_decref(ctx);
	mh_buf_free(&reporter);
	mh_buf_free(&err);
	mh_buf_free(&sw);
	mh_buf_free(&ver);
	mh_buf_free(&pf);
	mh_buf_free(&code);
	mh_buf_free(&msg);
	mh_buf_free(&ctxs);
	mh_db_release(c->app->db, db);
}

/* Tableau texte de PostgreSQL (« {a,"b c",NULL} ») en tableau JSON de chaînes (NULL : null). */
static json_t *pg_array(const char *s)
{
	json_t *a = json_array();
	if (!a || *s != '{')
		return a;
	s++;
	mh_buf e;
	mh_buf_init(&e, 0);
	while (a && *s && *s != '}') {
		mh_buf_reset(&e);
		bool quoted = *s == '"';
		if (quoted) {
			s++;
			while (*s && *s != '"') {
				if (*s == '\\' && s[1])
					s++;
				mh_buf_putc(&e, *s++);
			}
			if (*s == '"')
				s++;
		} else {
			while (*s && *s != ',' && *s != '}')
				mh_buf_putc(&e, *s++);
		}
		json_t *x = !quoted && e.len == 4 && !memcmp(e.data, "NULL", 4) ? json_null()
										  : json_stringn(e.data ? e.data : "", e.len);
		if (!x || mh_buf_failed(&e) || json_array_append_new(a, x) != 0) {
			json_decref(a);
			a = nullptr;
		}
		if (*s == ',')
			s++;
	}
	mh_buf_free(&e);
	return a;
}

/* Groupes de rapports ; nullptr et l'erreur écrite. */
static json_t *groups(mh_ctx *c, mh_db *db, const mh_qfield *q, int samples)
{
	int64_t since = q[2].present ? q[2].i : 168;
	since = since < 1 ? 1 : since > 24 * 90 ? 24 * 90 : since;
	char ss[32], sm[32];
	mh_i64s(since, ss);
	snprintf(sm, sizeof sm, "%d", samples);
	const char *v[4] = {ss, q[1].present ? q[1].s : nullptr, q[0].present ? q[0].s : nullptr, sm};
	static const unsigned t[4] = {MH_OID_INT4, MH_OID_TEXT, MH_OID_TEXT, MH_OID_INT4};
	if ((q[1].present && memchr(q[1].s, 0, q[1].len)) || (q[0].present && memchr(q[0].s, 0, q[0].len))) {
		mh_station_unavailable(c, nullptr);
		return nullptr;
	}
	PGresult *r = mh_qt(db, SQL_REP_GROUPS, 4, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		return nullptr;
	}
	json_t *a = json_array();
	for (int i = 0; a && i < PQntuples(r); i++) {
		json_t *ctxs = json_array();
		int kc = mh_upd_col(r, "contexts");
		if (ctxs && !PQgetisnull(r, i, kc)) {
			json_t *raw = pg_array(PQgetvalue(r, i, kc));
			size_t k;
			json_t *x;
			json_array_foreach(raw, k, x)
			{
				json_t *val = json_is_string(x) ? mh_json_parse_serde(json_string_value(x), json_string_length(x))
								: json_null();
				if (!val || json_array_append_new(ctxs, val) != 0) {
					json_decref(ctxs);
					ctxs = nullptr;
					break;
				}
			}
			json_decref(raw);
		}
#define T(n) mh_upd_text(r, i, mh_upd_col(r, n))
#define I(n) mh_upd_i64(r, i, mh_upd_col(r, n))
		json_t *g = ctxs ? json_pack("{s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o}",
					     "fingerprint", T("fingerprint"), "origin", T("origin"), "software",
					     T("software"), "code", T("code"), "level", T("level"), "count", I("total"),
					     "reporters", I("reporters"), "reporter_list",
					     pg_array(PQgetvalue(r, i, mh_upd_col(r, "reporter_list"))), "versions",
					     pg_array(PQgetvalue(r, i, mh_upd_col(r, "versions"))), "first_at_utc",
					     mh_utc3_cell(r, i, mh_upd_col(r, "first_at")), "last_at_utc",
					     mh_utc3_cell(r, i, mh_upd_col(r, "last_at")), "status", T("status"), "note",
					     T("note"), "message", T("message"), "contexts", ctxs)
				 : nullptr;
#undef T
#undef I
		if (!g || json_array_append_new(a, g) != 0) {
			json_decref(a);
			a = nullptr;
		}
	}
	PQclear(r);
	if (!a)
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
	return a;
}

/* AuthUser, SQ<ListQuery>, require(Operator) au format des stations. */
static mh_db *list_begin(mh_ctx *c, mh_user *u, mh_qfield *q)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return nullptr;
	if (mh_auth_user(c, db, u) != 0) {
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	if (mh_squery(c, q, 3) != 0)
		goto fail;
	if (u->role != MH_ROLE_OPERATOR && u->role != MH_ROLE_ADMIN) {
		mh_station_error(c, 403, "forbidden", "réservé aux opérateurs", -1);
		goto fail;
	}
	return db;
fail:
	mh_user_free(u);
	mh_db_release(c->app->db, db);
	return nullptr;
}

/* GET /api/v1/reports (opérateur) */
void mh_h_reports_list(mh_ctx *c)
{
	mh_user u;
	mh_qfield q[3] = {{.name = "status", .type = MH_Q_STR}, {.name = "origin", .type = MH_Q_STR},
			  {.name = "since_h", .type = MH_Q_I64}};
	mh_db *db = list_begin(c, &u, q);
	if (db) {
		json_t *g = groups(c, db, q, 3);
		if (g)
			mh_station_reply(c, 200, json_pack("{s:I, s:o}", "since_h", (json_int_t)(q[2].present ? q[2].i : 168),
							   "groups", g));
		mh_user_free(&u);
		mh_db_release(c->app->db, db);
	}
	mh_qfields_free(q, 3);
}

/* GET /api/v1/reports/export (opérateur) : identifiants d'appareils remplacés par une empreinte. */
void mh_h_reports_export(mh_ctx *c)
{
	mh_user u;
	mh_qfield q[3] = {{.name = "status", .type = MH_Q_STR}, {.name = "origin", .type = MH_Q_STR},
			  {.name = "since_h", .type = MH_Q_I64}};
	mh_db *db = list_begin(c, &u, q);
	if (!db) {
		mh_qfields_free(q, 3);
		return;
	}
	json_t *g = groups(c, db, q, 5);
	if (!g)
		goto out;
	size_t i;
	json_t *x;
	json_array_foreach(g, i, x)
	{
		json_t *l = json_object_get(x, "reporter_list");
		size_t k;
		json_t *e;
		json_array_foreach(l, k, e)
		{
			const char *sv = json_string_value(e);
			if (sv && !strncmp(sv, "device:", 7)) {
				char h[9], nv[24];
				hex6(sv + 7, json_string_length(e) - 7, 4, h);
				snprintf(nv, sizeof nv, "device:%s", h);
				json_array_set_new(l, k, json_string(nv));
			}
		}
	}
	PGresult *r = mh_q(db, SQL_REP_INSTANCE, 0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		json_decref(g);
		mh_station_unavailable(c, r);
		goto out;
	}
	json_t *inst = PQntuples(r) ? mh_upd_text(r, 0, 0) : json_null();
	PQclear(r);
	mh_station_reply(c, 200,
			 json_pack("{s:s, s:i, s:o, s:s, s:o, s:I, s:s, s:o}", "kind", "rtkc-hub-error-reports", "format", 1,
				   "generated_at_utc", mh_utc_now_json(), "hub_version", c->app->version, "hub_instance_id",
				   inst, "since_h", (json_int_t)(q[2].present ? q[2].i : 168), "note",
				   "textes expurgés (jetons, mots de passe, phrases NMEA, adresses publiques) ; aucun identifiant d'appareil en clair",
				   "groups", g));
out:
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
	mh_qfields_free(q, 3);
}

/* PATCH /api/v1/reports/{fingerprint} (opérateur) */
void mh_h_reports_set_status(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[2] = {{.name = "status", .type = MH_T_STR}, {.name = "note", .type = MH_T_STR, .dflt = true}};
	bool parsed = false;
	mh_buf err, note;
	mh_buf_init(&err, 0);
	mh_buf_init(&note, 0);
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t fl;
	const char *fp = mh_bases_path(c, "fingerprint", &fl);
	if (!fp)
		goto done;
	if (u.role != MH_ROLE_OPERATOR && u.role != MH_ROLE_ADMIN) {
		mh_station_error(c, 403, "forbidden", "réservé aux opérateurs", -1);
		goto done;
	}
	if (mh_serde_struct_plain(c->body, c->body_len, "StatusBody", f, 2, false, &err) != 0) {
		mh_station_error(c, 400, "invalid_body", "{\"status\", \"note\"} attendus", -1);
		goto done;
	}
	parsed = true;
	const char *st = f[0].s;
	if (strcmp(st, "open") && strcmp(st, "acknowledged") && strcmp(st, "fixed") && strcmp(st, "ignored")) {
		mh_station_error(c, 422, "invalid_status", "open, acknowledged, fixed ou ignored", -1);
		goto done;
	}
	if (f[1].present)
		mh_report_short(f[1].s, f[1].len, 500, &note);
	mh_buf_puts(&note, "");
	if (mh_buf_failed(&note) || memchr(fp, 0, fl) || memchr(note.data, 0, note.len)) {
		mh_station_unavailable(c, nullptr);
		goto done;
	}
	char by[32];
	mh_i64s(u.id, by);
	const char *v[4] = {fp, st, note.data, by};
	static const unsigned t[4] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_INT8};
	PGresult *r = mh_qt(db, SQL_REP_STATUS, 4, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		goto done;
	}
	bool none = !strcmp(PQcmdTuples(r), "0");
	PQclear(r);
	if (none) {
		mh_station_error(c, 404, "report_unknown", "empreinte inconnue", -1);
		goto done;
	}
	mh_station_reply(c, 200, json_pack("{s:s%, s:s}", "fingerprint", fp, fl, "status", st));
done:
	mh_user_free(&u);
out:
	if (parsed)
		mh_fields_free(f, 2);
	mh_buf_free(&err);
	mh_buf_free(&note);
	mh_db_release(c->app->db, db);
}
