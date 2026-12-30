/*
 * Decipede côté firmware (crates/hub/src/api/decipede.rs : config, telemetry, firmware_manifest,
 * firmware_file, avec token_ok, paired_base, build_config, telemetry_doc, decipede_findings) :
 * routes appelées par la station Decipede avec le jeton de réseau dans le chemin.
 */
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <openssl/evp.h>

#include "chrono.h"
#include "comptes.h"
#include "age_telemetrie.h"
#include "decipede_position.h"
#include "gnss_codec/gc_geo.h"
#include "json.h"
#include "log.h"
#include "mh_auth.h"
#include "outils_routes.h"
#include "query.h"
#include "quotas.h"
#include "routes.h"
#include "routes_bases.h"
#include "routes_upd.h"
#include "sql_rust.h"
#include "station.h"
#include "text.h"

#include "mh_common.h"

#define CONFIG_MAX_BYTES 4096
#define TELEMETRY_MAX_BYTES (8 * 1024)
#define SURVEY_S 300
#define PER_MIN 300.0

static void not_found(mh_ctx *c)
{
	mh_resp_text(c, 404, nullptr, "", 0);
}

static void err(mh_ctx *c, int status, const char *code, const char *msg)
{
	mh_resp_json(c, status, json_pack("{s:s, s:s}", "code", code, "error", msg));
}

