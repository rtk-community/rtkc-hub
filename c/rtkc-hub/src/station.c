/*
 * API des stations v1 : ce que les routes partagent (crates/hub/src/api/station.rs : Station,
 * require, require_vpn, vpn_allowed, instance_id, counters, envelope, round, utc ; updates.rs :
 * signing_key, public_key_string, recover_rotation ; api/updates.rs : public_key, key_rotations).
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>

#include "b64.h"
#include "json.h"
#include "log.h"
#include "outils_routes.h"
#include "quotas.h"
#include "sql_rust.h"
#include "station.h"
#include "jeton_rapide.h"
#include "tls.h"
#include "text.h"
#include "updates.h"
#include "vpn.h"

#include "mh_common.h"

/* ------------------------------------------------------------------ dates de chrono */

#define CHRONO_MIN_YEAR (-262143)
#define CHRONO_MAX_YEAR 262142

static int64_t days_from_civil(int64_t y, int64_t m, int64_t d)
{
	y -= m <= 2;
	int64_t era = (y >= 0 ? y : y - 399) / 400, yoe = y - era * 400;
	int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return era * 146097 + doe - 719468;
}

static void civil_from_days(int64_t z, int64_t *y, int64_t *m, int64_t *d)
{
	z += 719468;
	int64_t era = (z >= 0 ? z : z - 146096) / 146097, doe = z - era * 146097;
	int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
	*d = doy - (153 * mp + 2) / 5 + 1;
	*m = mp < 10 ? mp + 3 : mp - 9;
	*y = yoe + era * 400 + (*m <= 2);
}

static int64_t floordiv(int64_t a, int64_t b)
{
	int64_t q = a / b;
	return (a % b != 0 && ((a < 0) != (b < 0))) ? q - 1 : q;
}

void mh_now_utc(int64_t *secs, int32_t *nanos)
{
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	*secs = (int64_t)ts.tv_sec;
	*nanos = (int32_t)ts.tv_nsec;
}

bool mh_utc_fmt(int64_t secs, int32_t nanos, char out[48])
{
	/* hors de la plage de chrono (±262 143 ans ≈ ±8,3·10¹² s) : refusé avant tout calcul */
	if (secs > 10000000000000 || secs < -10000000000000)
		return false;
	int64_t days = floordiv(secs, 86400), sod = secs - days * 86400, y, m, d;
	civil_from_days(days, &y, &m, &d);
	if (y < CHRONO_MIN_YEAR || y > CHRONO_MAX_YEAR)
		return false;
	char ys[16];
	if (y >= 0 && y <= 9999)
		snprintf(ys, sizeof ys, "%04" PRId64, y);
	else
		snprintf(ys, sizeof ys, "%+05" PRId64, y);
	/* chrono : une seconde intercalaire (nanos ≥ 10⁹) s'écrit « :60 » */
	int64_t sec = sod % 60 + (nanos >= 1000000000 ? 1 : 0);
	int32_t ms = (nanos % 1000000000) / 1000000;
	char tmp[128];
	snprintf(tmp, sizeof tmp, "%s-%02" PRId64 "-%02" PRId64 "T%02" PRId64 ":%02" PRId64 ":%02" PRId64 ".%03" PRId32 "Z", ys,
		 m, d, sod / 3600, sod / 60 % 60, sec, ms);
	size_t l = strlen(tmp);
	if (l >= 48)
		return false;
	memcpy(out, tmp, l + 1);
	return true;
}

json_t *mh_utc_now_json(void)
{
	int64_t s;
	int32_t ns;
	char t[48];
	mh_now_utc(&s, &ns);
	return mh_utc_fmt(s, ns, t) ? json_string(t) : json_null();
}

bool mh_from_millis(int64_t ms, int64_t *secs, int32_t *nanos)
{
	int64_t s = floordiv(ms, 1000);
	*secs = s;
	if (s > 10000000000000 || s < -10000000000000)
		return false;
	*nanos = (int32_t)((ms - s * 1000) * 1000000);
	int64_t days = floordiv(s, 86400), y, m, d;
	civil_from_days(days, &y, &m, &d);
	return y >= CHRONO_MIN_YEAR && y <= CHRONO_MAX_YEAR;
}

static bool digits(const char *s, size_t n, int64_t *v)
{
	*v = 0;
	for (size_t i = 0; i < n; i++) {
		if (s[i] < '0' || s[i] > '9')
			return false;
		*v = *v * 10 + (s[i] - '0');
	}
	return true;
}

static bool leap_year(int64_t y)
{
	return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
}

