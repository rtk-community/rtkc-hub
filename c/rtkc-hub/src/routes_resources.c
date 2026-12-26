/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Contrôles locaux de l'hôte : budget de ressources de Ginan (api/resources.rs : get, save,
 * apply, reconcile), stockage (api/storage.rs, crates/storage_control.rs) et bascule
 * (api/failover.rs, failover_control.rs). Toute action passe par les contrôleurs locaux de
 * l'hôte (socket Unix privée, local_ctl.c) après une intention durable en base ; sans
 * contrôleur configuré (HOST_MAINTENANCE_SOCKET, FAILOVER_CONTROL_SOCKET), rien n'est fait,
 * comme le Rust. Jamais de nouvel essai automatique.
 */
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "local_ctl.h"
#include "log.h"
#include "outils_routes.h"
#include "sql_rust.h"
#include "versions_routes.h"

#include "mh_common.h"

#define MH_OID_UUID 2950u
#define MAX_SAFE 9007199254740991LL

static const json_t *at(const json_t *v, const char *k)
{
	return json_is_object(v) ? json_object_get(v, k) : nullptr;
}

static bool as_u64(const json_t *v, uint64_t *out)
{
	if (!json_is_integer(v) || json_integer_value(v) < 0)
		return false;
	*out = (uint64_t)json_integer_value(v);
	return true;
}

static bool str_is(const json_t *v, const char *s)
{
	return json_is_string(v) && json_string_length(v) == strlen(s) && !strcmp(json_string_value(v), s);
}

/* Value == i64 (as_i64) */
static bool int_is(const json_t *v, int64_t x)
{
	return json_is_integer(v) && json_integer_value(v) == x;
}

static int begin(mh_ctx *c, mh_db *db)
{
	if (mh_db_begin(db) == 0)
		return 0;
	mh_api_error(c, MH_E_INTERNAL, nullptr, "BEGIN refusé", 0);
	return -1;
}

static PGresult *step(mh_ctx *c, mh_db *db, PGresult *r)
{
	if (mh_db_ok(r))
		return r;
	mh_db_error(c, r);
	PQclear(r);
	mh_db_rollback(db);
	return nullptr;
}

static bool exec_tx(mh_ctx *c, mh_db *db, PGresult *r)
{
	r = step(c, db, r);
	PQclear(r);
	return r != nullptr;
}

static int commit(mh_ctx *c, mh_db *db)
{
	if (mh_db_commit(db) == 0)
		return 0;
	mh_api_error(c, MH_E_INTERNAL, nullptr, "COMMIT refusé", 0);
	return -1;
}

static void conflict(mh_ctx *c, mh_db *db, const char *msg)
{
	if (db)
		mh_db_rollback(db);
	mh_api_error(c, MH_E_CONFLICT, nullptr, msg, 0);
}

/* JSON en texte (paramètre jsonb) dans un tampon ; faux si impossible. */
static bool dump(const json_t *v, mh_buf *b)
{
	return v && mh_json_dump(v, b) == 0 && !mh_buf_failed(b);
}

/* ------------------------------------------------------------------ ressources */

/* observation : dernier relevé (capacité, conteneurs, fraîcheur), ou nullptr (aucun) ; -1 et
 * l'erreur écrite si la base refuse. */
static int observation(mh_ctx *c, mh_db *db, json_t **out)
{
	*out = nullptr;
	PGresult *r = mh_q(db, SQL_RES_OBSERVATION, 0, nullptr, nullptr);
	if (!mh_db_ok(r) || (PQntuples(r) > 0 && PQgetisnull(r, 0, 0))) {
		if (mh_db_ok(r))
			mh_api_error(c, MH_E_INTERNAL, nullptr, "valeur JSON absente", 0);
		else
			mh_db_error(c, r);
		PQclear(r);
		return -1;
	}
	if (PQntuples(r) > 0 && !(*out = mh_json_parse_serde(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0)))) {
		PQclear(r);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "JSON de la base illisible", 0);
		return -1;
	}
	PQclear(r);
	return 0;
}

/* controller_status : {"phase","revision","available"} ou nullptr. */
static json_t *controller_status(void)
{
	json_t *body = json_pack("{s:s}", "command", "resource_status"), *r = nullptr, *out = nullptr;
	if (body && mh_local_request("HOST_MAINTENANCE_SOCKET", body, &r) == 0) {
		const json_t *v = at(r, "status");
		const json_t *ph = at(v, "phase");
		static const char *const OK[] = {"idle", "intent", "recreating", "starting", "applied", "uncertain"};
		bool good = false;
		for (int k = 0; json_is_string(ph) && k < 6; k++)
			good = good || str_is(ph, OK[k]);
		uint64_t rev;
		if (!as_u64(at(v, "revision"), &rev))
			rev = 0;
		if (good && rev <= (uint64_t)MAX_SAFE)
			out = json_pack("{s:O, s:I, s:b}", "phase", ph, "revision", (json_int_t)rev, "available",
					json_is_true(at(v, "available")));
	}
	json_decref(body);
	json_decref(r);
	return out;
}

