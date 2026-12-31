/*
 * Étape 2 (suite) : rovers et modération (api/rovers.rs) : sessions client évaluées, détail,
 * statistiques ; signalements, coupures, blocages d'adresses, journal de modération.
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "castercfg.h"
#include "donnees_fixe.h"
#include "json.h"
#include "log.h"
#include "mapi.h"
#include "outils_routes.h"
#include "query.h"
#include "routes_bases.h"
#include "rovers_carte_sql.h"
#include "rovers_stats_carte.h"
#include "sql_rust.h"
#include "text.h"
#include "virtuels.h"
#include "vpn.h"

#include "mh_common.h"

static int64_t clampi(int64_t v, int64_t lo, int64_t hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

/* Action enregistrée mais pas encore en service : le caster ne répond pas, ou refuse la liste. */
static void dire_attente(json_t *rep, const char *fait)
{
	const char *refuses = mh_caster_refuses();
	char m[600];
	if (*refuses)
		snprintf(m, sizeof m, "%s ; le caster répond mais garde l'ancienne liste (refusé : %s), "
				      "le hub réessaie toutes les minutes", fait, refuses);
	else
		snprintf(m, sizeof m, "%s ; le caster n'est pas encore à jour (injoignable), "
				      "le hub réessaie toutes les minutes", fait);
	json_object_set_new(rep, "message", json_string(m));
	json_object_set_new(rep, "caster_refused", json_boolean(*refuses != 0));
}

/* log_action : 0, ou -1 et l'erreur écrite. Prend `details`. */
static int log_action(mh_ctx *c, mh_db *db, const mh_user *u, const char *action, const char *target,
		      const char *reason, json_t *details)
{
	mh_buf d;
	mh_buf_init(&d, 0);
	int rc = -1;
	if (!details || mh_json_dump(details, &d) != 0 || mh_buf_failed(&d)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto out;
	}
	char id[32];
	mh_i64s(u->id, id);
	const char *v[5] = {id, action, target, reason, d.data};
	static const unsigned t[5] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
	PGresult *r = mh_qt(db, SQL_MODERATION_LOG, 5, v, nullptr, t);
	if (mh_db_ok(r))
		rc = 0;
	else
		mh_db_error(c, r);
	PQclear(r);
out:
	json_decref(details);
	mh_buf_free(&d);
	return rc;
}

/* Route sans paramètre : compte, require_staff, requête rendant une valeur JSON. */
#define STAFF_JSON(NOM, SQL)                                                   \
	void NOM(mh_ctx *c)                                                    \
	{                                                                      \
		mh_db *db = mh_db_or_500(c);                                   \
		if (!db)                                                       \
			return;                                                \
		mh_user u;                                                     \
		if (mh_auth_user(c, db, &u) == 0) {                            \
			if (mh_staff(c, &u))                                   \
				mh_json_reply(c, mh_q(db, SQL, 0, nullptr, nullptr)); \
			mh_user_free(&u);                                      \
		}                                                              \
		mh_db_release(c->app->db, db);                                 \
	}

/* GET /api/v1/rovers */
STAFF_JSON(mh_h_rovers_list, SQL_ROVERS_LIST)
/* GET /api/v1/moderation/flags/summary */
STAFF_JSON(mh_h_rovers_flags_summary, SQL_FLAGS_SUMMARY)
/* GET /api/v1/moderation/blocks */
STAFF_JSON(mh_h_rovers_list_blocks, SQL_BLOCKS_LIST)

/* Même numéro de connexion et même montage, dans un relevé de cette session active.
 * L'horloge de « at » date le relevé réussi, contrairement à settings.updated_at après une erreur. */
static const char sql_choix_rover[] =
	"WITH choix AS ("
	" SELECT v.value->>'at' AS at, jsonb_path_query_first(v.value,"
	"   '$.rovers[*] ? (@.id == $id && @.mountpoint == $mp)',"
	"   jsonb_build_object('id', s.caster_id, 'mp', s.mountpoint)) AS rover, s.started_at"
	" FROM sessions s JOIN settings v ON v.key = '" MH_VIRT_KEY "'"
	" WHERE s.id = $1 AND s.kind = 'client' AND s.ended_at IS NULL"
	"   AND v.value->>'state' = 'ok'"
	"   AND (v.value->>'at')::timestamptz BETWEEN greatest(s.started_at, now() - interval '30 seconds') AND now()"
	")"
	" SELECT jsonb_build_object('at', at, 'served_by', rover->'served_by', 'base', rover->'base',"
	"   'choice_time', rover->'choice_time', 'switches', rover->'switches', 'last_reason', rover->'last_reason')"
	" FROM choix WHERE rover IS NOT NULL"
	"   AND ((rover->>'choice_time') IS NULL OR (rover->>'choice_time')::timestamptz >= started_at)";

