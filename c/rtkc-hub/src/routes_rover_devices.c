/*
 * Appareils de rover (crates/hub/src/api/rover_devices.rs, contrats R2, R6, R10) : extracteurs
 * Manager (compte du hub ou application `ra1`), Device (`rv1`), Eraser ; enregistrement, liste,
 * révocation, effacement, « ma session vue du hub ». Erreurs au format des stations.
 */
#include <dirent.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <openssl/evp.h>

#include "json.h"
#include "log.h"
#include "mapi.h"
#include "outils_routes.h"
#include "quotas.h"
#include "routes.h"
#include "routes_bases.h"
#include "rover.h"
#include "rover_devices.h"
#include "sql_rust.h"
#include "station.h"
#include "text.h"

#include "rover_gw.h"

#include "mh_common.h"

static bool contains(const char *s, size_t n, const char *lit)
{
	size_t l = strlen(lit);
	for (size_t i = 0; i + l <= n; i++)
		if (!memcmp(s + i, lit, l))
			return true;
	return false;
}

static bool alnum_token(const char *s, size_t n, size_t want)
{
	if (n != want)
		return false;
	for (size_t i = 0; i < n; i++)
		if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'z') || (s[i] >= 'A' && s[i] <= 'Z')))
			return false;
	return true;
}

/* parse_device_token / parse_app_token : « <préfixe><id12>.<secret32> » (alphanumériques). */
static bool parse_tok(const char *t, size_t n, const char *prefix, const char **id, const char **secret)
{
	if (n < 4 || memcmp(t, prefix, 4) != 0)
		return false;
	const char *dot = memchr(t + 4, '.', n - 4);
	if (!dot)
		return false;
	size_t il = (size_t)(dot - (t + 4)), sl = n - 4 - il - 1;
	if (!alnum_token(t + 4, il, 12) || !alnum_token(dot + 1, sl, 32))
		return false;
	*id = t + 4;
	*secret = dot + 1;
	return true;
}

/* Valeur après « Bearer » d'Authorization (to_str puis strip_prefix puis trim ASCII), ou nullptr. */
static const char *bearer(const mh_ctx *c, size_t *n)
{
	const mh_slice *h = mh_header_str(c, "authorization");
	if (!h || h->n < 7 || memcmp(h->p, "Bearer ", 7) != 0)
		return nullptr;
	const char *p = h->p + 7;
	size_t l = h->n - 7;
	while (l && (*p == ' ' || *p == '\t')) {
		p++;
		l--;
	}
	while (l && (p[l - 1] == ' ' || p[l - 1] == '\t'))
		l--;
	*n = l;
	return p;
}

/* Vérifie un jeton (argon2) puis l'état ; 0 et la ligne, ou -1 et l'erreur écrite. */
void mh_manager_free(mh_manager *m)
{
	if (!m->app)
		mh_user_free(&m->user);
	memset(m, 0, sizeof *m);
}

int mh_manager_auth(mh_ctx *c, mh_db *db, mh_manager *m)
{
	memset(m, 0, sizeof *m);
	m->app = true; /* rien à libérer tant que l'utilisateur n'est pas lu */
	const mh_slice q = c->req->query;
	if (q.p && (contains(q.p, q.n, "token=") || contains(q.p, q.n, "ra1.") || contains(q.p, q.n, "rv1."))) {
		mh_station_error(c, 401, "token_in_url", "jeton d'application refusé", -1);
		return -1;
	}
	size_t n = 0;
	const char *t = bearer(c, &n);
	if (t && n >= 4 && !memcmp(t, "ra1.", 4)) {
		const char *id, *secret;
		if (!parse_tok(t, n, "ra1.", &id, &secret)) {
			mh_station_error(c, 401, "token_format", "jeton d'application refusé", -1);
			return -1;
		}
		memcpy(m->app_id, id, 12);
		m->app_id[12] = '\0';
		const char *v[1] = {m->app_id};
		static const unsigned ty[1] = {MH_OID_TEXT};
		PGresult *r = mh_qt(db, SQL_RA_AUTH, 1, v, nullptr, ty);
		if (!mh_db_ok(r)) {
			mh_station_unavailable(c, r);
			return -1;
		}
		if (PQntuples(r) != 1 ||
		    !mh_password_verify(secret, 32, PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0), 0)) {
			PQclear(r);
			mh_station_error(c, 401, "token_unknown", "jeton d'application refusé", -1);
			return -1;
		}
		if (mh_db_bool(r, 0, 3)) {
			PQclear(r);
			mh_station_error(c, 401, "token_revoked", "jeton d'application refusé", -1);
			return -1;
		}
		double quota = (double)mh_db_i64(r, 0, 1);
		char key[32];
		snprintf(key, sizeof key, "app:%s", m->app_id);
		uint64_t wait = mh_limiter_check(mh_limiter(), key, quota, mh_now_s());
		if (wait) {
			PQclear(r);
			mh_buf msg;
			mh_buf_init(&msg, 0);
			mh_buf_puts(&msg, "quota de ");
			mh_f64_display(quota, &msg);
			mh_buf_puts(&msg, " requêtes par minute atteint pour cette application");
			mh_station_error(c, 429, "quota_exceeded", mh_buf_failed(&msg) ? "quota" : msg.data, (long)wait);
			mh_buf_free(&msg);
			return -1;
		}
		m->max_devices = mh_db_i64(r, 0, 2);
		bool touch = mh_db_bool(r, 0, 4);
		PQclear(r);
		if (touch)
			PQclear(mh_qt(db, SQL_RA_TOUCH, 1, v, nullptr, ty));
		return 0;
	}
	if (t && n >= 4 && (!memcmp(t, "rv1.", 4) || !memcmp(t, "st1.", 4))) {
		mh_station_error(c, 403, "wrong_audience", "un jeton d'appareil ou de station ne gère pas d'appareils", -1);
		return -1;
	}
	if (mh_auth_user(c, db, &m->user) != 0)
		return -1;
	m->app = false;
	return 0;
}

