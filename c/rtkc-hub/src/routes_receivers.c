/*
 * Firmwares des récepteurs (crates/hub/src/api/receivers.rs, contrat 18) : dépôt, liste et
 * retrait des fichiers, ordres de mise à jour par base, ce que la Station lit et rapporte, et
 * la fiche du récepteur d'une base. Jamais automatique : HUB_RECEIVER_FIRMWARE=on ouvre la
 * fonction ; les routes de la station passent par le tunnel (même garde que le contrat 17).
 */
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <openssl/crypto.h>

#include "chrono.h"
#include "disque_reserve.h"
#include "json.h"
#include "log.h"
#include "outils_routes.h"
#include "query.h"
#include "routes.h"
#include "routes_bases.h"
#include "routes_upd.h"
#include "sql_rust.h"
#include "station.h"
#include "text.h"
#include "updates.h"

#include "mh_common.h"

#define MAX_FIRMWARE_BYTES ((size_t)128 * 1024 * 1024)

static const char DISABLED[] =
	"firmware des récepteurs à distance fermé sur ce hub (HUB_RECEIVER_FIRMWARE=on pour l'ouvrir)";

static bool db_ok(mh_ctx *c, PGresult *r)
{
	if (mh_db_ok(r))
		return true;
	mh_db_error(c, r);
	PQclear(r);
	return false;
}

static bool require_enabled(mh_ctx *c)
{
	if (c->app->cfg.receiver_firmware)
		return true;
	mh_api_error(c, MH_E_DISABLED, nullptr, DISABLED, 0);
	return false;
}

/* token_ok : lettres, chiffres ASCII, « . », « _ », « - » ; 1 à max octets. */
static bool token_ok(const char *s, size_t n, size_t max)
{
	if (n == 0 || n > max)
		return false;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' || c == '_' ||
		      c == '-'))
			return false;
	}
	return true;
}

/* unicore_product : nom inscrit dans l'en-tête d'un paquet Unicore (A5 A4 A3 A2, nom à 0x9C). */
static bool unicore_product(const char *b, size_t n, char out[40])
{
	if (n < 0xC0 || memcmp(b, "\xA5\xA4\xA3\xA2", 4) != 0)
		return false;
	const char *name = b + 0x9C;
	const char *z = memchr(name, 0, 0xC0 - 0x9C);
	if (!z || z == name)
		return false;
	size_t l = (size_t)(z - name);
	for (size_t i = 0; i < l; i++) {
		unsigned char c = (unsigned char)name[i];
		if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')))
			return false;
	}
	memcpy(out, name, l);
	out[l] = '\0';
	return true;
}

static bool ends_with_ci(const char *s, size_t n, const char *suf)
{
	size_t m = strlen(suf);
	return n >= m && strncasecmp(s + n - m, suf, m) == 0;
}

/* check_upload : nullptr et le produit retenu, ou le message (dans msg). */
static bool check_upload(const char *brand, const char *product, size_t pl, const char *version, size_t vl,
			 const char *file, size_t fl, const char *body, size_t bl, char prod[48], mh_buf *msg)
{
	if (strcmp(brand, "septentrio") != 0 && strcmp(brand, "unicore") != 0) {
		mh_buf_puts(msg, "X-Brand : septentrio ou unicore (u-blox : firmware fermé, voir le contrat 18)");
		return false;
	}
	if (!token_ok(version, vl, 40)) {
		mh_buf_puts(msg, "X-Version : version attendue après installation (lettres, chiffres, . _ -)");
		return false;
	}
	if (!token_ok(file, fl, 120)) {
		mh_buf_puts(msg, "X-File-Name : nom du fichier (lettres, chiffres, . _ -)");
		return false;
	}
	if (bl == 0 || bl > MAX_FIRMWARE_BYTES) {
		mh_buf_puts(msg, "fichier vide ou de plus de 128 Mio");
		return false;
	}
	if (!strcmp(brand, "septentrio")) {
		if (!ends_with_ci(file, fl, ".suf")) {
			mh_buf_puts(msg, "Septentrio : fichier .suf attendu");
			return false;
		}
		if (!product) {
			mh_buf_puts(msg, "X-Product : modèle du récepteur Septentrio (ex. mosaic-X5)");
			return false;
		}
		if (!token_ok(product, pl, 40)) {
			mh_buf_puts(msg, "X-Product : lettres, chiffres, . _ -");
			return false;
		}
		memcpy(prod, product, pl);
		prod[pl] = '\0';
		return true;
	}
	if (!ends_with_ci(file, fl, ".pkg")) {
		mh_buf_puts(msg, "Unicore : fichier .pkg attendu");
		return false;
	}
	char p[40];
	if (!unicore_product(body, bl, p)) {
		mh_buf_puts(msg, "Unicore : en-tête de paquet absent (nombre magique, nom du produit)");
		return false;
	}
	if (product && !(pl == strlen(p) && strncasecmp(product, p, pl) == 0)) {
		mh_buf_putf(msg, "X-Product %.*s : le paquet est fait pour %s", (int)pl, product, p);
		return false;
	}
	/* version.find("Build") : chiffres après, sinon la version entière */
	const char *build = version;
	size_t bln = vl;
	for (size_t i = 0; i + 5 <= vl; i++)
		if (!memcmp(version + i, "Build", 5)) {
			build = version + i + 5;
			bln = vl - i - 5;
			break;
		}
	bool digits = bln > 0;
	for (size_t i = 0; digits && i < bln; i++)
		digits = build[i] >= '0' && build[i] <= '9';
	if (!digits) {
		mh_buf_puts(msg, "Unicore : X-Version « R4.10Build20739 » ou numéro de build");
		return false;
	}
	snprintf(prod, 48, "%s", p);
	return true;
}

