/*
 * Étape 2 (suite) : routes publiques des bases (api/bases.rs : register, telemetry). Quota par
 * adresse compté avant tout travail coûteux (public_quota), jeton de télémétrie en argon2.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "castercfg.h"
#include "json.h"
#include "log.h"
#include "outils_routes.h"
#include "quotas.h"
#include "sql_rust.h"
#include "text.h"

#include "mh_common.h"

/* public_quota : vrai si permis, sinon 429 écrit. */
static bool public_quota(mh_ctx *c, const char *what, double cap, bool per_hour)
{
	char ip[64], key[128];
	mh_client_ip_text(c, ip);
	snprintf(key, sizeof key, "%s:%s", what, ip);
	double now = mh_now_s();
	uint64_t w = per_hour ? mh_limiter_check_per_hour(mh_limiter(), key, cap, now)
			      : mh_limiter_check(mh_limiter(), key, cap, now);
	if (w == 0)
		return true;
	mh_api_error(c, MH_E_TOO_MANY, nullptr, nullptr, (long)w);
	return false;
}

/* short_text : au plus `max` caractères, aucun caractère de contrôle (char::is_control). */
static bool short_text(const mh_field *f, size_t max)
{
	if (!f->present)
		return true;
	const unsigned char *s = (const unsigned char *)f->s;
	size_t n = f->len, count = 0;
	for (size_t i = 0; i < n;) {
		unsigned cp = s[i];
		size_t k = cp < 0x80 ? 1 : cp < 0xe0 ? 2 : cp < 0xf0 ? 3 : 4;
		if (k == 2)
			cp = (cp & 0x1fu) << 6 | (s[i + 1] & 0x3fu);
		if (cp < 0x20 || (cp >= 0x7f && cp <= 0x9f))
			return false;
		i += k;
		count++;
	}
	return count <= max;
}

enum { F_MP, F_ID, F_LAT, F_LON, F_COUNTRY, F_CONTACT, F_RECEIVER, F_ANTENNA, F_N };

static json_t *opt_str(const mh_field *f)
{
	return f->present ? json_stringn(f->s, f->len) : json_null();
}

/* POST /api/v1/register */
void mh_h_bases_register(mh_ctx *c)
{
	mh_field f[F_N] = {{.name = "mountpoint", .type = MH_T_STR}, {.name = "identifier", .type = MH_T_OPT_STR},
			   {.name = "lat", .type = MH_T_F64},	     {.name = "lon", .type = MH_T_F64},
			   {.name = "country", .type = MH_T_OPT_STR},  {.name = "contact", .type = MH_T_OPT_STR},
			   {.name = "receiver", .type = MH_T_OPT_STR}, {.name = "antenna", .type = MH_T_OPT_STR}};
	mh_db *db = nullptr;
	mh_buf rec;
	mh_buf_init(&rec, 0);
	char pw[17] = "", tok[33] = "", phc[MH_PHC_MAX] = "";
	if (mh_body(c, "Register", f, F_N) != 0)
		return;
	if (!public_quota(c, "reg", 10.0, true))
		goto out;
	double lat = f[F_LAT].d, lon = f[F_LON].d;
	if (!mh_valid_mountpoint(f[F_MP].s, f[F_MP].len) || !(lat >= -90.0 && lat <= 90.0) ||
	    !(lon >= -180.0 && lon <= 180.0)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "mountpoint ou position invalide", 0);
		goto out;
	}
	if (!short_text(&f[F_ID], 100) || !short_text(&f[F_COUNTRY], 8) || !short_text(&f[F_CONTACT], 200) ||
	    !short_text(&f[F_RECEIVER], 100) || !short_text(&f[F_ANTENNA], 100)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
			     "champ trop long ou illisible (identifiant, pays, contact, récepteur, antenne)", 0);
		goto out;
	}
	if (!(db = mh_db_or_500(c)))
		goto out;
	PGresult *r = mh_q(db, SQL_REGISTER_PENDING, 0, nullptr, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		mh_db_error(c, r);
		PQclear(r);
		goto out;
	}
	int64_t pending = mh_db_i64(r, 0, 0);
	PQclear(r);
	if (pending >= 20) {
		mh_api_error(c, MH_E_CONFLICT, nullptr, "trop d'inscriptions en attente, réessayer plus tard", 0);
		goto out;
	}
	const char *mp = f[F_MP].s;
	const char *v1[1] = {mp};
	static const unsigned t1[1] = {MH_OID_TEXT};
	r = mh_qt(db, SQL_TAKEN_BASE, 1, v1, nullptr, t1);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		mh_db_error(c, r);
		PQclear(r);
		goto out;
	}
	bool taken = mh_db_bool(r, 0, 0);
	PQclear(r);
	if (!taken) {
		r = mh_q(db, SQL_HUB_MOUNTPOINTS, 0, nullptr, nullptr);
		if (!mh_db_ok(r) || PQntuples(r) != 1) {
			mh_db_error(c, r);
			PQclear(r);
			goto out;
		}
		for (int k = 0; k < 3 && !taken; k++) {
			if (PQgetisnull(r, 0, k))
				continue;
			const char *h = PQgetvalue(r, 0, k);
			size_t a, l;
			mh_trim_unicode(h, strlen(h), &a, &l);
			taken = l == f[F_MP].len && !memcmp(h + a, mp, l);
		}
		PQclear(r);
	}
	if (taken) {
		mh_api_error(c, MH_E_CONFLICT, nullptr, "ce mountpoint est déjà pris", 0);
		goto out;
	}
	if (mh_random_token(pw, 16) != 0 || mh_random_token(tok, 32) != 0 || mh_password_hash(tok, 32, phc) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "aléa", 0);
		goto out;
	}
	json_t *rj = json_pack("{s:o,s:o,s:o}", "declared_receiver", opt_str(&f[F_RECEIVER]), "declared_antenna",
			       opt_str(&f[F_ANTENNA]), "contact", opt_str(&f[F_CONTACT]));
	if (!rj || mh_json_dump(rj, &rec) != 0 || mh_buf_failed(&rec)) {
		json_decref(rj);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto out;
	}
	json_decref(rj);
	char las[40], los[40];
	mh_f64s(lat, las);
	mh_f64s(lon, los);
	const char *ident = f[F_ID].present ? f[F_ID].s : mp;
	const char *country = f[F_COUNTRY].present ? f[F_COUNTRY].s : "FRA";
	if (mh_nul_500(c, ident, f[F_ID].present ? f[F_ID].len : 0) ||
	    mh_nul_500(c, country, f[F_COUNTRY].present ? f[F_COUNTRY].len : 0))
		goto out;
	const char *v[8] = {mp, ident, country, las, los, pw, phc, rec.data};
	static const unsigned t[8] = {MH_OID_TEXT,   MH_OID_TEXT, MH_OID_TEXT, MH_OID_FLOAT8,
				      MH_OID_FLOAT8, MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
	r = mh_qt(db, SQL_REGISTER_INSERT, 8, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto out;
	}
	PQclear(r);
	char err[512];
	if (mh_caster_sync(db, &c->app->cfg, err, sizeof err) < 0)
		mh_info("configuration du caster après inscription : %s", err);
	char key[160];
	snprintf(key, sizeof key, "base:register:%s", mp);
	(void)!mh_alert_raise_mp(db, key, "warning", "inscription", mp, "nouvelle base en validation");
	mh_resp_json(c, 200,
		     json_pack("{s:s,s:s,s:{s:s,s:s,s:i},s:s,s:s}", "mountpoint", mp, "state", "validation", "ntrip",
			       "user", mp, "password", pw, "port", (int)c->app->cfg.caster_port, "api_token", tok, "note",
			       "mot de passe et jeton affichés une seule fois"));
out:
	mh_wipe(pw, sizeof pw);
	mh_wipe(tok, sizeof tok);
	mh_buf_free(&rec);
	mh_fields_free(f, F_N);
	if (db)
		mh_db_release(c->app->db, db);
}

