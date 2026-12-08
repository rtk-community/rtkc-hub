/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Inventaire des accès DNS (crates/hub/src/api/dns_credentials.rs : list, create, remove, check),
 * administrateur seulement. Les secrets sont scellés (dns.c, comme dns_vault.rs) et jamais
 * rendus ; la vérification (check) est une action explicite, enregistrée avant tout appel au
 * fournisseur, jamais répétée automatiquement.
 */
#include <inttypes.h>
#include <openssl/rand.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dns.h"
#include "json.h"
#include "log.h"
#include "outils_routes.h"
#include "routes_bases.h"
#include "sql_rust.h"

#include "mh_common.h"

static int begin(mh_ctx *c, mh_db *db)
{
	if (mh_db_begin(db) == 0)
		return 0;
	mh_api_error(c, MH_E_INTERNAL, nullptr, "BEGIN refusé", 0);
	return -1;
}

/* Requête d'une transaction : résultat, ou nullptr et l'erreur écrite (transaction annulée). */
static PGresult *step(mh_ctx *c, mh_db *db, PGresult *r)
{
	if (mh_db_ok(r))
		return r;
	mh_db_error(c, r);
	PQclear(r);
	mh_db_rollback(db);
	return nullptr;
}

static int commit(mh_ctx *c, mh_db *db)
{
	if (mh_db_commit(db) == 0)
		return 0;
	mh_api_error(c, MH_E_INTERNAL, nullptr, "COMMIT refusé", 0);
	return -1;
}

/* GET /api/v1/dns-credentials (administrateur) : jamais de secret, ni scellé ni en clair. */
void mh_h_dns_credentials_list(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (!mh_require(c, &u, MH_ROLE_ADMIN))
		goto done;
	PGresult *r = mh_q(db, SQL_DNS_LIST, 0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	json_t *a = json_array();
	for (int i = 0; a && i < PQntuples(r); i++) {
		json_t *v = PQgetisnull(r, i, 0) ? nullptr
						 : mh_json_parse_serde(PQgetvalue(r, i, 0), (size_t)PQgetlength(r, i, 0));
		if (!v || json_array_append_new(a, v) != 0) {
			json_decref(a);
			a = nullptr;
		}
	}
	PQclear(r);
	if (!a)
		mh_api_error(c, MH_E_INTERNAL, nullptr, "JSON de la base illisible", 0);
	else
		mh_resp_json(c, 200, json_pack("{s:o}", "credentials", a));
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* dns_credentials::validate : nullptr, ou le message de l'erreur 400. */
static const char *validate(const char *provider, const char *zone, size_t zl, const json_t *cred)
{
	static const char *const CF[] = {"api_token"};
	static const char *const OVH[] = {"application_key", "application_secret", "consumer_key"};
	const char *const *keys;
	size_t nk;
	if (!strcmp(provider, "cloudflare")) {
		keys = CF;
		nk = 1;
	} else if (!strcmp(provider, "ovh")) {
		keys = OVH;
		nk = 3;
	} else {
		return "fournisseur invalide";
	}
	if (!json_is_object(cred))
		return "identifiants invalides";
	bool ok = mh_dns_valid_zone(zone, zl) && json_object_size(cred) == nk;
	for (size_t k = 0; ok && k < nk; k++)
		ok = mh_dns_field(cred, keys[k]) != nullptr;
	return ok ? nullptr : "zone ou identifiants invalides";
}

/* POST /api/v1/dns-credentials (administrateur, double authentification) */
void mh_h_dns_credentials_create(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	enum { F_PROVIDER, F_ZONE, F_CRED, NF };
	mh_field f[NF] = {{.name = "provider", .type = MH_T_STR},
			  {.name = "zone", .type = MH_T_STR},
			  {.name = "credentials", .type = MH_T_VALUE}};
	mh_buf plain, sealed, ident;
	mh_buf_init(&plain, 0);
	mh_buf_init(&sealed, 0);
	mh_buf_init(&ident, 0);
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_body_deny(c, "Create", f, NF) != 0 || !mh_require(c, &u, MH_ROLE_ADMIN) || mh_step_up(c, db, &u) != 0)
		goto done;
	/* un octet nul ne passe ni le fournisseur ni la zone : comparaisons sur la longueur */
	if (strlen(f[F_PROVIDER].s) != f[F_PROVIDER].len) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "fournisseur invalide", 0);
		goto done;
	}
	const char *e = validate(f[F_PROVIDER].s, f[F_ZONE].s, f[F_ZONE].len, f[F_CRED].j);
	if (e) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, e, 0);
		goto done;
	}
	char tok[25], id[32];
	if (mh_random_token(tok, 24) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "aléa indisponible", 0);
		goto done;
	}
	snprintf(id, sizeof id, "dns_%s", tok);
	mh_buf_putf(&ident, "%s:%s:%s", id, f[F_PROVIDER].s, f[F_ZONE].s);
	/* serde_json::to_vec(&credentials) puis dns_vault::seal */
	if (mh_buf_failed(&ident) || mh_json_dump(f[F_CRED].j, &plain) != 0 || mh_buf_failed(&plain) ||
	    mh_dns_seal(c->app->cfg.jwt_secret, ident.data, (const unsigned char *)(plain.data ? plain.data : ""),
			plain.len, &sealed) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "coffre DNS indisponible", 0);
		goto done;
	}
	if (begin(c, db) != 0)
		goto done;
	PGresult *r = step(c, db, mh_q(db, SQL_DNS_LOCK, 0, nullptr, nullptr));
	if (!r)
		goto done;
	PQclear(r);
	if (!(r = step(c, db, mh_q(db, SQL_DNS_COUNT, 0, nullptr, nullptr))))
		goto done;
	int64_t count = mh_db_i64(r, 0, 0);
	PQclear(r);
	if (count >= 64) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_CONFLICT, nullptr, "limite de 64 accès DNS atteinte", 0);
		goto done;
	}
	const char *v[4] = {id, f[F_PROVIDER].s, f[F_ZONE].s, sealed.data};
	static const unsigned t[4] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT};
	if (!(r = step(c, db, mh_qt(db, SQL_DNS_INSERT, 4, v, nullptr, t))))
		goto done;
	PQclear(r);
	char uid[32];
	mh_i64s(u.id, uid);
	const char *lv[2] = {uid, id};
	static const unsigned lt[2] = {MH_OID_INT8, MH_OID_TEXT};
	if (!(r = step(c, db, mh_qt(db, SQL_DNS_LOG_CREATED, 2, lv, nullptr, lt))))
		goto done;
	PQclear(r);
	if (commit(c, db) != 0)
		goto done;
	mh_resp_json(c, 200, json_pack("{s:s, s:b, s:b}", "id", id, "stored", 1, "access_verified", 0));