static void joindre_choix_rover(mh_db *db, json_t *fiche, const char *id)
{
	const char *v[] = {id};
	PGresult *r = mh_db_exec_(db, sql_choix_rover, 1, v, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		mh_warn("choix du rover : relevé illisible pour %s", id);
	} else if (PQntuples(r) == 1) {
		json_t *choix = mh_json_parse_serde(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0));
		if (choix)
			(void)json_object_set_new(fiche, "virtual_choice", choix);
	}
	PQclear(r);
}

/* GET /api/v1/rovers/{id} */
void mh_h_rovers_get_one(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	int64_t id;
	if (mh_path_id(c, "id", &id) != 0 || !mh_staff(c, &u))
		goto done;
	char ids[32];
	mh_i64s(id, ids);
	const char *v[1] = {ids};
	static const unsigned t[1] = {MH_OID_INT8};
	json_t *j = mh_json_cell(c, mh_qt(db, SQL_ROVERS_GET, 1, v, nullptr, t));
	if (!j)
		goto done;
	json_t *s = json_object_get(j, "session");
	if (!s || json_is_null(s)) {
		json_decref(j);
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
	} else {
		if (json_is_null(json_object_get(s, "ended_at")))
			joindre_choix_rover(db, j, ids);
		mh_resp_json(c, 200, j);
	}
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/rovers/stats?days&mountpoint ; part=summary|heatmap propre au hub C (rovers_carte_sql.h :
 * lecture en deux temps ; sans effet avec hours ou max_km), absent : réponse du Rust. */
void mh_h_rovers_stats(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_qfield q[3] = {{.name = "days", .type = MH_Q_I64}, {.name = "mountpoint", .type = MH_Q_STR},
			  {.name = "part", .type = MH_Q_STR}};
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_query(c, q, 3) != 0)
		goto done;
	if (q[1].present && mh_nul_500(c, q[1].s, q[1].len))
		goto done;
	/* 0 : tout (Rust) ; 1 : sans la carte ; 2 : la carte seule. Une autre valeur est ignorée, comme le
	 * Rust ignore le paramètre. */
	int part = 0;
	if (q[2].present && q[2].len == 7 && !memcmp(q[2].s, "summary", 7))
		part = 1;
	else if (q[2].present && q[2].len == 7 && !memcmp(q[2].s, "heatmap", 7))
		part = 2;
	mh_fixe_params fx; /* hours, max_km : propres au hub C (donnees_fixe.h) */
	if (mh_fixe_params_lire(c, &fx) != 0)
		goto done;
	if (u.role == MH_ROLE_OWNER) {
		if (!q[1].present) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
				     "un propriétaire doit préciser l'une de ses bases (mountpoint)", 0);
			goto done;
		}
		const char *v[1] = {q[1].s};
		static const unsigned t[1] = {MH_OID_TEXT};
		PGresult *r = mh_qt(db, SQL_ROVERS_STATS_OWNER, 1, v, nullptr, t);
		if (!mh_db_ok(r)) {
			mh_db_error(c, r);
			PQclear(r);
			goto done;
		}
		bool mine = PQntuples(r) > 0 && !PQgetisnull(r, 0, 0) && mh_db_i64(r, 0, 0) == u.id;
		PQclear(r);
		if (!mine) {
			mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
			goto done;
		}
	}
	char d[32];
	if (fx.actif) {
		mh_fixe_repondre(c, db, clampi(q[0].present ? q[0].i : 7, 1, 365), q[1].present ? q[1].s : nullptr, &fx);
		goto done;
	}
	mh_i64s(clampi(q[0].present ? q[0].i : 7, 1, 365), d);
	const char *v[2] = {d, q[1].present ? q[1].s : nullptr};
	static const unsigned t[2] = {MH_OID_INT4, MH_OID_TEXT};
	/* Requête du Rust, carte de chaleur récrite (même résultat, plus vite) : rovers_carte_sql.h. */
	if (part == 1)
		mh_json_reply(c, mh_qt(db, SQL_ROVERS_STATS_RESUME, 2, v, nullptr, t));
	else if (part == 2)
		mh_json_reply(c, mh_qt(db, MH_SQL_ROVERS_CARTE_SEULE, 2, v, nullptr, t));
	else
		mh_json_reply(c, mh_qa(db, SQL_ROVERS_STATS_CARTE, 2, v, nullptr, t));
