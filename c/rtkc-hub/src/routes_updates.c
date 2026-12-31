/*
 * Mises à jour des stations (crates/hub/src/api/updates.rs, contrat 17) : versions publiées
 * (dépôt du binaire, liste, manifeste signé, binaire, retrait), plans par lots (création, liste,
 * détail, annulation, reprise), effectif, changement de clé de publication, et côté station
 * (entrée planifiée, binaire avec reprise, rapport). Voir updates.c pour la signature et les lots.
 */
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <openssl/crypto.h>
#include <openssl/evp.h>

#include "chrono.h"
#include "disque_reserve.h"
#include "json.h"
#include "log.h"
#include "outils_routes.h"
#include "routes.h"
#include "routes_upd.h"
#include "publication.h"
#include "query.h"
#include "sql_rust.h"
#include "suivi_stations.h"
#include "station.h"
#include "text.h"
#include "updates.h"

#include "mh_common.h"

#define MAX_RELEASE_BYTES ((size_t)256 * 1024 * 1024)

/* ------------------------------------------------------------------ outils communs */

int mh_upd_col(const PGresult *r, const char *name)
{
	return PQfnumber(r, name);
}

json_t *mh_upd_text(const PGresult *r, int i, int k)
{
	if (k < 0 || PQgetisnull(r, i, k))
		return json_null();
	return json_stringn(PQgetvalue(r, i, k), (size_t)PQgetlength(r, i, k));
}

json_t *mh_upd_i64(const PGresult *r, int i, int k)
{
	if (k < 0 || PQgetisnull(r, i, k))
		return json_null();
	return json_integer((json_int_t)mh_db_i64(r, i, k));
}

json_t *mh_upd_f64(const PGresult *r, int i, int k)
{
	if (k < 0 || PQgetisnull(r, i, k))
		return json_null();
	return json_real(strtod(PQgetvalue(r, i, k), nullptr));
}

json_t *mh_upd_ts(const PGresult *r, int i, int k)
{
	char t[64];
	if (k < 0 || PQgetisnull(r, i, k) || mh_pg_ts_rfc3339(PQgetvalue(r, i, k), true, t) != 0)
		return json_null();
	return json_string(t);
}

json_t *mh_upd_val(const PGresult *r, int i, int k)
{
	if (k < 0 || PQgetisnull(r, i, k))
		return json_null();
	json_t *v = mh_json_parse_serde(PQgetvalue(r, i, k), (size_t)PQgetlength(r, i, k));
	return v ? v : json_null();
}

void mh_upd_sreply(mh_ctx *c, int status, json_t *v)
{
	char rid[27];
	if (mh_random_token(rid, 26) != 0)
		memcpy(rid, "00000000000000000000000000", 27);
	mh_resp_json(c, status, v);
	if (c->resp.status == status)
		mh_resp_header(&c->resp, "x-request-id", rid);
}

void mh_upd_sha256_hex(const char *b, size_t n, char out[65])
{
	unsigned char d[32];
	unsigned int dl = 32;
	if (EVP_Digest(n ? b : "", n, d, &dl, EVP_sha256(), nullptr) != 1)
		memset(d, 0, sizeof d);
	for (size_t i = 0; i < 32; i++)
		snprintf(out + 2 * i, 3, "%02x", d[i]);
}

bool mh_upd_header(const mh_ctx *c, const char *name, const char **p, size_t *n)
{
	const mh_slice *v = mh_header_str(c, name);
	if (!v) {
		*p = "";
		*n = 0;
		return false;
	}
	*p = v->p;
	*n = v->n;
	while (*n && (**p == ' ' || **p == '\t')) {
		(*p)++;
		(*n)--;
	}
	while (*n && ((*p)[*n - 1] == ' ' || (*p)[*n - 1] == '\t'))
		(*n)--;
	return true;
}

int mh_upd_mkdirs(const char *path)
{
	char d[1024];
	if (snprintf(d, sizeof d, "%s", path) >= (int)sizeof d)
		return ENAMETOOLONG;
	for (char *q = d + 1; *q; q++)
		if (*q == '/') {
			*q = '\0';
			if (mkdir(d, 0777) != 0 && errno != EEXIST)
				return errno;
			*q = '/';
		}
	if (mkdir(d, 0777) != 0 && errno != EEXIST)
		return errno;
	struct stat st;
	if (stat(d, &st) != 0)
		return errno;
	return S_ISDIR(st.st_mode) ? 0 : EEXIST;
}

int mh_upd_write_file(const char *path, const char *b, size_t n)
{
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666);
	if (fd < 0)
		return errno;
	size_t w = 0;
	int e = 0;
	while (w < n) {
		ssize_t k = write(fd, b + w, n - w);
		if (k < 0 && errno == EINTR)
			continue;
		if (k <= 0) {
			e = k < 0 ? errno : EIO;
			break;
		}
		w += (size_t)k;
	}
	/* Le fichier est annoncé aux Stations dès le retour : il doit être sur le disque. */
	if (!e && fsync(fd) != 0)
		e = errno;
	if (close(fd) != 0 && !e)
		e = errno;
	return e;
}

int mh_upd_read_file(const char *path, mh_buf *out)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -1;
	struct stat st;
	if (fstat(fd, &st) != 0 || S_ISDIR(st.st_mode)) {
		close(fd);
		return -1;
	}
	/* Fichier du dépôt du hub (version de la Station, firmware) : lu en entier quelle que soit sa
	 * taille, comme tokio::fs::read. Le plafond par défaut d'un tampon (16 Mio) faisait répondre
	 * « binaire absent » pour une version plus grosse, pourtant acceptée au dépôt (256 Mio). */
	if (st.st_size > 0 && (uintmax_t)st.st_size <= (uintmax_t)MH_RESP_BODY_MAX && (size_t)st.st_size > out->max)
		out->max = (size_t)st.st_size;
	char tmp[65536];
	for (;;) {
		ssize_t k = read(fd, tmp, sizeof tmp);
		if (k < 0 && errno == EINTR)
			continue;
		if (k < 0) {
			close(fd);
			return -1;
		}
		if (k == 0)
			break;
		mh_buf_put(out, tmp, (size_t)k);
	}
	close(fd);
	return mh_buf_failed(out) ? -1 : 0;
}