/* chrono::format::parse_rfc3339 : AAAA-MM-JJ(T|t| )HH:MM:SS[.f+](Z|z|±HH:MM) */
bool mh_rfc3339(const char *s, size_t n, int64_t *secs, int32_t *nanos)
{
	int64_t y, mo, d, h, mi, se;
	if (n < 20 || !digits(s, 4, &y) || s[4] != '-' || !digits(s + 5, 2, &mo) || s[7] != '-' ||
	    !digits(s + 8, 2, &d) || !(s[10] == 'T' || s[10] == 't' || s[10] == ' ') || !digits(s + 11, 2, &h) ||
	    s[13] != ':' || !digits(s + 14, 2, &mi) || s[16] != ':' || !digits(s + 17, 2, &se))
		return false;
	static const int dim[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	if (mo < 1 || mo > 12 || d < 1 || d > dim[mo - 1] + (mo == 2 && leap_year(y)) || h > 23 || mi > 59 ||
	    se > 60)
		return false;
	size_t i = 19;
	int64_t ns = 0;
	if (i < n && s[i] == '.') {
		i++;
		size_t k = 0;
		for (; i < n && s[i] >= '0' && s[i] <= '9'; i++, k++)
			if (k < 9)
				ns = ns * 10 + (s[i] - '0');
		if (k == 0)
			return false;
		for (; k < 9; k++)
			ns *= 10;
	}
	if (i >= n)
		return false;
	int64_t off = 0;
	if (s[i] == 'Z' || s[i] == 'z') {
		i++;
	} else if (s[i] == '+' || s[i] == '-' ||
		   (n - i >= 3 && (unsigned char)s[i] == 0xE2 && (unsigned char)s[i + 1] == 0x88 &&
		    (unsigned char)s[i + 2] == 0x92)) {
		/* « + », « - » ou U+2212 (signe moins, accepté par chrono) */
		bool neg = s[i] != '+';
		i += s[i] == '+' || s[i] == '-' ? 1 : 3;
		int64_t oh, om;
		if (n - i < 5 || !digits(s + i, 2, &oh) || s[i + 2] != ':' || !digits(s + i + 3, 2, &om) || oh > 23 ||
		    om > 59)
			return false;
		off = (oh * 3600 + om * 60) * (neg ? -1 : 1);
		i += 5;
	} else {
		return false;
	}
	if (i != n)
		return false;
	if (se == 60) { /* horodate (time) : seconde intercalaire lue 59,999999999, fraction ignorée */
		se = 59;
		ns = 999999999;
	}
	*secs = days_from_civil(y, mo, d) * 86400 + h * 3600 + mi * 60 + se - off;
	*nanos = (int32_t)ns;
	return true;
}

bool mh_pg_ts(const char *pg, int64_t *secs, int32_t *nanos)
{
	int64_t us;
	if (!mh_pg_ts_epoch_us(pg, &us))
		return false;
	*secs = floordiv(us, 1000000);
	*nanos = (int32_t)((us - *secs * 1000000) * 1000);
	return true;
}

json_t *mh_round_json(bool some, double x, int digits_)
{
	if (!some || !isfinite(x))
		return json_null();
	double f = 1.0;
	for (int i = 0; i < digits_; i++)
		f *= 10.0; /* 10f64.powi(d) : exact pour d ≤ 22 */
	return json_real(round(x * f) / f);
}

static int hexv(char ch)
{
	return ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : -1;
}

bool mh_uuid_parse(const char *s, size_t n, char out[37])
{
	unsigned char b[16];
	const char *h = s;
	bool hyph;
	if (n == 32) {
		hyph = false;
	} else if (n == 36) {
		hyph = true;
	} else if (n == 38 && s[0] == '{' && s[37] == '}') {
		h = s + 1;
		hyph = true;
	} else if (n == 45) {
		static const char urn[] = "urn:uuid:";
		for (size_t i = 0; i < 9; i++) {
			char ch = s[i];
			if (ch >= 'A' && ch <= 'Z')
				ch = (char)(ch - 'A' + 'a');
			if (ch != urn[i])
				return false;
		}
		h = s + 9;
		hyph = true;
	} else {
		return false;
	}
	size_t k = 0;
	for (size_t i = 0; k < 16; k++) {
		if (hyph && (i == 8 || i == 13 || i == 18 || i == 23)) {
			if (h[i] != '-')
				return false;
			i++;
		}
		int a = hexv(h[i]), c = hexv(h[i + 1]);
		if (a < 0 || c < 0)
			return false;
		b[k] = (unsigned char)(a * 16 + c);
		i += 2;
	}
	snprintf(out, 37, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", b[0], b[1], b[2], b[3],
		 b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
	return true;
}

/* ------------------------------------------------------------------ erreurs, enveloppe */

void mh_station_error_details(mh_ctx *c, int status, const char *code, const char *msg, long retry, json_t *details)
{
	mh_station_error(c, status, code, msg, retry);
	if (!details || c->resp.status != status)
		goto out;
	json_t *b = mh_json_parse_serde(c->resp.body.data, c->resp.body.len);
	if (!b)
		goto out;
	/* b.entry(k).or_insert(v) : une clé déjà présente garde sa valeur */
	const char *k;
	json_t *v;
	json_object_foreach(details, k, v)
	{
		if (!json_object_get(b, k) && json_object_set(b, k, v) != 0) {
			json_decref(b);
			goto out;
		}
	}
	mh_buf_reset(&c->resp.body);
	if (mh_json_dump(b, &c->resp.body) != 0) {
		json_decref(b);
		mh_station_error(c, 500, "internal", "mémoire", -1);
		goto out;
	}
	json_decref(b);
out:
	json_decref(details);
}

int mh_station_instance(mh_ctx *c, mh_db *db, char out[64])
{
	PGresult *r = mh_q(db, SQL_INSTANCE_ID, 0, nullptr, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		mh_station_unavailable(c, r);
		return -1;
	}
	snprintf(out, 64, "%s", PQgetvalue(r, 0, 0));
	PQclear(r);
	return 0;
}

json_t *mh_station_envelope(const char *mp, const char *instance)
{
	return json_pack("{s:s, s:s, s:s, s:s}", "api_version", "1.0", "mountpoint", mp, "hub_instance_id", instance,
			 "time_scale", "UTC");
}

int mh_station_counters(mh_ctx *c, mh_db *db, const char *mp, int64_t out[3])
{
	const char *v[1] = {mp};
	static const unsigned t[1] = {MH_OID_TEXT};
	/* Simple lecture (la ligne existe dès la création de la base) : une lecture de Station
	 * n'attend plus le disque ni le verrou de la ligne. Ligne absente : créée, comme avant. */
	PGresult *r = mh_qt(db, SQL_ST_COUNTERS, 1, v, nullptr, t);
	if (mh_db_ok(r) && PQntuples(r) == 0) {
		PQclear(r);
		r = mh_qt(db, SQL_ST_COUNTERS_INIT, 1, v, nullptr, t);
	}
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		mh_station_unavailable(c, r);
		return -1;
	}
	for (int i = 0; i < 3; i++)
		out[i] = mh_db_i64(r, 0, i);
	PQclear(r);
	return 0;
}

/* ------------------------------------------------------------------ extracteur Station */

void mh_station_free(mh_station *s)
{
	free(s->mountpoint);
	for (size_t i = 0; i < s->nscopes; i++)
		free(s->scopes[i]);
	free(s->scopes);
	memset(s, 0, sizeof *s);
}

/* Tableau text[] rendu par PostgreSQL (« {a,"b c"} ») ; -1 si illisible ou mémoire. */
static int pg_text_array(const char *t, char ***out, size_t *nout)
{
	*out = nullptr;
	*nout = 0;
	size_t n = strlen(t);
	if (n < 2 || t[0] != '{' || t[n - 1] != '}')
		return -1;
	size_t cap = 0;
	char **v = nullptr;
	size_t i = 1;
	if (n == 2)
		return 0;
	while (i < n - 1) {
		mh_buf e;
		mh_buf_init(&e, 0);
		if (t[i] == '"') {
			for (i++; i < n - 1 && t[i] != '"'; i++) {
				if (t[i] == '\\' && i + 1 < n - 1)
					i++;
				mh_buf_putc(&e, t[i]);
			}
			i++;
		} else {
			for (; i < n - 1 && t[i] != ','; i++)
				mh_buf_putc(&e, t[i]);
		}
		if (*nout == cap) {
			size_t nc = cap ? cap * 2 : 8;
			char **nv = realloc(v, nc * sizeof *nv);
			if (!nv) {
				mh_buf_free(&e);
				goto fail;
			}
			v = nv;
			cap = nc;
		}
		if (mh_buf_failed(&e)) {
			mh_buf_free(&e);
			goto fail;
		}
		size_t el;
		char *es = mh_buf_steal(&e, &el);
		if (!es)
			es = strdup("");
		if (!es)
			goto fail;
		v[(*nout)++] = es;
		if (i < n - 1 && t[i] == ',')
			i++;
	}
	*out = v;
	return 0;
fail:
	for (size_t k = 0; k < *nout; k++)
		free(v[k]);
	free(v);
	*nout = 0;
	return -1;
}

static bool peer_loopback(const mh_ctx *c)
{
	if (c->peer_len == 4)
		return c->peer_bin[0] == 127;
	if (c->peer_len == 16) {
		for (size_t i = 0; i < 15; i++)
			if (c->peer_bin[i])
				return false;
		return c->peer_bin[15] == 1;
	}
	return false;
}

bool mh_station_require_vpn(mh_ctx *c)
{
	bool ok = strcmp(c->app->cfg.updates_vpn, "off") == 0;
	if (!ok) {
		/* vpn_allowed : boucle locale ou tunnel, en IPv4 ou en IPv4 projetée (garde.h) */
		mh_vpn v;
		mh_vpn_from_env(&v);
		ok = mh_peer_vpn_allowed(c->peer_bin, c->peer_len, v.subnet);
	}
	if (!ok)
		mh_station_error(c, 403, "vpn_required", "mises à jour servies par le tunnel WireGuard du hub seulement",
				 -1);
	return ok;
}

bool mh_station_require(mh_ctx *c, const mh_station *s, const char *scope)
{
	for (size_t i = 0; i < s->nscopes; i++)
		if (!strcmp(s->scopes[i], scope))
			return true;
	char m[160];
	snprintf(m, sizeof m, "portée %s absente du jeton", scope);
	mh_station_error(c, 403, "scope_missing", m, -1);
	return false;
}

static bool contains(const char *s, size_t n, const char *lit)
{
	size_t l = strlen(lit);
	for (size_t i = 0; i + l <= n; i++)
		if (!memcmp(s + i, lit, l))
			return true;
	return false;
}

/* Empreinte d'avant src/jeton_rapide.h remplacée, au premier usage réussi. Le jeton vient d'être vérifié : un échec ici ne
 * refuse rien, la conversion se refera. Rien n'est écrit si le jeton a changé ou vient d'être révoqué. */
static void convertir(mh_db *db, const char *id, const char *secret, const char *ancienne)
{
	char neuve[MH_PHC_MAX];
	if (mh_jeton_empreinte(secret, 32, neuve) != 0)
		return;
	const char *v[3] = {id, neuve, ancienne};
	static const unsigned t[3] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT};
	PGresult *r = mh_qt(db,
			    "UPDATE station_tokens SET secret_hash = $2 WHERE token_id = $1 AND secret_hash = $3 AND revoked_at IS NULL", 3, v,
			    nullptr, t);
	if (!mh_db_ok(r))
		mh_warn("jeton de Station : empreinte non convertie (%s)", PQresultErrorMessage(r));
	PQclear(r);
}

