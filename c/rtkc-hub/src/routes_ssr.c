/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Combinaison SSR (api/engine.rs, ssr.rs, ginan.rs) : configuration (ligne ssr_config), sources
 * (table ssr_sources), états écrits par le service gnss-ssr, sourcetable d'un caster SSR.
 */
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "castercfg.h"
#include "noms_montages.h"
#include "engine.h"
#include "json.h"
#include "log.h"
#include "outils_routes.h"
#include "sql_rust.h"
#include "text.h"

#include "mh_common.h"

static int64_t clampi(int64_t v, int64_t lo, int64_t hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

static double clampf(double v, double lo, double hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

/* Tranche (pointeur, longueur) ; p == nullptr : None. */
typedef struct {
	const char *p;
	size_t n;
} sl;

static sl trim(sl s)
{
	if (!s.p)
		return s;
	size_t a, l;
	mh_trim_unicode(s.p, s.n, &a, &l);
	return (sl){s.p + a, l};
}

static sl cell(const PGresult *r, int row, int col)
{
	if (PQgetisnull(r, row, col))
		return (sl){nullptr, 0};
	return (sl){PQgetvalue(r, row, col), (size_t)PQgetlength(r, row, col)};
}

static sl fld(const mh_field *f)
{
	return f->present ? (sl){f->s, f->len} : (sl){nullptr, 0};
}

/* Copie terminée par un zéro (pour un paramètre de requête) ; nullptr si None ou mémoire. */
static char *dupz(sl s)
{
	if (!s.p)
		return nullptr;
	char *d = malloc(s.n + 1);
	if (d) {
		memcpy(d, s.p, s.n);
		d[s.n] = '\0';
	}
	return d;
}

static bool has_nul(sl s)
{
	return s.p && memchr(s.p, 0, s.n);
}

/* std::env::var(name).ok() : valeur UTF-8 de la variable, ou None (absente, nom vide ou avec
 * « = », valeur non UTF-8). */
static const char *env_var(sl name)
{
	if (!name.p || !name.n || memchr(name.p, '=', name.n) || memchr(name.p, 0, name.n) || name.n > 255)
		return nullptr;
	char k[256];
	memcpy(k, name.p, name.n);
	k[name.n] = '\0';
	const char *v = getenv(k);
	if (!v)
		return nullptr;
	/* String::from_utf8 */
	json_t *t = json_stringn(v, strlen(v));
	bool ok = t != nullptr;
	json_decref(t);
	return ok ? v : nullptr;
}

/* engine::check_reserved : vrai si permis, sinon 400 écrit. */
static bool check_reserved(mh_ctx *c, sl username, sl auth_env, sl host)
{
	const char *res = getenv("SSR_RESERVED_ACCOUNTS");
	/* unwrap_or_default : variable absente ou non UTF-8 → aucune */
	if (res) {
		json_t *t = json_stringn(res, strlen(res));
		if (!t)
			res = nullptr;
		json_decref(t);
	}
	if (!res)
		res = "";
	sl users[2];
	size_t nu = 0;
	if (username.p)
		users[nu++] = username;
	/* Une ancienne ligne peut nommer une autre variable : seule SSR_AUTH_… est lue (P-09). */
	if (auth_env.n && mh_ssr_auth_env_name_ok(auth_env.p, auth_env.n)) {
		const char *v = env_var(auth_env);
		const char *col = v ? strchr(v, ':') : nullptr;
		if (col)
			users[nu++] = (sl){v, (size_t)(col - v)};
	}
	for (size_t k = 0; k < nu; k++) {
		if (mh_ssr_is_reserved(users[k].p, users[k].n, host.p ? host.p : "", host.n, res, strlen(res))) {
			mh_buf m;
			mh_buf_init(&m, 0);
			mh_buf_puts(&m, "le compte ");
			mh_buf_put(&m, users[k].p, users[k].n);
			mh_buf_puts(&m, " est réservé à une autre machine (SSR_RESERVED_ACCOUNTS) : une seconde connexion "
					"couperait la sienne");
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr, mh_buf_failed(&m) ? "" : m.data, 0);
			mh_buf_free(&m);
			return false;
		}
	}
	return true;
}

/* ------------------------------------------------------------------------- lectures */

/* ssr::config sans output_password (serde skip) : objet JSON, ou nullptr et 500 écrit. `output`
 * reçoit une copie de output_mountpoint si non nullptr. */
static json_t *ssr_config(mh_ctx *c, mh_db *db, char **output)
{
	PGresult *r = mh_q(db, SQL_ENG_SSR_CONFIG, 0, nullptr, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, r ? PQresultErrorMessage(r) : "base", 0);
		PQclear(r);
		return nullptr;
	}
	json_t *o = json_object();
	for (int k = 0; o && k < PQnfields(r); k++)
		if (strcmp(PQfname(r, k), "output_password") != 0)
			json_object_set_new(o, PQfname(r, k), mh_eng_cell(r, 0, k));
	if (o && output && !(*output = dupz(cell(r, 0, 1)))) {
		json_decref(o);
		o = nullptr;
	}
	PQclear(r);
	if (!o)
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
	return o;
}

