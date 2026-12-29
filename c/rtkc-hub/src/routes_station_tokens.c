/*
 * Jetons des stations et message de l'opérateur (crates/hub/src/api/station.rs : issue_token,
 * mint_token_tx, list_tokens, rotate_token, revoke_token, operator_message). Le secret d'un
 * jeton `st1.<id12>.<secret32>` n'est rendu qu'une fois ; seule son empreinte est gardée (jeton_rapide.h).
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "attente.h"
#include "chrono.h"
#include "json.h"
#include "liaison_sql.h"
#include "log.h"
#include "outils_routes.h"
#include "query.h"
#include "routes.h"
#include "routes_bases.h"
#include "sql_rust.h"
#include "suivi_stations.h"
#include "station.h"
#include "jeton_rapide.h"
#include "text.h"

#include "mh_common.h"

static const char *const SCOPES[6] = {"status:read",    "telemetry:write", "reference:declare",
				      "metadata:write", "operations:read", "receiver:update"};

static bool known_scope(const char *s, size_t n)
{
	for (size_t i = 0; i < 6; i++)
		if (strlen(SCOPES[i]) == n && !memcmp(SCOPES[i], s, n))
			return true;
	return false;
}

/* Étape d'une transaction avec une valeur JSON à lier : texte de serde_json dans `out`. */
static bool dump(mh_ctx *c, mh_db *db, json_t *v, mh_buf *out)
{
	int rc = v ? mh_json_dump(v, out) : -1;
	json_decref(v);
	if (rc == 0)
		return true;
	mh_db_rollback(db);
	mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
	return false;
}

/* POST /api/v1/bases/{mp}/station-tokens (opérateur) */
void mh_h_station_issue_token(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[2] = {{.name = "scopes", .type = MH_T_OPT_STRVEC}, {.name = "expires_days", .type = MH_T_OPT_I64}};
	char id[13], secret[33] = "", hash[MH_PHC_MAX];
	mh_buf arr, det;
	mh_buf_init(&arr, 0);
	mh_buf_init(&det, 0);
	json_t *scopes = nullptr;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t mpl;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp || mh_body(c, "IssueToken", f, 2) != 0 || !mh_require(c, &u, MH_ROLE_OPERATOR) ||
	    mh_step_up(c, db, &u) != 0)
		goto done;
	/* scopes.unwrap_or(["status:read"]) */
	char *def[1] = {(char *)"status:read"};
	size_t defl[1] = {11};
	char **sv = f[0].present ? f[0].sv : def;
	size_t *svl = f[0].present ? f[0].svl : defl, nsv = f[0].present ? f[0].nsv : 1;
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "BEGIN refusé", 0);
		goto done;
	}
	bool ok = nsv > 0;
	for (size_t i = 0; ok && i < nsv; i++)
		ok = known_scope(sv[i], svl[i]);
	if (!ok) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
			     "portées possibles : status:read, telemetry:write, reference:declare, metadata:write, operations:read, receiver:update",
			     0);
		goto done;
	}
	if (mh_nul_500(c, mp, mpl)) {
		mh_db_rollback(db);
		goto done;
	}
	const char *v0[1] = {mp};
	static const unsigned t0[1] = {MH_OID_TEXT};
	PGresult *r = mh_qt(db, SQL_ST_MINT_EXISTS, 1, v0, nullptr, t0);
	bool exists = mh_db_ok(r) && PQntuples(r) == 1 && mh_db_bool(r, 0, 0);
	if (mh_tx_step(c, db, r) != 0)
		goto done;
	if (!exists) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	if (mh_random_token(id, 12) != 0 || mh_random_token(secret, 32) != 0 ||
	    mh_jeton_empreinte(secret, 32, hash) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "aléa ou argon2 indisponible", 0);
		goto done;
	}
	bool has_days = f[1].present;
	int64_t days = has_days ? (f[1].i < 1 ? 1 : f[1].i > 3650 ? 3650 : f[1].i) : 0;
	char by[32], ds[32];
	mh_i64s(u.id, by);
	mh_i64s(days, ds);
	mh_pg_text_array(sv, svl, nsv, &arr);
	scopes = json_array();
	for (size_t i = 0; scopes && i < nsv; i++)
		if (json_array_append_new(scopes, json_stringn(sv[i], svl[i])) != 0) {
			json_decref(scopes);
			scopes = nullptr;
		}
	if (mh_buf_failed(&arr) || !scopes) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	const char *v1[6] = {id, mp, hash, arr.data, by, has_days ? ds : nullptr};
	static const unsigned t1[6] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT_ARRAY, MH_OID_INT8, MH_OID_INT4};
	if (mh_tx_step(c, db, mh_qt(db, SQL_ST_MINT_INSERT, 6, v1, nullptr, t1)) != 0)
		goto done;
	if (!dump(c, db, json_pack("{s:s, s:O}", "token_id", id, "scopes", scopes), &det))
		goto done;
	const char *v2[3] = {by, mp, det.data};
	static const unsigned t2[3] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_JSONB};
	if (mh_tx_step(c, db, mh_qt(db, SQL_ST_MINT_LOG, 3, v2, nullptr, t2)) != 0)
		goto done;
	if (mh_db_commit(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "COMMIT refusé", 0);
		goto done;
	}
	char tok[64];
	snprintf(tok, sizeof tok, "st1.%s.%s", id, secret);
	json_t *o = json_pack("{s:s, s:s, s:s%, s:O, s:o, s:s}", "token", tok, "token_id", id, "mountpoint", mp, mpl,
			      "scopes", scopes, "expires_in_days", has_days ? json_integer(days) : json_null(), "note",
			      "secret affiché une seule fois ; seule son empreinte est conservée");
	mh_wipe(tok, sizeof tok);
	if (o)
		mh_resp_json(c, 200, o);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
