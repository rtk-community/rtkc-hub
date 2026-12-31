/*
 * Mises à jour des stations (crates/hub/src/api/updates.rs), suite : changement de la clé de
 * publication (rotate_key) et routes de la station (station_update, station_binary,
 * station_report).
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <openssl/crypto.h>

#include "chrono.h"
#include "json.h"
#include "log.h"
#include "outils_routes.h"
#include "routes.h"
#include "routes_upd.h"
#include "publication.h"
#include "sql_rust.h"
#include "station.h"
#include "text.h"
#include "updates.h"

#include "mh_common.h"

/* ------------------------------------------------------------------ changement de clé */

typedef struct {
	int64_t id;
	char sig[100];
} resig;

static int sign_all(PGresult *r, const unsigned char seed[32], resig **out, size_t *n)
{
	*n = (size_t)PQntuples(r);
	*out = calloc(*n ? *n : 1, sizeof **out);
	if (!*out)
		return -1;
	for (size_t i = 0; i < *n; i++) {
		(*out)[i].id = mh_db_i64(r, (int)i, 0);
		json_t *m = mh_upd_val(r, (int)i, 1);
		int rc = m ? mh_upd_sign(seed, m, (*out)[i].sig) : -1;
		json_decref(m);
		if (rc != 0)
			return -1;
	}
	return 0;
}

