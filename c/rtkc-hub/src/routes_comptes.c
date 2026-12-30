/*
 * Étape 1 : routes des comptes.
 * Rust : api/core.rs (login, logout, me, my_sessions, close_session, close_all_sessions,
 * change_password), api/password.rs (options, forgot, reset), api/mfa.rs (status, enable,
 * disable, recovery, admin_reset, setup avec le QR code de qr.c).
 *
 * Chaque route : garde tls_admin (route_layer du Rust) pour les routes /auth/…, puis les
 * extracteurs dans l'ordre de la signature Rust (compte, puis corps), puis la logique, avec le
 * SQL du Rust mot pour mot.
 */
#include <arpa/inet.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "garde.h"
#include "mail.h"
#include "castreg_db.h"
#include "comptes.h"
#include "quotas.h"
#include "log.h"
#include "mfa.h"
#include "outils_routes.h"
#include "premier_mdp.h"
#include "qr.h"
#include "routes.h"
#include "text.h"

#include "mh_common.h"

#define INT8OID 20u

static const char *DECOYS[] = {"root",  "administrator", "administrateur", "ubnt", "pi",
			       "guest", "support",       "test",           "user", "postgres"};

/* Connexion à la base pour la durée de la route ; NULL et 500 si aucune. */
mh_db *mh_db_or_500(mh_ctx *c)
{
	mh_db *db = mh_db_acquire(c->app->db, 10000);
	if (!db)
		mh_api_error(c, MH_E_INTERNAL, nullptr, "groupe de connexions : délai dépassé", 0);
	return db;
}

bool mh_guard_tls_admin(mh_ctx *c)
{
	if (mh_tls_admin_allowed(c))
		return true;
	mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
	return false;
}

void mh_i64s(int64_t v, char out[32])
{
	snprintf(out, 32, "%lld", (long long)v);
}

void mh_no_store(mh_ctx *c)
{
	mh_resp_header(&c->resp, "cache-control", "no-store");
}

/* ------------------------------------------------------------------ messages (securite.rs) */

static void message_rafale(mh_buf *m, const char *sujet, uint64_t secs)
{
	mh_buf_putf(m,
		    "Rafale d'échecs de connexion (%s) : connexion suspendue %llu s, puis attente doublée à chaque nouvel échec. "
		    "Cause probable : quelqu'un essaie des mots de passe, ou un mot de passe oublié. "
		    "Que faire : si ce n'est pas vous, vérifiez que l'administration n'est pas joignable d'internet (redirections de la box, UPnP, IPv6), "
		    "gardez HUB_AUTH=on et activez la double authentification ; si c'est vous, attendez la fin du délai ou réinitialisez le mot de passe sur la machine.",
		    sujet, (unsigned long long)secs);
}

static void message_leurre(mh_buf *m, const char *user, const char *ip)
{
	mh_buf_putf(m,
		    "Identifiant piège « %s » essayé depuis %s. Aucun compte ne porte ce nom : c'est la signature d'un robot qui essaie des mots de passe. "
		    "Cause probable : l'administration est joignable par quelqu'un qui ne devrait pas la voir (internet, ou un appareil compromis du réseau local). "
		    "Que faire : vérifiez les redirections de la box, l'UPnP et l'IPv6 ; si l'adresse est du réseau local, un appareil de votre réseau est peut-être compromis : identifiez-le et isolez-le.",
		    user, ip);
}

/* ------------------------------------------------------------------ mfa (api/mfa.rs) */

/* mfa::enabled : 1, 0, ou -1 (erreur écrite). */
int mh_mfa_enabled(mh_ctx *c, mh_db *db, int64_t id)
{
	char ids[32];
	mh_i64s(id, ids);
	const char *v[1] = {ids};
	PGresult *r = mh_q(db, "SELECT totp_secret IS NOT NULL FROM users WHERE id = $1", 1, v, nullptr);
	int rc;
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		rc = -1;
	} else if (PQntuples(r) == 0) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0); /* RowNotFound */
		rc = -1;
	} else {
		rc = mh_db_bool(r, 0, 0) ? 1 : 0;
	}
	PQclear(r);
	return rc;
}

/* api::mfa::check_code : 1 (bon), 0 (faux), -1 (erreur écrite). */
static int check_code(mh_ctx *c, mh_db *db, int64_t id, const char *code, size_t code_len)
{
	char key[64], ids[32];
	snprintf(key, sizeof key, "totp:%lld", (long long)id);
	uint64_t wait = mh_limiter_check(mh_code_limiter(), key, 10.0, mh_now_s());
	if (wait) {
		mh_api_error(c, MH_E_TOO_MANY, nullptr, nullptr, (long)wait);
		return -1;
	}
	mh_i64s(id, ids);
	const char *v[1] = {ids};
	PGresult *r = mh_q(db, "SELECT totp_secret, totp_last_step FROM users WHERE id = $1", 1, v,
			   nullptr);
	if (!mh_db_ok(r) || PQntuples(r) == 0) {
		if (mh_db_ok(r))
			mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		else
			mh_db_error(c, r);
		PQclear(r);
		return -1;
	}
	if (PQgetisnull(r, 0, 0)) {
		PQclear(r);
		return 0;
	}
	unsigned char secret[64];
	size_t sl = 0;
	if (mh_mfa_open(c->app->cfg.jwt_secret, PQgetvalue(r, 0, 0), secret, sizeof secret, &sl) != 0) {
		PQclear(r);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "secret illisible (JWT_SECRET changé ?)", 0);
		return -1;
	}
	int64_t last = mh_db_i64(r, 0, 1), step = 0;
	PQclear(r);
	bool ok = mh_totp_verify(secret, sl, code, code_len, (int64_t)time(nullptr), last, &step);
	mh_wipe(secret, sizeof secret);
	if (ok) {
		char st[32];
		mh_i64s(step, st);
		const char *u[3] = {ids, st, "300"};
		PGresult *x = mh_q(db,
				   "UPDATE users SET totp_last_step = $2, mfa_until = now() + make_interval(secs => $3)\n"
				   "              WHERE id = $1 AND totp_last_step < $2",
				   3, u, nullptr);
		int rc = !mh_db_ok(x) ? -1 : !strcmp(PQcmdTuples(x), "1") ? 1 : 0;
		if (rc < 0)
			mh_db_error(c, x);
		PQclear(x);
		return rc;
	}
	/* Code de secours (ABCDE-FGHJK). */
	mh_buf norm;
	mh_buf_init(&norm, 4096);
	mh_normalize_recovery(code, code_len, &norm);
	int rc = 0;
	if (norm.len == 10 && !mh_buf_failed(&norm)) {
		PGresult *rows = mh_q(db,
				      "SELECT id, code_hash FROM user_recovery_codes WHERE user_id = $1 AND used_at IS NULL",
				      1, v, nullptr);
		if (!mh_db_ok(rows)) {
			mh_db_error(c, rows);
			PQclear(rows);
			mh_buf_free(&norm);
			return -1;
		}
		for (int i = 0; i < PQntuples(rows) && rc == 0; i++) {
			const char *h = PQgetvalue(rows, i, 1);
			if (!mh_password_verify(norm.data, norm.len, h, strlen(h), 0))
				continue;
			const char *cv[1] = {PQgetvalue(rows, i, 0)};
			PGresult *d = mh_q(db,
					   "UPDATE user_recovery_codes SET used_at = now() WHERE id = $1 AND used_at IS NULL",
					   1, cv, nullptr);
			if (!mh_db_ok(d)) {
				mh_db_error(c, d);
				rc = -1;
			} else if (!strcmp(PQcmdTuples(d), "1")) {
				const char *mv[2] = {ids, "300"};
				PGresult *m = mh_q(db, "UPDATE users SET mfa_until = now() + make_interval(secs => $2) WHERE id = $1",
						   2, mv, nullptr);
				if (!mh_db_ok(m)) {
					mh_db_error(c, m);
					rc = -1;
				} else {
					const char *lv[2] = {ids, ids};
					PGresult *l = mh_qt(db, "INSERT INTO moderation_log (actor, action, target, details) VALUES ($1, 'totp_recovery_used', $2, '{}'::jsonb)",
							    2, lv, nullptr, ((const unsigned[]){INT8OID, 0}));
					PQclear(l); /* erreur ignorée, comme le Rust (let _ =) */
					rc = 1;
				}
				PQclear(m);
			}
			PQclear(d);
		}
		PQclear(rows);
	}
	mh_buf_free(&norm);
	return rc;
}