done:
	mh_user_free(&u);
out:
	mh_wipe(secret, sizeof secret);
	json_decref(scopes);
	mh_buf_free(&arr);
	mh_buf_free(&det);
	mh_fields_free(f, 2);
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/bases/{mp}/station-tokens (opérateur) */
void mh_h_station_list_tokens(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t mpl;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp || !mh_require(c, &u, MH_ROLE_OPERATOR) || mh_nul_500(c, mp, mpl))
		goto done;
	const char *v[1] = {mp};
	static const unsigned t[1] = {MH_OID_TEXT};
	json_t *toks = mh_json_cell(c, mh_qt(db, SQL_ST_TOKENS, 1, v, nullptr, t));
	if (toks)
		mh_resp_json(c, 200, json_pack("{s:s%, s:o}", "mountpoint", mp, mpl, "tokens", toks));
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* POST /api/v1/station-tokens/{id}/rotate (opérateur) */
void mh_h_station_rotate_token(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	char nid[13], secret[33] = "", hash[MH_PHC_MAX];
	char *mp = nullptr, *scopes_txt = nullptr;
	json_t *scopes = nullptr;
	mh_buf d1, d2, msg;
	mh_buf_init(&d1, 0);
	mh_buf_init(&d2, 0);
	mh_buf_init(&msg, 0);
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t idl;
	const char *id = mh_bases_path(c, "id", &idl);
	if (!id || !mh_require(c, &u, MH_ROLE_OPERATOR) || mh_step_up(c, db, &u) != 0)
		goto done;
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "BEGIN refusé", 0);
		goto done;
	}
	if (mh_nul_500(c, id, idl)) {
		mh_db_rollback(db);
		goto done;
	}
	const char *v0[1] = {id};
	static const unsigned t0[1] = {MH_OID_TEXT};
	PGresult *r = mh_qt(db, SQL_ST_ROT_OLD, 1, v0, nullptr, t0);
	if (!mh_db_ok(r)) {
		(void)!mh_tx_step(c, db, r);
		goto done;
	}
	if (PQntuples(r) == 0) {
		PQclear(r);
		mh_db_rollback(db);
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	if (!mh_db_bool(r, 0, 3) || !PQgetisnull(r, 0, 4)) {
		PQclear(r);
		mh_db_rollback(db);
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "jeton révoqué, expiré ou déjà remplacé", 0);
		goto done;
	}
	mp = strdup(PQgetvalue(r, 0, 0));
	scopes_txt = strdup(PQgetvalue(r, 0, 1));
	bool has_exp = !PQgetisnull(r, 0, 2);
	int64_t exp_us = 0;
	bool exp_ok = !has_exp || mh_pg_ts_epoch_us(PQgetvalue(r, 0, 2), &exp_us);
	PQclear(r);
	if (!mp || !scopes_txt || !exp_ok) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "lecture du jeton", 0);
		goto done;
	}
	if (mh_random_token(nid, 12) != 0 || mh_random_token(secret, 32) != 0 ||
	    mh_jeton_empreinte(secret, 32, hash) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "aléa ou argon2 indisponible", 0);
		goto done;
	}
	/* ((e − maintenant).num_days().max(1)).max(30) */
	char ds[32];
	if (has_exp) {
		struct timespec now;
		clock_gettime(CLOCK_REALTIME, &now);
		int64_t now_us = (int64_t)now.tv_sec * 1000000 + now.tv_nsec / 1000;
		int64_t days = (exp_us - now_us) / 1000000 / 86400; /* troncature vers zéro, comme chrono */
		days = days < 1 ? 1 : days;
		days = days < 30 ? 30 : days;
		mh_i64s(days, ds);
	}
	char by[32];
	mh_i64s(u.id, by);
	/* scopes relus en texte[] de PostgreSQL ({a,b}) : renvoyés tels quels */
	const char *v1[6] = {nid, mp, hash, scopes_txt, by, has_exp ? ds : nullptr};
	static const unsigned t1[6] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT_ARRAY, MH_OID_INT8, MH_OID_INT4};
	if (mh_tx_step(c, db, mh_qt(db, SQL_ST_ROT_INSERT, 6, v1, nullptr, t1)) != 0)
		goto done;
	const char *v2[2] = {id, nid};
	static const unsigned t2[2] = {MH_OID_TEXT, MH_OID_TEXT};
	r = mh_qt(db, SQL_ST_ROT_UPDATE, 2, v2, nullptr, t2);
	char deadline[40] = "";
	bool dl = mh_db_ok(r) && PQntuples(r) == 1 && mh_utc3(PQgetvalue(r, 0, 0), deadline);
	if (mh_tx_step(c, db, r) != 0)
		goto done;
	if (!dl) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "échéance illisible", 0);
		goto done;
	}
	mh_buf_putf(&msg,
		    "jeton %s remplacé : il cesse de fonctionner le %s ; installer le nouveau jeton remis par l'opérateur",
		    id, deadline);
	if (mh_buf_failed(&msg) ||
	    !dump(c, db, json_pack("{s:s, s:s, s:s, s:s}", "token_id", id, "replaced_by", nid, "valid_until_utc", deadline,
				   "reason", "rotation"),
		  &d1))
		goto done;
	const char *v3[3] = {mp, msg.data, d1.data};
	static const unsigned t3[3] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
	if (mh_tx_step(c, db, mh_qt(db, SQL_ST_ROT_EVENT, 3, v3, nullptr, t3)) != 0)
		goto done;
	if (!dump(c, db, json_pack("{s:s, s:s}", "old_token_id", id, "new_token_id", nid), &d2))
		goto done;
	const char *v4[3] = {by, mp, d2.data};
	static const unsigned t4[3] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_JSONB};
	if (mh_tx_step(c, db, mh_qt(db, SQL_ST_ROT_LOG, 3, v4, nullptr, t4)) != 0)
		goto done;
	if (mh_db_commit(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "COMMIT refusé", 0);
		goto done;
	}
	/* portées : texte[] de PostgreSQL relu en liste (aucune portée ne contient virgule ni accolade) */
	scopes = json_array();
	size_t sl = strlen(scopes_txt);
	if (scopes && sl >= 2 && scopes_txt[0] == '{' && scopes_txt[sl - 1] == '}') {
		const char *p = scopes_txt + 1, *end = scopes_txt + sl - 1;
		while (p < end) {
			const char *q = memchr(p, ',', (size_t)(end - p));
			q = q ? q : end;
			if (json_array_append_new(scopes, json_stringn(p, (size_t)(q - p))) != 0)
				break;
			p = q + 1;
		}
	}
	char tok[64];
	snprintf(tok, sizeof tok, "st1.%s.%s", nid, secret);
	json_t *o = scopes ? json_pack("{s:s, s:s, s:s, s:O, s:s%, s:s, s:s}", "token", tok, "token_id", nid, "mountpoint",
				       mp, "scopes", scopes, "replaces", id, idl, "old_valid_until_utc", deadline, "note",
				       "nouveau secret affiché une seule fois ; l'ancien jeton reste valable 24 h au plus")
			   : nullptr;
	mh_wipe(tok, sizeof tok);
	if (o)
		mh_resp_json(c, 200, o);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