static double mono(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

/* refused (plain_refused) puis over_quota : vrai si une réponse est écrite. */
static bool gate(mh_ctx *c)
{
	const char *mode = c->app->cfg.station_plain_http ? c->app->cfg.station_plain_http : "";
	bool loop = c->peer_len == 4 ? c->peer_bin[0] == 127
				     : c->peer_len == 16 && !memcmp(c->peer_bin, "\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\1", 16);
	if (c->transport == MH_TRANSPORT_PLAIN && strcmp(mode, "any") != 0 && !loop) {
		not_found(c);
		return true;
	}
	char ip[64], key[80];
	mh_client_ip_text(c, ip);
	snprintf(key, sizeof key, "dcp:%s", ip);
	uint64_t wait = mh_limiter_check(mh_limiter(), key, PER_MIN, mono());
	if (wait) {
		err(c, 429, "quota_exceeded", "trop de requêtes depuis cette adresse");
		char w[32];
		snprintf(w, sizeof w, "%" PRIu64, wait);
		mh_resp_header(&c->resp, "retry-after", w);
		return true;
	}
	return false;
}

/* token_ok : jeton courant, ou précédent pendant la grâce ; -1 : erreur de base (non trouvé). */
static int token_ok(mh_db *db, const char *t, size_t n)
{
	if (n < 16 || n > 64)
		return 0;
	for (size_t i = 0; i < n; i++) {
		char ch = t[i];
		if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z')))
			return 0;
	}
	PGresult *r = mh_q(db, SQL_DCF_TOKEN, 0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		PQclear(r);
		return -1;
	}
	int ok = 0;
	if (PQntuples(r) == 1) {
		const char *cur = PQgetvalue(r, 0, 0);
		if (mh_password_verify(t, n, cur, strlen(cur), 0)) {
			ok = 1;
		} else if (!PQgetisnull(r, 0, 1) && !PQgetisnull(r, 0, 2)) {
			int64_t us, nus;
			struct timespec now;
			clock_gettime(CLOCK_REALTIME, &now);
			nus = (int64_t)now.tv_sec * 1000000 + now.tv_nsec / 1000;
			if (mh_pg_ts_epoch_us(PQgetvalue(r, 0, 2), &us) && us > nus) {
				const char *p = PQgetvalue(r, 0, 1);
				ok = mh_password_verify(t, n, p, strlen(p), 0) ? 1 : 0;
			}
		}
	}
	PQclear(r);
	return ok;
}

/* hardware_id : trim, minuscules ASCII, 16 hexadécimaux. */
static bool hardware_id(const char *s, size_t n, char out[17])
{
	size_t a, l;
	mh_trim_unicode(s, n, &a, &l);
	if (l != 16)
		return false;
	for (size_t i = 0; i < 16; i++) {
		char ch = s[a + i];
		if (ch >= 'A' && ch <= 'Z')
			ch = (char)(ch + 32);
		if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f')))
			return false;
		out[i] = ch;
	}
	out[16] = '\0';
	return true;
}

/* Extracteurs : Path(token), Query(b) ; puis refused, quota, jeton, identifiant matériel.
 * nullptr si une réponse est écrite. */
static mh_db *begin(mh_ctx *c, const char **tok, size_t *tl, char id[17], bool need_id)
{
	if (!(*tok = mh_bases_path(c, "token", tl)))
		return nullptr;
	mh_qfield q[1] = {{.name = "b", .type = MH_Q_STR}};
	if (need_id && mh_query(c, q, 1) != 0) {
		mh_qfields_free(q, 1);
		return nullptr;
	}
	if (gate(c)) {
		mh_qfields_free(q, 1);
		return nullptr;
	}
	mh_db *db = mh_db_or_500(c);
	if (!db) {
		mh_qfields_free(q, 1);
		return nullptr;
	}
	if (token_ok(db, *tok, *tl) != 1) {
		not_found(c);
		goto fail;
	}
	if (need_id && !(q[0].present && hardware_id(q[0].s, q[0].len, id))) {
		err(c, 400, "hardware_id", "paramètre b : identifiant matériel (16 hexadécimaux)");
		goto fail;
	}
	mh_qfields_free(q, 1);
	return db;
fail:
	mh_qfields_free(q, 1);
	mh_db_release(c->app->db, db);
	return nullptr;
}

/* paired_base : base associée, sinon station enregistrée comme « vue ». 1, 0, ou -1 (503 écrit). */
static int paired_base(mh_ctx *c, mh_db *db, const char *id, PGresult **out)
{
	const char *v[1] = {id};
	static const unsigned t[1] = {MH_OID_TEXT};
	PGresult *r = mh_qt(db, SQL_DECIPEDE_BASE_POINT, 1, v, nullptr, t);
	if (!mh_db_ok(r))
		goto fail;
	if (PQntuples(r) == 1) {
		*out = r;
		return 1;
	}
	PQclear(r);
	char ip[64];
	mh_client_ip_text(c, ip);
	const char *v2[2] = {id, ip};
	static const unsigned t2[2] = {MH_OID_TEXT, MH_OID_TEXT};
	r = mh_qt(db, SQL_DCF_SEEN, 2, v2, nullptr, t2);
	if (!mh_db_ok(r))
		goto fail;
	PQclear(r);
	err(c, 404, "not_paired", "station vue, pas encore associée à une base");
	return 0;
fail:
	PQclear(r);
	mh_error("decipede : base de données");
	mh_resp_text(c, 503, nullptr, "", 0);
	return -1;
}

static json_t *u64_or(const json_t *s, const char *k, json_int_t d)
{
	const json_t *v = json_object_get(s, k);
	return json_integer(json_is_integer(v) && json_integer_value(v) >= 0 ? json_integer_value(v) : d);
}

static double r9(double v, double f)
{
	return round(v * f) / f;
}

/* GET /api/v1/decipede/{token}/config.json?b=<id> */
void mh_h_decipede_config(mh_ctx *c)
{
	const char *tok;
	size_t tl;
	char id[17];
	mh_db *db = begin(c, &tok, &tl, id, true);
	if (!db)
		return;
	PGresult *b = nullptr;
	json_t *cfg = nullptr;
	mh_buf body, hub;
	mh_buf_init(&body, 0);
	mh_buf_init(&hub, 0);
	if (paired_base(c, db, id, &b) != 1)
		goto out;
	const char *mp = PQgetvalue(b, 0, 0);
	if (PQgetisnull(b, 0, 2) || PQgetisnull(b, 0, 3)) {
		err(c, 409, "no_source", "la base n'a pas d'identifiants de source (base distante ?)");
		goto out;
	}
	json_t *settings = mh_upd_val(b, 0, 8);
	const mh_config *cf = &c->app->cfg;
	char *hub_url = mh_station_base_url(cf);
	/* public_caster : HUB_PUBLIC_CASTER_HOST, sinon l'hôte de HUB_PUBLIC_URL, sinon CASTER_HOST */
	char host[512];
	if (cf->public_caster_host) {
		snprintf(host, sizeof host, "%s", cf->public_caster_host);
	} else {
		host[0] = '\0';
		const char *pu = cf->public_url ? strstr(cf->public_url, "://") : nullptr;
		if (pu) {
			pu += 3;
			size_t k = 0;
			while (pu[k] && pu[k] != '/' && pu[k] != ':' && k < sizeof host - 1) {
				host[k] = pu[k];
				k++;
			}
			host[k] = '\0';
		}
		if (!host[0])
			snprintf(host, sizeof host, "%s", cf->caster_host);
	}
	int port = cf->has_public_caster_port ? cf->public_caster_port : cf->caster_port;
	char tu[1200];
	snprintf(tu, sizeof tu, "%s/api/v1/decipede/%.*s/telemetry?b=%s", hub_url ? hub_url : "", (int)tl, tok, id);
	const json_t *mw = json_object_get(settings, "maint_window");
	const json_t *ntp = json_object_get(settings, "ntp_server");
	cfg = json_pack("{s:s, s:i, s:s, s:s, s:s, s:s, s:i, s:o, s:o, s:o, s:s, s:b}", "ntrip_server", host, "ntrip_port", port,
			"ntrip_mountpoint", mp, "ntrip_user", PQgetvalue(b, 0, 2), "ntrip_password", PQgetvalue(b, 0, 3),
			"telemetry_url", tu, "rtcm_interval", 1, "signal_group", u64_or(settings, "signal_group", 2),
			"ota_interval_h", u64_or(settings, "ota_interval_h", 6), "download_jitter_s",
			u64_or(settings, "download_jitter_s", 3600), "maint_window",
			json_is_string(mw) ? json_string_value(mw) : "02:00-04:00", "ntp_server",
			json_is_boolean(ntp) ? json_is_true(ntp) : 0);
	json_decref(settings);
	/* Propre au hub C : position contrôlée et ramenée à l'antenne, sinon relevé (decipede_position.h). */
	double xyz[3];
	bool fixed = mh_dp_lire(b, 0, 4, 10, xyz) == MH_DP_FIXE;
	if (cfg && fixed) {
		gc_ecef p = {xyz[0], xyz[1], xyz[2]};
		gc_llh l = gc_ecef_to_llh(p);
		/* Geodetic::from_ecef (radians) puis to_degrees */
		double lat = gc_to_degrees(gc_to_radians(l.lat)), lon = gc_to_degrees(gc_to_radians(l.lon));
		json_object_set_new(cfg, "base_mode", json_string("fixed"));
		json_object_set_new(cfg, "base_lat", json_real(r9(lat, 1e9)));
		json_object_set_new(cfg, "base_lon", json_real(r9(lon, 1e9)));
		json_object_set_new(cfg, "base_alt", json_real(r9(l.h, 1e4)));
	} else if (cfg) {
		json_object_set_new(cfg, "base_mode", json_string("time"));
		json_object_set_new(cfg, "base_duration", json_integer(SURVEY_S));
		json_object_set_new(cfg, "base_pdop", json_integer(2));
	}
	char fw[1200];
	snprintf(fw, sizeof fw, "%s/firmware.json", cf->decipede_dir);
	mh_buf probe;
	mh_buf_init(&probe, 0);
	bool firmware = mh_upd_read_file(fw, &probe) == 0;
	mh_buf_free(&probe);
	if (cfg && firmware) {
		char fu[1200];
		snprintf(fu, sizeof fu, "%s/api/v1/decipede/%.*s/firmware.json", hub_url ? hub_url : "", (int)tl, tok);
		json_object_set_new(cfg, "firmware_url", json_string(fu));
	}
	free(hub_url);
	if (!cfg || mh_json_dump(cfg, &body) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto out;
	}
	if (body.len > CONFIG_MAX_BYTES) {
		mh_error("decipede %s : configuration de %zu octets (> 4096)", mp, body.len);
		mh_resp_text(c, 500, nullptr, "", 0);
		goto out;
	}
	unsigned char d[32];
	unsigned int dl = 32;
	if (EVP_Digest(body.data, body.len, d, &dl, EVP_sha256(), nullptr) != 1)
		memset(d, 0, sizeof d);
	char etag[32];
	etag[0] = '"';
	for (int k = 0; k < 12; k++)
		snprintf(etag + 1 + 2 * k, 3, "%02x", d[k]);
	snprintf(etag + 25, sizeof etag - 25, "\"");
	const char *gen = PQgetvalue(b, 0, 9);
	const char *bm = json_string_value(json_object_get(cfg, "base_mode"));
	const char *v[5] = {mp, id, gen, bm ? bm : "time", etag};
	static const unsigned t[5] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT};
	PQclear(mh_qt(db, SQL_DCF_SERVED, 5, v, nullptr, t)); /* erreur ignorée (let _ =) */
	const mh_slice *inm = mh_header_str(c, "if-none-match");
	if (inm && inm->n == strlen(etag) && !memcmp(inm->p, etag, inm->n)) {
		mh_resp_text(c, 304, nullptr, "", 0);
		goto out;
	}
	mh_resp_text(c, 200, "application/json", body.data, body.len);
	mh_resp_header(&c->resp, "cache-control", "no-store");
	mh_resp_header(&c->resp, "etag", etag);
out:
	json_decref(cfg);
	PQclear(b);
	mh_buf_free(&body);
	mh_buf_free(&hub);
	mh_db_release(c->app->db, db);
}