int mh_station_auth(mh_ctx *c, mh_db *db, mh_station *s)
{
	memset(s, 0, sizeof *s);
	static const char unauth[] = "jeton de station refusé";
	if (c->transport == MH_TRANSPORT_PLAIN && strcmp(c->app->cfg.station_plain_http, "any") != 0 &&
	    !peer_loopback(c)) {
		mh_station_error(c, 403, "https_required", "HTTPS obligatoire pour l'API des stations", -1);
		return -1;
	}
	const mh_slice q = c->req->query;
	if (q.p && (contains(q.p, q.n, "token=") || contains(q.p, q.n, "st1."))) {
		mh_station_error(c, 401, "token_in_url", unauth, -1);
		return -1;
	}
	const mh_slice *h = mh_header_str(c, "authorization");
	if (!h || h->n < 7 || memcmp(h->p, "Bearer ", 7) != 0) {
		mh_station_error(c, 401, "token_missing", unauth, -1);
		return -1;
	}
	/* trim() : la valeur est en ASCII visible, espaces et tabulations seulement */
	const char *t = h->p + 7;
	size_t tn = h->n - 7;
	while (tn && (*t == ' ' || *t == '\t')) {
		t++;
		tn--;
	}
	while (tn && (t[tn - 1] == ' ' || t[tn - 1] == '\t'))
		tn--;
	const char *id, *secret;
	if (!mh_station_token_parse(t, tn, &id, &secret)) {
		mh_station_error(c, 401, "token_format", unauth, -1);
		return -1;
	}
	memcpy(s->token_id, id, 12);
	s->token_id[12] = '\0';
	const char *v[1] = {s->token_id};
	static const unsigned ty[1] = {MH_OID_TEXT};
	PGresult *r = mh_qt(db, SQL_ST_AUTH, 1, v, nullptr, ty);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		return -1;
	}
	if (PQntuples(r) != 1) {
		PQclear(r);
		mh_station_error(c, 401, "token_unknown", unauth, -1);
		return -1;
	}
	if (mh_db_bool(r, 0, 3)) {
		PQclear(r);
		mh_station_error(c, 401, "token_revoked", unauth, -1);
		return -1;
	}
	if (mh_db_bool(r, 0, 4)) {
		PQclear(r);
		mh_station_error(c, 401, "token_expired", unauth, -1);
		return -1;
	}
	mh_jeton_verdict verdict = mh_jeton_verifier(secret, 32, PQgetvalue(r, 0, 1), (size_t)PQgetlength(r, 0, 1));
	if (verdict == MH_JETON_FAUX) {
		PQclear(r);
		mh_station_error(c, 401, "token_unknown", unauth, -1);
		return -1;
	}
	char key[32];
	snprintf(key, sizeof key, "st:%s", s->token_id);
	double per_min = c->app->cfg.station_quota_per_min;
	uint64_t wait = mh_limiter_check(mh_station_limiter(), key, per_min, mh_now_s());
	if (wait) {
		PQclear(r);
		mh_buf m;
		mh_buf_init(&m, 0);
		mh_buf_puts(&m, "quota de ");
		mh_f64_display(per_min, &m);
		mh_buf_puts(&m, " requêtes par minute atteint pour ce jeton");
		mh_station_error(c, 429, "quota_exceeded", mh_buf_failed(&m) ? "quota atteint" : m.data, (long)wait);
		mh_buf_free(&m);
		return -1;
	}
	if (verdict == MH_JETON_BON_ANCIEN)
		convertir(db, s->token_id, secret, PQgetvalue(r, 0, 1));
	bool touch = mh_db_bool(r, 0, 5);
	if (!(s->mountpoint = strdup(PQgetvalue(r, 0, 0))) || pg_text_array(PQgetvalue(r, 0, 2), &s->scopes, &s->nscopes)) {
		PQclear(r);
		mh_station_free(s);
		mh_station_error(c, 500, "internal", "mémoire", -1);
		return -1;
	}
	PQclear(r);
	if (touch)
		PQclear(mh_qt(db, SQL_ST_AUTH_TOUCH, 1, v, nullptr, ty));
	return 0;
}