/* engine::source_json : ligne de SQL_ENG_SSR_SOURCES / SQL_ENG_SSR_SOURCE_GET (id, name, kind,
 * host, port, mountpoint, auth_env, username, password, weight, enabled, failover_group, priority,
 * tls) et l'état de la source (pris, ou nullptr pour None). */
static json_t *source_json(const PGresult *r, int i, json_t *state)
{
	sl pw = cell(r, i, 8), ae = trim(cell(r, i, 6));
	bool has_pw = pw.p && pw.n;
	json_t *auth;
	if (has_pw) {
		auth = json_true();
	} else if (ae.p && ae.n) {
		json_t *b = state && json_is_object(state) ? json_object_get(state, "auth_present") : nullptr;
		if (b && json_is_boolean(b))
			auth = json_boolean(json_is_true(b));
		else /* nom hors de SSR_AUTH_… (ancienne ligne) : jamais lu, donc jamais présent (P-09) */
			auth = json_boolean(mh_ssr_auth_env_name_ok(ae.p, ae.n) && env_var(ae) != nullptr);
	} else {
		auth = json_null();
	}
	json_t *o = json_object();
	if (!o) {
		json_decref(auth);
		json_decref(state);
		return nullptr;
	}
	static const struct {
		const char *k;
		int col;
	} cols[] = {{"id", 0},	   {"name", 1},	      {"kind", 2},	       {"host", 3},	   {"port", 4},
		    {"mountpoint", 5}, {"auth_env", 6}, {"username", 7},	       {"weight", 9},	   {"enabled", 10},
		    {"failover_group", 11}, {"priority", 12}, {"tls", 13}};
	for (size_t k = 0; k < sizeof cols / sizeof cols[0]; k++)
		json_object_set_new(o, cols[k].k, mh_eng_cell(r, i, cols[k].col));
	json_object_set_new(o, "auth_present", auth);
	json_object_set_new(o, "has_password", json_boolean(has_pw));
	json_object_set_new(o, "state", state ? state : json_null());
	return o;
}

/* GET /api/v1/ssr */
void mh_h_engine_ssr_status(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	char *output = nullptr;
	json_t *cfg = nullptr, *sources = nullptr, *state = nullptr, *consumers = nullptr, *ginan = nullptr;
	PGresult *rs = nullptr, *rst = nullptr, *rn = nullptr, *rd = nullptr;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (!mh_staff(c, &u))
		goto done;
	if (!(cfg = ssr_config(c, db, &output)))
		goto done;
	rs = mh_q(db, SQL_ENG_SSR_SOURCES, 0, nullptr, nullptr);
	if (!mh_db_ok(rs)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, PQresultErrorMessage(rs), 0);
		goto done;
	}
	rst = mh_q(db, SQL_ENG_SSR_STATES, 0, nullptr, nullptr);
	if (!mh_db_ok(rst)) {
		mh_db_error(c, rst);
		goto done;
	}
	rn = mh_q(db, SQL_ENG_SSR_NOTES, 0, nullptr, nullptr);
	if (!mh_db_ok(rn)) {
		mh_db_error(c, rn);
		goto done;
	}
	const char *vd[1] = {"14"};
	static const unsigned td[1] = {MH_OID_INT4};
	rd = mh_qt(db, SQL_ENG_SSR_DAILY, 1, vd, nullptr, td);
	if (!mh_db_ok(rd)) {
		mh_db_error(c, rd);
		goto done;
	}
	sources = json_array();
	for (int i = 0; sources && i < PQntuples(rs); i++) {
		int64_t id = mh_db_i64(rs, i, 0);
		json_t *st = nullptr;
		for (int k = 0; k < PQntuples(rst); k++)
			if (mh_db_i64(rst, k, 0) == id) {
				st = PQgetisnull(rst, k, 1) ? json_null()
							    : mh_json_parse_serde(PQgetvalue(rst, k, 1),
										  (size_t)PQgetlength(rst, k, 1));
				break;
			}
		json_t *v = source_json(rs, i, st);
		json_t *daily = json_array();
		for (int k = 0; daily && k < PQntuples(rd); k++)
			if (mh_db_i64(rd, k, 0) == id)
				json_array_append_new(daily, mh_json_parse_serde(PQgetvalue(rd, k, 1),
										(size_t)PQgetlength(rd, k, 1)));
		json_t *notes = json_string("");
		for (int k = 0; k < PQntuples(rn); k++)
			if (mh_db_i64(rn, k, 0) == id) {
				json_decref(notes);
				notes = mh_eng_cell(rn, k, 1);
				break;
			}
		if (!v || !daily || !notes) {
			json_decref(v);
			json_decref(daily);
			json_decref(notes);
			json_decref(sources);
			sources = nullptr;
			break;
		}
		json_object_set_new(v, "daily", daily);
		json_object_set_new(v, "notes", notes);
		json_array_append_new(sources, v);
	}
	if (!sources) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	if (!(state = mh_json_cell(c, mh_q(db, SQL_ENG_SSR_STATE2, 0, nullptr, nullptr))))
		goto done;
	const char *vc[1] = {output};
	static const unsigned tc[1] = {MH_OID_TEXT};
	if (!(consumers = mh_json_cell(c, mh_qt(db, SQL_ENG_SSR_CONSUMERS, 1, vc, nullptr, tc))))
		goto done;
	if (!(ginan = mh_json_cell(c, mh_q(db, SQL_ENG_GINAN_STATE, 0, nullptr, nullptr))))
		goto done;
	mh_resp_json(c, 200,
		     json_pack("{s:o,s:o,s:o,s:o,s:o}", "config", cfg, "sources", sources, "state", state, "consumers",
			       consumers, "ginan", ginan));
	cfg = sources = state = consumers = ginan = nullptr;
