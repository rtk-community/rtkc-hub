/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Service PPK des rovers (api/rover_ppk.rs, contrat R9 bis) : dépôt du journal RTCM 3 du rover
 * (create), exécution détachée (run_job : un seul calcul à la fois, comme le sémaphore du Rust ;
 * échéance de 10 min), état (status) et positions (positions.csv). Le calcul est dans ppk.c.
 * Écart voulu avec le Rust : un calcul attend sa place en « queued », sans connexion à la base (le
 * Rust le dit déjà « running »), un calcul interrompu est clos au démarrage (mh_ppk_demarrage), et la
 * date du journal est cherchée puis annoncée (ppk_date.h).
 */
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "archive.h"
#include "attente.h"
#include "chrono.h"
#include "comptes.h"
#include "fond.h"
#include "json.h"
#include "log.h"
#include "mh_auth.h"
#include "outils_routes.h"
#include "ppk.h"
#include "query.h"
#include "rinex_job.h"
#include "routes.h"
#include "routes_bases.h"
#include "routes_upd.h"
#include "rover_devices.h"
#include "point_reference.h"
#include "sql_point_reference.h"
#include "sql_rust.h"
#include "station.h"

#include "mh_common.h"

#define MAX_ROVER_BYTES ((size_t)32 * 1024 * 1024)
#define PER_DAY 20
#define FILES_TTL_H 24
#define MH_OID_UUID 2950u
#define MH_OID_TIMESTAMPTZ 1184u

/* rover_ppk::job_json */
static json_t *job_json(const PGresult *r)
{
	int kf = mh_upd_col(r, "finished_at");
	bool fin = kf >= 0 && !PQgetisnull(r, 0, kf);
	json_t *exp = json_null();
	if (fin) {
		int64_t s;
		int32_t ns;
		char t[48];
		if (mh_pg_ts(PQgetvalue(r, 0, kf), &s, &ns) && mh_utc_fmt(s + FILES_TTL_H * 3600, ns, t)) {
			json_decref(exp);
			exp = json_string(t);
		}
	}
	const char *id = PQgetvalue(r, 0, mh_upd_col(r, "id"));
	char url[96];
	snprintf(url, sizeof url, "/api/v1/rover/ppk/%s/positions.csv", id);
	int kfr = mh_upd_col(r, "from_utc"), kto = mh_upd_col(r, "to_utc");
	return json_pack("{s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:s, s:i}", "job_id",
			 mh_upd_text(r, 0, mh_upd_col(r, "id")), "state", mh_upd_text(r, 0, mh_upd_col(r, "state")),
			 "mountpoint", mh_upd_text(r, 0, mh_upd_col(r, "mountpoint")), "rover_bytes",
			 mh_upd_i64(r, 0, mh_upd_col(r, "rover_bytes")), "q", mh_upd_f64(r, 0, mh_upd_col(r, "q")),
			 "from_utc", PQgetisnull(r, 0, kfr) ? json_null() : mh_utc3_cell(r, 0, kfr), "to_utc",
			 PQgetisnull(r, 0, kto) ? json_null() : mh_utc3_cell(r, 0, kto), "error",
			 mh_upd_text(r, 0, mh_upd_col(r, "error")), "summary", mh_upd_val(r, 0, mh_upd_col(r, "summary")),
			 "created_at_utc", mh_utc3_cell(r, 0, mh_upd_col(r, "created_at")), "finished_at_utc",
			 fin ? mh_utc3_cell(r, 0, kf) : json_null(), "expires_at_utc", exp, "positions_url", url,
			 "poll_after_s", 10);
}

/* ------------------------------------------------------------------ run_job */

/* Place unique de calcul PPK dans le back-office (sémaphore à une place du Rust). */
static pthread_mutex_t slot = PTHREAD_MUTEX_INITIALIZER;

/* Travail lancé. La date donnée avec la demande reste en mémoire : un redémarrage du hub clôt le calcul. */
typedef struct {
	char id[17];
	bool a_near;
	double near_s;
} travail;