done:
	mh_user_free(&u);
out:
	if (plain.data)
		mh_wipe(plain.data, plain.len);
	mh_buf_free(&plain);
	mh_buf_free(&sealed);
	mh_buf_free(&ident);
	mh_fields_free(f, NF);
	mh_db_release(c->app->db, db);
}

/* POST /api/v1/dns-credentials/{id}/remove (administrateur) : refusé tant qu'un caster l'utilise. */
void mh_h_dns_credentials_remove(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[1] = {{.name = "expected_revision", .type = MH_T_I64}};
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t idl;
	const char *id = mh_bases_path(c, "id", &idl);
	if (!id || mh_body_deny(c, "Remove", f, 1) != 0 || !mh_require(c, &u, MH_ROLE_ADMIN) ||
	    mh_step_up(c, db, &u) != 0)
		goto done;
	if (begin(c, db) != 0)
		goto done;
	PGresult *r = step(c, db, mh_q(db, SQL_DNS_LOCK, 0, nullptr, nullptr));
	if (!r)
		goto done;
	PQclear(r);
	if (mh_nul_500(c, id, idl)) {
		mh_db_rollback(db);
		goto done;
	}
	char rev[32], uid[32];
	mh_i64s(f[0].i, rev);
	mh_i64s(u.id, uid);
	const char *v[2] = {id, rev};
	static const unsigned t[2] = {MH_OID_TEXT, MH_OID_INT8};
	if (!(r = step(c, db, mh_qt(db, SQL_DNS_USED, 1, v, nullptr, t))))
		goto done;
	bool used = mh_db_bool(r, 0, 0);
	PQclear(r);
	if (used) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_CONFLICT, nullptr, "accès encore associé à un caster ; dissociez-le d’abord", 0);
		goto done;
	}
	if (!(r = step(c, db, mh_qt(db, SQL_DNS_DELETE, 2, v, nullptr, t))))
		goto done;
	bool one = !strcmp(PQcmdTuples(r), "1");
	PQclear(r);
	if (!one) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_CONFLICT, nullptr, "accès absent ou modifié", 0);
		goto done;
	}
	const char *lv[2] = {uid, id};
	static const unsigned lt[2] = {MH_OID_INT8, MH_OID_TEXT};
	if (!(r = step(c, db, mh_qt(db, SQL_DNS_LOG_REMOVED, 2, lv, nullptr, lt))))
		goto done;
	PQclear(r);
	if (commit(c, db) != 0)
		goto done;
	mh_resp_json(c, 200, json_pack("{s:b}", "removed", 1));
done:
	mh_user_free(&u);
out:
	mh_fields_free(f, 1);
	mh_db_release(c->app->db, db);
}