/* scope_of : tout voir (opérateur), compte, application. */
static void scope_of(const mh_manager *m, bool *all, char owner[32], const char **app)
{
	*all = !m->app && (m->user.role == MH_ROLE_OPERATOR || m->user.role == MH_ROLE_ADMIN);
	if (m->app) {
		owner[0] = '\0';
		*app = m->app_id;
	} else {
		mh_i64s(m->user.id, owner);
		*app = nullptr;
	}
}

int mh_device_auth(mh_ctx *c, mh_db *db, mh_device *d)
{
	memset(d, 0, sizeof *d);
	static const char unauth[] = "jeton d'appareil refusé";
	const mh_slice q = c->req->query;
	if (q.p && (contains(q.p, q.n, "token=") || contains(q.p, q.n, "rv1.") || contains(q.p, q.n, "st1.") ||
		    contains(q.p, q.n, "ra1."))) {
		mh_station_error(c, 401, "token_in_url", unauth, -1);
		return -1;
	}
	const mh_slice *h = mh_header_str(c, "authorization");
	if (!h)
		return 0;
	if (h->n < 7 || memcmp(h->p, "Bearer ", 7) != 0) {
		mh_station_error(c, 401, "token_format", unauth, -1);
		return -1;
	}
	size_t n;
	const char *t = bearer(c, &n);
	if (n >= 4 && (!memcmp(t, "st1.", 4) || !memcmp(t, "ra1.", 4))) {
		mh_station_error(c, 403, "wrong_audience",
				 "jeton d'une autre famille (station ou application) : refusé sur les routes de rover", -1);
		return -1;
	}
	const char *id, *secret;
	if (!parse_tok(t, n, "rv1.", &id, &secret)) {
		mh_station_error(c, 401, "token_format", unauth, -1);
		return -1;
	}
	memcpy(d->id, id, 12);
	d->id[12] = '\0';
	const char *v[1] = {d->id};
	static const unsigned ty[1] = {MH_OID_TEXT};
	PGresult *r = mh_qt(db, SQL_RV_DEVICE_AUTH, 1, v, nullptr, ty);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		return -1;
	}
	if (PQntuples(r) != 1 || !mh_password_verify(secret, 32, PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0), 0)) {
		PQclear(r);
		mh_station_error(c, 401, "token_unknown", unauth, -1);
		return -1;
	}
	if (mh_db_bool(r, 0, 3)) {
		PQclear(r);
		mh_station_error(c, 401, "token_revoked", unauth, -1);
		return -1;
	}
	char key[32];
	snprintf(key, sizeof key, "dev:%s", d->id);
	uint64_t wait = mh_limiter_check(mh_limiter(), key, 30.0, mh_now_s());
	if (wait) {
		PQclear(r);
		mh_station_error(c, 429, "quota_exceeded", "quota de 30 requêtes par minute atteint pour cet appareil",
				 (long)wait);
		return -1;
	}
	bool touch = mh_db_bool(r, 0, 4);
	snprintf(d->user_hash, sizeof d->user_hash, "%s", PQgetvalue(r, 0, 1));
	/* portées : « {a,b,c} » (éléments simples) */
	const char *s = PQgetvalue(r, 0, 2);
	snprintf(d->scopes, sizeof d->scopes, "%s", s);
	PQclear(r);
	if (touch)
		PQclear(mh_qt(db, SQL_RV_DEVICE_TOUCH, 1, v, nullptr, ty));
	return 1;
}

