/*
 * Comptes : extraction du compte, sessions, alertes de sécurité, corps JSON (étape 1).
 * Rust : auth.rs, sessions.rs, securite.rs, alerts.rs, garde.rs (dev_admin), error.rs (Body).
 */
#include "comptes.h"
#include "json.h"

#include <arpa/inet.h>
#include <openssl/evp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wctype.h>

#include "garde.h"
#include "log.h"
#include "mail.h"
#include "text.h"

#include "sql_rust.h"

#include "mh_common.h"

/* ------------------------------------------------------------------ outils */

const mh_slice *mh_header_str(const mh_ctx *c, const char *name)
{
	const mh_slice *v = mh_http_get(c->req, name);
	if (!v)
		return nullptr;
	for (size_t i = 0; i < v->n; i++) {
		unsigned char ch = (unsigned char)v->p[i];
		if (!(ch == '\t' || (ch >= 0x20 && ch < 0x7f)))
			return nullptr;
	}
	return v;
}

void mh_client_ip_text(const mh_ctx *c, char out[64])
{
	unsigned char ip[16];
	size_t len;
	mh_client_ip(c->peer_bin, c->peer_len, c->req, &c->app->cfg.trusted_proxies, ip, &len);
	if (!inet_ntop(len == 4 ? AF_INET : AF_INET6, ip, out, 64))
		snprintf(out, 64, "inconnue");
}

bool mh_https(const mh_ctx *c)
{
	if (c->transport == MH_TRANSPORT_TLS)
		return true;
	const mh_slice *p = mh_header_str(c, "x-forwarded-proto");
	if (!p)
		return false;
	size_t a, n;
	mh_trim_unicode(p->p, p->n, &a, &n);
	mh_slice t = {p->p + a, n};
	return mh_slice_ieq(t, "https");
}

void mh_sha256_hex(const char *s, size_t n, char out[65])
{
	unsigned char h[32];
	unsigned int hl = 0;
	static const char x[] = "0123456789abcdef";
	if (EVP_Digest(s, n, h, &hl, EVP_sha256(), nullptr) != 1 || hl != 32) {
		memset(out, '0', 64); /* n'arrive pas ; empreinte qui ne correspond à rien */
		out[64] = '\0';
		return;
	}
	for (int i = 0; i < 32; i++) {
		out[2 * i] = x[h[i] >> 4];
		out[2 * i + 1] = x[h[i] & 15];
	}
	out[64] = '\0';
}

/* to_lowercase de Rust, approché par towlower (C.UTF-8) caractère par caractère : exact pour
 * l'ASCII et les alphabets latins ; écart possible pour les cas spéciaux d'Unicode (sigma final,
 * « İ »). Écart connu, voir docs/hub-c/suivi.md. */
void mh_trim_lower(const char *s, size_t n, mh_buf *out)
{
	size_t a, len;
	mh_trim_unicode(s, n, &a, &len);
	const unsigned char *p = (const unsigned char *)s + a;
	size_t i = 0;
	while (i < len) {
		unsigned char b = p[i];
		size_t w = b < 0x80 ? 1 : b < 0xe0 ? 2 : b < 0xf0 ? 3 : 4;
		if (w > len - i)
			w = len - i;
		uint32_t cp = b;
		if (w > 1) {
			cp = b & (0xffu >> (w + 1));
			for (size_t j = 1; j < w; j++)
				cp = (cp << 6) | (p[i + j] & 0x3fu);
		}
		uint32_t lo = cp < 0x80 ? ((cp >= 'A' && cp <= 'Z') ? cp + 32 : cp)
					: (uint32_t)towlower((wint_t)cp);
		char t[4];
		size_t k;
		if (lo < 0x80) {
			t[0] = (char)lo;
			k = 1;
		} else if (lo < 0x800) {
			t[0] = (char)(0xc0 | (lo >> 6));
			t[1] = (char)(0x80 | (lo & 0x3f));
			k = 2;
		} else if (lo < 0x10000) {
			t[0] = (char)(0xe0 | (lo >> 12));
			t[1] = (char)(0x80 | ((lo >> 6) & 0x3f));
			t[2] = (char)(0x80 | (lo & 0x3f));
			k = 3;
		} else {
			t[0] = (char)(0xf0 | (lo >> 18));
			t[1] = (char)(0x80 | ((lo >> 12) & 0x3f));
			t[2] = (char)(0x80 | ((lo >> 6) & 0x3f));
			t[3] = (char)(0x80 | (lo & 0x3f));
			k = 4;
		}
		mh_buf_put(out, t, k);
		i += w;
	}
}

