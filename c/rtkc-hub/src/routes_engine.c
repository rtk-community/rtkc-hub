/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Moteur GNSS (api/engine.rs) : PPP temps réel des bases (/ppp), surveillance automatique
 * (/watch), réseau de lignes de base (/network). Les états sont écrits par le service gnss-ppp ;
 * les routes les lisent et règlent la ligne ssr_config et la table watch_config.
 */
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "castercfg.h"
#include "engine.h"
#include "json.h"
#include "messages_hub.h"
#include "outils_routes.h"
#include "query.h"
#include "routes_bases.h"
#include "log.h"
#include "sql_point_reference.h"
#include "sql_rust.h"
#include "text.h"
#include "watch.h"

#include "mh_common.h"

json_t *mh_eng_cell(const PGresult *r, int row, int col)
{
	if (PQgetisnull(r, row, col))
		return json_null();
	const char *v = PQgetvalue(r, row, col);
	switch (PQftype(r, col)) {
	case 16:
		return json_boolean(v[0] == 't');
	case 20:
	case 21:
	case 23:
		return json_integer(strtoll(v, nullptr, 10));
	case 701:
		return mh_eng_f64(strtod(v, nullptr));
	default:
		return json_stringn(v, (size_t)PQgetlength(r, row, col));
	}
}

static double dcell(const PGresult *r, int row, int col)
{
	return strtod(PQgetvalue(r, row, col), nullptr);
}

/* Erreur d'une fonction en anyhow::Result (ppp::settings…) : 500 quel que soit le code. */
static void internal(mh_ctx *c, PGresult *r)
{
	mh_api_error(c, MH_E_INTERNAL, nullptr, r ? PQresultErrorMessage(r) : "base", 0);
}

/* ppp::settings en valeur JSON : nullptr et 500 écrit si la lecture échoue. */
static json_t *ppp_settings(mh_ctx *c, mh_db *db)
{
	PGresult *r = mh_q(db, SQL_ENG_PPP_SETTINGS, 0, nullptr, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		internal(c, r);
		PQclear(r);
		return nullptr;
	}
	/* enabled, output_mountpoint, ppp_mountpoint, ppp_interval_s, ppp_log_interval_s,
	 * ppp_offset_warn_m, ppp_ar, atmo_enabled, ppp_iono_constraint, rtk_max_km, rtk_neighbours */
	const char *ssr = PQgetvalue(r, 0, 1);
	size_t ssrl = (size_t)PQgetlength(r, 0, 1);
	if (!PQgetisnull(r, 0, 2)) {
		size_t a, l;
		const char *m = PQgetvalue(r, 0, 2);
		mh_trim_unicode(m, (size_t)PQgetlength(r, 0, 2), &a, &l);
		if (l) {
			ssr = m + a;
			ssrl = l;
		}
	}
	json_t *o = json_object();
	if (o) {
		json_object_set_new(o, "ssr_mountpoint", json_stringn(ssr, ssrl));
		json_object_set_new(o, "interval_s", mh_eng_f64(fmax(dcell(r, 0, 3), 1.0)));
		json_object_set_new(o, "log_interval_s", mh_eng_f64(fmax(dcell(r, 0, 4), 5.0)));
		json_object_set_new(o, "offset_warn_m", mh_eng_f64(fmax(dcell(r, 0, 5), 0.001)));
		json_object_set_new(o, "ar", json_boolean(mh_db_bool(r, 0, 6)));
		json_object_set_new(o, "atmo", json_boolean(mh_db_bool(r, 0, 7)));
		json_object_set_new(o, "iono_constraint", json_boolean(mh_db_bool(r, 0, 8)));
		json_object_set_new(o, "combined_enabled", json_boolean(mh_db_bool(r, 0, 0)));
		json_object_set_new(o, "rtk_max_km", mh_eng_f64(dcell(r, 0, 9)));
		json_object_set_new(o, "rtk_neighbours", json_integer(mh_db_i64(r, 0, 10)));
	}
	PQclear(r);
	if (!o)
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
	return o;
}

/* Valeur JSON d'une requête (query_scalar::<Value>) ; nullptr et l'erreur écrite. */
static json_t *scalar(mh_ctx *c, PGresult *r)
{
	return mh_json_cell(c, r);
}

