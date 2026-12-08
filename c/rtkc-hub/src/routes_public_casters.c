/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Catalogue des casters publics (crates/hub/src/api/public_casters.rs : list, create, action,
 * readiness, dns_access, for_base, list_members, members ; public_caster_snapshot.rs : load,
 * readiness). État désiré seulement, audité dans moderation_log : aucune commande de l'hôte,
 * aucun DNS, aucun écouteur ouvert (« applied » : false), comme le Rust.
 */
#include <arpa/inet.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "castercfg.h"
#include "json.h"
#include "log.h"
#include "outils_routes.h"
#include "query.h"
#include "routes_bases.h"
#include "sql_rust.h"

#include "mh_common.h"

/* ------------------------------------------------------------------ outils */

/* Réponse d'une erreur de base (sqlx::Error → ApiError), transaction annulée ; prend `r`. */
static void fail_db(mh_ctx *c, mh_db *db, PGresult *r)
{
	mh_db_error(c, r);
	PQclear(r);
	mh_db_rollback(db);
}

/* Requête d'une transaction : résultat, ou nullptr et l'erreur écrite (transaction annulée). */
static PGresult *step(mh_ctx *c, mh_db *db, PGresult *r)
{
	if (mh_db_ok(r))
		return r;
	fail_db(c, db, r);
	return nullptr;
}

/* Valeur de la première cellule relue comme serde_json::Value (nullptr si NULL ou illisible). */
static json_t *cell_json(const PGresult *r, int row, int col)
{
	if (PQgetisnull(r, row, col))
		return nullptr;
	return mh_json_parse_serde(PQgetvalue(r, row, col), (size_t)PQgetlength(r, row, col));
}

/* Chaîne JSON écrite comme serde_json. */
static void put_str(mh_buf *b, const char *s, size_t n)
{
	json_t *v = json_stringn(s, n);
	if (!v || mh_json_dump(v, b) != 0)
		b->failed = true;
	json_decref(v);
}

/* lock : pg_advisory_xact_lock(8162,1) */
static int lock_(mh_ctx *c, mh_db *db)
{
	PGresult *r = step(c, db, mh_q(db, SQL_PC_LOCK, 0, nullptr, nullptr));
	PQclear(r);
	return r ? 0 : -1;
}

/* audit : journal de modération (details : texte JSON) */
static int audit(mh_ctx *c, mh_db *db, int64_t actor, const char *action, const char *id, const char *detail)
{
	char a[32];
	mh_i64s(actor, a);
	const char *v[4] = {a, action, id, detail};
	static const unsigned t[4] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
	PGresult *r = step(c, db, mh_qt(db, SQL_PC_AUDIT, 4, v, nullptr, t));
	PQclear(r);
	return r ? 0 : -1;
}

/* revision : 0, ou -1 et 404 (absent) / 409 (révision attendue autre, suppression demandée). */
static int revision(mh_ctx *c, mh_db *db, const char *id, int64_t expected)
{
	const char *v[1] = {id};
	static const unsigned t[1] = {MH_OID_TEXT};
	PGresult *r = step(c, db, mh_qt(db, SQL_PC_REVISION, 1, v, nullptr, t));
	if (!r)
		return -1;
	if (PQntuples(r) == 0) {
		PQclear(r);
		mh_db_rollback(db);
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		return -1;
	}
	int64_t version = mh_db_i64(r, 0, 0);
	bool absent = !strcmp(PQgetvalue(r, 0, 1), "absent");
	PQclear(r);
	if (expected < 1 || version != expected || absent) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_CONFLICT, nullptr,
			     "configuration modifiée ou suppression demandée ; actualisez la page", 0);
		return -1;
	}
	return 0;
}

/* UPDATE … RETURNING revision : la révision, ou -1 et l'erreur écrite (transaction annulée). */
static int64_t returning(mh_ctx *c, mh_db *db, PGresult *r)
{
	if (!(r = step(c, db, r)))
		return -1;
	if (PQntuples(r) == 0) { /* fetch_one : RowNotFound */
		PQclear(r);
		mh_db_rollback(db);
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		return -1;
	}
	int64_t n = mh_db_i64(r, 0, 0);
	PQclear(r);
	return n;
}

