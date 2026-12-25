/*
 * Jeton des comptes IA (crates/hub/src/api/agent.rs : parse_token, check_scope, authenticate),
 * appelé par l'extracteur du compte (comptes.c : mh_auth_user). Voir routes_agent.c pour l'écart
 * du cache de 60 s du Rust.
 */
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "comptes.h"
#include "garde.h"
#include "outils_routes.h"
#include "quotas.h"
#include "sql_rust.h"

#include "mh_common.h"

/* agent::parse_token */
static bool parse_token(const char *t, size_t n, char id[13], char secret[33])
{
	if (n != 4 + 12 + 1 + 32 || memcmp(t, "ai1.", 4) || t[16] != '.')
		return false;
	for (size_t i = 4; i < n; i++) {
		char ch = t[i];
		if (i == 16)
			continue;
		if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9')))
			return false;
	}
	memcpy(id, t + 4, 12);
	id[12] = '\0';
	memcpy(secret, t + 17, 32);
	secret[32] = '\0';
	return true;
}

int mh_agent_auth(mh_ctx *c, mh_db *db, const char *tok, size_t n, mh_user *u)
{
	/* agent::check_scope, sur le chemin que le routeur sert (garde.c) */
	if (!mh_agent_in_scope(c->req)) {
		mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
		return -1;
	}
	char id[13], secret[33];
	if (!parse_token(tok, n, id, secret)) {
		mh_api_error(c, MH_E_UNAUTHORIZED, nullptr, nullptr, 0);
		return -1;
	}
	const char *v[1] = {id};
	static const unsigned t[1] = {MH_OID_TEXT};
	PGresult *r = mh_qt(db, SQL_AG_AUTH, 1, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		mh_wipe(secret, sizeof secret);
		return -1;
	}
	if (PQntuples(r) != 1) {
		PQclear(r);
		mh_wipe(secret, sizeof secret);
		mh_api_error(c, MH_E_UNAUTHORIZED, nullptr, nullptr, 0);
		return -1;
	}
	bool ok = mh_password_verify(secret, 32, PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0), 0);
	mh_wipe(secret, sizeof secret);
	ok = ok && !mh_db_bool(r, 0, 4) && !mh_db_bool(r, 0, 5) && !mh_db_bool(r, 0, 3);
	if (!ok) {
		PQclear(r);
		mh_api_error(c, MH_E_UNAUTHORIZED, nullptr, nullptr, 0);
		return -1;
	}
	mh_buf name;
	mh_buf_init(&name, 0);
	mh_buf_puts(&name, "ia:");
	mh_buf_put(&name, PQgetvalue(r, 0, 2), (size_t)PQgetlength(r, 0, 2));
	int64_t uid = mh_db_i64(r, 0, 1);
	PQclear(r);
	if (mh_buf_failed(&name)) {
		mh_buf_free(&name);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		return -1;
	}
	PQclear(mh_qt(db, SQL_AG_TOUCH, 1, v, nullptr, t));
	char key[32];
	snprintf(key, sizeof key, "agent:%s", id);
	uint64_t wait = mh_limiter_check(mh_limiter(), key, 120.0, mh_now_s());
	if (wait) {
		mh_buf_free(&name);
		mh_api_error(c, MH_E_TOO_MANY, nullptr, nullptr, (long)wait);
		return -1;
	}
	u->id = uid;
	u->name_len = name.len;
	u->name = mh_buf_steal(&name, nullptr);
	u->role = MH_ROLE_VIEWER;
	u->agent = true;
	c->agent = true;
	mh_buf_free(&name);
	return u->name ? 0 : -1;
}