done:
	mh_user_free(&u);
out:
	mh_wipe(secret, sizeof secret);
	free(mp);
	free(scopes_txt);
	json_decref(scopes);
	mh_buf_free(&d1);
	mh_buf_free(&d2);
	mh_buf_free(&msg);
	mh_db_release(c->app->db, db);
}

/* DELETE /api/v1/station-tokens/{id} (opérateur) */
void mh_h_station_revoke_token(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_buf det;
	mh_buf_init(&det, 0);
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t idl;
	const char *id = mh_bases_path(c, "id", &idl);
	if (!id || !mh_require(c, &u, MH_ROLE_OPERATOR) || mh_step_up(c, db, &u) != 0)
		goto done;
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "BEGIN refusé", 0);
		goto done;
	}
	if (mh_nul_500(c, id, idl)) {
		mh_db_rollback(db);
		goto done;
	}
	/* Verrou des acceptations : une liaison en cours se termine avant le retrait, ou le voit. */
	if (mh_attente_place(db) < 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "verrou des liaisons indisponible", 0);
		goto done;
	}
	const char *v0[1] = {id};
	static const unsigned t0[1] = {MH_OID_TEXT};
	PGresult *r = mh_qt(db, SQL_ST_REV_SELECT, 1, v0, nullptr, t0);
	if (!mh_db_ok(r)) {
		(void)!mh_tx_step(c, db, r);
		goto done;
	}
	if (PQntuples(r) == 0) {
		PQclear(r);
		mh_db_rollback(db);
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	char *mp = strdup(PQgetvalue(r, 0, 0));
	bool revoked = !PQgetisnull(r, 0, 1);
	PQclear(r);
	if (!mp) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	if (!revoked) {
		char by[32];
		mh_i64s(u.id, by);
		int rc = mh_tx_step(c, db, mh_qt(db, SQL_ST_REV_UPDATE, 1, v0, nullptr, t0));
		if (rc == 0) {
			const char *base[] = {mp};
			rc = mh_tx_step(c, db, mh_q(db, "UPDATE station_cles SET revoked_at=now()"
						     " WHERE mountpoint=$1 AND revoked_at IS NULL", 1, base, nullptr));
			if (rc == 0)
				rc = mh_tx_step(c, db, mh_q(db, SQL_LIAISON_ARRETER_BASE, 1, base, nullptr));
		}
		if (rc == 0 && dump(c, db, json_pack("{s:s}", "token_id", id), &det)) {
			const char *v2[3] = {by, mp, det.data};
			static const unsigned t2[3] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_JSONB};
			rc = mh_tx_step(c, db, mh_qt(db, SQL_ST_REV_LOG, 3, v2, nullptr, t2));
		} else {
			rc = -1;
		}
		if (rc != 0) {
			free(mp);
			goto done;
		}
	}
	free(mp);
	if (mh_db_commit(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "COMMIT refusé", 0);
		goto done;
	}
	mh_resp_json(c, 200, json_pack("{s:s%, s:b}", "token_id", id, idl, "revoked", 1));