done:
	mh_user_free(&u);
out:
	json_decref(cfg);
	json_decref(sources);
	json_decref(state);
	json_decref(consumers);
	json_decref(ginan);
	PQclear(rs);
	PQclear(rst);
	PQclear(rn);
	PQclear(rd);
	free(output);
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ configuration */

enum {
	C_EN, C_OUT, C_UPD, C_CLK, C_ORB, C_MINP, C_PB, C_PROV, C_SOL, C_EPH_EN, C_EPH_MP, C_GIN_EN, C_GIN_MP,
	C_GIN_ORB, C_N
};

#define CSET(COL, val, type)                                                                           \
	do {                                                                                           \
		const char *cv_[1] = {(val)};                                                          \
		static const unsigned ct_[1] = {type};                                                 \
		if (mh_tx_step(c, db, mh_qt(db, "UPDATE ssr_config SET " COL " = $1, updated_at = now() WHERE id = 1", \
					    1, cv_, nullptr, ct_)) != 0)                               \
			goto fields;                                                                   \
	} while (0)
#define CSET_F(COL, x)                                                                                 \
	do {                                                                                           \
		char cs_[40];                                                                          \
		mh_f64s((x), cs_);                                                                     \
		CSET(COL, cs_, MH_OID_FLOAT8);                                                         \
	} while (0)
#define CSET_I(COL, x)                                                                                 \
	do {                                                                                           \
		char cs_[32];                                                                          \
		snprintf(cs_, sizeof cs_, "%" PRId64, (int64_t)(x));                                   \
		CSET(COL, cs_, MH_OID_INT4);                                                           \
	} while (0)
#define CSET_B(COL, F)                                                                                 \
	if (f[F].present)                                                                              \
	CSET(COL, f[F].b ? "true" : "false", MH_OID_BOOL)

