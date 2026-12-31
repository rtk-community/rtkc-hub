/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * RINEX de la base pour le post-traitement (api/rover_rinex.rs, contrat R9) : création d'un
 * travail (create), exécution détachée (run_job : tokio::spawn du Rust, ici un fil de fond.c)
 * et production partagée avec le portail RINEX (produce). La lecture des travaux (status, files,
 * download) est dans routes_rover_events.c.
 */
#include <errno.h>
#include <malloc.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "archive.h"
#include "archive_reglage.h"
#include "attente.h"
#include "chrono.h"
#include "comptes.h"
#include "disque_separe.h"
#include "fond.h"
#include "json.h"
#include "log.h"
#include "mh_auth.h"
#include "outils_routes.h"
#include "rinex_job.h"
#include "routes_upd.h"
#include "routes.h"
#include "rover.h"
#include "rover_devices.h"
#include "serde.h"
#include "point_reference.h"
#include "sql_point_reference.h"
#include "sql_rust.h"
#include "station.h"
#include "text.h"
#include "travaux_fichiers.h"

#include "mh_common.h"

#define MAX_SPAN_H 24
#define PER_DAY 20
#define MH_OID_UUID 2950u
#define MH_OID_TIMESTAMPTZ 1184u

/* ------------------------------------------------------------------ outils communs */

/* Idempotency-Key : UUID (forme canonique), ou faux. */
bool mh_rinex_idem_key(const mh_ctx *c, char key[37])
{
	const mh_slice *k = mh_header_str(c, "idempotency-key");
	if (!k)
		return false;
	const char *p = k->p;
	size_t n = k->n;
	while (n && (*p == ' ' || *p == '\t')) {
		p++;
		n--;
	}
	while (n && (p[n - 1] == ' ' || p[n - 1] == '\t'))
		n--;
	return mh_uuid_parse(p, n, key);
}

/* reply(status, v, replayed) des travaux des rovers. Prend `v`. */
void mh_rinex_reply(mh_ctx *c, int status, json_t *v, bool replayed)
{
	mh_station_reply(c, status, v);
	if (replayed && c->resp.status == status)
		mh_resp_header(&c->resp, "idempotent-replayed", "true");
}

/* ------------------------------------------------------------------ produce */

/* Texte d'un horodatage (secondes, nanosecondes) comme station::utc, en valeur JSON. */
static json_t *utc_ms(int64_t ms)
{
	int64_t s = ms >= 0 ? ms / 1000 : (ms - 999) / 1000;
	int32_t ns = (int32_t)((ms - s * 1000) * 1000000);
	char t[48];
	return mh_utc_fmt(s, ns, t) ? json_string(t) : json_null();
}

static json_t *opt_text(const PGresult *r, int k)
{
	return PQgetisnull(r, 0, k) ? json_null() : json_string(PQgetvalue(r, 0, k));
}

static double duree_s(int64_t from_s, int32_t from_ns, int64_t to_s, int32_t to_ns)
{
	return (double)(to_s - from_s) + (double)(to_ns - from_ns) / 1e9;
}