/* GET /api/v1/ppp */
void mh_h_engine_ppp_status(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (!mh_staff(c, &u))
		goto done;
	json_t *settings = ppp_settings(c, db);
	if (!settings)
		goto done;
	json_t *bases = scalar(c, mh_q(db, SQL_ENG_PPP_BASES, 0, nullptr, nullptr));
	json_t *combined = bases ? scalar(c, mh_q(db, SQL_ENG_SSR_STATE, 0, nullptr, nullptr)) : nullptr;
	if (!bases || !combined) {
		json_decref(settings);
		json_decref(bases);
		goto done;
	}
	mh_resp_json(c, 200, json_pack("{s:o,s:o,s:o}", "settings", settings, "bases", bases, "combined", combined));
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/ppp/bases/{mp} */
void mh_h_engine_ppp_base(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t mpl;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp || !mh_staff(c, &u) || mh_nul_500(c, mp, mpl))
		goto done;
	const char *v[1] = {mp};
	PGresult *r = mh_q(db, SQL_ENG_PPP_BASE, 1, v, nullptr);
	if (mh_db_ok(r) && PQntuples(r) == 0) {
		PQclear(r);
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	mh_json_reply(c, r);
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/ppp/bases/{mp}/history?hours= */
void mh_h_engine_ppp_history(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_qfield q[1] = {{.name = "hours", .type = MH_Q_F64}};
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t mpl;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp || mh_query(c, q, 1) != 0)
		goto done;
	if (!mh_staff(c, &u) || mh_nul_500(c, mp, mpl))
		goto done;
	/* f64::clamp(0.1, 720.0) : NaN reste NaN */
	double h = q[0].present ? q[0].f : 24.0;
	if (h < 0.1)
		h = 0.1;
	else if (h > 720.0)
		h = 720.0;
	char secs[40];
	mh_f64s(h * 3600.0, secs);
	const char *v[2] = {mp, secs};
	static const unsigned t[2] = {MH_OID_TEXT, MH_OID_FLOAT8};
	mh_json_reply(c, mh_qt(db, SQL_ENG_PPP_HISTORY, 2, v, nullptr, t));
done:
	mh_qfields_free(q, 1);
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* POST /api/v1/ppp/bases/{mp}/adopt : src/routes_adoption.c (écart voulu avec le Rust). */

/* Vérifier une écriture et signaler toute erreur. L’appelant gère une éventuelle transaction. */
static int cfg_step(mh_ctx *c, PGresult *r)
{
	if (mh_db_ok(r)) {
		PQclear(r);
		return 0;
	}
	mh_db_error(c, r);
	PQclear(r);
	return -1;
}

static double clampf(double v, double lo, double hi)
{
	/* f64::clamp : NaN reste NaN */
	return v < lo ? lo : v > hi ? hi : v;
}

static int64_t clampi(int64_t v, int64_t lo, int64_t hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

enum { PS_MP, PS_INT, PS_LOG, PS_WARN, PS_AR, PS_ATMO, PS_IONO, PS_RTK_KM, PS_RTK_N, PS_N };

/* PATCH /api/v1/ppp */
void mh_h_engine_ppp_update_settings(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[PS_N] = {
		{.name = "ppp_mountpoint", .type = MH_T_OPT_STR},  {.name = "ppp_interval_s", .type = MH_T_OPT_F64},
		{.name = "ppp_log_interval_s", .type = MH_T_OPT_F64}, {.name = "ppp_offset_warn_m", .type = MH_T_OPT_F64},
		{.name = "ppp_ar", .type = MH_T_OPT_BOOL},	   {.name = "atmo_enabled", .type = MH_T_OPT_BOOL},
		{.name = "ppp_iono_constraint", .type = MH_T_OPT_BOOL}, {.name = "rtk_max_km", .type = MH_T_OPT_F64},
		{.name = "rtk_neighbours", .type = MH_T_OPT_I32}};
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_body(c, "PppSettingsBody", f, PS_N) != 0)
		goto done;
	if (!mh_require(c, &u, MH_ROLE_OPERATOR))
		goto fields;
	size_t a = 0;
	if (f[PS_MP].present) {
		size_t l;
		mh_trim_unicode(f[PS_MP].s, f[PS_MP].len, &a, &l);
		if (l && !mh_valid_mountpoint(f[PS_MP].s + a, l)) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "mountpoint SSR invalide", 0);
			goto fields;
		}
		if (mh_nul_500(c, f[PS_MP].s + a, l))
			goto fields;
		f[PS_MP].s[a + l] = '\0';
	}
	if (f[PS_RTK_KM].present && !(f[PS_RTK_KM].d >= 1.0 && f[PS_RTK_KM].d <= 500.0)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "rtk_max_km : entre 1 et 500 km", 0);
		goto fields;
	}
	if (f[PS_RTK_N].present && (f[PS_RTK_N].i < 1 || f[PS_RTK_N].i > 6)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "rtk_neighbours : entre 1 et 6", 0);
		goto fields;
	}
	/* Une seule demande peut modifier le calcul PPP et le contrôle par voisines. */
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto fields;
	}
	if (f[PS_MP].present) {
		const char *v[1] = {f[PS_MP].s + a};
		static const unsigned t[1] = {MH_OID_TEXT};
		if (cfg_step(c, mh_qt(db, SQL_ENG_PPP_SET_MOUNTPOINT, 1, v, nullptr, t)) != 0)
			goto annuler;
	}
	static const unsigned tf[1] = {MH_OID_FLOAT8}, tb[1] = {MH_OID_BOOL}, ti[1] = {MH_OID_INT4};
	char s[40];
	const char *v[1] = {s};