/* COMMIT puis réponse {"revision":n,"accepted":true,"applied":false}. */
static void commit_accepted(mh_ctx *c, mh_db *db, int64_t next)
{
	if (mh_db_commit(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "COMMIT refusé", 0);
		return;
	}
	mh_resp_json(c, 200, json_pack("{s:I, s:b, s:b}", "revision", (json_int_t)next, "accepted", 1, "applied", 0));
}

static int begin(mh_ctx *c, mh_db *db)
{
	if (mh_db_begin(db) == 0)
		return 0;
	mh_api_error(c, MH_E_INTERNAL, nullptr, "BEGIN refusé", 0);
	return -1;
}

/* EXISTS(...) à un paramètre texte : 1, 0, ou -1 et l'erreur écrite. */
static int exists(mh_ctx *c, PGresult *r)
{
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		mh_db_error(c, r);
		PQclear(r);
		return -1;
	}
	int e = mh_db_bool(r, 0, 0);
	PQclear(r);
	return e;
}

/* ------------------------------------------------------------------ validation */

static bool ascii_graphic(unsigned char b)
{
	return b >= 0x21 && b <= 0x7e;
}

/* str::parse::<IpAddr>() réussit-il ? (inet_pton : mêmes refus des zéros en tête) */
static bool is_ip(const char *s, size_t n)
{
	char tmp[256];
	if (n >= sizeof tmp)
		return false;
	memcpy(tmp, s, n);
	tmp[n] = '\0';
	unsigned char b[16];
	return inet_pton(AF_INET, tmp, b) == 1 || inet_pton(AF_INET6, tmp, b) == 1;
}

/* Étiquettes DNS en minuscules (validate de public_casters et de dns_credentials). */
static bool labels_ok(const char *s, size_t n)
{
	size_t a = 0;
	for (size_t i = 0; i <= n; i++) {
		if (i < n && s[i] != '.')
			continue;
		size_t l = i - a;
		if (l == 0 || l > 63 || s[a] == '-' || s[i - 1] == '-')
			return false;
		for (size_t k = a; k < i; k++) {
			unsigned char b = (unsigned char)s[k];
			if (!((b >= 'a' && b <= 'z') || (b >= '0' && b <= '9') || b == '-'))
				return false;
		}
		a = i + 1;
	}
	return true;
}

/* public_casters::validate : nullptr, ou le message de l'erreur 400. */
static const char *validate(const char *host, size_t hl, int64_t plain, int64_t tls, const char *email, size_t el)
{
	if (hl > 253 || !memchr(host, '.', hl) || is_ip(host, hl) || !labels_ok(host, hl) || plain < 1024 ||
	    plain > 65535 || tls < 1 || tls > 65535 || tls == 80 || plain == tls)
		return "domaine DNS minuscule et ports distincts valides requis";
	size_t ats = 0, last = 0;
	bool bad = el > 254;
	for (size_t i = 0; i < el; i++) {
		if (!ascii_graphic((unsigned char)email[i]))
			bad = true;
		if (email[i] == '@') {
			ats++;
			last = i;
		}
	}
	if (bad || ats != 1 || email[0] == '@')
		return "adresse de contact valide requise";
	const char *d = email + last + 1;
	size_t dl = el - last - 1;
	if (!memchr(d, '.', dl) || d[0] == '.' || d[dl - 1] == '.')
		return "adresse de contact valide requise";
	return nullptr;
}

/* ------------------------------------------------------------------ routes */