/* POST /api/v1/receivers/firmwares/upload (admin) */
void mh_h_receivers_firmware_upload(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	bool locked = false;
	char *brand = nullptr, *version = nullptr, *file = nullptr, *notes = nullptr;
	json_t *m = nullptr;
	mh_buf msg, det, mj;
	mh_buf_init(&msg, 0);
	mh_buf_init(&det, 0);
	mh_buf_init(&mj, 0);
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	/* Le corps (dépôt volumineux) n'est lu qu'après le contrôle du compte, du rôle et de
	 * l'ouverture de la fonction, comme le Rust : rien n'est lu ni gardé pour un inconnu (H-02)
	 * ou un compte sans le rôle (P-10). */
	if (!mh_require(c, &u, MH_ROLE_ADMIN) || !require_enabled(c))
		goto done;
	if (mh_body_deferred(c))
		goto done;
	if (mh_step_up(c, db, &u) != 0)
		goto done;
	const char *p, *pp;
	size_t n, pn;
	mh_upd_header(c, "x-brand", &p, &n);
	brand = strndup(p, n);
	for (size_t i = 0; brand && i < n; i++)
		if (brand[i] >= 'A' && brand[i] <= 'Z')
			brand[i] = (char)(brand[i] + 32);
	mh_upd_header(c, "x-version", &p, &n);
	version = strndup(p, n);
	mh_upd_header(c, "x-file-name", &p, &n);
	file = strndup(p, n);
	mh_upd_header(c, "x-notes", &p, &n);
	notes = strndup(p, n < 8192 ? n : 8192);
	bool has_product = mh_upd_header(c, "x-product", &pp, &pn) && pn > 0;
	if (!brand || !version || !file || !notes) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	char product[48];
	if (!check_upload(brand, has_product ? pp : nullptr, pn, version, strlen(version), file, strlen(file), c->body,
			  c->body_len, product, &msg)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, mh_buf_failed(&msg) ? "dépôt" : msg.data, 0);
		goto done;
	}
	const char *v0[3] = {brand, product, version};
	PGresult *r = mh_q(db, SQL_FW_EXISTS, 3, v0, nullptr);
	if (!db_ok(c, r))
		goto done;
	bool exists = PQntuples(r) == 1 && mh_db_bool(r, 0, 0);
	PQclear(r);
	if (exists) {
		mh_api_error(c, MH_E_CONFLICT, nullptr, "ce firmware est déjà déposé pour ce produit", 0);
		goto done;
	}
	char sha[65], inst[64];
	mh_upd_sha256_hex(c->body, c->body_len, sha);
	if (mh_station_instance(c, db, inst) != 0) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	int64_t now_s;
	int32_t now_ns;
	mh_upd_now(&now_s, &now_ns);
	char at[64], pg_at[64];
	if (!mh_chrono_secs(now_s, now_ns, at) || !mh_chrono_pg(now_s, now_ns, pg_at)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "horloge", 0);
		goto done;
	}
	m = json_pack("{s:s, s:s, s:s, s:s, s:s, s:I, s:s, s:s, s:s}", "kind", "receiver_firmware", "brand", brand, "product",
		      product, "version", version, "file_name", file, "size", (json_int_t)c->body_len, "sha256", sha,
		      "published_at_utc", at, "hub_instance_id", inst);
	if (!m) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	pthread_mutex_lock(&mh_upd_rotation);
	locked = true;
	const char *dir = c->app->cfg.updates_dir;
	if (!mh_reserve_permet(dir, c->body_len)) {
		mh_api_error(c, MH_E_DISQUE, nullptr, nullptr, 0);
		goto done;
	}
	unsigned char seed[32], pub[32];
	char sig[100], e[600] = "";
	if (mh_upd_signing_key(dir, seed, pub) != 0) {
		snprintf(e, sizeof e, "dépôt : clé de signature illisible : %s/signing.key", dir);
	} else {
		char parent[1024], path[1100], tmp[1200];
		snprintf(parent, sizeof parent, "%s/receivers", dir);
		snprintf(path, sizeof path, "%s/%s", parent, sha);
		snprintf(tmp, sizeof tmp, "%s.part", path);
		int er = mh_upd_mkdirs(parent);
		if (!er)
			er = mh_upd_write_file(tmp, c->body, c->body_len);
		if (!er && rename(tmp, path) != 0)
			er = errno;
		if (er)
			snprintf(e, sizeof e, "dépôt : %s (os error %d)", strerror(er), er);
		else if (mh_upd_sign(seed, m, sig) != 0)
			snprintf(e, sizeof e, "dépôt : signature impossible");
	}
	OPENSSL_cleanse(seed, sizeof seed);
	if (e[0]) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, e, 0);
		goto done;
	}
	char sz[32], by[32];
	snprintf(sz, sizeof sz, "%zu", c->body_len);
	mh_i64s(u.id, by);
	if (mh_json_dump(m, &mj) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	const char *v1[11] = {brand, product, version, file, sz, sha, notes, mj.data, sig, pg_at, by};
	static const unsigned t1[11] = {MH_OID_TEXT, MH_OID_TEXT,  MH_OID_TEXT, MH_OID_TEXT,        MH_OID_INT8, MH_OID_TEXT,
					MH_OID_TEXT, MH_OID_JSONB, MH_OID_TEXT, MH_OID_TIMESTAMPTZ, MH_OID_INT8};
	r = mh_qt(db, SQL_FW_INSERT, 11, v1, nullptr, t1);
	if (!db_ok(c, r))
		goto done;
	int64_t id = mh_db_i64(r, 0, 0);
	PQclear(r);
	char target[256];
	snprintf(target, sizeof target, "%s/%s/%s", brand, product, version);
	json_t *d = json_pack("{s:I, s:I, s:s}", "firmware_id", (json_int_t)id, "size", (json_int_t)c->body_len, "sha256", sha);
	int dr = d ? mh_json_dump(d, &det) : -1;
	json_decref(d);
	if (dr != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	const char *v2[3] = {by, target, det.data};
	static const unsigned t2[3] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_JSONB};
	r = mh_qt(db, SQL_FW_LOG, 3, v2, nullptr, t2);
	if (!db_ok(c, r))
		goto done;
	PQclear(r);
	mh_resp_json(c, 200,
		     json_pack("{s:I, s:s, s:s, s:s, s:s, s:I, s:s, s:O, s:s}", "id", (json_int_t)id, "brand", brand, "product",
			       product, "version", version, "file_name", file, "size", (json_int_t)c->body_len, "sha256", sha,
			       "manifest", m, "signature", sig));
done:
	if (locked)
		pthread_mutex_unlock(&mh_upd_rotation);
	mh_user_free(&u);
out:
	json_decref(m);
	free(brand);
	free(version);
	free(file);
	free(notes);
	mh_buf_free(&msg);
	mh_buf_free(&det);
	mh_buf_free(&mj);
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/receivers/firmwares (opérateur) */
void mh_h_receivers_firmware_list(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (!mh_require(c, &u, MH_ROLE_OPERATOR))
		goto done;
	PGresult *r = mh_q(db, SQL_FW_LIST, 0, nullptr, nullptr);
	if (!db_ok(c, r))
		goto done;
	json_t *a = json_array();
	for (int i = 0; a && i < PQntuples(r); i++) {
#define T(n) mh_upd_text(r, i, mh_upd_col(r, n))
#define I(n) mh_upd_i64(r, i, mh_upd_col(r, n))
		json_t *x = json_pack("{s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o}", "id", I("id"), "brand",
				      T("brand"), "product", T("product"), "version", T("version"), "file_name", T("file_name"),
				      "size", I("size"), "sha256", T("sha256"), "notes", T("notes"), "uploaded_at",
				      mh_upd_ts(r, i, mh_upd_col(r, "uploaded_at")), "orders", I("orders"), "installed",
				      I("installed"));
#undef T
#undef I
		if (!x || json_array_append_new(a, x) != 0) {
			json_decref(a);
			a = nullptr;
		}
	}
	PQclear(r);
	if (a)
		mh_resp_json(c, 200, json_pack("{s:o, s:b}", "firmwares", a, "enabled", c->app->cfg.receiver_firmware));
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* Booléen d'une requête EXISTS à un paramètre (identifiant) : 0/1, ou -1 et l'erreur écrite. */
static int exists1(mh_ctx *c, PGresult *r)
{
	if (!db_ok(c, r))
		return -1;
	int b = PQntuples(r) == 1 && mh_db_bool(r, 0, 0);
	PQclear(r);
	return b;
}

/* DELETE /api/v1/receivers/firmwares/{id} (admin) */
void mh_h_receivers_firmware_delete(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	char *sha = nullptr;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	int64_t id;
	if (mh_path_id(c, "id", &id) != 0 || !mh_require(c, &u, MH_ROLE_ADMIN) || mh_step_up(c, db, &u) != 0)
		goto done;
	char ids[32], by[32];
	mh_i64s(id, ids);
	mh_i64s(u.id, by);
	const char *v[1] = {ids};
	static const unsigned t[1] = {MH_OID_INT8};
	int active = exists1(c, mh_qt(db, SQL_FW_DEL_ACTIVE, 1, v, nullptr, t));
	if (active < 0)
		goto done;
	if (active) {
		mh_api_error(c, MH_E_CONFLICT, nullptr,
			     "un ordre de mise à jour en cours vise ce firmware : l'annuler d'abord", 0);
		goto done;
	}
	int used = exists1(c, mh_qt(db, SQL_FW_DEL_USED, 1, v, nullptr, t));
	if (used < 0)
		goto done;
	PGresult *r = mh_qt(db, SQL_FW_DEL_SHA, 1, v, nullptr, t);
	if (!db_ok(c, r))
		goto done;
	if (PQntuples(r) != 1) {
		PQclear(r);
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	sha = strdup(PQgetvalue(r, 0, 0));
	PQclear(r);
	if (!sha) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	r = used ? mh_qt(db, SQL_FW_DEL_KEEP, 1, v, nullptr, t) : mh_qt(db, SQL_FW_DEL_DELETE, 1, v, nullptr, t);
	if (!db_ok(c, r))
		goto done;
	PQclear(r);
	const char *vs[1] = {sha};
	static const unsigned ts[1] = {MH_OID_TEXT};
	int still = exists1(c, mh_qt(db, SQL_FW_DEL_STILL, 1, vs, nullptr, ts));
	if (still < 0)
		goto done;
	if (!still) {
		char path[1100];
		snprintf(path, sizeof path, "%s/receivers/%s", c->app->cfg.updates_dir, sha);
		unlink(path);
	}
	mh_buf det;
	mh_buf_init(&det, 0);
	json_t *d = json_pack("{s:I, s:b}", "firmware_id", (json_int_t)id, "kept_record", used);
	int dr = d ? mh_json_dump(d, &det) : -1;
	json_decref(d);
	const char *v2[3] = {by, ids, det.data};
	static const unsigned t2[3] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_JSONB};
	r = dr == 0 ? mh_qt(db, SQL_FW_DEL_LOG, 3, v2, nullptr, t2) : nullptr;
	mh_buf_free(&det);
	if (!db_ok(c, r))
		goto done;
	PQclear(r);
	mh_resp_json(c, 200, json_pack("{s:b, s:b}", "deleted", 1, "kept_record", used));
done:
	mh_user_free(&u);
out:
	free(sha);
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ ordres */

#define STALL_MIN 30

/* order_json : état « expired » montré (fenêtre passée sans réponse), « stalled ». */
static json_t *order_json(const PGresult *r, int i, int64_t now_s, int32_t now_ns)
{
	int ks = mh_upd_col(r, "state"), kna = mh_upd_col(r, "not_after"), knb = mh_upd_col(r, "not_before"),
	    ksa = mh_upd_col(r, "served_at");
	const char *state = PQgetvalue(r, i, ks);
	int64_t na_s = 0, nb_s = 0, sa_s = 0;
	int32_t na_ns = 0, nb_ns = 0, sa_ns = 0;
	bool na_ok = mh_chrono_from_pg(PQgetvalue(r, i, kna), &na_s, &na_ns);
	bool nb_ok = mh_chrono_from_pg(PQgetvalue(r, i, knb), &nb_s, &nb_ns);
	bool has_sa = !PQgetisnull(r, i, ksa) && mh_chrono_from_pg(PQgetvalue(r, i, ksa), &sa_s, &sa_ns);
	const char *shown = state;
	if ((!strcmp(state, "planned") || !strcmp(state, "served")) && na_ok &&
	    (na_s < now_s || (na_s == now_s && na_ns < now_ns)))
		shown = "expired";
	bool stalled = false;
	if (!strcmp(shown, "served") && has_sa && nb_ok) {
		/* now - max(served_at, not_before) > 30 min */
		int64_t ms = sa_s, mn = sa_ns;
		if (nb_s > ms || (nb_s == ms && nb_ns > mn)) {
			ms = nb_s;
			mn = nb_ns;
		}
		int64_t ds = now_s - ms;
		int64_t dn = now_ns - mn;
		stalled = ds > STALL_MIN * 60 || (ds == STALL_MIN * 60 && dn > 0);
	}
#define T(n) mh_upd_text(r, i, mh_upd_col(r, n))
#define TS(n) mh_upd_ts(r, i, mh_upd_col(r, n))
	return json_pack("{s:o, s:o, s:o, s:o, s:o, s:o, s:s, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:b, s:o}", "id",
			 mh_upd_i64(r, i, mh_upd_col(r, "id")), "mountpoint", T("mountpoint"), "firmware_id",
			 mh_upd_i64(r, i, mh_upd_col(r, "firmware_id")), "brand", T("brand"), "product", T("product"),
			 "version", T("version"), "state", shown, "reason", T("reason"), "before_version",
			 T("before_version"), "after_version", T("after_version"), "not_before", TS("not_before"),
			 "not_after", TS("not_after"), "created_at", TS("created_at"), "served_at", TS("served_at"),
			 "stalled", stalled, "reported_at", TS("reported_at"));
#undef T
#undef TS
}

static json_t *orders_json(const PGresult *r)
{
	int64_t now_s;
	int32_t now_ns;
	mh_upd_now(&now_s, &now_ns);
	json_t *a = json_array();
	for (int i = 0; a && i < PQntuples(r); i++) {
		json_t *x = order_json(r, i, now_s, now_ns);
		if (!x || json_array_append_new(a, x) != 0) {
			json_decref(a);
			a = nullptr;
		}
	}
	return a;
}

/* GET /api/v1/receivers/updates (opérateur) ?mountpoint=…&limit=… */
void mh_h_receivers_order_list(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_qfield q[2] = {{.name = "mountpoint", .type = MH_Q_STR}, {.name = "limit", .type = MH_Q_I64}};
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_query(c, q, 2) != 0 || !mh_require(c, &u, MH_ROLE_OPERATOR))
		goto done;
	if (q[0].present && memchr(q[0].s, 0, q[0].len)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "octet nul", 0);
		goto done;
	}
	int64_t lim = q[1].present ? q[1].i : 100;
	lim = lim < 1 ? 1 : lim > 500 ? 500 : lim;
	char ls[32];
	mh_i64s(lim, ls);
	const char *v[2] = {q[0].present ? q[0].s : nullptr, ls};
	static const unsigned t[2] = {MH_OID_TEXT, MH_OID_INT8};
	PGresult *r = mh_qt(db, SQL_RO_LIST, 2, v, nullptr, t);
	if (!db_ok(c, r))
		goto done;
	json_t *a = orders_json(r);
	PQclear(r);
	if (a)
		mh_resp_json(c, 200, json_pack("{s:o}", "updates", a));
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
done:
	mh_user_free(&u);
out:
	mh_qfields_free(q, 2);
	mh_db_release(c->app->db, db);
}

static int cmp_str(const void *a, const void *b)
{
	const mh_buf *x = a, *y = b;
	size_t m = x->len < y->len ? x->len : y->len;
	int r = memcmp(x->data ? x->data : "", y->data ? y->data : "", m);
	return r ? r : (x->len > y->len) - (x->len < y->len);
}

/* POST /api/v1/receivers/updates (admin) : un ordre par base visée. */
void mh_h_receivers_order_create(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[4] = {{.name = "firmware_id", .type = MH_T_I64},
			 {.name = "mountpoints", .type = MH_T_STRVEC},
			 {.name = "not_before_utc", .type = MH_T_OPT_UTC, .dflt = true},
			 {.name = "window_min", .type = MH_T_OPT_I64, .dflt = true}};
	bool parsed = false, tx = false;
	mh_buf *mps = nullptr;
	size_t nmp = 0;
	char *brand = nullptr, *product = nullptr, *version = nullptr;
	json_t *ids = json_array();
	mh_buf det;
	mh_buf_init(&det, 0);
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_body(c, "NewOrder", f, 4) != 0)
		goto done;
	parsed = true;
	if (!mh_require(c, &u, MH_ROLE_ADMIN) || !require_enabled(c) || mh_step_up(c, db, &u) != 0)
		goto done;
	char fid[32], by[32];
	mh_i64s(f[0].i, fid);
	mh_i64s(u.id, by);
	const char *v0[1] = {fid};
	static const unsigned t0[1] = {MH_OID_INT8};
	PGresult *r = mh_qt(db, SQL_RO_FW, 1, v0, nullptr, t0);
	if (!db_ok(c, r))
		goto done;
	if (PQntuples(r) != 1) {
		PQclear(r);
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "firmware inconnu", 0);
		goto done;
	}
	bool removed = strstr(PQgetvalue(r, 0, 3), "[fichier retiré]") != nullptr;
	brand = strdup(PQgetvalue(r, 0, 0));
	product = strdup(PQgetvalue(r, 0, 1));
	version = strdup(PQgetvalue(r, 0, 2));
	PQclear(r);
	if (!brand || !product || !version || !ids) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	if (removed) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "le fichier de ce firmware a été retiré", 0);
		goto done;
	}
	/* trim, non vides, triées, dédoublonnées */
	mps = calloc(f[1].nsv ? f[1].nsv : 1, sizeof *mps);
	if (!mps) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	for (size_t k = 0; k < f[1].nsv; k++) {
		size_t a, l;
		mh_trim_unicode(f[1].sv[k], f[1].svl[k], &a, &l);
		if (!l)
			continue;
		mh_buf_init(&mps[nmp], 0);
		mh_buf_put(&mps[nmp], f[1].sv[k] + a, l);
		mh_buf_puts(&mps[nmp], "");
		nmp++;
	}
	if (nmp)
		qsort(mps, nmp, sizeof *mps, cmp_str);
	size_t m = 0;
	for (size_t k = 0; k < nmp; k++) {
		if (m && cmp_str(&mps[m - 1], &mps[k]) == 0) {
			mh_buf_free(&mps[k]);
			continue;
		}
		mps[m++] = mps[k];
	}
	nmp = m;
	if (nmp == 0 || nmp > 50) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "1 à 50 bases", 0);
		goto done;
	}
	int64_t win = f[3].present ? f[3].i : 120;
	win = win < 15 ? 15 : win > 7 * 24 * 60 ? 7 * 24 * 60 : win;
	int64_t nb_s, now_s;
	int32_t nb_ns, now_ns;
	mh_upd_now(&now_s, &now_ns);
	if (f[2].present) {
		nb_s = f[2].i;
		nb_ns = f[2].ns;
	} else {
		nb_s = now_s;
		nb_ns = now_ns;
	}
	mh_upd_now(&now_s, &now_ns);
	/* nb < now - 5 min || nb > now + 60 jours */
	int64_t lo_s = now_s - 300, hi_s = now_s + 60 * 86400;
	bool early = nb_s < lo_s || (nb_s == lo_s && nb_ns < now_ns);
	bool late = nb_s > hi_s || (nb_s == hi_s && nb_ns > now_ns);
	if (early || late) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "not_before_utc : entre maintenant et dans 60 jours", 0);
		goto done;
	}
	int64_t na_s = nb_s + win * 60;
	int32_t na_ns = nb_ns;
	char nb_pg[64], na_pg[64], nb_j[64], na_j[64], d1[32], d2[32];
	if (!mh_chrono_pg(nb_s, nb_ns, nb_pg) || !mh_chrono_pg(na_s, na_ns, na_pg) || !mh_chrono_ser(nb_s, nb_ns, nb_j) ||
	    !mh_chrono_ser(na_s, na_ns, na_j)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "date", 0);
		goto done;
	}
	mh_chrono_dm_hm(nb_s, nb_ns, true, d1);
	mh_chrono_dm_hm(na_s, na_ns, true, d2);
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "BEGIN refusé", 0);
		goto done;
	}
	tx = true;
	for (size_t k = 0; k < nmp; k++) {
		const char *mp = mps[k].data;
		if (memchr(mp, 0, mps[k].len)) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, "octet nul", 0);
			goto done;
		}
		const char *v1[1] = {mp};
		static const unsigned t1[1] = {MH_OID_TEXT};
		r = mh_qt(db, SQL_RO_KNOWN, 1, v1, nullptr, t1);
		if (!db_ok(c, r))
			goto done;
		bool known = PQntuples(r) == 1 && mh_db_bool(r, 0, 0);
		PQclear(r);
		if (!known) {
			char msg[600];
			snprintf(msg, sizeof msg, "base inconnue : %s", mp);
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr, msg, 0);
			goto done;
		}
		const char *v2[5] = {fid, mp, nb_pg, na_pg, by};
		static const unsigned t2[5] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TIMESTAMPTZ, MH_OID_TIMESTAMPTZ, MH_OID_INT8};
		r = mh_qt(db, SQL_RO_INSERT, 5, v2, nullptr, t2);
		if (!mh_db_ok(r)) {
			if (!strcmp(mh_db_state(r), "23505")) {
				char msg[600];
				snprintf(msg, sizeof msg, "%s : un ordre de mise à jour du récepteur est déjà en cours", mp);
				mh_api_error(c, MH_E_CONFLICT, nullptr, msg, 0);
			} else {
				mh_db_error(c, r);
			}
			PQclear(r);
			goto done;
		}
		int64_t oid = mh_db_i64(r, 0, 0);
		PQclear(r);
		mh_buf msg, data;
		mh_buf_init(&msg, 0);
		mh_buf_init(&data, 0);
		mh_buf_putf(&msg, "mise à jour du récepteur planifiée : %s %s entre %s et %s (UTC)", product, version, d1, d2);
		json_t *dj = json_pack("{s:I, s:s, s:s, s:s, s:s, s:s}", "receiver_update_id", (json_int_t)oid, "brand", brand,
				       "product", product, "version", version, "not_before_utc", nb_j, "not_after_utc", na_j);
		int dr = dj ? mh_json_dump(dj, &data) : -1;
		json_decref(dj);
		const char *v3[3] = {mp, msg.data, data.data};
		static const unsigned t3[3] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
		r = dr == 0 && !mh_buf_failed(&msg) ? mh_qt(db, SQL_RO_EVENT, 3, v3, nullptr, t3) : nullptr;
		mh_buf_free(&msg);
		mh_buf_free(&data);
		if (!db_ok(c, r))
			goto done;
		PQclear(r);
		if (json_array_append_new(ids, json_integer((json_int_t)oid)) != 0) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
			goto done;
		}
	}
	json_t *ml = json_array();
	for (size_t k = 0; ml && k < nmp; k++)
		if (json_array_append_new(ml, json_stringn(mps[k].data, mps[k].len)) != 0) {
			json_decref(ml);
			ml = nullptr;
		}
	char target[256];
	snprintf(target, sizeof target, "%s/%s/%s", brand, product, version);
	json_t *d = ml ? json_pack("{s:I, s:o, s:O, s:s, s:s}", "firmware_id", (json_int_t)f[0].i, "mountpoints", ml, "ids",
				   ids, "not_before_utc", nb_j, "not_after_utc", na_j)
		       : nullptr;
	int dr = d ? mh_json_dump(d, &det) : -1;
	json_decref(d);
	const char *v4[3] = {by, target, det.data};
	static const unsigned t4[3] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_JSONB};
	r = dr == 0 ? mh_qt(db, SQL_RO_LOG, 3, v4, nullptr, t4) : nullptr;
	if (!db_ok(c, r))
		goto done;
	PQclear(r);
	if (mh_db_commit(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "COMMIT refusé", 0);
		tx = false;
		goto done;
	}
	tx = false;
	mh_resp_json(c, 200, json_pack("{s:O, s:s, s:s}", "ids", ids, "not_before_utc", nb_j, "not_after_utc", na_j));