#define PSET_F(F, SQL, LO, HI)                                                                         \
	if (f[F].present) {                                                                            \
		mh_f64s(clampf(f[F].d, (LO), (HI)), s);                                                \
		if (cfg_step(c, mh_qt(db, SQL, 1, v, nullptr, tf)) != 0)                               \
			goto annuler;                                                                  \
	}
#define PSET_B(F, SQL)                                                                                 \
	if (f[F].present) {                                                                            \
		snprintf(s, sizeof s, "%s", f[F].b ? "true" : "false");                               \
		if (cfg_step(c, mh_qt(db, SQL, 1, v, nullptr, tb)) != 0)                               \
			goto annuler;                                                                  \
	}
	PSET_F(PS_INT, SQL_ENG_PPP_SET_INTERVAL, 1.0, 60.0)
	PSET_F(PS_LOG, SQL_ENG_PPP_SET_LOG_INTERVAL, 5.0, 3600.0)
	PSET_F(PS_WARN, SQL_ENG_PPP_SET_OFFSET_WARN, 0.001, 10.0)
	PSET_B(PS_AR, SQL_ENG_PPP_SET_AR)
	PSET_B(PS_ATMO, SQL_ENG_PPP_SET_ATMO)
	PSET_B(PS_IONO, SQL_ENG_PPP_SET_IONO)
	PSET_F(PS_RTK_KM, SQL_ENG_PPP_SET_RTK_MAX_KM, 1.0, 500.0)
	if (f[PS_RTK_N].present) {
		snprintf(s, sizeof s, "%" PRId64, f[PS_RTK_N].i);
		if (cfg_step(c, mh_qt(db, SQL_ENG_PPP_SET_RTK_NEIGHBOURS, 1, v, nullptr, ti)) != 0)
			goto annuler;
	}
#undef PSET_F
#undef PSET_B
	json_t *o = ppp_settings(c, db);
	if (!o)
		goto annuler;
	if (mh_db_commit(db) != 0) {
		json_decref(o);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto annuler;
	}
	mh_resp_json(c, 200, o);
	goto fields;
annuler:
	mh_db_rollback(db);
fields:
	mh_fields_free(f, PS_N);
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ surveillance automatique */

/* engine::watch_get (le contrôle require_staff compris) : réponse écrite. */
static void watch_get(mh_ctx *c, mh_db *db, const mh_user *u)
{
	if (!mh_staff(c, u))
		return;
	PGresult *r = mh_q(db, SQL_ENG_WATCH_CONFIG, 0, nullptr, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		internal(c, r);
		PQclear(r);
		return;
	}
	json_t *cfg = json_object();
	for (int k = 0; cfg && k < PQnfields(r); k++)
		json_object_set_new(cfg, PQfname(r, k), mh_eng_cell(r, 0, k));
	PQclear(r);
	json_t *counts = cfg ? scalar(c, mh_q(db, SQL_ENG_WATCH_COUNTS, 0, nullptr, nullptr)) : nullptr;
	if (!counts) {
		json_decref(cfg);
		return;
	}
	mh_resp_json(c, 200, json_pack("{s:o,s:o}", "config", cfg, "counts", counts));
}

/* GET /api/v1/watch */
void mh_h_engine_watch_get(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) == 0) {
		watch_get(c, db, &u);
		mh_user_free(&u);
	}
	mh_db_release(c->app->db, db);
}