/* GET /api/v1/public-casters (opérateur) */
void mh_h_public_casters_list(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (!mh_require(c, &u, MH_ROLE_OPERATOR))
		goto done;
	PGresult *r = mh_q(db, SQL_PC_LIST, 0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	json_t *a = json_array();
	for (int i = 0; a && i < PQntuples(r); i++) {
		json_t *v = cell_json(r, i, 0);
		if (!v || json_array_append_new(a, v) != 0) {
			json_decref(a);
			a = nullptr;
		}
	}
	PQclear(r);
	if (!a)
		mh_api_error(c, MH_E_INTERNAL, nullptr, "JSON de la base illisible", 0);
	else
		mh_resp_json(c, 200, json_pack("{s:o}", "casters", a));
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* public_caster_snapshot::problem */
static const char *problem(const PGresult *r, int i)
{
	const char *mp = PQgetvalue(r, i, 0);
	size_t mpl = (size_t)PQgetlength(r, i, 0);
	if (!mh_valid_mountpoint(mp, mpl) || (mpl == 5 && !memcmp(mp, "admin", 5)))
		return "invalid_mountpoint";
	if (strcmp(PQgetvalue(r, i, 1), "local") != 0)
		return "remote_base_requires_relay";
	const char *st = PQgetvalue(r, i, 2);
	if (strcmp(st, "validation") != 0 && strcmp(st, "active") != 0 && strcmp(st, "degraded") != 0)
		return "base_not_publishable";
	if (PQgetisnull(r, i, 3))
		return "sourcetable_missing";
	const char *line = PQgetvalue(r, i, 3);
	size_t ll = (size_t)PQgetlength(r, i, 3), fields = 1;
	bool ctl = false;
	for (size_t k = 0; k < ll; k++) {
		if (line[k] == '\n' || line[k] == '\r' || line[k] == '\0')
			ctl = true;
		if (line[k] == ';')
			fields++;
	}
	if (ll > 4096 || ctl || ll < mpl + 5 || memcmp(line, "STR;", 4) != 0 || memcmp(line + 4, mp, mpl) != 0 ||
	    line[4 + mpl] != ';' || fields < 19)
		return "sourcetable_invalid";
	const char *user = PQgetisnull(r, i, 4) ? mp : PQgetvalue(r, i, 4);
	size_t ul = PQgetisnull(r, i, 4) ? mpl : (size_t)PQgetlength(r, i, 4);
	for (int k = 0; k < 2; k++) {
		const char *v = k ? PQgetvalue(r, i, 5) : user;
		size_t vl = k ? (size_t)PQgetlength(r, i, 5) : ul;
		bool ok = !(k && PQgetisnull(r, i, 5)) && vl > 0 && vl <= 512;
		for (size_t j = 0; ok && j < vl; j++)
			ok = ascii_graphic((unsigned char)v[j]) && v[j] != ':' && v[j] != ';';
		if (!ok)
			return "source_credentials_missing_or_invalid";
	}
	return nullptr;
}

/* GET /api/v1/public-casters/{id}/readiness (opérateur) : Readiness, champs dans l'ordre de la
 * structure Rust (revision, members, eligible, problems). */
void mh_h_public_casters_readiness(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	PGresult *m = nullptr;
	mh_buf b;
	mh_buf_init(&b, 0);
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t idl;
	const char *id = mh_bases_path(c, "id", &idl);
	if (!id || !mh_require(c, &u, MH_ROLE_OPERATOR) || mh_nul_500(c, id, idl))
		goto done;
	const char *v[1] = {id};
	static const unsigned t[1] = {MH_OID_TEXT};
	int e = exists(c, mh_qt(db, SQL_PC_EXISTS, 1, v, nullptr, t));
	if (e < 0)
		goto done;
	if (!e) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	/* load : instantané cohérent, en lecture seule ; toute erreur → 500 (anyhow) */
	if (begin(c, db) != 0)
		goto done;
	PGresult *s = mh_q(db, "SET TRANSACTION ISOLATION LEVEL REPEATABLE READ READ ONLY", 0, nullptr, nullptr);
	bool ok = mh_db_ok(s);
	PQclear(s);
	PGresult *rv = ok ? mh_qt(db, SQL_PCS_REVISION, 1, v, nullptr, t) : nullptr;
	ok = ok && mh_db_ok(rv) && PQntuples(rv) == 1;
	int64_t revn = ok ? mh_db_i64(rv, 0, 0) : 0;
	PQclear(rv);
	m = ok ? mh_qt(db, SQL_PCS_MEMBERS, 1, v, nullptr, t) : nullptr;
	ok = ok && mh_db_ok(m) && PQntuples(m) <= 10000 && mh_db_commit(db) == 0;
	if (!ok) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "instantané du caster public", 0);
		goto done;
	}
	int n = PQntuples(m);
	bool eligible = true;
	mh_buf p;
	mh_buf_init(&p, 0);
	mh_buf_putc(&p, '[');
	for (int i = 0; i < n; i++) {
		const char *code = problem(m, i);
		if (!code)
			continue;
		if (!eligible)
			mh_buf_putc(&p, ',');
		eligible = false;
		mh_buf_puts(&p, "{\"mountpoint\":");
		put_str(&p, PQgetvalue(m, i, 0), (size_t)PQgetlength(m, i, 0));
		mh_buf_putf(&p, ",\"code\":\"%s\"}", code);
	}
	mh_buf_putc(&p, ']');
	mh_buf_putf(&b, "{\"revision\":%" PRId64 ",\"members\":%d,\"eligible\":%s,\"problems\":", revn, n,
		    eligible ? "true" : "false");
	mh_buf_put(&b, p.data ? p.data : "", p.len);
	mh_buf_putc(&b, '}');
	bool bad = mh_buf_failed(&p);
	mh_buf_free(&p);
	if (bad || mh_buf_failed(&b))
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
	else
		mh_resp_text(c, 200, "application/json", b.data, b.len);
done:
	mh_user_free(&u);
out:
	PQclear(m);
	mh_buf_free(&b);
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/bases/{mp}/public-casters (opérateur) : destinations configurées seulement. */
void mh_h_public_casters_for_base(mh_ctx *c)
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
	int e = exists(c, mh_qt(db, SQL_PC_BASE_EXISTS, 1, v, nullptr, t));
	if (e < 0)
		goto done;
	if (!e) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	PGresult *r = mh_qt(db, SQL_PC_FOR_BASE, 1, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	json_t *a = json_array();
	for (int i = 0; a && i < PQntuples(r); i++) {
		json_t *x = cell_json(r, i, 0);
		if (!x || json_array_append_new(a, x) != 0) {
			json_decref(a);
			a = nullptr;
		}
	}
	PQclear(r);
	if (!a)
		mh_api_error(c, MH_E_INTERNAL, nullptr, "JSON de la base illisible", 0);
	else
		mh_resp_json(c, 200, json_pack("{s:s%, s:o}", "mountpoint", mp, mpl, "casters", a));
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* POST /api/v1/public-casters (administrateur, double authentification) */
void mh_h_public_casters_create(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	enum { F_DOMAIN, F_PLAIN, F_TLS, F_EMAIL, NF };
	mh_field f[NF] = {{.name = "domain", .type = MH_T_STR},
			  {.name = "plain_port", .type = MH_T_I32},
			  {.name = "tls_port", .type = MH_T_I32},
			  {.name = "contact_email", .type = MH_T_STR}};
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_body_deny(c, "Create", f, NF) != 0 || !mh_require(c, &u, MH_ROLE_ADMIN) || mh_step_up(c, db, &u) != 0)
		goto done;
	const char *e = validate(f[F_DOMAIN].s, f[F_DOMAIN].len, f[F_PLAIN].i, f[F_TLS].i, f[F_EMAIL].s, f[F_EMAIL].len);
	if (e) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, e, 0);
		goto done;
	}
	if (begin(c, db) != 0 || lock_(c, db) != 0)
		goto done;
	PGresult *r = step(c, db, mh_q(db, SQL_PC_COUNT, 0, nullptr, nullptr));
	if (!r)
		goto done;
	int64_t count = mh_db_i64(r, 0, 0);
	PQclear(r);
	if (count >= 64) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_CONFLICT, nullptr, "limite de 64 casters atteinte", 0);
		goto done;
	}
	char ps[32], ts[32];
	mh_i64s(f[F_PLAIN].i, ps);
	mh_i64s(f[F_TLS].i, ts);
	const char *cv[2] = {ps, ts};
	static const unsigned ct[2] = {MH_OID_INT4, MH_OID_INT4};
	if (!(r = step(c, db, mh_qt(db, SQL_PC_COLLISION, 2, cv, nullptr, ct))))
		goto done;
	bool collision = mh_db_bool(r, 0, 0);
	PQclear(r);
	if (collision) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_CONFLICT, nullptr,
			     "port déjà réservé ; le port clair doit être propre à chaque caster", 0);
		goto done;
	}
	char tok[25], id[32];
	if (mh_random_token(tok, 24) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "aléa indisponible", 0);
		goto done;
	}
	snprintf(id, sizeof id, "pc_%s", tok);
	if (mh_nul_500(c, f[F_DOMAIN].s, f[F_DOMAIN].len) || mh_nul_500(c, f[F_EMAIL].s, f[F_EMAIL].len)) {
		mh_db_rollback(db);
		goto done;
	}
	const char *iv[5] = {id, f[F_DOMAIN].s, ps, ts, f[F_EMAIL].s};
	static const unsigned it[5] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_INT4, MH_OID_INT4, MH_OID_TEXT};
	if (!(r = step(c, db, mh_qt(db, SQL_PC_INSERT, 5, iv, nullptr, it))))
		goto done;
	PQclear(r);
	if (audit(c, db, u.id, "public_caster_created", id, "{\"revision\":1}") != 0)
		goto done;
	if (mh_db_commit(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "COMMIT refusé", 0);
		goto done;
	}
	mh_resp_json(c, 200, json_pack("{s:s, s:i, s:s, s:s}", "id", id, "revision", 1, "desired_state", "suspended",
				       "observed_state", "unconfigured"));