/* ------------------------------------------------------------------ AC (tls::public_info) */

static int b64v(unsigned char ch)
{
	return ch >= 'A' && ch <= 'Z' ? ch - 'A' : ch >= 'a' && ch <= 'z' ? ch - 'a' + 26 : ch >= '0' && ch <= '9' ? ch - '0' + 52
	       : ch == '+'						      ? 62
	       : ch == '/'						      ? 63
										      : -1;
}

/* base64 STANDARD (crate base64 0.22 : bourrage canonique, bits de fin nuls) ; -1 si refusé. */
int mh_b64_std_decode(const char *src, size_t n, mh_buf *out)
{
	const unsigned char *s = (const unsigned char *)src;
	if (n % 4)
		return -1;
	for (size_t i = 0; i < n; i += 4) {
		int v[4], pad = 0;
		for (int k = 0; k < 4; k++) {
			if (s[i + (size_t)k] == '=') {
				if (i + 4 != n || k < 2)
					return -1;
				pad++;
				v[k] = 0;
			} else {
				if (pad)
					return -1;
				v[k] = b64v(s[i + (size_t)k]);
				if (v[k] < 0)
					return -1;
			}
		}
		if ((pad == 1 && (v[2] & 3)) || (pad == 2 && (v[1] & 15)))
			return -1;
		unsigned char o[3] = {(unsigned char)(v[0] << 2 | v[1] >> 4), (unsigned char)((v[1] & 15) << 4 | v[2] >> 2),
				      (unsigned char)((v[2] & 3) << 6 | v[3])};
		mh_buf_put(out, (const char *)o, (size_t)(3 - pad));
	}
	return 0;
}

