/*
 * Stations Decipede, côté équipe (crates/hub/src/api/decipede.rs : network_create, network_get,
 * seen_list, seen_delete). Les routes appelées par le firmware (config.json, télémétrie,
 * firmware) restent à convertir.
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "json.h"
#include "outils_routes.h"
#include "routes.h"
#include "routes_bases.h"
#include "sql_rust.h"
#include "text.h"

#include "mh_common.h"

/* decipede::public_caster : (hôte, port) du caster pour les stations */
static json_t *public_caster_host(const mh_config *cfg)
{
	if (cfg->public_caster_host)
		return json_string(cfg->public_caster_host);
	if (cfg->public_url) {
		const char *p = strstr(cfg->public_url, "://");
		if (p) {
			const char *rest = p + 3, *q = strstr(rest, "://");
			size_t rn = q ? (size_t)(q - rest) : strlen(rest), k = 0;
			while (k < rn && rest[k] != '/' && rest[k] != ':')
				k++;
			if (k)
				return json_stringn(rest, k);
		}
	}
	return json_string(cfg->caster_host ? cfg->caster_host : "");
}

static json_t *ts(const PGresult *r, int row, int col)
{
	if (PQgetisnull(r, row, col))
		return json_null();
	char t[64];
	return mh_pg_ts_rfc3339(PQgetvalue(r, row, col), true, t) == 0 ? json_string(t) : nullptr;
}

int mh_decipede_jeton(mh_db *db)
{
	PGresult *r = mh_q(db, SQL_DC_NETWORK_GET, 0, nullptr, nullptr);
	int present = mh_db_ok(r) ? PQntuples(r) > 0 : -1;
	PQclear(r);
	return present;
}

/* Un premier jeton n'est créé que si HUB_DECIPEDE=on ; un jeton présent se renouvelle toujours.
 * Faux si une réponse est écrite. */
static bool creation_permise(mh_ctx *c, mh_db *db)
{
	if (c->app->cfg.decipede_creation)
		return true;
	int present = mh_decipede_jeton(db);
	if (present < 0)
		mh_db_error(c, nullptr);
	else if (!present)
		mh_api_error(c, MH_E_DISABLED, nullptr,
			     "la configuration des Decipede par le hub n'est pas encore proposée (HUB_DECIPEDE=on pour l'ouvrir). "
			     "Une Decipede se branche comme une base ou un rover NTRIP ordinaire : adresse du caster, point de montage, identifiants",
			     0);
	return present > 0;
}