/* uuid::Uuid::new_v4().to_string() */
static int uuid_v4(char out[37])
{
	unsigned char b[16];
	if (RAND_bytes(b, sizeof b) != 1)
		return -1;
	b[6] = (unsigned char)((b[6] & 0x0f) | 0x40);
	b[8] = (unsigned char)((b[8] & 0x3f) | 0x80);
	size_t o = 0;
	for (int i = 0; i < 16; i++) {
		if (i == 4 || i == 6 || i == 8 || i == 10)
			out[o++] = '-';
		snprintf(out + o, 3, "%02x", b[i]);
		o += 2;
	}
	out[o] = '\0';
	return 0;
}

/* POST /api/v1/dns-credentials/{id}/check (administrateur) : intention enregistrée avant l'appel
 * au fournisseur ; jamais de nouvel essai automatique. */
void mh_h_dns_credentials_check(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[1] = {{.name = "expected_revision", .type = MH_T_I64}};
	char *provider = nullptr, *zone = nullptr, *sealed = nullptr;
	mh_buf ident, plain;
	mh_buf_init(&ident, 0);
	mh_buf_init(&plain, 0);
	json_t *cred = nullptr;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t idl;
	const char *id = mh_bases_path(c, "id", &idl);
	if (!id || mh_body_deny(c, "Remove", f, 1) != 0 || !mh_require(c, &u, MH_ROLE_ADMIN) ||
	    mh_step_up(c, db, &u) != 0)
		goto done;
	if (begin(c, db) != 0)
		goto done;
	char ticket[37], rev[32], uid[32];
	if (uuid_v4(ticket) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "aléa indisponible", 0);
		goto done;
	}
	if (mh_nul_500(c, id, idl)) {
		mh_db_rollback(db);
		goto done;
	}
	mh_i64s(f[0].i, rev);
	mh_i64s(u.id, uid);
	const char *v[3] = {id, rev, ticket};
	static const unsigned t[3] = {MH_OID_TEXT, MH_OID_INT8, MH_OID_TEXT};
	PGresult *r = step(c, db, mh_qt(db, SQL_DNS_CHECK_START, 3, v, nullptr, t));
	if (!r)
		goto done;
	if (PQntuples(r) != 1) {
		PQclear(r);
		mh_db_rollback(db);
		mh_api_error(c, MH_E_CONFLICT, nullptr, "accès absent, modifié ou vérification récente", 0);
		goto done;
	}
	provider = strdup(PQgetvalue(r, 0, 0));
	zone = strdup(PQgetvalue(r, 0, 1));
	sealed = strndup(PQgetvalue(r, 0, 2), (size_t)PQgetlength(r, 0, 2));
	PQclear(r);
	if (!provider || !zone || !sealed) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	const char *lv[3] = {uid, id, nullptr};
	static const unsigned lt[3] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT};
	if (!(r = step(c, db, mh_qt(db, SQL_DNS_LOG_CHECK_REQUESTED, 2, lv, nullptr, lt))))
		goto done;
	PQclear(r);
	if (commit(c, db) != 0)
		goto done;
	mh_buf_putf(&ident, "%s:%s:%s", id, provider, zone);
	const char *code;
	if (mh_buf_failed(&ident) ||
	    mh_dns_open(c->app->cfg.jwt_secret, ident.data, sealed, strlen(sealed), &plain) != 0)
		code = "vault_unavailable";
	else if (!(cred = mh_json_parse_serde(plain.data ? plain.data : "", plain.len)))
		code = "invalid_credentials";
	else
		code = mh_dns_check(provider, zone, cred);
	if (!code)
		code = "read_access_verified";
	mh_info("vérification d'un accès DNS : %s", code);
	if (begin(c, db) != 0)
		goto done;
	const char *dv[4] = {id, rev, code, ticket};
	static const unsigned dt[4] = {MH_OID_TEXT, MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT};
	if (!(r = step(c, db, mh_qt(db, SQL_DNS_CHECK_DONE, 4, dv, nullptr, dt))))
		goto done;
	bool one = !strcmp(PQcmdTuples(r), "1");
	PQclear(r);
	if (!one) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_CONFLICT, nullptr, "accès supprimé ou modifié pendant la vérification", 0);
		goto done;
	}
	lv[2] = code;
	if (!(r = step(c, db, mh_qt(db, SQL_DNS_LOG_CHECKED, 3, lv, nullptr, lt))))
		goto done;
	PQclear(r);
	if (commit(c, db) != 0)
		goto done;
	bool ok = !strcmp(code, "read_access_verified");
	mh_resp_json(c, 200, json_pack("{s:b, s:s, s:b, s:b}", "read_access_verified", ok, "result", code,
				       "write_access_verified", 0, "public_dns_verified", 0));
done:
	mh_user_free(&u);
out:
	json_decref(cred);
	if (plain.data)
		mh_wipe(plain.data, plain.len);
	mh_buf_free(&plain);
	mh_buf_free(&ident);
	free(provider);
	free(zone);
	free(sealed);
	mh_fields_free(f, 1);
	mh_db_release(c->app->db, db);
}