static json_t *jf(const json_t *t, const char *k)
{
	const json_t *v = json_object_get(t, k);
	return json_is_number(v) ? json_real(json_number_value(v)) : json_null();
}

static json_t *js(const json_t *t, const char *k)
{
	const json_t *v = json_object_get(t, k);
	return json_is_string(v) ? json_stringn(json_string_value(v), json_string_length(v)) : json_null();
}

static void heure_decipede(const json_t *t, struct timespec now, int64_t *sec, int32_t *nano)
{
	int64_t os = (int64_t)now.tv_sec;
	int32_t ons = (int32_t)now.tv_nsec;
	const json_t *ts = json_object_get(t, "ts");
	if (json_is_integer(ts)) {
		int64_t s = json_integer_value(ts);
		char probe[64];
		if (mh_chrono_ser(s, 0, probe)) {
			os = s;
			ons = 0;
		}
	} else if (json_is_string(ts)) {
		int64_t s;
		int32_t ns;
		if (!mh_chrono_parse(json_string_value(ts), json_string_length(ts), &s, &ns)) {
			os = s;
			ons = ns;
		}
	}
	double age;
	if (!mh_age_telemetrie((int64_t)now.tv_sec, (int32_t)now.tv_nsec, os, ons, &age)) {
		os = (int64_t)now.tv_sec;
		ons = (int32_t)now.tv_nsec;
	}
	*sec = os;
	*nano = ons;
}