int mh_rinex_produce(mh_db *db, const mh_config *cfg, const char *mp, int64_t from_s, int32_t from_ns, int64_t to_s,
		     int32_t to_ns, double interval, char *const *systems, size_t nsys, mh_arch_product *prod,
		     json_t **receipt, char *err, size_t el)
{
	*receipt = nullptr;
	memset(prod, 0, sizeof *prod);
	/* Aussi pour un travail inscrit avant ce plafond. */
	if (mh_rinex_trop_grand(duree_s(from_s, from_ns, to_s, to_ns), interval, err, el))
		return -1;
	const char *v[1] = {mp};
	static const unsigned t[1] = {MH_OID_TEXT};
	PGresult *b = mh_qt(db, SQL_RJ_PRODUCE_POINT, 1, v, nullptr, t);
	if (!mh_db_ok(b)) {
		snprintf(err, el, "%s", b ? PQresultErrorMessage(b) : "base injoignable");
		PQclear(b);
		return -1;
	}
	if (PQntuples(b) != 1) {
		PQclear(b);
		snprintf(err, el, "no rows returned by a query that expected to return at least one row");
		return -1;
	}
	int rc = -1;
	mh_arch_hour *files = nullptr;
	size_t nf = 0;
	bool has_xyz = !PQgetisnull(b, 0, 0) && !PQgetisnull(b, 0, 1) && !PQgetisnull(b, 0, 2);
	double xyz[3] = {0, 0, 0};
	for (int k = 0; has_xyz && k < 3; k++)
		xyz[k] = strtod(PQgetvalue(b, 0, k), nullptr);
	/* Propre au hub C : coordonnées ramenées à l'ARP et point annoncé (point_reference.h). Repère au sol
	 * sans hauteur sûre : aucune coordonnée, plutôt qu'une fausse antenne. */
	const char *point = "ARP";
	char note[400] = "coordonnée diffusée par la base (1005/1006) ; repère et époque non qualifiés par le hub";
	if (has_xyz) {
		mh_position_antenne pa;
		char refus[300];
		if (!mh_position_antenne_lue(b, 0, 7, xyz, &pa, refus, sizeof refus)) {
			has_xyz = false;
			point = mh_ref_point_name(MH_RP_MARKER);
			memset(xyz, 0, sizeof xyz);
			snprintf(note, sizeof note, "coordonnées non données : %s", refus);
		} else {
			memcpy(xyz, pa.pos, sizeof xyz);
			if (pa.ramenee)
				snprintf(note, sizeof note,
					 "référence au repère au sol ramenée à l'ARP (hauteur d'antenne %.4f m) ; repère et "
					 "époque non qualifiés par le hub",
					 pa.hauteur_m);
			else if (pa.point == MH_RP_APC_L1) {
				point = mh_ref_point_name(MH_RP_APC_L1);
				snprintf(note, sizeof note,
					 "coordonnée au centre de phase L1 de l'antenne, pas à l'ARP ; repère "
					 "et époque non qualifiés par le hub");
			}
		}
	}
	/* Antenne retenue par le hub (document 12) : 1033 réelle, sinon type déclaré. */
	const char *ant = PQgetisnull(b, 0, 6) ? "" : PQgetvalue(b, 0, 6);
	size_t al = strlen(ant), a0, tl;
	/* trim_end (blancs Unicode) */
	mh_trim_unicode(ant, al, &a0, &tl);
	size_t end = a0 + tl;
	char *ant_te = strndup(ant, a0 + tl == 0 ? 0 : end);
	if (tl == 0) {
		free(ant_te);
		ant_te = strdup("");
	}
	json_t *meta = PQgetisnull(b, 0, 5) ? nullptr : mh_json_parse_serde(PQgetvalue(b, 0, 5), strlen(PQgetvalue(b, 0, 5)));
	const json_t *model = json_object_get(json_object_get(meta, "receiver"), "model");
	char *recv = strdup(json_is_string(model) ? json_string_value(model) : "RTCM");
	json_decref(meta);
	if (!ant_te || !recv) {
		snprintf(err, el, "mémoire");
		goto out;
	}
	mh_arch_request req = {
		.mountpoint = mp,
		.from_ms = from_s * 1000 + from_ns / 1000000,
		.to_ms = to_s * 1000 + to_ns / 1000000,
		.interval_s = interval,
		.has_xyz = has_xyz,
		.antenna_type = ant_te,
		.antenna_height_m = 0.0,
		.receiver_type = recv,
	};
	memcpy(req.xyz, xyz, sizeof xyz);
	for (size_t i = 0; i < nsys && req.nsystems < 8; i++)
		if (mh_rinex_sys_of(systems[i], strlen(systems[i]), &req.systems[req.nsystems]))
			req.nsystems++;
	if (mh_archive_hours(cfg->archive_dir, mp, from_s, to_s, &files, &nf) != 0) {
		snprintf(err, el, "mémoire");
		goto out;
	}
	if (nf == 0) {
		snprintf(err, el, "aucune donnée archivée pour cette période");
		goto out;
	}
	if (mh_archive_build(files, nf, &req, prod, err, el) != 0)
		goto out;
	if (prod->epochs == 0) {
		snprintf(err, el, "aucune époque d'observation dans la période");
		goto out;
	}
	double coverage = 100.0 * (double)prod->epochs / (double)(prod->expected > 1 ? prod->expected : 1);
	char so[65], sn[65];
	mh_sha256_hex(prod->obs, prod->obs_len, so);
	mh_sha256_hex(prod->nav, prod->nav_len, sn);
	json_t *sys = json_array(), *gaps = json_array();
	for (size_t i = 0; sys && i < nsys; i++)
		if (json_array_append_new(sys, json_string(systems[i])) != 0) {
			json_decref(sys);
			sys = nullptr;
		}
	for (size_t i = 0; gaps && i < prod->ngaps; i++)
		if (json_array_append_new(gaps, json_pack("{s:o, s:o}", "from_utc", utc_ms(prod->gaps[i][0]), "to_utc",
							  utc_ms(prod->gaps[i][1]))) != 0) {
			json_decref(gaps);
			gaps = nullptr;
		}
	char fu[48], tu[48];
	bool dates = mh_utc_fmt(from_s, from_ns, fu) && mh_utc_fmt(to_s, to_ns, tu);
	size_t z0, zl;
	mh_trim_unicode(ant, al, &z0, &zl);
	char gen[64];
	snprintf(gen, sizeof gen, "rtkc-hub %s", MH_VERSION);
	*receipt = sys && gaps && dates ? json_pack(
		"{s:s, s:s, s:s, s:f, s:o, s:I, s:I, s:f, s:o, s:I, s:{s:s, s:o, s:o, s:o, s:o, s:I, s:n, s:s}, s:o, "
		"s:{s:s, s:s}, s:s}",
		"mountpoint", mp, "from_utc", fu, "to_utc", tu, "interval_s", interval, "systems", sys, "epochs",
		(json_int_t)prod->epochs, "expected_epochs", (json_int_t)prod->expected, "coverage_pct",
		round(coverage * 10.0) / 10.0, "gaps", gaps, "ephemerides", (json_int_t)prod->ephemerides, "reference",
		"point", point, "x_m", has_xyz ? json_real(xyz[0]) : json_null(), "y_m",
		has_xyz ? json_real(xyz[1]) : json_null(), "z_m", has_xyz ? json_real(xyz[2]) : json_null(), "source",
		opt_text(b, 3), "generation", (json_int_t)mh_db_i64(b, 0, 4), "frame", "note",
		note, "antenna_type",
		zl == 0 ? json_null() : json_string(ant_te), "sha256", "obs", so, "nav", sn, "generator", gen)
						  : nullptr;
	if (!*receipt) {
		json_decref(sys);
		json_decref(gaps);
		snprintf(err, el, "mémoire");
		goto out;
	}
	if (!mh_reference_periode(b, 11, from_s, from_ns, json_object_get(*receipt, "reference"))) {
		json_decref(*receipt);
		*receipt = nullptr;
		snprintf(err, el, "référence indisponible");
		goto out;
	}
	rc = 0;
out:
	if (rc != 0)
		mh_arch_product_free(prod);
	mh_archive_hours_free(files, nf);
	free(ant_te);
	free(recv);
	PQclear(b);
	return rc;
}