/* Dit la date retenue et sa source au bout d'un échec ; supposée : comment la donner. */
static void dire_date(const mh_ppk_date *d, char *err, size_t el)
{
	char j[16];
	size_t n = strlen(err);
	while (n > 0 && (err[n - 1] == ' ' || err[n - 1] == ':')) /* pas de détail à la suite du texte */
		n--;
	(void)mh_ppk_jour(d->debut_unix, j);
	if (d->deux_semaines && d->source == MH_PPK_SUPPOSEE) {
		char autre[16];
		snprintf(err + n, el - n,
			 " (journal enregistré autour d'un changement de semaine : essayé au %s et au %s ; déposer à nouveau "
			 "avec near=AAAA-MM-JJ)",
			 mh_ppk_jour(d->debut_unix + 604800.0, autre), j);
	} else if (d->source == MH_PPK_SUPPOSEE)
		snprintf(err + n, el - n,
			 " (date supposée du journal, qui ne la porte pas : %s ; si ce n'est pas la bonne, déposer à "
			 "nouveau avec near=AAAA-MM-JJ)",
			 j);
	else
		snprintf(err + n, el - n, " (journal du %s, date %s)", j,
			 d->source == MH_PPK_DEMANDE ? "donnée avec la demande" : "lue dans le journal");
}

static json_t *date_json(const mh_ppk_date *d)
{
	char t[48];
	double s = floor(d->debut_unix);
	if (!mh_utc_fmt((int64_t)s, (int32_t)((d->debut_unix - s) * 1e3) * 1000000, t))
		return nullptr;
	json_t *o = json_pack("{s:s, s:s}", "start_utc", t, "source", mh_ppk_source_nom(d->source));
	if (o && d->source == MH_PPK_SUPPOSEE &&
	    json_object_set_new(o, "note",
				json_string("le journal ne porte pas sa date : dernière semaine possible retenue ; pour un "
					    "journal plus ancien, donner sa date avec near")) != 0) {
		json_decref(o);
		return nullptr;
	}
	return o;
}