static json_t *constats_decipede(mh_db *db, const char *mp, json_t *doc, double tilt_deg, bool dup)
{
	char key[160];
	json_t *imu = json_object_get(json_object_get(json_object_get(doc, "antenna"), "imu"), "pitch_delta_deg");
	json_t *imr = json_object_get(json_object_get(json_object_get(doc, "antenna"), "imu"), "roll_delta_deg");
	double pd = json_is_number(imu) ? json_number_value(imu) : 0.0, rd = json_is_number(imr) ? json_number_value(imr) : 0.0;
	double tilt = fmax(fabs(pd), fabs(rd));
	json_t *findings = json_array();
	if (findings && tilt > tilt_deg) {
		mh_buf m, td;
		mh_buf_init(&m, 0);
		mh_buf_init(&td, 0);
		mh_f64_display(tilt_deg, &td);
		mh_buf_putf(&m, "inclinaison de l'antenne changée de %.2f° (seuil %.*s°) ; le PPP du hub confirmera ou non un déplacement",
			    tilt, (int)td.len, td.data ? td.data : "");
		if (!mh_buf_failed(&m))
			json_array_append_new(findings, json_pack("{s:s, s:s, s:s, s:f}", "code", "antenna_tilt_changed", "severity",
								  "warning", "message", m.data, "value", tilt));
		if (!dup && !mh_buf_failed(&m)) {
			snprintf(key, sizeof key, "decipede:tilt:%s", mp);
			mh_alert_raise_mp(db, key, "warning", "decipede", mp, m.data);
		}
		mh_buf_free(&m);
		mh_buf_free(&td);
	}
	json_t *rp = json_object_get(json_object_get(doc, "receiver"), "pps");
	if (findings && json_is_false(rp))
		json_array_append_new(findings, json_pack("{s:s, s:s, s:s}", "code", "pps_lost", "severity", "warning", "message",
							  "PPS du récepteur absent"));
	/* Une mesure absente ne dit rien du retour du PPS. La cause du
	 * changement d'inclinaison doit être confirmée séparément. */
	if (!dup && json_is_boolean(rp)) {
		snprintf(key, sizeof key, "decipede:pps:%s", mp);
		if (json_is_false(rp))
			mh_alert_raise_mp(db, key, "warning", "decipede", mp, "PPS du récepteur absent");
		else
			mh_alert_resolve(db, key);
	}
	return findings;
}