/* ------------------------------------------------------------------ run_job */

/* Fichiers d'un travail : <archive>/_jobs/<id>/ */
static void job_dir(const mh_config *cfg, const char *id, char *out, size_t n)
{
	snprintf(out, n, "%s/_jobs/%s", cfg->archive_dir, id);
}

/* Travail effacé avec son compte ou son appareil pendant l'exécution : la mise à jour finale `r` ne
 * touche aucune ligne, et le dossier que ce travail vient de recréer est effacé (propre au hub C). */
static void effacer_si_parti(const mh_config *cfg, PGresult *r, const char *id)
{
	if (mh_db_ok(r) && !strcmp(PQcmdTuples(r), "0"))
		mh_travail_effacer(cfg, id);
}

static int job_inner(mh_app *app, mh_db *db, const char *id, char *err, size_t el)
{
	const char *v1[1] = {id};
	static const unsigned t1[1] = {MH_OID_TEXT};
	PGresult *r = mh_qt(db, SQL_RJ_RUNNING, 1, v1, nullptr, t1);
	bool ok = mh_db_ok(r);
	if (!ok)
		snprintf(err, el, "%s", r ? PQresultErrorMessage(r) : "base injoignable");
	PQclear(r);
	if (!ok)
		return -1;
	PGresult *j = mh_qt(db, SQL_RJ_LOAD, 1, v1, nullptr, t1);
	if (!mh_db_ok(j) || PQntuples(j) != 1) {
		snprintf(err, el, "%s",
			 mh_db_ok(j) ? "no rows returned by a query that expected to return at least one row"
				     : (j ? PQresultErrorMessage(j) : "base injoignable"));
		PQclear(j);
		return -1;
	}
	int rc = -1;
	int64_t fs = 0, ts = 0;
	int32_t fns = 0, tns = 0;
	char *mp = strdup(PQgetvalue(j, 0, mh_upd_col(j, "mountpoint")));
	double interval = strtod(PQgetvalue(j, 0, mh_upd_col(j, "interval_s")), nullptr);
	char **sys = nullptr;
	size_t nsys = 0;
	mh_arch_product prod = {0};
	json_t *receipt = nullptr;
	bool lecture = false;
	if (!mp || !mh_pg_ts(PQgetvalue(j, 0, mh_upd_col(j, "from_utc")), &fs, &fns) ||
	    !mh_pg_ts(PQgetvalue(j, 0, mh_upd_col(j, "to_utc")), &ts, &tns) ||
	    mh_pg_text_array_parse(PQgetvalue(j, 0, mh_upd_col(j, "systems")), &sys, &nsys) != 0) {
		snprintf(err, el, "mémoire");
		goto out;
	}
	if (mh_archive_lecture(db, mp, err, el) != 0)
		goto out;
	/* Tenue jusqu'au travail fini : un effacement voit tous ses fichiers. */
	lecture = true;
	if (mh_rinex_produce(db, &app->cfg, mp, fs, fns, ts, tns, interval, sys, nsys, &prod, &receipt, err, el) != 0)
		goto out;
	char dir[4096], f[4200];
	job_dir(&app->cfg, id, dir, sizeof dir);
	if (mh_mkdir_p(dir) != 0) {
		snprintf(err, el, "%s (os error %d)", strerror(errno), errno);
		goto out;
	}
	snprintf(f, sizeof f, "%s/obs.rnx", dir);
	if (mh_write_file(f, prod.obs, prod.obs_len, err, el) != 0)
		goto out;
	snprintf(f, sizeof f, "%s/nav.rnx", dir);
	if (mh_write_file(f, prod.nav, prod.nav_len, err, el) != 0)
		goto out;
	const json_t *cov = json_object_get(receipt, "coverage_pct");
	double coverage = json_is_number(cov) ? json_number_value(cov) : 0.0;
	const char *state = coverage >= 99.0 ? "done" : "partial";
	mh_buf js;
	mh_buf_init(&js, 0);
	if (mh_json_dump(receipt, &js) != 0 || mh_buf_failed(&js)) {
		mh_buf_free(&js);
		snprintf(err, el, "mémoire");
		goto out;
	}
	const char *v3[3] = {id, state, js.data};
	static const unsigned t3[3] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
	r = mh_qt(db, SQL_RJ_DONE, 3, v3, nullptr, t3);
	mh_buf_free(&js);
	if (!mh_db_ok(r)) {
		snprintf(err, el, "%s", r ? PQresultErrorMessage(r) : "base injoignable");
		PQclear(r);
		goto out;
	}
	effacer_si_parti(&app->cfg, r, id);
	PQclear(r);
	rc = 0;
out:
	if (lecture)
		mh_archive_lecture_fin();
	json_decref(receipt);
	mh_arch_product_free(&prod);
	mh_pg_text_array_free(sys, nsys);
	free(mp);
	PQclear(j);
	return rc;
}