done:
	mh_user_free(&u);
out:
	mh_fields_free(f, NF);
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/public-casters/{id}/members?after=… (opérateur) : pages de 100. */
void mh_h_public_casters_list_members(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_qfield q[1] = {{.name = "after", .type = MH_Q_STR}};
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t idl;
	const char *id = mh_bases_path(c, "id", &idl);
	if (!id || mh_query_deny(c, q, 1) != 0 || !mh_require(c, &u, MH_ROLE_OPERATOR))
		goto done;
	const char *after = q[0].present ? q[0].s : "";
	size_t al = q[0].present ? q[0].len : 0;
	if (al > 100) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "curseur invalide", 0);
		goto done;
	}
	if (begin(c, db) != 0)
		goto done;
	if (mh_nul_500(c, id, idl)) {
		mh_db_rollback(db);
		goto done;
	}
	const char *v[2] = {id, after};
	static const unsigned t[2] = {MH_OID_TEXT, MH_OID_TEXT};
	int64_t rev = returning(c, db, mh_qt(db, SQL_PC_MEMBERS_REVISION, 1, v, nullptr, t));
	if (rev < 0)
		goto done;
	if (mh_nul_500(c, after, al)) {
		mh_db_rollback(db);
		goto done;
	}
	PGresult *r = step(c, db, mh_qt(db, SQL_PC_MEMBERS_PAGE, 2, v, nullptr, t));
	if (!r)
		goto done;
	if (mh_db_commit(db) != 0) {
		PQclear(r);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "COMMIT refusé", 0);
		goto done;
	}
	int n = PQntuples(r), keep = n > 100 ? 100 : n;
	json_t *a = json_array();
	for (int i = 0; a && i < keep; i++)
		if (json_array_append_new(a, json_stringn(PQgetvalue(r, i, 0), (size_t)PQgetlength(r, i, 0))) != 0) {
			json_decref(a);
			a = nullptr;
		}
	json_t *next = n > 100 ? json_stringn(PQgetvalue(r, 99, 0), (size_t)PQgetlength(r, 99, 0)) : json_null();
	PQclear(r);
	if (!a || !next) {
		json_decref(a);
		json_decref(next);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	mh_resp_json(c, 200, json_pack("{s:I, s:o, s:o}", "revision", (json_int_t)rev, "mountpoints", a, "next", next));
done:
	mh_user_free(&u);
out:
	mh_qfields_free(q, 1);
	mh_db_release(c->app->db, db);
}