/* validate (budget de Ginan contre la capacité observée) */
static bool validate(int64_t expected, double cpus, uint64_t mem_mib, const json_t *cpuset, bool confirmed,
		     const json_t *cap)
{
	const json_t *ids = at(cap, "online_cpu_ids");
	if (!json_is_array(ids))
		return false;
	size_t n = json_array_size(ids);
	uint64_t *on = calloc(n ? n : 1, sizeof *on);
	if (!on)
		return false;
	bool ok = true;
	for (size_t i = 0; ok && i < n; i++)
		ok = as_u64(json_array_get(ids, i), &on[i]) && on[i] <= UINT32_MAX;
	/* ensemble (BTreeSet) : doublons retirés */
	size_t online = 0;
	for (size_t i = 0; ok && i < n; i++) {
		bool dup = false;
		for (size_t j = 0; j < i && !dup; j++)
			dup = on[j] == on[i];
		online += !dup;
	}
	uint64_t memory;
	ok = ok && as_u64(at(cap, "memory_bytes"), &memory);
	size_t nc = json_array_size(cpuset), chosen = 0;
	bool subset = true;
	for (size_t i = 0; ok && i < nc; i++) {
		json_int_t x = json_integer_value(json_array_get(cpuset, i));
		bool dup = false;
		for (size_t j = 0; j < i && !dup; j++)
			dup = json_integer_value(json_array_get(cpuset, j)) == x;
		chosen += !dup;
		bool in = false;
		for (size_t j = 0; j < n && !in; j++)
			in = on[j] == (uint64_t)x;
		subset = subset && in;
	}
	free(on);
	if (!ok)
		return false;
	uint64_t need;
	bool over = ckd_mul(&need, mem_mib, (uint64_t)1024 * 1024) ||
		    ckd_add(&need, need, (uint64_t)2 * 1024 * 1024 * 1024) || need > memory;
	return !(!confirmed || expected < 0 || online < 2 || online > 4096 || !isfinite(cpus) || cpus < 0.1 ||
		 cpus > (double)online - 1.0 || mem_mib < 256 || over || nc > 4096 || chosen != nc || !subset ||
		 (chosen > 0 && (chosen >= online || cpus > (double)chosen)));
}

static const char FAIL[] = "répartition invalide : conserver au moins un cœur et 2 Gio pour Hub/caster";

static json_t *durees(const mh_attente *a)
{
	json_int_t n = (json_int_t)atomic_load(&a->termines);
	return json_pack("{s:I,s:I,s:I,s:o,s:o}",
			 "en_cours", (json_int_t)atomic_load(&a->en_cours), "mesures", n,
			 "sans_duree", (json_int_t)atomic_load(&a->sans_duree),
			 "total_us", n ? json_integer((json_int_t)atomic_load(&a->total_us)) : json_null(),
			 "max_us", n ? json_integer((json_int_t)atomic_load(&a->max_us)) : json_null());
}

static json_t *releve_attentes(const mh_app *app)
{
	const mh_attentes_http *a = &app->attentes;
	const mh_attentes_sql *sql = mh_db_attentes(app->db);
	time_t maintenant = time(nullptr);
	return json_pack("{s:s,s:o,s:o,s:o,s:o,s:o,s:o,s:o,s:I}",
			 "source", "back-office", "unix_s", maintenant == (time_t)-1 ? json_null() :
			 json_integer((json_int_t)maintenant),
			 "file", durees(&a->file), "traitement", durees(&a->traitement),
			 "rappel", durees(&a->rappel), "station", durees(&a->station),
			 "acquisition_sql", durees(&sql->acquisition), "possession_sql", durees(&sql->possession),
			 "echecs_sql", (json_int_t)atomic_load(&sql->refus));
}