void mh_db_error(mh_ctx *c, const PGresult *r)
{
	const char *st = mh_db_state(r);
	if (!strcmp(st, "23505"))
		mh_api_error(c, MH_E_CONFLICT, nullptr, "existe déjà", 0);
	else if (!strcmp(st, "23503"))
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
			     "référence inconnue (banc, base ou compte inexistant)", 0);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, r ? PQresultErrorMessage(r) : "base injoignable", 0);
}

/* ------------------------------------------------------------------ corps JSON */

static int body(mh_ctx *c, const char *sname, mh_field *f, size_t nf, bool deny)
{
	mh_buf err;
	mh_buf_init(&err, 0);
	const mh_slice *ct = mh_header_str(c, "content-type");
	int rc = 0;
	if (!ct || !mh_json_content_type(ct->p, ct->n)) {
		mh_buf_puts(&err, "Expected request with `Content-Type: application/json`");
		rc = -1;
	} else if ((deny ? mh_serde_struct_deny(c->body ? c->body : "", c->body_len, sname, f, nf, &err)
			 : mh_serde_struct(c->body, c->body_len, sname, f, nf, &err)) != 0) {
		rc = -1;
	}
	if (rc != 0) {
		mh_buf msg;
		mh_buf_init(&msg, 0);
		mh_buf_puts(&msg, "corps de requête invalide : ");
		mh_buf_put(&msg, err.data ? err.data : "", err.len);
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, mh_buf_failed(&msg) ? "corps de requête invalide" : msg.data, 0);
		mh_buf_free(&msg);
	}
	mh_buf_free(&err);
	return rc;
}

int mh_body(mh_ctx *c, const char *sname, mh_field *f, size_t nf)
{
	return body(c, sname, f, nf, false);
}

int mh_body_deny(mh_ctx *c, const char *sname, mh_field *f, size_t nf)
{
	return body(c, sname, f, nf, true);
}

/* axum::Json seul (sans Body<T> du hub) : rejet d'axum tel quel, en text/plain : 415 sans
 * Content-Type JSON, 400 pour un JSON illisible, 422 pour un JSON du mauvais type. */
int mh_body_axum(mh_ctx *c, const char *sname, mh_field *f, size_t nf)
{
	mh_buf err;
	mh_buf_init(&err, 0);
	const mh_slice *ct = mh_header_str(c, "content-type");
	int status = 0;
	if (!ct || !mh_json_content_type(ct->p, ct->n)) {
		mh_buf_puts(&err, "Expected request with `Content-Type: application/json`");
		status = 415;
	} else if (mh_serde_struct(c->body, c->body_len, sname, f, nf, &err) != 0) {
		static const char syn[] = "Failed to parse the request body as JSON";
		status = err.data && err.len >= sizeof syn - 1 && !memcmp(err.data, syn, sizeof syn - 1) ? 400 : 422;
	}
	if (status) {
		if (mh_buf_failed(&err))
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		else
			mh_resp_text(c, status, "text/plain; charset=utf-8", err.data ? err.data : "", err.len);
	}
	mh_buf_free(&err);
	return status ? -1 : 0;
}

int mh_body_value(mh_ctx *c, json_t **out)
{
	mh_buf err;
	mh_buf_init(&err, 0);
	const mh_slice *ct = mh_header_str(c, "content-type");
	int rc = 0;
	*out = nullptr;
	if (!ct || !mh_json_content_type(ct->p, ct->n)) {
		mh_buf_puts(&err, "Expected request with `Content-Type: application/json`");
		rc = -1;
	} else if (mh_serde_value(c->body, c->body_len, out, &err) != 0) {
		rc = -1;
	}
	if (rc != 0) {
		mh_buf msg;
		mh_buf_init(&msg, 0);
		mh_buf_puts(&msg, "corps de requête invalide : ");
		mh_buf_put(&msg, err.data ? err.data : "", err.len);
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, mh_buf_failed(&msg) ? "corps de requête invalide" : msg.data, 0);
		mh_buf_free(&msg);
	}
	mh_buf_free(&err);
	return rc;
}

/* ------------------------------------------------------------------ alertes */

