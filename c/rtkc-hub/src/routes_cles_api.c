/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Accès des logiciels. Chaque opération autorisée appelle explicitement le
 * contrôle de portée. Les clés ne créent ni utilisateur ni session. */
#include <openssl/crypto.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "routes_cles_api.h"
#include "outils_routes.h"
#include "routes.h"

#define PREFIXE "rtkc_api_"
#define PORTEUR "Bearer " PREFIXE
#define CLE_DB "api-key:"
enum { ID = 16, SECRET = 48, TAILLE = sizeof PREFIXE - 1 + ID + 1 + SECRET };

static bool identifiant(const char *id, size_t n)
{
	if (n != ID)
		return false;
	for (size_t i = 0; i < n; i++) {
		char a = id[i];
		if (!((a >= 'a' && a <= 'z') || (a >= 'A' && a <= 'Z') || (a >= '0' && a <= '9')))
			return false;
	}
	return true;
}

static mh_db *administration(mh_ctx *c, int64_t *auteur)
{
	mh_no_store(c);
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return nullptr;
	mh_user u;
	if (mh_auth_user(c, db, &u) == 0) {
		bool ok = mh_require(c, &u, MH_ROLE_ADMIN) && mh_require_human(c, &u) == 0;
		*auteur = u.id;
		mh_user_free(&u);
		if (ok)
			return db;
	}
	mh_db_release(c->app->db, db);
	return nullptr;
}

/* Le journal n'enregistre que la référence publique et l'opération. */
static bool trace(mh_db *db, const char *acteur, const char *action, const char *id, const char *operation)
{
	const char *v[] = {acteur, action, id, operation};
	PGresult *r = mh_q(db, "INSERT INTO moderation_log (actor,action,target,details)"
			   " VALUES ($1,$2,'" CLE_DB "'||$3,jsonb_build_object('operation',$4::text))", 4, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	return ok;
}

void mh_h_c_seul_cles_liste(mh_ctx *c)
{
	int64_t auteur;
	mh_db *db = administration(c, &auteur);
	if (!db)
		return;
	mh_json_reply(c, mh_q(db,
		"SELECT json_build_object('keys',COALESCE(json_agg(json_build_object("
		"'id',split_part(s.key,':',2),'name',s.value->>'name','scope',s.value->>'scope',"
		"'expires_at',s.value->>'expires_at','active',COALESCE((s.value->>'expires_at')::timestamptz>now()"
		" AND NOT u.disabled AND u.role='admin' AND u.session_gen::text=s.value->>'generation',false))"
		" ORDER BY s.updated_at DESC,s.key),'[]'::json))"
		" FROM settings s LEFT JOIN users u ON u.id::text=s.value->>'issuer'"
		" WHERE s.key LIKE '" CLE_DB "%'", 0, nullptr, nullptr));
	mh_db_release(c->app->db, db);
}

static bool empreinte(const char *texte, char sortie[65])
{
	mh_sha256_hex(texte, TAILLE, sortie);
	return strspn(sortie, "0") != 64;
}

void mh_h_c_seul_cles_creer(mh_ctx *c)
{
	int64_t auteur;
	mh_db *db = administration(c, &auteur);
	if (!db)
		return;
	enum { NOM, DROIT, JOURS, NF };
	mh_field f[NF] = {[NOM] = {.name = "name", .type = MH_T_STR},
			  [DROIT] = {.name = "scope", .type = MH_T_STR},
			  [JOURS] = {.name = "days", .type = MH_T_U32}};
	if (mh_body_deny(c, "ApiKey", f, NF) != 0)
		goto fini;
	if (!f[NOM].len || f[NOM].len > 64 || strlen(f[NOM].s) != f[NOM].len ||
	    strspn(f[NOM].s, " ") == f[NOM].len || strpbrk(f[NOM].s, "\r\n\t") ||
	    strlen(f[DROIT].s) != f[DROIT].len ||
	    (strcmp(f[DROIT].s, "status:read") && strcmp(f[DROIT].s, "rovers:manage")) ||
	    f[JOURS].i < 1 || f[JOURS].i > 365) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "name, scope, days", 0);
		goto champs;
	}
	char id[ID+1], secret[TAILLE+1] = PREFIXE, hash[65], acteur[32], jours[32];
	mh_i64s(auteur, acteur);
	mh_i64s(f[JOURS].i, jours);
	if (mh_random_token(id, ID) != 0 || mh_random_token(secret + TAILLE - SECRET, SECRET) != 0)
		goto erreur;
	memcpy(secret + sizeof PREFIXE - 1, id, ID);
	secret[TAILLE - SECRET - 1] = '.';
	if (!empreinte(secret, hash) || mh_db_begin(db) != 0)
		goto erreur;
	const char *v[] = {id, f[NOM].s, f[DROIT].s, jours, acteur, hash};
	PGresult *r = mh_q(db,
		"INSERT INTO settings (key,value,updated_at)"
		" SELECT '" CLE_DB "'||$1,jsonb_build_object('name',$2::text,'scope',$3::text,"
		"'expires_at',now()+$4::int*interval '24 hours','issuer',id,'generation',session_gen,"
		"'hash',$6::text),now() FROM users WHERE id=$5 AND NOT disabled AND role='admin'"
		" RETURNING value->>'expires_at'", 6, v, nullptr);
	json_t *doc = mh_db_ok(r) && PQntuples(r) == 1 ?
		json_pack("{s:s,s:s,s:s,s:s}", "id", id, "key", secret, "scope", f[DROIT].s,
			  "expires_at", PQgetvalue(r, 0, 0)) : nullptr;
	PQclear(r);
	if (!doc || !trace(db, acteur, "api_key_create", id, f[DROIT].s) || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		json_decref(doc);
		goto erreur;
	}
	mh_wipe(secret, sizeof secret);
	mh_resp_json(c, 201, doc);
	goto champs;