void mh_upd_send_file(mh_ctx *c, const mh_buf *bytes, const char *etag)
{
	/* Reprise : « Range: bytes=start- » (une seule plage, du début demandé à la fin). */
	size_t total = bytes->len, start = 0;
	bool part = false;
	const mh_slice *rg = mh_header_str(c, "range");
	if (rg && rg->n >= 6 && !memcmp(rg->p, "bytes=", 6)) {
		size_t i = 6, e = 6;
		while (e < rg->n && rg->p[e] != '-')
			e++;
		/* usize::from_str : chiffres, « + » de tête permis, pas de blanc */
		size_t j = i;
		if (j < e && rg->p[j] == '+')
			j++;
		bool ok = j < e;
		size_t v = 0;
		for (size_t k = j; ok && k < e; k++) {
			if (rg->p[k] < '0' || rg->p[k] > '9' || ckd_mul(&v, v, (size_t)10) ||
			    ckd_add(&v, v, (size_t)(rg->p[k] - '0')))
				ok = false;
		}
		if (ok && v < total && v > 0) {
			start = v;
			part = true;
		}
	}
	mh_resp_text(c, part ? 206 : 200, "application/octet-stream", bytes->data ? bytes->data + start : "",
		     total - start);
	mh_resp_header(&c->resp, "accept-ranges", "bytes");
	if (etag)
		mh_resp_header(&c->resp, "etag", etag);
	if (part) {
		char cr[96];
		snprintf(cr, sizeof cr, "bytes %zu-%zu/%zu", start, total - 1, total);
		mh_resp_header(&c->resp, "content-range", cr);
	}
}

void mh_upd_now(int64_t *s, int32_t *ns)
{
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	*s = (int64_t)ts.tv_sec;
	*ns = (int32_t)ts.tv_nsec;
}

/* io::Error de Rust : « <strerror> (os error N) ». */
static void io_err(char *out, size_t cap, const char *prefix, int e)
{
	snprintf(out, cap, "%s%s (os error %d)", prefix, strerror(e), e);
}

static void release_path(const char *dir, const char *ed, const char *ver, const char *arch, char out[1024])
{
	snprintf(out, 1024, "%s/%s/%s/%s/rtkc-station", dir, ed, ver, arch);
}

/* release_file_name : caractères hors de [A-Za-z0-9._-] remplacés par « _ » (un par caractère). */
static void clean(const char *s, mh_buf *out)
{
	size_t n = strlen(s);
	for (size_t i = 0; i < n;) {
		unsigned char ch = (unsigned char)s[i];
		size_t l = ch < 0x80 ? 1 : ch < 0xe0 ? 2 : ch < 0xf0 ? 3 : 4;
		if (ch < 0x80 && ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
				  ch == '.' || ch == '_' || ch == '-'))
			mh_buf_putc(out, (char)ch);
		else
			mh_buf_putc(out, '_');
		i += l;
	}
}

static void release_file_name(const char *ed, const char *ver, const char *arch, mh_buf *out)
{
	mh_buf_puts(out, "rtkc-station-");
	clean(ed, out);
	mh_buf_putc(out, '-');
	clean(ver, out);
	mh_buf_putc(out, '-');
	clean(arch, out);
}

static void attachment(mh_ctx *c, const char *body, size_t n, const char *ctype, const char *name)
{
	mh_resp_text(c, 200, ctype, body, n);
	char cd[512];
	if (snprintf(cd, sizeof cd, "attachment; filename=\"%s\"", name) < (int)sizeof cd)
		mh_resp_header(&c->resp, "content-disposition", cd);
	mh_resp_header(&c->resp, "cache-control", "no-store");
}

static bool db_ok(mh_ctx *c, PGresult *r)
{
	if (mh_db_ok(r))
		return true;
	mh_db_error(c, r);
	PQclear(r);
	return false;
}

/* ------------------------------------------------------------------ versions */

static const char *const EDITIONS[2] = {"station", "master"};
static const char *const ARCHS[5] = {"aarch64-musl", "armv7-musl", "x86_64-musl", "aarch64-gnu", "x86_64-gnu"};

static bool in_list(const char *s, size_t n, const char *const *l, size_t nl)
{
	for (size_t i = 0; i < nl; i++)
		if (strlen(l[i]) == n && !memcmp(l[i], s, n))
			return true;
	return false;
}