done:
	mh_qfields_free(q, 3);
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/moderation/flags?open&limit */
void mh_h_rovers_flags(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_qfield q[2] = {{.name = "open", .type = MH_Q_BOOL}, {.name = "limit", .type = MH_Q_I64}};
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_query(c, q, 2) == 0 && mh_staff(c, &u)) {
		char lim[32];
		mh_i64s(clampi(q[1].present ? q[1].i : 200, 1, 2000), lim);
		const char *v[2] = {q[0].present ? (q[0].b ? "t" : "f") : nullptr, lim};
		static const unsigned t[2] = {MH_OID_BOOL, MH_OID_INT8};
		mh_json_reply(c, mh_qt(db, SQL_FLAGS, 2, v, nullptr, t));
	}
	mh_qfields_free(q, 2);
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/moderation/journal?limit */
void mh_h_rovers_journal(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_qfield q[1] = {{.name = "limit", .type = MH_Q_I64}};
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_query(c, q, 1) == 0 && mh_staff(c, &u)) {
		char lim[32];
		mh_i64s(clampi(q[0].present ? q[0].i : 200, 1, 2000), lim);
		const char *v[1] = {lim};
		static const unsigned t[1] = {MH_OID_INT8};
		mh_json_reply(c, mh_qt(db, SQL_JOURNAL, 1, v, nullptr, t));
	}
	mh_qfields_free(q, 1);
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* POST /api/v1/moderation/flags/{id}/ack */
void mh_h_rovers_ack_flag(mh_ctx *c)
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
	char ids[32], uid[32];
	mh_i64s(id, ids);
	mh_i64s(u.id, uid);
	const char *v[2] = {ids, uid};
	static const unsigned t[2] = {MH_OID_INT8, MH_OID_INT8};
	PGresult *r = mh_qt(db, SQL_ACK_FLAG, 2, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	if (PQntuples(r) == 0) {
		PQclear(r);
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	json_t *det = json_pack("{s:s}", "code", PQgetvalue(r, 0, 0));
	PQclear(r);
	char target[64];
	snprintf(target, sizeof target, "signalement %" PRId64, id);
	if (log_action(c, db, &u, "acquitter", target, nullptr, det) == 0)
		mh_resp_json(c, 200, json_pack("{s:I,s:b}", "id", (json_int_t)id, "acked", true));
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

static json_t *opt_text(const PGresult *r, int row, int col)
{
	return PQgetisnull(r, row, col) ? json_null() : json_string(PQgetvalue(r, row, col));
}

/* POST /api/v1/rovers/{id}/drop {reason?} */
void mh_h_rovers_drop_rover(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[1] = {{.name = "reason", .type = MH_T_OPT_STR}};
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	int64_t id;
	if (mh_path_id(c, "id", &id) != 0 || mh_body(c, "Reason", f, 1) != 0)
		goto done;
	if (!mh_require(c, &u, MH_ROLE_OPERATOR))
		goto fields;
	char ids[32];
	mh_i64s(id, ids);
	const char *v[1] = {ids};
	static const unsigned t[1] = {MH_OID_INT8};
	PGresult *r = mh_qt(db, SQL_DROP_ROVER, 1, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto fields;
	}
	if (PQntuples(r) == 0) {
		PQclear(r);
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto fields;
	}
	int64_t cid = mh_db_i64(r, 0, 0);
	json_t *det = json_pack("{s:I,s:o,s:o}", "caster_id", (json_int_t)cid, "ip", opt_text(r, 0, 1), "user_agent",
				opt_text(r, 0, 2));
	PQclear(r);
	json_t *res;
	char err[512];
	if (mh_mapi_drop(&c->app->cfg, cid, &res, err, sizeof err) != 0) {
		json_decref(det);
		mh_api_error(c, MH_E_CASTER, nullptr, err, 0);
		goto fields;
	}
	if (f[0].present && mh_nul_500(c, f[0].s, f[0].len)) {
		json_decref(det);
		json_decref(res);
		goto fields;
	}
	char target[64];
	snprintf(target, sizeof target, "session %" PRId64, id);
	if (log_action(c, db, &u, "couper", target, f[0].present ? f[0].s : nullptr, det) == 0)
		mh_resp_json(c, 200, json_pack("{s:I,s:o}", "session_id", (json_int_t)id, "result", res));
	else
		json_decref(res);
fields:
	mh_fields_free(f, 1);
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* POST /api/v1/moderation/blocks {prefix, quota?, reason, hours?, drop_sessions?} */
void mh_h_rovers_create_block(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[5] = {{.name = "prefix", .type = MH_T_STR},
			 {.name = "quota", .type = MH_T_OPT_I32},
			 {.name = "reason", .type = MH_T_STR},
			 {.name = "hours", .type = MH_T_OPT_I64},
			 {.name = "drop_sessions", .type = MH_T_OPT_BOOL}};
	mh_buf prefix, reason;
	mh_buf_init(&prefix, 0);
	mh_buf_init(&reason, 0);
	json_t *dropped = json_array();
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_body(c, "NewBlock", f, 5) != 0)
		goto done;
	if (!mh_require(c, &u, MH_ROLE_OPERATOR))
		goto fields;
	if (!mh_normalize_prefix(f[0].s, f[0].len, &prefix) || mh_buf_failed(&prefix)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "préfixe IP invalide (ex. 192.0.2.7 ou 192.0.2.0/24)", 0);
		goto fields;
	}
	const char *slash = strchr(prefix.data, '/');
	if (slash) {
		long l = strtol(slash + 1, nullptr, 10);
		int min = strchr(prefix.data, ':') ? 32 : 16;
		if (l < min) {
			char m[200];
			snprintf(m, sizeof m,
				 "préfixe trop large : /%d au plus large, pour ne pas couper une partie du réseau par erreur",
				 min);
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr, m, 0);
			goto fields;
		}
	}
	size_t ra, rl;
	mh_trim_unicode(f[2].s, f[2].len, &ra, &rl);
	if (rl == 0) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "motif requis", 0);
		goto fields;
	}
	mh_buf_put(&reason, f[2].s + ra, rl);
	int64_t quota = f[1].present ? f[1].i : 0;
	if (quota < 0) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "quota négatif", 0);
		goto fields;
	}
	if (mh_buf_failed(&reason)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto fields;
	}
	/* Adresses du hub lui-même. */
	PGresult *r = mh_q(db, SQL_BLOCK_HUB_IPS, 0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto fields;
	}
	mh_vpn vpn;
	mh_vpn_from_env(&vpn);
	char vsrv[160];
	snprintf(vsrv, sizeof vsrv, "%s.1", vpn.subnet);
	int n = PQntuples(r);
	const char *hit = nullptr;
	for (int i = -2; i <= n && !hit; i++) {
		const char *ip = i == -2 ? "127.0.0.1" : i == -1 ? "::1" : i < n ? PQgetvalue(r, i, 0) : vpn.enabled ? vsrv : nullptr;
		if (ip && mh_prefix_contains(prefix.data, prefix.len, ip, strlen(ip)))
			hit = ip;
	}
	if (hit) {
		mh_buf m;
		mh_buf_init(&m, 0);
		mh_buf_putf(&m, "ce préfixe contient %s, utilisée par le hub lui-même", hit);
		PQclear(r);
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, mh_buf_failed(&m) ? "" : m.data, 0);
		mh_buf_free(&m);
		goto fields;
	}
	PQclear(r);
	if (mh_nul_500(c, reason.data, reason.len))
		goto fields;
	char qs[32], uid[32], hs[32];
	mh_i64s(quota, qs);
	mh_i64s(u.id, uid);
	if (f[3].present)
		mh_i64s(clampi(f[3].i, 1, 24 * 365), hs);
	const char *v[5] = {prefix.data, qs, reason.data, uid, f[3].present ? hs : nullptr};
	static const unsigned t[5] = {MH_OID_TEXT, MH_OID_INT4, MH_OID_TEXT, MH_OID_INT8, MH_OID_INT8};
	r = mh_qt(db, SQL_BLOCK_INSERT, 5, v, nullptr, t);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		mh_db_error(c, r);
		PQclear(r);
		goto fields;
	}
	int64_t id = mh_db_i64(r, 0, 0);
	PQclear(r);
	/* Le blocage est enregistré : même si le caster ne répond pas, il est journalisé et la réponse
	 * le dit (écart voulu avec le Rust, qui répond 502 sans journaliser une action pourtant écrite en
	 * base). Les fichiers du caster sont réécrits et le caster rechargé à la tâche de la minute. */
	char err[512];
	int s = mh_caster_sync(db, &c->app->cfg, err, sizeof err);
	bool attente = !mh_caster_repris(s, "blocklist"); /* un autre fichier refusé n'empêche pas ce blocage */
	if (s < 0)
		mh_warn("blocage %" PRId64 " enregistré, caster pas encore à jour : %s", id, err);
	if (quota == 0 && (!f[4].present || f[4].b)) {
		r = mh_q(db, SQL_BLOCK_OPEN_SESSIONS, 0, nullptr, nullptr);
		if (!mh_db_ok(r)) {
			mh_db_error(c, r);
			PQclear(r);
			goto fields;
		}
		for (int i = 0; i < PQntuples(r); i++) {
			const char *ip = PQgetvalue(r, i, 2);
			json_t *res = nullptr;
			if (mh_prefix_contains(prefix.data, prefix.len, ip, strlen(ip)) &&
			    mh_mapi_drop(&c->app->cfg, mh_db_i64(r, i, 1), &res, err, sizeof err) == 0)
				json_array_append_new(dropped, json_integer(mh_db_i64(r, i, 0)));
			json_decref(res);
		}
		PQclear(r);
	}
	json_t *det = json_pack("{s:I,s:I,s:o,s:O}", "block_id", (json_int_t)id, "quota", (json_int_t)quota, "hours",
				f[3].present ? json_integer(f[3].i) : json_null(), "dropped_sessions", dropped);
	if (det && attente)
		json_object_set_new(det, "caster_pending", json_string(err));
	if (log_action(c, db, &u, quota == 0 ? "bloquer" : quota == MH_BLOC_SANS_LIMITE ? "exempter" : "limiter", prefix.data, reason.data, det) != 0)
		goto fields;
	json_t *rep = json_pack("{s:I,s:s,s:I,s:b,s:O,s:b}", "id", (json_int_t)id, "prefix", prefix.data, "quota",
				(json_int_t)quota, "reloaded", s != 0 && !attente, "dropped_sessions", dropped,
				"caster_pending", attente);
	if (rep && attente)
		dire_attente(rep, quota == 0 ? "blocage enregistré et journalisé" : "limitation enregistrée et journalisée");
	mh_resp_json(c, 200, rep);