/* PATCH /api/v1/ssr */
void mh_h_engine_ssr_update_config(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[C_N] = {
		{.name = "enabled", .type = MH_T_OPT_BOOL},	     {.name = "output_mountpoint", .type = MH_T_OPT_STR},
		{.name = "update_interval_s", .type = MH_T_OPT_F64}, {.name = "max_clock_dev_m", .type = MH_T_OPT_F64},
		{.name = "max_orbit_dev_m", .type = MH_T_OPT_F64},  {.name = "min_providers", .type = MH_T_OPT_I32},
		{.name = "phase_bias_from", .type = MH_T_OPT_STR},  {.name = "provider_id", .type = MH_T_OPT_I32},
		{.name = "solution_id", .type = MH_T_OPT_I32},	     {.name = "eph_enabled", .type = MH_T_OPT_BOOL},
		{.name = "eph_mountpoint", .type = MH_T_OPT_STR},   {.name = "ginan_enabled", .type = MH_T_OPT_BOOL},
		{.name = "ginan_mountpoint", .type = MH_T_OPT_STR}, {.name = "ginan_orbit_mountpoint", .type = MH_T_OPT_STR, .dflt = true}};
	char *cur[3] = {nullptr, nullptr, nullptr}, *asked[3] = {nullptr, nullptr, nullptr};
	char *orbit = nullptr, *pb = nullptr, *output = nullptr;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_body(c, "SsrConfigBody", f, C_N) != 0)
		goto done;
	if (!mh_require(c, &u, MH_ROLE_OPERATOR))
		goto fields;
	/* 1. Validation complète avant toute écriture */
	PGresult *r = mh_q(db, SQL_HUB_MOUNTPOINTS, 0, nullptr, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		if (mh_db_ok(r))
			mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		else
			mh_db_error(c, r);
		PQclear(r);
		goto fields;
	}
	bool oom = false;
	for (int i = 0; i < 3; i++)
		oom |= !(cur[i] = dupz(cell(r, 0, i)));
	PQclear(r);
	static const char *const names[3] = {"sortie combinée", "éphémérides", "Ginan"};
	static const int idx[3] = {C_OUT, C_EPH_MP, C_GIN_MP};
	sl ask[3];
	for (int i = 0; i < 3; i++) {
		ask[i] = trim(fld(&f[idx[i]]));
		if (ask[i].p)
			oom |= !(asked[i] = dupz(ask[i]));
	}
	if (oom) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto fields;
	}
	for (int i = 0; i < 3; i++) {
		if (!ask[i].p)
			continue;
		sl ci = trim((sl){cur[i], strlen(cur[i])});
		if (ask[i].n == ci.n && !memcmp(ask[i].p, ci.p, ci.n))
			continue;
		mh_buf m;
		mh_buf_init(&m, 0);
		if (!mh_valid_mountpoint(ask[i].p, ask[i].n)) {
			mh_buf_putf(&m, "mountpoint invalide (%s)", names[i]);
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr, mh_buf_failed(&m) ? "" : m.data, 0);
			mh_buf_free(&m);
			goto fields;
		}
		enum mh_nom pris = mh_nom_montage(db, &c->app->cfg, asked[i], false, true, false);
		if (pris != MH_NOM_LIBRE) {
			if (pris == MH_NOM_ERREUR) {
				mh_api_error(c, MH_E_INTERNAL, nullptr, "vérification du nom impossible", 0);
			} else {
				mh_buf_putf(&m, "mountpoint %s : %s", names[i],
					    pris == MH_NOM_BASE ? "celui d'une base" :
					    pris == MH_NOM_RELAIS ? "celui d'un relais" : "nom réservé");
				mh_api_error(c, MH_E_BAD_REQUEST, nullptr, mh_buf_failed(&m) ? "" : m.data, 0);
			}
			mh_buf_free(&m);
			goto fields;
		}
		for (int j = 0; j < 3; j++) {
			if (j == i)
				continue;
			sl fj = trim(asked[j] ? (sl){asked[j], strlen(asked[j])} : (sl){cur[j], strlen(cur[j])});
			if (fj.n == ask[i].n && !memcmp(fj.p, ask[i].p, fj.n)) {
				mh_buf_putf(&m, "mountpoint %s : déjà celui du flux %s", names[i], names[j]);
				mh_api_error(c, MH_E_BAD_REQUEST, nullptr, mh_buf_failed(&m) ? "" : m.data, 0);
				mh_buf_free(&m);
				goto fields;
			}
		}
		mh_buf_free(&m);
	}
	/* ginan_orbit_mountpoint : absent → inchangé ; null → NULL ; texte → texte coupé */
	bool orbit_set = f[C_GIN_ORB].present || f[C_GIN_ORB].null;
	if (f[C_GIN_ORB].present) {
		sl o = trim(fld(&f[C_GIN_ORB]));
		if (o.n && !mh_valid_mountpoint(o.p, o.n)) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "mountpoint des orbites de Ginan invalide", 0);
			goto fields;
		}
		if (!(orbit = dupz(o))) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
			goto fields;
		}
	}
	sl pbs = trim(fld(&f[C_PB]));
	if (pbs.p && pbs.n && !(pb = dupz(pbs))) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto fields;
	}
	/* Texte lié contenant un octet nul : refus de PostgreSQL (500), dans la transaction */
	bool nul = false;
	for (int i = 0; i < 3; i++)
		nul |= has_nul(ask[i]);
	nul |= has_nul(pbs.n ? pbs : (sl){nullptr, 0}) || (orbit && f[C_GIN_ORB].present && has_nul(trim(fld(&f[C_GIN_ORB]))));
	/* 2. Écriture en une transaction */
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "BEGIN refusé", 0);
		goto fields;
	}
	if (nul) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "octet nul dans un texte", 0);
		goto fields;
	}
	if (asked[0])
		CSET("output_mountpoint", asked[0], MH_OID_TEXT);
	if (asked[1])
		CSET("eph_mountpoint", asked[1], MH_OID_TEXT);
	if (asked[2])
		CSET("ginan_mountpoint", asked[2], MH_OID_TEXT);
	CSET_B("enabled", C_EN);
	if (f[C_UPD].present)
		CSET_F("update_interval_s", clampf(f[C_UPD].d, 1.0, 60.0));
	if (f[C_CLK].present)
		CSET_F("max_clock_dev_m", clampf(f[C_CLK].d, 0.01, 10.0));
	if (f[C_ORB].present)
		CSET_F("max_orbit_dev_m", clampf(f[C_ORB].d, 0.01, 10.0));
	if (f[C_MINP].present)
		CSET_I("min_providers", clampi(f[C_MINP].i, 1, 16));
	if (f[C_PB].present)
		CSET("phase_bias_from", pb, MH_OID_TEXT);
	if (f[C_PROV].present)
		CSET_I("provider_id", clampi(f[C_PROV].i, 0, 65535));
	if (f[C_SOL].present)
		CSET_I("solution_id", clampi(f[C_SOL].i, 0, 15));
	CSET_B("eph_enabled", C_EPH_EN);
	if (orbit_set) {
		const char *v[1] = {orbit};
		static const unsigned t[1] = {MH_OID_TEXT};
		if (mh_tx_step(c, db, mh_qt(db, SQL_ENG_SSR_SET_ORBIT, 1, v, nullptr, t)) != 0)
			goto fields;
	}
	CSET_B("ginan_enabled", C_GIN_EN);
	if (mh_db_commit(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "COMMIT refusé", 0);
		goto fields;
	}
	/* 3. Sourcetable et source.auth du caster */
	json_t *o = ssr_config(c, db, &output);
	if (!o)
		goto fields;
	char err[512];
	if (mh_caster_sync(db, &c->app->cfg, err, sizeof err) < 0) {
		mh_warn("caster non rechargé après la configuration SSR : %s", err);
		json_object_set_new(o, "caster_warning",
				    json_string("configuration enregistrée, mais le caster n'a pas encore été rechargé : "
						"nouvel essai automatique"));
	}
	mh_resp_json(c, 200, o);