/* Fichier texte entier (UTF-8 valide, comme read_to_string) ; alloué, ou nullptr. */
char *mh_read_text(const char *dir, const char *name, size_t *len)
{
	char p[1024];
	if (snprintf(p, sizeof p, "%s/%s", dir, name) >= (int)sizeof p)
		return nullptr;
	FILE *f = fopen(p, "rb");
	if (!f)
		return nullptr;
	mh_buf b;
	mh_buf_init(&b, (size_t)64 * 1024 * 1024);
	char tmp[8192];
	size_t k;
	while ((k = fread(tmp, 1, sizeof tmp, f)) > 0)
		mh_buf_put(&b, tmp, k);
	bool err = ferror(f) != 0;
	fclose(f);
	if (err || mh_buf_failed(&b) || !mh_utf8_valid(b.data ? b.data : "", b.len)) {
		mh_buf_free(&b);
		return nullptr;
	}
	char *s = mh_buf_steal(&b, len);
	return s ? s : strdup("");
}

bool mh_tls_public_info(const mh_config *cfg, char **ca, size_t *cal, char fp[100])
{
	bool has;
	mh_tls_meta m;
	bool ok = mh_tls_public(cfg->tls_dir, ca, cal, fp, &has, &m);
	mh_tls_meta_free(&m);
	return ok;
}

/* ------------------------------------------------------------------ clé de publication */

/* Gabarit PKCS#8 v2 d'Ed25519 de ring (Ed25519KeyPair::generate_pkcs8, relevé sur un fichier écrit
 * par le hub Rust) : graine en 16, clé publique ([1] IMPLICIT BIT STRING) en 51. ring ne lit que
 * cette forme (DER minimal, version 1, clé publique présente). */
static const unsigned char PKCS8_HEAD[16] = {0x30, 0x51, 0x02, 0x01, 0x01, 0x30, 0x05, 0x06,
					     0x03, 0x2b, 0x65, 0x70, 0x04, 0x22, 0x04, 0x20};
static const unsigned char PKCS8_MID[3] = {0x81, 0x21, 0x00};
#define PKCS8_LEN 83

static int ed25519_public(const unsigned char seed[32], unsigned char pub[32])
{
	EVP_PKEY *k = EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, nullptr, seed, 32);
	size_t pl = 32;
	int rc = k && EVP_PKEY_get_raw_public_key(k, pub, &pl) == 1 && pl == 32 ? 0 : -1;
	EVP_PKEY_free(k);
	return rc;
}

/* Ed25519KeyPair::from_pkcs8 : graine et clé publique, -1 si refusée. */
static int pkcs8_read(const unsigned char *b, size_t n, unsigned char seed[32], unsigned char pub[32])
{
	if (n != PKCS8_LEN || memcmp(b, PKCS8_HEAD, 16) || memcmp(b + 48, PKCS8_MID, 3))
		return -1;
	memcpy(seed, b + 16, 32);
	if (ed25519_public(seed, pub) != 0 || CRYPTO_memcmp(pub, b + 51, 32) != 0)
		return -1;
	return 0;
}