/* Le RINEX et le PPK ont chacun leur tour de calcul indépendant. Celui du RINEX sert les rovers et le
 * portail : quand les deux attendent, ils passent chacun à leur tour. */
#define PORTAIL_ATTEND_S 3.0 /* le portail redemande chaque seconde ; au-delà, il n'attend plus */
static pthread_mutex_t tour_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t tour_libre = PTHREAD_COND_INITIALIZER;
static bool tour_pris, dernier_portail;
static unsigned rovers_en_attente;
static double portail_vu = -PORTAIL_ATTEND_S; /* dernière demande du portail restée sans tour */

static double tour_horloge(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

bool mh_rinex_tour_prendre(void)
{
	pthread_mutex_lock(&tour_mu);
	bool pris = !tour_pris && !(dernier_portail && rovers_en_attente);
	if (pris)
		tour_pris = dernier_portail = true;
	portail_vu = pris ? -PORTAIL_ATTEND_S : tour_horloge();
	pthread_mutex_unlock(&tour_mu);
	return pris;
}

/* Attend le tour d'un rover ; à l'arrêt du hub, sans laisser passer le portail. */
static void tour_attendre(void)
{
	pthread_mutex_lock(&tour_mu);
	rovers_en_attente++;
	for (;;) {
		if (tour_pris) {
			pthread_cond_wait(&tour_libre, &tour_mu);
			continue;
		}
		if (dernier_portail || mh_fond_arret_demande() || tour_horloge() - portail_vu >= PORTAIL_ATTEND_S)
			break;
		/* Le portail attend et le dernier calcul était pour un rover : place laissée. */
		struct timespec t;
		clock_gettime(CLOCK_REALTIME, &t);
		t.tv_sec++;
		(void)pthread_cond_timedwait(&tour_libre, &tour_mu, &t);
	}
	rovers_en_attente--;
	tour_pris = true;
	dernier_portail = false;
	pthread_mutex_unlock(&tour_mu);
}

void mh_rinex_tour_rendre(void)
{
#ifdef __GLIBC__
	/* La mémoire libérée par le calcul retourne au système ; sans cela, chaque fil la garde. */
	(void)malloc_trim(0);
#endif
	pthread_mutex_lock(&tour_mu);
	tour_pris = false;
	pthread_cond_broadcast(&tour_libre);
	pthread_mutex_unlock(&tour_mu);
}

static void run_job(mh_app *app, void *arg)
{
	const char *id = arg;
	tour_attendre();
	if (mh_fond_arret_demande())
		goto fin;
	mh_db *db = mh_db_acquire(app->db, 30000);
	if (!db) {
		mh_warn("RINEX : base injoignable");
		goto fin;
	}
	char err[1024];
	if (job_inner(app, db, id, err, sizeof err) != 0) {
		mh_warn("RINEX : travail en échec : %s", err);
		const char *v[2] = {id, err};
		static const unsigned t[2] = {MH_OID_TEXT, MH_OID_TEXT};
		PGresult *r = mh_qt(db, SQL_RJ_FAILED, 2, v, nullptr, t);
		effacer_si_parti(&app->cfg, r, id);
		PQclear(r);
	}
	mh_db_release(app->db, db);
fin:
	mh_rinex_tour_rendre();
}

/* ------------------------------------------------------------------ create */

static int64_t now_cmp(int64_t as, int32_t ans, int64_t bs, int32_t bns)
{
	return as != bs ? (as < bs ? -1 : 1) : (ans < bns ? -1 : ans > bns ? 1 : 0);
}

bool mh_rinex_archive_ouverte(mh_ctx *c, mh_db *db, int64_t *jours)
{
	mh_arch_reglage r;
	if (mh_archive_reglage(db, c->app->cfg.archive_days, &r) != 0) {
		mh_station_unavailable(c, nullptr);
		return false;
	}
	*jours = r.jours;
	if (r.jours <= 0)
		mh_station_error(c, 503, "rinex_unavailable",
				 r.reglage ? "enregistrement des mesures des bases arrêté sur ce hub"
					   : "archive des bases désactivée sur ce hub (HUB_ARCHIVE_DAYS)",
				 -1);
	else if (mh_disque_absent(db, MH_DISQUE_ARCHIVE, c->app->cfg.archive_dir) == 1) {
		mh_station_error_details(c, 503, MH_ABSENT_CODE, MH_ABSENT_TEXTE, MH_RESERVE_REESSAYER_S,
					 json_pack("{s:s}", "error_en", MH_ABSENT_TEXTE_EN));
		return false;
	}
	return r.jours > 0;
}

bool mh_rover_disque_plein(mh_ctx *c, uint64_t octets)
{
	char dir[4096];
	int n = snprintf(dir, sizeof dir, "%s/_jobs", c->app->cfg.archive_dir);
	if (n < 0 || (size_t)n >= sizeof dir || mh_reserve_permet(dir, octets))
		return false;
	mh_station_error_details(c, 507, MH_RESERVE_CODE, MH_RESERVE_TEXTE, MH_RESERVE_REESSAYER_S,
				 json_pack("{s:s}", "error_en", MH_RESERVE_TEXTE_EN));
	return true;
}

bool mh_rinex_base_arretee(mh_ctx *c, mh_db *db, const char *mp)
{
	char err[200];
	int l = mh_archive_lecture(db, mp, err, sizeof err);
	if (l == 0)
		mh_archive_lecture_fin();
	else if (l == -1)
		mh_station_error(c, 403, "rinex_not_allowed", err, -1);
	else
		mh_station_unavailable(c, nullptr);
	return l != 0;
}

/* POST /api/v1/rover/rinex */
void mh_h_rover_rinex_create(mh_ctx *c)
{
	if (!mh_rover_rate_limit(c))
		return;
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_device d;
	PGresult *r = nullptr;
	mh_field f[6] = {
	    {.name = "mountpoint", .type = MH_T_STR},
	    {.name = "from_utc", .type = MH_T_STR},
	    {.name = "to_utc", .type = MH_T_STR},
	    {.name = "interval_s", .type = MH_T_F64, .dflt = true},
	    {.name = "systems", .type = MH_T_STRVEC, .dflt = true},
	    {.name = "format", .type = MH_T_STR, .dflt = true},
	};
	char **systems = nullptr;
	size_t nsys = 0;
	mh_buf arr;
	mh_buf_init(&arr, 0);
	int dr = mh_device_auth(c, db, &d);
	if (dr == 0)
		mh_station_error(c, 401, "token_missing", "jeton d'appareil refusé", -1);
	if (dr != 1 || !mh_device_require(c, &d, "files:request"))
		goto out;
	int64_t jours;
	if (!mh_rinex_archive_ouverte(c, db, &jours))
		goto out;
	char key[37];
	if (!mh_rinex_idem_key(c, key)) {
		mh_station_error(c, 400, "idempotency_key_required", "en-tête Idempotency-Key (UUID) obligatoire", -1);
		goto out;
	}
	char sha[65];
	mh_sha256_hex(c->body, c->body_len, sha);
	/* Clé connue : même corps = même travail ; corps différent = conflit. */
	const char *vk[2] = {d.id, key};
	static const unsigned tk[2] = {MH_OID_TEXT, MH_OID_UUID};
	r = mh_qt(db, SQL_RJ_IDEM, 2, vk, nullptr, tk);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		r = nullptr;
		goto out;
	}
	if (PQntuples(r) == 1) {
		if (strcmp(PQgetvalue(r, 0, mh_upd_col(r, "body_sha256")), sha) != 0)
			mh_station_error(c, 422, "idempotency_conflict", "clé déjà utilisée pour une autre demande", -1);
		else
			mh_rinex_reply(c, 202, mh_rinex_job_json(r), true);
		goto out;
	}
	PQclear(r);
	r = nullptr;
	mh_buf e;
	mh_buf_init(&e, 0);
	if (mh_serde_struct_plain(c->body, c->body_len, "RinexBody", f, 6, true, &e) != 0) {
		mh_buf m;
		mh_buf_init(&m, 0);
		mh_buf_puts(&m, "corps invalide : ");
		mh_buf_put(&m, e.data ? e.data : "", e.len);
		mh_station_error(c, 400, "invalid_body", mh_buf_failed(&m) ? "corps invalide" : m.data, -1);
		mh_buf_free(&m);
		mh_buf_free(&e);
		goto out;
	}
	mh_buf_free(&e);
	if (f[5].present && !(f[5].len == 6 && !memcmp(f[5].s, "rinex3", 6))) {
		mh_station_error(c, 422, "invalid_format", "format « rinex3 » seulement", -1);
		goto out;
	}
	int64_t fs, ts, ns_s;
	int32_t fns, tns, ns_ns;
	if (!mh_rfc3339(f[1].s, f[1].len, &fs, &fns)) {
		mh_station_error(c, 422, "invalid_time", "from_utc : date UTC RFC 3339 attendue", -1);
		goto out;
	}
	if (!mh_rfc3339(f[2].s, f[2].len, &ts, &tns)) {
		mh_station_error(c, 422, "invalid_time", "to_utc : date UTC RFC 3339 attendue", -1);
		goto out;
	}
	mh_now_utc(&ns_s, &ns_ns);
	/* to - from en nanosecondes (bornes de chrono : la différence tient en i64 de secondes). */
	int64_t ds = ts - fs;
	int32_t dns = tns - fns;
	if (dns < 0) {
		dns += 1000000000;
		ds--;
	}
	if (now_cmp(ts, tns, fs, fns) <= 0 || now_cmp(ds, dns, (int64_t)MAX_SPAN_H * 3600, 0) > 0) {
		mh_station_error(c, 422, "invalid_period", "période de 1 s à 24 h, from_utc avant to_utc", -1);
		goto out;
	}
	if (now_cmp(ts, tns, ns_s + 5, ns_ns) > 0) {
		mh_station_error(c, 422, "invalid_period", "période dans le futur", -1);
		goto out;
	}
	if (now_cmp(fs, fns, ns_s - jours * 86400, ns_ns) < 0) {
		char m[96];
		snprintf(m, sizeof m, "archive gardée %lld jours", (long long)jours);
		mh_station_error(c, 410, "rinex_out_of_retention", m, -1);
		goto out;
	}
	/* Sans pas demandé : 1 s, ou 30 s pour une période trop longue à 1 s. */
	double duree = duree_s(fs, fns, ts, tns);
	double interval = f[3].present ? f[3].d : duree > MH_RINEX_MAX_EPOQUES ? 30.0 : 1.0;
	if (!(interval >= 1.0 && interval <= 60.0)) {
		mh_station_error(c, 422, "invalid_interval", "interval_s de 1 à 60", -1);
		goto out;
	}
	char trop[400];
	if (mh_rinex_trop_grand(duree, interval, trop, sizeof trop)) {
		mh_station_error(c, 422, "rinex_too_large", trop, -1);
		goto out;
	}
	/* systems : défaut GPS, GAL, GLO, BDS ; inconnu refusé ; doublons retirés. */
	static const char *DEF[4] = {"GPS", "GAL", "GLO", "BDS"};
	size_t ng = f[4].present ? f[4].nsv : 4;
	systems = calloc(ng + 1, sizeof *systems);
	if (!systems) {
		mh_station_unavailable(c, nullptr);
		goto out;
	}
	for (size_t i = 0; i < ng; i++) {
		const char *s = f[4].present ? f[4].sv[i] : DEF[i];
		size_t sl = f[4].present ? f[4].svl[i] : 3;
		gc_constellation sy;
		if (!mh_rinex_sys_of(s, sl, &sy)) {
			mh_buf m;
			mh_buf_init(&m, 0);
			mh_buf_puts(&m, "système inconnu : ");
			mh_buf_put(&m, s, sl);
			mh_buf_puts(&m, " (GPS, GLO, GAL, BDS, QZS)");
			mh_station_error(c, 422, "invalid_systems", mh_buf_failed(&m) ? "système inconnu" : m.data, -1);
			mh_buf_free(&m);
			goto out;
		}
		bool dup = false;
		for (size_t k = 0; k < nsys && !dup; k++)
			dup = !strcmp(systems[k], s);
		if (!dup && !(systems[nsys++] = strndup(s, sl))) {
			mh_station_unavailable(c, nullptr);
			goto out;
		}
	}
	if (nsys == 0 || !mh_archive_safe_mount(f[0].s, f[0].len)) {
		mh_station_error(c, 422, "invalid_body", "mountpoint et systems requis", -1);
		goto out;
	}
	const char *vb[1] = {f[0].s};
	static const unsigned tb[1] = {MH_OID_TEXT};
	r = mh_qt(db, SQL_RJ_BASE MH_ATTENTE_INCONNUE, 1, vb, nullptr, tb);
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
		mh_station_error(c, 404, "mountpoint_unknown", "RINEX servi pour les bases réelles de ce caster seulement", -1);
		goto out;
	}
	if (!mh_db_bool(r, 0, 2)) {
		mh_station_error(c, 403, "rinex_not_allowed", "le propriétaire de la base ne sert pas ses données en RINEX", -1);
		goto out;
	}
	if (mh_rinex_base_arretee(c, db, f[0].s))
		goto out;
	PQclear(r);
	const char *vd[1] = {d.id};
	r = mh_qt(db, SQL_RJ_TODAY, 1, vd, nullptr, tb);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		r = nullptr;
		goto out;
	}
	if (mh_db_i64(r, 0, 0) >= PER_DAY) {
		mh_station_error(c, 429, "quota_exceeded", "20 demandes de RINEX par jour et par appareil", 3600);
		goto out;
	}
	/* Taille inconnue avant le calcul : refusé sous la réserve, puis contrôlé à l'écriture. */
	if (mh_rover_disque_plein(c, 0))
		goto out;
	PQclear(r);
	r = nullptr;
	char id[17], fpg[64], tpg[64], iv[40];
	if (mh_random_token(id, 16) != 0 || !mh_chrono_pg(fs, fns, fpg) || !mh_chrono_pg(ts, tns, tpg)) {
		mh_station_unavailable(c, nullptr);
		goto out;
	}
	mh_f64s(interval, iv);
	size_t *sl = calloc(nsys + 1, sizeof *sl);
	for (size_t i = 0; sl && i < nsys; i++)
		sl[i] = strlen(systems[i]);
	if (sl)
		mh_pg_text_array(systems, sl, nsys, &arr);
	free(sl);
	if (!sl || mh_buf_failed(&arr)) {
		mh_station_unavailable(c, nullptr);
		goto out;
	}
	const char *vi[9] = {id, d.id, key, sha, f[0].s, fpg, tpg, iv, arr.data};
	static const unsigned ti[9] = {MH_OID_TEXT,	   MH_OID_TEXT,	       MH_OID_UUID,   MH_OID_TEXT,	 MH_OID_TEXT,
				       MH_OID_TIMESTAMPTZ, MH_OID_TIMESTAMPTZ, MH_OID_FLOAT8, MH_OID_TEXT_ARRAY};
	r = mh_qt(db, SQL_RJ_INSERT, 9, vi, nullptr, ti);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		r = nullptr;
		goto out;
	}
	if (PQntuples(r) != 1) {
		/* Course entre deux envois de la même clé : on rend le travail de l'autre. */
		PQclear(r);
		r = mh_qt(db, SQL_RJ_IDEM2, 2, vk, nullptr, tk);
		if (!mh_db_ok(r) || PQntuples(r) != 1) {
			mh_station_unavailable(c, mh_db_ok(r) ? nullptr : r);
			if (!mh_db_ok(r))
				r = nullptr;
			goto out;
		}
		mh_rinex_reply(c, 202, mh_rinex_job_json(r), true);
		goto out;
	}
	char *job = strdup(id);
	if (!job || mh_fond_lancer(c->app, run_job, job, free) != 0) {
		const char *vf[2] = {id, "calcul non lancé"};
		static const unsigned tf[2] = {MH_OID_TEXT, MH_OID_TEXT};
		PQclear(r);
		r = mh_qt(db, SQL_RJ_FAILED " RETURNING *", 2, vf, nullptr, tf);
		if (!mh_db_ok(r) || PQntuples(r) != 1) {
			bool ok = mh_db_ok(r);
			mh_station_unavailable(c, ok ? nullptr : r);
			if (!ok)
				r = nullptr;
			goto out;
		}
	}
	mh_rinex_reply(c, 202, mh_rinex_job_json(r), false);
out:
	PQclear(r);
	mh_buf_free(&arr);
	for (size_t i = 0; i < nsys; i++)
		free(systems[i]);
	free(systems);
	mh_fields_free(f, 6);
	mh_db_release(c->app->db, db);
}