/* mfa::step_up */
int mh_step_up(mh_ctx *c, mh_db *db, const mh_user *u)
{
	/* Règle du réglage « Comptes sans 2e facteur » (Réseau › Caster, castreg_db.h), sinon HUB_MFA. */
	if (c->app->cfg.auth_off || u->id == 0 ||
	    !mh_castreg_mfa_requise(mh_castreg_mfa_politique(db, &c->app->cfg), u->role))
		return 0;
	int e = mh_mfa_enabled(c, db, u->id);
	if (e < 0)
		return -1;
	if (!e) {
		mh_api_error(c, MH_E_MFA, "mfa_enrolment_required",
			     "action sensible : activer d'abord la double authentification (Compte)", 0);
		return -1;
	}
	return 0;
}

/* Mot de passe redemandé dans une session ouverte : essais comptés par compte ET par session, pour
 * qu'une session ouverte ailleurs se bloque seule, sans fermer au propriétaire ni sa connexion ni ses
 * autres sessions (un jeton ne s'obtient qu'avec le mot de passe). */
#define ESSAIS_MDP_SESSION 5
#define ESSAIS_MDP_PAUSE_S 900

static void cle_essais(const mh_user *u, char *cle, size_t taille)
{
	snprintf(cle, taille, "session:%lld:%s", (long long)u->id, u->sid);
}

/* Faux : trop d'essais dans cette session, 429 écrit. */
static bool essai_permis(mh_ctx *c, const mh_user *u)
{
	char cle[96];
	cle_essais(u, cle, sizeof cle);
	double now = mh_now_s();
	uint64_t wait = mh_lockout_locked(mh_logins(), cle, now);
	if (!wait) /* essais simultanés : bornés avant que les échecs soient comptés */
		wait = mh_limiter_check(mh_limiter(), cle, 2.0 * ESSAIS_MDP_SESSION, now);
	if (!wait)
		return true;
	mh_api_error(c, MH_E_TOO_MANY, nullptr, nullptr, (long)wait);
	return false;
}

static void essai_note(const mh_user *u, bool bon)
{
	char cle[96];
	cle_essais(u, cle, sizeof cle);
	if (bon)
		mh_lockout_success(mh_logins(), cle);
	else if (mh_lockout_fail_fixe(mh_logins(), cle, mh_now_s(), ESSAIS_MDP_SESSION, ESSAIS_MDP_PAUSE_S))
		mh_warn("sécurité : compte n° %lld, %d mots de passe faux dans une session ouverte : essais suspendus %d s dans "
			"cette session",
			(long long)u->id, ESSAIS_MDP_SESSION, ESSAIS_MDP_PAUSE_S);
}

/* api::mfa::check_password : 0, ou -1 (erreur écrite). */
int mh_check_password(mh_ctx *c, mh_db *db, const mh_user *u, const char *pw, size_t pwl)
{
	if (!essai_permis(c, u))
		return -1;
	char ids[32];
	mh_i64s(u->id, ids);
	const char *v[1] = {ids};
	PGresult *r = mh_q(db, "SELECT password_hash FROM users WHERE id = $1", 1, v, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) == 0) {
		if (mh_db_ok(r))
			mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		else
			mh_db_error(c, r);
		PQclear(r);
		return -1;
	}
	bool ok = mh_password_verify(pw, pwl, PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0), 0);
	PQclear(r);
	essai_note(u, ok);
	if (!ok) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "mot de passe incorrect", 0);
		return -1;
	}
	return 0;
}

int mh_require_human(mh_ctx *c, const mh_user *u)
{
	if (c->app->cfg.auth_off || u->id == 0) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
			     "mode développement (HUB_AUTH=off) : pas de double authentification", 0);
		return -1;
	}
	if (u->agent) {
		mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
		return -1;
	}
	return 0;
}

/* Exécute `sql` dans la transaction ; -1 (rollback + erreur écrite) si refus. */
int mh_tx_step(mh_ctx *c, mh_db *db, PGresult *r)
{
	if (mh_db_ok(r)) {
		PQclear(r);
		return 0;
	}
	mh_db_error(c, r);
	PQclear(r);
	mh_db_rollback(db);
	return -1;
}

/* mfa::recovery_codes + empreintes argon2 de leur forme normalisée. */
static int new_codes(mh_ctx *c, char codes[MH_RECOVERY_CODES][12], char hashes[MH_RECOVERY_CODES][MH_PHC_MAX])
{
	if (mh_recovery_codes(codes) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "aléa indisponible", 0);
		return -1;
	}
	for (int i = 0; i < MH_RECOVERY_CODES; i++) {
		mh_buf n;
		mh_buf_init(&n, 64);
		mh_normalize_recovery(codes[i], strlen(codes[i]), &n);
		int rc = mh_buf_failed(&n) ? -1 : mh_password_hash(n.data, n.len, hashes[i]);
		mh_buf_free(&n);
		if (rc != 0) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, "argon2", 0);
			return -1;
		}
	}
	return 0;
}

static json_t *codes_json(char codes[MH_RECOVERY_CODES][12])
{
	json_t *a = json_array();
	for (int i = 0; i < MH_RECOVERY_CODES; i++)
		json_array_append_new(a, json_string(codes[i]));
	return a;
}

/* GET /api/v1/auth/totp */
void mh_h_mfa_status(mh_ctx *c)
{
	if (!mh_guard_tls_admin(c))
		return;
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (u.id == 0) {
		mh_resp_json(c, 200, json_pack("{s:b, s:s, s:b}", "enabled", 0, "policy",
					       c->app->cfg.mfa_policy, "available", 0));
		goto done;
	}
	char ids[32];
	mh_i64s(u.id, ids);
	const char *v[1] = {ids};
	PGresult *r = mh_q(db,
			   "SELECT totp_enabled_at, totp_secret IS NOT NULL AS on, mfa_until,\n"
			   "                (SELECT count(*) FROM user_recovery_codes c WHERE c.user_id = users.id AND c.used_at IS NULL) AS left\n"
			   "           FROM users WHERE id = $1",
			   1, v, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) == 0) {
		if (mh_db_ok(r))
			mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		else
			mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	char ea[64], cu[64];
	json_t *jea = json_null(), *jcu = json_null();
	if (!PQgetisnull(r, 0, 0) && mh_pg_ts_rfc3339(PQgetvalue(r, 0, 0), true, ea) == 0)
		jea = json_string(ea);
	if (!PQgetisnull(r, 0, 2) && mh_pg_ts_rfc3339(PQgetvalue(r, 0, 2), true, cu) == 0)
		jcu = json_string(cu);
	mh_resp_json(c, 200,
		     json_pack("{s:b, s:o, s:I, s:o, s:s, s:b}", "enabled", mh_db_bool(r, 0, 1),
			       "enabled_at", jea, "recovery_left", (json_int_t)mh_db_i64(r, 0, 3),
			       "confirmed_until", jcu, "policy",
			       mh_castreg_mfa_requise(mh_castreg_mfa_politique(db, &c->app->cfg), u.role) ? "required" : "optional",
			       "available", 1));
	PQclear(r);
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* Hôte du compte dans l'adresse otpauth (api::mfa::setup) : PUBLIC_URL après le dernier
 * « :// », jusqu'au premier « / » ou « : » ; « hub » s'il n'y en a pas. */
static void setup_host(const char *public_url, const char **h, size_t *hl)
{
	*h = "hub";
	*hl = 3;
	if (!public_url)
		return;
	const char *u = public_url, *p;
	while ((p = strstr(u, "://")))
		u = p + 3;
	size_t n = strcspn(u, "/:");
	if (n > 0) {
		*h = u;
		*hl = n;
	}
}

/* POST /api/v1/auth/totp/setup {password} */
void mh_h_mfa_setup(mh_ctx *c)
{
	if (!mh_guard_tls_admin(c))
		return;
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[1] = {{.name = "password", .type = MH_T_STR}};
	unsigned char secret[20];
	char *sealed = nullptr;
	mh_buf acct, uri, svg, b32;
	mh_buf_init(&acct, 0);
	mh_buf_init(&uri, 0);
	mh_buf_init(&svg, 0);
	mh_buf_init(&b32, 0);
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_body(c, "Password", f, 1) != 0 || mh_require_human(c, &u) != 0 ||
	    mh_check_password(c, db, &u, f[0].s, f[0].len) != 0)
		goto done;
	if (mh_new_secret(secret) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "aléa indisponible", 0);
		goto done;
	}
	sealed = mh_mfa_seal(c->app->cfg.jwt_secret, secret, sizeof secret);
	if (!sealed) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "scellement", 0);
		goto done;
	}
	char ids[32];
	mh_i64s(u.id, ids);
	const char *v[2] = {ids, sealed};
	PGresult *r = mh_q(db, "UPDATE users SET totp_pending = $2 WHERE id = $1", 2, v, nullptr);
	bool ok = mh_db_ok(r);
	if (!ok)
		mh_db_error(c, r);
	PQclear(r);
	if (!ok)
		goto done;
	const char *host;
	size_t hl;
	setup_host(c->app->cfg.public_url, &host, &hl);
	mh_buf_put(&acct, u.name, u.name_len);
	mh_buf_putc(&acct, '@');
	mh_buf_put(&acct, host, hl);
	const char *issuer = c->app->cfg.totp_issuer ? c->app->cfg.totp_issuer : MH_TOTP_ISSUER_DEFAUT;
	mh_otpauth_uri(issuer, strlen(issuer), acct.data ? acct.data : "", acct.len, secret, sizeof secret,
		       &uri);
	mh_base32(secret, sizeof secret, &b32);
	if (mh_buf_failed(&acct) || mh_buf_failed(&uri) || mh_buf_failed(&b32) ||
	    mh_qr_svg(uri.data, uri.len, &svg) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "QR code", 0);
		goto done;
	}
	mh_resp_json(c, 200,
		     json_pack("{s:s%, s:s%, s:s%, s:i, s:i}", "secret", b32.data, b32.len, "otpauth_uri",
			       uri.data, uri.len, "qr_svg", svg.data, svg.len, "digits", MH_TOTP_DIGITS,
			       "period_s", MH_TOTP_STEP_S));