/* Appelé avec la place de calcul. */
static int job_inner(mh_app *app, mh_db *db, const travail *tr, char *err, size_t el)
{
	const char *id = tr->id;
	double deadline = mh_ppk_mono_s() + MH_PPK_MAX_COMPUTE_S;
	const char *v1[1] = {id};
	static const unsigned t1[1] = {MH_OID_TEXT};
	/* SQL_PPK_RUNNING, sauf un travail effacé avec son compte ou clos pendant l'attente : rien à faire. */
	PGresult *r = mh_qt(db, "UPDATE ppk_jobs SET state = 'running' WHERE id = $1 AND finished_at IS NULL", 1, v1,
			    nullptr, t1);
	bool ok = mh_db_ok(r);
	if (ok && !strcmp(PQcmdTuples(r), "0")) {
		PQclear(r);
		return 0;
	}
	if (!ok)
		snprintf(err, el, "%s", r ? PQresultErrorMessage(r) : "base injoignable");
	PQclear(r);
	if (!ok)
		return -1;
	PGresult *j = mh_qt(db, SQL_PPK_LOAD, 1, v1, nullptr, t1), *b = nullptr;
	if (!mh_db_ok(j) || PQntuples(j) != 1) {
		snprintf(err, el, "%s",
			 mh_db_ok(j) ? "no rows returned by a query that expected to return at least one row"
				     : (j ? PQresultErrorMessage(j) : "base injoignable"));
		PQclear(j);
		return -1;
	}
	int rc = -1;
	char *mp = strdup(PQgetvalue(j, 0, mh_upd_col(j, "mountpoint")));
	double q = strtod(PQgetvalue(j, 0, mh_upd_col(j, "q")), nullptr);
	mh_buf rover;
	mh_buf_init(&rover, 0);
	mh_ppk_result res = {0};
	bool has_res = false;
	json_t *sv = nullptr;
	if (!mp) {
		snprintf(err, el, "mémoire");
		goto out;
	}
	const char *vb[1] = {mp};
	b = mh_qt(db, SQL_PPK_BASE_REF_POINT, 1, vb, nullptr, t1);
	if (!mh_db_ok(b) || PQntuples(b) != 1) {
		snprintf(err, el, "%s",
			 mh_db_ok(b) ? "no rows returned by a query that expected to return at least one row"
				     : (b ? PQresultErrorMessage(b) : "base injoignable"));
		goto out;
	}
	/* colonnes : ref_x, ref_y, ref_z, ref_source, ref_frame, receiver, gen, antenna */
	if (PQgetisnull(b, 0, 0) || PQgetisnull(b, 0, 1) || PQgetisnull(b, 0, 2)) {
		snprintf(err, el, "la base n'a pas de coordonnée de référence");
		goto out;
	}
	double pos[3] = {strtod(PQgetvalue(b, 0, 0), nullptr), strtod(PQgetvalue(b, 0, 1), nullptr),
			 strtod(PQgetvalue(b, 0, 2), nullptr)};
	/* Propre au hub C : base calculée à l'ARP ; repère au sol sans hauteur sûre : pas de calcul, les
	 * altitudes seraient fausses de toute la hauteur d'antenne (point_reference.h). */
	mh_position_antenne pa;
	char refus[300];
	if (!mh_position_antenne_lue(b, 0, 8, pos, &pa, refus, sizeof refus)) {
		snprintf(err, el, "coordonnée de la base inutilisable : %s", refus);
		goto out;
	}
	memcpy(pos, pa.pos, sizeof pos);
	json_t *rcv = PQgetisnull(b, 0, 5) ? nullptr : mh_json_parse_serde(PQgetvalue(b, 0, 5), strlen(PQgetvalue(b, 0, 5)));
	const json_t *rs = json_object_get(rcv, "receiver");
	char *receiver = strdup(json_is_string(rs) ? json_string_value(rs) : "");
	json_decref(rcv);
	if (!receiver) {
		snprintf(err, el, "mémoire");
		goto out;
	}
	char dir[4096], f[4200];
	snprintf(dir, sizeof dir, "%s/_jobs/%s", app->cfg.archive_dir, id);
	snprintf(f, sizeof f, "%s/rover.rtcm3", dir);
	FILE *fp = fopen(f, "rbe");
	if (!fp) {
		snprintf(err, el, "%s (os error %d)", strerror(errno), errno);
		free(receiver);
		goto out;
	}
	char tmp[65536];
	size_t k;
	while ((k = fread(tmp, 1, sizeof tmp, fp)) > 0)
		mh_buf_put(&rover, tmp, k);
	fclose(fp);
	int64_t now_s, unused;
	int32_t now_ns;
	mh_now_utc(&now_s, &now_ns);
	(void)unused;
	mh_ppk_job pj = {
	    .archive_dir = app->cfg.archive_dir,
	    .mountpoint = mp,
	    .rover = (const uint8_t *)(rover.data ? rover.data : ""),
	    .rover_len = rover.len,
	    .base_pos = {pos[0], pos[1], pos[2]},
	    .q = q,
	    .base_receiver = receiver,
	    .now_s = (double)now_s,
	    .deadline_mono_s = deadline,
	    .a_near = tr->a_near,
	    .near_s = tr->near_s,
	};
	int cr = mh_buf_failed(&rover) ? -1 : mh_ppk_compute(&pj, &res, err, el);
	free(receiver);
	if (cr != 0) {
		if (res.date_utile)
			dire_date(&res.date, err, el);
		goto out;
	}
	has_res = true;
	snprintf(f, sizeof f, "%s/positions.csv", dir);
	if (mh_write_file(f, res.csv.data ? res.csv.data : "", res.csv.len, err, el) != 0)
		goto out;
	if (res.summary.solved == 0) {
		snprintf(err, el, "aucune époque résolue : %s", res.summary.last_error ? res.summary.last_error : "");
		dire_date(&res.date, err, el);
		goto out;
	}
	const char *state =
	    (double)res.summary.paired >= 0.9 * (double)res.summary.rover_epochs ? "done" : "partial";
	sv = mh_ppk_summary_json(&res.summary);
	char gen[64];
	snprintf(gen, sizeof gen, "rtkc-hub %s", MH_VERSION);
	json_t *ref = json_pack(
	    "{s:s, s:f, s:f, s:f, s:o, s:I, s:o, s:s}", "point",
	    pa.point == MH_RP_ARP ? "ARP" : mh_ref_point_name(pa.point), "x_m", pos[0], "y_m", pos[1], "z_m", pos[2],
	    "source", PQgetisnull(b, 0, 3) ? json_null() : json_string(PQgetvalue(b, 0, 3)), "generation",
	    (json_int_t)mh_db_i64(b, 0, 6), "frame", PQgetisnull(b, 0, 4) ? json_null() : json_string(PQgetvalue(b, 0, 4)),
	    "note", "positions du rover dans le repère de la coordonnée de référence de la base");
	if (!sv || !ref || !mh_reference_periode(b, 12, res.from_s, 0, ref)) {
		json_decref(ref);
		snprintf(err, el, "référence indisponible");
		goto out;
	}
	if (json_object_set_new(sv, "date", date_json(&res.date)) != 0 ||
	    json_object_set_new(sv, "reference", ref) != 0 ||
	    json_object_set_new(sv, "generator", json_string(gen)) != 0) {
		snprintf(err, el, "mémoire");
		goto out;
	}
	mh_buf js;
	mh_buf_init(&js, 0);
	char fpg[64], tpg[64];
	if (mh_json_dump(sv, &js) != 0 || mh_buf_failed(&js) || !mh_chrono_pg(res.from_s, 0, fpg) ||
	    !mh_chrono_pg(res.to_s, 0, tpg)) {
		mh_buf_free(&js);
		snprintf(err, el, "mémoire");
		goto out;
	}
	const char *v5[5] = {id, state, js.data, fpg, tpg};
	static const unsigned t5[5] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB, MH_OID_TIMESTAMPTZ, MH_OID_TIMESTAMPTZ};
	r = mh_qt(db, SQL_PPK_DONE, 5, v5, nullptr, t5);
	mh_buf_free(&js);
	if (!mh_db_ok(r)) {
		snprintf(err, el, "%s", r ? PQresultErrorMessage(r) : "base injoignable");
		PQclear(r);
		goto out;
	}
	PQclear(r);
	rc = 0;