/* POST /api/v1/public-casters/{id}/dns-access (administrateur) : accès DNS associé (ou retiré). */
void mh_h_public_casters_dns_access(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	enum { F_REV, F_CRED, NF };
	mh_field f[NF] = {{.name = "expected_revision", .type = MH_T_I64},
			  {.name = "credential_id", .type = MH_T_OPT_STR}};
	json_t *det = nullptr;
	mh_buf d;
	mh_buf_init(&d, 0);
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t idl;
	const char *id = mh_bases_path(c, "id", &idl);
	if (!id || mh_body_deny(c, "DnsAccess", f, NF) != 0 || !mh_require(c, &u, MH_ROLE_ADMIN) ||
	    mh_step_up(c, db, &u) != 0)
		goto done;
	if (begin(c, db) != 0)
		goto done;
	PGresult *r = step(c, db, mh_q(db, SQL_PC_DNS_LOCK, 0, nullptr, nullptr));
	if (!r)
		goto done;
	PQclear(r);
	if (mh_nul_500(c, id, idl)) {
		mh_db_rollback(db);
		goto done;
	}
	if (revision(c, db, id, f[F_REV].i) != 0)
		goto done;
	const char *cred = f[F_CRED].present ? f[F_CRED].s : nullptr;
	static const unsigned t[1] = {MH_OID_TEXT};
	if (cred) {
		if (mh_nul_500(c, cred, f[F_CRED].len)) {
			mh_db_rollback(db);
			goto done;
		}
		const char *zv[1] = {cred};
		if (!(r = step(c, db, mh_qt(db, SQL_PC_DNS_ZONE, 1, zv, nullptr, t))))
			goto done;
		if (PQntuples(r) == 0) {
			PQclear(r);
			mh_db_rollback(db);
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "accès DNS absent", 0);
			goto done;
		}
		char *zone = strndup(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0));
		PQclear(r);
		const char *dv[1] = {id};
		r = zone ? step(c, db, mh_qt(db, SQL_PC_DNS_DOMAIN, 1, dv, nullptr, t)) : nullptr;
		if (!r) {
			if (!zone) {
				mh_db_rollback(db);
				mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
			}
			free(zone);
			goto done;
		}
		bool match = false;
		if (PQntuples(r) == 1) {
			const char *dom = PQgetvalue(r, 0, 0);
			size_t dl = strlen(dom), zl = strlen(zone);
			match = !strcmp(dom, zone) ||
				(dl > zl && dom[dl - zl - 1] == '.' && !memcmp(dom + dl - zl, zone, zl));
		}
		bool found = PQntuples(r) == 1;
		PQclear(r);
		free(zone);
		if (!found) {
			mh_db_rollback(db);
			mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
			goto done;
		}
		if (!match) {
			mh_db_rollback(db);
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "zone DNS incompatible avec le domaine", 0);
			goto done;
		}
	}
	const char *sv[2] = {id, cred};
	static const unsigned st[2] = {MH_OID_TEXT, MH_OID_TEXT};
	int64_t next = returning(c, db, mh_qt(db, SQL_PC_DNS_SET, 2, sv, nullptr, st));
	if (next < 0)
		goto done;
	det = json_pack("{s:o, s:I}", "credential_id", cred ? json_stringn(cred, f[F_CRED].len) : json_null(),
			"revision", (json_int_t)next);
	if (!det || mh_json_dump(det, &d) != 0 || mh_buf_failed(&d)) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	if (audit(c, db, u.id, "public_caster_dns_access_changed", id, d.data) != 0)
		goto done;
	commit_accepted(c, db, next);