done:
	mh_fields_free(f, 1);
	mh_user_free(&u);
out:
	mh_wipe(secret, sizeof secret);
	if (sealed) {
		mh_wipe(sealed, strlen(sealed));
		free(sealed);
	}
	mh_buf_free(&acct);
	mh_buf_free(&uri);
	mh_buf_free(&svg);
	mh_buf_free(&b32);
	mh_db_release(c->app->db, db);
}

/* POST /api/v1/auth/totp/enable {code} */
void mh_h_mfa_enable(mh_ctx *c)
{
	if (!mh_guard_tls_admin(c))
		return;
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[1] = {{.name = "code", .type = MH_T_STR}};
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_body(c, "Code", f, 1) != 0 || mh_require_human(c, &u) != 0)
		goto done;
	char ids[32];
	mh_i64s(u.id, ids);
	const char *v[1] = {ids};
	PGresult *r = mh_q(db, "SELECT totp_pending FROM users WHERE id = $1", 1, v, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) == 0) {
		if (mh_db_ok(r))
			mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		else
			mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	if (PQgetisnull(r, 0, 0)) {
		PQclear(r);
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "aucune activation en cours : recommencer", 0);
		goto done;
	}
	unsigned char secret[64];
	size_t sl = 0;
	int op = mh_mfa_open(c->app->cfg.jwt_secret, PQgetvalue(r, 0, 0), secret, sizeof secret, &sl);
	PQclear(r);
	if (op != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "secret illisible (JWT_SECRET changé ?)", 0);
		goto done;
	}
	int64_t step = 0;
	bool ok = mh_totp_verify(secret, sl, f[0].s, f[0].len, (int64_t)time(nullptr), 0, &step);
	mh_wipe(secret, sizeof secret);
	if (!ok) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
			     "code incorrect : vérifier l'heure du téléphone et recommencer", 0);
		goto done;
	}
	char codes[MH_RECOVERY_CODES][12], hashes[MH_RECOVERY_CODES][MH_PHC_MAX];
	if (new_codes(c, codes, hashes) != 0)
		goto done;
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "BEGIN", 0);
		goto done;
	}
	char st[32];
	mh_i64s(step, st);
	const char *uv[3] = {ids, st, "300"};
	if (mh_tx_step(c, db, mh_q(db,
				"UPDATE users SET totp_secret = totp_pending, totp_pending = NULL, totp_enabled_at = now(),\n"
				"                totp_last_step = $2, mfa_until = now() + make_interval(secs => $3) WHERE id = $1",
				3, uv, nullptr)) ||
	    mh_tx_step(c, db, mh_q(db, "DELETE FROM user_recovery_codes WHERE user_id = $1", 1, v, nullptr)))
		goto done;
	for (int i = 0; i < MH_RECOVERY_CODES; i++) {
		const char *iv[2] = {ids, hashes[i]};
		if (mh_tx_step(c, db, mh_q(db, "INSERT INTO user_recovery_codes (user_id, code_hash) VALUES ($1, $2)",
					2, iv, nullptr)))
			goto done;
	}
	const char *lv[2] = {ids, ids};
	if (mh_tx_step(c, db, mh_qt(db, "INSERT INTO moderation_log (actor, action, target, details) VALUES ($1, 'totp_enabled', $2, '{}'::jsonb)",
				 2, lv, nullptr, ((const unsigned[]){INT8OID, 0}))))
		goto done;
	if (mh_db_commit(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "COMMIT", 0);
		goto done;
	}
	mh_resp_json(c, 200, json_pack("{s:b, s:o}", "enabled", 1, "recovery_codes", codes_json(codes)));
done:
	mh_fields_free(f, 1);
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* api::mfa::clear */
static int mfa_clear(mh_ctx *c, mh_db *db, int64_t id, int64_t actor, const char *action)
{
	char ids[32], as[32];
	mh_i64s(id, ids);
	mh_i64s(actor, as);
	const char *v[1] = {ids};
	const char *lv[3] = {as, action, ids};
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "BEGIN", 0);
		return -1;
	}
	if (mh_tx_step(c, db, mh_q(db,
				"UPDATE users SET totp_secret = NULL, totp_pending = NULL, totp_enabled_at = NULL, mfa_until = NULL WHERE id = $1",
				1, v, nullptr)) ||
	    mh_tx_step(c, db, mh_q(db, "DELETE FROM user_recovery_codes WHERE user_id = $1", 1, v, nullptr)) ||
	    mh_tx_step(c, db, mh_qt(db, "INSERT INTO moderation_log (actor, action, target, details) VALUES (NULLIF($1, 0), $2, $3, '{}'::jsonb)",
				 3, lv, nullptr, ((const unsigned[]){INT8OID, 0, 0}))))
		return -1;
	if (mh_db_commit(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "COMMIT", 0);
		return -1;
	}
	return 0;
}

/* POST /api/v1/auth/totp/disable {password, code} */
void mh_h_mfa_disable(mh_ctx *c)
{
	if (!mh_guard_tls_admin(c))
		return;
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[2] = {{.name = "password", .type = MH_T_STR}, {.name = "code", .type = MH_T_STR}};
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_body(c, "PasswordCode", f, 2) != 0 || mh_require_human(c, &u) != 0 ||
	    mh_check_password(c, db, &u, f[0].s, f[0].len) != 0)
		goto done;
	int k = check_code(c, db, u.id, f[1].s, f[1].len);
	if (k < 0)
		goto done;
	if (k == 0) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "code incorrect ou déjà utilisé", 0);
		goto done;
	}
	if (mfa_clear(c, db, u.id, u.id, "totp_disabled") == 0)
		mh_resp_json(c, 200, json_pack("{s:b}", "enabled", 0));
