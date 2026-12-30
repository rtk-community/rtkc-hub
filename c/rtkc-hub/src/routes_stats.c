/*
 * Étape 2 (suite) : statistiques et exploitation (api/ops.rs : rovers_map, stats_network,
 * stats_base, stats_export, alerts, ack_alert, stats_rtcm ; api/core.rs : metrics).
 */
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "age_corrections.h"
#include "ai_contexte.h"
#include "castercfg.h"
#include "noms_montages.h"
#include "json.h"
#include "log.h"
#include "messages_hub.h"
#include "outils_routes.h"
#include "query.h"
#include "routes_bases.h"
#include "score_base.h"
#include "sql_agent.h"
#include "sql_rust.h"

#include "transform.h"

#include "mh_common.h"

/* GET /api/v1/rovers/map */
void mh_h_ops_rovers_map(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_staff(c, &u)) {
		/* Score d'une base muette : null, avec son état (score_base.h, propre au hub C). */
		json_t *v = mh_json_cell(c, mh_q(db, SQL_ROVERS_MAP, 0, nullptr, nullptr));
		if (v)
			mh_score_repondre(c, db, v, MH_SCORE_CARTE, nullptr);
	}
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* Query<HoursQuery> : hours, days (Option<i64>). */
static int hours_query(mh_ctx *c, mh_qfield q[2])
{
	q[0] = (mh_qfield){.name = "hours", .type = MH_Q_I64};
	q[1] = (mh_qfield){.name = "days", .type = MH_Q_I64};
	int rc = mh_query(c, q, 2);
	mh_qfields_free(q, 2);
	return rc;
}

