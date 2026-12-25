/*
 * Enrôlement d'une Station par invitation (crates/hub/src/api/invitations.rs : claim, confirm) :
 * la Station prouve la possession du secret de l'invitation et signe ses requêtes avec sa clé
 * Ed25519 (pairing_proof.rs) ; le jeton n'est remis qu'une fois, le reçu reste rejouable 10 min.
 */
#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <openssl/evp.h>

#include "json.h"
#include "log.h"
#include "outils_routes.h"
#include "routes.h"
#include "routes_bases.h"
#include "sql_rust.h"
#include "suivi_stations.h"
#include "station.h"

#include "mh_common.h"

/* ENROLLMENTS : 16 enrôlements à la fois, sinon 429 (nouvel essai dans 3 s). */
static atomic_int enrollments;

static bool enter(mh_ctx *c)
{
	if (atomic_fetch_add(&enrollments, 1) >= 16) {
		atomic_fetch_sub(&enrollments, 1);
		mh_api_error(c, MH_E_TOO_MANY, nullptr, nullptr, 3);
		return false;
	}
	return true;
}

static void leave(void)
{
	atomic_fetch_sub(&enrollments, 1);
}

bool mh_pairing_tls_only(mh_ctx *c)
{
	if (c->transport == MH_TRANSPORT_TLS)
		return true;
	mh_resp_json(c, 403, json_pack("{s:s, s:s}", "error", "tls_required", "message", "HTTPS requis pour l'appairage"));
	return false;
}

void mh_pairing_no_store(mh_ctx *c)
{
	/* response.headers_mut().insert("cache-control", "no-store") : remplace */
	mh_buf *h = &c->resp.headers;
	mh_buf n;
	mh_buf_init(&n, 0);
	for (size_t i = 0; h->data && i < h->len;) {
		const char *e = memchr(h->data + i, '\n', h->len - i);
		size_t l = e ? (size_t)(e - (h->data + i)) + 1 : h->len - i;
		if (!(l >= 14 && !strncasecmp(h->data + i, "cache-control:", 14)))
			mh_buf_put(&n, h->data + i, l);
		i += l;
	}
	if (!mh_buf_failed(&n)) {
		mh_buf_reset(h);
		mh_buf_put(h, n.data ? n.data : "", n.len);
	}
	mh_buf_free(&n);
	mh_resp_header(&c->resp, "cache-control", "no-store");
}

/* Instant de PostgreSQL strictement après maintenant (DateTime > Utc::now()). */
static bool after_now(const char *pg)
{
	int64_t s, ns_now;
	int32_t ns, n2;
	if (!mh_pg_ts(pg, &s, &ns))
		return false;
	mh_now_utc(&ns_now, &n2);
	return s > ns_now || (s == ns_now && ns > n2);
}

static int pg_array(const char *t, char ***out, size_t *n);

/* POST /api/v1/station-enrollment/{id} (public, signée) */
static void claim(mh_ctx *c);

void mh_h_invitations_claim(mh_ctx *c)
{
	if (!mh_pairing_tls_only(c))
		return;
	claim(c);
	mh_pairing_no_store(c);
}