/* GET /api/v1/host/resources (équipe) */
void mh_h_resources_get(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	json_t *policy = nullptr, *ctl = nullptr, *app = nullptr, *obs = nullptr;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (!mh_staff(c, &u))
		goto done;
	/* Lecture légère réservée à l'équipe, sans appel au contrôleur de l'hôte. */
	if (mh_slice_eq(c->req->query, "attentes=1")) {
		mh_resp_json(c, 200, releve_attentes(c->app));
		goto done;
	}
	PGresult *r = mh_q(db, SQL_RES_POLICY, 0, nullptr, nullptr);
	if (mh_db_ok(r) && PQntuples(r) == 0) {
		PQclear(r);
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	if (!(policy = mh_json_cell(c, r)))
		goto done;
	ctl = controller_status();
	bool available = ctl && json_is_true(at(ctl, "available")) &&
			 (str_is(at(ctl, "phase"), "idle") || str_is(at(ctl, "phase"), "applied")) &&
			 json_is_integer(at(policy, "revision")) && json_is_integer(at(ctl, "revision")) &&
			 json_integer_value(at(policy, "revision")) > json_integer_value(at(ctl, "revision"));
	r = mh_q(db, SQL_RES_LAST_APPLICATION, 0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	if (PQntuples(r) > 0) {
		app = PQgetisnull(r, 0, 0) ? nullptr
					   : mh_json_parse_serde(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0));
		if (!app) {
			PQclear(r);
			mh_api_error(c, MH_E_INTERNAL, nullptr, "JSON de la base illisible", 0);
			goto done;
		}
	}
	PQclear(r);
	available = available && !(str_is(at(app, "outcome"), "pending") || str_is(at(app, "outcome"), "uncertain"));
	if (observation(c, db, &obs) != 0)
		goto done;
	mh_resp_json(c, 200,
		     json_pack("{s:O, s:O, s:O, s:O, s:b, s:s, s:i, s:i}", "policy", policy, "controller",
			       ctl ? ctl : json_null(), "application", app ? app : json_null(), "observation",
			       obs ? obs : json_null(), "application_available", available, "scope", "local_host_only",
			       "reserved_cpu", 1, "reserved_memory_mib", 2048));
done:
	mh_user_free(&u);
out:
	json_decref(policy);
	json_decref(ctl);
	json_decref(app);
	json_decref(obs);
	mh_db_release(c->app->db, db);
}

/* POST /api/v1/host/resources (administrateur) : budget désiré, jamais annoncé appliqué. */
void mh_h_resources_save(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	enum { F_REV, F_CPUS, F_MEM, F_SET, F_CONF, NF };
	mh_field f[NF] = {{.name = "expected_revision", .type = MH_T_I64},
			  {.name = "cpus", .type = MH_T_F64},
			  {.name = "memory_mib", .type = MH_T_U64},
			  {.name = "cpuset", .type = MH_T_U32VEC},
			  {.name = "confirmed", .type = MH_T_BOOL}};
	json_t *obs = nullptr, *desired = nullptr, *det = nullptr;
	mh_buf d, dd;
	mh_buf_init(&d, 0);
	mh_buf_init(&dd, 0);
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_body_deny(c, "Budget", f, NF) != 0 || !mh_require(c, &u, MH_ROLE_ADMIN) || mh_step_up(c, db, &u) != 0)
		goto done;
	if (observation(c, db, &obs) != 0)
		goto done;
	if (!obs) {
		conflict(c, nullptr, "observation machine absente");
		goto done;
	}
	if (!json_is_true(at(obs, "fresh"))) {
		conflict(c, nullptr, "observation machine périmée");
		goto done;
	}
	if (!validate(f[F_REV].i, f[F_CPUS].d, f[F_MEM].u, f[F_SET].j, f[F_CONF].b, at(obs, "capacity"))) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, FAIL, 0);
		goto done;
	}
	desired = json_pack("{s:s, s:f, s:o, s:O}", "service", "ginan", "cpus", f[F_CPUS].d, "memory_mib",
			    f[F_MEM].u > (uint64_t)INT64_MAX ? json_real((double)f[F_MEM].u)
							     : json_integer((json_int_t)f[F_MEM].u),
			    "cpuset", f[F_SET].j);
	if (!dump(desired, &d)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	if (begin(c, db) != 0 || !exec_tx(c, db, mh_q(db, SQL_RES_LOCK, 0, nullptr, nullptr)))
		goto done;
	PGresult *r = step(c, db, mh_q(db, SQL_RES_BUSY, 0, nullptr, nullptr));
	if (!r)
		goto done;
	bool busy = mh_db_bool(r, 0, 0);
	PQclear(r);
	if (busy) {
		conflict(c, db, "application en cours ou incertaine ; réconciliation requise");
		goto done;
	}
	char uid[32], rev[32];
	mh_i64s(u.id, uid);
	mh_i64s(f[F_REV].i, rev);
	const char *v[3] = {d.data, uid, rev};
	static const unsigned t[3] = {MH_OID_JSONB, MH_OID_INT8, MH_OID_INT8};
	if (!(r = step(c, db, mh_qt(db, SQL_RES_SAVE, 3, v, nullptr, t))))
		goto done;
	if (PQntuples(r) == 0) {
		PQclear(r);
		conflict(c, db, "révision modifiée, relire avant confirmation");
		goto done;
	}
	int64_t next = mh_db_i64(r, 0, 0);
	PQclear(r);
	det = json_pack("{s:I, s:O, s:b}", "revision", (json_int_t)next, "desired", desired, "applied", 0);
	if (!dump(det, &dd)) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	const char *lv[2] = {uid, dd.data};
	static const unsigned lt[2] = {MH_OID_INT8, MH_OID_JSONB};
	if (!exec_tx(c, db, mh_qt(db, SQL_RES_LOG_DESIRED, 2, lv, nullptr, lt)) || commit(c, db) != 0)
		goto done;
	mh_resp_json(c, 200, json_pack("{s:b, s:I, s:b, s:b}", "accepted", 1, "revision", (json_int_t)next, "applied", 0,
				       "application_available", 0));
done:
	mh_user_free(&u);
out:
	json_decref(obs);
	json_decref(desired);
	json_decref(det);
	mh_buf_free(&d);
	mh_buf_free(&dd);
	mh_fields_free(f, NF);
	mh_db_release(c->app->db, db);
}