/* alerts::notify_event : charge utile écrite comme serde_json, envoyée si < 7 900 octets. */
void mh_notify_event(mh_db *db, json_t *ev)
{
	mh_buf b;
	mh_buf_init(&b, 7900);
	if (ev && mh_json_dump(ev, &b) == 0 && b.len < 7900) {
		const char *nv[2] = {"hub_events", b.data};
		PGresult *n = mh_q(db, "SELECT pg_notify($1, $2)", 2, nv, nullptr);
		PQclear(n);
	}
	mh_buf_free(&b);
	json_decref(ev);
}

const mh_alertes_refusees *mh_alertes_refus;

/* Refusée par une base qui répond (53 : place, connexions ; 58 : entrée-sortie). Une erreur de la requête
 * elle-même n'est pas une alerte perdue. */
static void refus(mh_db *db, const PGresult *r, const char *key, const char *level, const char *source, const char *mp,
		  const char *message)
{
	const char *e = mh_db_state(r);
	if (mh_alertes_refus && (!strncmp(e, "53", 2) || !strncmp(e, "58", 2)))
		mh_alertes_refus->refusee(db, key, level, source, mp, message);
}

static char deja_dite(const char *key, const char *level)
{
	return mh_alertes_refus ? mh_alertes_refus->deja_dite(key, level) : 'n';
}

bool mh_alert_raise(mh_db *db, const char *key, const char *level, const char *source,
		    const char *message)
{
	return mh_alert_raise_mp(db, key, level, source, nullptr, message);
}

bool mh_alert_raise_mp(mh_db *db, const char *key, const char *level, const char *source,
		       const char *mountpoint, const char *message)
{
	return mh_alert_raise_data(db, key, level, source, mountpoint, message, nullptr);
}

/* Relève une alerte ouverte à un niveau plus bas ($4 : rang du nouveau niveau ; $5 : vrai si déjà envoyée
 * sans la base), à prévenir de nouveau sinon. Propre au
 * hub C : « acquittée » s'efface aussi. Qui a répondu à l'avertissement n'a pas vu l'alerte critique ; le Rust, lui,
 * la laissait « déjà vue » (docs/hub-c/alertes-escalade.md). */
#define SQL_RELEVER \
	"UPDATE alerts SET level = $2, message = $3, notified_at = CASE WHEN $5::boolean THEN now() END,\n" \
	"                  resolve_notified_at = NULL, owner_notified_at = NULL, acked_at = NULL, acked_by = NULL\n" \
	"          WHERE key = $1 AND resolved_at IS NULL AND CASE level WHEN 'critical' THEN 3 WHEN 'warning' THEN 2 ELSE 1 END < $4"

bool mh_alert_raise_data(mh_db *db, const char *key, const char *level, const char *source,
			 const char *mountpoint, const char *message, const char *data)
{
	/* Déjà envoyée pendant que la base la refusait : inscrite comme telle, jamais envoyée deux fois. Dite dans un
	 * message groupé : sa fin l'est aussi. */
	char d = deja_dite(key, level);
	const char *v[8] = {key, level, source, mountpoint, message, data, d == 's' || d == 'g' ? "t" : "f", d == 'g' ? "t" : "f"};
	PGresult *r = mh_q(db,
			   "INSERT INTO alerts (key, level, source, mountpoint, message, data, notified_at, resolve_notified_at)\n"
			   "         VALUES ($1, $2, $3, $4, $5, $6, CASE WHEN $7::boolean THEN now() END, CASE WHEN $8::boolean THEN now() END)\n"
			   "         ON CONFLICT (key) WHERE resolved_at IS NULL DO NOTHING",
			   8, v, nullptr);
	bool fresh = false, notify = false;
	if (!mh_db_ok(r)) {
		mh_error("enregistrement d'alerte impossible : %s", mh_db_state(r));
		refus(db, r, key, level, source, mountpoint, message);
		PQclear(r);
		return false;
	}
	if (!strcmp(PQcmdTuples(r), "1")) {
		fresh = notify = true;
		mh_warn("[alerte %s] %s %s : %s", level, source, mountpoint ? mountpoint : "-", message);
	} else {
		/* escalate : relève une alerte ouverte à un niveau plus bas. */
		const char *rank = !strcmp(level, "critical") ? "3" : !strcmp(level, "warning") ? "2" : "1";
		const char *e[5] = {key, level, message, rank, v[6]};
		PGresult *u = mh_q(db, SQL_RELEVER, 5, e, nullptr);
		notify = mh_db_ok(u) && strcmp(PQcmdTuples(u), "0") != 0;
		if (!mh_db_ok(u)) {
			refus(db, u, key, level, source, mountpoint, message);
			PQclear(u);
			PQclear(r);
			return false;
		}
		PQclear(u);
		if (d == 's' || d == 'g' || d == 'e') {
			/* Ouverte en base et dite sans elle (elle ne répondait plus), ou envoi à refaire. */
			const char *n[2] = {key, d == 'e' ? "f" : "t"};
			PQclear(mh_q(db,
				     "UPDATE alerts SET notified_at = CASE WHEN $2::boolean THEN COALESCE(notified_at, now()) END\n"
				     "          WHERE key = $1 AND resolved_at IS NULL",
				     2, n, nullptr));
		}
		if (notify)
			mh_warn("[alerte relevée à %s] %s %s : %s", level, source, mountpoint ? mountpoint : "-",
				message);
	}
	if (mh_alertes_refus)
		mh_alertes_refus->inscrite(key);
	PQclear(r);
	if (notify)
		mh_notify_event(db, json_pack("{s:s, s:s, s:s, s:s, s:o, s:s}", "type", "alert", "key", key,
					      "level", level, "source", source, "mountpoint",
					      mountpoint ? json_string(mountpoint) : json_null(), "message",
					      message));
	return fresh;
}