out:
	json_decref(sv);
	if (has_res)
		mh_ppk_result_free(&res);
	mh_buf_free(&rover);
	free(mp);
	PQclear(b);
	PQclear(j);
	return rc;
}

static void run_job(mh_app *app, void *arg)
{
	const travail *tr = arg;
	/* Un seul calcul à la fois (audit F-06) : les autres attendent leur tour. La connexion n'est
	 * prise qu'une fois la place obtenue : la file ne vide pas le groupe de connexions du hub. */
	pthread_mutex_lock(&slot);
	mh_db *db = mh_db_acquire(app->db, 30000);
	if (!db) {
		pthread_mutex_unlock(&slot);
		mh_warn("PPK : base injoignable");
		return;
	}
	char err[1024];
	if (job_inner(app, db, tr, err, sizeof err) != 0) {
		mh_warn("PPK : travail en échec : %s", err);
		const char *v[2] = {tr->id, err};
		static const unsigned t[2] = {MH_OID_TEXT, MH_OID_TEXT};
		PQclear(mh_qt(db, SQL_PPK_FAILED, 2, v, nullptr, t));
	}
	mh_db_release(app->db, db);
	pthread_mutex_unlock(&slot);
}

void mh_ppk_demarrage(mh_db *db)
{
	PGresult *r = mh_q(db,
			   "UPDATE ppk_jobs SET state = 'failed', error = 'interrompu par un redémarrage du hub',"
			   " finished_at = now() WHERE state IN ('queued', 'running')",
			   0, nullptr, nullptr);
	/* Le hub démarre quand même : le tour de l'heure de mh-poller les clôt 24 h après leur dépôt. */
	if (!mh_db_ok(r))
		mh_warn("PPK : calculs interrompus non clos au démarrage : %s",
			r ? PQresultErrorMessage(r) : "base injoignable");
	PQclear(r);
}

/* ------------------------------------------------------------------ create */