done:
	mh_fields_free(f, 2);
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* POST /api/v1/auth/totp/recovery {password, code} */
void mh_h_mfa_recovery(mh_ctx *c)
{
	if (!mh_guard_tls_admin(c))
		return;
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[2] = {{.name = "password", .type = MH_T_STR}, {.name = "code", .type = MH_T_STR}};
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_body(c, "PasswordCode", f, 2) != 0 || mh_require_human(c, &u) != 0 ||
	    mh_check_password(c, db, &u, f[0].s, f[0].len) != 0)
		goto done;
	int e = mh_mfa_enabled(c, db, u.id);
	if (e < 0)
		goto done;
	if (!e) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "double authentification non activée", 0);
		goto done;
	}
	int k = check_code(c, db, u.id, f[1].s, f[1].len);
	if (k < 0)
		goto done;
	if (k == 0) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "code incorrect ou déjà utilisé", 0);
		goto done;
	}
	char codes[MH_RECOVERY_CODES][12], hashes[MH_RECOVERY_CODES][MH_PHC_MAX], ids[32];
	if (new_codes(c, codes, hashes) != 0)
		goto done;
	mh_i64s(u.id, ids);
	const char *v[1] = {ids};
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "BEGIN", 0);
		goto done;
	}
	if (mh_tx_step(c, db, mh_q(db, "DELETE FROM user_recovery_codes WHERE user_id = $1", 1, v, nullptr)))
		goto done;
	for (int i = 0; i < MH_RECOVERY_CODES; i++) {
		const char *iv[2] = {ids, hashes[i]};
		if (mh_tx_step(c, db, mh_q(db, "INSERT INTO user_recovery_codes (user_id, code_hash) VALUES ($1, $2)",
					2, iv, nullptr)))
			goto done;
	}
	if (mh_db_commit(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "COMMIT", 0);
		goto done;
	}
	mh_resp_json(c, 200, json_pack("{s:o}", "recovery_codes", codes_json(codes)));
done:
	mh_fields_free(f, 2);
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* Path<i64> d'axum : entier décimal (« + » permis). */
bool mh_path_i64(const char *s, int64_t *out)
{
	const char *p = s;
	bool neg = false;
	if (*p == '+' || *p == '-') {
		neg = *p == '-';
		p++;
	}
	if (!*p)
		return false;
	uint64_t v = 0;
	for (; *p; p++) {
		if (*p < '0' || *p > '9' || ckd_mul(&v, v, (uint64_t)10) ||
		    ckd_add(&v, v, (uint64_t)(*p - '0')))
			return false;
	}
	if (neg ? v > (uint64_t)INT64_MAX + 1 : v > (uint64_t)INT64_MAX)
		return false;
	*out = neg ? (v == (uint64_t)INT64_MAX + 1 ? INT64_MIN : -(int64_t)v) : (int64_t)v;
	return true;
}

int mh_path_id(mh_ctx *c, const char *name, int64_t *id)
{
	const char *ps = mh_param(c, name);
	if (ps && !c->params_bad && mh_path_i64(ps, id))
		return 0;
	char m[300];
	snprintf(m, sizeof m, "Invalid URL: Cannot parse `%.200s` to a `i64`", ps ? ps : "");
	mh_resp_text(c, 400, "text/plain; charset=utf-8", m, strlen(m));
	return -1;
}