/* POST /api/v1/updates/signing-key/rotate (admin, double authentification) */
void mh_h_updates_rotate_key(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[2] = {{.name = "reason", .type = MH_T_STR, .dflt = true}, {.name = "force", .type = MH_T_BOOL, .dflt = true}};
	bool parsed = false, locked = false;
	PGresult *rel = nullptr, *fw = nullptr;
	resig *rs = nullptr, *fs = nullptr;
	size_t nrs = 0, nfs = 0;
	json_t *statement = nullptr, *rotation = nullptr;
	unsigned char oseed[32], opub[32], nseed[32], npub[32];
	char staged[1024] = "";
	mh_buf reason, b1, b2;
	mh_buf_init(&reason, 0);
	mh_buf_init(&b1, 0);
	mh_buf_init(&b2, 0);
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_body(c, "RotateKey", f, 2) != 0)
		goto done;
	parsed = true;
	if (!mh_require(c, &u, MH_ROLE_ADMIN) || mh_step_up(c, db, &u) != 0)
		goto done;
	if (!(f[1].present && f[1].b)) {
		mh_api_error(c, MH_E_CONFLICT, nullptr,
			     "depuis la version 1.0.0-rc.1, les Stations qui connaissent la clé actuelle suivent le changement après vérification ({\"force\": true} pour confirmer)",
			     0);
		goto done;
	}
	/* reason.trim().chars().take(300) */
	size_t a = 0, tl = 0;
	if (f[0].present)
		mh_trim_unicode(f[0].s, f[0].len, &a, &tl);
	size_t cut = 0, chars = 0;
	while (cut < tl && chars < 300) {
		unsigned char ch = (unsigned char)f[0].s[a + cut];
		cut += ch < 0x80 ? 1 : ch < 0xe0 ? 2 : ch < 0xf0 ? 3 : 4;
		chars++;
	}
	if (cut)
		mh_buf_put(&reason, f[0].s + a, cut);
	mh_buf_puts(&reason, "");
	pthread_mutex_lock(&mh_upd_rotation);
	locked = true;
	char inst[64];
	if (mh_station_instance(c, db, inst) != 0) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	PGresult *r = mh_q(db, SQL_UPD_ROT_SEQ, 0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	int64_t seq = mh_db_i64(r, 0, 0);
	PQclear(r);
	rel = mh_q(db, SQL_UPD_ROT_RELEASES, 0, nullptr, nullptr);
	if (!mh_db_ok(rel)) {
		mh_db_error(c, rel);
		goto done;
	}
	fw = mh_q(db, SQL_UPD_ROT_FIRMWARES, 0, nullptr, nullptr);
	if (!mh_db_ok(fw)) {
		mh_db_error(c, fw);
		goto done;
	}
	const char *dir = c->app->cfg.updates_dir;
	int64_t now_s;
	int32_t now_ns;
	mh_upd_now(&now_s, &now_ns);
	char at[64], stamp[32];
	if (!mh_chrono_secs(now_s, now_ns, at)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "horloge", 0);
		goto done;
	}
	/* stamp = %Y%m%dT%H%M%SZ */
	{
		size_t k = 0;
		for (const char *p = at; *p && k < sizeof stamp - 1; p++)
			if (*p != '-' && *p != ':')
				stamp[k++] = *p;
		stamp[k] = '\0';
	}
	char oks[64], nks[64], so[100], sn[100];
	if (mh_upd_signing_key(dir, oseed, opub) != 0 || mh_upd_generate(nseed, npub) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "clé de signature illisible ou nouvelle clé impossible", 0);
		goto done;
	}
	mh_upd_key_string(opub, oks);
	mh_upd_key_string(npub, nks);
	statement = json_pack("{s:s, s:s, s:I, s:s, s:s, s:s}", "kind", "rtkc-update-key-rotation", "hub_instance_id",
			      inst, "seq", (json_int_t)seq, "old_key", oks, "new_key", nks, "rotated_at_utc", at);
	if (!statement || mh_upd_sign(oseed, statement, so) != 0 || mh_upd_sign(nseed, statement, sn) != 0 ||
	    !(rotation = json_pack("{s:s, s:s, s:O}", "signature_old", so, "signature_new", sn, "statement", statement)) ||
	    sign_all(rel, nseed, &rs, &nrs) != 0 || sign_all(fw, nseed, &fs, &nfs) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "signature impossible", 0);
		goto done;
	}
	if (mh_upd_stage(dir, nseed, npub, stamp, staged) != 0) {
		staged[0] = '\0';
		mh_api_error(c, MH_E_INTERNAL, nullptr, "nouvelle clé non préparée", 0);
		goto done;
	}
	/* Enregistrement en une transaction */
	char seqs[32], by[32];
	mh_i64s(seq, seqs);
	mh_i64s(u.id, by);
	if (mh_json_dump(statement, &b1) != 0 || mh_json_dump(rotation, &b2) != 0 || mh_buf_failed(&reason) ||
	    mh_db_begin(db) != 0)
		goto fail;
	const char *v1[8] = {seqs, oks, nks, b1.data, so, sn, reason.data, by};
	static const unsigned t1[8] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB,
				       MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_INT8};
	r = mh_qt(db, SQL_UPD_ROT_INSERT, 8, v1, nullptr, t1);
	if (!mh_db_ok(r))
		goto fail_r;
	PQclear(r);
	for (size_t i = 0; i < nrs + nfs; i++) {
		const resig *x = i < nrs ? &rs[i] : &fs[i - nrs];
		char ids[32];
		mh_i64s(x->id, ids);
		const char *v2[2] = {ids, x->sig};
		static const unsigned t2[2] = {MH_OID_INT8, MH_OID_TEXT};
		r = i < nrs ? mh_qt(db, SQL_UPD_ROT_REL_SIG, 2, v2, nullptr, t2) : mh_qt(db, SQL_UPD_ROT_FW_SIG, 2, v2, nullptr, t2);
		if (!mh_db_ok(r))
			goto fail_r;
		PQclear(r);
	}
	mh_buf msg;
	mh_buf_init(&msg, 0);
	mh_buf_putf(&msg, "clé de publication du hub changée (%s) : la station suit la déclaration signée par l'ancienne clé",
		    reason.len ? reason.data : "sans motif donné");
	const char *v3[2] = {msg.data, b2.data};
	static const unsigned t3[2] = {MH_OID_TEXT, MH_OID_JSONB};
	r = mh_buf_failed(&msg) ? nullptr : mh_qt(db, SQL_UPD_ROT_EVENTS, 2, v3, nullptr, t3);
	mh_buf_free(&msg);
	if (!mh_db_ok(r))
		goto fail_r;
	int64_t notified = mh_db_i64(r, 0, 0);
	PQclear(r);
	mh_buf det;
	mh_buf_init(&det, 0);
	json_t *dj = json_pack("{s:I, s:s, s:s, s:s}", "seq", (json_int_t)seq, "old_key", oks, "new_key", nks, "reason",
			       reason.data);
	int dr = dj ? mh_json_dump(dj, &det) : -1;
	json_decref(dj);
	const char *v4[2] = {by, det.data};
	static const unsigned t4[2] = {MH_OID_INT8, MH_OID_JSONB};
	r = dr == 0 ? mh_qt(db, SQL_UPD_ROT_LOG, 2, v4, nullptr, t4) : nullptr;
	mh_buf_free(&det);
	if (!mh_db_ok(r))
		goto fail_r;
	PQclear(r);
	if (mh_db_commit(db) != 0)
		goto fail;
	char err[256];
	if (mh_upd_commit(dir, staged, stamp, err) != 0) {
		mh_error("changement de clé enregistré mais clé non mise en service (%s) : redémarrer le back-office", err);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "clé enregistrée mais non mise en service : redémarrer le back-office",
			     0);
		goto done;
	}
	mh_upd_cache_set(nks);
	mh_warn("clé de publication changée (déclaration n° %" PRId64 ") ; %" PRId64 " base(s) averties", seq, notified);
	json_t *o = json_pack("{s:I, s:s, s:s, s:O, s:I, s:I, s:I}", "seq", (json_int_t)seq, "old_key", oks, "new_key", nks,
			      "rotation", rotation, "releases_resigned", (json_int_t)nrs, "firmwares_resigned",
			      (json_int_t)nfs, "bases_notified", (json_int_t)notified);
	mh_resp_json(c, 200, o);
	goto done;