static int read_file(const char *path, unsigned char *buf, size_t cap, size_t *n)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -1;
	*n = 0;
	for (;;) {
		if (*n == cap) { /* plus long que prévu : refusé plus loin par la longueur */
			unsigned char extra;
			ssize_t k = read(fd, &extra, 1);
			if (k > 0)
				*n = cap + 1;
			break;
		}
		ssize_t k = read(fd, buf + *n, cap - *n);
		if (k < 0 && errno == EINTR)
			continue;
		if (k < 0) {
			close(fd);
			return -1;
		}
		if (k == 0)
			break;
		*n += (size_t)k;
	}
	close(fd);
	return 0;
}

/* updates::signing_key : graine (si `seed_out`) et clé publique de `dir/signing.key`, créée (0600)
 * si absente. */
int mh_upd_signing_key(const char *dir, unsigned char *seed_out, unsigned char pub[32])
{
	char p[1024];
	if (snprintf(p, sizeof p, "%s/signing.key", dir) >= (int)sizeof p)
		return -1;
	unsigned char b[PKCS8_LEN + 1], seed[32];
	size_t n;
	int rc = -1;
	if (read_file(p, b, sizeof b - 1, &n) == 0) {
		rc = pkcs8_read(b, n, seed, pub);
		if (rc != 0)
			mh_warn("mises à jour : clé de signature illisible : %s", p);
		goto out;
	}
	if (errno != ENOENT)
		goto out;
	/* create_dir_all puis création exclusive */
	char d[1024];
	snprintf(d, sizeof d, "%s", dir);
	for (char *q = d + 1; *q; q++)
		if (*q == '/') {
			*q = '\0';
			if (mkdir(d, 0777) != 0 && errno != EEXIST)
				goto out;
			*q = '/';
		}
	if (mkdir(d, 0777) != 0 && errno != EEXIST)
		goto out;
	if (RAND_bytes(seed, 32) != 1 || ed25519_public(seed, pub) != 0)
		goto out;
	memcpy(b, PKCS8_HEAD, 16);
	memcpy(b + 16, seed, 32);
	memcpy(b + 48, PKCS8_MID, 3);
	memcpy(b + 51, pub, 32);
	/* Écrite à côté, mise sur le disque, puis posée d'un coup sous son nom (link : création
	 * exclusive, comme avant). Une coupure ou un disque plein ne laisse jamais une clé tronquée,
	 * qui bloquerait toute publication jusqu'à son retrait à la main. */
	char t[1100];
	snprintf(t, sizeof t, "%s.%ld.tmp", p, (long)getpid());
	unlink(t);
	int fd = open(t, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0)
		goto out;
	size_t w = 0;
	while (w < PKCS8_LEN) {
		ssize_t k = write(fd, b + w, PKCS8_LEN - w);
		if (k < 0 && errno == EINTR)
			continue;
		if (k <= 0)
			break;
		w += (size_t)k;
	}
	bool ecrit = w == PKCS8_LEN && fsync(fd) == 0;
	if (close(fd) != 0)
		ecrit = false;
	if (ecrit && link(t, p) == 0)
		rc = 0;
	unlink(t);
out:
	if (rc == 0 && seed_out)
		memcpy(seed_out, seed, 32);
	OPENSSL_cleanse(b, sizeof b);
	OPENSSL_cleanse(seed, sizeof seed);
	return rc;
}