/* POST /api/v1/users/{id}/totp/reset */
void mh_h_mfa_admin_reset(mh_ctx *c)
{
	if (!mh_guard_tls_admin(c))
		return;
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	int64_t id;
	if (mh_path_id(c, "id", &id) != 0)
		goto done;
	if (u.role < MH_ROLE_ADMIN) {
		mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
		goto done;
	}
	if (mh_step_up(c, db, &u) != 0)
		goto done;
	char ids[32];
	mh_i64s(id, ids);
	const char *v[1] = {ids};
	PGresult *r = mh_q(db, "SELECT EXISTS (SELECT 1 FROM users WHERE id = $1 AND kind = 'human')",
			   1, v, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	bool exists = mh_db_bool(r, 0, 0);
	PQclear(r);
	if (!exists) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	if (mfa_clear(c, db, id, u.id, "totp_reset_by_admin") == 0)
		mh_resp_json(c, 200, json_pack("{s:b}", "enabled", 0));
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ connexion (core.rs) */

/* Échec de connexion : compteurs, alertes de rafale, 401. */
/* Dans les alertes et le journal (audit de conservation, décision D4) : adresse abrégée et numéro
 * du compte (`id`, 0 pour un compte qui n'existe pas : le texte tapé dans le champ « identifiant »
 * peut être un mot de passe, il n'est jamais écrit). Les compteurs en mémoire gardent, eux,
 * l'adresse entière et le nom tapé : ils ne sortent pas du programme. */
/* Échec compté selon la règle « Mots de passe faux » (castreg_db.h) : verrou progressif d'origine,
 * verrou de 15 min au 10e essai, ou jamais de verrou (le frein de 10 essais par minute et par
 * adresse reste). */
static uint64_t compter_echec(mh_mdp pol, const char *cle, double now)
{
	if (pol == MH_MDP_JAMAIS)
		return 0;
	if (pol == MH_MDP_15MIN_10)
		return mh_lockout_fail_fixe(mh_logins(), cle, now, 10, 900);
	return mh_lockout_fail(mh_logins(), cle, now);
}

static void login_failed(mh_ctx *c, mh_db *db, const char *ip, const char *user, size_t ul, int64_t id,
			 mh_mdp pol)
{
	char abr[MH_IP_TRONQUEE_MAX];
	mh_ip_tronquee(ip, strlen(ip), abr);
	double now = mh_now_s();
	mh_buf k, lower;
	mh_buf_init(&k, 0);
	mh_buf_init(&lower, 0);
	mh_trim_lower(user, ul, &lower);
	mh_buf_putf(&k, "ip:%s", ip);
	uint64_t a = mh_buf_failed(&k) ? 0 : compter_echec(pol, k.data, now);
	mh_buf_reset(&k);
	mh_buf_putf(&k, "compte:%s", lower.data ? lower.data : "");
	uint64_t b = mh_buf_failed(&k) ? 0 : compter_echec(pol, k.data, now);
	mh_buf m, cle, sujet;
	mh_buf_init(&m, 0);
	mh_buf_init(&cle, 0);
	mh_buf_init(&sujet, 0);
	if (a) {
		mh_buf_putf(&cle, "connexion:ip:%s", abr);
		mh_buf_putf(&sujet, "adresse %s", abr);
		message_rafale(&m, sujet.data ? sujet.data : "", a);
		if (!mh_buf_failed(&cle) && !mh_buf_failed(&m))
			mh_securite_alerte(c, db, cle.data, "warning", m.data);
	}
	if (b) {
		mh_buf_reset(&m);
		mh_buf_reset(&cle);
		mh_buf_reset(&sujet);
		if (id > 0) {
			mh_buf_putf(&cle, "connexion:compte:%lld", (long long)id);
			mh_buf_putf(&sujet, "compte n° %lld, dernière adresse %s", (long long)id, abr);
		} else {
			mh_buf_puts(&cle, "connexion:compte:inconnu");
			mh_buf_putf(&sujet, "compte inconnu, dernière adresse %s", abr);
		}
		message_rafale(&m, sujet.data ? sujet.data : "", b);
		if (!mh_buf_failed(&cle) && !mh_buf_failed(&m))
			mh_securite_alerte(c, db, cle.data, "warning", m.data);
	}
	mh_buf_free(&m);
	mh_buf_free(&cle);
	mh_buf_free(&sujet);
	mh_buf_free(&k);
	mh_buf_free(&lower);
}

/* core::new_admin_address */
static void new_admin_address(mh_ctx *c, mh_db *db, int64_t id, const char *ip)
{
	char ids[32];
	mh_i64s(id, ids);
	const char *v[1] = {ids};
	PGresult *r = mh_q(db, "SELECT count(*) FROM login_seen WHERE user_id = $1", 1, v, nullptr);
	int64_t known = (mh_db_ok(r) && PQntuples(r) == 1) ? mh_db_i64(r, 0, 0) : 0;
	PQclear(r);
	const char *iv[2] = {ids, ip};
	r = mh_q(db,
		 "INSERT INTO login_seen (user_id, ip) VALUES ($1, $2)\n"
		 "         ON CONFLICT (user_id, ip) DO UPDATE SET last_seen = now()\n"
		 "         RETURNING (xmax = 0)",
		 2, iv, nullptr);
	bool inserted = mh_db_ok(r) && PQntuples(r) == 1 && mh_db_bool(r, 0, 0);
	PQclear(r);
	if (inserted && known > 0) {
		mh_buf cle, m;
		mh_buf_init(&cle, 0);
		mh_buf_init(&m, 0);
		/* L'adresse entière est dans login_seen (Compte › Appareils) ; ici, abrégée (D4). Deux
		 * adresses du même réseau donneraient la même clé, et la seconde ne lèverait rien tant
		 * que la première alerte reste ouverte (sur un réseau local, toutes les adresses sont
		 * dans le même /24) : la clé porte donc l'instant, comme « securite:admin:<ms> », pour
		 * garder une alerte par adresse nouvelle, comme le Rust. */
		char abr[MH_IP_TRONQUEE_MAX];
		mh_ip_tronquee(ip, strlen(ip), abr);
		struct timespec ts;
		clock_gettime(CLOCK_REALTIME, &ts);
		mh_buf_putf(&cle, "admin-nouvelle-adresse:%lld:%s:%lld", (long long)id, abr,
			    (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
		mh_buf_putf(&m,
			    "Connexion de l'administrateur n° %lld depuis une adresse jamais vue : %s. "
			    "Cause probable : un nouvel appareil ou un nouveau réseau à vous ; sinon, le mot de passe est connu de quelqu'un d'autre. "
			    "Que faire : si ce n'est pas vous, changez le mot de passe (toutes les sessions sont alors déconnectées) et activez la double authentification.",
			    (long long)id, abr);
		if (!mh_buf_failed(&cle) && !mh_buf_failed(&m))
			mh_securite_alerte(c, db, cle.data, "warning", m.data);
		mh_buf_free(&cle);
		mh_buf_free(&m);
	}
}

/* Nouveau jeton de session JWT (12 h), lié à la session `sid` : il tombe avec elle. */
static char *session_jwt(mh_ctx *c, int64_t id, const char *name, size_t nl, mh_role role, int64_t gen,
			 const char *sid)
{
	const char *s = c->app->cfg.jwt_secret;
	return mh_jwt_issue_sid(s, strlen(s), id, name, nl, role, (uint64_t)time(nullptr) + 12 * 3600, true,
				gen, sid);
}

/* POST /api/v1/auth/login {username, password, totp?} */
void mh_h_core_login(mh_ctx *c)
{
	if (!mh_guard_tls_admin(c))
		return;
	mh_field f[3] = {{.name = "username", .type = MH_T_STR},
			 {.name = "password", .type = MH_T_STR},
			 {.name = "totp", .type = MH_T_OPT_STR, .dflt = true}};
	if (mh_body(c, "Login", f, 3) != 0)
		return;
	mh_db *db = nullptr;
	char ip[64];
	mh_client_ip_text(c, ip);
	mh_buf kip, kuser, lower;
	mh_buf_init(&kip, 0);
	mh_buf_init(&kuser, 0);
	mh_buf_init(&lower, 0);
	mh_trim_lower(f[0].s, f[0].len, &lower);
	mh_buf_putf(&kip, "ip:%s", ip);
	mh_buf_putf(&kuser, "compte:%s", lower.data ? lower.data : "");
	if (mh_buf_failed(&kip) || mh_buf_failed(&kuser) || mh_buf_failed(&lower)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto fin;
	}
	/* La base d'abord : elle donne la règle des mots de passe faux (réglage du hub C). */
	db = mh_db_or_500(c);
	if (!db)
		goto fin;
	mh_mdp pol = mh_castreg_politique_mdp(db);
	double now = mh_now_s();
	uint64_t wait = 0;
	if (pol != MH_MDP_JAMAIS) {
		wait = mh_lockout_locked(mh_logins(), kip.data, now);
		if (!wait)
			wait = mh_lockout_locked(mh_logins(), kuser.data, now);
	}
	if (wait) {
		mh_api_error(c, MH_E_TOO_MANY, nullptr, nullptr, (long)wait);
		goto fin;
	}
	char lk[96];
	snprintf(lk, sizeof lk, "login:%s", ip);
	wait = mh_limiter_check(mh_limiter(), lk, 10.0, now);
	if (wait) {
		mh_api_error(c, MH_E_TOO_MANY, nullptr, nullptr, (long)wait);
		goto fin;
	}
	/* Un identifiant ne peut pas contenir d'octet nul : PostgreSQL refuse le texte (22021) et
	 * sqlx rend une erreur interne. Sans ce contrôle, l'identifiant partait coupé au zéro :
	 * « admin\0zzz » ouvrait le compte « admin » et le nom forgé finissait dans le jeton (audit
	 * de décembre 2026, H-05). Même réponse que le Rust, au même moment. */
	if (memchr(f[0].s, 0, f[0].len)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "octet nul dans un texte", 0);
		goto fin;
	}
	const char *v[1] = {f[0].s};
	PGresult *r = mh_q(db,
			   "SELECT id, password_hash, role, disabled, session_gen FROM users WHERE username = $1 AND kind = 'human'",
			   1, v, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto fin;
	}
	if (PQntuples(r) == 0) {
		PQclear(r);
		/* Même coût que pour un compte existant. */
		static const char fake[] = "$argon2id$v=19$m=19456,t=2,p=1$c2FsdHNhbHQ$ZmFrZWhhc2hmYWtlaGFzaA";
		volatile bool sink = mh_password_verify(f[1].s, f[1].len, fake, sizeof fake - 1, 0);
		(void)sink;
		for (size_t k = 0; k < sizeof DECOYS / sizeof DECOYS[0]; k++)
			if (lower.len == strlen(DECOYS[k]) && !memcmp(lower.data, DECOYS[k], lower.len)) {
				mh_buf cle, m;
				mh_buf_init(&cle, 0);
				mh_buf_init(&m, 0);
				/* Le nom écrit est celui de la liste des pièges, pas le texte reçu. */
				char abr[MH_IP_TRONQUEE_MAX];
				mh_ip_tronquee(ip, strlen(ip), abr);
				mh_buf_putf(&cle, "leurre:%s", abr);
				message_leurre(&m, DECOYS[k], abr);
				if (!mh_buf_failed(&cle) && !mh_buf_failed(&m))
					mh_securite_alerte(c, db, cle.data, "critical", m.data);
				mh_buf_free(&cle);
				mh_buf_free(&m);
			}
		login_failed(c, db, ip, f[0].s, f[0].len, 0, pol);
		mh_api_error(c, MH_E_UNAUTHORIZED, nullptr, nullptr, 0);
		goto fin;
	}
	int64_t id = mh_db_i64(r, 0, 0), gen = mh_db_i64(r, 0, 4);
	bool disabled = mh_db_bool(r, 0, 3);
	char role_s[16];
	snprintf(role_s, sizeof role_s, "%s", PQgetvalue(r, 0, 2));
	bool good = mh_password_verify(f[1].s, f[1].len, PQgetvalue(r, 0, 1),
				       (size_t)PQgetlength(r, 0, 1), 0);
	PQclear(r);
	if (disabled || !good) {
		login_failed(c, db, ip, f[0].s, f[0].len, id, pol);
		mh_api_error(c, MH_E_UNAUTHORIZED, nullptr, nullptr, 0);
		goto fin;
	}
	int e = mh_mfa_enabled(c, db, id);
	if (e < 0)
		goto fin;
	if (e) {
		size_t a = 0, n = 0;
		if (f[2].present)
			mh_trim_unicode(f[2].s, f[2].len, &a, &n);
		if (n == 0) {
			mh_api_error(c, MH_E_MFA, "totp_required", "code de double authentification requis", 0);
			goto fin;
		}
		int k = check_code(c, db, id, f[2].s + a, n);
		if (k < 0)
			goto fin;
		if (k == 0) {
			login_failed(c, db, ip, f[0].s, f[0].len, id, pol);
			mh_api_error(c, MH_E_MFA, "totp_required",
				     "code de double authentification incorrect ou déjà utilisé", 0);
			goto fin;
		}
	}
	mh_lockout_success(mh_logins(), kip.data);
	mh_lockout_success(mh_logins(), kuser.data);
	mh_role role = mh_role_parse(role_s, strlen(role_s));
	if (role == MH_ROLE_NONE) {
		mh_api_error(c, MH_E_UNAUTHORIZED, nullptr, nullptr, 0);
		goto fin;
	}
	if (role == MH_ROLE_ADMIN)
		new_admin_address(c, db, id, ip);
	const mh_slice *ua = mh_header_str(c, "user-agent");
	char session[49], sid[17];
	if (mh_session_create(db, id, ip, ua ? ua->p : "", ua ? ua->n : 0, session, sid) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "session", 0);
		goto fin;
	}
	char *token = session_jwt(c, id, f[0].s, f[0].len, role, gen, sid);
	if (!token) {
		mh_wipe(session, sizeof session);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "jeton", 0);
		goto fin;
	}
	mh_resp_json(c, 200,
		     json_pack("{s:s, s:{s:I, s:s%, s:s}}", "token", token, "user", "id", (json_int_t)id,
			       "username", f[0].s, f[0].len, "role", mh_role_str(role)));
	mh_set_cookie(c, session, mh_https(c));
	mh_no_store(c);
	mh_wipe(session, sizeof session);
	/* Première connexion réussie de « admin » : le fichier du mot de passe généré au premier
	 * démarrage n'a plus de raison d'être (audit de conservation, décision D5). */
	if (role == MH_ROLE_ADMIN && f[0].len == 5 && !memcmp(f[0].s, "admin", 5)) {
		int ef = mh_premier_mdp_effacer(c->app->cfg.admin_password_file);
		if (ef == 1)
			mh_info("fichier du mot de passe du premier démarrage effacé (première connexion de « admin »)");
		else if (ef < 0)
			mh_warn("fichier du mot de passe du premier démarrage non effacé : %s",
				c->app->cfg.admin_password_file);
	}
	free(token);
fin:
	if (db)
		mh_db_release(c->app->db, db);
	mh_buf_free(&kip);
	mh_buf_free(&kuser);
	mh_buf_free(&lower);
	mh_fields_free(f, 3);
}

/* POST /api/v1/auth/logout */
void mh_h_core_logout(mh_ctx *c)
{
	if (!mh_guard_tls_admin(c))
		return;
	long n = 0;
	char tok[129];
	/* Session du jeton présenté (« Authorization: Bearer », champ « sid ») : révoquée elle aussi,
	 * sinon le jeton resterait bon jusqu'à son échéance après « Se déconnecter ». Le jeton rendu à
	 * la connexion porte la session du cookie : révoquer l'une fait tomber l'autre. */
	mh_claims cl;
	bool jeton = mh_bearer_claims(c, &cl);
	bool cookie = mh_cookie_token(c, tok);
	if (cookie || (jeton && cl.sid[0])) {
		mh_db *db = mh_db_or_500(c);
		if (!db) {
			if (jeton)
				mh_claims_free(&cl);
			mh_wipe(tok, sizeof tok);
			return;
		}
		long a = cookie ? mh_session_revoke_token(db, tok) : 0;
		long b = jeton && cl.sid[0] ? mh_session_revoke_sid(db, cl.sid, cl.sub) : 0;
		mh_db_release(c->app->db, db);
		mh_wipe(tok, sizeof tok);
		if (a < 0 || b < 0) {
			if (jeton)
				mh_claims_free(&cl);
			mh_api_error(c, MH_E_INTERNAL, nullptr, "révocation", 0);
			return;
		}
		n = a + b;
	}
	if (jeton)
		mh_claims_free(&cl);
	mh_resp_json(c, 200, json_pack("{s:b, s:I}", "ok", 1, "revoked", (json_int_t)n));
	mh_clear_cookie(c, mh_https(c));
	mh_no_store(c);
}

/* GET /api/v1/me */
void mh_h_core_me(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) == 0) {
		json_t *moi = json_pack("{s:I, s:s%, s:s, s:s}", "id", (json_int_t)u.id, "username", u.name,
					u.name_len, "role", mh_role_str(u.role), "auth", c->app->cfg.auth_off ? "off" : "on");
		/* Page Decipede au menu : champ présent si un jeton peut être créé (creation) ou existe déjà. */
		bool creation = c->app->cfg.decipede_creation;
		if (moi && (creation || mh_decipede_jeton(db) > 0))
			json_object_set_new(moi, "decipede", json_pack("{s:b}", "creation", creation));
		mh_resp_json(c, 200, moi);
		mh_user_free(&u);
	}
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/me/sessions */
void mh_h_core_my_sessions(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	char tok[129], cur[65] = "";
	if (mh_cookie_token(c, tok))
		mh_sha256_hex(tok, strlen(tok), cur);
	char ids[32];
	mh_i64s(u.id, ids);
	const char *v[2] = {ids, "365"};
	PGresult *r = mh_q(db,
			   "SELECT id, token_hash, ip, user_agent, created_at, last_seen FROM user_sessions\n"
			   "              WHERE user_id = $1 AND revoked_at IS NULL AND last_seen > now() - make_interval(days => $2)\n"
			   "              ORDER BY last_seen DESC LIMIT 100",
			   2, v, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	json_t *a = json_array();
	for (int i = 0; i < PQntuples(r); i++) {
		char ca[64], ls[64];
		if (mh_pg_ts_rfc3339(PQgetvalue(r, i, 4), false, ca) != 0 ||
		    mh_pg_ts_rfc3339(PQgetvalue(r, i, 5), false, ls) != 0) {
			json_decref(a);
			PQclear(r);
			mh_api_error(c, MH_E_INTERNAL, nullptr, "date illisible", 0);
			goto done;
		}
		json_array_append_new(a, json_pack("{s:s, s:s, s:s, s:s, s:s, s:b}", "id",
						   PQgetvalue(r, i, 0), "ip", PQgetvalue(r, i, 2),
						   "user_agent", PQgetvalue(r, i, 3), "created_at", ca,
						   "last_seen", ls, "current",
						   cur[0] && !strcmp(cur, PQgetvalue(r, i, 1))));
	}
	PQclear(r);
	mh_resp_json(c, 200, json_pack("{s:o}", "sessions", a));
done:
	mh_wipe(tok, sizeof tok);
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* DELETE /api/v1/me/sessions/{id} */
void mh_h_core_close_session(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	const char *sid = mh_param(c, "id");
	char ids[32];
	mh_i64s(u.id, ids);
	const char *v[2] = {sid ? sid : "", ids};
	PGresult *r = mh_q(db,
			   "UPDATE user_sessions SET revoked_at = now() WHERE id = $1 AND user_id = $2 AND revoked_at IS NULL",
			   2, v, nullptr);
	if (!mh_db_ok(r))
		mh_db_error(c, r);
	else if (!strcmp(PQcmdTuples(r), "0"))
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
	else {
		mh_info("compte n° %lld : session fermée", (long long)u.id);
		mh_resp_json(c, 200, json_pack("{s:b}", "ok", 1));
	}
	PQclear(r);
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* POST /api/v1/me/sessions/revoke-all */
void mh_h_core_close_all_sessions(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (u.id == 0) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
			     "mode sans connexion (HUB_AUTH=off) : pas de session", 0);
		goto done;
	}
	long n = mh_session_revoke_all(db, u.id);
	if (n < 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "révocation", 0);
		goto done;
	}
	char ids[32];
	mh_i64s(u.id, ids);
	const char *v[1] = {ids};
	PGresult *r = mh_q(db, "UPDATE users SET session_gen = session_gen + 1 WHERE id = $1", 1, v, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	PQclear(r);
	mh_warn("compte n° %lld : tous les appareils déconnectés (%ld)", (long long)u.id, n);
	mh_resp_json(c, 200, json_pack("{s:b, s:I}", "ok", 1, "revoked", (json_int_t)n));
	mh_clear_cookie(c, mh_https(c));
	mh_no_store(c);
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* core::set_password : nouvelle génération (>= 0), ou -1 (erreur écrite). Écart voulu avec le Rust :
 * les liens « mot de passe oublié » encore ouverts du compte sont annulés par la même requête. */
int64_t mh_set_password(mh_ctx *c, mh_db *db, int64_t id, const char *pw, size_t pwl)
{
	char hash[MH_PHC_MAX], ids[32];
	if (mh_password_hash(pw, pwl, hash) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "argon2", 0);
		return -1;
	}
	mh_i64s(id, ids);
	const char *v[2] = {ids, hash};
	PGresult *r = mh_q(db,
			   "WITH liens AS (UPDATE password_resets SET used_at = now() WHERE user_id = $1 AND used_at IS NULL)\n"
			   "UPDATE users SET password_hash = $2, session_gen = session_gen + 1 WHERE id = $1 RETURNING session_gen",
			   2, v, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) == 0) {
		if (mh_db_ok(r))
			mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		else
			mh_db_error(c, r);
		PQclear(r);
		return -1;
	}
	int64_t gen = mh_db_i64(r, 0, 0);
	PQclear(r);
	if (mh_session_revoke_all(db, id) < 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "révocation", 0);
		return -1;
	}
	return gen;
}