done:
	mh_user_free(&u);
out:
	json_decref(det);
	mh_buf_free(&d);
	mh_fields_free(f, NF);
	mh_db_release(c->app->db, db);
}

/* POST /api/v1/public-casters/{id}/actions (administrateur) : enable, suspend, remove, renew. */
void mh_h_public_casters_action(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	static const char *const KINDS[] = {"enable", "suspend", "remove", "renew"};
	static const char *const DESIRED[] = {"enabled", "suspended", "absent", nullptr};
	enum { F_REV, F_ACTION, NF };
	mh_field f[NF] = {{.name = "expected_revision", .type = MH_T_I64},
			  {.name = "action", .type = MH_T_ENUM, .variants = KINDS, .nvariants = 4}};
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t idl;
	const char *id = mh_bases_path(c, "id", &idl);
	if (!id || mh_body_deny(c, "Action", f, NF) != 0 || !mh_require(c, &u, MH_ROLE_ADMIN) ||
	    mh_step_up(c, db, &u) != 0)
		goto done;
	if (begin(c, db) != 0 || lock_(c, db) != 0)
		goto done;
	if (mh_nul_500(c, id, idl)) {
		mh_db_rollback(db);
		goto done;
	}
	if (revision(c, db, id, f[F_REV].i) != 0)
		goto done;
	size_t k = (size_t)f[F_ACTION].i;
	const char *v[3] = {id, DESIRED[k], k == 3 ? "true" : "false"};
	static const unsigned t[3] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_BOOL};
	int64_t next = returning(c, db, mh_qt(db, SQL_PC_ACTION, 3, v, nullptr, t));
	if (next < 0)
		goto done;
	char det[96];
	snprintf(det, sizeof det, "{\"action\":\"%s\",\"revision\":%" PRId64 "}", KINDS[k], next);
	if (audit(c, db, u.id, "public_caster_requested", id, det) != 0)
		goto done;
	commit_accepted(c, db, next);