static int cmpstr(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

/* updates::recover_rotation */
static void recover_rotation(const char *dir, const char *declared)
{
	unsigned char cur[32];
	char curs[64];
	if (mh_upd_signing_key(dir, nullptr, cur) != 0)
		return;
	mh_upd_key_string(cur, curs);
	DIR *dd = opendir(dir);
	if (!dd)
		return;
	char **names = nullptr;
	size_t nn = 0, cap = 0;
	struct dirent *e;
	while ((e = readdir(dd))) {
		if (strncmp(e->d_name, "signing.key.new-", 16) != 0)
			continue;
		if (nn == cap) {
			size_t nc = cap ? cap * 2 : 8;
			char **nv = realloc(names, nc * sizeof *nv);
			if (!nv)
				break;
			names = nv;
			cap = nc;
		}
		if (!(names[nn] = strdup(e->d_name)))
			break;
		nn++;
	}
	closedir(dd);
	if (nn)
		qsort(names, nn, sizeof *names, cmpstr);
	bool changed = false;
	for (size_t i = 0; i < nn; i++) {
		char p[1024], ks[64] = "";
		snprintf(p, sizeof p, "%s/%s", dir, names[i]);
		unsigned char b[PKCS8_LEN + 1], seed[32], pub[32];
		size_t n;
		bool have = read_file(p, b, sizeof b - 1, &n) == 0 && pkcs8_read(b, n, seed, pub) == 0;
		OPENSSL_cleanse(b, sizeof b);
		OPENSSL_cleanse(seed, sizeof seed);
		if (have)
			mh_upd_key_string(pub, ks);
		if (!changed && declared && strcmp(declared, curs) != 0 && have && !strcmp(ks, declared)) {
			/* commit_rotation : ancienne gardée par un lien dur, nouvelle renommée */
			char c0[1024], prev[1024];
			snprintf(c0, sizeof c0, "%s/signing.key", dir);
			snprintf(prev, sizeof prev, "%s/signing.key.prev-%s", dir, names[i] + 16);
			if (link(c0, prev) != 0) {
				mh_warn("mises à jour : reprise d'un changement de clé : ancienne clé non conservée");
				break;
			}
			if (rename(p, c0) != 0) {
				unlink(prev);
				mh_warn("mises à jour : reprise d'un changement de clé : nouvelle clé non installée");
				break;
			}
			changed = true;
			mh_warn("clé de publication déclarée mise en service au démarrage");
		} else {
			unlink(p);
		}
	}
	for (size_t i = 0; i < nn; i++)
		free(names[i]);
	free(names);
}

static pthread_mutex_t key_mu = PTHREAD_MUTEX_INITIALIZER;
static char *public_key_cache;

char *mh_updates_public_key(mh_ctx *c, mh_db *db)
{
	pthread_mutex_lock(&key_mu);
	char *k = public_key_cache ? strdup(public_key_cache) : nullptr;
	pthread_mutex_unlock(&key_mu);
	if (k)
		return k;
	PGresult *r = mh_q(db, SQL_UPD_DECLARED_KEY, 0, nullptr, nullptr);
	char *declared = mh_db_ok(r) && PQntuples(r) == 1 && !PQgetisnull(r, 0, 0) ? strdup(PQgetvalue(r, 0, 0)) : nullptr;
	PQclear(r);
	const char *dir = c->app->cfg.updates_dir;
	/* Seulement si aucun changement de clé ni aucune publication n'est en cours (try_lock). */
	if (pthread_mutex_trylock(&mh_upd_rotation) == 0) {
		recover_rotation(dir, declared);
		pthread_mutex_unlock(&mh_upd_rotation);
	}
	free(declared);
	unsigned char pub[32];
	char ks[64];
	if (mh_upd_signing_key(dir, nullptr, pub) != 0)
		return nullptr;
	mh_upd_key_string(pub, ks);
	pthread_mutex_lock(&key_mu);
	if (!public_key_cache)
		public_key_cache = strdup(ks);
	pthread_mutex_unlock(&key_mu);
	return strdup(ks);
}

pthread_mutex_t mh_upd_rotation = PTHREAD_MUTEX_INITIALIZER;

void mh_upd_cache_set(const char *key)
{
	pthread_mutex_lock(&key_mu);
	char *k = key ? strdup(key) : nullptr;
	if (k || !key) {
		free(public_key_cache);
		public_key_cache = k;
	}
	pthread_mutex_unlock(&key_mu);
}

json_t *mh_updates_key_rotations(mh_db *db)
{
	json_t *a = json_array();
	PGresult *r = mh_q(db, SQL_UPD_KEY_ROTATIONS, 0, nullptr, nullptr);
	if (a && mh_db_ok(r))
		for (int i = 0; i < PQntuples(r); i++) {
			json_t *v = mh_json_parse_serde(PQgetvalue(r, i, 0), (size_t)PQgetlength(r, i, 0));
			if (v && json_array_append_new(a, v) != 0) {
				json_decref(a);
				a = nullptr;
				break;
			}
		}
	PQclear(r);
	return a;
}

/* ------------------------------------------------------------------ preuve d'appairage (contrat 20) */

bool mh_pairing_parse_pub(const char *s, size_t n, unsigned char out[32])
{
	if (n < 8 || memcmp(s, "ed25519:", 8) != 0)
		return false;
	mh_buf b;
	mh_buf_init(&b, 64);
	bool ok = mh_b64_std_decode(s + 8, n - 8, &b) == 0 && !mh_buf_failed(&b) && b.len == 32;
	if (ok)
		memcpy(out, b.data, 32);
	mh_buf_free(&b);
	return ok;
}

static void sha256_hex(const char *b, size_t n, char out[65])
{
	unsigned char d[32];
	unsigned int dl = 32;
	if (EVP_Digest(n ? b : "", n, d, &dl, EVP_sha256(), nullptr) != 1)
		memset(d, 0, sizeof d);
	for (size_t i = 0; i < 32; i++)
		snprintf(out + 2 * i, 3, "%02x", d[i]);
}

/* Valeur d'en-tête ASCII sans les blancs de str::trim (ASCII : espaces, tabulations). */
static bool header_trim(const mh_ctx *c, const char *name, const char **p, size_t *n)
{
	const mh_slice *v = mh_header_str(c, name);
	if (!v)
		return false;
	*p = v->p;
	*n = v->n;
	while (*n && (**p == ' ' || **p == '\t')) {
		(*p)++;
		(*n)--;
	}
	while (*n && ((*p)[*n - 1] == ' ' || (*p)[*n - 1] == '\t'))
		(*n)--;
	return true;
}

const char *mh_pairing_verify(const mh_ctx *c, const unsigned char pub[32], const char *method, const char *path,
			      const char *body, size_t blen)
{
	const char *tp, *sp;
	size_t tn, sn;
	int64_t t = 0;
	bool ok = header_trim(c, "x-pairing-time", &tp, &tn);
	if (ok) { /* i64::from_str */
		size_t i = 0;
		bool neg = false;
		if (tn && (tp[0] == '+' || tp[0] == '-')) {
			neg = tp[0] == '-';
			i = 1;
		}
		ok = i < tn;
		for (; ok && i < tn; i++)
			ok = tp[i] >= '0' && tp[i] <= '9' && !ckd_mul(&t, t, (int64_t)10) &&
			     !(neg ? ckd_sub(&t, t, (int64_t)(tp[i] - '0')) : ckd_add(&t, t, (int64_t)(tp[i] - '0')));
	}
	if (!ok)
		return "X-Pairing-Time absent";
	int64_t now, d;
	int32_t ns;
	mh_now_utc(&now, &ns);
	/* now.abs_diff(t) > 120 (sans débordement) */
	if (ckd_sub(&d, now, t) || d > 120 || d < -120)
		return "horloge de la Station décalée de plus de 2 min";
	mh_buf sig;
	mh_buf_init(&sig, 4096);
	if (!header_trim(c, "x-pairing-signature", &sp, &sn) || mh_b64_std_decode(sp, sn, &sig) != 0 ||
	    mh_buf_failed(&sig)) {
		mh_buf_free(&sig);
		return "X-Pairing-Signature absente";
	}
	char h[65];
	sha256_hex(body, blen, h);
	mh_buf msg;
	mh_buf_init(&msg, 0);
	mh_buf_putf(&msg, "rtkc-pairing-v1 %s %s %" PRId64 " %s", method, path, t, h);
	bool good = false;
	EVP_PKEY *k = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr, pub, 32);
	EVP_MD_CTX *m = EVP_MD_CTX_new();
	if (k && m && !mh_buf_failed(&msg) && sig.len == 64 && EVP_DigestVerifyInit(m, nullptr, nullptr, nullptr, k) == 1)
		good = EVP_DigestVerify(m, (const unsigned char *)sig.data, sig.len, (const unsigned char *)msg.data,
					msg.len) == 1;
	EVP_MD_CTX_free(m);
	EVP_PKEY_free(k);
	mh_buf_free(&sig);
	mh_buf_free(&msg);
	return good ? nullptr : "signature invalide";
}