erreur:
	mh_wipe(secret, sizeof secret);
	mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
champs:
	mh_fields_free(f, NF);
fini:
	mh_db_release(c->app->db, db);
}

void mh_h_c_seul_cles_retirer(mh_ctx *c)
{
	int64_t auteur;
	mh_db *db = administration(c, &auteur);
	if (!db)
		return;
	mh_field f = {.name = "id", .type = MH_T_STR};
	if (mh_body_deny(c, "ApiKeyRevoke", &f, 1) != 0)
		goto fini;
	if (!identifiant(f.s, f.len)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "id", 0);
		goto champs;
	}
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto champs;
	}
	const char *v[] = {f.s};
	PGresult *r = mh_q(db, "DELETE FROM settings WHERE key='" CLE_DB "'||$1 RETURNING 1", 1, v, nullptr);
	char acteur[32];
	mh_i64s(auteur, acteur);
	bool absente = mh_db_ok(r) && PQntuples(r) == 0;
	bool ok = mh_db_ok(r) && !absente && trace(db, acteur, "api_key_revoke", f.s, "revoke");
	PQclear(r);
	if (!ok || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, absente ? MH_E_NOT_FOUND : MH_E_INTERNAL, nullptr, nullptr, 0);
	} else
		mh_resp_json(c, 200, json_pack("{s:b}", "revoked", 1));
champs:
	mh_fields_free(&f, 1);
fini:
	mh_db_release(c->app->db, db);
}

bool mh_cle_presente(const mh_ctx *c)
{
	const mh_slice *a = mh_header_str(c, "authorization");
	return a && a->n >= sizeof PORTEUR - 1 && !memcmp(a->p, PORTEUR, sizeof PORTEUR - 1);
}

/* Lecture en base à chaque appel. Pas de cache après retrait ou changement du
 * compte émetteur. Une opération autorisée est journalisée avant son exécution. */
mh_db *mh_cle_verifier(mh_ctx *c, const char *portee, const char *operation, int64_t *acteur)
{
	mh_no_store(c);
	const mh_slice *a = mh_header_str(c, "authorization");
	if (!mh_tls_admin_allowed(c) || c->app->cfg.auth_off) {
		mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
		return nullptr;
	}
	if (!mh_cle_presente(c) || a->n != sizeof "Bearer " - 1 + TAILLE)
		goto refus;
	const char *id = a->p + sizeof PORTEUR - 1;
	if (id[ID] != '.' || !identifiant(id, ID))
		goto refus;
	char ref[ID + 1], hash[65];
	memcpy(ref, id, ID);
	ref[ID] = '\0';
	if (!empreinte(a->p + sizeof "Bearer " - 1, hash))
		goto refus;
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return nullptr;
	const char *v[] = {ref};
	PGresult *r = mh_q(db, "SELECT u.id,s.value->>'scope',s.value->>'hash'"
		" FROM settings s JOIN users u ON u.id::text=s.value->>'issuer'"
		" WHERE s.key='" CLE_DB "'||$1 AND u.role='admin' AND NOT u.disabled"
		" AND u.session_gen::text=s.value->>'generation' AND (s.value->>'expires_at')::timestamptz>now()",
		1, v, nullptr);
	if (!mh_db_ok(r)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
	} else if (PQntuples(r) != 1 || PQgetlength(r, 0, 2) != 64 ||
		   CRYPTO_memcmp(hash, PQgetvalue(r, 0, 2), 64) != 0) {
		mh_api_error(c, MH_E_UNAUTHORIZED, nullptr, nullptr, 0);
	} else if (strcmp(PQgetvalue(r, 0, 1), portee)) {
		mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
	} else if (!trace(db, PQgetvalue(r, 0, 0), "api_key_use", ref, operation)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
	} else {
		*acteur = (int64_t)strtoll(PQgetvalue(r, 0, 0), nullptr, 10);
		PQclear(r);
		return db;
	}
	PQclear(r);
	mh_db_release(c->app->db, db);
	return nullptr;
refus:
	mh_api_error(c, MH_E_UNAUTHORIZED, nullptr, nullptr, 0);
	return nullptr;
}

void mh_h_c_seul_cles_etat(mh_ctx *c)
{
	int64_t acteur;
	mh_db *db = mh_cle_verifier(c, "status:read", "status", &acteur);
	if (!db)
		return;
	mh_json_reply(c, mh_q(db, "SELECT json_build_object('at',now(),'bases',count(*),"
		"'online',count(*) FILTER(WHERE last_seen_at>now()-interval '2 minutes'))"
		" FROM bases WHERE origin='local' AND state='active'", 0, nullptr, nullptr));
	mh_db_release(c->app->db, db);
}