static void claim(mh_ctx *c)
{
	size_t idl;
	const char *id = mh_bases_path(c, "id", &idl);
	if (!id)
		return;
	if (!enter(c))
		return;
	mh_field f[2] = {{.name = "secret", .type = MH_T_STR}, {.name = "station_pub", .type = MH_T_STR}};
	mh_buf err, sec, path;
	mh_buf_init(&err, 0);
	mh_buf_init(&sec, 64);
	mh_buf_init(&path, 0);
	mh_db *db = nullptr;
	char *ca = nullptr, *signing = nullptr, **scopes = nullptr;
	size_t nscopes = 0;
	PGresult *row = nullptr;
	bool tx = false;
	char token[64] = "";
	if (mh_serde_struct_deny(c->body ? c->body : "", c->body_len, "Claim", f, 2, &err) != 0) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "invitation illisible", 0);
		goto out;
	}
	unsigned char pk[32];
	if (!mh_pairing_parse_pub(f[1].s, f[1].len, pk)) {
		mh_api_error(c, MH_E_UNAUTHORIZED, nullptr, nullptr, 0);
		goto out;
	}
	mh_buf_puts(&path, "/api/v1/station-enrollment/");
	mh_buf_put(&path, id, idl);
	if (mh_buf_failed(&path) || memchr(id, 0, idl) ||
	    mh_pairing_verify(c, pk, "POST", path.data, c->body ? c->body : "", c->body_len)) {
		mh_api_error(c, MH_E_UNAUTHORIZED, nullptr, nullptr, 0);
		goto out;
	}
	if (mh_b64_std_decode(f[0].s, f[0].len, &sec) != 0 || mh_buf_failed(&sec) || sec.len != 32) {
		mh_api_error(c, MH_E_UNAUTHORIZED, nullptr, nullptr, 0);
		goto out;
	}
	size_t cal;
	char fp[100];
	if (!mh_tls_public_info(&c->app->cfg, &ca, &cal, fp)) {
		mh_api_error(c, MH_E_CONFLICT, nullptr, "autorité TLS indisponible", 0);
		goto out;
	}
	if (!(db = mh_db_or_500(c)))
		goto out;
	if (!(signing = mh_updates_public_key(c, db))) {
		mh_api_error(c, MH_E_CONFLICT, nullptr, "clé de publication indisponible", 0);
		goto out;
	}
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "BEGIN refusé", 0);
		goto out;
	}
	tx = true;
	const char *v[1] = {id};
	static const unsigned t[1] = {MH_OID_TEXT};
	row = mh_qt(db, SQL_INV_CLAIM_ROW, 1, v, nullptr, t);
	if (!mh_db_ok(row)) {
		mh_db_error(c, row);
		goto out;
	}
	if (PQntuples(row) != 1) {
		mh_api_error(c, MH_E_UNAUTHORIZED, nullptr, nullptr, 0);
		goto out;
	}
	unsigned char d[32];
	unsigned int dl = 32;
	char hex[65];
	if (EVP_Digest(sec.data, sec.len, d, &dl, EVP_sha256(), nullptr) != 1) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "SHA-256", 0);
		goto out;
	}
	for (size_t i = 0; i < 32; i++)
		snprintf(hex + 2 * i, 3, "%02x", d[i]);
	if (strcmp(hex, PQgetvalue(row, 0, 2)) != 0) {
		mh_api_error(c, MH_E_UNAUTHORIZED, nullptr, nullptr, 0);
		goto out;
	}
	if (pg_array(PQgetvalue(row, 0, 3), &scopes, &nscopes) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto out;
	}
	const char *state = PQgetvalue(row, 0, 4);
	const char *mp = PQgetvalue(row, 0, 1);
	if (!strcmp(state, "issued") && after_now(PQgetvalue(row, 0, 5))) {
		size_t *sl = calloc(nscopes ? nscopes : 1, sizeof *sl);
		if (!sl) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
			goto out;
		}
		for (size_t i = 0; i < nscopes; i++)
			sl[i] = strlen(scopes[i]);
		char tid[13];
		int rc = mh_station_mint_tx(c, db, mp, strlen(mp), scopes, sl, nscopes, true, 90, 0, token, tid);
		free(sl);
		if (rc != 0) {
			tx = false; /* annulée par mh_station_mint_tx */
			goto out;
		}
		if (memchr(f[1].s, 0, f[1].len)) { /* texte lié avec un octet nul : refusé par PostgreSQL */
			mh_api_error(c, MH_E_INTERNAL, nullptr, "octet nul", 0);
			goto out;
		}
		const char *v2[5] = {id, f[1].s, tid, token, fp};
		static const unsigned t2[5] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT};
		PGresult *r = mh_qt(db, SQL_INV_CLAIM_UPDATE, 5, v2, nullptr, t2);
		if (!mh_db_ok(r)) {
			mh_db_error(c, r);
			PQclear(r);
			goto out;
		}
		bool one = !strcmp(PQcmdTuples(r), "1");
		PQclear(r);
		if (!one) {
			mh_api_error(c, MH_E_CONFLICT, nullptr, "invitation expirée", 0);
			goto out;
		}
		json_t *det = json_pack("{s:s%, s:s}", "invitation_id", id, idl, "token_id", tid);
		mh_buf db_;
		mh_buf_init(&db_, 0);
		if (!det || mh_json_dump(det, &db_) != 0) {
			json_decref(det);
			mh_buf_free(&db_);
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
			goto out;
		}
		json_decref(det);
		const char *v3[2] = {PQgetvalue(row, 0, 0), db_.data};
		static const unsigned t3[2] = {MH_OID_TEXT, MH_OID_JSONB};
		r = mh_qt(db, SQL_INV_CLAIM_LOG, 2, v3, nullptr, t3);
		mh_buf_free(&db_);
		if (!mh_db_ok(r)) {
			mh_db_error(c, r);
			PQclear(r);
			goto out;
		}
		PQclear(r);
	} else if (!strcmp(state, "claimed") && !PQgetisnull(row, 0, 6) &&
		   (size_t)PQgetlength(row, 0, 6) == f[1].len && !memcmp(PQgetvalue(row, 0, 6), f[1].s, f[1].len) &&
		   !PQgetisnull(row, 0, 9) && after_now(PQgetvalue(row, 0, 9)) && !PQgetisnull(row, 0, 10) &&
		   !strcmp(PQgetvalue(row, 0, 10), fp)) {
		const char *v4[1] = {PQgetisnull(row, 0, 7) ? nullptr : PQgetvalue(row, 0, 7)};
		PGresult *r = mh_qt(db, SQL_INV_CLAIM_ACTIVE, 1, v4, nullptr, t);
		if (!mh_db_ok(r) || PQntuples(r) != 1) {
			mh_db_error(c, r);
			PQclear(r);
			goto out;
		}
		bool active = mh_db_bool(r, 0, 0);
		PQclear(r);
		if (!active) {
			mh_api_error(c, MH_E_CONFLICT, nullptr, "accès révoqué ou expiré", 0);
			goto out;
		}
		if (PQgetisnull(row, 0, 8)) {
			mh_api_error(c, MH_E_CONFLICT, nullptr, "reçu indisponible", 0);
			goto out;
		}
		snprintf(token, sizeof token, "%s", PQgetvalue(row, 0, 8));
	} else {
		mh_api_error(c, MH_E_CONFLICT, nullptr, "invitation consommée, expirée, révoquée ou liée à une autre clé", 0);
		goto out;
	}
	tx = false;
	if (mh_db_commit(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "COMMIT refusé", 0);
		goto out;
	}
	json_t *sc = json_array();
	for (size_t i = 0; sc && i < nscopes; i++)
		json_array_append_new(sc, json_string(scopes[i]));
	mh_resp_json(c, 200,
		     json_pack("{s:s, s:s, s:s%, s:{s:s, s:s, s:o, s:s%, s:s}}", "state", "claimed", "station_id",
			       PQgetvalue(row, 0, 0), "invitation_id", id, idl, "hub", "mountpoint", mp, "token", token,
			       "scopes", sc, "ca_pem", ca, cal, "update_signing_key", signing));