done:
	mh_user_free(&u);
out:
	mh_buf_free(&det);
	mh_db_release(c->app->db, db);
}

/* POST /api/v1/bases/{mp}/station-message : à une base, ou à toutes (« * ») */
void mh_h_station_operator_message(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[2] = {{.name = "message", .type = MH_T_STR}, {.name = "severity", .type = MH_T_OPT_STR}};
	char *msg = nullptr;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t mpl;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp || mh_body(c, "OperatorMessage", f, 2) != 0 || !mh_require(c, &u, MH_ROLE_OPERATOR))
		goto done;
	size_t a, n;
	mh_trim_unicode(f[0].s, f[0].len, &a, &n);
	if (n == 0 || mh_utf8_chars(f[0].s + a, n) > 500) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "message de 1 à 500 caractères", 0);
		goto done;
	}
	const char *sev = f[1].present ? f[1].s : "info";
	size_t sevl = f[1].present ? f[1].len : 4;
	if (!((sevl == 4 && !memcmp(sev, "info", 4)) || (sevl == 7 && !memcmp(sev, "warning", 7)) ||
	      (sevl == 8 && !memcmp(sev, "critical", 8)))) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "gravité : info, warning ou critical", 0);
		goto done;
	}
	if (mh_nul_500(c, mp, mpl) || mh_nul_500(c, f[0].s + a, n) || !(msg = strndup(f[0].s + a, n)))
		goto done;
	const char *v[3] = {mp, sev, msg};
	static const unsigned t[3] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT};
	PGresult *r = mh_qt(db, SQL_ST_OPERATOR_MESSAGE, 3, v, nullptr, t);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	json_int_t sent = (json_int_t)mh_db_i64(r, 0, 0);
	PQclear(r);
	mh_resp_json(c, 200, json_pack("{s:I}", "sent_to", sent));
done:
	mh_user_free(&u);