/* Apply (request_id, expected_revision, confirmed), commun à apply et reconcile. */
#define APPLY_FIELDS                                                   \
	{                                                              \
		{.name = "request_id", .type = MH_T_UUID},             \
		{.name = "expected_revision", .type = MH_T_I64},       \
		{.name = "confirmed", .type = MH_T_BOOL},              \
	}

/* desired de la politique à la révision attendue (FOR UPDATE) : 1 et la valeur, 0 (absente :
 * 409 écrit), -1 (erreur écrite). */
static int desired_at(mh_ctx *c, mh_db *db, const char *rev, json_t **out)
{
	*out = nullptr;
	const char *v[1] = {rev};
	static const unsigned t[1] = {MH_OID_INT8};
	PGresult *r = step(c, db, mh_qt(db, SQL_RES_DESIRED, 1, v, nullptr, t));
	if (!r)
		return -1;
	if (PQntuples(r) == 0) {
		PQclear(r);
		conflict(c, db, "révision modifiée");
		return 0;
	}
	/* Option<Value> d'une colonne NULL : erreur de décodage de sqlx (500) */
	*out = PQgetisnull(r, 0, 0) ? nullptr : mh_json_parse_serde(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0));
	PQclear(r);
	if (!*out) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "desired NULL", 0);
		return -1;
	}
	return 1;
}

/* POST /api/v1/host/resources/apply (administrateur) */
void mh_h_resources_apply(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[3] = APPLY_FIELDS;
	json_t *ctl = nullptr, *desired = nullptr, *obs = nullptr, *budget = nullptr, *body = nullptr, *rep = nullptr,
	       *tmp = nullptr;
	mh_buf d;
	mh_buf_init(&d, 0);
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_body_deny(c, "Apply", f, 3) != 0 || !mh_require(c, &u, MH_ROLE_ADMIN) || mh_step_up(c, db, &u) != 0)
		goto done;
	if (!f[2].b || f[1].i < 1) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "confirmation et révision requises", 0);
		goto done;
	}
	if (!(ctl = controller_status())) {
		conflict(c, nullptr, "contrôleur local indisponible");
		goto done;
	}
	if (!json_is_true(at(ctl, "available")) || !(str_is(at(ctl, "phase"), "idle") || str_is(at(ctl, "phase"), "applied"))) {
		conflict(c, nullptr, "réconciliation du contrôleur requise");
		goto done;
	}
	char rev[32], uid[32];
	mh_i64s(f[1].i, rev);
	mh_i64s(u.id, uid);
	if (begin(c, db) != 0 || desired_at(c, db, rev, &desired) != 1)
		goto done;
	/* observation hors de la transaction (pool), comme le Rust */
	mh_db *db2 = mh_db_or_500(c);
	if (!db2) {
		mh_db_rollback(db);
		goto done;
	}
	int ob = observation(c, db2, &obs);
	mh_db_release(c->app->db, db2);
	if (ob != 0) {
		mh_db_rollback(db);
		goto done;
	}
	if (!obs) {
		conflict(c, db, "observation absente");
		goto done;
	}
	if (!json_is_true(at(obs, "fresh"))) {
		conflict(c, db, "observation périmée");
		goto done;
	}
	/* serde_json::from_value : f64 (tout nombre), u64 (entier positif), Vec<u32> */
	const json_t *jc = at(desired, "cpus"), *jm = at(desired, "memory_mib"), *js = at(desired, "cpuset");
	uint64_t mem;
	bool ok = json_is_number(jc) && as_u64(jm, &mem) && json_is_array(js);
	for (size_t i = 0; ok && i < json_array_size(js); i++) {
		uint64_t x;
		ok = as_u64(json_array_get(js, i), &x) && x <= UINT32_MAX;
	}
	if (!ok) {
		conflict(c, db, "budget invalide");
		goto done;
	}
	double cpus = json_number_value(jc);
	if (!validate(f[1].i, cpus, mem, js, true, at(obs, "capacity"))) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, FAIL, 0);
		goto done;
	}
	PGresult *r = step(c, db, mh_q(db, SQL_RES_BUSY, 0, nullptr, nullptr));
	if (!r)
		goto done;
	bool busy = mh_db_bool(r, 0, 0);
	PQclear(r);
	if (busy) {
		conflict(c, db, "application à réconcilier");
		goto done;
	}
	const char *iv[3] = {f[0].s, rev, uid};
	static const unsigned it[3] = {MH_OID_UUID, MH_OID_INT8, MH_OID_INT8};
	if (!(r = step(c, db, mh_qt(db, SQL_RES_INSERT, 3, iv, nullptr, it))))
		goto done;
	bool one = !strcmp(PQcmdTuples(r), "1");
	PQclear(r);
	if (!one) {
		conflict(c, db, "demande déjà enregistrée ; ne pas répéter");
		goto done;
	}
	tmp = json_pack("{s:s, s:I}", "request_id", f[0].s, "revision", (json_int_t)f[1].i);
	const char *lv[2] = {uid, nullptr};
	static const unsigned lt[2] = {MH_OID_INT8, MH_OID_JSONB};
	if (!dump(tmp, &d)) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	lv[1] = d.data;
	if (!exec_tx(c, db, mh_qt(db, SQL_RES_LOG_APPLY, 2, lv, nullptr, lt)) || commit(c, db) != 0)
		goto done;
	budget = json_pack("{s:f, s:I, s:O}", "cpus", cpus, "memory_mib", (json_int_t)mem, "cpuset", js);
	body = json_pack("{s:s, s:I, s:O}", "command", "resource_apply", "revision", (json_int_t)f[1].i, "budget", budget);
	bool applied = false;
	if (body && mh_local_request("HOST_MAINTENANCE_SOCKET", body, &rep) == 0) {
		const json_t *s = at(rep, "status");
		applied = str_is(at(s, "phase"), "applied") && int_is(at(s, "revision"), f[1].i) &&
			  json_is_false(at(s, "publication_allowed")) && json_equal(at(s, "budget"), budget);
	}
	const char *outcome = applied ? "applied" : "uncertain";
	const char *ov[2] = {f[0].s, outcome};
	static const unsigned ot[2] = {MH_OID_UUID, MH_OID_TEXT};
	json_decref(tmp);
	tmp = json_pack("{s:s, s:s}", "request_id", f[0].s, "outcome", outcome);
	mh_buf_reset(&d);
	if (!dump(tmp, &d)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	lv[1] = d.data;
	if (begin(c, db) != 0 || !exec_tx(c, db, mh_qt(db, SQL_RES_OUTCOME, 2, ov, nullptr, ot)) ||
	    !exec_tx(c, db, mh_qt(db, SQL_RES_LOG_RESULT, 2, lv, nullptr, lt)) || commit(c, db) != 0)
		goto done;
	mh_resp_json(c, 200, json_pack("{s:s, s:I, s:s, s:b, s:b}", "request_id", f[0].s, "revision", (json_int_t)f[1].i,
				       "outcome", outcome, "applied", applied, "retry_allowed", 0));
done:
	mh_user_free(&u);
out:
	json_decref(ctl);
	json_decref(desired);
	json_decref(obs);
	json_decref(budget);
	json_decref(body);
	json_decref(rep);
	json_decref(tmp);
	mh_buf_free(&d);
	mh_fields_free(f, 3);
	mh_db_release(c->app->db, db);
}