fields:
	mh_fields_free(f, C_N);
done:
	mh_user_free(&u);
out:
	for (int i = 0; i < 3; i++) {
		free(cur[i]);
		free(asked[i]);
	}
	free(orbit);
	free(pb);
	free(output);
	mh_db_release(c->app->db, db);
}
#undef CSET
#undef CSET_F
#undef CSET_I
#undef CSET_B

/* ------------------------------------------------------------------ sources */

enum { S_NAME, S_KIND, S_HOST, S_PORT, S_MP, S_AUTH, S_USER, S_PW, S_WEIGHT, S_EN, S_NOTES, S_GROUP, S_PRIO, S_TLS, S_N };

static void source_fields(mh_field f[S_N])
{
	static const struct {
		const char *n;
		mh_field_type t;
	} d[S_N] = {{"name", MH_T_OPT_STR},	{"kind", MH_T_OPT_STR},	  {"host", MH_T_OPT_STR},
		    {"port", MH_T_OPT_I32},	{"mountpoint", MH_T_OPT_STR}, {"auth_env", MH_T_OPT_STR},
		    {"username", MH_T_OPT_STR}, {"password", MH_T_OPT_STR},   {"weight", MH_T_OPT_F64},
		    {"enabled", MH_T_OPT_BOOL}, {"notes", MH_T_OPT_STR},	  {"failover_group", MH_T_OPT_STR},
		    {"priority", MH_T_OPT_I32}, {"tls", MH_T_OPT_BOOL}};
	for (size_t k = 0; k < S_N; k++)
		f[k] = (mh_field){.name = d[k].n, .type = d[k].t};
}

static bool kind_ok(mh_ctx *c, sl k)
{
	if ((k.n == 3 && !memcmp(k.p, "ssr", 3)) || (k.n == 3 && !memcmp(k.p, "eph", 3)))
		return true;
	mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "genre : ssr ou eph", 0);
	return false;
}

static bool auth_env_ok(mh_ctx *c, sl v)
{
	if (mh_ssr_auth_env_ok(v.p, v.n))
		return true;
	mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
		     "auth_env doit être un nom de variable d'environnement commençant par SSR_AUTH_ (les identifiants "
		     "eux-mêmes ne sont jamais enregistrés)",
		     0);
	return false;
}