out:
	free(msg);
	mh_fields_free(f, 2);
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/station-invitations?after=&limit= (opérateur) */
void mh_h_invitations_list(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_qfield q[2] = {{.name = "after", .type = MH_Q_STR}, {.name = "limit", .type = MH_Q_I64}};
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_query(c, q, 2) != 0 || !mh_require(c, &u, MH_ROLE_OPERATOR))
		goto done;
	const char *after = q[0].present ? q[0].s : "";
	size_t al = q[0].present ? q[0].len : 0;
	if (al > 80) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "curseur invalide", 0);
		goto done;
	}
	if (mh_nul_500(c, after, al))
		goto done;
	int64_t lim = q[1].present ? q[1].i : 100;
	lim = lim < 1 ? 1 : lim > 100 ? 100 : lim;
	char ls[32];
	mh_i64s(lim, ls);
	const char *v[2] = {after, ls};
	static const unsigned t[2] = {MH_OID_TEXT, MH_OID_INT8};
	PGresult *r = mh_qt(db, SQL_INV_LIST, 2, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	json_t *rows = json_array(), *last = nullptr;
	for (int i = 0; rows && i < PQntuples(r); i++) {
		json_t *o = mh_json_parse_serde(PQgetvalue(r, i, 0), (size_t)PQgetlength(r, i, 0));
		if (!o || json_array_append_new(rows, o) != 0) {
			json_decref(rows);
			rows = nullptr;
			break;
		}
		last = o;
	}
	int n = PQntuples(r);
	PQclear(r);
	if (!rows) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "JSON de la base illisible", 0);
		goto done;
	}
	json_t *next = json_null();
	if (n == lim && last && json_is_string(json_object_get(last, "id")))
		next = json_copy(json_object_get(last, "id"));
	mh_resp_json(c, 200, json_pack("{s:o, s:o}", "invitations", rows, "next", next));
done:
	mh_user_free(&u);
out:
	mh_qfields_free(q, 2);
	mh_db_release(c->app->db, db);
}

/* DELETE /api/v1/station-invitations/{id} (administrateur) */
void mh_h_invitations_revoke(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t idl;
	const char *id = mh_bases_path(c, "id", &idl);
	if (!id || !mh_require(c, &u, MH_ROLE_ADMIN) || mh_step_up(c, db, &u) != 0)
		goto done;
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "BEGIN refusé", 0);
		goto done;
	}
	if (mh_nul_500(c, id, idl)) {
		mh_db_rollback(db);
		goto done;
	}
	const char *v[1] = {id};
	static const unsigned t[1] = {MH_OID_TEXT};
	PGresult *r = mh_qt(db, SQL_INV_STATE, 1, v, nullptr, t);
	if (!mh_db_ok(r)) {
		(void)!mh_tx_step(c, db, r);
		goto done;
	}
	if (PQntuples(r) == 0) {
		PQclear(r);
		mh_db_rollback(db);
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	char state[16];
	snprintf(state, sizeof state, "%s", PQgetvalue(r, 0, 0));
	PQclear(r);
	if (!strcmp(state, "issued") || !strcmp(state, "expired")) {
		char by[32];
		mh_i64s(u.id, by);
		const char *vl[2] = {by, id};
		static const unsigned tl[2] = {MH_OID_INT8, MH_OID_TEXT};
		if (mh_tx_step(c, db, mh_qt(db, SQL_INV_REVOKE, 1, v, nullptr, t)) != 0 ||
		    mh_tx_step(c, db, mh_qt(db, SQL_INV_LOG, 2, vl, nullptr, tl)) != 0)
			goto done;
	} else if (strcmp(state, "revoked")) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_CONFLICT, nullptr, "invitation déjà consommée : révoquer l'accès actif séparément", 0);
		goto done;
	}
	if (mh_db_commit(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "COMMIT refusé", 0);
		goto done;
	}
	mh_resp_json(c, 200, json_pack("{s:s%, s:b}", "id", id, idl, "revoked", 1));
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