bool mh_device_require(mh_ctx *c, const mh_device *d, const char *scope)
{
	/* scopes : « {a,b} » ; recherche de l'élément exact */
	const char *p = d->scopes + 1;
	size_t sl = strlen(scope);
	while (*p && *p != '}') {
		const char *e = p;
		while (*e && *e != ',' && *e != '}')
			e++;
		size_t l = (size_t)(e - p);
		const char *a = p;
		if (l >= 2 && a[0] == '"') {
			a++;
			l -= 2;
		}
		if (l == sl && !memcmp(a, scope, sl))
			return true;
		p = *e == ',' ? e + 1 : e;
	}
	char m[160];
	snprintf(m, sizeof m, "portée %s absente du jeton", scope);
	mh_station_error(c, 403, "scope_missing", m, -1);
	return false;
}

/* ------------------------------------------------------------------ R2 */

static void sha256_hex(const char *s, size_t n, char out[65])
{
	mh_sha256_hex(s, n, out);
}

/* POST /api/v1/rover/devices */
void mh_h_rover_devices_create(mh_ctx *c)
{
	if (!mh_rover_rate_limit(c))
		return;
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_manager m;
	/* « owner » (nom d'un compte du hub) : propre au hub C (le Rust l'ignore) ; un administrateur
	 * enregistre l'appareil au nom d'un autre compte, la limite de 50 compte pour ce compte. */
	mh_field f[2] = {{.name = "name", .type = MH_T_STR, .dflt = true}, {.name = "owner", .type = MH_T_OPT_STR}};
	char *name = nullptr;
	if (mh_manager_auth(c, db, &m) != 0)
		goto out;
	if (!m.app && m.user.role == MH_ROLE_VIEWER) {
		mh_station_error(c, 403, "forbidden", "un compte en lecture seule ne peut pas enregistrer d'appareil", -1);
		goto out;
	}
	if (c->body_len) {
		mh_buf err;
		mh_buf_init(&err, 0);
		int rc = mh_serde_struct(c->body, c->body_len, "NewDevice", f, 2, &err);
		mh_buf_free(&err);
		if (rc != 0) {
			mh_station_error(c, 400, "invalid_body", "JSON attendu : {\"name\": \"…\"}", -1);
			goto out;
		}
	}
	char owner[32];
	bool all;
	const char *app;
	scope_of(&m, &all, owner, &app);
	if (f[1].present) {
		if (m.app) {
			mh_station_error(c, 400, "invalid_body", "« owner » : réservé aux comptes du hub", -1);
			goto out;
		}
		bool soi = m.user.name && f[1].len == m.user.name_len && !memcmp(f[1].s, m.user.name, f[1].len);
		if (!soi && m.user.role != MH_ROLE_ADMIN) {
			mh_station_error(c, 403, "forbidden", "seul un administrateur enregistre un appareil au nom d'un autre compte", -1);
			goto out;
		}
		const char *vo[1] = {f[1].s};
		static const unsigned to[1] = {MH_OID_TEXT};
		PGresult *ro = memchr(f[1].s, 0, f[1].len) ? nullptr
							   : mh_qt(db, "SELECT id FROM users WHERE username = $1", 1, vo, nullptr, to);
		if (ro && !mh_db_ok(ro)) {
			mh_station_unavailable(c, ro);
			goto out;
		}
		if (!ro || PQntuples(ro) != 1) {
			PQclear(ro);
			mh_station_error(c, 422, "owner_unknown", "compte inconnu", -1);
			goto out;
		}
		mh_i64s(mh_db_i64(ro, 0, 0), owner);
		PQclear(ro);
	}
	const char *v[1] = {m.app ? app : owner};
	static const unsigned tu[1] = {MH_OID_INT8}, ta[1] = {MH_OID_TEXT};
	PGresult *r = m.app ? mh_qt(db, SQL_RV_DEVICES_COUNT_APP, 1, v, nullptr, ta)
			    : mh_qt(db, SQL_RV_DEVICES_COUNT_OWNER, 1, v, nullptr, tu);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		mh_station_unavailable(c, r);
		goto out;
	}
	int64_t n = mh_db_i64(r, 0, 0), max = m.app ? m.max_devices : 50;
	PQclear(r);
	if (n >= max) {
		char msg[96];
		snprintf(msg, sizeof msg, "%" PRId64 " appareils actifs au plus", max);
		mh_station_error(c, 422, "too_many_devices", msg, -1);
		goto out;
	}
	char id[13], secret[33], ru[21], pw[17], hash[MH_PHC_MAX], user[32], uh[65];
	if (mh_random_token(id, 12) != 0 || mh_random_token(secret, 32) != 0 || mh_random_token(ru, 20) != 0 ||
	    mh_random_token(pw, 16) != 0 || mh_password_hash(secret, 32, hash) != 0) {
		mh_station_error(c, 503, "unavailable", "réessayer", -1);
		goto out;
	}
	snprintf(user, sizeof user, "rv-%s", ru);
	sha256_hex(user, strlen(user), uh);
	mh_buf nb;
	mh_buf_init(&nb, 0);
	if (f[0].present)
		mh_strip_control(f[0].s, f[0].len, 64, &nb);
	size_t a, l;
	mh_trim_unicode(nb.data ? nb.data : "", nb.len, &a, &l);
	name = strndup((nb.data ? nb.data : "") + a, l);
	mh_buf_free(&nb);
	if (!name || memchr(name, 0, l) != nullptr) {
		mh_station_unavailable(c, nullptr);
		goto wipe;
	}
	const char *v2[7] = {id, m.app ? nullptr : owner, m.app ? app : nullptr, name, hash, uh,
			     "{session:read,files:request,privacy:erase}"};
	static const unsigned t2[7] = {MH_OID_TEXT, MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT,
				       MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT_ARRAY};
	r = mh_qt(db, SQL_RV_DEVICES_INSERT, 7, v2, nullptr, t2);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		goto wipe;
	}
	PQclear(r);
	char tok[64];
	snprintf(tok, sizeof tok, "rv1.%s.%s", id, secret);
	mh_station_reply(
		c, 201,
		json_pack("{s:s, s:s, s:[s, s, s], s:s, s:{s:s, s:s, s:s}, s:s}", "id", id, "name", name, "scopes",
			  "session:read", "files:request", "privacy:erase", "token", tok, "ntrip", "user", user, "password",
			  pw, "note",
			  "le caster ne vérifie pas encore les rovers : le nom d'utilisateur rattache la session à l'appareil ; le mot de passe n'est pas conservé par le hub",
			  "note", "jeton et identifiants affichés une seule fois"));
	mh_wipe(tok, sizeof tok);