static bool hexdigit(char ch)
{
	return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F');
}

/* Le nonce est la base64 canonique de 16 octets. */
static bool nonce_ok(const char *s)
{
	mh_buf b;
	mh_buf_init(&b, 64);
	bool ok = mh_b64_std_decode(s, strlen(s), &b) == 0 && !mh_buf_failed(&b) && b.len == 16;
	mh_buf_free(&b);
	return ok; /* décodage strict (bourrage et bits de fin) : la réencodage rend le même texte */
}

int mh_pairing_code(const char *ca_fp, const char *station_pub, const char *station_nonce, const char *hub_nonce,
		    char out[10])
{
	char fp[65];
	size_t n = strlen(ca_fp);
	if (n == 95) {
		size_t k = 0;
		for (size_t i = 0; i < 95; i += 3) {
			if (!hexdigit(ca_fp[i]) || !hexdigit(ca_fp[i + 1]) || (i + 2 < 95 && ca_fp[i + 2] != ':'))
				return -1;
			fp[k++] = ca_fp[i];
			fp[k++] = ca_fp[i + 1];
		}
		fp[64] = '\0';
	} else if (n == 64) {
		for (size_t i = 0; i < 64; i++)
			if (!hexdigit(ca_fp[i]))
				return -1;
		memcpy(fp, ca_fp, 65);
	} else {
		return -1;
	}
	unsigned char pk[32];
	if (!mh_pairing_parse_pub(station_pub, strlen(station_pub), pk) || !nonce_ok(station_nonce) || !nonce_ok(hub_nonce))
		return -1;
	for (size_t i = 0; i < 64; i++)
		if (fp[i] >= 'A' && fp[i] <= 'F')
			fp[i] = (char)(fp[i] - 'A' + 'a');
	mh_buf m;
	mh_buf_init(&m, 0);
	mh_buf_putf(&m, "rtkc-pairing-v1\n%s\n%s\n%s\n%s", fp, station_pub, station_nonce, hub_nonce);
	unsigned char d[32];
	unsigned int dl = 32;
	bool ok = !mh_buf_failed(&m) && EVP_Digest(m.data, m.len, d, &dl, EVP_sha256(), nullptr) == 1;
	mh_buf_free(&m);
	if (!ok)
		return -1;
	uint64_t bits = 0;
	for (size_t i = 0; i < 5; i++)
		bits = (bits << 8) | d[i];
	static const char CROCKFORD[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
	char s8[8];
	for (int i = 7; i >= 0; i--)
		s8[7 - i] = CROCKFORD[(bits >> (i * 5)) & 31];
	snprintf(out, 10, "%.4s-%.4s", s8, s8 + 4);
	return 0;
}