/* POST /api/v1/me/password {current, new} */
void mh_h_core_change_password(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[2] = {{.name = "current", .type = MH_T_STR}, {.name = "new", .type = MH_T_STR}};
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_body(c, "ChangePassword", f, 2) != 0)
		goto done;
	if (c->app->cfg.auth_off) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
			     "mode sans connexion (HUB_AUTH=off) : pas de mot de passe", 0);
		goto done;
	}
	if (f[1].len < 10) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "10 caractères minimum", 0);
		goto done;
	}
	if (!essai_permis(c, &u))
		goto done;
	char ids[32];
	mh_i64s(u.id, ids);
	const char *v[1] = {ids};
	PGresult *r = mh_q(db, "SELECT password_hash FROM users WHERE id = $1", 1, v, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) == 0) {
		if (mh_db_ok(r))
			mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		else
			mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	bool ok = mh_password_verify(f[0].s, f[0].len, PQgetvalue(r, 0, 0),
				     (size_t)PQgetlength(r, 0, 0), 0);
	PQclear(r);
	essai_note(&u, ok);
	if (!ok) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "mot de passe actuel incorrect", 0);
		goto done;
	}
	int64_t gen = mh_set_password(c, db, u.id, f[1].s, f[1].len);
	if (gen < 0)
		goto done;
	mh_warn("compte n° %lld : mot de passe changé, autres sessions déconnectées", (long long)u.id);
	/* Nouvelle session pour cet appareil : son cookie n'est posé que s'il en avait un, mais le
	 * nouveau jeton y est toujours lié (champ « sid »), pour que « Se déconnecter » le fasse tomber. */
	char ip[64];
	mh_client_ip_text(c, ip);
	const mh_slice *ua = mh_header_str(c, "user-agent");
	char session[49], sid[17];
	if (mh_session_create(db, u.id, ip, ua ? ua->p : "", ua ? ua->n : 0, session, sid) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "session", 0);
		goto done;
	}
	char *token = session_jwt(c, u.id, u.name, u.name_len, u.role, gen, sid);
	if (!token) {
		mh_wipe(session, sizeof session);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "jeton", 0);
		goto done;
	}
	char tok[129];
	if (mh_cookie_token(c, tok)) {
		mh_set_cookie(c, session, mh_https(c));
		mh_no_store(c);
		mh_wipe(tok, sizeof tok);
	}
	mh_wipe(session, sizeof session);
	mh_resp_json(c, 200, json_pack("{s:b, s:s, s:b}", "ok", 1, "token", token, "sessions_revoked", 1));
	free(token);