/* rm -r d'un dossier de travail (un niveau de fichiers) */
static void remove_job_dir(const char *dir)
{
	char f[4200];
	snprintf(f, sizeof f, "%s/rover.rtcm3", dir);
	unlink(f);
	rmdir(dir);
}

/* POST /api/v1/rover/ppk?mountpoint=XXXX[&q=…][&near=…] */
void mh_h_rover_ppk_create(mh_ctx *c)
{
	/* Quota compté une seule fois : au passage d'avant le corps s'il y en a un (voir plus bas). */
	if (!c->body_resumed && !mh_rover_rate_limit(c))
		return;
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_device d;
	PGresult *r = nullptr;
	mh_qfield q[3] = {
	    {.name = "mountpoint", .type = MH_Q_STR}, {.name = "q", .type = MH_Q_F64}, {.name = "near", .type = MH_Q_STR}};
	int dr = mh_device_auth(c, db, &d);
	if (dr == 0)
		mh_station_error(c, 401, "token_missing", "jeton d'appareil refusé", -1);
	if (dr != 1)
		goto out;
	/* Query<PpkQuery> : mountpoint obligatoire */
	if (mh_query(c, q, 3) != 0)
		goto out;
	if (!q[0].present) {
		static const char m[] = "Failed to deserialize query string: missing field `mountpoint`";
		mh_resp_text(c, 400, "text/plain; charset=utf-8", m, sizeof m - 1);
		goto out;
	}
	travail demande = {.a_near = q[2].present};
	if (demande.a_near) {
		int64_t s;
		int32_t ns;
		char m[120];
		mh_now_utc(&s, &ns);
		if (mh_ppk_near(q[2].s, q[2].len, (double)s, &demande.near_s, m, sizeof m) != 0) {
			mh_station_error(c, 400, "invalid_near", m, -1);
			goto out;
		}
	}
	/* Le journal (32 Mio au plus) n'est lu qu'après le quota, le jeton de l'appareil et la
	 * requête, comme l'extracteur Bytes du Rust placé après Device et Query (H-02). */
	if (mh_body_deferred(c))
		goto out;
	if (!mh_device_require(c, &d, "files:request"))
		goto out;
	if (c->app->cfg.archive_days <= 0) {
		mh_station_error(c, 503, "rinex_unavailable", "archive des bases désactivée sur ce hub (HUB_ARCHIVE_DAYS)",
				 -1);
		goto out;
	}
	char key[37];
	if (!mh_rinex_idem_key(c, key)) {
		mh_station_error(c, 400, "idempotency_key_required", "en-tête Idempotency-Key (UUID) obligatoire", -1);
		goto out;
	}
	if (c->body_len > MAX_ROVER_BYTES) {
		mh_station_error(c, 413, "log_too_large", "journal de 32 Mio au plus", -1);
		goto out;
	}
	if (c->body_len < 64) {
		mh_station_error(c, 422, "invalid_body", "journal RTCM 3 du rover attendu dans le corps", -1);
		goto out;
	}
	char sha[65];
	mh_sha256_hex(c->body, c->body_len, sha);
	if (demande.a_near) {
		/* La date fait partie de la demande : même clé et autre date, c'est une autre demande. */
		char avec[128];
		int k = snprintf(avec, sizeof avec, "%s near=%.3f", sha, demande.near_s);
		mh_sha256_hex(avec, (size_t)k, sha);
	}
	const char *vk[2] = {d.id, key};
	static const unsigned tk[2] = {MH_OID_TEXT, MH_OID_UUID};
	r = mh_qt(db, SQL_PPK_IDEM, 2, vk, nullptr, tk);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		r = nullptr;
		goto out;
	}
	if (PQntuples(r) == 1) {
		if (strcmp(PQgetvalue(r, 0, mh_upd_col(r, "body_sha256")), sha) != 0)
			mh_station_error(c, 422, "idempotency_conflict", "clé déjà utilisée pour une autre demande", -1);
		else
			mh_rinex_reply(c, 202, job_json(r), true);
		goto out;
	}
	PQclear(r);
	r = nullptr;
	double qv = q[1].present ? q[1].f : MH_PPK_DEFAULT_Q;
	if (!(qv >= 0.0 && qv <= 100000.0)) {
		mh_station_error(c, 422, "invalid_q", "q de 0 (immobile) à 100000 m²/s", -1);
		goto out;
	}
	if (!mh_archive_safe_mount(q[0].s, q[0].len)) {
		mh_station_error(c, 422, "invalid_body", "mountpoint requis", -1);
		goto out;
	}
	const char *vb[1] = {q[0].s};
	static const unsigned tb[1] = {MH_OID_TEXT};
	r = mh_qt(db, SQL_PPK_BASE MH_ATTENTE_INCONNUE, 1, vb, nullptr, tb);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		r = nullptr;
		goto out;
	}
	if (PQntuples(r) != 1) {
		mh_station_error(c, 404, "mountpoint_unknown", "base inconnue", -1);
		goto out;
	}
	if (strcmp(PQgetvalue(r, 0, 0), "local") != 0 || !strcmp(PQgetvalue(r, 0, 1), "archived")) {
		mh_station_error(c, 404, "mountpoint_unknown", "PPK servi avec les bases réelles de ce caster seulement", -1);
		goto out;
	}
	if (!mh_db_bool(r, 0, 2)) {
		mh_station_error(c, 403, "rinex_not_allowed",
				 "le propriétaire de la base ne sert pas ses données de post-traitement", -1);
		goto out;
	}
	PQclear(r);
	const char *vd[1] = {d.id};
	r = mh_qt(db, SQL_PPK_TODAY, 1, vd, nullptr, tb);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		r = nullptr;
		goto out;
	}
	if (mh_db_i64(r, 0, 0) >= PER_DAY) {
		mh_station_error(c, 429, "quota_exceeded", "20 calculs PPK par jour et par appareil", 3600);
		goto out;
	}
	PQclear(r);
	r = nullptr;
	char id[17], dir[4096], f[4200], err[512];
	if (mh_random_token(id, 16) != 0) {
		mh_station_unavailable(c, nullptr);
		goto out;
	}
	snprintf(dir, sizeof dir, "%s/_jobs/%s", c->app->cfg.archive_dir, id);
	if (mh_mkdir_p(dir) != 0) {
		snprintf(err, sizeof err, "%s (os error %d)", strerror(errno), errno);
		mh_station_error(c, 500, "io", err, -1);
		goto out;
	}
	snprintf(f, sizeof f, "%s/rover.rtcm3", dir);
	if (mh_write_file(f, c->body, c->body_len, err, sizeof err) != 0) {
		remove_job_dir(dir);
		mh_station_error(c, 500, "io", err, -1);
		goto out;
	}
	char bl[32], qs[40];
	snprintf(bl, sizeof bl, "%zu", c->body_len);
	mh_f64s(qv, qs);
	const char *vi[7] = {id, d.id, key, sha, q[0].s, bl, qs};
	static const unsigned ti[7] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_UUID, MH_OID_TEXT,
				       MH_OID_TEXT, MH_OID_INT8, MH_OID_FLOAT8};
	r = mh_qt(db, SQL_PPK_INSERT, 7, vi, nullptr, ti);
	if (!mh_db_ok(r)) {
		/* Sans ligne en base, la purge ne retrouverait jamais ce journal de rover. */
		remove_job_dir(dir);
		mh_station_unavailable(c, r);
		r = nullptr;
		goto out;
	}
	if (PQntuples(r) != 1) {
		remove_job_dir(dir);
		PQclear(r);
		r = mh_qt(db, SQL_PPK_IDEM2, 2, vk, nullptr, tk);
		if (!mh_db_ok(r) || PQntuples(r) != 1) {
			mh_station_unavailable(c, mh_db_ok(r) ? nullptr : r);
			if (!mh_db_ok(r))
				r = nullptr;
			goto out;
		}
		mh_rinex_reply(c, 202, job_json(r), true);
		goto out;
	}
	travail *job = malloc(sizeof *job);
	if (job) {
		*job = demande;
		memcpy(job->id, id, sizeof job->id);
	}
	if (!job || mh_fond_lancer(c->app, run_job, job, free) != 0) {
		mh_warn("PPK : travail non lancé");
		const char *vf[2] = {id, "calcul non lancé"};
		static const unsigned tf[2] = {MH_OID_TEXT, MH_OID_TEXT};
		PQclear(mh_qt(db, SQL_PPK_FAILED, 2, vf, nullptr, tf));
	}
	mh_rinex_reply(c, 202, job_json(r), false);