/* POST /api/v1/host/resources/reconcile (administrateur) : demande incertaine prouvée appliquée. */
void mh_h_resources_reconcile(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[3] = APPLY_FIELDS;
	json_t *desired = nullptr, *rep = nullptr, *want = nullptr, *tmp = nullptr;
	mh_buf d;
	mh_buf_init(&d, 0);
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_body_deny(c, "Apply", f, 3) != 0 || !mh_require(c, &u, MH_ROLE_ADMIN) || mh_step_up(c, db, &u) != 0)
		goto done;
	if (!f[2].b || f[1].i < 1) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "confirmation requise", 0);
		goto done;
	}
	char rev[32], uid[32];
	mh_i64s(f[1].i, rev);
	mh_i64s(u.id, uid);
	if (begin(c, db) != 0 || desired_at(c, db, rev, &desired) != 1)
		goto done;
	const char *v[2] = {f[0].s, rev};
	static const unsigned t[2] = {MH_OID_UUID, MH_OID_INT8};
	PGresult *r = step(c, db, mh_qt(db, SQL_RES_RECONCILE_OUTCOME, 2, v, nullptr, t));
	if (!r)
		goto done;
	bool open = PQntuples(r) > 0 &&
		    (!strcmp(PQgetvalue(r, 0, 0), "pending") || !strcmp(PQgetvalue(r, 0, 0), "uncertain"));
	PQclear(r);
	if (!open) {
		conflict(c, db, "aucune demande incertaine correspondante");
		goto done;
	}
	json_t *body = json_pack("{s:s}", "command", "resource_status");
	int lr = body ? mh_local_request("HOST_MAINTENANCE_SOCKET", body, &rep) : -1;
	json_decref(body);
	if (lr != 0) {
		conflict(c, db, "contrôleur indisponible ; aucun nouvel essai");
		goto done;
	}
	const json_t *s = at(rep, "status");
	json_t *n = json_null();
	const json_t *dc = at(desired, "cpus"), *dm = at(desired, "memory_mib"), *ds = at(desired, "cpuset");
	want = json_pack("{s:O, s:O, s:O}", "cpus", dc ? dc : n, "memory_mib", dm ? dm : n, "cpuset", ds ? ds : n);
	json_decref(n);
	if (!str_is(at(s, "phase"), "applied") || !int_is(at(s, "revision"), f[1].i) ||
	    !json_is_false(at(s, "publication_allowed")) || !want || !json_equal(at(s, "budget"), want)) {
		conflict(c, db, "application non prouvée ; réconciliation manuelle de l’installation requise");
		goto done;
	}
	tmp = json_pack("{s:s, s:I}", "request_id", f[0].s, "revision", (json_int_t)f[1].i);
	if (!dump(tmp, &d)) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	const char *uv[1] = {f[0].s};
	static const unsigned ut[1] = {MH_OID_UUID};
	const char *lv[2] = {uid, d.data};
	static const unsigned lt[2] = {MH_OID_INT8, MH_OID_JSONB};
	if (!exec_tx(c, db, mh_qt(db, SQL_RES_RECONCILED, 1, uv, nullptr, ut)) ||
	    !exec_tx(c, db, mh_qt(db, SQL_RES_LOG_RECONCILED, 2, lv, nullptr, lt)) || commit(c, db) != 0)
		goto done;
	mh_resp_json(c, 200, json_pack("{s:b, s:b, s:b}", "applied", 1, "reconciled", 1, "retry_allowed", 0));