enum { W_EN, W_WARN, W_CRIT, W_SUST, W_DEG, W_QUAR, W_REST, W_NOTIFY, W_CORR, W_AFTER, W_N };

#define WATCH_SET(COL, val, type)                                                                      \
	do {                                                                                           \
		const char *wv_[1] = {(val)};                                                          \
		static const unsigned wt_[1] = {type};                                                 \
		if (cfg_step(c, mh_qt(db, "UPDATE watch_config SET " COL " = $1, updated_at = now() WHERE id = 1", 1, \
				      wv_, nullptr, wt_)) != 0)                                        \
			goto fields;                                                                   \
	} while (0)
#define WATCH_B(COL, F)                                                                                \
	if (f[F].present)                                                                              \
	WATCH_SET(COL, f[F].b ? "true" : "false", MH_OID_BOOL)
#define WATCH_F(COL, x)                                                                                \
	do {                                                                                           \
		char ws_[40];                                                                          \
		mh_f64s((x), ws_);                                                                     \
		WATCH_SET(COL, ws_, MH_OID_FLOAT8);                                                    \
	} while (0)

/* PATCH /api/v1/watch */
void mh_h_engine_watch_patch(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[W_N] = {
		{.name = "enabled", .type = MH_T_OPT_BOOL},	  {.name = "move_warn_m", .type = MH_T_OPT_F64},
		{.name = "move_crit_m", .type = MH_T_OPT_F64},	  {.name = "sustain_min", .type = MH_T_OPT_I32},
		{.name = "auto_degrade", .type = MH_T_OPT_BOOL},  {.name = "auto_quarantine", .type = MH_T_OPT_BOOL},
		{.name = "auto_restore", .type = MH_T_OPT_BOOL},  {.name = "notify_owner", .type = MH_T_OPT_BOOL},
		{.name = "auto_correct", .type = MH_T_OPT_BOOL},  {.name = "correct_after_h", .type = MH_T_OPT_F64}};
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_body(c, "WatchBody", f, W_N) != 0)
		goto done;
	if (!mh_require(c, &u, MH_ROLE_OPERATOR))
		goto fields;
	if (f[W_WARN].present && !(f[W_WARN].d >= 0.005 && f[W_WARN].d <= 5.0)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "move_warn_m : entre 0,005 et 5 m", 0);
		goto fields;
	}
	if (f[W_CRIT].present && !(f[W_CRIT].d >= 0.01 && f[W_CRIT].d <= 50.0)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "move_crit_m : entre 0,01 et 50 m", 0);
		goto fields;
	}
	WATCH_B("enabled", W_EN);
	if (f[W_WARN].present)
		WATCH_F("move_warn_m", f[W_WARN].d);
	if (f[W_CRIT].present)
		WATCH_F("move_crit_m", f[W_CRIT].d);
	if (f[W_SUST].present) {
		char s[32];
		snprintf(s, sizeof s, "%" PRId64, clampi(f[W_SUST].i, 1, 1440));
		WATCH_SET("sustain_min", s, MH_OID_INT4);
	}
	WATCH_B("auto_degrade", W_DEG);
	WATCH_B("auto_quarantine", W_QUAR);
	WATCH_B("auto_restore", W_REST);
	WATCH_B("notify_owner", W_NOTIFY);
	WATCH_B("auto_correct", W_CORR);
	if (f[W_AFTER].present)
		WATCH_F("correct_after_h", clampf(f[W_AFTER].d, 0.5, 720.0));
	watch_get(c, db, &u);
fields:
	mh_fields_free(f, W_N);
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}
#undef WATCH_SET
#undef WATCH_B
#undef WATCH_F