/* POST /api/v1/ssr/sources */
void mh_h_engine_ssr_create_source(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[S_N];
	source_fields(f);
	char *z[14] = {nullptr};
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_body(c, "SourceBody", f, S_N) != 0)
		goto done;
	if (!mh_require(c, &u, MH_ROLE_OPERATOR))
		goto fields;
	sl name = trim(fld(&f[S_NAME])), mp = trim(fld(&f[S_MP]));
	if (!name.n) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "nom requis", 0);
		goto fields;
	}
	if (!mp.n) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "mountpoint requis", 0);
		goto fields;
	}
	sl kind = f[S_KIND].present ? fld(&f[S_KIND]) : (sl){"ssr", 3};
	if (!kind_ok(c, kind))
		goto fields;
	sl ae = f[S_AUTH].present ? trim(fld(&f[S_AUTH])) : (sl){"", 0};
	if (!auth_env_ok(c, ae))
		goto fields;
	sl host = trim(fld(&f[S_HOST]));
	if (host.p && !host.n)
		host = (sl){nullptr, 0};
	if (!check_reserved(c, fld(&f[S_USER]), ae, host))
		goto fields;
	sl user = f[S_USER].present ? trim(fld(&f[S_USER])) : (sl){"", 0};
	sl pw = f[S_PW].present ? fld(&f[S_PW]) : (sl){"", 0};
	sl group = f[S_GROUP].present ? trim(fld(&f[S_GROUP])) : (sl){"", 0};
	sl notes = f[S_NOTES].present ? fld(&f[S_NOTES]) : (sl){"", 0};
	sl txt[] = {name, kind, host, mp, ae, notes, user, pw, group};
	for (size_t k = 0; k < sizeof txt / sizeof txt[0]; k++)
		if (mh_nul_500(c, txt[k].p, txt[k].n))
			goto fields;
	char port[32], weight[40], prio[32];
	if (f[S_PORT].present)
		snprintf(port, sizeof port, "%" PRId64, f[S_PORT].i);
	mh_f64s(f[S_WEIGHT].present ? fmax(f[S_WEIGHT].d, 0.0) : 1.0, weight);
	snprintf(prio, sizeof prio, "%" PRId64, clampi(f[S_PRIO].present ? f[S_PRIO].i : 1, 1, 99));
	bool en = f[S_EN].present ? f[S_EN].b : true;
	bool tls = f[S_TLS].present && f[S_TLS].b && host.p;
	z[0] = dupz(name);
	z[1] = dupz(kind);
	z[2] = dupz(host);
	z[3] = dupz(mp);
	z[4] = dupz(ae);
	z[5] = dupz(notes);
	z[6] = dupz(user);
	z[7] = dupz(pw);
	z[8] = dupz(group);
	if (!z[0] || !z[1] || (host.p && !z[2]) || !z[3] || !z[4] || !z[5] || !z[6] || !z[7] || !z[8]) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto fields;
	}
	const char *v[14] = {z[0], z[1], z[2], f[S_PORT].present ? port : nullptr, z[3], z[4], weight,
			     en ? "true" : "false", z[5], z[6], z[7], z[8], prio, tls ? "true" : "false"};
	static const unsigned t[14] = {MH_OID_TEXT,   MH_OID_TEXT, MH_OID_TEXT, MH_OID_INT4, MH_OID_TEXT,
				       MH_OID_TEXT,   MH_OID_FLOAT8, MH_OID_BOOL, MH_OID_TEXT, MH_OID_TEXT,
				       MH_OID_TEXT,   MH_OID_TEXT, MH_OID_INT4, MH_OID_BOOL};
	PGresult *r = mh_qt(db, SQL_ENG_SSR_SOURCE_INSERT, 14, v, nullptr, t);
	if (!mh_db_ok(r)) {
		if (!strcmp(mh_db_state(r), "23505"))
			mh_api_error(c, MH_E_CONFLICT, nullptr, "nom déjà utilisé", 0);
		else
			mh_db_error(c, r);
		PQclear(r);
		goto fields;
	}
	json_t *o = json_pack("{s:I}", "id", (json_int_t)mh_db_i64(r, 0, 0));
	PQclear(r);
	mh_resp_json(c, 200, o);
fields:
	mh_fields_free(f, S_N);
done:
	mh_user_free(&u);
out:
	for (size_t k = 0; k < 14; k++)
		free(z[k]);
	mh_db_release(c->app->db, db);
}

/* Mise à jour d'une colonne d'une source (« UPDATE ssr_sources SET col = $2 WHERE id = $1 ») :
 * 0, ou -1 et l'erreur écrite (404 si aucune ligne). */
static int src_step(mh_ctx *c, PGresult *r)
{
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		return -1;
	}
	long n = strtol(PQcmdTuples(r), nullptr, 10);
	PQclear(r);
	if (n == 0) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		return -1;
	}
	return 0;
}

#define SSET(COL, val, type)                                                                           \
	do {                                                                                           \
		const char *sv_[2] = {ids, (val)};                                                     \
		static const unsigned st_[2] = {MH_OID_INT8, type};                                    \
		if (src_step(c, mh_qt(db, "UPDATE ssr_sources SET " COL " = $2 WHERE id = $1", 2, sv_, nullptr, \
				      st_)) != 0)                                                      \
			goto fields;                                                                   \
	} while (0)
/* Texte facultatif : `s.p` nullptr → NULL ; octet nul → 500 (refus de PostgreSQL). */
#define SSET_T(COL, s)                                                                                 \
	do {                                                                                           \
		sl s_ = (s);                                                                           \
		if (mh_nul_500(c, s_.p, s_.n))                                                         \
			goto fields;                                                                   \
		char *z_ = dupz(s_);                                                                   \
		if (s_.p && !z_) {                                                                     \
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);                         \
			goto fields;                                                                   \
		}                                                                                      \
		const char *sv_[2] = {ids, z_};                                                        \
		static const unsigned st_[2] = {MH_OID_INT8, MH_OID_TEXT};                             \
		int rc_ = src_step(c, mh_qt(db, "UPDATE ssr_sources SET " COL " = $2 WHERE id = $1", 2, sv_, \
					    nullptr, st_));                                            \
		free(z_);                                                                              \
		if (rc_ != 0)                                                                          \
			goto fields;                                                                   \
	} while (0)

/* Some(trim) si non vide, sinon NULL (Some(None)) */
static sl or_null(sl s)
{
	s = trim(s);
	return s.n ? s : (sl){nullptr, 0};
}