done:
	mh_user_free(&u);
out:
	json_decref(desired);
	json_decref(rep);
	json_decref(want);
	json_decref(tmp);
	mh_buf_free(&d);
	mh_fields_free(f, 3);
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ stockage */

static bool ident(const char *s, size_t n)
{
	if (n == 0 || n > 64)
		return false;
	for (size_t i = 0; i < n; i++) {
		char ch = s[i];
		if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '_'))
			return false;
	}
	return true;
}

static bool token(const char *s, size_t n)
{
	if (n != 64)
		return false;
	for (size_t i = 0; i < n; i++)
		if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f')))
			return false;
	return true;
}

static bool phase_ok(const json_t *v)
{
	static const char *const P[] = {"idle", "intent", "verified", "switching", "resuming", "applied", "uncertain"};
	for (int k = 0; k < 7; k++)
		if (str_is(v, P[k]))
			return true;
	return false;
}

/* storage_control::safe_reply : réponse sans chemin ni secret, ou nullptr. */
static json_t *safe_reply(const char *command, const json_t *v)
{
	if (!strcmp(command, "status")) {
		static const char *const KEYS[2] = {"datasets", "targets"};
		json_t *lists[2] = {nullptr, nullptr};
		for (int k = 0; k < 2; k++) {
			const json_t *e = at(v, KEYS[k]);
			if (!json_is_array(e) || json_array_size(e) > 128)
				goto bad;
			lists[k] = json_array();
			for (size_t i = 0; i < json_array_size(e); i++) {
				const json_t *x = json_array_get(e, i), *id = at(x, "id");
				if (!json_is_string(id) || !ident(json_string_value(id), json_string_length(id)))
					goto bad;
				for (size_t j = 0; j < i; j++)
					if (json_equal(at(json_array_get(e, j), "id"), id))
						goto bad;
				json_t *item = json_pack("{s:O}", "id", id);
				json_array_append_new(lists[k], item);
				if (k == 1) {
					uint64_t fb;
					if (!str_is(at(x, "kind"), "ssd") || !as_u64(at(x, "free_bytes"), &fb))
						goto bad;
					json_object_set_new(item, "kind", json_string("ssd"));
					json_object_set_new(item, "free_bytes", json_integer((json_int_t)fb));
				}
			}
		}
		if (!phase_ok(at(v, "phase")))
			goto bad;
		return json_pack("{s:b, s:O, s:o, s:o}", "available", json_is_true(at(v, "available")), "phase",
				 at(v, "phase"), "datasets", lists[0], "targets", lists[1]);
	bad:
		json_decref(lists[0]);
		json_decref(lists[1]);
		return nullptr;
	}
	if (!strcmp(command, "preview")) {
		const json_t *t = at(v, "plan_token");
		uint64_t files, bytes;
		if (!json_is_string(t) || !token(json_string_value(t), json_string_length(t)) ||
		    !as_u64(at(v, "files"), &files) || !as_u64(at(v, "bytes"), &bytes))
			return nullptr;
		return json_pack("{s:O, s:I, s:I}", "plan_token", t, "files", (json_int_t)files, "bytes", (json_int_t)bytes);
	}
	if (!strcmp(command, "apply")) {
		if (!phase_ok(at(v, "phase")))
			return nullptr;
		return json_pack("{s:O, s:b, s:b}", "phase", at(v, "phase"), "original_retained",
				 json_is_true(at(v, "original_retained")), "retry_allowed", 0);
	}
	return nullptr;
}