static int64_t clampi(int64_t v, int64_t lo, int64_t hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

/* Requête de stats_network (api/ops.rs, SQL_STATS_NETWORK), récrite pour le hub C sur les cumuls du
 * trafic (migration 0186, tenus par la base) : même résultat, au bit près, sans relire chaque ligne
 * de traffic (une par minute et par point de montage).
 *   - traffic : sommes par minute (traffic_minutes), regroupées par heure comme avant ;
 *   - top_mountpoints : heures UTC entières de la fenêtre dans traffic_heures, et l'heure entamée au
 *     début de la fenêtre relue dans traffic (minutes après le début, avant l'heure entière suivante).
 * Les sessions sont lues comme dans le Rust. Deux points de montage à égalité d'octets envoyés gardent
 * un ordre non garanti, dans le Rust comme ici (ORDER BY sum(tx_bytes) seul) : l'ordre de deux ex
 * æquo peut différer entre les deux hubs. */
#define TRAFIC_DEBUT "now() - make_interval(hours => $1)"
#define TRAFIC_HEURE_PLEINE "date_trunc('hour', " TRAFIC_DEBUT ", 'UTC') + interval '1 hour'"
#define SQL_STATS_NETWORK_CUMULS                                                                                      \
	"SELECT json_build_object(\n"                                                                                 \
	"           'hours', $1,\n"                                                                                   \
	"           'traffic', COALESCE((SELECT json_agg(t ORDER BY t.hour) FROM (\n"                                 \
	"               SELECT date_trunc('hour', minute) AS hour, sum(rx_bytes) AS rx_bytes, sum(tx_bytes) AS tx_bytes\n" \
	"                 FROM traffic_minutes WHERE minute > " TRAFIC_DEBUT " GROUP BY 1) t), '[]'::json),\n"         \
	"           'sessions', COALESCE((SELECT json_agg(s ORDER BY s.hour) FROM (\n"                                \
	"               SELECT date_trunc('hour', started_at) AS hour, count(*) FILTER (WHERE kind = 'client') AS clients,\n" \
	"                      count(DISTINCT ip) FILTER (WHERE kind = 'client') AS distinct_ips\n"                   \
	"                 FROM sessions WHERE started_at > now() - make_interval(hours => $1) GROUP BY 1) s), '[]'::json),\n" \
	"           'top_mountpoints', COALESCE((SELECT json_agg(m) FROM (\n"                                         \
	"               SELECT mountpoint, sum(tx_bytes) AS tx_bytes, max(clients_max) AS clients_max\n"              \
	"                 FROM (SELECT mountpoint, tx_bytes, clients_max FROM traffic_heures\n"                       \
	"                        WHERE heure >= " TRAFIC_HEURE_PLEINE "\n"                                             \
	"                       UNION ALL\n"                                                                          \
	"                       SELECT mountpoint, tx_bytes, clients_max FROM traffic\n"                              \
	"                        WHERE minute > " TRAFIC_DEBUT " AND minute < " TRAFIC_HEURE_PLEINE ") f\n"           \
	"                GROUP BY mountpoint ORDER BY sum(tx_bytes) DESC LIMIT 20) m), '[]'::json))"

/* GET /api/v1/stats/network?hours */
void mh_h_ops_stats_network(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_qfield q[2];
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (hours_query(c, q) == 0 && mh_staff(c, &u)) {
		char h[32];
		mh_i64s(clampi(q[0].present ? q[0].i : 24, 1, 24 * 90), h);
		const char *v[1] = {h};
		static const unsigned t[1] = {MH_OID_INT4};
		mh_json_reply(c, mh_qt(db, SQL_STATS_NETWORK_CUMULS, 1, v, nullptr, t));
	}
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* Propriétaire : la base doit être la sienne (owner.flatten() != Some(u.id) → 403). */
static int owner_of(mh_ctx *c, mh_db *db, const mh_user *u, const char *mp, size_t mpl)
{
	if (mh_nul_500(c, mp, mpl))
		return -1;
	const char *v[1] = {mp};
	static const unsigned t[1] = {MH_OID_TEXT};
	PGresult *r = mh_qt(db, SQL_STATS_BASE_OWNER, 1, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		return -1;
	}
	bool mine = PQntuples(r) > 0 && !PQgetisnull(r, 0, 0) && mh_db_i64(r, 0, 0) == u->id;
	PQclear(r);
	if (mine)
		return 0;
	mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
	return -1;
}

/* GET /api/v1/stats/bases/{mp}?days */
void mh_h_ops_stats_base(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_qfield q[2];
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t mpl;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp || hours_query(c, q) != 0)
		goto done;
	if (u.role == MH_ROLE_OWNER && owner_of(c, db, &u, mp, mpl) != 0)
		goto done;
	if (mh_nul_500(c, mp, mpl))
		goto done;
	char d[32];
	mh_i64s(clampi(q[1].present ? q[1].i : 30, 1, 365), d);
	const char *v[2] = {mp, d};
	static const unsigned t[2] = {MH_OID_TEXT, MH_OID_INT4};
	json_t *doc = mh_json_cell(c, mh_qt(db, SQL_STATS_BASE, 2, v, nullptr, t));
	/* Hub C seul : âge des corrections vu par les rovers, si le réglage est allumé (éteint par
	 * défaut : réponse du Rust). */
	if (doc && mh_agec_completer_base(db, mp, d, doc) != 0) {
		json_decref(doc);
		doc = nullptr;
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
	}
	if (doc)
		mh_resp_json(c, 200, doc);
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/stats/export.csv?days */
void mh_h_ops_stats_export(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_qfield q[2];
	mh_buf csv;
	mh_buf_init(&csv, 0);
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (hours_query(c, q) != 0 || !mh_staff(c, &u))
		goto done;
	char d[32];
	mh_i64s(clampi(q[1].present ? q[1].i : 30, 1, 365), d);
	const char *v[1] = {d};
	static const unsigned t[1] = {MH_OID_INT4};
	PGresult *r = mh_qt(db, SQL_STATS_EXPORT, 1, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	mh_buf_puts(&csv, "jour,mountpoint,octets_recus,octets_envoyes,clients_max\n");
	for (int i = 0; i < PQntuples(r); i++) {
		bool nul = false;
		for (int k = 0; k < 5; k++)
			nul |= PQgetisnull(r, i, k);
		const char *jour = PQgetvalue(r, i, 0);
		if (nul || strlen(jour) < 10) { /* sqlx : NULL non décodable */
			PQclear(r);
			mh_api_error(c, MH_E_INTERNAL, nullptr, "valeur NULL", 0);
			goto done;
		}
		mh_buf_put(&csv, jour, 10); /* %Y-%m-%d (UTC) */
		mh_buf_putc(&csv, ',');
		for (const char *m = PQgetvalue(r, i, 1); *m; m++)
			mh_buf_putc(&csv, *m == ',' ? ' ' : *m);
		mh_buf_putf(&csv, ",%s,%s,%s\n", PQgetvalue(r, i, 2), PQgetvalue(r, i, 3), PQgetvalue(r, i, 4));
	}
	PQclear(r);
	if (mh_buf_failed(&csv)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	mh_resp_text(c, 200, "text/csv; charset=utf-8", csv.data, csv.len);
	mh_resp_header(&c->resp, "content-disposition", "attachment; filename=\"trafic.csv\"");
done:
	mh_user_free(&u);
out:
	mh_buf_free(&csv);
	mh_db_release(c->app->db, db);
}

/* Liste en texte[] de PostgreSQL. */
static void en_tableau(const char *const *l, mh_buf *b)
{
	const char *sep = "{";
	for (; *l; l++, sep = ",")
		mh_buf_putf(b, "%s\"%s\"", sep, *l); /* mots du hub : ni guillemet ni barre oblique inverse */
	mh_buf_puts(b, "}");
}

/* Alertes d'un compte IA ; `v` : open, mountpoint, limite. Celles qu'il ne lit pas sont écartées avant la limite. */
static json_t *alertes_ia(mh_ctx *c, mh_db *db, const char *const v[3])
{
	mh_buf cles, sources;
	mh_buf_init(&cles, 0);
	mh_buf_init(&sources, 0);
	en_tableau(MH_AI_ALERTES_CLES, &cles);
	en_tableau(MH_AI_ALERTES_SOURCES, &sources);
	json_t *liste = nullptr;
	if (mh_buf_failed(&cles) || mh_buf_failed(&sources)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
	} else {
		const char *p[5] = {v[0], v[1], v[2], cles.data, sources.data};
		static const unsigned t[5] = {MH_OID_BOOL, MH_OID_TEXT, MH_OID_INT8, MH_OID_TEXT_ARRAY, MH_OID_TEXT_ARRAY};
		liste = mh_json_cell(c, mh_qt(db, SQL_IA_ALERTES, 5, p, nullptr, t));
	}
	mh_buf_free(&cles);
	mh_buf_free(&sources);
	return liste;
}

/* GET /api/v1/alerts?open&mountpoint&limit */
void mh_h_ops_alerts(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	/* codes : PROPRE AU HUB C (le Rust l'ignore) ; voir mh_msg_codes_demandes. */
	mh_qfield q[4] = {{.name = "open", .type = MH_Q_BOOL},
			  {.name = "mountpoint", .type = MH_Q_STR},
			  {.name = "limit", .type = MH_Q_I64},
			  {.name = "codes", .type = MH_Q_STR}};
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_query(c, q, 4) != 0 || (q[1].present && mh_nul_500(c, q[1].s, q[1].len)))
		goto done;
	char lim[32], owner[32];
	mh_i64s(clampi(q[2].present ? q[2].i : 200, 1, 2000), lim);
	mh_i64s(u.id, owner);
	const char *v[4] = {q[0].present ? (q[0].b ? "t" : "f") : nullptr, q[1].present ? q[1].s : nullptr, lim,
			    u.role == MH_ROLE_OWNER ? owner : nullptr};
	static const unsigned t[4] = {MH_OID_BOOL, MH_OID_TEXT, MH_OID_INT8, MH_OID_INT8};
	json_t *liste = u.agent ? alertes_ia(c, db, v) : mh_json_cell(c, mh_qt(db, SQL_ALERTS, 4, v, nullptr, t));
	if (liste) {
		if (mh_msg_codes_demandes(q[3].present, q[3].s, q[3].len))
			mh_msg_annoter(liste, "message", "msg_code", "params");
		mh_resp_json(c, 200, liste);
	}
done:
	mh_qfields_free(q, 4);
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* POST /api/v1/alerts/{id}/ack */
void mh_h_ops_ack_alert(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	int64_t id;
	if (mh_path_id(c, "id", &id) != 0 || !mh_require(c, &u, MH_ROLE_OPERATOR) ||
	    mh_nul_500(c, u.name, u.name_len))
		goto done;
	char ids[32];
	mh_i64s(id, ids);
	/* Les anciens clients n'envoient rien. La condition dans UPDATE est réévaluée
	 * par PostgreSQL si le niveau change pendant l'attente du verrou. */
	mh_field f = {.name = "niveau", .type = MH_T_OPT_STR, .dflt = true};
	if (c->body_len && mh_body(c, "Ack", &f, 1) != 0) {
		mh_fields_free(&f, 1);
		goto done;
	}
	const char *niveau = f.s;
	if (niveau && (strlen(niveau) != f.len || (strcmp(niveau, "info") && strcmp(niveau, "warning") && strcmp(niveau, "critical")))) {
		mh_fields_free(&f, 1);
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "niveau inconnu", 0);
		goto done;
	}
	const char *v[3] = {ids, u.name, niveau};
	static const unsigned t[3] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT};
	PGresult *r = niveau
		? mh_qt(db, SQL_ACK_ALERT " AND (level = 'info' OR level = $3 OR ($3 = 'critical' AND level = 'warning'))",
			3, v, nullptr, t)
		: mh_qt(db, SQL_ACK_ALERT, 2, v, nullptr, t);
	bool controle = niveau != nullptr;
	mh_fields_free(&f, 1);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	long n = strtol(PQcmdTuples(r), nullptr, 10);
	PQclear(r);
	if (n == 0) {
		r = controle ? mh_qt(db, "SELECT acked_at IS NULL FROM alerts WHERE id = $1", 1, v, nullptr, t)
			     : mh_qt(db, SQL_ACK_ALERT_EXISTS, 1, v, nullptr, t);
		if (!mh_db_ok(r)) {
			mh_db_error(c, r);
			PQclear(r);
			goto done;
		}
		bool exists = PQntuples(r) > 0;
		bool aggravee = controle && exists && mh_db_bool(r, 0, 0);
		PQclear(r);
		if (aggravee) {
			mh_api_error(c, MH_E_CONFLICT, "alert_changed", "alerte aggravée, relisez-la", 0);
			goto done;
		}
		if (!exists) {
			mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
			goto done;
		}
	}
	mh_resp_json(c, 200, json_pack("{s:b}", "ok", n == 1));
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ metrics */

static bool probe_name_ok(const char *s)
{
	size_t n = strlen(s);
	if (n == 0 || n > 40)
		return false;
	for (size_t i = 0; i < n; i++) {
		char ch = s[i];
		if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' ||
		      ch == '-'))
			return false;
	}
	return true;
}

/* Requête de métriques : lignes, ou nullptr et l'erreur écrite. */
static PGresult *metrique(mh_ctx *c, PGresult *r)
{
	if (mh_db_ok(r))
		return r;
	mh_db_error(c, r);
	PQclear(r);
	return nullptr;
}

/* GET /metrics */
void mh_h_core_metrics(mh_ctx *c)
{
	/* Propre au hub C : jamais à internet par le port des Stations (HUB_TLS_ADMIN=vpn). */
	if (!mh_guard_tls_admin(c))
		return;
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_buf o;
	mh_buf_init(&o, 0);
	PGresult *r;
	mh_buf_puts(&o, "# TYPE rtkc_hub_up gauge\nrtkc_hub_up 1\n");
	if (!(r = metrique(c, mh_q(db, SQL_METRICS_BASES, 0,
				   nullptr, nullptr))))
		goto out;
	mh_buf_puts(&o, "# TYPE rtkc_hub_bases gauge\n");
	for (int i = 0; i < PQntuples(r); i++)
		mh_buf_putf(&o, "rtkc_hub_bases{origin=\"%s\",state=\"%s\"} %s\n", PQgetvalue(r, i, 0),
			    PQgetvalue(r, i, 1), PQgetvalue(r, i, 2));
	PQclear(r);
	if (!(r = metrique(c, mh_q(db, SQL_METRICS_SESSIONS, 0,
				   nullptr, nullptr))))
		goto out;
	mh_buf_puts(&o, "# TYPE rtkc_hub_sessions gauge\n");
	for (int i = 0; i < PQntuples(r); i++)
		mh_buf_putf(&o, "rtkc_hub_sessions{type=\"%s\"} %s\n", PQgetvalue(r, i, 0), PQgetvalue(r, i, 1));
	PQclear(r);
	if (!(r = metrique(c, mh_q(db, SQL_METRICS_ALERTS, 0,
				   nullptr, nullptr))))
		goto out;
	mh_buf_puts(&o, "# TYPE rtkc_hub_alerts_open gauge\n");
	for (int i = 0; i < PQntuples(r); i++)
		mh_buf_putf(&o, "rtkc_hub_alerts_open{level=\"%s\"} %s\n", PQgetvalue(r, i, 0), PQgetvalue(r, i, 1));
	PQclear(r);
	if (!(r = metrique(c, mh_q(db, SQL_METRICS_SCORES,
				   0, nullptr, nullptr))))
		goto out;
	mh_buf_puts(&o, "# TYPE rtkc_hub_base_health_score gauge\n");
	for (int i = 0; i < PQntuples(r); i++) {
		const char *m = PQgetvalue(r, i, 0);
		if (mh_valid_mountpoint(m, strlen(m)))
			mh_buf_putf(&o, "rtkc_hub_base_health_score{mountpoint=\"%s\"} %s\n", m, PQgetvalue(r, i, 1));
	}
	PQclear(r);
	if (!(r = metrique(c, mh_q(db, SQL_METRICS_ROVERS,
				   0, nullptr, nullptr))))
		goto out;
	mh_buf_puts(&o, "# TYPE rtkc_hub_rovers gauge\n");
	for (int i = 0; i < PQntuples(r); i++)
		mh_buf_putf(&o, "rtkc_hub_rovers{class=\"%s\",fix=\"%s\"} %s\n", PQgetvalue(r, i, 0),
			    PQgetvalue(r, i, 1), PQgetvalue(r, i, 2));
	PQclear(r);
	if (!(r = metrique(c, mh_q(db, SQL_METRICS_FLAGS,
				   0, nullptr, nullptr))))
		goto out;
	mh_buf_puts(&o, "# TYPE rtkc_hub_rover_flags_open gauge\n");
	for (int i = 0; i < PQntuples(r); i++)
		mh_buf_putf(&o, "rtkc_hub_rover_flags_open{code=\"%s\",level=\"%s\"} %s\n", PQgetvalue(r, i, 0),
			    PQgetvalue(r, i, 1), PQgetvalue(r, i, 2));
	PQclear(r);
	/* service_probe_api::metrics */
	if (!(r = metrique(c, mh_q(db, SQL_METRICS_PROBES,
				   0, nullptr, nullptr))))
		goto out;
	int n = PQntuples(r);
	bool *keep = calloc((size_t)n + 1, sizeof *keep);
	if (!keep) {
		PQclear(r);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto out;
	}
	for (int i = 0; i < n; i++) {
		const char *m = PQgetvalue(r, i, 1);
		keep[i] = probe_name_ok(PQgetvalue(r, i, 0)) && mh_valid_mountpoint(m, strlen(m));
	}
	mh_buf_puts(&o, "# HELP rtkc_hub_service_probe_state Service rendu aux rovers, vu par un rover de contrôle : 0 ok, 1 dégradé, 2 en panne.\n");
	mh_buf_puts(&o, "# TYPE rtkc_hub_service_probe_state gauge\n");
	static const char *const noms[4] = {nullptr, "rtkc_hub_service_probe_connect_ms",
					    "rtkc_hub_service_probe_first_frame_ms",
					    "rtkc_hub_service_probe_correction_age_ms"};
	for (int s = 0; s < 4; s++) {
		if (s > 0)
			mh_buf_putf(&o, "# TYPE %s gauge\n", noms[s]);
		for (int i = 0; i < n; i++) {
			if (!keep[i] || (s > 0 && PQgetisnull(r, i, 3 + s)))
				continue;
			bool pub = !PQgetisnull(r, i, 3) && !strcmp(PQgetvalue(r, i, 3), "t");
			mh_buf_putf(&o, "%s{probe=\"%s\",mountpoint=\"%s\",path=\"%s\"} ",
				    s == 0 ? "rtkc_hub_service_probe_state" : noms[s], PQgetvalue(r, i, 0),
				    PQgetvalue(r, i, 1), pub ? "public" : "internal");
			if (s == 0) {
				const char *st = PQgetvalue(r, i, 2);
				mh_buf_puts(&o, !strcmp(st, "ok") ? "0" : !strcmp(st, "degraded") ? "1" : "2");
			} else if (s < 3) {
				mh_buf_puts(&o, PQgetvalue(r, i, 3 + s)); /* i32 → f64 : même écriture */
			} else {
				mh_f64_display(round(strtod(PQgetvalue(r, i, 6), nullptr)), &o);
			}
			mh_buf_putc(&o, '\n');
		}
	}
	free(keep);
	PQclear(r);
	if (mh_buf_failed(&o)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto out;
	}
	mh_resp_text(c, 200, "text/plain; version=0.0.4", o.data ? o.data : "", o.len);
out:
	mh_buf_free(&o);
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ stats_rtcm */

/* serde_json Value : as_u64 (entier positif), as_f64 (tout nombre). */
static bool as_u64(const json_t *v, uint64_t *out)
{
	if (!json_is_integer(v) || json_integer_value(v) < 0)
		return false;
	*out = (uint64_t)json_integer_value(v);
	return true;
}

static bool as_f64(const json_t *v, double *out)
{
	if (!json_is_number(v))
		return false;
	*out = json_number_value(v);
	return true;
}

static int cmp_str(const void *a, const void *b)
{
	return strcmp(*(const char *const *)a, *(const char *const *)b);
}

/* Clés d'un objet dans l'ordre de serde_json::Map (BTreeMap : ordre des octets) ; tableau alloué
 * (pointe dans l'objet), nullptr si vide ou mémoire. */
static const char **cles_triees(json_t *o, size_t *n)
{
	*n = json_object_size(o);
	if (*n == 0)
		return nullptr;
	const char **k = malloc(*n * sizeof *k);
	if (!k) {
		*n = 0;
		return nullptr;
	}
	size_t i = 0;
	const char *key;
	json_t *val;
	json_object_foreach(o, key, val) k[i++] = key;
	qsort(k, *n, sizeof *k, cmp_str);
	return k;
}

static void compter(json_t *m, const char *k, uint32_t inc)
{
	json_t *v = json_object_get(m, k);
	json_int_t n = v ? json_integer_value(v) : 0;
	json_object_set_new(m, k, json_integer(n + inc));
}

static int cmp_u32(const void *a, const void *b)
{
	uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
	return x < y ? -1 : x > y;
}

typedef struct {
	const char *p;
	json_int_t n;
} motif;

/* sort_by_key(Reverse(n)) stable sur l'ordre des clés : n décroissant, puis clé. */
static int cmp_motif(const void *a, const void *b)
{
	const motif *x = a, *y = b;
	if (x->n != y->n)
		return x->n > y->n ? -1 : 1;
	return strcmp(x->p, y->p);
}

/* GET /api/v1/stats/rtcm */
void mh_h_ops_stats_rtcm(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	PGresult *r = nullptr;
	json_t *cnr_el = json_object(), *spb = json_object(), *signals = json_object(), *patterns = json_object(),
	       *types = json_object(), *cadence = json_object(), *out = nullptr;
	if (mh_auth_user(c, db, &u) != 0)
		goto fin;
	if (!mh_staff(c, &u))
		goto done;
	r = mh_q(db, SQL_STATS_RTCM, 0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		goto done;
	}
	uint64_t slips_total = 0, cells_total = 0;
	int nrows = PQntuples(r);
	for (int i = 0; i < nrows; i++) {
		json_t *sats = mh_json_parse_serde(PQgetvalue(r, i, 1), (size_t)PQgetlength(r, i, 1));
		json_t *suite = mh_json_parse_serde(PQgetvalue(r, i, 2), (size_t)PQgetlength(r, i, 2));
		json_t *per_sys = json_object(), *base_sigs = json_object();
		if (!sats || !suite || !per_sys || !base_sigs) {
			json_decref(sats);
			json_decref(suite);
			json_decref(per_sys);
			json_decref(base_sigs);
			mh_api_error(c, MH_E_INTERNAL, nullptr, "instantané illisible", 0);
			goto done;
		}
		size_t si;
		json_t *sat;
		json_array_foreach(sats, si, sat) {
			json_t *sv = json_is_object(sat) ? json_object_get(sat, "sys") : nullptr;
			const char *sys = json_is_string(sv) ? json_string_value(sv) : "?";
			compter(per_sys, sys, 1);
			uint64_t sl;
			if (as_u64(json_is_object(sat) ? json_object_get(sat, "slips") : nullptr, &sl))
				slips_total += sl;
			json_t *cnr = json_is_object(sat) ? json_object_get(sat, "cnr") : nullptr;
			if (!json_is_object(cnr))
				continue;
			size_t nk;
			const char **k = cles_triees(cnr, &nk);
			for (size_t j = 0; j < nk; j++) {
				mh_buf sg;
				mh_buf_init(&sg, 0);
				mh_buf_putf(&sg, "%s:%s", sys, k[j]);
				if (!mh_buf_failed(&sg))
					json_object_set_new(base_sigs, sg.data, json_true());
				mh_buf_free(&sg);
				cells_total++;
				double el, cv;
				if (j == 0 && as_f64(json_object_get(sat, "el"), &el) &&
				    as_f64(json_object_get(cnr, k[j]), &cv) && el >= 0.0) {
					double fb = floor(el / 10.0);
					size_t bin = fb >= 8.0 ? 8 : (size_t)fb;
					json_t *e = json_object_get(cnr_el, sys);
					if (!e) {
						e = json_array();
						for (int b = 0; b < 18; b++)
							json_array_append_new(e, b % 2 ? json_integer(0) : json_real(0.0));
						json_object_set_new(cnr_el, sys, e);
					}
					json_t *sum = json_array_get(e, 2 * bin), *cnt = json_array_get(e, 2 * bin + 1);
					json_real_set(sum, json_real_value(sum) + cv);
					json_integer_set(cnt, json_integer_value(cnt) + 1);
				}
			}
			free(k);
		}
		const char *key;
		json_t *val;
		json_object_foreach(per_sys, key, val) {
			json_t *l = json_object_get(spb, key);
			if (!l) {
				l = json_array();
				json_object_set_new(spb, key, l);
			}
			json_array_append_new(l, json_integer(json_integer_value(val)));
		}
		json_object_foreach(base_sigs, key, val) compter(signals, key, 1);
		json_t *pv = json_is_object(suite) ? json_object_get(suite, "pattern") : nullptr;
		if (json_is_string(pv) && json_string_length(pv) > 0)
			compter(patterns, json_string_value(pv), 1);
		double cad;
		if (as_f64(json_is_object(suite) ? json_object_get(suite, "cadence_s") : nullptr, &cad))
			compter(cadence, cad < 0.75 ? "0.5 s" : cad < 1.5 ? "1 s" : cad < 3.0 ? "2 s" : cad < 7.0 ? "5 s" : "10 s +", 1);
		json_t *ty = json_is_object(suite) ? json_object_get(suite, "types") : nullptr;
		if (json_is_object(ty))
			json_object_foreach(ty, key, val) compter(types, key, 1);
		json_decref(per_sys);
		json_decref(base_sigs);
		json_decref(sats);
		json_decref(suite);
	}
	/* cnr_by_elevation */
	json_t *cbe = json_object();
	const char *key;
	json_t *val;
	json_object_foreach(cnr_el, key, val) {
		json_t *l = json_array();
		for (size_t b = 0; b < 9; b++) {
			double s = json_real_value(json_array_get(val, 2 * b));
			json_int_t n = json_integer_value(json_array_get(val, 2 * b + 1));
			json_array_append_new(l, n > 0 ? json_real(round(s / (double)n * 10.0) / 10.0) : json_null());
		}
		json_object_set_new(cbe, key, l);
	}
	/* sats_per_base */
	json_t *sst = json_object();
	json_object_foreach(spb, key, val) {
		size_t n = json_array_size(val);
		uint32_t *v = calloc(n, sizeof *v);
		if (!v)
			continue;
		uint32_t sum = 0;
		for (size_t j = 0; j < n; j++) {
			v[j] = (uint32_t)json_integer_value(json_array_get(val, j));
			sum += v[j];
		}
		qsort(v, n, sizeof *v, cmp_u32);
		json_object_set_new(sst, key,
				    json_pack("{s:I,s:f,s:I,s:I,s:I}", "bases", (json_int_t)n, "mean",
					      (double)sum / (double)n, "min", (json_int_t)v[0], "median",
					      (json_int_t)v[n / 2], "max", (json_int_t)v[n - 1]));
		free(v);
	}
	/* patterns : 12 premiers */
	size_t np = json_object_size(patterns), ip = 0;
	motif *pm = calloc(np + 1, sizeof *pm);
	json_t *pl = json_array();
	if (pm) {
		json_object_foreach(patterns, key, val) pm[ip++] = (motif){key, json_integer_value(val)};
		qsort(pm, np, sizeof *pm, cmp_motif);
		for (size_t j = 0; j < np && j < 12; j++)
			json_array_append_new(pl, json_pack("{s:s,s:I}", "pattern", pm[j].p, "bases", pm[j].n));
		free(pm);
	}
	out = json_pack("{s:I,s:o,s:[sssssssss],s:o,s:O,s:o,s:O,s:O,s:f}", "bases", (json_int_t)nrows,
			"cnr_by_elevation", cbe, "elevation_bins", "0-10", "10-20", "20-30", "30-40", "40-50", "50-60",
			"60-70", "70-80", "80-90", "sats_per_base", sst, "signals", signals, "patterns", pl,
			"cadence", cadence, "types", types, "slips_per_1000_cells",
			cells_total > 0 ? (double)slips_total * 1000.0 / (double)cells_total : 0.0);
	if (!out) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	mh_resp_json(c, 200, out);
done:
	mh_user_free(&u);
fin:
	PQclear(r);
	json_decref(cnr_el);
	json_decref(spb);
	json_decref(signals);
	json_decref(patterns);
	json_decref(types);
	json_decref(cadence);
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ relais (transforms) */

/* GET /api/v1/transforms */
void mh_h_ops_list_transforms(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) == 0) {
		if (mh_staff(c, &u))
			mh_json_reply(c, mh_q(db, SQL_TRANSFORMS_LIST, 0, nullptr, nullptr));
		mh_user_free(&u);
	}
	mh_db_release(c->app->db, db);
}

static void appliquer_relais(mh_ctx *c, mh_db *db, json_t *reponse)
{
	char err[512] = "";
	if (mh_caster_sync(db, &c->app->cfg, err, sizeof err) < 0) {
		mh_warn("configuration du caster après changement d'un relais : %s", err);
		json_object_set_new(reponse, "warning", json_string("Modification enregistrée, configuration du caster non appliquée."));
	}
	mh_resp_json(c, 200, reponse);
}

/* DELETE /api/v1/transforms/{id} */
void mh_h_ops_delete_transform(mh_ctx *c)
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
	char ids[32];
	mh_i64s(id, ids);
	const char *v[1] = {ids};
	static const unsigned t[1] = {MH_OID_INT8};
	PGresult *r = mh_qt(db, SQL_TRANSFORM_DELETE, 1, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	long n = strtol(PQcmdTuples(r), nullptr, 10);
	PQclear(r);
	if (n == 0) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	appliquer_relais(c, db, json_pack("{s:b}", "ok", true));
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* Règles du relais (transform::Rules) : lecture, validation et écriture dans src/transform.c. */

/* POST /api/v1/transforms {name, source_mount, target_mount, rules, enabled?} */
void mh_h_ops_create_transform(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_rules_fields x;
	mh_rules_fields_init(&x);
	mh_field f[5] = {{.name = "name", .type = MH_T_STR},
			 {.name = "source_mount", .type = MH_T_STR},
			 {.name = "target_mount", .type = MH_T_STR},
			 {.name = "rules", .type = MH_T_STRUCT, .deny = true, .sub = x.ru, .nsub = MH_RU_N, .sub_name = "Rules"},
			 {.name = "enabled", .type = MH_T_OPT_BOOL}};
	mh_buf rt;
	mh_buf_init(&rt, 0);
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_body(c, "NewTransform", f, 5) != 0)
		goto done;
	if (!mh_require(c, &u, MH_ROLE_OPERATOR))
		goto fields;
	if (!mh_valid_mountpoint(f[1].s, f[1].len) || !mh_valid_mountpoint(f[2].s, f[2].len) ||
	    (f[1].len == f[2].len && !memcmp(f[1].s, f[2].s, f[1].len))) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "mountpoints source/cible invalides", 0);
		goto fields;
	}
	char vb[160];
	const char *e = mh_rules_validate(&x, vb, sizeof vb);
	if (e) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, e, 0);
		goto fields;
	}
	enum mh_nom pris = mh_nom_montage(db, &c->app->cfg, f[2].s, false, false, true);
	if (pris != MH_NOM_LIBRE) {
		if (pris == MH_NOM_ERREUR)
			mh_api_error(c, MH_E_INTERNAL, nullptr, "vérification du nom impossible", 0);
		else
			mh_api_error(c, MH_E_CONFLICT, nullptr, pris == MH_NOM_BASE ? "le mountpoint cible est déjà une base" : "ce mountpoint est déjà pris", 0);
		goto fields;
	}
	PGresult *r;
	char pw[21];
	if (mh_rules_text(&x, &rt) != 0 || mh_random_token(pw, 20) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto fields;
	}
	if (mh_nul_500(c, f[0].s, f[0].len))
		goto fields;
	const char *v[6] = {f[0].s, f[1].s, f[2].s, rt.data, f[4].present && !f[4].b ? "f" : "t", pw};
	static const unsigned t[6] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB, MH_OID_BOOL, MH_OID_TEXT};
	r = mh_qt(db, SQL_TRANSFORM_INSERT, 6, v, nullptr, t);
	mh_wipe(pw, sizeof pw);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		mh_db_error(c, r);
		PQclear(r);
		goto fields;
	}
	int64_t id = mh_db_i64(r, 0, 0);
	PQclear(r);
	appliquer_relais(c, db, json_pack("{s:I}", "id", (json_int_t)id));