fail_r:
	mh_db_error(c, r);
	PQclear(r);
	mh_db_rollback(db);
	unlink(staged);
	mh_error("changement de clé non enregistré ; ancienne clé gardée");
	goto done;
fail:
	mh_db_rollback(db);
	unlink(staged);
	mh_api_error(c, MH_E_INTERNAL, nullptr, "changement de clé non enregistré", 0);
done:
	if (locked)
		pthread_mutex_unlock(&mh_upd_rotation);
	mh_user_free(&u);
out:
	OPENSSL_cleanse(oseed, sizeof oseed);
	OPENSSL_cleanse(nseed, sizeof nseed);
	if (parsed)
		mh_fields_free(f, 2);
	PQclear(rel);
	PQclear(fw);
	free(rs);
	free(fs);
	json_decref(statement);
	json_decref(rotation);
	mh_buf_free(&reason);
	mh_buf_free(&b1);
	mh_buf_free(&b2);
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

static void close_station(mh_ctx *c, mh_db *db, mh_station *s)
{
	mh_station_free(s);
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/station/update (document 17.4) : 204, ou l'entrée planifiée. */
void mh_h_updates_station_update(mh_ctx *c)
{
	mh_station s;
	mh_db *db = open_station(c, &s);
	if (!db)
		return;
	if (!mh_station_require(c, &s, "status:read") || (!mh_publication_transport(c, s.mountpoint) && !mh_station_require_vpn(c)))
		goto out;
	const char *v[1] = {s.mountpoint};
	static const unsigned t[1] = {MH_OID_TEXT};
	PGresult *e = mh_qt(db, SQL_UPD_ST_ENTRY, 1, v, nullptr, t);
	if (!mh_db_ok(e)) {
		mh_station_unavailable(c, e);
		goto out;
	}
	if (PQntuples(e) == 0) {
		PQclear(e);
		mh_resp_text(c, 204, nullptr, "", 0);
		goto out;
	}
	if (!mh_publication_row(e, 0, 13, 7)) {
		PQclear(e);
		mh_station_error(c, 409, "project_signature", "signature officielle absente ou invalide", -1);
		goto out;
	}
	int64_t id = mh_db_i64(e, 0, 0), ro = mh_db_i64(e, 0, 1);
	char ids[32], ros[32];
	mh_i64s(id, ids);
	mh_i64s(ro, ros);
	static const unsigned t1[1] = {MH_OID_INT8};
	if (!strcmp(PQgetvalue(e, 0, 5), "planned")) {
		const char *v1[1] = {ids};
		PGresult *r = mh_qt(db, SQL_UPD_ST_SERVED, 1, v1, nullptr, t1);
		if (!mh_db_ok(r)) {
			PQclear(e);
			mh_station_unavailable(c, r);
			goto out;
		}
		PQclear(r);
	}
	const char *v2[1] = {ros};
	PGresult *r = mh_qt(db, SQL_UPD_ST_RUNNING, 1, v2, nullptr, t1);
	if (!mh_db_ok(r)) {
		PQclear(e);
		mh_station_unavailable(c, r);
		goto out;
	}
	PQclear(r);
	char url[96];
	snprintf(url, sizeof url, "/api/v1/station/update/%" PRId64 "/binary", id);
	json_t *rel = json_pack("{s:o, s:o, s:o, s:o, s:o, s:o, s:s, s:o, s:o}", "version", mh_upd_text(e, 0, 7), "edition",
				mh_upd_text(e, 0, 8), "arch", mh_upd_text(e, 0, 9), "size", mh_upd_i64(e, 0, 10), "sha256",
				mh_upd_text(e, 0, 11), "notes", mh_upd_text(e, 0, 12), "url", url, "manifest",
				mh_upd_val(e, 0, 13), "signature", mh_upd_text(e, 0, 14));
	json_t *o = rel ? json_pack("{s:I, s:I, s:o, s:o, s:o, s:i, s:s}", "update_id", (json_int_t)id, "rollout_id",
				    (json_int_t)ro, "release", rel, "not_before_utc", mh_upd_ts(e, 0, 3), "not_after_utc",
				    mh_upd_ts(e, 0, 4), "confirm_within_s", 300, "time_scale", "UTC")
			: nullptr;
	PQclear(e);
	mh_upd_sreply(c, 200, o);
out:
	close_station(c, db, &s);
}

/* GET /api/v1/station/update/{id}/binary : à la station visée seulement, Range accepté. */
void mh_h_updates_station_binary(mh_ctx *c)
{
	mh_station s;
	mh_db *db = open_station(c, &s);
	if (!db)
		return;
	int64_t id;
	if (mh_path_id(c, "id", &id) != 0 || !mh_station_require(c, &s, "status:read") || (!mh_publication_transport(c, s.mountpoint) && !mh_station_require_vpn(c)))
		goto out;
	char ids[32];
	mh_i64s(id, ids);
	const char *v[2] = {ids, s.mountpoint};
	static const unsigned t[2] = {MH_OID_INT8, MH_OID_TEXT};
	PGresult *e = mh_qt(db, "SELECT r.version,r.edition,r.arch,r.size,r.sha256,r.manifest"
				 " FROM station_updates s JOIN update_releases r ON r.id=s.release_id"
				 " WHERE s.id=$1 AND s.mountpoint=$2 AND s.state <> 'cancelled'", 2, v, nullptr, t);
	if (!mh_db_ok(e)) {
		mh_station_unavailable(c, e);
		goto out;
	}
	if (PQntuples(e) == 0) {
		PQclear(e);
		mh_station_error(c, 404, "not_found", "mise à jour inconnue pour cette station", -1);
		goto out;
	}
	if (!mh_publication_row(e, 0, 5, 0)) {
		PQclear(e);
		mh_station_error(c, 409, "project_signature", "signature officielle absente ou invalide", -1);
		goto out;
	}
	char attendu[65];
	snprintf(attendu, sizeof attendu, "%s", PQgetvalue(e, 0, 4));
	int64_t taille = mh_db_i64(e, 0, 3);
	char path[1024], etag[32];
	snprintf(path, sizeof path, "%s/%s/%s/%s/rtkc-station", c->app->cfg.updates_dir, PQgetvalue(e, 0, 1),
		 PQgetvalue(e, 0, 0), PQgetvalue(e, 0, 2));
	snprintf(etag, sizeof etag, "\"%.24s\"", PQgetvalue(e, 0, 4));
	PQclear(e);
	mh_buf b;
	mh_buf_init(&b, 0);
	if (mh_upd_read_file(path, &b) != 0) {
		mh_buf_free(&b);
		mh_station_error(c, 404, "binary_missing", "binaire absent du dépôt du hub", -1);
		goto out;
	}
	static const unsigned t1[1] = {MH_OID_INT8};
	char sha[65];
	mh_upd_sha256_hex(b.data, b.len, sha);
	if ((int64_t)b.len != taille || strcmp(attendu, sha)) {
		mh_buf_free(&b);
		mh_station_error(c, 409, "binary_mismatch", "le fichier diffère de la version officielle", -1);
		goto out;
	}
	PGresult *r = mh_qt(db, SQL_UPD_ST_DOWNLOADING, 1, v, nullptr, t1);
	if (!mh_db_ok(r)) {
		mh_buf_free(&b);
		mh_station_unavailable(c, r);
		goto out;
	}
	PQclear(r);
	mh_upd_send_file(c, &b, etag);
	mh_buf_free(&b);
out:
	close_station(c, db, &s);
}

static void clip_chars(const char *s, size_t n, size_t max, mh_buf *out)
{
	size_t cut = 0, chars = 0;
	while (cut < n && chars < max) {
		unsigned char ch = (unsigned char)s[cut];
		cut += ch < 0x80 ? 1 : ch < 0xe0 ? 2 : ch < 0xf0 ? 3 : 4;
		chars++;
	}
	mh_buf_put(out, s, cut);
	mh_buf_puts(out, "");
}

static bool compte_rendu_permis(mh_ctx *c, const mh_station *s)
{
	/* Compatibilité avec les Stations déjà équipées. Le contrôle du
	 * tunnel et la sélection par point de montage restent obligatoires. */
	for (size_t i = 0; i < s->nscopes; i++)
		if (!strcmp(s->scopes[i], "telemetry:write"))
			return true;
	return mh_station_require(c, s, "status:read");
}

/* POST /api/v1/station/update/{id}/report (document 17.6) */
void mh_h_updates_station_report(mh_ctx *c)
{
	mh_station s;
	mh_db *db = open_station(c, &s);
	if (!db)
		return;
	mh_field f[5] = {{.name = "state", .type = MH_T_STR},
			 {.name = "version", .type = MH_T_OPT_STR, .dflt = true},
			 {.name = "reason", .type = MH_T_OPT_STR, .dflt = true},
			 {.name = "duration_s", .type = MH_T_OPT_F64, .dflt = true},
			 {.name = "stream_gap_s", .type = MH_T_OPT_F64, .dflt = true}};
	bool parsed = false;
	PGresult *e = nullptr;
	mh_buf reason, msg, data;
	mh_buf_init(&reason, 0);
	mh_buf_init(&msg, 0);
	mh_buf_init(&data, 0);
	int64_t id;
	if (mh_path_id(c, "id", &id) != 0 || mh_body_axum(c, "Report", f, 5) != 0)
		goto out;
	parsed = true;
	if (!compte_rendu_permis(c, &s) || (!mh_publication_transport(c, s.mountpoint) && !mh_station_require_vpn(c)))
		goto out;
	static const char *const STATES[6] = {"downloading", "applied", "confirmed", "failed", "rolled_back", "skipped"};
	bool known = false;
	for (size_t k = 0; k < 6; k++)
		known = known || (strlen(STATES[k]) == f[0].len && !memcmp(STATES[k], f[0].s, f[0].len));
	if (!known) {
		mh_station_error(c, 422, "state", "state : downloading, applied, confirmed, failed, rolled_back ou skipped", -1);
		goto out;
	}
	const char *st = f[0].s;
	if (f[2].present)
		clip_chars(f[2].s, f[2].len, 500, &reason);
	char ids[32];
	mh_i64s(id, ids);
	const char *v[2] = {ids, s.mountpoint};
	static const unsigned t[2] = {MH_OID_INT8, MH_OID_TEXT};
	e = mh_qt(db, SQL_UPD_REP_SELECT, 2, v, nullptr, t);
	if (!mh_db_ok(e)) {
		mh_station_unavailable(c, e);
		e = nullptr;
		goto out;
	}
	if (PQntuples(e) == 0) {
		mh_station_error(c, 404, "not_found", "mise à jour inconnue pour cette station", -1);
		goto out;
	}
	const char *before = PQgetvalue(e, 0, 2);
	bool terminal = !strcmp(before, "confirmed") || !strcmp(before, "failed") || !strcmp(before, "rolled_back") ||
			!strcmp(before, "cancelled");
	bool replayed = terminal && !strcmp(before, st);
	if (terminal && !replayed) {
		char m[128];
		snprintf(m, sizeof m, "mise à jour déjà %s", before);
		mh_station_error(c, 409, "state_final", m, -1);
		goto out;
	}
	if (memchr(st, 0, f[0].len) || (f[1].present && memchr(f[1].s, 0, f[1].len)) ||
	    (reason.data && memchr(reason.data, 0, reason.len))) {
		mh_station_unavailable(c, nullptr);
		goto out;
	}
	const char *ro = PQgetvalue(e, 0, 0), *version = PQgetvalue(e, 0, 4);
	bool failure = !strcmp(st, "failed") || !strcmp(st, "rolled_back");
	if (mh_db_begin(db) != 0) {
		mh_station_unavailable(c, nullptr);
		goto out;
	}
	PGresult *r;
	if (!replayed) {
		char d1[40], d2[40];
		if (f[3].present)
			mh_f64s(f[3].d, d1);
		if (f[4].present)
			mh_f64s(f[4].d, d2);
		const char *v1[5] = {ids, st, f[2].present ? reason.data : nullptr, f[3].present ? d1 : nullptr,
				     f[4].present ? d2 : nullptr};
		static const unsigned t1[5] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT, MH_OID_FLOAT8, MH_OID_FLOAT8};
		if (!mh_db_ok(r = mh_qt(db, SQL_UPD_REP_UPDATE, 5, v1, nullptr, t1)))
			goto fail;
		PQclear(r);
		if (!strcmp(st, "confirmed")) {
			const char *v2[4] = {s.mountpoint, PQgetvalue(e, 0, 5), PQgetvalue(e, 0, 6),
					     f[1].present ? f[1].s : version};
			static const unsigned t2[4] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT};
			if (!mh_db_ok(r = mh_qt(db, SQL_UPD_REP_VERSION, 4, v2, nullptr, t2)))
				goto fail;
			PQclear(r);
		}
		const char *v3[1] = {ro};
		static const unsigned t3[1] = {MH_OID_INT8};
		if (failure) {
			if (!mh_db_ok(r = mh_qt(db, SQL_UPD_REP_FAILURES, 1, v3, nullptr, t3)) || PQntuples(r) != 1)
				goto fail;
			bool pause = mh_db_i64(r, 0, 0) > mh_db_i64(r, 0, 1) && !strcmp(PQgetvalue(r, 0, 2), "running");
			PQclear(r);
			if (pause) {
				if (!mh_db_ok(r = mh_qt(db, SQL_UPD_REP_PAUSED, 1, v3, nullptr, t3)))
					goto fail;
				PQclear(r);
			}
		}
		if (!mh_db_ok(r = mh_qt(db, SQL_UPD_REP_DONE, 1, v3, nullptr, t3)))
			goto fail;
		PQclear(r);
		mh_buf_putf(&msg, "mise à jour %s : %s", version, st);
		if (f[2].present)
			mh_buf_putf(&msg, " (%s)", reason.data);
		json_t *dj = json_pack("{s:I, s:s, s:s, s:o}", "update_id", (json_int_t)id, "state", st, "version", version,
				       "reason", f[2].present ? json_string(reason.data) : json_null());
		int dr = dj ? mh_json_dump(dj, &data) : -1;
		json_decref(dj);
		if (dr != 0 || mh_buf_failed(&msg)) {
			r = nullptr;
			goto fail;
		}
		const char *v4[4] = {s.mountpoint, failure ? "warning" : "info", msg.data, data.data};
		static const unsigned t4[4] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
		if (!mh_db_ok(r = mh_qt(db, SQL_UPD_REP_EVENT, 4, v4, nullptr, t4)))
			goto fail;
		PQclear(r);
	}
	if (mh_db_commit(db) != 0) {
		mh_station_unavailable(c, nullptr);
		goto out;
	}
	mh_upd_sreply(c, 202, json_pack("{s:b, s:b, s:s}", "accepted", 1, "replayed", replayed, "state", st));
	goto out;
fail:
	mh_db_rollback(db);
	mh_station_unavailable(c, r);
out:
	PQclear(e);
	if (parsed)
		mh_fields_free(f, 5);
	mh_buf_free(&reason);
	mh_buf_free(&msg);
	mh_buf_free(&data);
	close_station(c, db, &s);
}