int mh_station_mint_tx(mh_ctx *c, mh_db *db, const char *mp, size_t mpl, char *const *sv, const size_t *svl, size_t nsv,
		       bool has_days, int64_t days, int64_t actor, char token[64], char id[13])
{
	char secret[33] = "", hash[MH_PHC_MAX];
	mh_buf arr, det;
	mh_buf_init(&arr, 0);
	mh_buf_init(&det, 0);
	json_t *scopes = nullptr;
	int rc = -1;
	bool ok = nsv > 0;
	for (size_t i = 0; ok && i < nsv; i++)
		ok = known_scope(sv[i], svl[i]);
	if (!ok) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
			     "portées possibles : status:read, telemetry:write, reference:declare, metadata:write, operations:read, receiver:update",
			     0);
		goto out;
	}
	if (mh_nul_500(c, mp, mpl)) {
		mh_db_rollback(db);
		goto out;
	}
	const char *v0[1] = {mp};
	static const unsigned t0[1] = {MH_OID_TEXT};
	PGresult *r = mh_qt(db, SQL_ST_MINT_EXISTS, 1, v0, nullptr, t0);
	bool exists = mh_db_ok(r) && PQntuples(r) == 1 && mh_db_bool(r, 0, 0);
	if (mh_tx_step(c, db, r) != 0)
		goto out;
	if (!exists) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto out;
	}
	if (mh_random_token(id, 12) != 0 || mh_random_token(secret, 32) != 0 || mh_jeton_empreinte(secret, 32, hash) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "aléa ou argon2 indisponible", 0);
		goto out;
	}
	days = has_days ? (days < 1 ? 1 : days > 3650 ? 3650 : days) : 0;
	char by[32], ds[32];
	mh_i64s(actor, by);
	mh_i64s(days, ds);
	mh_pg_text_array(sv, svl, nsv, &arr);
	scopes = json_array();
	for (size_t i = 0; scopes && i < nsv; i++)
		if (json_array_append_new(scopes, json_stringn(sv[i], svl[i])) != 0) {
			json_decref(scopes);
			scopes = nullptr;
		}
	if (mh_buf_failed(&arr) || !scopes) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto out;
	}
	const char *v1[6] = {id, mp, hash, arr.data, by, has_days ? ds : nullptr};
	static const unsigned t1[6] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT_ARRAY, MH_OID_INT8, MH_OID_INT4};
	if (mh_tx_step(c, db, mh_qt(db, SQL_ST_MINT_INSERT, 6, v1, nullptr, t1)) != 0)
		goto out;
	if (!dump(c, db, json_pack("{s:s, s:O}", "token_id", id, "scopes", scopes), &det))
		goto out;
	const char *v2[3] = {by, mp, det.data};
	static const unsigned t2[3] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_JSONB};
	if (mh_tx_step(c, db, mh_qt(db, SQL_ST_MINT_LOG, 3, v2, nullptr, t2)) != 0)
		goto out;
	snprintf(token, 64, "st1.%s.%s", id, secret);
	rc = 0;
out:
	mh_wipe(secret, sizeof secret);
	json_decref(scopes);
	mh_buf_free(&arr);
	mh_buf_free(&det);
	return rc;
}

/* ------------------------------------------------------------------ création des invitations */

static bool ident_ok(const char *s, size_t n)
{
	if (n == 0 || n > 80)
		return false;
	for (size_t i = 0; i < n; i++) {
		char ch = s[i];
		if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '-' || ch == '_'))
			return false;
	}
	return true;
}

static bool jstr_eq(const json_t *a, const json_t *b)
{
	return json_string_length(a) == json_string_length(b) &&
	       !memcmp(json_string_value(a), json_string_value(b), json_string_length(a));
}

/* invitations::validate */
static bool inv_valid(const json_t *entries, int64_t now_s, int32_t now_ns)
{
	size_t n = json_array_size(entries);
	for (size_t i = 0; i < n; i++) {
		const json_t *e = json_array_get(entries, i);
		const json_t *id = json_object_get(e, "id"), *sid = json_object_get(e, "station_id"),
			     *mp = json_object_get(e, "mountpoint"), *sec = json_object_get(e, "secret_sha256"),
			     *sc = json_object_get(e, "scopes"), *ex = json_object_get(e, "expires_at");
		if (!ident_ok(json_string_value(id), json_string_length(id)) ||
		    !ident_ok(json_string_value(sid), json_string_length(sid)))
			return false;
		for (size_t k = 0; k < i; k++) {
			const json_t *o = json_array_get(entries, k);
			if (jstr_eq(json_object_get(o, "id"), id) || jstr_eq(json_object_get(o, "station_id"), sid) ||
			    jstr_eq(json_object_get(o, "secret_sha256"), sec))
				return false;
		}
		size_t ml = json_string_length(mp), sl = json_string_length(sec);
		if (ml == 0 || ml > 128 || sl != 64)
			return false;
		const char *sv = json_string_value(sec);
		for (size_t k = 0; k < sl; k++)
			if (!((sv[k] >= '0' && sv[k] <= '9') || (sv[k] >= 'a' && sv[k] <= 'f')))
				return false;
		size_t ns = json_array_size(sc);
		if (ns == 0 || ns > 6)
			return false;
		for (size_t k = 0; k < ns; k++) {
			const json_t *x = json_array_get(sc, k);
			if (!known_scope(json_string_value(x), json_string_length(x)))
				return false;
			for (size_t j = 0; j < k; j++)
				if (jstr_eq(json_array_get(sc, j), x))
					return false;
		}
		int64_t es = json_integer_value(json_object_get(ex, "s"));
		int32_t en = (int32_t)json_integer_value(json_object_get(ex, "ns"));
		/* expires_at <= now || expires_at > now + 7 j */
		if (es < now_s || (es == now_s && en <= now_ns))
			return false;
		int64_t lim = now_s + 7 * 86400;
		if (es > lim || (es == lim && en > now_ns))
			return false;
	}
	return true;
}