fields:
	mh_fields_free(f, 5);
done:
	mh_user_free(&u);
out:
	json_decref(dropped);
	mh_buf_free(&prefix);
	mh_buf_free(&reason);
	mh_db_release(c->app->db, db);
}

/* DELETE /api/v1/moderation/blocks/{id} */
void mh_h_rovers_lift_block(mh_ctx *c)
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
	char ids[32], uid[32];
	mh_i64s(id, ids);
	mh_i64s(u.id, uid);
	const char *v[2] = {ids, uid};
	static const unsigned t[2] = {MH_OID_INT8, MH_OID_INT8};
	PGresult *r = mh_qt(db, SQL_BLOCK_LIFT, 2, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	if (PQntuples(r) == 0) {
		PQclear(r);
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	char *prefix = strdup(PQgetvalue(r, 0, 0));
	PQclear(r);
	char err[512];
	if (!prefix) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
	} else {
		/* Levée enregistrée : journalisée même si le caster ne répond pas (voir create_block). */
		int s = mh_caster_sync(db, &c->app->cfg, err, sizeof err);
		bool attente = !mh_caster_repris(s, "blocklist");
		json_t *det = json_pack("{s:I}", "block_id", (json_int_t)id);
		if (s < 0)
			mh_warn("levée du blocage %" PRId64 " enregistrée, caster pas encore à jour : %s", id, err);
		if (det && attente)
			json_object_set_new(det, "caster_pending", json_string(err));
		if (log_action(c, db, &u, "debloquer", prefix, nullptr, det) == 0) {
			json_t *rep = json_pack("{s:I,s:b,s:b}", "id", (json_int_t)id, "lifted", true, "caster_pending",
						attente);
			if (rep && attente)
				dire_attente(rep, "levée du blocage enregistrée et journalisée");
			mh_resp_json(c, 200, rep);
		}
	}
	free(prefix);
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* Bannissements en cours du caster (page `bans` de son API d'administration) : adresses bannies et
 * comptes écartés d'une adresse après des mots de passe faux. Lus en direct, jamais enregistrés.
 * 0, ou -1 et l'erreur écrite. */
static int lire_bannissements(mh_ctx *c, json_t **out)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	json_t *v = mh_mapi_get(&c->app->cfg, "bans", &b) == 0 && !mh_buf_failed(&b) && b.len > 0
			? mh_json_parse_serde(b.data, b.len) : nullptr;
	mh_buf_free(&b);
	if (json_is_array(json_object_get(v, "bans")) && json_is_integer(json_object_get(v, "total"))) {
		*out = v;
		return 0;
	}
	json_decref(v);
	mh_api_error(c, MH_E_CASTER, nullptr, "liste des bannissements illisible", 0);
	return -1;
}

/* GET /api/v1/moderation/bans */
void mh_h_c_seul_moderation_bannissements(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) == 0) {
		json_t *v;
		if (mh_staff(c, &u) && lire_bannissements(c, &v) == 0)
			mh_resp_json(c, 200, v);
		mh_user_free(&u);
	}
	mh_db_release(c->app->db, db);
}