out:
	if (tx)
		mh_db_rollback(db);
	mh_wipe(token, sizeof token);
	PQclear(row);
	for (size_t i = 0; i < nscopes; i++)
		free(scopes[i]);
	free(scopes);
	free(ca);
	free(signing);
	mh_wipe(sec.data, sec.len);
	mh_buf_free(&sec);
	mh_buf_free(&err);
	mh_buf_free(&path);
	mh_fields_free(f, 2);
	if (db)
		mh_db_release(c->app->db, db);
	leave();
}

/* POST /api/v1/station-enrollment/{id}/confirm (public, signée) */
static void confirm(mh_ctx *c);

void mh_h_invitations_confirm(mh_ctx *c)
{
	if (!mh_pairing_tls_only(c))
		return;
	confirm(c);
	mh_pairing_no_store(c);
}

static void confirm(mh_ctx *c)
{
	size_t idl;
	const char *id = mh_bases_path(c, "id", &idl);
	if (!id)
		return;
	if (!enter(c))
		return;
	mh_db *db = mh_db_or_500(c);
	mh_buf path;
	mh_buf_init(&path, 0);
	PGresult *row = nullptr;
	bool tx = false;
	if (!db)
		goto out;
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "BEGIN refusé", 0);
		goto out;
	}
	tx = true;
	if (mh_nul_500(c, id, idl))
		goto out;
	const char *v[1] = {id};
	static const unsigned t[1] = {MH_OID_TEXT};
	row = mh_qt(db, SQL_INV_CONFIRM_VIVANTE, 1, v, nullptr, t);
	if (!mh_db_ok(row)) {
		mh_db_error(c, row);
		goto out;
	}
	unsigned char pk[32];
	if (PQntuples(row) != 1 || PQgetisnull(row, 0, 1) ||
	    !mh_pairing_parse_pub(PQgetvalue(row, 0, 1), (size_t)PQgetlength(row, 0, 1), pk)) {
		mh_api_error(c, MH_E_UNAUTHORIZED, nullptr, nullptr, 0);
		goto out;
	}
	mh_buf_puts(&path, "/api/v1/station-enrollment/");
	mh_buf_put(&path, id, idl);
	mh_buf_puts(&path, "/confirm");
	if (mh_buf_failed(&path) || mh_pairing_verify(c, pk, "POST", path.data, c->body ? c->body : "", c->body_len)) {
		mh_api_error(c, MH_E_UNAUTHORIZED, nullptr, nullptr, 0);
		goto out;
	}
	const char *state = PQgetvalue(row, 0, 0);
	if (!strcmp(state, "confirmed")) {
		mh_resp_json(c, 200, json_pack("{s:s}", "state", "confirmed"));
		goto out;
	}
	if (strcmp(state, "claimed") != 0 || !mh_db_bool(row, 0, 2)) {
		mh_api_error(c, MH_E_CONFLICT, nullptr, "invitation close ou accès inactif", 0);
		goto out;
	}
	if (mh_tx_step(c, db, mh_qt(db, SQL_INV_CONFIRM_UPDATE, 1, v, nullptr, t)) != 0 ||
	    mh_tx_step(c, db, mh_qt(db, SQL_INV_CONFIRM_LOG, 1, v, nullptr, t)) != 0) {
		tx = false;
		goto out;
	}
	tx = false;
	if (mh_db_commit(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "COMMIT refusé", 0);
		goto out;
	}
	mh_resp_json(c, 200, json_pack("{s:s}", "state", "confirmed"));