bool mh_alert_escalate(mh_db *db, const char *key, const char *level, const char *message)
{
	char d = deja_dite(key, level);
	const char *rank = !strcmp(level, "critical") ? "3" : !strcmp(level, "warning") ? "2" : "1";
	const char *v[5] = {key, level, message, rank, d == 's' || d == 'g' ? "t" : "f"};
	PGresult *r = mh_q(db, SQL_RELEVER, 5, v, nullptr);
	bool changed = mh_db_ok(r) && strcmp(PQcmdTuples(r), "0") != 0;
	if (!mh_db_ok(r))
		refus(db, r, key, level, "qc", nullptr, message);
	else if (changed && mh_alertes_refus)
		mh_alertes_refus->inscrite(key);
	PQclear(r);
	return changed;
}

bool mh_alert_resolve(mh_db *db, const char *key)
{
	const char *v[1] = {key};
	PGresult *r = mh_q(db,
			   "UPDATE alerts SET resolved_at = now() WHERE key = $1 AND resolved_at IS NULL RETURNING mountpoint",
			   1, v, nullptr);
	bool done = mh_db_ok(r) && PQntuples(r) >= 1;
	/* Ouverte en base : sa fin part par le chemin ordinaire. Jamais inscrite : elle part sans la base. Fin
	 * refusée par la base : l'appelant la redemande à son prochain tour. */
	if (mh_alertes_refus && mh_db_ok(r))
		(done ? mh_alertes_refus->inscrite : mh_alertes_refus->finie)(key);
	if (done) {
		mh_info("[alerte résolue] %s", key);
		mh_notify_event(db, json_pack("{s:s, s:s, s:o}", "type", "alert_resolved", "key", key,
					      "mountpoint",
					      PQgetisnull(r, 0, 0) ? json_null() : json_string(PQgetvalue(r, 0, 0))));
	}
	PQclear(r);
	return done;
}

void mh_securite_alerte(mh_ctx *c, mh_db *db, const char *cle, const char *level,
			const char *message)
{
	mh_securite_alerte_cfg(&c->app->cfg, db, cle, level, message);
}

void mh_securite_alerte_cfg(const mh_config *cfg, mh_db *db, const char *cle, const char *level,
			    const char *message)
{
	mh_buf key;
	mh_buf_init(&key, 0);
	mh_buf_putf(&key, "securite:%s", cle);
	if (mh_buf_failed(&key)) {
		mh_buf_free(&key);
		return;
	}
	bool dite = deja_dite(key.data, level) == 's';
	bool fresh = mh_alert_raise(db, key.data, level, "securite", message) && !dite;
	mh_buf_free(&key);
	if (fresh)
		mh_courriel_admins(cfg, db, "Hub de RTK Community : alerte de sécurité", message);
}

void mh_courriel_admins(const mh_config *cfg, mh_db *db, const char *sujet, const char *message)
{
	if (!cfg->smtp_url || !cfg->smtp_from)
		return;
	PGresult *r = mh_q(db, SQL_SECURITE_ADMIN_EMAILS, 0, nullptr, nullptr);
	for (int i = 0; mh_db_ok(r) && i < PQntuples(r); i++)
		if (mh_mail_send(cfg, PQgetvalue(r, i, 0), sujet, message) < 0)
			mh_warn("alerte non envoyée par courriel aux administrateurs");
	PQclear(r); /* erreur de lecture : aucun envoi (unwrap_or_default du Rust) */
}