static json_t *opt_str(const mh_field *f)
{
	return f->present ? json_stringn(f->s, f->len) : json_null();
}

/* POST /api/v1/host/storage (administrateur) : status, preview, apply (identifiants enregistrés
 * seulement, jamais de chemin). */
void mh_h_storage_action(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	enum { F_CMD, F_DS, F_TG, F_TOK, F_CONF, NF };
	mh_field f[NF] = {{.name = "command", .type = MH_T_STR},
			  {.name = "dataset", .type = MH_T_OPT_STR},
			  {.name = "target", .type = MH_T_OPT_STR},
			  {.name = "plan_token", .type = MH_T_OPT_STR},
			  {.name = "confirmed", .type = MH_T_OPT_BOOL}};
	json_t *body = nullptr, *rep = nullptr, *det = nullptr;
	mh_buf d;
	mh_buf_init(&d, 0);
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_body_deny(c, "Command", f, NF) != 0 || !mh_require(c, &u, MH_ROLE_ADMIN))
		goto done;
	/* Command::body */
	const char *cmd = f[F_CMD].s;
	bool nul = strlen(cmd) != f[F_CMD].len;
	bool none = !f[F_DS].present && !f[F_TG].present && !f[F_TOK].present && !f[F_CONF].present;
	if (!nul && !strcmp(cmd, "status") && none) {
		body = json_pack("{s:s}", "command", "storage_status");
	} else if (!nul && !strcmp(cmd, "preview") && f[F_DS].present && ident(f[F_DS].s, f[F_DS].len) &&
		   f[F_TG].present && ident(f[F_TG].s, f[F_TG].len) && !f[F_TOK].present && !f[F_CONF].present) {
		body = json_pack("{s:s, s:s, s:s}", "command", "storage_preview", "dataset", f[F_DS].s, "target", f[F_TG].s);
	} else if (!nul && !strcmp(cmd, "apply") && !f[F_DS].present && !f[F_TG].present && f[F_TOK].present &&
		   token(f[F_TOK].s, f[F_TOK].len) && f[F_CONF].present && f[F_CONF].b) {
		body = json_pack("{s:s, s:s}", "command", "storage_apply", "plan_token", f[F_TOK].s);
	} else {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "commande stockage invalide", 0);
		goto done;
	}
	if (!body) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	/* Déplacer la base pendant une mise à jour du hub : refusé avant de consommer le plan. */
	if (!strcmp(cmd, "apply") && mh_maj_refuser_action(c, db))
		goto done;
	if (strcmp(cmd, "status") != 0) {
		if (mh_step_up(c, db, &u) != 0 || begin(c, db) != 0)
			goto done;
		char uid[32];
		mh_i64s(u.id, uid);
		if (!strcmp(cmd, "apply")) {
			const char *v[2] = {f[F_TOK].s, uid};
			static const unsigned t[2] = {MH_OID_TEXT, MH_OID_INT8};
			PGresult *r = step(c, db, mh_qt(db, SQL_STO_INSERT, 2, v, nullptr, t));
			if (!r)
				goto done;
			bool one = !strcmp(PQcmdTuples(r), "1");
			PQclear(r);
			if (!one) {
				conflict(c, db, "plan déjà demandé ; consulter l’état sans répéter");
				goto done;
			}
		}
		det = json_pack("{s:s%, s:o, s:o, s:o}", "command", f[F_CMD].s, f[F_CMD].len, "dataset", opt_str(&f[F_DS]),
				"target", opt_str(&f[F_TG]), "plan_token", opt_str(&f[F_TOK]));
		if (!dump(det, &d)) {
			mh_db_rollback(db);
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
			goto done;
		}
		const char *lv[2] = {uid, d.data};
		static const unsigned lt[2] = {MH_OID_INT8, MH_OID_JSONB};
		if (!exec_tx(c, db, mh_qt(db, SQL_STO_LOG, 2, lv, nullptr, lt)) || commit(c, db) != 0)
			goto done;
	}
	json_t *safe = nullptr;
	if (mh_local_request("HOST_MAINTENANCE_SOCKET", body, &rep) == 0)
		safe = safe_reply(cmd, json_object_get(rep, "status"));
	if (safe)
		mh_resp_json(c, 200, safe);
	else
		mh_api_error(c, MH_E_CONFLICT, nullptr,
			     "contrôleur indisponible ou résultat incertain ; consulter l’état sans répéter", 0);
done:
	mh_user_free(&u);
out:
	json_decref(body);
	json_decref(rep);
	json_decref(det);
	mh_buf_free(&d);
	mh_fields_free(f, NF);
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ bascule */