/* POST /api/v1/updates/releases/upload (admin) : en-têtes X-Version, X-Edition, X-Arch, X-Notes. */
void mh_h_updates_release_create(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	bool locked = false;
	char *version = nullptr, *edition = nullptr, *arch = nullptr, *notes = nullptr;
	json_t *manifest = nullptr;
	mh_buf det;
	mh_buf_init(&det, 0);
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	/* Le corps (dépôt volumineux) n'est lu qu'après le contrôle du compte et du rôle, comme le
	 * Rust : rien n'est lu ni gardé pour un inconnu (H-02) ou un compte sans le rôle (P-10). */
	if (!mh_require(c, &u, MH_ROLE_ADMIN))
		goto done;
	if (mh_body_deferred(c))
		goto done;
	if (mh_step_up(c, db, &u) != 0)
		goto done;
	const char *p;
	size_t n;
	mh_upd_header(c, "x-version", &p, &n);
	version = strndup(p, n);
	if (!mh_upd_header(c, "x-edition", &p, &n)) {
		p = "station";
		n = 7;
	}
	edition = strndup(p, n);
	mh_upd_header(c, "x-arch", &p, &n);
	arch = strndup(p, n);
	mh_upd_header(c, "x-notes", &p, &n);
	notes = strndup(p, n < 8192 ? n : 8192); /* ASCII : 8 192 caractères */
	if (!version || !edition || !arch || !notes) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	if (!mh_upd_version_ok(version, strlen(version))) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "X-Version : X.Y.Z[-suffixe]", 0);
		goto done;
	}
	if (!in_list(edition, strlen(edition), EDITIONS, 2)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "X-Edition : station ou master", 0);
		goto done;
	}
	if (!in_list(arch, strlen(arch), ARCHS, 5)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
			     "X-Arch : aarch64-musl, armv7-musl, x86_64-musl, aarch64-gnu, x86_64-gnu", 0);
		goto done;
	}
	if (c->body_len == 0 || c->body_len > MAX_RELEASE_BYTES) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "binaire vide ou de plus de 268435456 octets", 0);
		goto done;
	}
	if (c->body_len < 4 || memcmp(c->body, "\x7f" "ELF", 4) != 0) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "le corps n'est pas un exécutable ELF", 0);
		goto done;
	}
	pthread_mutex_lock(&mh_upd_rotation);
	locked = true;
	const char *v0[3] = {version, edition, arch};
	PGresult *r = mh_q(db, SQL_UPD_REL_EXISTS, 3, v0, nullptr);
	if (!db_ok(c, r))
		goto done;
	bool exists = PQntuples(r) == 1 && mh_db_bool(r, 0, 0);
	PQclear(r);
	if (exists) {
		mh_api_error(c, MH_E_CONFLICT, nullptr,
			     "cette version est déjà publiée pour cette édition et cette architecture", 0);
		goto done;
	}
	char sha[65];
	mh_upd_sha256_hex(c->body, c->body_len, sha);
	const char *dir = c->app->cfg.updates_dir;
	char path[1024], inst[64];
	release_path(dir, edition, version, arch, path);
	if (mh_station_instance(c, db, inst) != 0) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	int64_t now_s;
	int32_t now_ns;
	mh_upd_now(&now_s, &now_ns);
	char pub_at[64];
	if (!mh_chrono_secs(now_s, now_ns, pub_at)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "horloge", 0);
		goto done;
	}
	manifest = json_pack("{s:s, s:s, s:s, s:I, s:s, s:s, s:s}", "edition", edition, "arch", arch, "version", version,
			     "size", (json_int_t)c->body_len, "sha256", sha, "published_at_utc", pub_at, "hub_instance_id",
			     inst);
	unsigned char seed[32], pub[32];
	char sig[100], pubs[64], m[600];
	m[0] = '\0';
	if (!manifest) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	if (!mh_publication_attach(c, manifest)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "signature officielle du projet absente, invalide ou destinée à un autre programme", 0);
		goto done;
	}
	if (!mh_reserve_permet(path, c->body_len)) {
		mh_api_error(c, MH_E_DISQUE, nullptr, nullptr, 0);
		goto done;
	}
	if (mh_upd_signing_key(dir, seed, pub) != 0) {
		snprintf(m, sizeof m, "publication : clé de signature illisible : %s/signing.key", dir);
	} else {
		char parent[1024], tmp[1100];
		snprintf(parent, sizeof parent, "%s/%s/%s/%s", dir, edition, version, arch);
		snprintf(tmp, sizeof tmp, "%s.part", path);
		int e = mh_upd_mkdirs(parent);
		if (!e)
			e = mh_upd_write_file(tmp, c->body, c->body_len);
		if (!e && rename(tmp, path) != 0)
			e = errno;
		if (e)
			io_err(m, sizeof m, "publication : ", e);
		else if (mh_upd_sign(seed, manifest, sig) != 0)
			snprintf(m, sizeof m, "publication : signature impossible");
	}
	OPENSSL_cleanse(seed, sizeof seed);
	if (m[0]) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, m, 0);
		goto done;
	}
	mh_upd_key_string(pub, pubs);
	mh_buf mj;
	mh_buf_init(&mj, 0);
	char sz[32], by[32], pg_at[64];
	snprintf(sz, sizeof sz, "%zu", c->body_len);
	mh_i64s(u.id, by);
	if (mh_json_dump(manifest, &mj) != 0 || !mh_chrono_pg(now_s, now_ns, pg_at)) {
		mh_buf_free(&mj);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	const char *v1[10] = {version, edition, arch, sz, sha, notes, mj.data, sig, pg_at, by};
	static const unsigned t1[10] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT,  MH_OID_INT8, MH_OID_TEXT,
					MH_OID_TEXT, MH_OID_JSONB, MH_OID_TEXT, 1184u,       MH_OID_INT8};
	r = mh_qt(db, SQL_UPD_REL_INSERT, 10, v1, nullptr, t1);
	mh_buf_free(&mj);
	if (!db_ok(c, r))
		goto done;
	int64_t id = mh_db_i64(r, 0, 0);
	PQclear(r);
	char ids[32], target[256];
	mh_i64s(id, ids);
	snprintf(target, sizeof target, "%s/%s/%s", edition, version, arch);
	json_t *d = json_pack("{s:I, s:I, s:s}", "release_id", (json_int_t)id, "size", (json_int_t)c->body_len, "sha256", sha);
	if (!d || mh_json_dump(d, &det) != 0) {
		json_decref(d);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	json_decref(d);
	const char *v2[3] = {by, target, det.data};
	static const unsigned t2[3] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_JSONB};
	r = mh_qt(db, SQL_UPD_REL_LOG, 3, v2, nullptr, t2);
	if (!db_ok(c, r))
		goto done;
	PQclear(r);
	mh_buf ev;
	mh_buf_init(&ev, 0);
	mh_buf_putf(&ev,
		    "Version de Station publiée : %s %s (%s), par « %.*s ». Elle peut être déployée sur les stations.",
		    edition, version, arch, (int)u.name_len, u.name ? u.name : "");
	if (!mh_buf_failed(&ev))
		mh_securite_evenement(c, db, "version-station", ev.data);
	mh_buf_free(&ev);
	json_t *o = json_pack("{s:I, s:s, s:s, s:s, s:I, s:s, s:O, s:s, s:s}", "id", (json_int_t)id, "version", version,
			      "edition", edition, "arch", arch, "size", (json_int_t)c->body_len, "sha256", sha, "manifest",
			      manifest, "signature", sig, "signing_key", pubs);
	mh_resp_json(c, 200, o);
done:
	if (locked)
		pthread_mutex_unlock(&mh_upd_rotation);
	mh_user_free(&u);
out:
	json_decref(manifest);
	free(version);
	free(edition);
	free(arch);
	free(notes);
	mh_buf_free(&det);
	mh_db_release(c->app->db, db);
}

static json_t *release_json(const PGresult *r, int i)
{
	int rc = mh_upd_col(r, "rollouts");
	return json_pack("{s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o}", "id", mh_upd_i64(r, i, mh_upd_col(r, "id")),
			 "version", mh_upd_text(r, i, mh_upd_col(r, "version")), "edition",
			 mh_upd_text(r, i, mh_upd_col(r, "edition")), "arch", mh_upd_text(r, i, mh_upd_col(r, "arch")),
			 "size", mh_upd_i64(r, i, mh_upd_col(r, "size")), "sha256",
			 mh_upd_text(r, i, mh_upd_col(r, "sha256")), "notes", mh_upd_text(r, i, mh_upd_col(r, "notes")),
			 "published_at", mh_upd_ts(r, i, mh_upd_col(r, "published_at")), "rollouts",
			 rc >= 0 && !PQgetisnull(r, i, rc) ? json_integer((json_int_t)mh_db_i64(r, i, rc)) : json_integer(0));
}