fields:
	mh_fields_free(f, 5);
done:
	mh_user_free(&u);
out:
	mh_buf_free(&rt);
	mh_db_release(c->app->db, db);
}

/* PATCH /api/v1/transforms/{id} {name?, rules?, enabled?} */
void mh_h_ops_update_transform(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_rules_fields x;
	mh_rules_fields_init(&x);
	mh_field f[3] = {{.name = "name", .type = MH_T_OPT_STR},
			 {.name = "rules", .type = MH_T_OPT_STRUCT, .deny = true, .sub = x.ru, .nsub = MH_RU_N,
			  .sub_name = "Rules"},
			 {.name = "enabled", .type = MH_T_OPT_BOOL}};
	mh_buf rt;
	mh_buf_init(&rt, 0);
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	int64_t id;
	if (mh_path_id(c, "id", &id) != 0 || mh_body(c, "UpdateTransform", f, 3) != 0)
		goto done;
	if (!mh_require(c, &u, MH_ROLE_OPERATOR))
		goto fields;
	char ids[32];
	mh_i64s(id, ids);
	PGresult *r;
	if (!f[0].present && !f[1].present && !f[2].present) {
		const char *v[] = {ids};
		r = mh_q(db, "SELECT 1 FROM transform_rules WHERE id=$1", 1, v, nullptr);
		if (!mh_db_ok(r) || !PQntuples(r)) {
			if (!mh_db_ok(r))
				mh_db_error(c, r);
			else
				mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
			PQclear(r);
			goto fields;
		}
		PQclear(r);
	}
	if (f[1].present) {
		char vb[160];
		const char *e = mh_rules_validate(&x, vb, sizeof vb);
		if (e) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr, e, 0);
			goto fields;
		}
		if (mh_rules_text(&x, &rt) != 0) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
			goto fields;
		}
		const char *v[2] = {ids, rt.data};
		static const unsigned t[2] = {MH_OID_INT8, MH_OID_JSONB};
		r = mh_qt(db, SQL_TRANSFORM_SET_RULES, 2, v, nullptr, t);
		if (!mh_db_ok(r)) {
			mh_db_error(c, r);
			PQclear(r);
			goto fields;
		}
		if (!mh_relais_modifie(r)) {
			PQclear(r);
			mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
			goto fields;
		}
		PQclear(r);
	}
	if (f[0].present) {
		if (mh_nul_500(c, f[0].s, f[0].len))
			goto fields;
		const char *v[2] = {ids, f[0].s};
		static const unsigned t[2] = {MH_OID_INT8, MH_OID_TEXT};
		r = mh_qt(db, SQL_TRANSFORM_SET_NAME, 2, v, nullptr, t);
		if (!mh_db_ok(r)) {
			mh_db_error(c, r);
			PQclear(r);
			goto fields;
		}
		if (!mh_relais_modifie(r)) {
			PQclear(r);
			mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
			goto fields;
		}
		PQclear(r);
	}
	if (f[2].present) {
		const char *v[2] = {ids, f[2].b ? "t" : "f"};
		static const unsigned t[2] = {MH_OID_INT8, MH_OID_BOOL};
		r = mh_qt(db, SQL_TRANSFORM_SET_ENABLED, 2, v, nullptr, t);
		if (!mh_db_ok(r)) {
			mh_db_error(c, r);
			PQclear(r);
			goto fields;
		}
		if (!mh_relais_modifie(r)) {
			PQclear(r);
			mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
			goto fields;
		}
		PQclear(r);
	}
	appliquer_relais(c, db, json_pack("{s:b}", "ok", true));
fields:
	mh_fields_free(f, 3);
done:
	mh_user_free(&u);
out:
	mh_buf_free(&rt);
	mh_db_release(c->app->db, db);
}