void mh_securite_evenement(mh_ctx *c, mh_db *db, const char *quoi, const char *detail)
{
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	long long ms = (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
	mh_buf cle, m;
	mh_buf_init(&cle, 0);
	mh_buf_init(&m, 0);
	mh_buf_putf(&cle, "%s:%lld", quoi, ms);
	mh_buf_putf(&m,
		    "%s Cause probable : une action d'un administrateur. Que faire : si personne ne l'a faite, "
		    "traitez-la comme une intrusion : changez les mots de passe administrateur (hubctl reset-password), "
		    "annulez ce qui n'est pas de vous (versions et déploiements, pairs, comptes) et lisez docs/securite/audit-exterieur-2026-11.md § 5.4.",
		    detail);
	if (!mh_buf_failed(&cle) && !mh_buf_failed(&m))
		mh_securite_alerte(c, db, cle.data, "warning", m.data);
	mh_buf_free(&cle);
	mh_buf_free(&m);
}

/* ------------------------------------------------------------------ sessions */

bool mh_cookie_token(const mh_ctx *c, char out[129])
{
	const mh_http_head *h = c->req;
	size_t clen = strlen(MH_SESSION_COOKIE);
	for (size_t k = 0; k < h->nheaders; k++) {
		if (!mh_slice_ieq(h->headers[k].name, "cookie"))
			continue;
		mh_slice v = h->headers[k].value;
		bool vis = true;
		for (size_t i = 0; i < v.n; i++)
			if (!(v.p[i] == '\t' || ((unsigned char)v.p[i] >= 0x20 && (unsigned char)v.p[i] < 0x7f)))
				vis = false;
		if (!vis)
			continue;
		size_t i = 0;
		while (i <= v.n) {
			size_t j = i;
			while (j < v.n && v.p[j] != ';')
				j++;
			size_t a, n;
			mh_trim_unicode(v.p + i, j - i, &a, &n);
			const char *kv = v.p + i + a;
			const char *eq = memchr(kv, '=', n);
			if (eq && (size_t)(eq - kv) == clen && !memcmp(kv, MH_SESSION_COOKIE, clen)) {
				/* find : le PREMIER cookie de ce nom, même vide (puis filtré) */
				size_t va, vn;
				mh_trim_unicode(eq + 1, n - clen - 1, &va, &vn);
				if (vn == 0 || vn > 128)
					return false;
				memcpy(out, eq + 1 + va, vn);
				out[vn] = '\0';
				return true;
			}
			i = j + 1;
		}
	}
	return false;
}

void mh_set_cookie(mh_ctx *c, const char *token, bool https)
{
	char v[512];
	snprintf(v, sizeof v, "%s=%s; Path=/; Max-Age=%d; HttpOnly; SameSite=Strict%s",
		 MH_SESSION_COOKIE, token, 365 * 86400, https ? "; Secure" : "");
	mh_resp_header(&c->resp, "set-cookie", v);
}

void mh_clear_cookie(mh_ctx *c, bool https)
{
	char v[256];
	snprintf(v, sizeof v, "%s=; Path=/; Max-Age=0; HttpOnly; SameSite=Strict%s",
		 MH_SESSION_COOKIE, https ? "; Secure" : "");
	mh_resp_header(&c->resp, "set-cookie", v);
}

int mh_session_create(mh_db *db, int64_t user_id, const char *ip, const char *agent,
		      size_t agent_len, char token[49], char sid[17])
{
	char *id = sid;
	char uid[32], th[65];
	if (mh_random_token(id, 16) != 0 || mh_random_token(token, 48) != 0)
		return -1;
	snprintf(uid, sizeof uid, "%lld", (long long)user_id);
	mh_sha256_hex(token, 48, th);
	/* Appareil : caractères de contrôle Unicode (Cc) retirés, 200 caractères au plus. */
	mh_buf ag;
	mh_buf_init(&ag, 4096);
	size_t i = 0, chars = 0;
	const unsigned char *p = (const unsigned char *)agent;
	while (i < agent_len && chars < 200) {
		unsigned char b = p[i];
		size_t w = b < 0x80 ? 1 : b < 0xe0 ? 2 : b < 0xf0 ? 3 : 4;
		if (w > agent_len - i)
			w = agent_len - i;
		uint32_t cp = b;
		if (w > 1) {
			cp = b & (0xffu >> (w + 1));
			for (size_t j = 1; j < w; j++)
				cp = (cp << 6) | (p[i + j] & 0x3fu);
		}
		bool control = cp < 0x20 || (cp >= 0x7f && cp < 0xa0);
		if (!control) {
			mh_buf_put(&ag, p + i, w);
			chars++;
		}
		i += w;
	}
	const char *v[5] = {id, uid, th, ip, ag.data ? ag.data : ""};
	PGresult *r = mh_q(db,
			   "INSERT INTO user_sessions (id, user_id, token_hash, ip, user_agent) VALUES ($1, $2, $3, $4, $5)",
			   5, v, nullptr);
	int rc = (mh_db_ok(r) && !mh_buf_failed(&ag)) ? 0 : -1;
	PQclear(r);
	mh_buf_free(&ag);
	return rc;
}

long mh_session_revoke_token(mh_db *db, const char *token)
{
	char th[65];
	mh_sha256_hex(token, strlen(token), th);
	const char *v[1] = {th};
	PGresult *r = mh_q(db,
			   "UPDATE user_sessions SET revoked_at = now() WHERE token_hash = $1 AND revoked_at IS NULL",
			   1, v, nullptr);
	long n = mh_db_ok(r) ? atol(PQcmdTuples(r)) : -1;
	PQclear(r);
	return n;
}

long mh_session_revoke_sid(mh_db *db, const char *sid, int64_t user_id)
{
	char uid[32];
	snprintf(uid, sizeof uid, "%lld", (long long)user_id);
	const char *v[2] = {sid, uid};
	PGresult *r = mh_q(db,
			   "UPDATE user_sessions SET revoked_at = now() WHERE id = $1 AND user_id = $2 AND revoked_at IS NULL",
			   2, v, nullptr);
	long n = mh_db_ok(r) ? atol(PQcmdTuples(r)) : -1;
	PQclear(r);
	return n;
}

bool mh_bearer_claims(const mh_ctx *c, mh_claims *out)
{
	const mh_slice *h = mh_header_str(c, "authorization");
	const char *s = c->app->cfg.jwt_secret;
	if (!h || h->n < 7 || memcmp(h->p, "Bearer ", 7) != 0 || !s)
		return false;
	return mh_jwt_check(s, strlen(s), h->p + 7, h->n - 7, (uint64_t)time(nullptr), out);
}

long mh_session_revoke_all(mh_db *db, int64_t user_id)
{
	char uid[32];
	snprintf(uid, sizeof uid, "%lld", (long long)user_id);
	const char *v[1] = {uid};
	PGresult *r = mh_q(db,
			   "UPDATE user_sessions SET revoked_at = now() WHERE user_id = $1 AND revoked_at IS NULL",
			   1, v, nullptr);
	long n = mh_db_ok(r) ? atol(PQcmdTuples(r)) : -1;
	PQclear(r);
	return n;
}

/* sessions::lookup : 0 et `u` rempli, -1 sinon (Unauthorized). */
static int session_lookup(mh_db *db, const char *token, mh_user *u)
{
	char th[65];
	mh_sha256_hex(token, strlen(token), th);
	const char *v[3] = {th, "300", "365"};
	PGresult *r = mh_q(db,
			   "SELECT s.id, u.id, u.username, u.role,\n"
			   "                s.last_seen < now() - make_interval(secs => $2) AS stale\n"
			   "           FROM user_sessions s JOIN users u ON u.id = s.user_id\n"
			   "          WHERE s.token_hash = $1 AND s.revoked_at IS NULL AND NOT u.disabled\n"
			   "            AND u.kind = 'human' AND s.last_seen > now() - make_interval(days => $3)",
			   3, v, nullptr);
	int rc = -1;
	if (!mh_db_ok(r) || PQntuples(r) != 1)
		goto out;
	if (mh_db_bool(r, 0, 4)) {
		const char *sv[1] = {PQgetvalue(r, 0, 0)};
		PGresult *t = mh_q(db, "UPDATE user_sessions SET last_seen = now() WHERE id = $1", 1,
				   sv, nullptr);
		PQclear(t);
	}
	mh_role role = mh_role_parse(PQgetvalue(r, 0, 3), (size_t)PQgetlength(r, 0, 3));
	if (role == MH_ROLE_NONE)
		goto out;
	u->id = mh_db_i64(r, 0, 1);
	u->name_len = (size_t)PQgetlength(r, 0, 2);
	u->name = strndup(PQgetvalue(r, 0, 2), u->name_len);
	u->role = role;
	u->agent = false;
	rc = u->name ? 0 : -1;
out:
	PQclear(r);
	return rc;
}

/* ------------------------------------------------------------------ compte de la requête */

bool mh_peer_tunnel(const unsigned char *ip, size_t len)
{
	/* station::vpn_allowed(peer, vpn, "required"), sur l'adresse brute de la connexion */
	const char *subnet = getenv("WG_SUBNET");
	bool blank = true;
	for (const char *p = subnet; p && *p; p++)
		if (!(*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r'))
			blank = false;
	return mh_peer_vpn_allowed(ip, len, blank ? "10.88.0" : subnet);
}

bool mh_tls_admin_allowed(const mh_ctx *c)
{
	return strcmp(c->app->cfg.tls_admin, "vpn") != 0 || c->transport != MH_TRANSPORT_TLS ||
	       mh_peer_tunnel(c->peer_bin, c->peer_len);
}

static bool loopback(const unsigned char *ip, size_t len)
{
	static const unsigned char one[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
	return (len == 4 && ip[0] == 127) || (len == 16 && !memcmp(ip, one, 16));
}

/* AdminNets::allows : l'adresse est d'abord ramenée à l'IPv4 si elle est projetée (garde::canonical). */
static bool admin_allows(const mh_config *cfg, const unsigned char *ip_in, size_t len)
{
	unsigned char ip[16];
	memcpy(ip, ip_in, len);
	mh_ip_canonical(ip, &len);
	if (loopback(ip, len))
		return true;
	if (mh_netlist_contains(&cfg->admin_deny, ip, len))
		return false;
	return mh_netlist_contains(&cfg->admin_allow, ip, len);
}

/* garde::dev_admin */
static bool dev_admin(const mh_ctx *c)
{
	const mh_config *cfg = &c->app->cfg;
	static const char *relay[] = {"x-forwarded-for", "forwarded", "x-real-ip", "x-forwarded-host",
				      "x-forwarded-proto"};
	bool relayed = false;
	for (size_t k = 0; k < 5; k++)
		relayed = relayed || mh_http_get(c->req, relay[k]) != nullptr;
	/* let peer = canonical(peer?) */
	unsigned char peer[16];
	size_t peer_len = c->peer_len;
	memcpy(peer, c->peer_bin, peer_len);
	mh_ip_canonical(peer, &peer_len);
	if (!relayed)
		return admin_allows(cfg, peer, peer_len);
	if (!mh_netlist_contains(&cfg->trusted_proxies, peer, peer_len))
		return false;
	unsigned char ip[16];
	size_t len;
	mh_client_ip(peer, peer_len, c->req, &cfg->trusted_proxies, ip, &len);
	if (len == peer_len && !memcmp(ip, peer, len))
		return false;
	return admin_allows(cfg, ip, len);
}

static int hexv(char ch)
{
	if (ch >= '0' && ch <= '9')
		return ch - '0';
	if (ch >= 'a' && ch <= 'f')
		return ch - 'a' + 10;
	if (ch >= 'A' && ch <= 'F')
		return ch - 'A' + 10;
	return -1;
}

int mh_auth_user(mh_ctx *c, mh_db *db, mh_user *u)
{
	memset(u, 0, sizeof *u);
	const mh_config *cfg = &c->app->cfg;
	if (!mh_tls_admin_allowed(c)) {
		mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
		return -1;
	}
	if (cfg->auth_off) {
		if (!dev_admin(c)) {
			mh_api_error(c, MH_E_UNAUTHORIZED, nullptr, nullptr, 0);
			return -1;
		}
		u->id = 0;
		u->name = strdup("développement");
		u->name_len = u->name ? strlen(u->name) : 0;
		u->role = MH_ROLE_ADMIN;
		return u->name ? 0 : -1;
	}
	const mh_slice *header = mh_header_str(c, "authorization");
	if (!header) {
		char tok[129];
		if (mh_cookie_token(c, tok)) {
			int rc = session_lookup(db, tok, u);
			mh_wipe(tok, sizeof tok);
			if (rc != 0)
				mh_api_error(c, MH_E_UNAUTHORIZED, nullptr, nullptr, 0);
			return rc;
		}
	}
	mh_buf token;
	mh_buf_init(&token, 64 * 1024);
	int rc = -1;
	if (header && header->n >= 7 && !memcmp(header->p, "Bearer ", 7)) {
		mh_buf_put(&token, header->p + 7, header->n - 7);
	} else {
		/* ?token=… : premier paramètre « token= », décodé par urlencoding::decode
		 * (%XX seulement ; UTF-8 invalide → jeton vide). */
		mh_slice q = c->req->query;
		bool found = false;
		if (q.p) {
			size_t i = 0;
			while (i <= q.n && !found) {
				size_t j = i;
				while (j < q.n && q.p[j] != '&')
					j++;
				if (j - i >= 6 && !memcmp(q.p + i, "token=", 6)) {
					found = true;
					for (size_t k = i + 6; k < j; k++) {
						if (q.p[k] == '%' && k + 2 < j && hexv(q.p[k + 1]) >= 0 &&
						    hexv(q.p[k + 2]) >= 0) {
							mh_buf_putc(&token, (char)(hexv(q.p[k + 1]) * 16 +
										   hexv(q.p[k + 2])));
							k += 2;
						} else {
							mh_buf_putc(&token, q.p[k]);
						}
					}
					if (!mh_utf8_valid(token.data ? token.data : "", token.len))
						mh_buf_reset(&token);
				}
				i = j + 1;
			}
		}
		if (!found) {
			mh_api_error(c, MH_E_UNAUTHORIZED, nullptr, nullptr, 0);
			goto out;
		}
	}
	if (mh_buf_failed(&token)) {
		mh_api_error(c, MH_E_UNAUTHORIZED, nullptr, nullptr, 0);
		goto out;
	}
	const char *t = token.data ? token.data : "";
	if (token.len >= 4 && !memcmp(t, "ai1.", 4)) {
		if (!header) {
			mh_api_error(c, MH_E_UNAUTHORIZED, nullptr, nullptr, 0);
			goto out;
		}
		/* Comptes IA (api/agent.rs : check_scope, authenticate) */
		rc = mh_agent_auth(c, db, t, token.len, u);
		goto out;
	}
	mh_claims cl;
	if (!mh_jwt_check(cfg->jwt_secret, strlen(cfg->jwt_secret), t, token.len,
			  (uint64_t)time(nullptr), &cl)) {
		mh_api_error(c, MH_E_UNAUTHORIZED, nullptr, nullptr, 0);
		goto out;
	}
	mh_role role = cl.role;
	if (cl.has_gen || cl.sid[0]) {
		/* auth::session_current ; en plus (propre au hub C) : un jeton lié à une session
		 * (champ « sid ») ne vaut plus dès que cette session est révoquée (« Se déconnecter »,
		 * appareil fermé depuis « Mon compte »). */
		char sub[32];
		snprintf(sub, sizeof sub, "%lld", (long long)cl.sub);
		const char *v[2] = {sub, cl.sid};
		PGresult *r = mh_q(db,
				   "SELECT role, disabled, session_gen,\n"
				   "       ($2 = '' OR EXISTS (SELECT 1 FROM user_sessions s WHERE s.id = $2 AND s.user_id = users.id AND s.revoked_at IS NULL))\n"
				   "  FROM users WHERE id = $1",
				   2, v, nullptr);
		bool ok = mh_db_ok(r) && PQntuples(r) == 1 && !mh_db_bool(r, 0, 1) &&
			  (!cl.has_gen || mh_db_i64(r, 0, 2) == cl.gen) && mh_db_bool(r, 0, 3);
		if (ok)
			role = mh_role_parse(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0));
		PQclear(r);
		if (!ok || role == MH_ROLE_NONE) {
			mh_claims_free(&cl);
			mh_api_error(c, MH_E_UNAUTHORIZED, nullptr, nullptr, 0);
			goto out;
		}
	}
	u->id = cl.sub;
	snprintf(u->sid, sizeof u->sid, "%s", cl.sid);
	u->name = cl.name;
	u->name_len = cl.name_len;
	cl.name = nullptr;
	u->role = role;
	mh_claims_free(&cl);
	rc = 0;
out:
	if (token.data)
		mh_wipe(token.data, token.len);
	mh_buf_free(&token);
	return rc;
}

void mh_user_free(mh_user *u)
{
	free(u->name);
	u->name = nullptr;
}