/* GET /api/v1/watch/bases?verdict=&limit= */
void mh_h_engine_watch_bases(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	/* codes : PROPRE AU HUB C (le Rust l'ignore) ; voir mh_msg_codes_demandes. */
	mh_qfield q[3] = {{.name = "verdict", .type = MH_Q_STR},
			  {.name = "limit", .type = MH_Q_I64},
			  {.name = "codes", .type = MH_Q_STR}};
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_query(c, q, 3) != 0)
		goto done;
	if (q[0].present && mh_nul_500(c, q[0].s, q[0].len))
		goto done;
	char lim[32], own[32];
	snprintf(lim, sizeof lim, "%" PRId64, clampi(q[1].present ? q[1].i : 500, 1, 5000));
	mh_i64s(u.id, own);
	const char *v[3] = {q[0].present ? q[0].s : nullptr, lim, u.role == MH_ROLE_OWNER ? own : nullptr};
	static const unsigned t[3] = {MH_OID_TEXT, MH_OID_INT8, MH_OID_INT8};
	json_t *liste = mh_json_cell(c, mh_qt(db, SQL_ENG_WATCH_BASES, 3, v, nullptr, t));
	if (liste) {
		if (mh_msg_codes_demandes(q[2].present, q[2].s, q[2].len))
			mh_msg_annoter(liste, "summary", "summary_code", "summary_params");
		mh_resp_json(c, 200, liste);
	}
done:
	mh_qfields_free(q, 3);
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ réseau de lignes de base */

/* rtk::NETWORK_WINDOW_MIN */
#define NETWORK_WINDOW_MIN "30"

/* GET /api/v1/network */
void mh_h_engine_network(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_staff(c, &u)) {
		const char *v[1] = {NETWORK_WINDOW_MIN};
		static const unsigned t[1] = {MH_OID_INT4};
		mh_json_reply(c, mh_qt(db, SQL_ENG_NETWORK, 1, v, nullptr, t));
	}
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* POST /api/v1/network/adopt. Propre au hub C : une base dont la référence est au repère au sol est
 * écartée (« refused »), la solution du réseau ne disant pas si elle est au repère ou à l'antenne
 * (point_reference.h) ; 409 si toutes celles de la demande le sont. « expected_de », « expected_dn » et
 * « expected_du » (mètres, une seule base) : l'écart montré avant l'accord ; 409, sans rien écrire, s'il a changé. */