wipe:
	mh_wipe(secret, sizeof secret);
	mh_wipe(pw, sizeof pw);
out:
	free(name);
	mh_fields_free(f, 2);
	mh_manager_free(&m);
	mh_db_release(c->app->db, db);
}

static json_t *jutc(const PGresult *r, int i, int k)
{
	int64_t s;
	int32_t ns;
	char t[48];
	if (PQgetisnull(r, i, k) || !mh_pg_ts(PQgetvalue(r, i, k), &s, &ns) || !mh_utc_fmt(s, ns, t))
		return json_null();
	return json_string(t);
}

static json_t *jstr(const PGresult *r, int i, int k)
{
	return PQgetisnull(r, i, k) ? json_null() : json_stringn(PQgetvalue(r, i, k), (size_t)PQgetlength(r, i, k));
}

/* Tableau text[] simple en JSON. */
static json_t *text_array(const char *t)
{
	json_t *a = json_array();
	size_t n = strlen(t);
	if (!a || n <= 2)
		return a;
	size_t s = 1;
	for (size_t i = 1; i < n; i++)
		if (i == n - 1 || t[i] == ',') {
			size_t x = s, y = i;
			if (y > x && t[x] == '"' && t[y - 1] == '"') {
				x++;
				y--;
			}
			json_array_append_new(a, json_stringn(t + x, y - x));
			s = i + 1;
		}
	return a;
}

/* GET /api/v1/rover/devices */
void mh_h_rover_devices_list(mh_ctx *c)
{
	if (!mh_rover_rate_limit(c))
		return;
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_manager m;
	if (mh_manager_auth(c, db, &m) != 0)
		goto out;
	bool all;
	char owner[32];
	const char *app;
	scope_of(&m, &all, owner, &app);
	const char *v[3] = {all ? "true" : "false", m.app ? nullptr : owner, app};
	static const unsigned t[3] = {MH_OID_BOOL, MH_OID_INT8, MH_OID_TEXT};
	PGresult *r = mh_qt(db, SQL_RV_DEVICES_LIST, 3, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		goto out;
	}
	json_t *items = json_array();
	for (int i = 0; items && i < PQntuples(r); i++)
		json_array_append_new(items, json_pack("{s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:I}", "id", jstr(r, i, 0), "name",
						       jstr(r, i, 1), "scopes", text_array(PQgetvalue(r, i, 2)), "app_id",
						       jstr(r, i, 3), "created_at_utc", jutc(r, i, 4), "last_used_at_utc",
						       jutc(r, i, 5), "revoked_at_utc", jutc(r, i, 6), "open_sessions",
						       (json_int_t)mh_db_i64(r, i, 7)));
	PQclear(r);
	mh_station_reply(c, 200, json_pack("{s:o}", "devices", items));
out:
	mh_manager_free(&m);
	mh_db_release(c->app->db, db);
}