done:
	if (tx)
		mh_db_rollback(db);
	mh_user_free(&u);
out:
	if (parsed)
		mh_fields_free(f, 4);
	for (size_t k = 0; k < nmp; k++)
		mh_buf_free(&mps[k]);
	free(mps);
	free(brand);
	free(product);
	free(version);
	json_decref(ids);
	mh_buf_free(&det);
	mh_db_release(c->app->db, db);
}

/* POST /api/v1/receivers/updates/{id}/cancel (admin) : seulement avant que la Station commence. */
void mh_h_receivers_order_cancel(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	int64_t id;
	if (mh_path_id(c, "id", &id) != 0 || !mh_require(c, &u, MH_ROLE_ADMIN))
		goto done;
	char ids[32], by[32];
	mh_i64s(id, ids);
	mh_i64s(u.id, by);
	const char *v[1] = {ids};
	static const unsigned t[1] = {MH_OID_INT8};
	PGresult *r = mh_qt(db, SQL_RO_CANCEL, 1, v, nullptr, t);
	if (!db_ok(c, r))
		goto done;
	if (PQntuples(r) != 1) {
		PQclear(r);
		mh_api_error(c, MH_E_CONFLICT, nullptr, "ordre inconnu, terminé, ou déjà en cours d'exécution par la station",
			     0);
		goto done;
	}
	char *mp = strdup(PQgetvalue(r, 0, 0));
	PQclear(r);
	mh_buf data;
	mh_buf_init(&data, 0);
	json_t *dj = json_pack("{s:I, s:b}", "receiver_update_id", (json_int_t)id, "cancelled", 1);
	int dr = dj && mp ? mh_json_dump(dj, &data) : -1;
	json_decref(dj);
	const char *v1[2] = {mp, data.data};
	static const unsigned t1[2] = {MH_OID_TEXT, MH_OID_JSONB};
	r = dr == 0 ? mh_qt(db, SQL_RO_CANCEL_EVENT, 2, v1, nullptr, t1) : nullptr;
	mh_buf_free(&data);
	if (!db_ok(c, r)) {
		free(mp);
		goto done;
	}
	PQclear(r);
	dj = json_pack("{s:I}", "receiver_update_id", (json_int_t)id);
	dr = dj ? mh_json_dump(dj, &data) : -1;
	json_decref(dj);
	const char *v2[3] = {by, mp, data.data};
	static const unsigned t2[3] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_JSONB};
	r = dr == 0 ? mh_qt(db, SQL_RO_CANCEL_LOG, 3, v2, nullptr, t2) : nullptr;
	mh_buf_free(&data);
	free(mp);
	if (!db_ok(c, r))
		goto done;
	PQclear(r);
	mh_resp_json(c, 200, json_pack("{s:b}", "cancelled", 1));
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/bases/{mp}/receiver (opérateur, ou propriétaire de la base) */
void mh_h_receivers_base_receiver(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t mpl;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp || mh_bases_check_owner(c, db, &u, mp, mpl) != 0)
		goto done;
	if (memchr(mp, 0, mpl)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "octet nul", 0);
		goto done;
	}
	const char *v[1] = {mp};
	static const unsigned t[1] = {MH_OID_TEXT};
	PGresult *b = mh_qt(db, SQL_RO_BASE, 1, v, nullptr, t);
	if (!db_ok(c, b))
		goto done;
	if (PQntuples(b) != 1) {
		PQclear(b);
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	PGresult *o = mh_qt(db, SQL_RO_BASE_ORDERS, 1, v, nullptr, t);
	if (!db_ok(c, o)) {
		PQclear(b);
		goto done;
	}
	json_t *orders = orders_json(o);
	PQclear(o);
	json_t *tel = mh_upd_val(b, 0, 10), *tr;
	if (json_is_null(tel)) {
		tr = json_null();
	} else {
		/* t["receiver"] : null si absent ou si la télémétrie n'est pas un objet */
		json_t *x = json_is_object(tel) ? json_object_get(tel, "receiver") : nullptr;
		tr = x ? json_incref(x) : json_null();
	}
	json_decref(tel);
	json_t *station = json_pack("{s:o, s:o, s:o, s:o}", "edition", mh_upd_text(b, 0, 6), "arch", mh_upd_text(b, 0, 7),
				    "version", mh_upd_text(b, 0, 8), "source", mh_upd_text(b, 0, 9));
	json_t *res = orders && station
			      ? json_pack("{s:s%, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o}", "mountpoint", mp, mpl,
					  "rtcm_1033", mh_upd_val(b, 0, 0), "declared", mh_upd_val(b, 0, 1),
					  "declared_revision", mh_upd_i64(b, 0, 2), "declared_at", mh_upd_ts(b, 0, 3),
					  "telemetry_receiver", tr, "telemetry_at", mh_upd_ts(b, 0, 11), "advice",
					  mh_upd_val(b, 0, 4), "advice_at", mh_upd_ts(b, 0, 5), "station", station, "orders",
					  orders)
			      : nullptr;
	PQclear(b);
	if (res) {
		mh_resp_json(c, 200, res);
	} else {
		json_decref(orders);
		json_decref(station);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
	}
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ côté station */

static mh_db *open_station(mh_ctx *c, mh_station *s)
{
	memset(s, 0, sizeof *s);
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return nullptr;
	if (mh_station_auth(c, db, s) != 0) {
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	return db;
}

/* GET /api/v1/station/receiver-update : 204 ou l'ordre en cours de cette base. */
void mh_h_receivers_station_order(mh_ctx *c)
{
	mh_station s;
	mh_db *db = open_station(c, &s);
	if (!db)
		return;
	if (!mh_station_require(c, &s, "receiver:update") || !mh_station_require_vpn(c))
		goto out;
	if (!c->app->cfg.receiver_firmware) {
		mh_resp_text(c, 204, nullptr, "", 0);
		goto out;
	}
	const char *v[1] = {s.mountpoint};
	static const unsigned t[1] = {MH_OID_TEXT};
	PGresult *r = mh_qt(db, SQL_RO_ST_ORDER, 1, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		goto out;
	}
	if (PQntuples(r) == 0) {
		PQclear(r);
		mh_resp_text(c, 204, nullptr, "", 0);
		goto out;
	}
	int64_t id = mh_db_i64(r, 0, 0);
	if (!strcmp(PQgetvalue(r, 0, 1), "planned")) {
		char ids[32];
		mh_i64s(id, ids);
		const char *v1[1] = {ids};
		static const unsigned t1[1] = {MH_OID_INT8};
		PGresult *u = mh_qt(db, SQL_RO_ST_SERVED, 1, v1, nullptr, t1);
		if (!mh_db_ok(u)) {
			PQclear(r);
			mh_station_unavailable(c, u);
			goto out;
		}
		PQclear(u);
	}
	char url[96];
	snprintf(url, sizeof url, "/api/v1/station/receiver-update/%" PRId64 "/file", id);
	json_t *fw = json_pack("{s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:s, s:o, s:o}", "brand", mh_upd_text(r, 0, 4), "product",
			       mh_upd_text(r, 0, 5), "version", mh_upd_text(r, 0, 6), "file_name", mh_upd_text(r, 0, 7),
			       "size", mh_upd_i64(r, 0, 8), "sha256", mh_upd_text(r, 0, 9), "notes", mh_upd_text(r, 0, 10),
			       "url", url, "manifest", mh_upd_val(r, 0, 11), "signature", mh_upd_text(r, 0, 12));
	json_t *o = fw ? json_pack("{s:I, s:o, s:o, s:o, s:o, s:s}", "receiver_update_id", (json_int_t)id, "state",
				   mh_upd_text(r, 0, 1), "firmware", fw, "not_before_utc", mh_upd_ts(r, 0, 2), "not_after_utc",
				   mh_upd_ts(r, 0, 3), "time_scale", "UTC")
		       : nullptr;
	PQclear(r);
	mh_upd_sreply(c, 200, o);
out:
	mh_station_free(&s);
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/station/receiver-update/{id}/file */
void mh_h_receivers_station_file(mh_ctx *c)
{
	mh_station s;
	mh_db *db = open_station(c, &s);
	if (!db)
		return;
	int64_t id;
	if (mh_path_id(c, "id", &id) != 0 || !mh_station_require(c, &s, "receiver:update") || !mh_station_require_vpn(c))
		goto out;
	if (!c->app->cfg.receiver_firmware) {
		mh_station_error(c, 403, "feature_disabled", DISABLED, -1);
		goto out;
	}
	char ids[32];
	mh_i64s(id, ids);
	const char *v[2] = {ids, s.mountpoint};
	static const unsigned t[2] = {MH_OID_INT8, MH_OID_TEXT};
	PGresult *r = mh_qt(db, SQL_RO_ST_FILE, 2, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		goto out;
	}
	if (PQntuples(r) == 0) {
		PQclear(r);
		mh_station_error(c, 404, "not_found", "ordre inconnu ou terminé pour cette station", -1);
		goto out;
	}
	char path[1100];
	snprintf(path, sizeof path, "%s/receivers/%s", c->app->cfg.updates_dir, PQgetvalue(r, 0, 0));
	PQclear(r);
	mh_buf b;
	mh_buf_init(&b, 0);
	if (mh_upd_read_file(path, &b) != 0)
		mh_station_error(c, 404, "file_missing", "fichier absent du dépôt du hub", -1);
	else
		mh_upd_send_file(c, &b, nullptr);
	mh_buf_free(&b);
out:
	mh_station_free(&s);
	mh_db_release(c->app->db, db);
}

static void clip(const mh_field *f, size_t max, mh_buf *out)
{
	size_t cut = 0, chars = 0;
	while (cut < f->len && chars < max) {
		unsigned char ch = (unsigned char)f->s[cut];
		cut += ch < 0x80 ? 1 : ch < 0xe0 ? 2 : ch < 0xf0 ? 3 : 4;
		chars++;
	}
	mh_buf_put(out, f->s, cut);
	mh_buf_puts(out, "");
}

/* POST /api/v1/station/receiver-update/{id}/report */
void mh_h_receivers_station_report(mh_ctx *c)
{
	mh_station s;
	mh_db *db = open_station(c, &s);
	if (!db)
		return;
	mh_field f[4] = {{.name = "state", .type = MH_T_STR},
			 {.name = "reason", .type = MH_T_OPT_STR, .dflt = true},
			 {.name = "before_version", .type = MH_T_OPT_STR, .dflt = true},
			 {.name = "after_version", .type = MH_T_OPT_STR, .dflt = true}};
	bool parsed = false;
	mh_buf reason, before, after, msg, data;
	mh_buf_init(&reason, 0);
	mh_buf_init(&before, 0);
	mh_buf_init(&after, 0);
	mh_buf_init(&msg, 0);
	mh_buf_init(&data, 0);
	PGresult *e = nullptr;
	int64_t id;
	if (mh_path_id(c, "id", &id) != 0 || mh_body_axum(c, "StationReport", f, 4) != 0)
		goto out;
	parsed = true;
	if (!mh_station_require(c, &s, "receiver:update") || !mh_station_require_vpn(c))
		goto out;
	static const char *const REPORTED[5] = {"downloading", "running", "installed", "failed", "refused"};
	bool known = false;
	for (size_t k = 0; k < 5; k++)
		known = known || (strlen(REPORTED[k]) == f[0].len && !memcmp(REPORTED[k], f[0].s, f[0].len));
	if (!known) {
		mh_station_error(c, 422, "state", "state : downloading, running, installed, failed ou refused", -1);
		goto out;
	}
	const char *st = f[0].s;
	if (f[1].present)
		clip(&f[1], 500, &reason);
	if (f[2].present)
		clip(&f[2], 60, &before);
	if (f[3].present)
		clip(&f[3], 60, &after);
	char ids[32];
	mh_i64s(id, ids);
	const char *v[2] = {ids, s.mountpoint};
	static const unsigned t[2] = {MH_OID_INT8, MH_OID_TEXT};
	e = mh_qt(db, SQL_RO_REP_SELECT, 2, v, nullptr, t);
	if (!mh_db_ok(e)) {
		mh_station_unavailable(c, e);
		e = nullptr;
		goto out;
	}
	if (PQntuples(e) == 0) {
		mh_station_error(c, 404, "not_found", "ordre inconnu pour cette station", -1);
		goto out;
	}
	const char *cur = PQgetvalue(e, 0, 0);
	bool terminal = !strcmp(cur, "installed") || !strcmp(cur, "failed") || !strcmp(cur, "refused") ||
			!strcmp(cur, "cancelled");
	if (terminal) {
		if (!strcmp(cur, st)) {
			mh_upd_sreply(c, 200, json_pack("{s:s, s:b}", "state", cur, "replayed", 1));
		} else {
			char m[128];
			snprintf(m, sizeof m, "ordre déjà %s", cur);
			mh_station_error(c, 409, "state_final", m, -1);
		}
		goto out;
	}
	if ((reason.data && memchr(reason.data, 0, reason.len)) || (before.data && memchr(before.data, 0, before.len)) ||
	    (after.data && memchr(after.data, 0, after.len))) {
		mh_station_unavailable(c, nullptr);
		goto out;
	}
	const char *v1[5] = {ids, st, f[1].present ? reason.data : nullptr, f[2].present ? before.data : nullptr,
			     f[3].present ? after.data : nullptr};
	static const unsigned t1[5] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT};
	PGresult *r = mh_qt(db, SQL_RO_REP_UPDATE, 5, v1, nullptr, t1);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		goto out;
	}
	PQclear(r);
	const char *product = PQgetvalue(e, 0, 1), *version = PQgetvalue(e, 0, 2);
	char key[600];
	snprintf(key, sizeof key, "receiver:update:%s", s.mountpoint);
	if (!strcmp(st, "installed")) {
		mh_alert_resolve(db, key);
		mh_buf_putf(&msg, "récepteur mis à jour : %s %s", product, f[3].present ? after.data : version);
		json_t *dj = json_pack("{s:I, s:s, s:o}", "receiver_update_id", (json_int_t)id, "state", "installed",
				       "after_version", f[3].present ? json_string(after.data) : json_null());
		int dr = dj ? mh_json_dump(dj, &data) : -1;
		json_decref(dj);
		const char *v2[3] = {s.mountpoint, msg.data, data.data};
		static const unsigned t2[3] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
		/* erreur ignorée (let _ =) */
		if (dr == 0 && !mh_buf_failed(&msg))
			PQclear(mh_qt(db, SQL_RO_REP_EVENT, 3, v2, nullptr, t2));
	} else if (!strcmp(st, "failed") || !strcmp(st, "refused")) {
		mh_buf_putf(&msg, "mise à jour du récepteur %s vers %s : %s (%s)", product, version,
			    !strcmp(st, "failed") ? "échec" : "refusée par la station",
			    f[1].present ? reason.data : "sans détail");
		json_t *dj = json_pack("{s:I, s:s}", "receiver_update_id", (json_int_t)id, "state", st);
		int dr = dj ? mh_json_dump(dj, &data) : -1;
		json_decref(dj);
		if (dr == 0 && !mh_buf_failed(&msg))
			mh_alert_raise_data(db, key, "warning", "récepteurs", s.mountpoint, msg.data, data.data);
	}
	mh_upd_sreply(c, 200, json_pack("{s:s}", "state", st));
out:
	PQclear(e);
	if (parsed)
		mh_fields_free(f, 4);
	mh_buf_free(&reason);
	mh_buf_free(&before);
	mh_buf_free(&after);
	mh_buf_free(&msg);
	mh_buf_free(&data);
	mh_station_free(&s);
	mh_db_release(c->app->db, db);
}