/* POST /api/v1/station-invitations (admin) : lot d'invitations (secrets tirés par le client). */
void mh_h_invitations_create(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field ef[6] = {{.name = "id", .type = MH_T_STR},
			  {.name = "station_id", .type = MH_T_STR},
			  {.name = "mountpoint", .type = MH_T_STR},
			  {.name = "secret_sha256", .type = MH_T_STR},
			  {.name = "scopes", .type = MH_T_STRVEC},
			  {.name = "expires_at", .type = MH_T_UTC}};
	mh_field f[2] = {{.name = "id", .type = MH_T_STR},
			 {.name = "entries", .type = MH_T_STRUCTVEC, .sub = ef, .nsub = 6, .sub_name = "Entry", .deny = true}};
	bool parsed = false, tx = false;
	mh_buf canon, arr, det;
	mh_buf_init(&canon, 0);
	mh_buf_init(&arr, 0);
	mh_buf_init(&det, 0);
	json_t *ser = nullptr;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	{
		/* Body<Batch> en deny_unknown_fields */
		mh_buf err;
		mh_buf_init(&err, 0);
		const mh_slice *ct = mh_header_str(c, "content-type");
		int rc = 0;
		if (!ct || !mh_json_content_type(ct->p, ct->n)) {
			mh_buf_puts(&err, "Expected request with `Content-Type: application/json`");
			rc = -1;
		} else if (mh_serde_struct_deny(c->body, c->body_len, "Batch", f, 2, &err) != 0) {
			rc = -1;
		}
		if (rc != 0) {
			mh_buf m;
			mh_buf_init(&m, 0);
			mh_buf_puts(&m, "corps de requête invalide : ");
			mh_buf_put(&m, err.data ? err.data : "", err.len);
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr, mh_buf_failed(&m) ? "corps de requête invalide" : m.data, 0);
			mh_buf_free(&m);
			mh_buf_free(&err);
			goto done;
		}
		mh_buf_free(&err);
	}
	parsed = true;
	if (!mh_require(c, &u, MH_ROLE_ADMIN) || mh_step_up(c, db, &u) != 0)
		goto done;
	json_t *entries = f[1].j;
	size_t ne = json_array_size(entries);
	struct timespec now;
	clock_gettime(CLOCK_REALTIME, &now);
	if (!ident_ok(f[0].s, f[0].len) || ne == 0 || ne > 100) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "lot de 1 à 100 invitations et identifiant valide requis", 0);
		goto done;
	}
	if (!inv_valid(entries, (int64_t)now.tv_sec, (int32_t)now.tv_nsec)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "invitation invalide, dupliquée ou hors durée maximale de 7 jours", 0);
		goto done;
	}
	/* digest(serde_json::to_value(&b)) : forme canonique, SHA-256 */
	json_t *se = json_array();
	for (size_t i = 0; se && i < ne; i++) {
		const json_t *e = json_array_get(entries, i);
		const json_t *ex = json_object_get(e, "expires_at");
		char t[64];
		json_t *o = mh_chrono_ser(json_integer_value(json_object_get(ex, "s")),
					  (int32_t)json_integer_value(json_object_get(ex, "ns")), t)
				    ? json_pack("{s:O, s:O, s:O, s:O, s:O, s:s}", "id", json_object_get(e, "id"), "station_id",
						json_object_get(e, "station_id"), "mountpoint", json_object_get(e, "mountpoint"),
						"secret_sha256", json_object_get(e, "secret_sha256"), "scopes",
						json_object_get(e, "scopes"), "expires_at", t)
				    : nullptr;
		if (!o || json_array_append_new(se, o) != 0) {
			json_decref(se);
			se = nullptr;
		}
	}
	ser = se ? json_pack("{s:s%, s:o}", "id", f[0].s, f[0].len, "entries", se) : nullptr;
	char hash[65];
	if (!ser || mh_json_dump(ser, &canon) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	mh_sha256_hex(canon.data, canon.len, hash);
	for (size_t i = 0; i < ne; i++) {
		const json_t *mp = json_object_get(json_array_get(entries, i), "mountpoint");
		if (memchr(json_string_value(mp), 0, json_string_length(mp))) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, "octet nul", 0);
			goto done;
		}
	}
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "BEGIN refusé", 0);
		goto done;
	}
	tx = true;
	const char *v0[1] = {f[0].s};
	static const unsigned t0[1] = {MH_OID_TEXT};
	PGresult *r = mh_qt(db, SQL_INV_LOCK, 1, v0, nullptr, t0);
	if (!mh_db_ok(r))
		goto dberr;
	PQclear(r);
	r = mh_qt(db, SQL_INV_EXISTING, 1, v0, nullptr, t0);
	if (!mh_db_ok(r))
		goto dberr;
	if (PQntuples(r) == 1) {
		bool same = !strcmp(PQgetvalue(r, 0, 0), hash);
		PQclear(r);
		mh_db_rollback(db);
		tx = false;
		if (!same)
			mh_api_error(c, MH_E_CONFLICT, nullptr, "identifiant de lot déjà utilisé avec un autre contenu", 0);
		else
			mh_resp_json(c, 200, json_pack("{s:s%, s:I, s:b}", "batch_id", f[0].s, f[0].len, "count", (json_int_t)ne,
						       "replayed", 1));
		goto done;
	}
	PQclear(r);
	char by[32];
	mh_i64s(u.id, by);
	const char *v1[3] = {f[0].s, hash, by};
	static const unsigned t1[3] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_INT8};
	r = mh_qt(db, SQL_INV_BATCH, 3, v1, nullptr, t1);
	if (!mh_db_ok(r))
		goto dberr;
	PQclear(r);
	for (size_t i = 0; i < ne; i++) {
		const json_t *e = json_array_get(entries, i);
		const json_t *sc = json_object_get(e, "scopes"), *ex = json_object_get(e, "expires_at");
		char *sv[6];
		size_t svl[6], ns = json_array_size(sc);
		for (size_t k = 0; k < ns && k < 6; k++) {
			sv[k] = (char *)json_string_value(json_array_get(sc, k));
			svl[k] = json_string_length(json_array_get(sc, k));
		}
		mh_buf_reset(&arr);
		mh_pg_text_array(sv, svl, ns, &arr);
		char pg[64];
		if (mh_buf_failed(&arr) || !mh_chrono_pg(json_integer_value(json_object_get(ex, "s")),
							 (int32_t)json_integer_value(json_object_get(ex, "ns")), pg)) {
			mh_db_rollback(db);
			tx = false;
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
			goto done;
		}
		const char *v2[7] = {json_string_value(json_object_get(e, "id")), f[0].s,
				     json_string_value(json_object_get(e, "station_id")),
				     json_string_value(json_object_get(e, "mountpoint")),
				     json_string_value(json_object_get(e, "secret_sha256")), arr.data, pg};
		static const unsigned t2[7] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT,	   MH_OID_TEXT,
					       MH_OID_TEXT, MH_OID_TEXT_ARRAY, 1184u};
		r = mh_qt(db, SQL_INV_REMPLACER, 1, v2 + 2, nullptr, t2 + 2);
		if (!mh_db_ok(r))
			goto dberr;
		PQclear(r);
		r = mh_qt(db, SQL_INV_ENTRY, 7, v2, nullptr, t2);
		if (!mh_db_ok(r))
			goto dberr;
		PQclear(r);
	}
	json_t *dj = json_pack("{s:I}", "count", (json_int_t)ne);
	int dr = dj ? mh_json_dump(dj, &det) : -1;
	json_decref(dj);
	const char *v3[3] = {by, f[0].s, det.data};
	static const unsigned t3[3] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_JSONB};
	r = dr == 0 ? mh_qt(db, SQL_INV_CREATED_LOG, 3, v3, nullptr, t3) : nullptr;
	if (!mh_db_ok(r))
		goto dberr;
	PQclear(r);
	if (mh_db_commit(db) != 0) {
		tx = false;
		mh_api_error(c, MH_E_INTERNAL, nullptr, "COMMIT refusé", 0);
		goto done;
	}
	tx = false;
	mh_resp_json(c, 200, json_pack("{s:s%, s:I, s:b}", "batch_id", f[0].s, f[0].len, "count", (json_int_t)ne, "replayed", 0));
	goto done;
dberr:
	mh_db_error(c, r);
	PQclear(r);
done:
	if (tx)
		mh_db_rollback(db);
	mh_user_free(&u);
out:
	json_decref(ser);
	if (parsed)
		mh_fields_free(f, 2);
	mh_buf_free(&canon);
	mh_buf_free(&arr);
	mh_buf_free(&det);
	mh_db_release(c->app->db, db);
}