out:
	PQclear(r);
	mh_qfields_free(q, 3);
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ lecture */

/* Extracteurs : limite par adresse, Device, Path ; puis portée et own_job. */
static PGresult *own_job(mh_ctx *c, mh_db *db, mh_device *d, const char **id, size_t *idl)
{
	int dr = mh_device_auth(c, db, d);
	if (dr == 0)
		mh_station_error(c, 401, "token_missing", "jeton d'appareil refusé", -1);
	if (dr != 1)
		return nullptr;
	if (!(*id = mh_bases_path(c, "job", idl)))
		return nullptr;
	if (!mh_device_require(c, d, "files:request"))
		return nullptr;
	if (memchr(*id, 0, *idl)) {
		mh_station_unavailable(c, nullptr);
		return nullptr;
	}
	const char *v[2] = {*id, d->id};
	static const unsigned t[2] = {MH_OID_TEXT, MH_OID_TEXT};
	PGresult *r = mh_qt(db, SQL_PPK_OWN, 2, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		return nullptr;
	}
	if (PQntuples(r) != 1) {
		PQclear(r);
		mh_station_error(c, 404, "job_unknown", "travail inconnu", -1);
		return nullptr;
	}
	return r;
}

/* GET /api/v1/rover/ppk/{job} */
void mh_h_rover_ppk_status(mh_ctx *c)
{
	if (!mh_rover_rate_limit(c))
		return;
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_device d;
	const char *id;
	size_t idl;
	PGresult *r = own_job(c, db, &d, &id, &idl);
	if (r)
		mh_rinex_reply(c, 200, job_json(r), false);
	PQclear(r);
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/rover/ppk/{job}/positions.csv */
void mh_h_rover_ppk_positions(mh_ctx *c)
{
	if (!mh_rover_rate_limit(c))
		return;
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_device d;
	const char *id;
	size_t idl;
	PGresult *r = own_job(c, db, &d, &id, &idl);
	if (!r)
		goto out;
	const char *state = PQgetvalue(r, 0, mh_upd_col(r, "state"));
	if (strcmp(state, "done") != 0 && strcmp(state, "partial") != 0) {
		char m[64];
		snprintf(m, sizeof m, "travail %s", state);
		mh_station_error(c, 409, "job_not_ready", m, 10);
		goto out;
	}
	bool alnum = true;
	for (size_t i = 0; i < idl; i++) {
		char ch = id[i];
		alnum = alnum && ((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z'));
	}
	if (!alnum) {
		mh_station_error(c, 404, "job_unknown", "travail inconnu", -1);
		goto out;
	}
	char p[4200];
	snprintf(p, sizeof p, "%s/_jobs/%s/positions.csv", c->app->cfg.archive_dir, id);
	FILE *f = fopen(p, "rbe");
	mh_buf b;
	mh_buf_init(&b, 0);
	char tmp[65536];
	size_t k;
	bool ok = f != nullptr;
	while (f && (k = fread(tmp, 1, sizeof tmp, f)) > 0)
		mh_buf_put(&b, tmp, k);
	if (f && ferror(f))
		ok = false;
	if (f)
		fclose(f);
	if (!ok || mh_buf_failed(&b)) {
		mh_buf_free(&b);
		mh_station_error(c, 410, "file_expired", "fichier expiré ou absent", -1);
		goto out;
	}
	mh_resp_text(c, 200, "text/csv; charset=us-ascii", b.data ? b.data : "", b.len);
	mh_buf_free(&b);
	mh_resp_header(&c->resp, "cache-control", "no-store");
	char cd[96];
	snprintf(cd, sizeof cd, "attachment; filename=\"%s-positions.csv\"", id);
	mh_resp_header(&c->resp, "content-disposition", cd);
out:
	PQclear(r);
	mh_db_release(c->app->db, db);
}
