/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Routes propres au Hub C. L'état vient des publications, sans requête vers un moteur. */
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "host.h"
#include "moteurs.h"
#include "vbs_plus_read.h"
#include "virtuels.h"
#include "outils_routes.h"
#include "query.h"
#include "routes.h"
#include "mh_common.h"

typedef enum { CATALOG, MOUNTS, STATUS, READ, SAVE, RECOMMEND } action;

NODISCARD static json_t *virtual_snapshot(mh_db *db)
{
	/* Le poller normalise déjà ce relevé toutes les cinq secondes. Ne pas
	 * transférer les clients, ni réinterroger le service pour une fiche. */
	const char *v[] = {MH_VIRT_KEY};
	PGresult *r = mh_q(db,
		"SELECT (value - ARRAY['rovers','error','error_at'])::text FROM settings"
		" WHERE key = $1 AND jsonb_typeof(value) = 'object'", 1, v, nullptr);
	json_t *doc = nullptr;
	if (mh_db_ok(r) && PQntuples(r) == 1 && !PQgetisnull(r, 0, 0)) {
		size_t len = (size_t)PQgetlength(r, 0, 0);
		if (len <= 8 * 1024 * 1024)
			doc = json_loadb(PQgetvalue(r, 0, 0), len, JSON_REJECT_DUPLICATES, nullptr);
	}
	PQclear(r);
	return doc;
}

NODISCARD int64_t mh_virtual_time_ms(const json_t *doc)
{
	const json_t *at = json_object_get(doc, "at");
	int64_t seconds, ms;
	int32_t ns;
	if (!json_is_string(at) || !mh_rfc3339_strict(json_string_value(at), json_string_length(at), &seconds, &ns) ||
	    ckd_mul(&ms, seconds, 1000) || ckd_add(&ms, ms, ns / 1000000))
		return 0;
	return ms;
}

static void failure(mh_ctx *c, int code)
{
	const char *msg = code == 409 ? "revision_conflict" : code == 422 ? "confirm_unvalidated" :
			  code == 400 ? "invalid_settings" : "settings_unavailable";
	mh_resp_json(c, code, json_pack("{s:s,s:s}", "error", msg, "code", msg));
}

NODISCARD static json_t *vbs_plus_observed(double now, int tile, int64_t from, int64_t to)
{
	const char *state = getenv("MH_VBS_PLUS_STATE");
	if (!state || !*state)
		state = getenv("VBS_PLUS_DIRECT_STATE");
	return mh_vbs_plus_read(state && *state ? state : "/var/lib/vbs-direct/state.json", now, tile, from, to);
}

NODISCARD static double clock_s(void)
{
	struct timespec ts;
	return clock_gettime(CLOCK_REALTIME, &ts) == 0 ?
		(double)ts.tv_sec + (double)ts.tv_nsec / 1e9 : (double)time(nullptr);
}

/* Allumer ou conseiller VBS+ exige un moteur qui publie maintenant. Éteindre reste toujours permis. */
NODISCARD static bool vbs_plus_refused(const json_t *body, action act)
{
	const char *id = json_string_value(json_object_get(body, "id"));
	if (act == RECOMMEND ? !id || strcmp(id, "vbs-plus") : !json_is_true(json_object_get(body, "enabled")))
		return false;
	json_t *data = vbs_plus_observed(clock_s(), -1, 0, 0);
	bool refused = !mh_vbs_plus_publishes(data);
	json_decref(data);
	return refused;
}

