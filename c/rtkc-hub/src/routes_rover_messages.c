/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Retrait d'un message aux rovers, PROPRE AU HUB C (voir rover_messages.h ; ROUTES_C_SEUL de
 * tools/routes_rust.py, le hub Rust répond 404). Réglage : Système › Serveur › Conservation ;
 * retrait d'un message : Rovers › Appareils.
 *
 *   GET    /api/v1/rover-messages/settings  personnel : réglage en vigueur
 *   PUT    /api/v1/rover-messages/settings  administrateur : {enabled} ; éteindre efface tout
 *   GET    /api/v1/rover-messages/history   opérateur : messages notés, du plus récent au plus ancien
 *   DELETE /api/v1/rover-messages/{id}      opérateur : retire le message
 *
 * Allumer ou éteindre le réglage, et retirer un message, sont journalisés (journal du hub, sans
 * compte ; journal de modération du back-office, avec le compte, comme les autres actions sur les
 * rovers).
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "comptes.h"
#include "conservation_db.h"
#include "db.h"
#include "json.h"
#include "log.h"
#include "outils_routes.h"
#include "query.h"
#include "rover.h"
#include "rover_messages.h"
#include "routes.h"
#include "sql_rust.h"

#include "mh_common.h"

/* Réglage lu en base. 1 : allumé ; 0 : éteint ; -1 : pas de réglage (éteint) ; -2 : base en échec ;
 * -3 : valeur illisible (éteint). */
static int reglage(mh_db *db)
{
	const char *v[1] = {MH_RMSG_CLE};
	PGresult *r = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	int out = -2;
	if (mh_db_ok(r)) {
		out = -1;
		if (PQntuples(r) > 0 && !PQgetisnull(r, 0, 0)) {
			const char *s = PQgetvalue(r, 0, 0);
			bool a = false;
			out = mh_rmsg_reglage_lire(s, strlen(s), &a) ? (a ? 1 : 0) : -3;
		}
	}
	PQclear(r);
	return out;
}

/* Journal de modération (moderation_log, comme rovers::log_action). Faux si la base refuse. */
static bool journal(mh_db *db, const mh_user *u, const char *action, const char *target, const char *details)
{
	char id[32];
	mh_i64s(u->id, id);
	const char *v[5] = {id, action, target, "", details};
	static const unsigned t[5] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
	PGresult *r = mh_qt(db, SQL_MODERATION_LOG, 5, v, nullptr, t);
	bool ok = mh_db_ok(r);
	PQclear(r);
	return ok;
}

void mh_rmsg_noter(mh_db *db, int64_t user_id, const char *msg, const char *sev, const char *scope,
		   const char *mountpoints, const PGresult *devs)
{
	int n = PQntuples(devs);
	if (reglage(db) != 1)
		return; /* éteint (ou illisible) : rien n'est noté */
	char **ids = calloc((size_t)n + 1, sizeof *ids);
	size_t *lens = calloc((size_t)n + 1, sizeof *lens);
	mh_buf arr;
	mh_buf_init(&arr, 0);
	if (!ids || !lens) {
		mh_warn("retrait des messages aux rovers : mémoire, message non noté");
		goto out;
	}
	for (int i = 0; i < n; i++) {
		ids[i] = PQgetvalue(devs, i, 0);
		lens[i] = strlen(ids[i]);
	}
	mh_pg_text_array(ids, lens, (size_t)n, &arr);
	char uid[32], cnt[32];
	mh_i64s(user_id, uid);
	mh_i64s(n, cnt);
	if (mh_db_begin(db) != 0) {
		mh_warn("retrait des messages aux rovers : base refusée, message non noté");
		goto out;
	}
	/* Noté seulement si le réglage est encore allumé au moment d'écrire (un « éteindre » entre les
	 * deux ne laisse rien derrière lui). */
	const char *v[7] = {uid, msg, sev, scope, mountpoints ? mountpoints : "{}", cnt, MH_RMSG_CLE};
	static const unsigned t[7] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT_ARRAY, MH_OID_INT4,
				      MH_OID_TEXT};
	PGresult *r = mh_qt(db,
			    "INSERT INTO rover_messages (created_by, message, severity, scope, mountpoints, sent_to)"
			    " SELECT $1, $2, $3, $4, $5, $6 WHERE EXISTS (SELECT 1 FROM settings WHERE key = $7"
			    " AND jsonb_typeof(value) = 'object' AND value->'enabled' = 'true'::jsonb) RETURNING id",
			    7, v, nullptr, t);
	bool ok = mh_db_ok(r);
	if (ok && PQntuples(r) == 1) {
		char mid[32];
		snprintf(mid, sizeof mid, "%s", PQgetvalue(r, 0, 0));
		PQclear(r);
		const char *v2[3] = {mid, arr.data ? arr.data : "{}", msg};
		static const unsigned t2[3] = {MH_OID_INT8, MH_OID_TEXT_ARRAY, MH_OID_TEXT};
		r = mh_qt(db,
			  "INSERT INTO rover_message_targets (message_id, device_id, seq)"
			  " SELECT $1, e.device_id, max(e.seq) FROM rover_events e"
			  " WHERE e.device_id = ANY($2) AND e.type = 'operator_message' AND e.message = $3"
			  " GROUP BY e.device_id",
			  3, v2, nullptr, t2);
		ok = mh_db_ok(r);
	}
	PQclear(r);
	if (ok && mh_db_commit(db) == 0)
		goto out;
	mh_db_rollback(db);
	mh_warn("retrait des messages aux rovers : message non noté (base refusée)");