/* Le contrôle avant envoi et le plan lisent exactement les mêmes candidates. */
#define CANDIDATES 	"SELECT b.mountpoint,v.edition,v.arch,v.version,b.network FROM bases b" \
	" LEFT JOIN station_versions v ON v.mountpoint=b.mountpoint" \
	" WHERE b.origin='local' AND b.state IN ('active','degraded')" \
	" AND ($1 OR b.mountpoint=ANY($2) OR ($3::text IS NOT NULL AND b.network=$3))" \
	" ORDER BY b.mountpoint"

static bool possible(PGresult *r, int i, const char *version, const char *arch, json_t *detail)
{
	return mh_publication_possible(PQgetvalue(r, i, 0), PQgetvalue(r, i, 1), PQgetvalue(r, i, 2),
				       PQgetvalue(r, i, 3), version, arch, detail);
}

static json_t *apercu(mh_db *db, json_t *list)
{
	json_t *rel = nullptr;
	for (size_t i = 0; i < json_array_size(list); i++) {
		json_t *item = json_array_get(list, i);
		if (json_is_true(json_object_get(item, "official"))) {
			rel = item;
			break;
		}
	}
	if (!rel)
		return json_null();
	const char *v[3] = {"t", "{}", nullptr};
	static const unsigned types[3] = {MH_OID_BOOL, MH_OID_TEXT_ARRAY, MH_OID_TEXT};
	PGresult *r = mh_qt(db, CANDIDATES, 3, v, nullptr, types);
	json_t *a = mh_db_ok(r) ? json_array() : nullptr;
	for (int i = 0; a && i < PQntuples(r); i++) {
		json_t *row = json_pack("{s:s,s:o}", "mountpoint", PQgetvalue(r, i, 0),
					"network", mh_upd_text(r, i, 4));
		bool ok = possible(r, i, json_string_value(json_object_get(rel, "version")),
				   json_string_value(json_object_get(rel, "arch")), row);
		if (!row || json_object_set_new(row, "eligible", json_boolean(ok)) || json_array_append(a, row)) {
			json_decref(a);
			a = nullptr;
		}
		json_decref(row);
	}
	PQclear(r);
	return a ? json_pack("{s:O,s:o}", "release_id", json_object_get(rel, "id"), "stations", a) : nullptr;
}