/* POST /api/v1/decipede/{token}/telemetry?b=<id> */
void mh_h_decipede_telemetry(mh_ctx *c)
{
	const char *tok;
	size_t tl;
	char id[17];
	mh_db *db = begin(c, &tok, &tl, id, true);
	if (!db)
		return;
	PGresult *b = nullptr;
	json_t *t = nullptr, *doc = nullptr;
	mh_buf err_b, dj;
	mh_buf_init(&err_b, 0);
	mh_buf_init(&dj, 0);
	if (c->body_len > TELEMETRY_MAX_BYTES) {
		err(c, 413, "too_large", "télémétrie de plus de 8 Kio");
		goto out;
	}
	if (mh_serde_value(c->body, c->body_len, &t, &err_b) != 0) {
		err(c, 422, "json", "corps JSON attendu");
		goto out;
	}
	if (!json_is_object(t)) {
		err(c, 422, "json", "objet JSON attendu");
		goto out;
	}
	if (paired_base(c, db, id, &b) != 1)
		goto out;
	const char *mp = PQgetvalue(b, 0, 0);
	/* observed : ts entier (secondes) ou texte de date, sinon maintenant */
	struct timespec now;
	clock_gettime(CLOCK_REALTIME, &now);
	int64_t os;
	int32_t ons;
	heure_decipede(t, now, &os, &ons);
	/* to_rfc3339_opts(Millis, true) */
	char obs[64], base[64];
	if (!mh_chrono_secs(os, ons, base)) {
		mh_resp_text(c, 503, nullptr, "", 0);
		goto out;
	}
	int32_t ms = (ons >= 1000000000 ? ons - 1000000000 : ons) / 1000000;
	snprintf(obs, sizeof obs, "%.*s.%03" PRId32 "Z", (int)(strlen(base) - 1), base, ms);
	const json_t *resets = json_object_get(t, "gnss_resets"), *pps = json_object_get(t, "pps"),
		     *rtk = json_object_get(t, "rtk_stat");
	doc = json_pack("{s:i, s:s, s:s, s:s, s:{s:s, s:o, s:o}, s:{s:o, s:o}, s:{s:s, s:o, s:o, s:O, s:o, s:{s:o, s:o, s:o}}, s:{s:{s:o, s:o, s:o}}}",
			"api_version", 1, "mountpoint", mp, "observed_at_utc", obs, "time_scale", "UTC", "station", "kind",
			"decipede", "hw", js(t, "hw"), "fw", js(t, "fw"), "host", "temperature_c", jf(t, "temperature"),
			"humidity_pct", jf(t, "humidity"), "receiver", "model", "UM980", "firmware", js(t, "um980_fw"),
			"resets", json_is_integer(resets) ? json_integer(json_integer_value(resets)) : json_null(),
			"rtk_stat", rtk ? rtk : json_null(), "pps", json_is_boolean(pps) ? json_boolean(json_is_true(pps)) : json_null(),
			"agc", "l1", jf(t, "agc_l1"), "l2", jf(t, "agc_l2"), "l5", jf(t, "agc_l5"), "antenna", "imu",
			"rms_max_delta", jf(t, "rms_max_delta"), "pitch_delta_deg", jf(t, "pitch_delta"), "roll_delta_deg",
			jf(t, "roll_delta"));
	if (!doc || mh_json_dump(doc, &dj) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto out;
	}
	/* observed relu depuis le texte (millisecondes) */
	int64_t rs;
	int32_t rns;
	char pg[64];
	if (mh_chrono_parse(obs, strlen(obs), &rs, &rns) || !mh_chrono_pg(rs, rns, pg)) {
		rs = (int64_t)now.tv_sec;
		rns = (int32_t)now.tv_nsec;
		if (!mh_chrono_pg(rs, rns, pg)) {
			mh_resp_text(c, 503, nullptr, "", 0);
			goto out;
		}
	}
	const char *v[2] = {mp, pg};
	static const unsigned t2[2] = {MH_OID_TEXT, MH_OID_TIMESTAMPTZ};
	PGresult *r = mh_qt(db, SQL_DCF_TEL_DUP, 2, v, nullptr, t2);
	bool dup = mh_db_ok(r) && PQntuples(r) == 1 && mh_db_bool(r, 0, 0);
	PQclear(r);
	if (!dup) {
		const char *v3[3] = {mp, pg, dj.data};
		static const unsigned t3[3] = {MH_OID_TEXT, MH_OID_TIMESTAMPTZ, MH_OID_JSONB};
		r = mh_qt(db, SQL_DCF_TEL_INSERT, 3, v3, nullptr, t3);
		if (!mh_db_ok(r)) {
			PQclear(r);
			mh_error("decipede %s : télémétrie", mp);
			mh_resp_text(c, 503, nullptr, "", 0);
			goto out;
		}
		PQclear(r);
	}
	json_t *settings = mh_upd_val(b, 0, 8);
	const json_t *ta = json_object_get(settings, "tilt_alarm_deg");
	double tilt_deg = json_is_number(ta) ? json_number_value(ta) : 0.5;
	json_decref(settings);
	json_t *findings = constats_decipede(db, mp, doc, tilt_deg, dup);
	if (findings)
		mh_resp_json(c, 202, json_pack("{s:b, s:b, s:o}", "accepted", 1, "replayed", dup, "findings", findings));
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
out:
	json_decref(t);
	json_decref(doc);
	PQclear(b);
	mh_buf_free(&err_b);
	mh_buf_free(&dj);
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/decipede/{token}/firmware.json */
void mh_h_decipede_firmware_manifest(mh_ctx *c)
{
	const char *tok;
	size_t tl;
	char id[17];
	mh_db *db = begin(c, &tok, &tl, id, false);
	if (!db)
		return;
	char p[1200];
	snprintf(p, sizeof p, "%s/firmware.json", c->app->cfg.decipede_dir);
	mh_buf b;
	mh_buf_init(&b, 0);
	if (mh_upd_read_file(p, &b) == 0)
		mh_resp_text(c, 200, "application/json", b.data ? b.data : "", b.len);
	else
		not_found(c);
	mh_buf_free(&b);
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/decipede/{token}/firmware/{name} */
void mh_h_decipede_firmware_file(mh_ctx *c)
{
	size_t nl;
	const char *name = mh_bases_path(c, "name", &nl);
	if (!name)
		return;
	const char *tok;
	size_t tl;
	char id[17];
	mh_db *db = begin(c, &tok, &tl, id, false);
	if (!db)
		return;
	bool ok = nl > 0 && nl <= 96 && name[0] != '.';
	for (size_t i = 0; ok && i < nl; i++) {
		char ch = name[i];
		ok = (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '.' || ch == '-' ||
		     ch == '_';
	}
	if (!ok) {
		not_found(c);
		goto out;
	}
	char p[1200];
	snprintf(p, sizeof p, "%s/firmware/%.*s", c->app->cfg.decipede_dir, (int)nl, name);
	mh_buf b;
	mh_buf_init(&b, 0);
	if (mh_upd_read_file(p, &b) == 0) {
		unsigned char d[32];
		unsigned int dl = 32;
		if (EVP_Digest(b.data ? b.data : "", b.len, d, &dl, EVP_sha256(), nullptr) != 1)
			memset(d, 0, sizeof d);
		char etag[32];
		etag[0] = '"';
		for (int k = 0; k < 12; k++)
			snprintf(etag + 1 + 2 * k, 3, "%02x", d[k]);
		snprintf(etag + 25, sizeof etag - 25, "\"");
		mh_resp_text(c, 200, "application/octet-stream", b.data ? b.data : "", b.len);
		mh_resp_header(&c->resp, "etag", etag);
	} else {
		not_found(c);
	}
	mh_buf_free(&b);
out:
	mh_db_release(c->app->db, db);
}