void mh_h_engine_network_adopt(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	enum { MPS, DE, DN, DU, NF };
	mh_field f[NF] = {[MPS] = {.name = "mountpoints", .type = MH_T_OPT_STRVEC},
			  [DE] = {.name = "expected_de", .type = MH_T_OPT_F64},
			  [DN] = {.name = "expected_dn", .type = MH_T_OPT_F64},
			  [DU] = {.name = "expected_du", .type = MH_T_OPT_F64}};
	mh_buf arr, names, msg, key;
	mh_buf_init(&arr, 0);
	mh_buf_init(&names, 0);
	mh_buf_init(&msg, 0);
	mh_buf_init(&key, 0);
	PGresult *r = nullptr, *ecartees = nullptr;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_body(c, "NetworkAdopt", f, NF) != 0)
		goto done;
	if (!mh_require(c, &u, MH_ROLE_OPERATOR))
		goto fields;
	if (f[0].present) {
		for (size_t i = 0; i < f[0].nsv; i++)
			if (mh_nul_500(c, f[0].sv[i], f[0].svl[i]))
				goto fields;
		mh_pg_text_array(f[0].sv, f[0].svl, f[0].nsv, &arr);
		if (mh_buf_failed(&arr)) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
			goto fields;
		}
	}
	bool montre = f[DE].present;
	if (montre != f[DN].present || montre != f[DU].present || (montre && (!f[MPS].present || f[MPS].nsv != 1))) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
			     "écart attendu : expected_de, expected_dn et expected_du, pour une seule base", 0);
		goto fields;
	}
	char de[40], dn[40], du[40], tol[40];
	mh_f64s(f[DE].d, de);
	mh_f64s(f[DN].d, dn);
	mh_f64s(f[DU].d, du);
	mh_f64s(MH_ADOPTION_ECART_VU_M, tol);
	const char *v1[5] = {f[MPS].present ? arr.data : nullptr, montre ? de : nullptr, montre ? dn : nullptr,
			     montre ? du : nullptr, tol};
	static const unsigned t1[5] = {MH_OID_TEXT_ARRAY, MH_OID_FLOAT8, MH_OID_FLOAT8, MH_OID_FLOAT8, MH_OID_FLOAT8};
	ecartees = mh_qt(db, SQL_RESEAU_ECARTEES, 1, v1, nullptr, t1);
	if (!mh_db_ok(ecartees)) {
		mh_db_error(c, ecartees);
		goto fields;
	}
	r = mh_qt(db, SQL_RESEAU_ALIGNER_POINT, 5, v1, nullptr, t1);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		goto fields;
	}
	int n = PQntuples(r), ne = PQntuples(ecartees);
	if (ne > 0) {
		mh_buf_puts(&msg, "référence au repère au sol, non alignée sur le réseau (la solution du réseau peut être à "
				  "l'antenne) : ");
		for (int i = 0; i < ne; i++) {
			mh_buf_puts(&msg, i ? ", " : "");
			mh_buf_puts(&msg, PQgetvalue(ecartees, i, 0));
		}
		if (mh_buf_failed(&msg)) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
			goto fields;
		}
		mh_warn("alignement sur le réseau : %s", msg.data);
		if (n == 0) {
			mh_api_error(c, MH_E_CONFLICT, nullptr, msg.data, 0);
			goto fields;
		}
	}
	if (n == 0 && montre) {
		PGresult *reste = mh_qt(db, SQL_RESEAU_ALIGNABLE, 1, v1, nullptr, t1);
		bool change = mh_db_ok(reste) && PQntuples(reste) == 1;
		PQclear(reste);
		if (change) {
			mh_warn("alignement sur le réseau : refusé (409), écart changé depuis l'affichage");
			mh_api_error(c, MH_E_CONFLICT, nullptr,
				     "l'écart mesuré par les voisines a changé depuis l'affichage : relisez la position", 0);
			goto fields;
		}
	}
	char **mps = calloc((size_t)n + 1, sizeof *mps);
	size_t *mpl = calloc((size_t)n + 1, sizeof *mpl);
	json_t *jn = json_array();
	if (!mps || !mpl || !jn) {
		free(mps);
		free(mpl);
		json_decref(jn);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto fields;
	}
	for (int i = 0; i < n; i++) {
		const char *mp = PQgetvalue(r, i, 0);
		size_t ml = (size_t)PQgetlength(r, i, 0);
		mps[i] = (char *)mp;
		mpl[i] = ml;
		json_array_append_new(jn, json_stringn(mp, ml));
		key.len = 0;
		mh_buf_putf(&key, "network:adopt:%s:%lld", mp, (long long)time(nullptr));
		msg.len = 0;
		/* le compte par son numéro, jamais par son nom (D4) */
		mh_buf_putf(&msg, "référence alignée sur le réseau par le compte n° %" PRId64 " : E ", u.id);
		mh_rs_fixed(&msg, dcell(r, i, 1), 3, true);
		mh_buf_puts(&msg, " N ");
		mh_rs_fixed(&msg, dcell(r, i, 2), 3, true);
		mh_buf_puts(&msg, " U ");
		mh_rs_fixed(&msg, dcell(r, i, 3), 3, true);
		mh_buf_puts(&msg, " m");
		if (!mh_buf_failed(&key) && !mh_buf_failed(&msg)) {
			(void)mh_alert_raise_mp(db, key.data, "info", "réseau", mp, msg.data);
			(void)mh_alert_resolve(db, key.data);
		}
		key.len = 0;
		mh_buf_puts(&key, "watch:moved:");
		mh_buf_put(&key, mp, ml);
		if (!mh_buf_failed(&key))
			(void)mh_alert_resolve(db, key.data);
	}
	mh_pg_text_array(mps, mpl, (size_t)n, &names);
	free(mps);
	free(mpl);
	if (mh_buf_failed(&names)) {
		json_decref(jn);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto fields;
	}
	const char *v2[1] = {names.data};
	PGresult *r2 = mh_qt(db, SQL_ENG_NETWORK_RESET, 1, v2, nullptr, t1);
	if (!mh_db_ok(r2)) {
		mh_db_error(c, r2);
		PQclear(r2);
		json_decref(jn);
		goto fields;
	}
	PQclear(r2);
	char err[256];
	(void)!mh_caster_sync(db, &c->app->cfg, err, sizeof err);
	json_t *rep = json_pack("{s:i,s:o}", "adopted", n, "mountpoints", jn);
	if (ne > 0) {
		json_t *je = json_array();
		for (int i = 0; i < ne; i++)
			json_array_append_new(je, json_string(PQgetvalue(ecartees, i, 0)));
		json_object_set_new(rep, "refused", je);
	}
	mh_resp_json(c, 200, rep);
fields:
	mh_fields_free(f, NF);
done:
	mh_user_free(&u);
out:
	PQclear(r);
	PQclear(ecartees);
	mh_buf_free(&arr);
	mh_buf_free(&names);
	mh_buf_free(&msg);
	mh_buf_free(&key);
	mh_db_release(c->app->db, db);
}