/* PATCH /api/v1/ssr/sources/{id} */
void mh_h_engine_ssr_update_source(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[S_N];
	source_fields(f);
	PGresult *cur = nullptr;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	int64_t id;
	if (mh_path_id(c, "id", &id) != 0)
		goto done;
	if (mh_body(c, "SourceBody", f, S_N) != 0)
		goto done;
	if (!mh_require(c, &u, MH_ROLE_OPERATOR))
		goto fields;
	if (f[S_KIND].present && !kind_ok(c, fld(&f[S_KIND])))
		goto fields;
	if (f[S_AUTH].present && !auth_env_ok(c, trim(fld(&f[S_AUTH]))))
		goto fields;
	char ids[32];
	mh_i64s(id, ids);
	const char *vi[1] = {ids};
	static const unsigned ti[1] = {MH_OID_INT8};
	cur = mh_qt(db, SQL_ENG_SSR_SOURCE_CUR, 1, vi, nullptr, ti);
	if (!mh_db_ok(cur)) {
		mh_db_error(c, cur);
		goto fields;
	}
	if (PQntuples(cur) == 0) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto fields;
	}
	if (f[S_WEIGHT].present && f[S_WEIGHT].d > 0.0) {
		PGresult *r = mh_qt(db, SQL_ENG_SSR_SOURCE_NAME, 1, vi, nullptr, ti);
		if (!mh_db_ok(r) || PQntuples(r) == 0) {
			if (mh_db_ok(r))
				mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
			else
				mh_db_error(c, r);
			PQclear(r);
			goto fields;
		}
		sl name = f[S_NAME].present ? trim(fld(&f[S_NAME])) : cell(r, 0, 0);
		bool ginan = name.n == 5 && !memcmp(name.p, "ginan", 5);
		PQclear(r);
		if (ginan) {
			r = mh_q(db, SQL_ENG_GINAN_SETTINGS, 0, nullptr, nullptr);
			if (!mh_db_ok(r) || PQntuples(r) != 1) {
				mh_buf m;
				mh_buf_init(&m, 0);
				mh_buf_putf(&m, "réglages de Ginan illisibles : %s",
					    mh_db_ok(r) ? "no rows returned by a query that expected to return at least one row"
							: PQresultErrorMessage(r));
				mh_api_error(c, MH_E_BAD_REQUEST, nullptr, mh_buf_failed(&m) ? "" : m.data, 0);
				mh_buf_free(&m);
				PQclear(r);
				goto fields;
			}
			/* Settings::orbit_mountpoint : ginan_orbit_mountpoint (3), enabled (4), output (5) */
			sl orb = trim(cell(r, 0, 3)), out = cell(r, 0, 5);
			bool echo;
			if (orb.p && !orb.n)
				echo = false;
			else if (orb.p)
				echo = orb.n == out.n && !memcmp(orb.p, out.p, out.n);
			else
				echo = mh_db_bool(r, 0, 4);
			if (echo) {
				mh_buf m;
				mh_buf_init(&m, 0);
				mh_buf_puts(&m, "Ginan part des orbites combinées (");
				mh_buf_put(&m, out.p, out.n);
				mh_buf_puts(&m, ") : la mêler (poids > 0) les compterait deux fois ; donner à Ginan un autre "
						"flux d'orbites (Moteur → Ginan), ou la garder en poids 0");
				mh_api_error(c, MH_E_CONFLICT, nullptr, mh_buf_failed(&m) ? "" : m.data, 0);
				mh_buf_free(&m);
				PQclear(r);
				goto fields;
			}
			PQclear(r);
		}
	}
	/* Source résultante active avec un compte réservé : refusée */
	if (f[S_EN].present ? f[S_EN].b : mh_db_bool(cur, 0, 3)) {
		sl user = f[S_USER].present ? fld(&f[S_USER]) : cell(cur, 0, 0);
		sl env = f[S_AUTH].present ? fld(&f[S_AUTH]) : cell(cur, 0, 1);
		if (!env.p)
			env = (sl){"", 0};
		sl host = f[S_HOST].present ? fld(&f[S_HOST]) : cell(cur, 0, 2);
		host = trim(host);
		if (host.p && !host.n)
			host = (sl){nullptr, 0};
		if (!check_reserved(c, user, trim(env), host))
			goto fields;
	}
	if (f[S_NAME].present && trim(fld(&f[S_NAME])).n)
		SSET_T("name", trim(fld(&f[S_NAME])));
	if (f[S_KIND].present)
		SSET_T("kind", fld(&f[S_KIND]));
	if (f[S_HOST].present)
		SSET_T("host", or_null(fld(&f[S_HOST])));
	if (f[S_PORT].present) {
		char p[32];
		snprintf(p, sizeof p, "%" PRId64, f[S_PORT].i);
		SSET("port", p, MH_OID_INT4);
	}
	if (f[S_MP].present && trim(fld(&f[S_MP])).n)
		SSET_T("mountpoint", trim(fld(&f[S_MP])));
	if (f[S_AUTH].present)
		SSET_T("auth_env", or_null(fld(&f[S_AUTH])));
	if (f[S_WEIGHT].present) {
		char w[40];
		mh_f64s(fmax(f[S_WEIGHT].d, 0.0), w);
		SSET("weight", w, MH_OID_FLOAT8);
	}
	if (f[S_EN].present)
		SSET("enabled", f[S_EN].b ? "true" : "false", MH_OID_BOOL);
	if (f[S_NOTES].present)
		SSET_T("notes", fld(&f[S_NOTES]));
	if (f[S_USER].present)
		SSET_T("username", or_null(fld(&f[S_USER])));
	if (f[S_PW].present)
		SSET_T("password", (f[S_PW].len ? fld(&f[S_PW]) : (sl){nullptr, 0}));
	if (f[S_GROUP].present)
		SSET_T("failover_group", or_null(fld(&f[S_GROUP])));
	if (f[S_PRIO].present) {
		char p[32];
		snprintf(p, sizeof p, "%" PRId64, clampi(f[S_PRIO].i, 1, 99));
		SSET("priority", p, MH_OID_INT4);
	}
	if (f[S_TLS].present)
		SSET("tls", f[S_TLS].b ? "true" : "false", MH_OID_BOOL);
	PGresult *r = mh_qt(db, SQL_ENG_SSR_SOURCE_GET, 1, vi, nullptr, ti);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
	} else if (PQntuples(r) == 0) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
	} else {
		json_t *o = source_json(r, 0, nullptr);
		if (o)
			mh_resp_json(c, 200, o);
		else
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
	}
	PQclear(r);
