/*
 * Étape 2 : caster (api/core.rs : caster_status, caster_reload).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "castercfg.h"
#include "comptes.h"
#include "json.h"
#include "mapi.h"
#include "routes.h"
#include "outils_routes.h"
#include "virtuels.h"

#include "mh_common.h"

/* st.mapi.raw(what).ok() puis serde_json::from_str::<Value>(…).ok() */
static json_t *raw_json(const mh_config *cfg, const char *what)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	json_t *v = nullptr;
	if (mh_mapi_get(cfg, what, &b) == 0)
		v = mh_json_parse_serde(b.data ? b.data : "", b.len);
	mh_buf_free(&b);
	return v ? v : json_null();
}

/* GET /api/v1/caster/status */
void mh_h_core_caster_status(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0) {
		mh_db_release(c->app->db, db);
		return;
	}
	mh_db_release(c->app->db, db);
	if (u.role == MH_ROLE_OWNER) { /* require_staff */
		mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
		mh_user_free(&u);
		return;
	}
	mh_user_free(&u);
	const mh_config *cfg = &c->app->cfg;
	json_t *mem = raw_json(cfg, "mem"), *nodes = raw_json(cfg, "nodes"),
	       *ls = raw_json(cfg, "livesources");
	mh_buf m;
	mh_buf_init(&m, 0);
	json_t *metrics = mh_mapi_get(cfg, "metrics", &m) == 0 ? json_stringn(m.data ? m.data : "", m.len)
							       : json_null();
	mh_buf_free(&m);
	mh_resp_json(c, 200,
		     json_pack("{s:b, s:o, s:o, s:o, s:o}", "up", !json_is_null(mem), "mem", mem, "nodes", nodes,
			       "livesources", ls, "metrics", metrics));
}

/* POST /api/v1/caster/reload */
void mh_h_core_caster_reload(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (u.role < MH_ROLE_OPERATOR) {
		mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
		goto done;
	}
	char err[512] = "";
	int r = mh_caster_sync(db, &c->app->cfg, err, sizeof err);
	if (r < 0) {
		mh_api_error(c, MH_E_CASTER, *mh_caster_refuses() ? "caster_refused" : nullptr, err, 0);
		goto done;
	}
	if (r == 0 && mh_caster_reload(&c->app->cfg, err, sizeof err) != 0) {
		mh_api_error(c, MH_E_CASTER, *mh_caster_refuses() ? "caster_refused" : nullptr, err, 0);
		goto done;
	}
	if (r == 0)
		mh_caster_note_reload(db);
	mh_resp_json(c, 200, json_pack("{s:b, s:b}", "ok", 1, "regenerated", r == 1));
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/caster/virtual : points de montage virtuels du caster (NEAR, NEAR4, VBS), PROPRE AU
 * HUB C (ROUTES_C_SEUL de tools/routes_rust.py ; le hub Rust répond 404 et la page le dit).
 * Dernier relevé de mh-poller (virtuels.c), lu dans `settings` et rendu tel quel, avec l'heure
 * de son écriture (`checked_at`). Aucun relevé encore : { "state": "pending" }. Mêmes droits que
 * GET /api/v1/caster/status (require_staff). */
void mh_h_c_seul_caster_virtual(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (!mh_staff(c, &u))
		goto done;
	const char *v[1] = {MH_VIRT_KEY};
	PGresult *r = mh_q(db, "SELECT value::text, updated_at FROM settings WHERE key = $1", 1, v, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	json_t *doc = nullptr;
	if (PQntuples(r) == 0) {
		doc = json_pack("{s:s}", "state", "pending");
	} else {
		doc = mh_json_parse_serde(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0));
		char at[40];
		if (doc && !json_is_object(doc)) {
			json_decref(doc);
			doc = nullptr;
		}
		if (doc && json_object_set_new(doc, "checked_at",
					       mh_utc3(PQgetvalue(r, 0, 1), at) ? json_string(at) : json_null()) != 0) {
			json_decref(doc);
			doc = nullptr;
		}
	}
	PQclear(r);
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, "relevé des points virtuels illisible", 0);
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}