/* GET /api/v1/decipede/network : état (jamais le jeton) */
void mh_h_decipede_network_get(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (!mh_require(c, &u, MH_ROLE_OPERATOR))
		goto done;
	PGresult *r = mh_q(db, SQL_DC_NETWORK_GET, 0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	const mh_config *cfg = &c->app->cfg;
	json_t *host = public_caster_host(cfg);
	json_int_t port = cfg->has_public_caster_port ? cfg->public_caster_port : cfg->caster_port;
	json_t *v;
	if (PQntuples(r) > 0) {
		char path[4096];
		struct stat sb;
		bool manifest = snprintf(path, sizeof path, "%s/firmware.json", cfg->decipede_dir) < (int)sizeof path &&
				stat(path, &sb) == 0 && S_ISREG(sb.st_mode);
		json_t *ca = ts(r, 0, 0), *ro = ts(r, 0, 1), *pu = ts(r, 0, 2);
		v = ca && ro && pu ? json_pack("{s:b, s:o, s:o, s:o, s:o, s:I, s:b}", "configured", 1, "created_at", ca,
					       "rotated_at", ro, "previous_valid_until", pu, "ntrip_server", host,
					       "ntrip_port", port, "firmware_manifest", manifest)
				   : nullptr;
		if (!v) {
			json_decref(ca);
			json_decref(ro);
			json_decref(pu);
		}
	} else {
		v = json_pack("{s:b, s:o, s:I}", "configured", 0, "ntrip_server", host, "ntrip_port", port);
	}
	PQclear(r);
	if (v)
		mh_resp_json(c, 200, v);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* POST /api/v1/decipede/network (administrateur) : crée ou renouvelle le jeton de réseau */
void mh_h_decipede_network_create(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[1] = {{.name = "grace_h", .type = MH_T_OPT_I64}};
	char token[33] = "", hash[MH_PHC_MAX];
	char *base = nullptr;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_body(c, "NetworkBody", f, 1) != 0 || !mh_require(c, &u, MH_ROLE_ADMIN) || mh_step_up(c, db, &u) != 0)
		goto done;
	if (!creation_permise(c, db))
		goto done;
	if (mh_random_token(token, 32) != 0 || mh_password_hash(token, 32, hash) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "aléa ou argon2 indisponible", 0);
		goto done;
	}
	int64_t grace = f[0].present ? f[0].i : 48;
	grace = grace < 0 ? 0 : grace > 24 * 30 ? 24 * 30 : grace;
	char by[32], gs[32];
	mh_i64s(u.id, by);
	mh_i64s(grace, gs);
	const char *v[3] = {hash, by, gs};
	static const unsigned t[3] = {MH_OID_TEXT, MH_OID_INT8, MH_OID_INT4};
	PGresult *r = mh_qt(db, SQL_DC_NETWORK_UPSERT, 3, v, nullptr, t);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	bool rotated = mh_db_bool(r, 0, 0);
	PQclear(r);
	json_t *det = json_pack("{s:b, s:I}", "rotated", rotated, "grace_h", (json_int_t)grace);
	mh_buf d;
	mh_buf_init(&d, 0);
	if (!det || mh_json_dump(det, &d) != 0) {
		json_decref(det);
		mh_buf_free(&d);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	json_decref(det);
	const char *vl[2] = {by, d.data};
	static const unsigned tl[2] = {MH_OID_INT8, MH_OID_JSONB};
	r = mh_qt(db, SQL_DC_NETWORK_LOG, 2, vl, nullptr, tl);
	mh_buf_free(&d);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	PQclear(r);
	if (!(base = mh_station_base_url(&c->app->cfg))) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	mh_buf url;
	mh_buf_init(&url, 0);
	mh_buf_putf(&url, "%s/api/v1/decipede/%s/config.json", base, token);
	json_t *o = mh_buf_failed(&url)
			    ? nullptr
			    : json_pack("{s:s, s:b, s:I, s:s}", "config_url", url.data, "rotated", rotated, "grace_h",
					(json_int_t)grace, "note",
					"affiché une seule fois ; à mettre dans provision/device.env (CONFIG_URL) du firmware Decipede, avec l'AC du hub dans provision/ca.pem (GET /api/v1/station-ca) : le hub ne sert les stations Decipede qu'en HTTPS");
	if (url.data)
		mh_wipe(url.data, url.len);
	mh_buf_free(&url);
	if (o)
		mh_resp_json(c, 200, o);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
done:
	mh_user_free(&u);
out:
	mh_wipe(token, sizeof token);
	free(base);
	mh_fields_free(f, 1);
	mh_db_release(c->app->db, db);
}

/* DELETE /api/v1/decipede/network/jeton (administrateur), propre au hub C : retire le jeton de réseau. Les
 * stations ne sont plus servies ; les bases, leur association et leurs relevés restent. */
void mh_h_c_seul_decipede_retirer(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (!mh_require(c, &u, MH_ROLE_ADMIN))
		goto done;
	char by[32];
	mh_i64s(u.id, by);
	const char *v[1] = {by};
	static const unsigned t[1] = {MH_OID_INT8};
	PGresult *r = mh_qt(db,
			    "WITH retire AS (DELETE FROM decipede_network WHERE id = 1 RETURNING id)\n"
			    "INSERT INTO moderation_log (actor, action, target, details)\n"
			    "SELECT NULLIF($1, 0), 'decipede_network_removed', 'decipede', '{}' FROM retire",
			    1, v, nullptr, t);
	if (!mh_db_ok(r))
		mh_db_error(c, r);
	else if (strcmp(PQcmdTuples(r), "1") != 0)
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
	else
		mh_resp_json(c, 200, json_pack("{s:b}", "removed", 1));
	PQclear(r);
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/decipede/seen : stations vues, non associées */
void mh_h_decipede_seen_list(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (!mh_require(c, &u, MH_ROLE_OPERATOR))
		goto done;
	PGresult *r = mh_q(db, SQL_DC_SEEN, 0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	json_t *a = json_array();
	for (int i = 0; a && i < PQntuples(r); i++) {
		json_t *fs = ts(r, i, 1), *ls = ts(r, i, 2);
		json_t *o = fs && ls ? json_pack("{s:s, s:o, s:o, s:o, s:I}", "hardware_id", PQgetvalue(r, i, 0),
						 "first_seen_at", fs, "last_seen_at", ls, "last_ip",
						 PQgetisnull(r, i, 3) ? json_null() : json_string(PQgetvalue(r, i, 3)),
						 "hits", (json_int_t)mh_db_i64(r, i, 4))
				     : nullptr;
		if (!o || json_array_append_new(a, o) != 0) {
			if (!o) {
				json_decref(fs);
				json_decref(ls);
			}
			json_decref(a);
			a = nullptr;
		}
	}
	PQclear(r);
	if (a)
		mh_resp_json(c, 200, a);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* DELETE /api/v1/decipede/seen/{id} */
void mh_h_decipede_seen_delete(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t n;
	const char *raw = mh_bases_path(c, "id", &n);
	if (!raw || !mh_require(c, &u, MH_ROLE_OPERATOR))
		goto done;
	/* decipede::hardware_id : 16 chiffres hexadécimaux, en minuscules */
	size_t a, l;
	mh_trim_unicode(raw, n, &a, &l);
	char id[17];
	bool ok = l == 16;
	for (size_t i = 0; ok && i < 16; i++) {
		char ch = raw[a + i];
		ch = (ch >= 'A' && ch <= 'Z') ? (char)(ch + 32) : ch;
		ok = (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
		id[i] = ch;
	}
	if (!ok) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	id[16] = '\0';
	const char *v[1] = {id};
	static const unsigned t[1] = {MH_OID_TEXT};
	PGresult *r = mh_qt(db, SQL_DC_SEEN_DELETE, 1, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	json_int_t del = (json_int_t)strtoll(PQcmdTuples(r), nullptr, 10);
	PQclear(r);
	mh_resp_json(c, 200, json_pack("{s:I}", "deleted", del));
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}