static void save(mh_ctx *c, const char *path, int64_t actor, action act)
{
	json_t *v = nullptr, *response = nullptr;
	if (c->body_len > 32768) {
		failure(c, 400);
		return;
	}
	if (mh_body_value(c, &v))
		return;
	/* On refuse aussi une double clé, notamment pour la confirmation. */
	json_t *strict = json_loadb(c->body, c->body_len, JSON_REJECT_DUPLICATES, nullptr);
	int rc = 400;
	if (strict && json_equal(v, strict) && vbs_plus_refused(strict, act)) {
		rc = 422;
		response = json_pack("{s:s,s:s}", "code", "vbs_plus_unavailable", "error",
			"VBS+ est à l’étude, éteint et non disponible : aucun moteur ne publie. Rien n’a été enregistré.");
	} else if (strict && json_equal(v, strict)) {
		int64_t now = (int64_t)time(nullptr);
		rc = act == RECOMMEND ? mh_engine_recommend(path, strict, actor, now, &response) :
			mh_engine_save(path, strict, actor, now, &response);
	}
	json_decref(strict);
	json_decref(v);
	if (response)
		mh_resp_json(c, rc, response);
	else
		failure(c, rc);
}

static void show(mh_ctx *c, action act, const json_t *virtuals, const char *config)
{
	mh_qfield q[] = { {.name="tile", .type=MH_Q_I64}, {.name="from", .type=MH_Q_I64},
			  {.name="to", .type=MH_Q_I64} };
	if (act == STATUS && mh_query_deny(c, q, 3))
		return;
	if ((q[0].present && (q[0].i < 0 || q[0].i >= MH_VP_TILES)) || q[1].i < 0 || q[2].i < 0 ||
	    (q[2].i && q[2].i < q[1].i)) {
		mh_resp_json(c, 400, json_pack("{s:s}", "error", "invalid_period_or_tile"));
		return;
	}
	double now = clock_s();
	json_t *data = vbs_plus_observed(now, q[0].present ? (int)q[0].i : -1, q[1].i, q[2].i);
	json_t *desired = mh_engine_load(config);
	mh_vbs_plus_effective(desired, data);
	if (act == READ) {
		json_decref(data);
		if (desired)
			mh_resp_json(c, 200, desired);
		else
			failure(c, 503);
		return;
	}
	json_t *preferences = mh_engine_preferences(config);
	if (!preferences)
		preferences = json_pack("{s:n,s:n}", "recommendation_revision", "recommendations");
	mh_engine_inputs inputs = {.observed=data, .desired=desired, .preferences=preferences,
		.virtuals=virtuals, .virtuals_ms=mh_virtual_time_ms(virtuals), .now_ms=(int64_t)(now * 1000.0)};
	json_t *doc = act == MOUNTS ? mh_engine_mounts(&inputs) : mh_engines(&inputs);
	if (act == STATUS) {
		if (json_object_set(data, "engine", mh_engine_get(doc, "vbs-plus")))
			mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		else
			mh_resp_json(c, 200, json_incref(data));
		json_decref(doc);
	} else {
		mh_resp_json(c, 200, doc);
	}
	json_decref(data);
	json_decref(preferences);
	json_decref(desired);
}

static void dispatch(mh_ctx *c, action act)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u)) {
		mh_db_release(c->app->db, db);
		return;
	}
	bool allowed = act == MOUNTS || mh_require(c, &u, MH_ROLE_OPERATOR);
	json_t *virtuals = allowed && (act == CATALOG || act == MOUNTS) ? virtual_snapshot(db) : nullptr;
	mh_db_release(c->app->db, db);
	if (allowed) {
		const char *config = getenv("MH_VBS_PLUS_CONFIG");
		mh_resp_header(&c->resp, "cache-control", "no-store");
		if (act == SAVE || act == RECOMMEND)
			save(c, config, u.id, act);
		else
			show(c, act, virtuals, config);
	}
	json_decref(virtuals);
	mh_user_free(&u);
}

void mh_h_c_seul_engines(mh_ctx *c) { dispatch(c, CATALOG); }
void mh_h_c_seul_engine_mounts(mh_ctx *c) { dispatch(c, MOUNTS); }
void mh_h_c_seul_vbs_plus_status(mh_ctx *c) { dispatch(c, STATUS); }
void mh_h_c_seul_vbs_plus_settings(mh_ctx *c) { dispatch(c, READ); }
void mh_h_c_seul_vbs_plus_update(mh_ctx *c) { dispatch(c, SAVE); }
void mh_h_c_seul_engine_recommend(mh_ctx *c) { dispatch(c, RECOMMEND); }