done:
	mh_user_free(&u);
out:
	mh_fields_free(f, NF);
	mh_db_release(c->app->db, db);
}

/* POST /api/v1/public-casters/{id}/members (administrateur) : liste complète des bases publiées. */
void mh_h_public_casters_members(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	enum { F_REV, F_MPS, NF };
	mh_field f[NF] = {{.name = "expected_revision", .type = MH_T_I64},
			  {.name = "mountpoints", .type = MH_T_STRVEC}};
	mh_buf arr;
	mh_buf_init(&arr, 0);
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t idl;
	const char *id = mh_bases_path(c, "id", &idl);
	if (!id || mh_body_deny(c, "Members", f, NF) != 0 || !mh_require(c, &u, MH_ROLE_ADMIN) ||
	    mh_step_up(c, db, &u) != 0)
		goto done;
	size_t n = f[F_MPS].nsv;
	bool bad = n > 10000;
	for (size_t i = 0; !bad && i < n; i++) {
		bad = !mh_valid_mountpoint(f[F_MPS].sv[i], f[F_MPS].svl[i]);
		for (size_t j = 0; !bad && j < i; j++)
			bad = f[F_MPS].svl[i] == f[F_MPS].svl[j] &&
			      !memcmp(f[F_MPS].sv[i], f[F_MPS].sv[j], f[F_MPS].svl[i]);
	}
	if (bad) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "liste de points de montage invalide ou dupliquée", 0);
		goto done;
	}
	if (begin(c, db) != 0 || lock_(c, db) != 0)
		goto done;
	if (mh_nul_500(c, id, idl)) {
		mh_db_rollback(db);
		goto done;
	}
	if (revision(c, db, id, f[F_REV].i) != 0)
		goto done;
	const char *v[2] = {id, nullptr};
	static const unsigned t[2] = {MH_OID_TEXT, MH_OID_TEXT_ARRAY};
	PGresult *r = step(c, db, mh_qt(db, SQL_PC_MEMBERS_DELETE, 1, v, nullptr, t));
	if (!r)
		goto done;
	PQclear(r);
	mh_pg_text_array(f[F_MPS].sv, f[F_MPS].svl, n, &arr);
	if (mh_buf_failed(&arr)) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	v[1] = arr.data;
	if (!(r = step(c, db, mh_qt(db, SQL_PC_MEMBERS_INSERT, 2, v, nullptr, t))))
		goto done;
	PQclear(r);
	int64_t next = returning(c, db, mh_qt(db, SQL_PC_MEMBERS_BUMP, 1, v, nullptr, t));
	if (next < 0)
		goto done;
	char det[96];
	snprintf(det, sizeof det, "{\"count\":%zu,\"revision\":%" PRId64 "}", n, next);
	if (audit(c, db, u.id, "public_caster_members_changed", id, det) != 0)
		goto done;
	commit_accepted(c, db, next);
done:
	mh_user_free(&u);
out:
	mh_buf_free(&arr);
	mh_fields_free(f, NF);
	mh_db_release(c->app->db, db);
}