/* DELETE /api/v1/rover/devices/{id} */
void mh_h_rover_devices_revoke(mh_ctx *c)
{
	if (!mh_rover_rate_limit(c))
		return;
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_manager m;
	if (mh_manager_auth(c, db, &m) != 0)
		goto out;
	size_t idl;
	const char *id = mh_bases_path(c, "id", &idl);
	if (!id)
		goto out;
	if (memchr(id, 0, idl)) {
		mh_station_unavailable(c, nullptr);
		goto out;
	}
	bool all;
	char owner[32];
	const char *app;
	scope_of(&m, &all, owner, &app);
	const char *v[4] = {id, all ? "true" : "false", m.app ? nullptr : owner, app};
	static const unsigned t[4] = {MH_OID_TEXT, MH_OID_BOOL, MH_OID_INT8, MH_OID_TEXT};
	PGresult *r = mh_qt(db, SQL_RV_DEVICES_REVOKE, 4, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		goto out;
	}
	bool zero = !strcmp(PQcmdTuples(r), "0");
	PQclear(r);
	if (!zero)
		mh_gw_forget_device(id); /* sessions de la passerelle fermées, noms oubliés */
	if (zero)
		mh_station_error(c, 404, "device_unknown", "appareil inconnu, déjà révoqué ou d'un autre compte", -1);
	else
		mh_station_reply(c, 200, json_pack("{s:s%, s:b}", "id", id, idl, "revoked", true));
out:
	mh_manager_free(&m);
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ R10 */

/* POST /api/v1/rover/devices/{id}/erase */
void mh_h_rover_devices_erase(mh_ctx *c)
{
	if (!mh_rover_rate_limit(c))
		return;
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_manager m;
	memset(&m, 0, sizeof m);
	m.app = true;
	mh_device d;
	bool is_dev = false;
	PGresult *r = nullptr, *jobs = nullptr, *open = nullptr;
	bool tx = false;
	/* Eraser : « Bearer » retiré (répété), trim, préfixe rv1. */
	const mh_slice *h = mh_header_str(c, "authorization");
	if (h) {
		const char *p = h->p;
		size_t n = h->n;
		while (n >= 7 && !memcmp(p, "Bearer ", 7)) {
			p += 7;
			n -= 7;
		}
		while (n && (*p == ' ' || *p == '\t')) {
			p++;
			n--;
		}
		is_dev = n >= 4 && !memcmp(p, "rv1.", 4);
	}
	if (is_dev) {
		int dr = mh_device_auth(c, db, &d);
		if (dr == 0)
			mh_station_error(c, 401, "token_missing", "jeton d'appareil refusé", -1);
		if (dr != 1)
			goto out;
	} else if (mh_manager_auth(c, db, &m) != 0) {
		goto out;
	}
	size_t idl;
	const char *id = mh_bases_path(c, "id", &idl);
	if (!id)
		goto out;
	if (memchr(id, 0, idl)) {
		mh_station_unavailable(c, nullptr);
		goto out;
	}
	const char *v[1] = {id};
	static const unsigned t[1] = {MH_OID_TEXT};
	r = mh_qt(db, SQL_RV_ERASED, 1, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		r = nullptr;
		goto out;
	}
	bool already = PQntuples(r) == 1;
	if (!already) {
		PQclear(r);
		r = mh_qt(db, SQL_RV_ERASE_DEVICE, 1, v, nullptr, t);
		if (!mh_db_ok(r)) {
			mh_station_unavailable(c, r);
			r = nullptr;
			goto out;
		}
		if (PQntuples(r) != 1) {
			mh_station_error(c, 404, "device_unknown", "appareil inconnu ou d'un autre compte", -1);
			goto out;
		}
	}
	/* allowed(owner, app) : colonnes 0 et 1 des deux requêtes */
	if (is_dev) {
		if (!mh_device_require(c, &d, "privacy:erase"))
			goto out;
		if (strlen(d.id) != idl || memcmp(d.id, id, idl) != 0) {
			mh_station_error(c, 403, "forbidden", "un appareil ne peut effacer que lui-même", -1);
			goto out;
		}
	} else {
		bool all;
		char owner[32];
		const char *app;
		scope_of(&m, &all, owner, &app);
		bool ok = all || (!m.app && !PQgetisnull(r, 0, 0) && !strcmp(PQgetvalue(r, 0, 0), owner)) ||
			  (m.app && !PQgetisnull(r, 0, 1) && !strcmp(PQgetvalue(r, 0, 1), app));
		if (!ok) {
			mh_station_error(c, 404, "device_unknown", "appareil inconnu ou d'un autre compte", -1);
			goto out;
		}
	}
	if (already) {
		mh_station_reply(c, 202, json_pack("{s:s%, s:b, s:o}", "id", id, idl, "erased", true, "erased_at_utc", jutc(r, 0, 2)));
		goto out;
	}
	/* empreintes : nom NTRIP de l'appareil et noms à usage unique de ses sessions par la
	 * passerelle (gateway_hashes) */
	mh_buf hs;
	mh_buf_init(&hs, 0);
	char(*gh)[65] = nullptr;
	size_t ngh = 0;
	char **hv = nullptr;
	size_t *hl = nullptr;
	if (mh_gw_hashes(id, &gh, &ngh) == 0 && (hv = calloc(ngh + 1, sizeof *hv)) && (hl = calloc(ngh + 1, sizeof *hl))) {
		hv[0] = PQgetvalue(r, 0, 2);
		hl[0] = strlen(hv[0]);
		for (size_t k = 0; k < ngh; k++) {
			hv[k + 1] = gh[k];
			hl[k + 1] = 64;
		}
		mh_pg_text_array(hv, hl, ngh + 1, &hs);
	} else {
		mh_buf_putc(&hs, 0);
		hs.failed = true;
	}
	free(hv);
	free(hl);
	free(gh);
	jobs = mh_qt(db, SQL_RV_ERASE_JOBS, 1, v, nullptr, t);
	if (!mh_db_ok(jobs) || mh_buf_failed(&hs) || mh_db_begin(db) != 0) {
		mh_buf_free(&hs);
		mh_station_unavailable(c, jobs);
		jobs = nullptr;
		goto out;
	}
	tx = true;
	const char *va[1] = {hs.data};
	static const unsigned tarr[1] = {MH_OID_TEXT_ARRAY};
	open = mh_qt(db, SQL_RV_ERASE_OPEN, 1, va, nullptr, tarr);
	bool ok = mh_db_ok(open);
	PGresult *q;
	if (ok) {
		q = mh_qt(db, SQL_RV_ERASE_GGA, 1, va, nullptr, tarr);
		ok = mh_db_ok(q);
		PQclear(q);
	}
	if (ok) {
		q = mh_qt(db, SQL_RV_ERASE_SESSIONS, 1, va, nullptr, tarr);
		ok = mh_db_ok(q);
		PQclear(q);
	}
	if (ok) {
		q = mh_qt(db, SQL_RV_ERASE_DETACH, 1, va, nullptr, tarr);
		ok = mh_db_ok(q);
		PQclear(q);
	}
	if (ok) {
		q = mh_qt(db, SQL_RV_ERASE_DELETE, 1, v, nullptr, t);
		ok = mh_db_ok(q);
		PQclear(q);
	}
	mh_buf_free(&hs);
	PGresult *ins = nullptr;
	if (ok) {
		const char *vi[3] = {id, PQgetisnull(r, 0, 0) ? nullptr : PQgetvalue(r, 0, 0),
				     PQgetisnull(r, 0, 1) ? nullptr : PQgetvalue(r, 0, 1)};
		static const unsigned ti[3] = {MH_OID_TEXT, MH_OID_INT8, MH_OID_TEXT};
		ins = mh_qt(db, SQL_RV_ERASE_RECORD, 3, vi, nullptr, ti);
		ok = mh_db_ok(ins) && PQntuples(ins) == 1;
	}
	if (!ok || mh_db_commit(db) != 0) {
		PQclear(ins);
		mh_station_unavailable(c, nullptr);
		goto out;
	}
	tx = false;
	mh_gw_forget_device(id);
	for (int i = 0; i < PQntuples(open); i++) {
		char err[256];
		if (mh_mapi_drop(&c->app->cfg, mh_db_i64(open, i, 0), nullptr, err, sizeof err) != 0)
			mh_debug("effacement : coupure refusée : %s", err);
	}
	/* fichiers des travaux RINEX et PPK (rover_rinex::jobs_dir : <archive>/_jobs) */
	for (int i = 0; i < PQntuples(jobs); i++) {
		const char *j = PQgetvalue(jobs, i, 0);
		bool alnum = true;
		for (const char *p = j; *p; p++)
			alnum = alnum && ((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z'));
		if (!alnum)
			continue;
		char dir[1024];
		snprintf(dir, sizeof dir, "%s/_jobs/%s", c->app->cfg.archive_dir, j);
		DIR *dd = opendir(dir);
		if (dd) {
			struct dirent *e;
			while ((e = readdir(dd))) {
				if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
					continue;
				char f[1300];
				snprintf(f, sizeof f, "%s/%s", dir, e->d_name);
				unlink(f);
			}
			closedir(dd);
			rmdir(dir);
		}
	}
	mh_info("appareil de rover effacé (R10)");
	mh_station_reply(c, 202, json_pack("{s:s%, s:b, s:o}", "id", id, idl, "erased", true, "erased_at_utc", jutc(ins, 0, 0)));
	PQclear(ins);
out:
	if (tx)
		mh_db_rollback(db);
	PQclear(r);
	PQclear(jobs);
	PQclear(open);
	mh_manager_free(&m);
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ R6 */

/* correction_delay */
static json_t *correction_delay(bool has_age, double age, bool has_lat, double lat)
{
	const char *v = !has_age	       ? "unknown"
			: age <= 3.0	       ? "ok"
			: has_lat && lat >= age - 1.0 ? "base"
			: has_lat	       ? "transport"
					       : "unknown";
	return json_pack("{s:o, s:o, s:s}", "age_s", has_age ? json_real(age) : json_null(), "base_latency_s",
			 has_lat ? json_real(round(lat * 10.0) / 10.0) : json_null(), "verdict", v);
}

static const char *quality(const PGresult *r, int i, int k)
{
	if (PQgetisnull(r, i, k))
		return "unknown";
	switch (mh_db_i64(r, i, k)) {
	case 0: return "none";
	case 1: return "autonomous";
	case 2: return "dgnss";
	case 4: return "fixed";
	case 5: return "float";
	case 6: return "dead_reckoning";
	default: return "other";
	}
}

/* GET /api/v1/rover/session */
void mh_h_rover_devices_session(mh_ctx *c)
{
	if (!mh_rover_rate_limit(c))
		return;
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_device d;
	PGresult *rows = nullptr, *lat = nullptr;
	pub_base *b = nullptr;
	size_t nb = 0;
	mh_buf hs, ms;
	mh_buf_init(&hs, 0);
	mh_buf_init(&ms, 0);
	int dr = mh_device_auth(c, db, &d);
	if (dr == 0)
		mh_station_error(c, 401, "token_missing", "jeton d'appareil refusé", -1);
	if (dr != 1 || !mh_device_require(c, &d, "session:read"))
		goto out;
	char inst[64];
	if (mh_station_instance(c, db, inst) != 0)
		goto out;
	/* gateway_hashes(id), puis le nom NTRIP de l'appareil */
	char(*gh)[65] = nullptr;
	size_t ngh = 0;
	char **hv = nullptr;
	size_t *hl = nullptr;
	if (mh_gw_hashes(d.id, &gh, &ngh) != 0 || !(hv = calloc(ngh + 1, sizeof *hv)) ||
	    !(hl = calloc(ngh + 1, sizeof *hl))) {
		free(hv);
		free(gh);
		mh_station_unavailable(c, nullptr);
		goto out;
	}
	for (size_t k = 0; k < ngh; k++) {
		hv[k] = gh[k];
		hl[k] = 64;
	}
	hv[ngh] = d.user_hash;
	hl[ngh] = strlen(d.user_hash);
	mh_pg_text_array(hv, hl, ngh + 1, &hs);
	free(hv);
	free(hl);
	free(gh);
	const char *v[1] = {hs.data};
	static const unsigned t[1] = {MH_OID_TEXT_ARRAY};
	rows = mh_qt(db, SQL_RV_SESSION, 1, v, nullptr, t);
	if (!mh_db_ok(rows)) {
		mh_station_unavailable(c, rows);
		rows = nullptr;
		goto out;
	}
	int n = PQntuples(rows);
	if (n && mh_public_bases(c, db, &b, &nb) != 0)
		goto out;
	/* colonnes : 0 id, 1 started_at, 2 mountpoint, 3 virtual_mountpoint, 4 distance_km, 5 sent_bytes,
	 * 6 user_agent, 7 vbs_active, 8 class, 9 last_quality, 10 gga_count, 11 gga_bad_count,
	 * 12 last_diff_age, 13 fix_losses, 14 flags */
	char **served = calloc((size_t)n + 1, sizeof *served);
	size_t *sl = calloc((size_t)n + 1, sizeof *sl), ns = 0;
	for (int i = 0; served && sl && i < n; i++) {
		bool vbs = mh_db_bool(rows, i, 7);
		int k = vbs ? 2 : (!PQgetisnull(rows, i, 3) ? 3 : 2);
		if (!PQgetisnull(rows, i, k)) {
			served[ns] = PQgetvalue(rows, i, k);
			sl[ns++] = (size_t)PQgetlength(rows, i, k);
		}
	}
	if (ns) {
		mh_pg_text_array(served, sl, ns, &ms);
		const char *vl[1] = {ms.data};
		lat = mh_qt(db, SQL_RV_SESSION_LATENCY, 1, vl, nullptr, t);
		if (!mh_db_ok(lat)) {
			free(served);
			free(sl);
			mh_station_unavailable(c, lat);
			lat = nullptr;
			goto out;
		}
	}
	free(served);
	free(sl);
	static const char agent_prefix[] = "NTRIP RtkcHub-ws/";
	json_t *sessions = json_array();
	for (int i = 0; sessions && i < n; i++) {
		bool vbs = mh_db_bool(rows, i, 7);
		int k = vbs ? 2 : (!PQgetisnull(rows, i, 3) ? 3 : 2);
		const char *srv = PQgetisnull(rows, i, k) ? nullptr : PQgetvalue(rows, i, k);
		const pub_base *base = nullptr;
		for (size_t j = 0; srv && j < nb; j++)
			if (!strcmp(b[j].mp, srv)) {
				base = &b[j];
				break;
			}
		bool has_lat = false;
		double bl = 0;
		for (int j = 0; srv && lat && j < PQntuples(lat); j++)
			if (!strcmp(PQgetvalue(lat, j, 0), srv) && !PQgetisnull(lat, j, 1)) {
				has_lat = true;
				bl = strtod(PQgetvalue(lat, j, 1), nullptr) / 1000.0;
				break;
			}
		bool has_age = !PQgetisnull(rows, i, 12);
		float agef = has_age ? strtof(PQgetvalue(rows, i, 12), nullptr) : 0.0f;
		const char *ua = PQgetisnull(rows, i, 6) ? "" : PQgetvalue(rows, i, 6);
		char sid[40];
		snprintf(sid, sizeof sid, "s-%" PRId64, mh_db_i64(rows, i, 0));
		json_t *bj = json_null();
		if (base) {
			json_t *bjs = base->json;
			json_decref(bj);
			bj = json_pack("{s:O, s:O, s:O, s:O, s:O, s:O}", "fresh", json_object_get(bjs, "fresh"), "age_s",
				       json_object_get(bjs, "age_s"), "state", json_object_get(bjs, "state"), "health",
				       json_object_get(bjs, "health"), "reference_generation",
				       json_object_get(bjs, "reference_generation"), "position_verdict",
				       json_object_get(bjs, "position_verdict"));
		}
		json_t *s = json_pack(
			"{s:s, s:o, s:s, s:o, s:o, s:s, s:o, s:o, s:{s:s, s:o, s:o, s:o, s:o}, s:o, s:I, s:o, s:o}", "session_id",
			sid, "since_utc", jutc(rows, i, 1), "transport",
			!strncmp(ua, agent_prefix, sizeof agent_prefix - 1) ? "websocket" : "ntrip", "requested_mountpoint",
			jstr(rows, i, 2), "served_mountpoint", srv ? json_string(srv) : json_null(), "served_kind",
			vbs ? "virtual" : base ? base->kind : "unknown", "base", bj, "baseline_km",
			PQgetisnull(rows, i, 4) ? json_null() : json_real(round(strtod(PQgetvalue(rows, i, 4), nullptr) * 10.0) / 10.0),
			"gga", "quality", quality(rows, i, 9), "correction_age_s",
			has_age ? json_real((double)agef) : json_null(), "count",
			PQgetisnull(rows, i, 10) ? json_null() : json_integer(mh_db_i64(rows, i, 10)), "rejected",
			PQgetisnull(rows, i, 11) ? json_null() : json_integer(mh_db_i64(rows, i, 11)), "fix_losses",
			PQgetisnull(rows, i, 13) ? json_null() : json_integer(mh_db_i64(rows, i, 13)), "corrections",
			correction_delay(has_age, (double)agef, has_lat, bl), "bytes_served", (json_int_t)mh_db_i64(rows, i, 5),
			"class", jstr(rows, i, 8), "flags", text_array(PQgetvalue(rows, i, 14)));
		json_array_append_new(sessions, s);
	}
	mh_station_reply(c, 200,
			 json_pack("{s:s, s:s, s:s, s:o, s:i, s:s, s:o}", "api_version", "1.0", "hub_instance_id", inst,
				   "time_scale", "UTC", "observed_at_utc", mh_utc_now_json(), "stale_after_s", 20, "device_id",
				   d.id, "sessions", sessions));
out:
	PQclear(rows);
	PQclear(lat);
	mh_pub_free(b, nb);
	mh_buf_free(&hs);
	mh_buf_free(&ms);
	mh_db_release(c->app->db, db);
}