/* GET /api/v1/updates/releases (opérateur) */
void mh_h_updates_release_list(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (!mh_require(c, &u, MH_ROLE_OPERATOR))
		goto done;
	mh_qfield vue = {.name = "preview", .type = MH_Q_BOOL};
	if (mh_query(c, &vue, 1) != 0)
		goto done;
	PGresult *r = mh_q(db, SQL_UPD_REL_LIST, 0, nullptr, nullptr);
	if (!db_ok(c, r))
		goto done;
	json_t *list = json_array();
	for (int i = 0; list && i < PQntuples(r); i++) {
		json_t *x = release_json(r, i);
		if (x)
			json_object_set_new(x, "official", json_boolean(mh_publication_row(r, i, mh_upd_col(r, "manifest"),
											  mh_upd_col(r, "version"))));
		if (!x || json_array_append_new(list, x) != 0) {
			json_decref(list);
			list = nullptr;
		}
	}
	PQclear(r);
	unsigned char pub[32];
	char ks[64];
	json_t *key = mh_upd_signing_key(c->app->cfg.updates_dir, nullptr, pub) == 0
			      ? (mh_upd_key_string(pub, ks), json_string(ks))
			      : json_null();
	json_t *chain = mh_updates_key_rotations(db);
	if (!chain)
		chain = json_array();
	size_t nc = json_array_size(chain);
	json_t *changed = nc ? json_object_get(json_object_get(json_array_get(chain, nc - 1), "statement"), "rotated_at_utc")
			     : nullptr;
	json_t *o = list && chain
			    ? json_pack("{s:o, s:I, s:O, s:o}", "signing_key", key, "key_changes", (json_int_t)nc,
					"key_changed_at", changed ? changed : json_null(), "releases", list)
			    : nullptr;
	if (!o) {
		json_decref(list);
		json_decref(key);
	}
	json_decref(chain);
	if (o) {
		json_object_set_new(o, "receiver_firmware", json_boolean(c->app->cfg.receiver_firmware));
		json_t *preview = vue.b ? apercu(db, list) : nullptr;
		if (preview)
			json_object_set_new(o, "preview", preview);
	}
	if (o)
		mh_resp_json(c, 200, o);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* Version publiée par son identifiant (release_signed, release_binary) : résultat, ou nullptr et
 * l'erreur écrite. */
static PGresult *release_by_id(mh_ctx *c, mh_db *db, bool signed_json, int64_t id)
{
	char ids[32];
	mh_i64s(id, ids);
	const char *v[1] = {ids};
	static const unsigned t[1] = {MH_OID_INT8};
	PGresult *r = signed_json ? mh_qt(db, SQL_UPD_REL_SIGNED, 1, v, nullptr, t)
				  : mh_qt(db, SQL_UPD_REL_BINARY, 1, v, nullptr, t);
	if (!db_ok(c, r))
		return nullptr;
	if (PQntuples(r) != 1) {
		PQclear(r);
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		return nullptr;
	}
	return r;
}

/* GET /api/v1/updates/releases/{id}/signed.json (opérateur) */
void mh_h_updates_release_signed(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	int64_t id;
	if (mh_path_id(c, "id", &id) != 0 || !mh_require(c, &u, MH_ROLE_OPERATOR))
		goto done;
	PGresult *r = release_by_id(c, db, true, id);
	if (!r)
		goto done;
	json_t *body = json_pack("{s:o, s:o}", "manifest", mh_upd_val(r, 0, 3), "signature", mh_upd_text(r, 0, 4));
	mh_buf b, name;
	mh_buf_init(&b, 0);
	mh_buf_init(&name, 0);
	release_file_name(PQgetvalue(r, 0, 1), PQgetvalue(r, 0, 0), PQgetvalue(r, 0, 2), &name);
	mh_buf_puts(&name, ".signed.json");
	PQclear(r);
	if (!body || mh_json_dump_pretty(body, &b) != 0 || mh_buf_failed(&name))
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
	else
		attachment(c, b.data ? b.data : "", b.len, "application/json", name.data);
	json_decref(body);
	mh_buf_free(&b);
	mh_buf_free(&name);
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/updates/releases/{id}/binary (opérateur) */
void mh_h_updates_release_binary(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	int64_t id;
	if (mh_path_id(c, "id", &id) != 0 || !mh_require(c, &u, MH_ROLE_OPERATOR))
		goto done;
	PGresult *r = release_by_id(c, db, false, id);
	if (!r)
		goto done;
	char path[1024];
	release_path(c->app->cfg.updates_dir, PQgetvalue(r, 0, 1), PQgetvalue(r, 0, 0), PQgetvalue(r, 0, 2), path);
	mh_buf name, b;
	mh_buf_init(&name, 0);
	mh_buf_init(&b, 0);
	release_file_name(PQgetvalue(r, 0, 1), PQgetvalue(r, 0, 0), PQgetvalue(r, 0, 2), &name);
	PQclear(r);
	if (mh_upd_read_file(path, &b) != 0)
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
	else if (mh_buf_failed(&name))
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
	else
		attachment(c, b.data ? b.data : "", b.len, "application/octet-stream", name.data);
	mh_buf_free(&name);
	mh_buf_free(&b);
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* DELETE /api/v1/updates/releases/{id} (admin) : refusé si un plan non terminé la vise. */
void mh_h_updates_release_delete(mh_ctx *c)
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
	char ids[32];
	mh_i64s(id, ids);
	const char *v[1] = {ids};
	static const unsigned t[1] = {MH_OID_INT8};
	PGresult *r = mh_qt(db, SQL_VERSION_PLANS, 1, v, nullptr, t);
	if (!db_ok(c, r))
		goto done;
	bool historique = PQntuples(r) == 1 && mh_db_bool(r, 0, 1);
	bool active = PQntuples(r) == 1 && mh_db_bool(r, 0, 0);
	PQclear(r);
	if (active) {
		mh_api_error(c, MH_E_CONFLICT, nullptr, "un plan en cours vise cette version", 0);
		goto done;
	}
	if (historique) {
		mh_api_error(c, MH_E_CONFLICT, nullptr, "version déjà déployée : gardée pour l'historique", 0);
		goto done;
	}
	r = mh_qt(db, SQL_UPD_REL_DELETE, 1, v, nullptr, t);
	if (!db_ok(c, r))
		goto done;
	if (PQntuples(r) != 1) {
		PQclear(r);
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	char path[1024];
	release_path(c->app->cfg.updates_dir, PQgetvalue(r, 0, 1), PQgetvalue(r, 0, 0), PQgetvalue(r, 0, 2), path);
	PQclear(r);
	unlink(path);
	mh_resp_json(c, 200, json_pack("{s:I}", "deleted", (json_int_t)id));
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ plans */

static json_t *rollout_json(mh_ctx *c, mh_db *db, int64_t id)
{
	char ids[32];
	mh_i64s(id, ids);
	const char *v[1] = {ids};
	static const unsigned t[1] = {MH_OID_INT8};
	PGresult *r = mh_qt(db, SQL_UPD_RO_GET, 1, v, nullptr, t);
	if (!db_ok(c, r))
		return nullptr;
	if (PQntuples(r) != 1) {
		PQclear(r);
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		return nullptr;
	}
	PGresult *s = mh_qt(db, SQL_UPD_RO_STATIONS, 1, v, nullptr, t);
	if (!db_ok(c, s)) {
		PQclear(r);
		return nullptr;
	}
	json_t *stations = json_array(), *counts = json_object();
	for (int i = 0; stations && counts && i < PQntuples(s); i++) {
		json_t *x = json_pack("{s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o}", "id", mh_upd_i64(s, i, 0),
				      "mountpoint", mh_upd_text(s, i, 1), "batch", mh_upd_i64(s, i, 2), "not_before_utc",
				      mh_upd_ts(s, i, 3), "not_after_utc", mh_upd_ts(s, i, 4), "state", mh_upd_text(s, i, 5),
				      "reason", mh_upd_text(s, i, 6), "served_at", mh_upd_ts(s, i, 7), "reported_at",
				      mh_upd_ts(s, i, 8), "duration_s", mh_upd_f64(s, i, 9), "stream_gap_s",
				      mh_upd_f64(s, i, 10));
		const char *st = PQgetvalue(s, i, 5);
		json_t *cur = json_object_get(counts, st);
		json_int_t nn = cur ? json_integer_value(cur) + 1 : 1;
		if (!x || json_array_append_new(stations, x) != 0 || json_object_set_new(counts, st, json_integer(nn)) != 0) {
			json_decref(stations);
			stations = nullptr;
		}
	}
	PQclear(s);
	json_t *o = nullptr;
	if (stations && counts) {
		json_t *rel = json_pack("{s:o, s:o, s:o, s:o}", "id", mh_upd_i64(r, 0, mh_upd_col(r, "release_id")), "version",
					mh_upd_text(r, 0, mh_upd_col(r, "version")), "edition",
					mh_upd_text(r, 0, mh_upd_col(r, "edition")), "arch",
					mh_upd_text(r, 0, mh_upd_col(r, "arch")));
		o = rel ? json_pack("{s:I, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:O, s:O}", "id", (json_int_t)id, "name",
				    mh_upd_text(r, 0, mh_upd_col(r, "name")), "state",
				    mh_upd_text(r, 0, mh_upd_col(r, "state")), "release", rel, "plan",
				    mh_upd_val(r, 0, mh_upd_col(r, "plan")), "max_failures",
				    mh_upd_i64(r, 0, mh_upd_col(r, "max_failures")), "failures",
				    mh_upd_i64(r, 0, mh_upd_col(r, "failures")), "created_at",
				    mh_upd_ts(r, 0, mh_upd_col(r, "created_at")), "counts", counts, "stations", stations)
			: nullptr;
	}
	json_decref(stations);
	json_decref(counts);
	PQclear(r);
	if (!o)
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
	return o;
}

/* GET /api/v1/updates/rollouts/{id} (opérateur) */
void mh_h_updates_rollout_get(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	int64_t id;
	if (mh_path_id(c, "id", &id) != 0 || !mh_require(c, &u, MH_ROLE_OPERATOR))
		goto done;
	json_t *o = rollout_json(c, db, id);
	if (o)
		mh_resp_json(c, 200, o);
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/updates/rollouts (opérateur) */
void mh_h_updates_rollout_list(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (!mh_require(c, &u, MH_ROLE_OPERATOR))
		goto done;
	PGresult *r = mh_q(db, SQL_UPD_RO_LIST, 0, nullptr, nullptr);
	if (!db_ok(c, r))
		goto done;
	json_t *a = json_array();
	for (int i = 0; a && i < PQntuples(r); i++) {
		json_t *x = json_pack("{s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o}", "id", mh_upd_i64(r, i, 0),
				      "name", mh_upd_text(r, i, 1), "state", mh_upd_text(r, i, 2), "version",
				      mh_upd_text(r, i, 6), "edition", mh_upd_text(r, i, 7), "arch", mh_upd_text(r, i, 8),
				      "failures", mh_upd_i64(r, i, 3), "max_failures", mh_upd_i64(r, i, 4), "stations",
				      mh_upd_i64(r, i, 9), "confirmed", mh_upd_i64(r, i, 10), "created_at",
				      mh_upd_ts(r, i, 5));
		if (!x || json_array_append_new(a, x) != 0) {
			json_decref(a);
			a = nullptr;
		}
	}
	PQclear(r);
	if (a)
		mh_resp_json(c, 200, a);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

static void set_rollout_state(mh_ctx *c, mh_db *db, const mh_user *u, int64_t id, const char *to, const char *from)
{
	char ids[32], by[32], action[64];
	mh_i64s(id, ids);
	mh_i64s(u->id, by);
	const char *v[3] = {ids, to, from};
	static const unsigned t[3] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT_ARRAY};
	PGresult *r = mh_qt(db, SQL_UPD_RO_STATE, 3, v, nullptr, t);
	if (!db_ok(c, r))
		return;
	bool none = !strcmp(PQcmdTuples(r), "0");
	PQclear(r);
	if (none) {
		mh_api_error(c, MH_E_CONFLICT, nullptr, "plan introuvable ou dans un état qui ne le permet pas", 0);
		return;
	}
	if (!strcmp(to, "cancelled")) {
		static const unsigned t1[1] = {MH_OID_INT8};
		r = mh_qt(db, SQL_UPD_RO_CANCEL_ENTRIES, 1, v, nullptr, t1);
		if (!db_ok(c, r))
			return;
		PQclear(r);
	}
	snprintf(action, sizeof action, "update_rollout_%s", to);
	const char *v2[3] = {by, action, ids};
	static const unsigned t2[3] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT};
	r = mh_qt(db, SQL_UPD_RO_STATE_LOG, 3, v2, nullptr, t2);
	if (!db_ok(c, r))
		return;
	PQclear(r);
	json_t *o = rollout_json(c, db, id);
	if (o)
		mh_resp_json(c, 200, o);
}

/* POST /api/v1/updates/rollouts/{id}/cancel (opérateur) */
void mh_h_updates_rollout_cancel(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	int64_t id;
	if (mh_path_id(c, "id", &id) != 0 || !mh_require(c, &u, MH_ROLE_OPERATOR))
		goto done;
	set_rollout_state(c, db, &u, id, "cancelled", "{planned,running,paused}");
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* POST /api/v1/updates/rollouts/{id}/resume (opérateur) : compteur d'échecs remis à zéro. */
void mh_h_updates_rollout_resume(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	int64_t id;
	if (mh_path_id(c, "id", &id) != 0 || !mh_require(c, &u, MH_ROLE_OPERATOR) || mh_step_up(c, db, &u) != 0)
		goto done;
	char ids[32];
	mh_i64s(id, ids);
	const char *v[1] = {ids};
	static const unsigned t[1] = {MH_OID_INT8};
	PGresult *r = mh_qt(db, SQL_UPD_RO_RESUME, 1, v, nullptr, t);
	if (!db_ok(c, r))
		goto done;
	PQclear(r);
	set_rollout_state(c, db, &u, id, "running", "{paused}");
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

static int plan_cb(const json_t *pairs, void *arg, mh_buf *msg)
{
	return mh_plan_from_pairs(pairs, arg, msg);
}

/* Étape d'une transaction : faux et l'erreur écrite (ROLLBACK) si la requête a échoué. */
static bool tx_ok(mh_ctx *c, mh_db *db, PGresult *r)
{
	if (mh_db_ok(r))
		return true;
	mh_db_error(c, r);
	PQclear(r);
	mh_db_rollback(db);
	return false;
}

/* Cœur de rollout_create, après la lecture du corps et le contrôle des droits : version, stations
 * visées, plan et entrées par station, journal de modération. Partagé avec l'acceptation d'une
 * proposition de mise à jour par le propriétaire d'une base (routes_bases_offres.c, propre au hub
 * C). `tx` vrai : transaction déjà ouverte par l'appelant, ni BEGIN ni COMMIT ici, et ROLLBACK en
 * cas d'erreur. 0 et le numéro du plan, ou -1 et l'erreur écrite. */
int mh_upd_rollout_creer(mh_ctx *c, mh_db *db, const mh_user *u, const mh_upd_demande *d, bool tx, int64_t *id_out)
{
	int rc = -1;
	mh_buf err, arr, pj, nm;
	mh_buf_init(&err, 0);
	mh_buf_init(&arr, 0);
	mh_buf_init(&pj, 0);
	mh_buf_init(&nm, 0);
	char **mps = nullptr;
	size_t *mpl = nullptr, nmp = 0;
	mh_slot *slots = nullptr;
	size_t nslots = 0;
	char *version = nullptr, *edition = nullptr, *arch = nullptr;
	/* Erreur écrite avant toute écriture : la transaction de l'appelant est annulée. */
	bool annuler = tx;
	char rid[32];
	mh_i64s(d->release_id, rid);
	const char *v0[1] = {rid};
	static const unsigned t0[1] = {MH_OID_INT8};
	PGresult *r = mh_qt(db, "SELECT version,edition,arch,size,sha256,manifest FROM update_releases"
				    " WHERE id=$1", 1, v0, nullptr, t0);
	if (!db_ok(c, r))
		goto fin;
	if (PQntuples(r) != 1) {
		PQclear(r);
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "version publiée inconnue", 0);
		goto fin;
	}
	if (!mh_publication_row(r, 0, 5, 0)) {
		PQclear(r);
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "signature officielle absente ou invalide", 0);
		goto fin;
	}
	version = strdup(PQgetvalue(r, 0, 0));
	edition = strdup(PQgetvalue(r, 0, 1));
	arch = strdup(PQgetvalue(r, 0, 2));
	PQclear(r);
	if (!version || !edition || !arch) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto fin;
	}
	/* candidates */
	for (size_t k = 0; k < d->nmps; k++)
		if (memchr(d->mps[k], 0, d->mpl[k]))
			goto nul;
	if (d->has_network && memchr(d->network, 0, d->network_len))
		goto nul;
	mh_pg_text_array(d->mps, d->mpl, d->nmps, &arr);
	const char *v1[3] = {d->all ? "t" : "f", arr.data ? arr.data : "{}", d->has_network ? d->network : nullptr};
	static const unsigned t1[3] = {MH_OID_BOOL, MH_OID_TEXT_ARRAY, MH_OID_TEXT};
	r = mh_qt(db, CANDIDATES, 3, v1, nullptr, t1);
	if (mh_buf_failed(&arr) || !db_ok(c, r))
		goto fin;
	mps = calloc((size_t)PQntuples(r) + 1, sizeof *mps);
	mpl = calloc((size_t)PQntuples(r) + 1, sizeof *mpl);
	if (!mps || !mpl) {
		PQclear(r);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto fin;
	}
	for (int i = 0; i < PQntuples(r); i++) {
		if (!possible(r, i, version, arch, nullptr))
			continue;
		if (!(mps[nmp] = strdup(PQgetvalue(r, i, 0))))
			break;
		mpl[nmp] = (size_t)PQgetlength(r, i, 0);
		nmp++;
	}
	PQclear(r);
	if (nmp == 0) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
			     "aucune station visée (actives ou dégradées, locales, même édition et architecture)", 0);
		goto fin;
	}
	int64_t maxf = d->has_max_failures ? d->max_failures : 2;
	maxf = maxf < 0 ? 0 : maxf > 1000 ? 1000 : maxf;
	/* name.filter(!trim().is_empty()).unwrap_or(« version (édition, arch) »).chars().take(120) */
	size_t a = 0, tl = 0;
	if (d->has_name)
		mh_trim_unicode(d->name, d->name_len, &a, &tl);
	mh_buf full;
	mh_buf_init(&full, 0);
	if (d->has_name && tl)
		mh_buf_put(&full, d->name, d->name_len);
	else
		mh_buf_putf(&full, "%s (%s, %s)", version, edition, arch);
	size_t chars = 0, cut = 0;
	while (cut < full.len && chars < 120) {
		unsigned char ch = (unsigned char)full.data[cut];
		cut += ch < 0x80 ? 1 : ch < 0xe0 ? 2 : ch < 0xf0 ? 3 : 4;
		chars++;
	}
	mh_buf_put(&nm, full.data ? full.data : "", cut);
	mh_buf_free(&full);
	json_t *pv = mh_plan_json(d->plan);
	if (!pv || mh_json_dump(pv, &pj) != 0 || mh_buf_failed(&nm)) {
		json_decref(pv);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto fin;
	}
	json_decref(pv);
	if (memchr(nm.data ? nm.data : "", 0, nm.len)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "nom avec un octet nul", 0);
		goto fin;
	}
	if (!tx && mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "BEGIN refusé", 0);
		goto fin;
	}
	/* Dès ici, chaque erreur annule la transaction elle-même (tx_ok, mh_db_rollback). */
	annuler = false;
	char mfs[32], by[32];
	mh_i64s(maxf, mfs);
	mh_i64s(u->id, by);
	const char *v2[5] = {rid, nm.data ? nm.data : "", pj.data, mfs, by};
	static const unsigned t2[5] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_JSONB, MH_OID_INT4, MH_OID_INT8};
	r = mh_qt(db, SQL_UPD_RO_INSERT, 5, v2, nullptr, t2);
	if (!tx_ok(c, db, r))
		goto fin;
	int64_t id = mh_db_i64(r, 0, 0);
	PQclear(r);
	int ar = mh_upd_assign(d->plan, mps, mpl, nmp, (uint64_t)id, &slots, &nslots, &err);
	if (ar != 0) {
		mh_db_rollback(db);
		if (ar == -2)
			mh_api_error(c, MH_E_INTERNAL, nullptr, "date hors de la plage de chrono (le Rust panique)", 0);
		else
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr, mh_buf_failed(&err) ? "lots" : err.data, 0);
		goto fin;
	}
	char ids[32];
	mh_i64s(id, ids);
	for (size_t k = 0; k < nslots; k++) {
		const mh_slot *s = &slots[k];
		char nb[64], na[64], bs[32], nbj[64], naj[64], d1[32], d2[32];
		snprintf(bs, sizeof bs, "%zu", s->batch);
		if (!mh_chrono_pg(s->nb_s, s->nb_ns, nb) || !mh_chrono_pg(s->na_s, s->na_ns, na) ||
		    !mh_chrono_ser(s->nb_s, s->nb_ns, nbj) || !mh_chrono_ser(s->na_s, s->na_ns, naj)) {
			mh_db_rollback(db);
			mh_api_error(c, MH_E_INTERNAL, nullptr, "date hors de la plage de PostgreSQL", 0);
			goto fin;
		}
		const char *v3[6] = {ids, rid, s->mp, bs, nb, na};
		static const unsigned t3[6] = {MH_OID_INT8, MH_OID_INT8, MH_OID_TEXT, MH_OID_INT4, 1184u, 1184u};
		if (!tx_ok(c, db, r = mh_qt(db, SQL_UPD_RO_SLOT, 6, v3, nullptr, t3)))
			goto fin;
		PQclear(r);
		mh_chrono_dm_hm(s->nb_s, s->nb_ns, true, d1);
		mh_chrono_dm_hm(s->na_s, s->na_ns, false, d2);
		mh_buf msg, data;
		mh_buf_init(&msg, 0);
		mh_buf_init(&data, 0);
		mh_buf_putf(&msg, "mise à jour planifiée : %s entre %s et %s", version, d1, d2);
		json_t *dj = json_pack("{s:s, s:s, s:s, s:I}", "version", version, "not_before_utc", nbj, "not_after_utc", naj,
				       "rollout_id", (json_int_t)id);
		bool ok = dj && mh_json_dump(dj, &data) == 0 && !mh_buf_failed(&msg);
		json_decref(dj);
		if (!ok) {
			mh_buf_free(&msg);
			mh_buf_free(&data);
			mh_db_rollback(db);
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
			goto fin;
		}
		const char *v4[3] = {s->mp, msg.data, data.data};
		static const unsigned t4[3] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
		r = mh_qt(db, SQL_UPD_RO_EVENT, 3, v4, nullptr, t4);
		mh_buf_free(&msg);
		mh_buf_free(&data);
		if (!tx_ok(c, db, r))
			goto fin;
		PQclear(r);
	}
	mh_buf det;
	mh_buf_init(&det, 0);
	json_t *dj = json_pack("{s:I, s:I, s:I, s:I}", "rollout_id", (json_int_t)id, "release_id", (json_int_t)d->release_id,
			       "stations", (json_int_t)nslots, "batches", (json_int_t)d->plan->nb);
	if (!dj || mh_json_dump(dj, &det) != 0) {
		json_decref(dj);
		mh_buf_free(&det);
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto fin;
	}
	json_decref(dj);
	const char *v5[3] = {by, nm.data ? nm.data : "", det.data};
	static const unsigned t5[3] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_JSONB};
	r = mh_qt(db, SQL_UPD_RO_LOG, 3, v5, nullptr, t5);
	mh_buf_free(&det);
	if (!tx_ok(c, db, r))
		goto fin;
	PQclear(r);
	if (!tx && mh_db_commit(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "COMMIT refusé", 0);
		goto fin;
	}
	*id_out = id;
	rc = 0;
	goto fin;