fields:
	mh_fields_free(f, S_N);
done:
	mh_user_free(&u);
out:
	PQclear(cur);
	mh_db_release(c->app->db, db);
}
#undef SSET
#undef SSET_T

/* DELETE /api/v1/ssr/sources/{id} */
void mh_h_engine_ssr_delete_source(mh_ctx *c)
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
	PGresult *r = mh_qt(db, SQL_ENG_SSR_SOURCE_DELETE, 1, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
	} else if (strtol(PQcmdTuples(r), nullptr, 10) == 0) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
	} else {
		mh_resp_json(c, 200, json_pack("{s:b}", "deleted", true));
	}
	PQclear(r);
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ sourcetable */

/* POST /api/v1/ssr/sourcetable */
void mh_h_engine_ssr_sourcetable(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[6] = {{.name = "host", .type = MH_T_STR},	   {.name = "port", .type = MH_T_OPT_I32},
			 {.name = "tls", .type = MH_T_BOOL, .dflt = true}, {.name = "username", .type = MH_T_OPT_STR},
			 {.name = "password", .type = MH_T_OPT_STR},	   {.name = "source_id", .type = MH_T_OPT_I64}};
	mh_buf body, err;
	mh_buf_init(&body, 0);
	mh_buf_init(&err, 0);
	int auth = mh_auth_user(c, db, &u);
	/* La connexion au caster SSR peut durer jusqu'à 30 s : la base est rendue avant. */
	mh_db_release(c->app->db, db);
	if (auth != 0)
		return;
	if (mh_body(c, "SourcetableQuery", f, 6) != 0)
		goto done;
	if (!mh_require(c, &u, MH_ROLE_OPERATOR))
		goto fields;
	sl host = trim(fld(&f[0]));
	if (!host.n || memchr(host.p, '/', host.n) || memchr(host.p, ' ', host.n)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "adresse du caster SSR requise (nom ou IP, sans URL)", 0);
		goto fields;
	}
	bool tls = f[2].present && f[2].b;
	int64_t port = f[1].present ? f[1].i : (tls ? 443 : 2101);
	if (port < 1 || port > 65535) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "port invalide", 0);
		goto fields;
	}
	int rc = mh_srctab_fetch_sourcetable(host.p, host.n, (uint16_t)port, tls, 30.0, &body, &err);
	if (rc != 0) {
		mh_buf m;
		mh_buf_init(&m, 0);
		if (rc > 0) {
			mh_buf_put(&m, host.p, host.n);
			mh_buf_putf(&m, ":%" PRId64 " ne répond pas (30 s)%s", port,
				    tls ? "" : " ; essayer TLS sur le port 443 ?");
		} else {
			mh_buf_puts(&m, "sourcetable de ");
			mh_buf_put(&m, host.p, host.n);
			mh_buf_putf(&m, ":%" PRId64 " illisible : ", port);
			mh_buf_put(&m, err.data ? err.data : "", err.len);
		}
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, mh_buf_failed(&m) ? "" : m.data, 0);
		mh_buf_free(&m);
		goto fields;
	}
	json_t *streams = mh_srctab_streams(body.data ? body.data : "", body.len);
	if (!streams) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto fields;
	}
	size_t n_ssr = 0, n_eph = 0, i;
	json_t *it;
	json_array_foreach(streams, i, it)
	{
		const char *cat = json_string_value(json_object_get(it, "category"));
		n_ssr += cat && !strcmp(cat, "ssr");
		n_eph += cat && !strcmp(cat, "eph");
	}
	mh_resp_json(c, 200,
		     json_pack("{s:s%,s:I,s:b,s:I,s:I,s:I,s:o}", "host", host.p, host.n, "port", (json_int_t)port, "tls",
			       tls, "total", (json_int_t)json_array_size(streams), "ssr", (json_int_t)n_ssr, "eph",
			       (json_int_t)n_eph, "streams", streams));
fields:
	mh_fields_free(f, 6);
done:
	mh_user_free(&u);
	mh_buf_free(&body);
	mh_buf_free(&err);
}