/* failover::safe_status : {"role","generation","authority_revoked"} ou nullptr. */
static json_t *safe_status(const json_t *reply)
{
	const json_t *s = at(reply, "status");
	if (!s)
		return nullptr;
	const json_t *role = at(s, "role");
	static const char *const R[] = {"standby", "active", "blocked", "promoting", "joining", "unconfigured"};
	bool ok = false;
	for (int k = 0; k < 6; k++)
		ok = ok || str_is(role, R[k]);
	uint64_t g;
	const json_t *rv = at(s, "authority_revoked");
	if (!ok || !as_u64(at(s, "generation"), &g) || g > (uint64_t)MAX_SAFE || !json_is_boolean(rv))
		return nullptr;
	return json_pack("{s:O, s:I, s:O}", "role", role, "generation", (json_int_t)g, "authority_revoked", rv);
}

/* failover_control::request */
static json_t *failover_request(const char *command, bool has_gen, uint64_t gen)
{
	json_t *body = has_gen ? json_pack("{s:s, s:I}", "command", command, "expected_generation", (json_int_t)gen)
			       : json_pack("{s:s}", "command", command);
	json_t *rep = nullptr, *out = nullptr;
	if (body && mh_local_request("FAILOVER_CONTROL_SOCKET", body, &rep) == 0)
		out = safe_status(rep);
	json_decref(body);
	json_decref(rep);
	return out;
}

/* GET /api/v1/host/redundancy/control (administrateur) */
void mh_h_failover_status(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	mh_db_release(c->app->db, db);
	db = nullptr;
	if (mh_require(c, &u, MH_ROLE_ADMIN)) {
		json_t *s = failover_request("status", false, 0);
		mh_resp_json(c, 200, json_pack("{s:b, s:o}", "available", s != nullptr, "status", s ? s : json_null()));
	}
	mh_user_free(&u);
out:
	if (db)
		mh_db_release(c->app->db, db);
}

/* POST /api/v1/host/redundancy/control (administrateur) : promote, rejoin ; intention durable
 * d'abord, puis une seule demande au contrôleur. */
void mh_h_failover_action(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	enum { F_ID, F_CMD, F_GEN, NF };
	mh_field f[NF] = {{.name = "request_id", .type = MH_T_UUID},
			  {.name = "command", .type = MH_T_STR},
			  {.name = "expected_generation", .type = MH_T_U64}};
	json_t *observed = nullptr;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_body_deny(c, "Command", f, NF) != 0 || !mh_require(c, &u, MH_ROLE_ADMIN) || mh_step_up(c, db, &u) != 0)
		goto done;
	const char *cmd = f[F_CMD].s;
	bool known = strlen(cmd) == f[F_CMD].len && (!strcmp(cmd, "promote") || !strcmp(cmd, "rejoin"));
	if (!known || f[F_GEN].u > (uint64_t)MAX_SAFE) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "commande ou génération invalide", 0);
		goto done;
	}
	char gen[32], uid[32];
	mh_i64s((int64_t)f[F_GEN].u, gen);
	mh_i64s(u.id, uid);
	if (begin(c, db) != 0)
		goto done;
	const char *v[4] = {f[F_ID].s, cmd, gen, uid};
	static const unsigned t[4] = {MH_OID_UUID, MH_OID_TEXT, MH_OID_INT8, MH_OID_INT8};
	PGresult *r = step(c, db, mh_qt(db, SQL_FO_INSERT, 4, v, nullptr, t));
	if (!r)
		goto done;
	bool one = !strcmp(PQcmdTuples(r), "1");
	PQclear(r);
	if (!one) {
		conflict(c, db, "demande déjà enregistrée ; consulter l’état sans répéter la commande");
		goto done;
	}
	const char *lv[4] = {uid, f[F_ID].s, cmd, gen};
	static const unsigned lt[4] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT, MH_OID_INT8};
	if (!exec_tx(c, db, mh_qt(db, SQL_FO_LOG_REQUESTED, 4, lv, nullptr, lt)) || commit(c, db) != 0)
		goto done;
	observed = failover_request(cmd, true, f[F_GEN].u);
	const char *outcome = observed ? "acknowledged" : "uncertain";
	const char *ov[2] = {f[F_ID].s, outcome};
	static const unsigned ot[2] = {MH_OID_UUID, MH_OID_TEXT};
	const char *rv[3] = {uid, f[F_ID].s, outcome};
	static const unsigned rt[3] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT};
	if (begin(c, db) != 0 || !exec_tx(c, db, mh_qt(db, SQL_FO_OUTCOME, 2, ov, nullptr, ot)) ||
	    !exec_tx(c, db, mh_qt(db, SQL_FO_LOG_RESULT, 3, rv, nullptr, rt)) || commit(c, db) != 0)
		goto done;
	mh_resp_json(c, 200, json_pack("{s:s, s:s, s:O, s:b}", "request_id", f[F_ID].s, "outcome", outcome, "status",
				       observed ? observed : json_null(), "retry_allowed", 0));
done:
	mh_user_free(&u);
out:
	json_decref(observed);
	mh_fields_free(f, NF);
	mh_db_release(c->app->db, db);
}