/* POST /api/v1/ingest/telemetry (Authorization: Bearer <mountpoint>:<jeton>) */
void mh_h_bases_telemetry(mh_ctx *c)
{
	json_t *data;
	if (mh_body_value(c, &data) != 0)
		return;
	mh_db *db = nullptr;
	char *mp = nullptr;
	mh_buf txt;
	mh_buf_init(&txt, 0);
	if (!public_quota(c, "tel", 60.0, false))
		goto out;
	const mh_slice *a = mh_header_str(c, "authorization");
	if (!a || a->n < 7 || memcmp(a->p, "Bearer ", 7) != 0) {
		mh_api_error(c, MH_E_UNAUTHORIZED, nullptr, nullptr, 0);
		goto out;
	}
	const char *s = a->p + 7, *colon = memchr(s, ':', a->n - 7);
	if (!colon) {
		mh_api_error(c, MH_E_UNAUTHORIZED, nullptr, nullptr, 0);
		goto out;
	}
	size_t ml = (size_t)(colon - s), tl = a->n - 7 - ml - 1;
	if (!(mp = strndup(s, ml)) || !(db = mh_db_or_500(c)))
		goto out;
	const char *v[2] = {mp, nullptr};
	static const unsigned t[2] = {MH_OID_TEXT, MH_OID_JSONB};
	PGresult *r = mh_qt(db, SQL_TELEMETRY_HASH, 1, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto out;
	}
	bool ok = PQntuples(r) > 0 && !PQgetisnull(r, 0, 0) &&
		  mh_password_verify(colon + 1, tl, PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0), 0);
	PQclear(r);
	if (!ok) {
		mh_api_error(c, MH_E_UNAUTHORIZED, nullptr, nullptr, 0);
		goto out;
	}
	if (mh_json_dump(data, &txt) != 0 || mh_buf_failed(&txt)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto out;
	}
	if (txt.len > 16 * 1024) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "télémétrie trop volumineuse (16 Ko max)", 0);
		goto out;
	}
	v[1] = txt.data;
	r = mh_qt(db, SQL_TELEMETRY_INSERT, 2, v, nullptr, t);
	if (mh_db_ok(r))
		mh_resp_json(c, 200, json_pack("{s:b}", "ok", true));
	else
		mh_db_error(c, r);
	PQclear(r);
out:
	free(mp);
	mh_buf_free(&txt);
	json_decref(data);
	if (db)
		mh_db_release(c->app->db, db);
}