nul:
	mh_api_error(c, MH_E_INTERNAL, nullptr, "texte lié avec un octet nul", 0);
fin:
	if (rc != 0 && annuler)
		mh_db_rollback(db);
	free(version);
	free(edition);
	free(arch);
	for (size_t k = 0; k < nmp; k++)
		free(mps[k]);
	free(mps);
	free(mpl);
	free(slots);
	mh_buf_free(&err);
	mh_buf_free(&arr);
	mh_buf_free(&pj);
	mh_buf_free(&nm);
	return rc;
}

/* POST /api/v1/updates/rollouts (opérateur) : plan et entrées par station créés tout de suite. */
void mh_h_updates_rollout_create(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field sel[3] = {{.name = "mountpoints", .type = MH_T_STRVEC, .dflt = true},
			   {.name = "network", .type = MH_T_OPT_STR, .dflt = true},
			   {.name = "all", .type = MH_T_BOOL, .dflt = true}};
	mh_field f[4] = {{.name = "release_id", .type = MH_T_I64},
			 {.name = "name", .type = MH_T_OPT_STR, .dflt = true},
			 {.name = "select", .type = MH_T_STRUCT, .sub = sel, .nsub = 3, .sub_name = "Select"},
			 {.name = "max_failures", .type = MH_T_OPT_I32, .dflt = true}};
	mh_plan plan = {0};
	mh_buf err;
	mh_buf_init(&err, 0);
	bool parsed = false;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	/* Body<NewRollout> : #[serde(flatten)] plan */
	const mh_slice *ct = mh_header_str(c, "content-type");
	if (!ct || !mh_json_content_type(ct->p, ct->n)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
			     "corps de requête invalide : Expected request with `Content-Type: application/json`", 0);
		goto done;
	}
	if (mh_serde_struct_flat(c->body, c->body_len, "NewRollout", f, 4, plan_cb, &plan, &err) != 0) {
		mh_buf m;
		mh_buf_init(&m, 0);
		mh_buf_puts(&m, "corps de requête invalide : ");
		mh_buf_put(&m, err.data ? err.data : "", err.len);
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, mh_buf_failed(&m) ? "corps de requête invalide" : m.data, 0);
		mh_buf_free(&m);
		goto done;
	}
	parsed = true;
	if (!mh_require(c, &u, MH_ROLE_OPERATOR) || mh_step_up(c, db, &u) != 0)
		goto done;
	mh_upd_demande d = {.release_id = f[0].i,
			    .name = f[1].s,
			    .name_len = f[1].len,
			    .has_name = f[1].present,
			    .plan = &plan,
			    .mps = sel[0].sv,
			    .mpl = sel[0].svl,
			    .nmps = sel[0].nsv,
			    .network = sel[1].s,
			    .network_len = sel[1].len,
			    .has_network = sel[1].present,
			    .all = sel[2].present && sel[2].b,
			    .has_max_failures = f[3].present,
			    .max_failures = f[3].i};
	int64_t id;
	if (mh_upd_rollout_creer(c, db, &u, &d, false, &id) != 0)
		goto done;
	/* rollout_get : require(Operator) déjà vérifié */
	json_t *o = rollout_json(c, db, id);
	if (o)
		mh_resp_json(c, 200, o);
done:
	mh_user_free(&u);
out:
	if (parsed)
		mh_fields_free(f, 4);
	mh_plan_free(&plan);
	mh_buf_free(&err);
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/updates/fleet (opérateur) */
void mh_h_updates_fleet(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (!mh_require(c, &u, MH_ROLE_OPERATOR))
		goto done;
	PGresult *r = mh_q(db, SQL_UPD_FLEET, 0, nullptr, nullptr);
	if (!db_ok(c, r))
		goto done;
	json_t *a = json_array();
	for (int i = 0; a && i < PQntuples(r); i++) {
		json_t *x = json_pack("{s:o, s:o, s:o, s:o, s:o}", "edition", mh_upd_text(r, i, 0), "arch", mh_upd_text(r, i, 1),
				      "version", mh_upd_text(r, i, 2), "stations", mh_upd_i64(r, i, 3), "updated_at",
				      mh_upd_ts(r, i, 4));
		if (!x || json_array_append_new(a, x) != 0) {
			json_decref(a);
			a = nullptr;
		}
	}
	PQclear(r);
	if (a)
		mh_resp_json(c, 200, a);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}