out:
	if (tx)
		mh_db_rollback(db);
	PQclear(row);
	mh_buf_free(&path);
	if (db)
		mh_db_release(c->app->db, db);
	leave();
}

/* Tableau text[] de PostgreSQL (« {a,b} », éléments simples des portées). */
static int pg_array(const char *t, char ***out, size_t *n)
{
	*out = nullptr;
	*n = 0;
	size_t l = strlen(t);
	if (l < 2 || t[0] != '{' || t[l - 1] != '}')
		return -1;
	if (l == 2)
		return 0;
	size_t cnt = 1;
	for (size_t i = 1; i < l - 1; i++)
		cnt += t[i] == ',';
	char **v = calloc(cnt, sizeof *v);
	if (!v)
		return -1;
	size_t k = 0, s = 1;
	for (size_t i = 1; i <= l - 1; i++)
		if (i == l - 1 || t[i] == ',') {
			size_t a = s, b = i;
			if (b > a && t[a] == '"' && t[b - 1] == '"') {
				a++;
				b--;
			}
			v[k] = malloc(b - a + 1);
			if (!v[k]) {
				for (size_t j = 0; j < k; j++)
					free(v[j]);
				free(v);
				return -1;
			}
			memcpy(v[k], t + a, b - a);
			v[k][b - a] = '\0';
			k++;
			s = i + 1;
		}
	*out = v;
	*n = k;
	return 0;
}