out:
	free(ids);
	free(lens);
	mh_buf_free(&arr);
}

/* Compte vérifié au niveau voulu ; rend la connexion (à relâcher par l'appelant) ou nul, réponse
 * écrite. */
static mh_db *entree(mh_ctx *c, mh_user *u, mh_role min)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return nullptr;
	if (mh_auth_user(c, db, u) != 0) {
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	bool ok = min == MH_ROLE_VIEWER ? mh_staff(c, u) : mh_require(c, u, min);
	if (!ok) {
		mh_user_free(u);
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	return db;
}

/* {enabled, origin, default_enabled, retention_days, setting_unreadable} */
static void repondre_reglage(mh_ctx *c, mh_db *db, int m)
{
	mh_conservation cons;
	int32_t reg;
	bool ill;
	char err[256];
	if (m == -2 || mh_db_conservation(db, c->app->cfg.retention_days, &cons, &reg, &ill, err, sizeof err) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	json_t *doc = json_pack("{s:b, s:s, s:b, s:i, s:b}", "enabled", m == 1, "origin", m >= 0 ? "reglage" : "defaut",
				"default_enabled", 0, "retention_days", (int)cons.plafond, "setting_unreadable", m == -3);
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

/* GET /api/v1/rover-messages/settings */
void mh_h_c_seul_rover_messages_reglage_lire(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, MH_ROLE_VIEWER);
	if (!db)
		return;
	repondre_reglage(c, db, reglage(db));
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/rover-messages/settings : {enabled} → 200 et le même document que GET. Éteindre
 * efface les messages notés et leurs destinataires. */
void mh_h_c_seul_rover_messages_reglage_regler(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, MH_ROLE_ADMIN);
	if (!db)
		return;
	enum { EN, NF };
	mh_field f[NF] = {[EN] = {.name = "enabled", .type = MH_T_BOOL}};
	if (mh_body_deny(c, "RoverMessagesSettings", f, NF) != 0)
		goto out;
	bool on = f[EN].b;
	int avant = reglage(db);
	if (avant == -2 || mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	const char *v[2] = {MH_RMSG_CLE, on ? "true" : "false"};
	PGresult *r = mh_q(db,
			   "INSERT INTO settings (key, value, updated_at) VALUES ($1, jsonb_build_object('enabled', $2::boolean), now())"
			   " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
			   2, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	int64_t effaces = 0;
	if (ok && !on) {
		r = mh_q(db, "DELETE FROM rover_messages", 0, nullptr, nullptr);
		ok = mh_db_ok(r);
		if (ok)
			effaces = strtoll(PQcmdTuples(r), nullptr, 10);
		PQclear(r);
	}
	char det[96];
	snprintf(det, sizeof det, "{\"enabled\": %s, \"erased_messages\": %" PRId64 "}", on ? "true" : "false", effaces);
	if (ok && (avant == 1) != on)
		ok = journal(db, &u, on ? "rover_messages_retrait_on" : "rover_messages_retrait_off", MH_RMSG_CLE, det);
	if (!ok || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	/* Ni compte ni adresse dans le journal du hub. */
	mh_info("retrait des messages aux rovers : réglage %s dans le back-office%s", on ? "allumé" : "éteint",
		on ? "" : ", messages notés effacés");
	repondre_reglage(c, db, reglage(db));
done:
	mh_fields_free(f, NF);
out:
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

#define SQL_RMSG_HISTORY                                                                                       \
	"SELECT COALESCE(json_agg(json_build_object('id', m.id, 'created_at_utc',"                              \
	" to_char(m.created_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS.MS\"Z\"'),"                     \
	" 'created_by', (SELECT username FROM users WHERE id = m.created_by), 'message', m.message,"           \
	" 'severity', m.severity, 'scope', m.scope, 'mountpoints', to_json(m.mountpoints), 'sent_to', m.sent_to," \
	" 'withdrawn_at_utc', to_char(m.withdrawn_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS.MS\"Z\"'),"  \
	" 'withdrawn_by', (SELECT username FROM users WHERE id = m.withdrawn_by), 'withdrawn_to', m.withdrawn_to)" \
	" ORDER BY m.created_at DESC, m.id DESC), '[]'::json)::text FROM (SELECT * FROM rover_messages"         \
	" WHERE created_at >= now() - make_interval(days => $2) ORDER BY created_at DESC, id DESC LIMIT $1) m"

/* GET /api/v1/rover-messages/history?limit= (1 à 500, 100 par défaut) :
 * {enabled, retention_days, messages: [...]} */
void mh_h_c_seul_rover_messages_historique(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, MH_ROLE_OPERATOR);
	if (!db)
		return;
	mh_qfield q[1] = {{.name = "limit", .type = MH_Q_I64}};
	if (mh_query(c, q, 1) != 0)
		goto out;
	int64_t lim = q[0].present ? q[0].i : 100;
	lim = lim < 1 ? 1 : lim > 500 ? 500 : lim;
	int m = reglage(db);
	mh_conservation cons;
	int32_t reg;
	bool ill;
	char err[256], ls[32], ds[32];
	if (m == -2 || mh_db_conservation(db, c->app->cfg.retention_days, &cons, &reg, &ill, err, sizeof err) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	mh_i64s(lim, ls);
	mh_i64s(cons.plafond, ds);
	const char *v[2] = {ls, ds};
	static const unsigned t[2] = {MH_OID_INT8, MH_OID_INT4};
	PGresult *r = mh_qt(db, SQL_RMSG_HISTORY, 2, v, nullptr, t);
	json_t *liste = nullptr;
	if (mh_db_ok(r) && PQntuples(r) == 1) {
		json_error_t e;
		liste = json_loads(PQgetvalue(r, 0, 0), 0, &e);
	}
	PQclear(r);
	json_t *doc = liste ? json_pack("{s:b, s:i, s:o}", "enabled", m == 1, "retention_days", (int)cons.plafond,
					"messages", liste)
			    : nullptr;
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
out:
	mh_qfields_free(q, 1);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* DELETE /api/v1/rover-messages/{id} : {id, targets, withdrawn_to}. 409 si le réglage est éteint
 * ou le message déjà retiré ; 404 s'il est inconnu (ou purgé).
 *
 * Ordre voulu : le retrait est réservé, les destinataires relevés et le retrait journalisé dans une
 * seule transaction, AVANT de prévenir le moindre appareil. Un échec de la base jusque-là annule
 * tout (500, message non retiré, aucun appareil prévenu). Une fois les appareils prévenus, la
 * réponse est 200 : un échec de la mise à jour finale du nombre d'appareils prévenus est seulement
 * signalé dans le journal du hub. */
void mh_h_c_seul_rover_messages_retirer(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, MH_ROLE_OPERATOR);
	if (!db)
		return;
	PGresult *r = nullptr, *devs = nullptr;
	mh_buf avis, dj;
	mh_buf_init(&avis, 0);
	mh_buf_init(&dj, 0);
	bool en_tx = false;
	int64_t id;
	if (mh_path_id(c, "id", &id) != 0)
		goto out;
	int m = reglage(db);
	if (m == -2) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	if (m != 1) {
		mh_api_error(c, MH_E_CONFLICT, nullptr,
			     "retrait des messages éteint : à allumer dans Système › Serveur › Conservation (administrateur)",
			     0);
		goto out;
	}
	char ids[32], uid[32];
	mh_i64s(id, ids);
	mh_i64s(u.id, uid);
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	en_tx = true;
	/* Le retrait se réserve d'abord : deux retraits du même message n'envoient rien deux fois. */
	const char *v[2] = {ids, uid};
	static const unsigned t[2] = {MH_OID_INT8, MH_OID_INT8};
	r = mh_qt(db,
		  "UPDATE rover_messages SET withdrawn_at = now(), withdrawn_by = $2, withdrawn_to = 0"
		  " WHERE id = $1 AND withdrawn_at IS NULL RETURNING message, scope",
		  2, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		goto out;
	}
	if (PQntuples(r) != 1) {
		PQclear(r);
		mh_db_rollback(db);
		en_tx = false;
		r = mh_qt(db, "SELECT 1 FROM rover_messages WHERE id = $1", 1, v, nullptr, t);
		if (!mh_db_ok(r))
			mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		else if (PQntuples(r) == 0)
			mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		else
			mh_api_error(c, MH_E_CONFLICT, nullptr, "message déjà retiré", 0);
		goto out;
	}
	const char *msg = PQgetvalue(r, 0, 0);
	mh_rmsg_avis(msg, strlen(msg), &avis);
	json_t *data = json_pack("{s:s, s:b}", "scope", PQgetvalue(r, 0, 1), "withdrawn", 1);
	bool dok = data && mh_json_dump(data, &dj) == 0 && !mh_buf_failed(&dj);
	json_decref(data);
	if (!dok || mh_buf_failed(&avis)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto out;
	}
	mh_buf_puts(&avis, "");
	/* Appareils non révoqués dont c'est encore le dernier message de l'opérateur. */
	devs = mh_qt(db,
		     "SELECT t.device_id FROM rover_message_targets t JOIN rover_devices d ON d.id = t.device_id AND d.revoked_at IS NULL"
		     " WHERE t.message_id = $1 AND NOT EXISTS (SELECT 1 FROM rover_events e WHERE e.device_id = t.device_id"
		     " AND e.type = 'operator_message' AND e.seq > t.seq) ORDER BY 1",
		     1, v, nullptr, t);
	if (!mh_db_ok(devs)) {
		mh_db_error(c, devs);
		goto out;
	}
	/* Nombre de destinataires notés (même ceux qui ne sont plus concernés). */
	PGresult *k = mh_qt(db, "SELECT count(*) FROM rover_message_targets WHERE message_id = $1", 1, v, nullptr, t);
	bool kok = mh_db_ok(k) && PQntuples(k) == 1;
	int64_t cibles = kok ? mh_db_i64(k, 0, 0) : 0;
	PQclear(k);
	int n = PQntuples(devs);
	char det[128];
	snprintf(det, sizeof det, "{\"targets\": %" PRId64 ", \"to_notify\": %d}", cibles, n);
	if (!kok || !journal(db, &u, "rover_message_withdrawn", ids, det) || mh_db_commit(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	en_tx = false;
	/* Retrait acquis et journalisé : on prévient les appareils (chaque événement a sa transaction). */
	int envoyes = 0;
	for (int i = 0; i < n; i++) {
		if (mh_rover_emit(db, PQgetvalue(devs, i, 0), "operator_message", "info", nullptr, nullptr, dj.data,
				  avis.data) != 0) {
			mh_warn("retrait d'un message aux rovers : événement non écrit pour un appareil");
			continue;
		}
		envoyes++;
	}
	char es[32];
	mh_i64s(envoyes, es);
	const char *v3[2] = {ids, es};
	static const unsigned t3[2] = {MH_OID_INT8, MH_OID_INT4};
	PGresult *w = mh_qt(db, "UPDATE rover_messages SET withdrawn_to = $2 WHERE id = $1", 2, v3, nullptr, t3);
	if (!mh_db_ok(w))
		mh_warn("retrait d'un message aux rovers : nombre d'appareils prévenus non enregistré");
	PQclear(w);
	mh_info("message aux rovers retiré (%d appareils prévenus sur %" PRId64 ")", envoyes, cibles);
	json_t *o = json_pack("{s:I, s:I, s:i}", "id", (json_int_t)id, "targets", (json_int_t)cibles, "withdrawn_to", envoyes);
	if (o)
		mh_resp_json(c, 200, o);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
out:
	if (en_tx)
		mh_db_rollback(db);
	PQclear(r);
	PQclear(devs);
	mh_buf_free(&avis);
	mh_buf_free(&dj);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}