done:
	mh_fields_free(f, 2);
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ mot de passe oublié */

static bool smtp(const mh_ctx *c)
{
	return c->app->cfg.smtp_url && c->app->cfg.smtp_from;
}

/* GET /api/v1/auth/forgot */
void mh_h_password_options(mh_ctx *c)
{
	if (!mh_guard_tls_admin(c))
		return;
	mh_resp_json(c, 200, json_pack("{s:b, s:s}", "email", smtp(c) && !c->app->cfg.auth_off,
				       "local", "docker compose exec backoffice hubctl reset-password <compte>"));
}

#define FORGOT_MESSAGE "Si ce compte existe et a une adresse de courriel, un lien valable 30 minutes vient d'y être envoyé."

/* password::link_base : adresse du hub pour le lien (nullptr si inconnue), à libérer. Écart voulu
 * avec le Rust, qui recopie l'en-tête Host : sans HUB_PUBLIC_URL, l'adresse est reconstruite à
 * partir du nom et du port validés ; un en-tête d'une autre forme ne donne aucun lien. */
static char *link_base(const mh_ctx *c)
{
	const mh_config *cfg = &c->app->cfg;
	if (cfg->public_url) {
		size_t n = strlen(cfg->public_url);
		while (n > 0 && cfg->public_url[n - 1] == '/')
			n--;
		return strndup(cfg->public_url, n);
	}
	const mh_slice *h = mh_header_str(c, "host");
	if (!h)
		return nullptr;
	mh_buf name, autorite, b;
	mh_buf_init(&name, 1024);
	mh_buf_init(&autorite, 1024);
	mh_buf_init(&b, 4096);
	bool ok = false;
	unsigned char ip[16];
	if (mh_host_autorite(*h, &name, &autorite)) {
		if (inet_pton(AF_INET, name.data, ip) == 1)
			ok = mh_is_private_ip(ip, 4);
		else if (inet_pton(AF_INET6, name.data, ip) == 1)
			ok = mh_is_private_ip(ip, 16);
		else
			ok = mh_host_allowed(*h, &cfg->allowed_hosts);
	}
	if (ok)
		mh_buf_putf(&b, "%s://%s", c->transport == MH_TRANSPORT_TLS ? "https" : "http", autorite.data);
	mh_buf_free(&name);
	mh_buf_free(&autorite);
	size_t l;
	return !ok || mh_buf_failed(&b) ? (mh_buf_free(&b), nullptr) : mh_buf_steal(&b, &l);
}