/* POST /api/v1/moderation/bans/{id}/lift {kind} : `kind` « address » ou « account ». */
void mh_h_c_seul_moderation_bannissement_lever(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[1] = {{.name = "kind", .type = MH_T_STR}};
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	int64_t id;
	if (mh_path_id(c, "id", &id) != 0 || mh_body(c, "LiftBan", f, 1) != 0)
		goto done;
	if (!mh_require(c, &u, MH_ROLE_OPERATOR))
		goto fields;
	bool compte = f[0].len == 7 && !memcmp(f[0].s, "account", 7);
	if (!compte && !(f[0].len == 7 && !memcmp(f[0].s, "address", 7))) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "kind : address ou account attendu", 0);
		goto fields;
	}
	json_t *liste;
	if (lire_bannissements(c, &liste) != 0)
		goto fields;
	json_t *b = nullptr, *x;
	size_t k;
	json_array_foreach(json_object_get(liste, "bans"), k, x) {
		const char *genre = json_string_value(json_object_get(x, "kind"));
		if (json_integer_value(json_object_get(x, "id")) == id && genre && !strcmp(genre, f[0].s))
			b = x;
	}
	const char *ip = json_string_value(json_object_get(b, "ip"));
	char extra[64], err[512];
	snprintf(extra, sizeof extra, "&id=%" PRId64 "&kind=%s", id, compte ? "account" : "address");
	mh_buf rep;
	mh_buf_init(&rep, 0);
	if (!ip) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0); /* déjà fini, ou déjà levé */
	} else if (mh_mapi_post_err(&c->app->cfg, "unban", extra, &rep, err, sizeof err) != 0) {
		mh_api_error(c, MH_E_CASTER, nullptr, err, 0);
	} else {
		json_t *v = mh_json_parse_serde(rep.data ? rep.data : "", rep.len);
		bool leve = json_integer_value(json_object_get(v, "result")) == 1;
		json_decref(v);
		json_t *det = json_pack("{s:s,s:O?,s:O?}", "kind", f[0].s, "role", json_object_get(b, "role"), "account",
					json_object_get(b, "account"));
		if (!leve) {
			json_decref(det);
			mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		} else if (log_action(c, db, &u, "lever_bannissement", ip, nullptr, det) == 0) {
			mh_resp_json(c, 200, json_pack("{s:I,s:b,s:s}", "id", (json_int_t)id, "lifted", true, "ip", ip));
		}
	}
	mh_buf_free(&rep);
	json_decref(liste);
fields:
	mh_fields_free(f, 1);
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}