/* POST /api/v1/auth/forgot {login} */
void mh_h_password_forgot(mh_ctx *c)
{
	if (!mh_guard_tls_admin(c))
		return;
	mh_field f[1] = {{.name = "login", .type = MH_T_STR}};
	if (mh_body(c, "Forgot", f, 1) != 0)
		return;
	mh_db *db = nullptr;
	char *base = nullptr, *username = nullptr, *email = nullptr;
	mh_buf login, kacc, body;
	mh_buf_init(&login, 0);
	mh_buf_init(&kacc, 0);
	mh_buf_init(&body, 0);
	char ip[64], kip[96];
	mh_client_ip_text(c, ip);
	snprintf(kip, sizeof kip, "forgot-ip:%s", ip);
	double now = mh_now_s();
	uint64_t wait = mh_lockout_locked(mh_resets(), kip, now);
	if (wait) {
		mh_api_error(c, MH_E_TOO_MANY, nullptr, nullptr, (long)wait);
		goto fin;
	}
	(void)mh_lockout_fail(mh_resets(), kip, now);
	if (!smtp(c) || c->app->cfg.auth_off)
		goto reply;
	size_t a, n;
	mh_trim_unicode(f[0].s, f[0].len, &a, &n);
	mh_trim_lower(f[0].s + a, n, &login); /* déjà sans blancs : seulement to_lowercase */
	if (mh_buf_failed(&login) || login.len == 0 || login.len > 254)
		goto reply;
	mh_buf_puts(&kacc, "forgot-compte:");
	mh_buf_put(&kacc, login.data, login.len);
	if (mh_buf_failed(&kacc) || mh_lockout_locked(mh_resets(), kacc.data, now) ||
	    mh_lockout_fail(mh_resets(), kacc.data, now))
		goto reply;
	if (memchr(login.data, 0, login.len)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "octet nul dans un texte", 0);
		goto fin;
	}
	db = mh_db_or_500(c);
	if (!db)
		goto fin;
	const char *v[1] = {login.data};
	PGresult *r = mh_q(db,
			   "SELECT id, username, email FROM users\n"
			   "          WHERE kind = 'human' AND NOT disabled AND (lower(username) = $1 OR lower(email) = $1)\n"
			   "          ORDER BY id LIMIT 1",
			   1, v, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto fin;
	}
	if (PQntuples(r) == 0 || PQgetisnull(r, 0, 2) || !strchr(PQgetvalue(r, 0, 2), '@')) {
		PQclear(r);
		goto reply;
	}
	char ids[32];
	snprintf(ids, sizeof ids, "%s", PQgetvalue(r, 0, 0));
	username = strdup(PQgetvalue(r, 0, 1));
	email = strdup(PQgetvalue(r, 0, 2));
	PQclear(r);
	if (!username || !email) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto fin;
	}
	base = link_base(c);
	if (!base) {
		mh_warn("mot de passe oublié : adresse du hub inconnue ou mal formée (régler HUB_PUBLIC_URL), lien non envoyé");
		goto reply;
	}
	char token[41], th[65];
	if (mh_random_token(token, 40) != 0 || mh_reset_token_hash(token, 40, th) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "aléa indisponible", 0);
		goto fin;
	}
	/* Le compte est relu et tenu (FOR SHARE) : si son adresse a changé ou s'il a été désactivé
	 * depuis la lecture ci-dessus, aucun lien n'est inscrit ni envoyé (écart voulu avec le Rust). */
	const char *iv[4] = {ids, th, "30", email};
	r = mh_q(db,
		 "INSERT INTO password_resets (user_id, token_hash, expires_at)\n"
		 "         SELECT id, $2, now() + make_interval(mins => $3) FROM users\n"
		 "          WHERE id = $1 AND email = $4 AND NOT disabled FOR SHARE",
		 4, iv, nullptr);
	bool ok = mh_db_ok(r), inscrit = ok && strcmp(PQcmdTuples(r), "0") != 0;
	if (!ok)
		mh_db_error(c, r);
	PQclear(r);
	if (!ok) {
		mh_wipe(token, sizeof token);
		goto fin;
	}
	if (!inscrit) {
		mh_wipe(token, sizeof token);
		mh_info("mot de passe oublié : compte n° %s modifié pendant la demande, lien non envoyé", ids);
		goto reply;
	}
	mh_buf_putf(&body,
		    "Bonjour,\n\nUne réinitialisation du mot de passe du compte « %s » du Hub de RTK Community a été demandée depuis l'adresse %s.\n\n"
		    "Pour choisir un nouveau mot de passe, ouvrez ce lien dans les 30 minutes (il ne sert qu'une fois) :\n%s/#reinitialiser=%s\n\n"
		    "Toutes les sessions ouvertes du compte seront alors déconnectées.\n\n"
		    "Si vous n'avez rien demandé, ignorez ce message : votre mot de passe actuel reste valable. Plusieurs messages non demandés : quelqu'un essaie peut-être d'entrer, prévenez l'administrateur.\n",
		    username, ip, base, token);
	mh_wipe(token, sizeof token);
	if (!mh_buf_failed(&body)) {
		if (mh_mail_send(&c->app->cfg, email, "Hub de RTK Community : mot de passe oublié", body.data) == 0)
			mh_info("mot de passe oublié : lien envoyé pour le compte n° %s", ids);
		else
			mh_warn("mot de passe oublié : courriel non envoyé");
		mh_wipe(body.data, body.len);
	}
reply:
	mh_resp_json(c, 200, json_pack("{s:b, s:s}", "ok", 1, "message", FORGOT_MESSAGE));
fin:
	if (db)
		mh_db_release(c->app->db, db);
	free(base);
	free(username);
	free(email);
	mh_buf_free(&login);
	mh_buf_free(&kacc);
	mh_buf_free(&body);
	mh_fields_free(f, 1);
}

/* POST /api/v1/auth/reset {token, password} */
void mh_h_password_reset(mh_ctx *c)
{
	if (!mh_guard_tls_admin(c))
		return;
	mh_field f[2] = {{.name = "token", .type = MH_T_STR}, {.name = "password", .type = MH_T_STR}};
	if (mh_body(c, "Reset", f, 2) != 0)
		return;
	mh_db *db = nullptr;
	char ip[64], kip[96];
	mh_client_ip_text(c, ip);
	snprintf(kip, sizeof kip, "reset-ip:%s", ip);
	double now = mh_now_s();
	uint64_t wait = mh_lockout_locked(mh_resets(), kip, now);
	if (wait) {
		mh_api_error(c, MH_E_TOO_MANY, nullptr, nullptr, (long)wait);
		goto fin;
	}
	if (f[1].len < 10) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "10 caractères minimum", 0);
		goto fin;
	}
	db = mh_db_or_500(c);
	if (!db)
		goto fin;
	char th[65];
	if (mh_reset_token_hash(f[0].s, f[0].len, th) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "empreinte", 0);
		goto fin;
	}
	const char *v[1] = {th};
	PGresult *r = mh_q(db,
			   "UPDATE password_resets p SET used_at = now() FROM users u\n"
			   "          WHERE p.token_hash = $1 AND p.used_at IS NULL AND p.expires_at > now()\n"
			   "            AND u.id = p.user_id AND NOT u.disabled\n"
			   "         RETURNING p.user_id, u.username",
			   1, v, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto fin;
	}
	if (PQntuples(r) == 0) {
		PQclear(r);
		(void)mh_lockout_fail(mh_resets(), kip, now);
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "lien invalide, expiré ou déjà utilisé", 0);
		goto fin;
	}
	int64_t id = mh_db_i64(r, 0, 0);
	char *username = strdup(PQgetvalue(r, 0, 1));
	PQclear(r);
	if (!username) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto fin;
	}
	char ids[32];
	mh_i64s(id, ids);
	const char *uv[1] = {ids};
	r = mh_q(db, "UPDATE password_resets SET used_at = now() WHERE user_id = $1 AND used_at IS NULL",
		 1, uv, nullptr);
	bool ok = mh_db_ok(r);
	if (!ok)
		mh_db_error(c, r);
	PQclear(r);
	if (ok && mh_set_password(c, db, id, f[1].s, f[1].len) >= 0) {
		mh_buf k, cle, m;
		mh_buf_init(&k, 0);
		mh_buf_init(&cle, 0);
		mh_buf_init(&m, 0);
		mh_buf_puts(&k, "compte:");
		mh_trim_lower(username, strlen(username), &k); /* to_lowercase (sans trim : nom en base) */
		if (!mh_buf_failed(&k))
			mh_lockout_success(mh_logins(), k.data);
		char abr[MH_IP_TRONQUEE_MAX];
		mh_ip_tronquee(ip, strlen(ip), abr);
		mh_warn("compte n° %lld : mot de passe réinitialisé par courriel depuis %s, sessions déconnectées",
			(long long)id, abr);
		mh_buf_putf(&cle, "reinitialisation:%lld:%lld", (long long)id, (long long)time(nullptr));
		mh_buf_putf(&m,
			    "Mot de passe du compte n° %lld réinitialisé par le lien envoyé par courriel, depuis %s ; toutes ses sessions sont déconnectées. "
			    "Cause probable : mot de passe oublié. Que faire : si personne ne l'a demandé, la boîte aux lettres du compte est peut-être compromise ; réinitialisez sur la machine (hubctl reset-password) et changez le mot de passe du courriel.",
			    (long long)id, abr);
		if (!mh_buf_failed(&cle) && !mh_buf_failed(&m))
			mh_securite_alerte(c, db, cle.data, "warning", m.data);
		mh_resp_json(c, 200, json_pack("{s:b, s:s}", "ok", 1, "username", username));
		mh_buf_free(&k);
		mh_buf_free(&cle);
		mh_buf_free(&m);
	}
	free(username);
fin:
	if (db)
		mh_db_release(c->app->db, db);
	mh_fields_free(f, 2);
}
