/*
 * Surveillance automatique : parties qui lisent et écrivent la base (watch::run_once, apply,
 * set_state, corrected_position), ordres firmware sans suite, purge et vie privée. Règles pures :
 * watch.c.
 */
#include <inttypes.h>
#include <math.h>
#include <stdarg.h>
#include <stdckdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "bases_absentes.h"
#include "bases_validation.h"
#include "alertes_envois_db.h"
#include "chrono.h"
#include "collecte.h"
#include "comptes.h"
#include "conservation_db.h"
#include "http.h"
#include "json.h"
#include "log.h"
#include "near.h"
#include "publiques_bilan.h"
#include "sql_point_reference.h"
#include "sql_rust.h"
#include "sql_surveillance.h"
#include "text.h"
#include "watch.h"

#include "mh_common.h"

static double unwrap0(mh_optf o)
{
	return o.some ? o.v : 0.0;
}

/* ---- outils ---- */

static void f64s(double d, char out[40])
{
	snprintf(out, 40, "%.17g", d);
}

static mh_optf optf(const PGresult *r, int row, int col)
{
	if (PQgetisnull(r, row, col))
		return (mh_optf){0};
	return (mh_optf){true, strtod(PQgetvalue(r, row, col), nullptr)};
}

static int dberr(PGresult *r, char *err, size_t el)
{
	snprintf(err, el, "%s", r ? PQresultErrorMessage(r) : "base injoignable");
	PQclear(r);
	return -1;
}

static int64_t now_secs(void)
{
	return (int64_t)time(nullptr);
}

/* Commande sans résultat : 0, ou -1 (err). Prend `r`. */
static int done(PGresult *r, char *err, size_t el)
{
	if (!mh_db_ok(r))
		return dberr(r, err, el);
	PQclear(r);
	return 0;
}

static int config(mh_db *db, mh_watch_config *c, char *err, size_t el)
{
	PGresult *r = mh_q(db,
			   "SELECT enabled, move_warn_m, move_crit_m, sustain_min, auto_degrade, auto_quarantine, auto_restore, notify_owner, auto_correct, correct_after_h FROM watch_config WHERE id = 1",
			   0, nullptr, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		if (mh_db_ok(r))
			snprintf(err, el, "no rows returned by a query that expected to return at least one row");
		else
			snprintf(err, el, "%s", PQresultErrorMessage(r));
		PQclear(r);
		return -1;
	}
	*c = (mh_watch_config){
		.enabled = mh_db_bool(r, 0, 0),
		.move_warn_m = strtod(PQgetvalue(r, 0, 1), nullptr),
		.move_crit_m = strtod(PQgetvalue(r, 0, 2), nullptr),
		.sustain_min = (int32_t)mh_db_i64(r, 0, 3),
		.auto_degrade = mh_db_bool(r, 0, 4),
		.auto_quarantine = mh_db_bool(r, 0, 5),
		.auto_restore = mh_db_bool(r, 0, 6),
		.notify_owner = mh_db_bool(r, 0, 7),
		.auto_correct = mh_db_bool(r, 0, 8),
		.correct_after_h = strtod(PQgetvalue(r, 0, 9), nullptr),
	};
	PQclear(r);
	return 0;
}

/* Clé « <préfixe><mp> » ou « <préfixe><mp>:<suite> » */
static char *keyf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static char *keyf(const char *fmt, ...)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	va_list ap;
	va_start(ap, fmt);
	mh_buf_vputf(&b, fmt, ap);
	va_end(ap);
	mh_buf_putc(&b, 0);
	if (mh_buf_failed(&b)) {
		mh_buf_free(&b);
		return nullptr;
	}
	return mh_buf_steal(&b, nullptr);
}

static void raise_k(mh_db *db, const char *key, const char *level, const char *mp, const char *msg,
		    const char *data)
{
	if (key && msg)
		(void)mh_alert_raise_data(db, key, level, "surveillance", mp, msg, data);
}

static void resolve_k(mh_db *db, const char *key)
{
	if (key)
		(void)mh_alert_resolve(db, key);
}

/* alerts::demote */
static void demote(mh_db *db, const char *key, const char *level, const char *msg)
{
	const char *rank = !strcmp(level, "critical") ? "3" : !strcmp(level, "warning") ? "2" : "1";
	const char *v[4] = {key, level, msg, rank};
	PQclear(mh_q(db, SQL_ALERT_DEMOTE, 4, v, nullptr));
}

/* watch::set_state */
static int set_state(mh_db *db, const char *mp, const char *avant, const char *state, const char *reason,
		     char *err, size_t el)
{
	if (mh_db_begin(db) != 0) {
		snprintf(err, el, "BEGIN");
		return -1;
	}
	const char *v1[1] = {reason};
	PGresult *r = mh_q(db, "SELECT set_config('hub.actor', 'watch', true), set_config('hub.reason', $1, true)", 1,
			   v1, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_rollback(db);
		return dberr(r, err, el);
	}
	PQclear(r);
	/* La règle des bases muettes ou une intervention a pu agir depuis la lecture. */
	const char *v2[3] = {mp, state, avant};
	r = mh_q(db, "UPDATE bases SET state = $2, updated_at = now() WHERE mountpoint = $1 AND state = $3", 3, v2,
		 nullptr);
	if (mh_db_ok(r) && strcmp(PQcmdTuples(r), "1") != 0) {
		PQclear(r);
		mh_db_rollback(db);
		return 1;
	}
	if (!mh_db_ok(r)) {
		mh_db_rollback(db);
		return dberr(r, err, el);
	}
	PQclear(r);
	if (mh_db_commit(db) != 0) {
		snprintf(err, el, "COMMIT");
		return -1;
	}
	char *key = keyf("base:state:%s:%s:%" PRId64, mp, state, now_secs());
	char *msg = keyf("état → %s (surveillance automatique)", state);
	if (key && msg)
		(void)mh_alert_raise_data(db, key, "info", "base", mp, msg, nullptr);
	resolve_k(db, key);
	free(key);
	free(msg);
	return 0;
}

/* watch::corrected_position : 1 et la position, 0 (aucune), -1 (err). */
static int corrected_position(mh_db *db, const char *mp, const char *source, double pos[3], int64_t *n,
			      const char **label, char *err, size_t el)
{
	const char *v[1] = {mp};
	PGresult *r;
	int64_t min;
	if (!strcmp(source, "réseau")) {
		r = mh_q(db,
			 "SELECT x, y, z, n_obs FROM base_network WHERE mountpoint = $1 AND identifiable AND verdict = 'moved'",
			 1, v, nullptr);
		*label = "réseau";
		min = 20;
	} else if (!strcmp(source, "rtk")) {
		r = mh_q(db, SQL_WATCH_CORRECTED_RTK, 1, v, nullptr);
		*label = "RTK";
		min = 30;
	} else {
		r = mh_q(db, SQL_WATCH_CORRECTED_PPP, 1, v, nullptr);
		*label = "PPP";
		min = 30;
	}
	if (!mh_db_ok(r))
		return dberr(r, err, el);
	/* Propre au hub C : une position au repère au sol n'est pas corrigée par celle de l'antenne, ni
	 * l'inverse (point_reference.h). Le verdict et l'alerte restent. */
	const char *vp[2] = {mp, source};
	PGresult *p = mh_q(db, SQL_WATCH_AUTRE_POINT, 2, vp, nullptr);
	if (!mh_db_ok(p)) {
		PQclear(r);
		return dberr(p, err, el);
	}
	bool ligne = PQntuples(p) > 0, autre_point = ligne && mh_db_bool(p, 0, 0), notes = ligne && mh_db_bool(p, 0, 1),
	     memes = ligne && mh_db_bool(p, 0, 2), ppp = !strcmp(*label, "PPP");
	PQclear(p);
	char refus[400];
	if (ligne && !autre_point && ppp && !mh_moyenne_reglages(notes, memes, refus, sizeof refus)) {
		PQclear(r);
		mh_warn("surveillance : position de %s non corrigée, %s", mp, refus);
		return 0;
	}
	if (autre_point) {
		PQclear(r);
		mh_warn("surveillance : position de %s non corrigée, la solution %s n'est pas sûrement au point de la "
			"référence (repère au sol)",
			mp, *label);
		return 0;
	}
	int found = 0;
	if (PQntuples(r) >= 1 && !PQgetisnull(r, 0, 0) && !PQgetisnull(r, 0, 1) && !PQgetisnull(r, 0, 2) &&
	    !PQgetisnull(r, 0, 3)) {
		*n = mh_db_i64(r, 0, 3);
		if (*n >= min) {
			for (int k = 0; k < 3; k++)
				pos[k] = strtod(PQgetvalue(r, 0, k), nullptr);
			found = 1;
		}
	}
	PQclear(r);
	return found;
}

/* watch::apply : 1 et le nouvel état dans *new_state (statique), 0, ou -1 (err). */
static int apply(mh_db *db, const mh_watch_config *c, const char *mp, const char *state, const char *owner_id,
		 const mh_evidence *e, mh_verdict verdict, double confidence, const char *summary0,
		 const char *common, const char **new_state, bool *sure, char *err, size_t el)
{
	int rc = -1;
	char *summary = common ? keyf("%s — %s", summary0, common) : keyf("%s", summary0);
	char *prev_verdict = nullptr, *last_action = nullptr, *prior_state = nullptr, *owner = nullptr;
	char *decl_reason = nullptr, *decl_at = nullptr;
	mh_buf ev;
	mh_buf_init(&ev, 0);
	*new_state = nullptr;
	*sure = false;
	if (!summary) {
		snprintf(err, el, "mémoire");
		goto out;
	}
	const char *vs = mh_verdict_str(verdict);
	const char *v1[1] = {mp};
	PGresult *r = mh_q(db,
			   "SELECT verdict, last_action, prior_state, extract(epoch FROM now() - since)::float8 FROM base_watch WHERE mountpoint = $1",
			   1, v1, nullptr);
	if (!mh_db_ok(r)) {
		dberr(r, err, el);
		goto out;
	}
	double verdict_age_s = 0.0;
	if (PQntuples(r) >= 1) {
		prev_verdict = strdup(PQgetvalue(r, 0, 0));
		last_action = PQgetisnull(r, 0, 1) ? nullptr : strdup(PQgetvalue(r, 0, 1));
		prior_state = PQgetisnull(r, 0, 2) ? nullptr : strdup(PQgetvalue(r, 0, 2));
		verdict_age_s = strtod(PQgetvalue(r, 0, 3), nullptr);
	}
	PQclear(r);
	/* Propre au hub C (bases_validation.h) : une base en pause jamais validée n'est ni rétablie ni
	 * corrigée par la surveillance (état d'avant de base_watch périmé, données d'avant le correctif). */
	bool validee = true;
	if (last_action && mh_bases_en_pause(state)) {
		r = mh_q(db, SQL_BASES_AVANT_PAUSE, 1, v1, nullptr);
		if (!mh_db_ok(r)) {
			dberr(r, err, el);
			goto out;
		}
		validee = mh_bases_validee(state, PQntuples(r) == 1 && !PQgetisnull(r, 0, 0) ? PQgetvalue(r, 0, 0) : nullptr);
		PQclear(r);
	}
	const char *pv = prev_verdict ? prev_verdict : "unknown";
	mh_evidence_json(e, &ev);
	mh_buf_putc(&ev, 0);
	char conf[40];
	f64s(confidence, conf);
	if (mh_buf_failed(&ev)) {
		snprintf(err, el, "mémoire");
		goto out;
	}
	{
		/* Propre au hub C : un flux régulier est « ok » sans aucune position. Quand des positions l'appuient,
		 * `since` part des premières (ou de la reprise du suivi) : NEAR y compte son heure (near_poller.c). */
		bool appuye = verdict == MH_V_OK && e->ppp_n >= MH_NEAR_SOLUTIONS_MIN;
		const char *v[6] = {mp, vs, conf, summary, ev.data, appuye ? "t" : "f"};
		static const unsigned T[6] = {0, 0, 701, 0, 0, 16};
		if (done(mh_qt(db,
			       "INSERT INTO base_watch AS w (mountpoint, verdict, confidence, summary, evidence, since, updated_at)\n"
			       "         VALUES ($1, $2, $3, $4, $5, now(), now())\n"
			       "         ON CONFLICT (mountpoint) DO UPDATE SET verdict = $2, confidence = $3, summary = $4, evidence = $5, updated_at = now(),\n"
			       "           since = CASE WHEN w.verdict = $2 AND (NOT $6 OR " MH_NEAR_SQL_APPUYE ") THEN w.since ELSE now() END",
			       6, v, nullptr, T),
			 err, el) != 0)
			goto out;
	}
	/* Changement de référence déclaré dans les 7 derniers jours */
	bool expected_move = false;
	if (verdict == MH_V_MOVED) {
		r = mh_q(db,
			 "SELECT effective_at, reason FROM station_reference_declarations\n"
			 "              WHERE mountpoint = $1 AND effective_at > now() - interval '7 days'\n"
			 "                AND effective_at < now() + interval '1 hour'\n"
			 "              ORDER BY effective_at DESC LIMIT 1",
			 1, v1, nullptr);
		if (!mh_db_ok(r)) {
			dberr(r, err, el);
			goto out;
		}
		if (PQntuples(r) >= 1) {
			expected_move = true;
			decl_reason = strdup(PQgetvalue(r, 0, 1));
			int64_t s;
			int32_t ns;
			char buf[64] = "";
			if (mh_chrono_from_pg(PQgetvalue(r, 0, 0), &s, &ns)) {
				int64_t days = s >= 0 ? s / 86400 : -((-s + 86399) / 86400);
				int64_t sod = s - days * 86400, y, m, d;
				mh_civil_from_days(days, &y, &m, &d);
				snprintf(buf, sizeof buf, "%02" PRId64 "/%02" PRId64 "/%04" PRId64 " %02" PRId64 ":%02" PRId64 " UTC",
					 d, m, y, sod / 3600, sod / 60 % 60);
			}
			decl_at = strdup(buf);
		}
		PQclear(r);
	}
	/* données des alertes (json!({...}) : clés triées) */
	{
		mh_buf o;
		mh_buf_init(&o, 0);
		mh_buf_puts(&o, "{\"confidence\":");
		mh_json_put_f64(confidence, &o);
		mh_buf_putf(&o, ",\"notify_owner\":%s,\"owner_id\":%s,\"verdict\":\"%s\"}", c->notify_owner ? "true" : "false",
			    owner_id ? owner_id : "null", vs);
		mh_buf_putc(&o, 0);
		if (mh_buf_failed(&o)) {
			mh_buf_free(&o);
			snprintf(err, el, "mémoire");
			goto out;
		}
		owner = mh_buf_steal(&o, nullptr);
	}
	static const mh_verdict LOOP[4] = {MH_V_MOVED, MH_V_NETWORK, MH_V_EQUIPMENT, MH_V_SILENT};
	for (int i = 0; i < 4; i++) {
		mh_verdict v = LOOP[i];
		char *key = keyf("watch:%s:%s", mh_verdict_str(v), mp);
		/* Propre au hub C (watch.h) : « ne peut pas juger » ne ferme pas une alerte « antenne
		 * déplacée » ouverte (ni son « écart attendu »). Jamais vrai quand le réglage est éteint. */
		if (mh_watch_alerte_gardee(verdict, v)) {
			free(key);
			continue;
		}
		if (verdict == v && v == MH_V_MOVED && expected_move) {
			resolve_k(db, key);
			char *k2 = keyf("watch:declared:%s", mp);
			char *msg = keyf("écart attendu : changement de référence déclaré par la station (%s, effectif le %s) ; %s",
					 decl_reason ? decl_reason : "", decl_at ? decl_at : "", summary);
			raise_k(db, k2, "info", mp, msg, owner);
			free(k2);
			free(msg);
			free(key);
			continue;
		}
		if (v == MH_V_MOVED) {
			char *k2 = keyf("watch:declared:%s", mp);
			resolve_k(db, k2);
			free(k2);
		}
		if (verdict == v && v == MH_V_SILENT && !common && strcmp(pv, "silent") != 0) {
			free(key);
			continue;
		}
		if (verdict == v) {
			const char *level;
			if (common)
				level = v == MH_V_MOVED ? "warning" : "info";
			else if ((v == MH_V_MOVED && confidence >= 0.9) || v == MH_V_SILENT)
				level = "critical";
			else
				level = "warning";
			raise_k(db, key, level, mp, summary, owner);
			if (common && key)
				demote(db, key, level, summary);
		} else {
			resolve_k(db, key);
		}
		free(key);
	}
	/* Actions automatiques */
	bool moved_sure = verdict == MH_V_MOVED && confidence >= 0.8 && e->ppp_n >= 3 && !expected_move && !common;
	*sure = moved_sure;
	bool stable = e->ppp_dh_prev.some ? fabs(unwrap0(e->ppp_dh_med) - e->ppp_dh_prev.v) < c->move_warn_m / 2.0
					  : verdict_age_s >= c->correct_after_h * 3600.0;
	bool la_dq = validee && last_action && (!strcmp(last_action, "degraded") || !strcmp(last_action, "quarantine"));
	if (c->auto_correct && moved_sure && !strcmp(pv, "moved") && stable &&
	    verdict_age_s >= c->correct_after_h * 3600.0 && la_dq) {
		double pos[3];
		int64_t n = 0;
		const char *src = "";
		/* Propre au hub C : la base est verrouillée avant de lire et de contrôler la moyenne. Un
		 * réglage changé entre le contrôle et l'écriture attend, ou est vu par le contrôle. */
		if (mh_db_begin(db) != 0) {
			snprintf(err, el, "BEGIN");
			goto out;
		}
		const char *attendu[2] = {mp, state};
		r = mh_q(db, "SELECT 1 FROM bases WHERE mountpoint = $1 AND state = $2 FOR UPDATE", 2, attendu, nullptr);
		if (mh_db_ok(r) && !PQntuples(r)) {
			PQclear(r);
			mh_db_rollback(db);
			rc = 0;
			goto out;
		}
		if (!mh_db_ok(r)) {
			mh_db_rollback(db);
			dberr(r, err, el);
			goto out;
		}
		PQclear(r);
		int f = corrected_position(db, mp, e->pos_source, pos, &n, &src, err, el);
		if (f != 1)
			mh_db_rollback(db);
		if (f < 0)
			goto out;
		if (f == 1) {
			r = mh_q(db,
				 "SELECT set_config('hub.actor', 'watch', true), set_config('hub.reason', 'corrected', true)",
				 0, nullptr, nullptr);
			if (!mh_db_ok(r)) {
				mh_db_rollback(db);
				dberr(r, err, el);
				goto out;
			}
			PQclear(r);
			char x[40], y[40], z[40];
			f64s(pos[0], x);
			f64s(pos[1], y);
			f64s(pos[2], z);
			char *rs = keyf("auto-%s", src);
			const char *v[5] = {mp, x, y, z, rs};
			r = mh_q(db,
				 "UPDATE bases SET ref_x = $2, ref_y = $3, ref_z = $4, ref_source = $5, state = 'active', updated_at = now() WHERE mountpoint = $1",
				 5, v, nullptr);
			free(rs);
			if (!mh_db_ok(r)) {
				mh_db_rollback(db);
				dberr(r, err, el);
				goto out;
			}
			PQclear(r);
			if (mh_db_commit(db) != 0) {
				snprintf(err, el, "COMMIT");
				goto out;
			}
			if (done(mh_q(db,
				      "UPDATE base_watch SET last_action = 'corrected', action_at = now(), prior_state = NULL WHERE mountpoint = $1",
				      1, v1, nullptr),
				 err, el) != 0)
				goto out;
			char *k1 = keyf("watch:moved:%s", mp), *k2 = keyf("ppp:offset:%s", mp);
			resolve_k(db, k1);
			resolve_k(db, k2);
			free(k1);
			free(k2);
			char *ka = keyf("watch:action:%s:%" PRId64, mp, now_secs());
			mh_buf m;
			mh_buf_init(&m, 0);
			mh_buf_puts(&m, "position déclarée corrigée automatiquement de ");
			mh_rs_fixed(&m, unwrap0(e->ppp_dh_med), 3, false);
			mh_buf_puts(&m, " m (horizontal) / ");
			mh_rs_fixed(&m, unwrap0(e->ppp_du_med), 3, true);
			mh_buf_putf(&m, " m (vertical) d'après %" PRId64 " solutions %s fixées ; base rétablie", n, src);
			mh_buf_putc(&m, 0);
			if (!mh_buf_failed(&m))
				raise_k(db, ka, "warning", mp, m.data, owner);
			mh_buf_free(&m);
			free(ka);
			mh_warn("surveillance : position corrigée automatiquement (%s, %" PRId64 " solutions) : %s", src, n,
				mp);
			*new_state = "active";
			rc = 1;
			goto out;
		}
	}
	if (moved_sure && !strcmp(state, "active")) {
		bool crit = confidence >= 0.95;
		const char *t = crit && c->auto_quarantine ? "quarantine" : c->auto_degrade ? "degraded" : nullptr;
		if (t) {
			int changement = set_state(db, mp, state, t, "moved", err, el);
			if (changement != 0) {
				rc = changement < 0 ? -1 : 0;
				goto out;
			}
			*new_state = t;
			const char *v[3] = {mp, t, state};
			if (done(mh_q(db,
				      "UPDATE base_watch SET last_action = $2, action_at = now(), prior_state = $3 WHERE mountpoint = $1",
				      3, v, nullptr),
				 err, el) != 0)
				goto out;
			char *ka = keyf("watch:action:%s:%" PRId64, mp, now_secs());
			char *msg = keyf("base passée automatiquement en « %s » : %s",
					 !strcmp(t, "quarantine") ? "quarantaine" : "dégradée", summary);
			raise_k(db, ka, "warning", mp, msg, owner);
			free(ka);
			free(msg);
			mh_warn("surveillance : %s → %s : %s", mp, t, summary);
		}
	} else if (moved_sure && !strcmp(state, "degraded") && c->auto_quarantine && confidence >= 0.95 && last_action &&
		   !strcmp(last_action, "degraded")) {
		int changement = set_state(db, mp, state, "quarantine", "moved", err, el);
		if (changement != 0) {
			rc = changement < 0 ? -1 : 0;
			goto out;
		}
		*new_state = "quarantine";
		if (done(mh_q(db,
			      "UPDATE base_watch SET last_action = 'quarantine', action_at = now() WHERE mountpoint = $1", 1,
			      v1, nullptr),
			 err, el) != 0)
			goto out;
	} else if (verdict == MH_V_OK && c->auto_restore && la_dq && strcmp(state, "active") != 0 && prior_state &&
		   !strcmp(prior_state, "active") && e->ppp_n >= 3) {
		int changement = set_state(db, mp, state, "active", "restored", err, el);
		if (changement != 0) {
			rc = changement < 0 ? -1 : 0;
			goto out;
		}
		*new_state = "active";
		if (done(mh_q(db,
			      "UPDATE base_watch SET last_action = 'restored', action_at = now(), prior_state = NULL WHERE mountpoint = $1",
			      1, v1, nullptr),
			 err, el) != 0)
			goto out;
		char *ka = keyf("watch:action:%s:%" PRId64, mp, now_secs());
		raise_k(db, ka, "info", mp, "base rétablie automatiquement : position de nouveau conforme à la référence",
			owner);
		free(ka);
		mh_info("surveillance : base rétablie : %s", mp);
	}
	if (strcmp(pv, vs) != 0)
		mh_info("surveillance : %s : %s : %s", mp, vs, summary);
	rc = *new_state ? 1 : 0;
out:
	mh_buf_free(&ev);
	free(summary);
	free(prev_verdict);
	free(last_action);
	free(prior_state);
	free(owner);
	free(decl_reason);
	free(decl_at);
	return rc;
}

void mh_watch_changes_free(mh_watch_change *v, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		free(v[i].mountpoint);
		free(v[i].state);
	}
	free(v);
}

/* Vrai si `mp` est dans la liste triée (COLLATE "C") des bases absentes de la table des sources. */
static bool absente(const PGresult *ab, const char *mp)
{
	int lo = 0, hi = PQntuples(ab);
	while (lo < hi) {
		int m = lo + (hi - lo) / 2;
		int c = strcmp(PQgetvalue(ab, m, 0), mp);
		if (c == 0)
			return true;
		if (c < 0)
			lo = m + 1;
		else
			hi = m;
	}
	return false;
}

int mh_watch_run_once(mh_db *db, double silent_after_s, const mh_common_mode *common, mh_watch_change **out,
		      size_t *nout, bool *near, char *err, size_t el)
{
	*out = nullptr;
	*near = false;
	*nout = 0;
	mh_watch_config c;
	if (config(db, &c, err, el) != 0)
		return -1;
	/* Même sans cache, la requête relit le détail pour chaque heure manquante. */
	PGresult *preparation = mh_q(db, "SELECT watch_preparer()", 0, nullptr, nullptr);
	if (!mh_db_ok(preparation))
		mh_warn("surveillance : préparation des heures impossible");
	PQclear(preparation);
	if (!c.enabled)
		return 0;
	/* Règle « position déplacée » des bases (base_rules, migration 0164, propre au hub C ; sans
	 * ligne : éteinte, il faut l'allumer). Éteinte, la surveillance diagnostique et signale toujours, mais ne
	 * rétrograde ni ne met en quarantaine une base déplacée. En cas d'échec de lecture, la règle
	 * les réglages de la surveillance restent ceux de l'administrateur (comportement du hub Rust). */
	PGresult *rr = mh_q(db, "SELECT 1 WHERE NOT EXISTS (SELECT 1 FROM base_rules WHERE code = 'deplacee' AND enabled)", 0,
			    nullptr, nullptr);
	if (mh_db_ok(rr) && PQntuples(rr) > 0) {
		c.auto_degrade = false;
		c.auto_quarantine = false;
	}
	PQclear(rr);
	/* « Ne peut pas juger » (watch.h, propre au hub C ; réglage de `settings`, ÉTEINT par défaut).
	 * Réglage absent, illisible ou lecture en échec : éteint, diagnostic du hub Rust. */
	bool incertain = false;
	{
		/* Réglage illisible : dit au journal une fois, puis de nouveau s'il redevient illisible
		 * après avoir été lu (pas à chaque passage). */
		static bool illisible_dit;
		const char *vi[1] = {MH_WATCH_INCERTAIN_CLE};
		PGresult *ri = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, vi, nullptr);
		bool illisible = false;
		if (mh_db_ok(ri) && PQntuples(ri) > 0 && !PQgetisnull(ri, 0, 0) &&
		    !mh_watch_incertain_lire(PQgetvalue(ri, 0, 0), (size_t)PQgetlength(ri, 0, 0), &incertain)) {
			incertain = false;
			illisible = true;
		}
		if (illisible && !illisible_dit)
			mh_warn("surveillance : réglage « %s » illisible, « ne peut pas juger » reste éteint "
				"(à régler de nouveau dans Bases › Modération)",
				MH_WATCH_INCERTAIN_CLE);
		if (mh_db_ok(ri))
			illisible_dit = illisible;
		PQclear(ri);
	}
	char sm[32], mw[40];
	snprintf(sm, sizeof sm, "%" PRId32, c.sustain_min);
	f64s(c.move_warn_m, mw);
	const char *v[2] = {sm, mw};
	static const unsigned T[2] = {23, 701};
	PGresult *r = mh_qt(db, SQL_SURVEILLANCE, 2, v, nullptr, T);
	if (!mh_db_ok(r))
		return dberr(r, err, el);
	/* Bases proxy absentes de la table des sources (migration 0183, bases_absentes.h, propre au hub
	 * C) : plus suivies par la surveillance (ni diagnostic, ni alerte, ni changement d'état). Liste
	 * triée octet par octet (COLLATE "C"), cherchée par bsearch. */
	PGresult *ab = mh_q(db,
			    "SELECT mountpoint FROM base_sourcetable_presence WHERE absent_since IS NOT NULL\n"
			    " ORDER BY mountpoint COLLATE \"C\"",
			    0, nullptr, nullptr);
	if (!mh_db_ok(ab)) {
		PQclear(r);
		return dberr(ab, err, el);
	}
	mh_watch_change *ch = nullptr;
	size_t nch = 0;
	int rc = 0;
	/* NEAR (near.h, propre au hub C) : bases locales dont l'antenne a sûrement bougé, sur celles
	 * dont la position est contrôlée. */
	char **sures = nullptr;
	size_t ns = 0, controlees = 0;
	for (int i = 0; i < PQntuples(r); i++) {
		/* colonnes : voir watch::BaseRow (ordre du SELECT) */
		const char *mp = PQgetvalue(r, i, 0), *state = PQgetvalue(r, i, 1), *origin = PQgetvalue(r, i, 2);
		if (absente(ab, mp))
			continue;
		const char *owner_id = PQgetisnull(r, i, 3) ? nullptr : PQgetvalue(r, i, 3);
		mh_optf silent_s = optf(r, i, 4);
		int64_t reconnects = mh_db_i64(r, i, 5);
		mh_optf pos1005 = optf(r, i, 6), lat = optf(r, i, 7), lat24 = optf(r, i, 8), crc = optf(r, i, 9),
			gaps = optf(r, i, 10), sats = optf(r, i, 11), sats24 = optf(r, i, 12);
		int64_t ppp_n = mh_db_i64(r, i, 13);
		mh_optf p_dh = optf(r, i, 14), p_du = optf(r, i, 15), p_off = optf(r, i, 16), p_prev = optf(r, i, 17);
		int64_t rtk_n = mh_db_i64(r, i, 18);
		mh_optf k_dh = optf(r, i, 19), k_du = optf(r, i, 20), k_off = optf(r, i, 21), k_prev = optf(r, i, 22);
		int64_t rtk_links = mh_db_i64(r, i, 23);
		const char *net_verdict = PQgetisnull(r, i, 24) ? nullptr : PQgetvalue(r, i, 24);
		mh_optf n_de = optf(r, i, 25), n_dn = optf(r, i, 26), n_du = optf(r, i, 27);
		bool has_net_n = !PQgetisnull(r, i, 28);
		int64_t net_n = has_net_n ? mh_db_i64(r, i, 28) : 0;
		bool net_ident = !PQgetisnull(r, i, 29) && mh_db_bool(r, i, 29);
		bool use_net = net_ident && net_n >= 3;
		bool use_rtk = rtk_n >= 3 && rtk_n >= ppp_n / 4 && rtk_links <= 1;
		mh_evidence e = {
			.ppp_n = use_rtk ? rtk_n : ppp_n,
			.ppp_dh_med = use_rtk ? k_dh : p_dh,
			.ppp_du_med = use_rtk ? k_du : p_du,
			.ppp_off_ratio = use_rtk ? k_off : p_off,
			.ppp_dh_prev = use_rtk ? k_prev : p_prev,
			.pos_source = use_rtk ? "rtk" : ppp_n > 0 ? "ppp" : "",
			.pos1005_dev_m = pos1005,
			.reconnects_1h = reconnects,
			.latency_ms = lat,
			.latency_ms_24h = lat24,
			.crc_ratio = crc,
			.epoch_gap_ratio = gaps,
			.sats = sats,
			.sats_24h = sats24,
			.silent_s = silent_s,
			.state = state,
			.origin = origin,
		};
		if (use_net) {
			double de = unwrap0(n_de), dn = unwrap0(n_dn), du = unwrap0(n_du);
			e.ppp_n = net_n;
			e.ppp_dh_med = (mh_optf){true, hypot(de, dn)};
			e.ppp_du_med = (mh_optf){true, du};
			e.ppp_off_ratio = (mh_optf){true, net_verdict && !strcmp(net_verdict, "moved") ? 1.0 : 0.0};
			e.ppp_dh_prev = (mh_optf){0};
			e.pos_source = "réseau";
		}
		double conf = 0;
		mh_buf sum;
		mh_buf_init(&sum, 0);
		mh_verdict d = mh_diagnose_publie(&e, &c, silent_after_s, incertain, &conf, &sum);
		mh_buf_putc(&sum, 0);
		if (mh_buf_failed(&sum)) {
			mh_buf_free(&sum);
			snprintf(err, el, "mémoire");
			rc = -1;
			break;
		}
		const char *note = mh_common_note(common, mh_verdict_str(d));
		const char *nouvel = nullptr;
		bool sure;
		int a = apply(db, &c, mp, state, owner_id, &e, d, conf, sum.data, note, &nouvel, &sure, err, el);
		mh_buf_free(&sum);
		if (a < 0) {
			rc = -1;
			break;
		}
		bool locale = !strcmp(origin, "local");
		controlees += locale && e.ppp_n >= MH_NEAR_SOLUTIONS_MIN;
		if (locale && sure) {
			char **g = realloc(sures, (ns + 1) * sizeof *g);
			if (g)
				sures = g;
			if (!g || !(sures[ns] = strdup(mp))) {
				snprintf(err, el, "mémoire");
				rc = -1;
				break;
			}
			ns++;
		}
		if (a == 1) {
			mh_watch_change *nv = realloc(ch, (nch + 1) * sizeof *nv);
			if (!nv) {
				snprintf(err, el, "mémoire");
				rc = -1;
				break;
			}
			ch = nv;
			ch[nch].mountpoint = strdup(mp);
			ch[nch].state = strdup(nouvel);
			nch++;
		}
	}
	PQclear(r);
	PQclear(ab);
	/* Un échec ici n'arrête pas la surveillance : la suite revient à la minute suivante. */
	char nerr[256];
	if (rc == 0 && mh_near_antennes(db, sures, ns, controlees, near, nerr, sizeof nerr) != 0)
		mh_warn("NEAR, antennes déplacées : %s", nerr);
	for (size_t i = 0; i < ns; i++)
		free(sures[i]);
	free(sures);
	if (rc != 0) {
		mh_watch_changes_free(ch, nch);
		return -1;
	}
	*out = ch;
	*nout = nch;
	return 0;
}

/* ---- api::receivers::check_stalled ---- */

int mh_receivers_check_stalled(mh_db *db, char *err, size_t el)
{
	const char *v[1] = {"30"};
	static const unsigned T[1] = {23};
	PGresult *r = mh_qt(db, SQL_RECEIVERS_STALLED, 1, v, nullptr, T);
	if (!mh_db_ok(r))
		return dberr(r, err, el);
	char **stalled = calloc((size_t)PQntuples(r) + 1, sizeof *stalled);
	int ns = 0;
	for (int i = 0; stalled && i < PQntuples(r); i++) {
		const char *mp = PQgetvalue(r, i, 1);
		char *key = keyf("receiver:update-stalled:%s", mp);
		char *msg = keyf("ordre de mise à jour du récepteur %s %s lu par la station il y a plus de 30 min, sans suite : "
				 "clé de publication du hub à épingler ([hub] update_signing_key de station.toml), récepteur absent ou station arrêtée",
				 PQgetvalue(r, i, 2), PQgetvalue(r, i, 3));
		char *data = keyf("{\"receiver_update_id\":%s}", PQgetvalue(r, i, 0));
		if (key && msg && data)
			(void)mh_alert_raise_data(db, key, "warning", "récepteurs", mp, msg, data);
		free(key);
		free(msg);
		free(data);
		stalled[ns++] = strdup(mp);
	}
	PQclear(r);
	if (!stalled) {
		snprintf(err, el, "mémoire");
		return -1;
	}
	r = mh_q(db, "SELECT key FROM alerts WHERE resolved_at IS NULL AND key LIKE 'receiver:update-stalled:%'", 0, nullptr,
		 nullptr);
	int rc = 0;
	if (!mh_db_ok(r)) {
		rc = dberr(r, err, el);
		r = nullptr;
	}
	for (int i = 0; r && i < PQntuples(r); i++) {
		const char *k = PQgetvalue(r, i, 0);
		/* trim_start_matches : le préfixe retiré autant de fois qu'il se répète */
		const char *mp = k;
		static const char P[] = "receiver:update-stalled:";
		while (!strncmp(mp, P, sizeof P - 1))
			mp += sizeof P - 1;
		bool found = false;
		for (int j = 0; j < ns && !found; j++)
			found = stalled[j] && !strcmp(stalled[j], mp);
		if (!found)
			(void)mh_alert_resolve(db, k);
	}
	PQclear(r);
	for (int j = 0; j < ns; j++)
		free(stalled[j]);
	free(stalled);
	return rc;
}

/* ---- db::purge, db::privacy_check ---- */

bool mh_retention_interval_days(int64_t days, int64_t factor, int32_t *out)
{
	if (days < 1 || factor < 1)
		return false;
	int64_t p;
	if (ckd_mul(&p, days, factor))
		p = INT64_MAX;
	if (p > 36500)
		p = 36500;
	*out = (int32_t)p;
	return true;
}

/* Traces des rovers (gga_points) : durée en vigueur lue par mh_db_traces_rovers (conservation.h :
 * réglage du back-office, sinon ROVER_TRACK_HOURS, sinon 0 = aucune trace gardée). Écart voulu avec
 * le hub Rust (24 h par défaut, 1 h au moins) : banc/ecarts_c.json. */

/* QC_DETAIL_DAYS (propre au hub C, issue #148) : nombre de jours pendant lesquels le contrôle
 * qualité est gardé fenêtre par fenêtre ; au-delà, une seule ligne par base et par heure.
 * Absent, vide ou 0 : rien n'est résumé (comportement du hub Rust). Valeur illisible : 0 et
 * *bad = true (l'appelant le signale). Borne haute : celle des durées de garde (36 500). */
int32_t mh_qc_detail_days(const char *s, bool *bad)
{
	*bad = false;
	if (!s || !*s)
		return 0;
	int64_t v = 0;
	for (const char *c = s; *c; c++) {
		if (*c < '0' || *c > '9' || c - s >= 6) {
			*bad = true;
			return 0;
		}
		v = v * 10 + (*c - '0');
	}
	if (v > 36500) {
		*bad = true;
		return 0;
	}
	return (int32_t)v;
}

/* Résumé horaire de stream_qc : pour chaque base et chaque heure pleine plus vieille que $1 jours,
 * la dernière ligne de l'heure devient le résumé (sommes des octets, trames, erreurs, époques et
 * durées ; moyennes de la note, de la latence et de l'écart de position ; maximum de la latence ;
 * « ou » des drapeaux ; satellites, bandes et messages de cette dernière ligne) et les autres
 * lignes de l'heure sont supprimées.
 * - Le résumé garde, dans health_detail, le nombre de mesures de chaque moyenne et la note exacte
 *   ({"resume_horaire_hub": {"lignes", "latence", "ecart", "note"}}) : une ligne arrivée plus tard
 *   dans une heure déjà résumée est fondue avec le bon poids. Les photos de la Station
 *   (health_detail et station_snapshot de la fenêtre) sont effacées, y compris pour une heure qui
 *   n'a qu'une fenêtre.
 * - Deux heures de chaque base ne sont jamais touchées : sa dernière heure, et l'heure de la
 *   fenêtre que sert l'API des Stations (sa dernière fenêtre numérotée qui a une photo, quel que
 *   soit son âge : même choix que la requête de /station/status). Une fenêtre sans photo peut
 *   suivre la dernière photo (déclencheur station_qc en échec) : les deux heures diffèrent alors.
 * - Une heure qui n'a plus qu'un résumé n'est pas reprise.
 * Une seule commande, donc tout ou rien. Aucune ligne n'est insérée : le déclencheur station_qc
 * (numéros de fenêtre des Stations) ne joue pas. */
#define SQL_QC_RESUME_HORAIRE \
	"WITH agg AS (" \
	" SELECT mountpoint, h, (array_agg(id ORDER BY at DESC, id DESC))[1] AS garde," \
	"        least(sum(window_s), 2147483647)::int AS window_s, sum(bytes)::bigint AS bytes," \
	"        least(sum(frames), 2147483647)::int AS frames," \
	"        least(sum(crc_errors), 2147483647)::int AS crc_errors," \
	"        least(sum(epochs), 2147483647)::int AS epochs," \
	"        sum(latency_ms_avg * nl) / nullif(sum(nl), 0) AS latency_ms_avg," \
	"        max(latency_ms_max) AS latency_ms_max," \
	"        bool_or(has_1005) AS has_1005, bool_or(has_1033) AS has_1033," \
	"        bool_or(has_1230) AS has_1230, bool_or(has_eph) AS has_eph," \
	"        sum(pos_dev_m * ne) / nullif(sum(ne), 0) AS pos_dev_m," \
	"        sum(note * n) / sum(n) AS note, sum(n) AS n, sum(nl) AS nl, sum(ne) AS ne" \
	"   FROM (SELECT q.*, date_trunc('hour', q.at, 'UTC') AS h, r.resume IS NOT NULL AS est_resume," \
	"                coalesce((r.resume->>'lignes')::bigint, 1) AS n," \
	"                coalesce((r.resume->>'latence')::bigint, (q.latency_ms_avg IS NOT NULL)::int) AS nl," \
	"                coalesce((r.resume->>'ecart')::bigint, (q.pos_dev_m IS NOT NULL)::int) AS ne," \
	"                coalesce((r.resume->>'note')::float8, q.score) AS note" \
	"           FROM stream_qc q" \
	"           CROSS JOIN LATERAL (SELECT CASE WHEN jsonb_typeof(q.health_detail) = 'object'" \
	"                                            AND jsonb_typeof(q.health_detail->'resume_horaire_hub') = 'object'" \
	"                                           THEN q.health_detail->'resume_horaire_hub' END AS resume) r" \
	"          WHERE q.at < date_trunc('hour', now() - $1 * interval '24 hours', 'UTC')) l" \
	"  GROUP BY mountpoint, h" \
	" HAVING (count(*) > 1 OR NOT bool_and(est_resume))" \
	"    AND EXISTS (SELECT 1 FROM stream_qc s WHERE s.mountpoint = l.mountpoint" \
	"                  AND s.at >= l.h + interval '1 hour')" \
	"    AND NOT EXISTS (SELECT 1 FROM (SELECT s.at FROM stream_qc s WHERE s.mountpoint = l.mountpoint" \
	"                     AND s.seq IS NOT NULL AND s.station_snapshot IS NOT NULL" \
	"                     ORDER BY s.at DESC LIMIT 1) v" \
	"                    WHERE v.at >= l.h AND v.at < l.h + interval '1 hour'))," \
	" maj AS (" \
	" UPDATE stream_qc q SET window_s = a.window_s, bytes = a.bytes, frames = a.frames," \
	"        crc_errors = a.crc_errors, epochs = a.epochs, latency_ms_avg = a.latency_ms_avg," \
	"        latency_ms_max = a.latency_ms_max, has_1005 = a.has_1005, has_1033 = a.has_1033," \
	"        has_1230 = a.has_1230, has_eph = a.has_eph, pos_dev_m = a.pos_dev_m," \
	"        score = round(a.note::numeric)::int, station_snapshot = NULL," \
	"        health_detail = jsonb_build_object('resume_horaire_hub', jsonb_build_object('lignes', a.n," \
	"                        'latence', a.nl, 'ecart', a.ne, 'note', a.note))" \
	"   FROM agg a WHERE q.id = a.garde AND q.at >= a.h AND q.at < a.h + interval '1 hour' RETURNING q.id)" \
	" DELETE FROM stream_qc q USING agg a" \
	"  WHERE q.mountpoint = a.mountpoint AND q.at >= a.h AND q.at < a.h + interval '1 hour'" \
	"    AND q.id <> a.garde"

/* Dans chaque heure UTC terminée, conserver la dernière ligne et y ranger les seuls
 * indicateurs de chaque minute nécessaires aux courbes et au rapport. Une mesure
 * tardive rejoint les minutes déjà résumées. Ne jamais toucher à la dernière heure
 * d’une base, même arrêtée. Un seul instantané SQL pour le remplacement et le retrait. */
#define SQL_CIEL_RESUME_HORAIRE \
	"WITH ciel AS (" \
	" SELECT z.* FROM (" \
	" SELECT mountpoint, date_trunc('hour', at, 'UTC') AS h, (array_agg(id ORDER BY at DESC, id DESC))[1] AS garde" \
	" FROM stream_sky s" \
	" WHERE at < date_trunc('hour', now() - $1 * interval '24 hours', 'UTC')" \
	" GROUP BY mountpoint, date_trunc('hour', at, 'UTC')" \
	" HAVING (count(*) > 1 OR NOT bool_and(suite ? 'resume_horaire_hub'))" \
	" ) z WHERE EXISTS (SELECT 1 FROM stream_sky autre WHERE autre.mountpoint = z.mountpoint" \
	"     AND autre.at >= z.h + interval '1 hour'))," \
	" agg AS (" \
	" SELECT c.garde, c.h, least(sum((v->>'window_s')::int),2147483647)::int AS duree," \
	"        jsonb_agg(v ORDER BY (v->>'at')::timestamptz, (v->>'id')::bigint) AS serie" \
	" FROM ciel c JOIN stream_sky y ON y.mountpoint = c.mountpoint AND y.at >= c.h AND y.at < c.h + interval '1 hour'" \
	" CROSS JOIN LATERAL jsonb_array_elements(coalesce(y.suite->'resume_horaire_hub'," \
	"   jsonb_build_array(jsonb_build_object('at',y.at,'id',y.id,'window_s',y.window_s," \
	"     'n_sats',jsonb_array_length(y.sats)," \
	"     'cnr_avg',(SELECT avg(val::text::float8) FROM jsonb_array_elements(y.sats) e, jsonb_each(e->'cnr') kv(k,val))," \
	"     'slips',(SELECT sum((e->>'slips')::int) FROM jsonb_array_elements(y.sats) e)," \
	"     'cadence_s',y.suite->'cadence_s','jitter_s',y.suite->'jitter_s'," \
	"     'sigqc',jsonb_build_object('mp_rms_sys_m',y.suite#>'{sigqc,mp_rms_sys_m}'," \
	"         'slips',y.suite#>'{sigqc,slips}', 'phases',y.suite#>'{sigqc,phases}'," \
	"         'observed',y.suite#>'{sigqc,observed}', 'expected',y.suite#>'{sigqc,expected}'))))) e(v)" \
	" GROUP BY c.garde, c.h)," \
	" maj AS (UPDATE stream_sky y SET window_s = a.duree, sats = '[]'," \
	"    suite = jsonb_build_object('resume_horaire_hub', a.serie)" \
	"    FROM agg a WHERE y.id = a.garde AND y.at >= a.h AND y.at < a.h + interval '1 hour' RETURNING y.id)" \
	" DELETE FROM stream_sky y USING ciel c" \
	" WHERE y.mountpoint = c.mountpoint AND y.at >= c.h AND y.at < c.h + interval '1 hour' AND y.id <> c.garde"

/* Commande : lignes touchées ajoutées à *n ; 0 ou -1. Prend `r`. */
static int count_rows(PGresult *r, uint64_t *n, char *err, size_t el)
{
	if (!mh_db_ok(r))
		return dberr(r, err, el);
	*n += strtoull(PQcmdTuples(r), nullptr, 10);
	PQclear(r);
	return 0;
}

/*
 * Tables qui portent un identifiant (adresse IP, compte) et alertes non résolues : purgées au
 * plafond de conservation, à borne stricte, quel que soit RETENTION_DAYS. Propre au hub C (audit
 * de conservation, G1 et G2 ; décisions D1 et D3) : le hub Rust ne les purge pas. Une condition
 * qui dure plus que le plafond rouvre son alerte au passage suivant de la surveillance.
 */
#define SQL_PURGE_LOGIN_SEEN "DELETE FROM login_seen WHERE last_seen < now() - make_interval(days => $1)"
#define SQL_PURGE_USER_SESSIONS                                                                    \
	"DELETE FROM user_sessions WHERE last_seen < now() - make_interval(days => $1)"             \
	" OR revoked_at < now() - make_interval(days => $1)"
#define SQL_PURGE_IP_BLOCKS                                                                        \
	"DELETE FROM ip_blocks WHERE lifted_at < now() - make_interval(days => $1)"                 \
	" OR (lifted_at IS NULL AND expires_at < now() - make_interval(days => $1))"
#define SQL_PURGE_DECIPEDE_SEEN "DELETE FROM decipede_seen WHERE last_seen_at < now() - make_interval(days => $1)"
#define SQL_PURGE_PAIRING_REQUESTS                                                                 \
	"DELETE FROM pairing_requests WHERE (state IN ('done', 'refused', 'expired', 'cancelled')"  \
	" AND updated_at < now() - make_interval(days => $1)) OR expires_at < now() - make_interval(days => $1)"
#define SQL_PURGE_MODERATION_LOG "DELETE FROM moderation_log WHERE at < now() - make_interval(days => $1)"
/* Journal des bases (propre au hub C, base_journal : auteurs des validations de position). */
#define SQL_PURGE_BASE_JOURNAL "DELETE FROM base_journal WHERE at < now() - make_interval(days => $1)"
/* Envois « Prévenir le propriétaire » (propre au hub C, base_owner_notices : comptes de l'équipe et
 * du propriétaire). */
#define SQL_PURGE_BASE_OWNER_NOTICES "DELETE FROM base_owner_notices WHERE at < now() - make_interval(days => $1)"
/* Propositions de mise à jour au propriétaire d'une base (propre au hub C, base_update_offers :
 * comptes de l'équipe et du propriétaire) : à compter de la réponse, ou de la proposition si elle
 * attend encore. */
#define SQL_PURGE_BASE_UPDATE_OFFERS                                                               \
	"DELETE FROM base_update_offers WHERE COALESCE(decided_at, proposed_at) < now() - make_interval(days => $1)"
/* Messages aux rovers notés pour pouvoir les retirer (routes_rover_messages.c ; destinataires par cascade). */
#define SQL_PURGE_ROVER_MESSAGES "DELETE FROM rover_messages WHERE created_at < now() - make_interval(days => $1)"
#define SQL_PURGE_ALERTES_OUVERTES                                                                 \
	"DELETE FROM alerts WHERE resolved_at IS NULL AND opened_at < now() - make_interval(days => $1)"

/* Âge des corrections (age_corrections.h) : heures complètes dont tous les points GGA sont encore
 * gardés ($1 : ROVER_TRACK_HOURS), une ligne par point de montage servi ; une heure déjà relevée ne
 * change plus. Rien si le réglage « bases:age_corrections » est éteint. */
#define SQL_AGEC_RELEVE                                                                            \
	"INSERT INTO corr_age_hourly (mountpoint, hour, samples, median_s)"                          \
	" SELECT mountpoint, date_trunc('hour', at), count(*),"                                      \
	" percentile_cont(0.5) WITHIN GROUP (ORDER BY diff_age) FROM gga_points"                     \
	" WHERE diff_age IS NOT NULL AND diff_age >= 0 AND mountpoint IS NOT NULL"                   \
	" AND at >= date_trunc('hour', now() - make_interval(hours => $1)) + interval '1 hour'"     \
	" AND at < date_trunc('hour', now())"                                                        \
	" AND EXISTS (SELECT 1 FROM settings WHERE key = 'bases:age_corrections'"                    \
	" AND jsonb_typeof(value) = 'object' AND value->'enabled' = 'true'::jsonb)"                  \
	" GROUP BY 1, 2 ON CONFLICT (mountpoint, hour) DO NOTHING"
#define SQL_PURGE_CORR_AGE "DELETE FROM corr_age_hourly WHERE hour < now() - make_interval(days => $1)"

int mh_db_purge(mh_db *db, int64_t retention_days, uint64_t *n, char *err, size_t el)
{
	*n = 0;
	char th[16], d1[16], d4[16], dp[16];
	int32_t traces_h;
	mh_traces_origine traces_o;
	bool traces_ill;
	if (mh_db_traces_rovers(db, &traces_h, &traces_o, &traces_ill, err, el) != 0)
		return -1;
	if (traces_ill)
		mh_warn("traces des rovers : réglage ou ROVER_TRACK_HOURS illisible, aucune trace gardée");
	snprintf(th, sizeof th, "%" PRId32, traces_h);
	static const unsigned I4[1] = {23};
	const char *vt[1] = {th};
	/* Hub C seul (age_corrections.h) : avant que les points GGA ne partent, médiane de l'âge des
	 * corrections de chaque heure complète encore entière, si le réglage est allumé. Un échec est
	 * signalé sans arrêter la purge. */
	PGresult *ra = mh_qt(db, SQL_AGEC_RELEVE, 1, vt, nullptr, I4);
	if (!mh_db_ok(ra))
		mh_warn("âge des corrections : relevé horaire refusé par la base");
	PQclear(ra);
	if (mh_db_traces_rovers_purger(db, traces_h, n, err, el) != 0)
		return -1;
	if (count_rows(mh_q(db, "DELETE FROM station_idempotency WHERE created_at < now() - interval '7 days'", 0, nullptr,
			    nullptr),
		       n, err, el) != 0)
		return -1;
	/* Plafond de conservation (hub C seul) : réglage du back-office, 182 jours au plus. */
	mh_conservation cons;
	int32_t reglage;
	bool illisible;
	if (mh_db_conservation(db, retention_days, &cons, &reglage, &illisible, err, el) != 0)
		return -1;
	if (illisible)
		mh_warn("conservation : réglage du back-office illisible, plafond de %d jours appliqué",
			MH_CONSERVATION_MAX_JOURS);
	if (cons.r_ramenee)
		mh_warn("RETENTION_DAYS=%" PRId64 " au-delà du plafond de %d jours : ramené à %" PRId32 " jours",
			retention_days, MH_CONSERVATION_MAX_JOURS, cons.series);
	/* Positions journalières des bases (hub C seul ; décision du propriétaire du 16/12/2026) : chaque
	 * jour terminé de base_ppp est résumé AVANT la purge du détail, puis les jours plus vieux que
	 * le réglage (120 à 3 650 jours, 1 095 par défaut) partent. Si le résumé échoue, le détail de
	 * base_ppp n'est pas purgé à ce passage (aucun jour perdu) ; le reste de la purge continue. */
	uint64_t resumes = 0;
	bool resume_ok = mh_db_positions_bases_resumer(db, &resumes, err, el) == 0;
	if (!resume_ok)
		mh_warn("positions journalières des bases : résumé refusé (%s), détail de base_ppp gardé à ce passage", err);
	else if (resumes > 0)
		mh_info("positions journalières des bases : %" PRIu64 " jour(s) résumé(s)", resumes);
	int32_t jours_pos;
	bool pos_regle, pos_illisible;
	if (mh_db_positions_bases(db, &jours_pos, &pos_regle, &pos_illisible, err, el) != 0)
		return -1;
	if (pos_illisible)
		mh_warn("positions journalières des bases : réglage illisible, %d jours appliqués", MH_POSITIONS_BASES_DEFAUT_JOURS);
	if (mh_db_positions_bases_purger(db, jours_pos, n, err, el) != 0)
		return -1;
	snprintf(dp, sizeof dp, "%" PRId32, cons.plafond);
	const char *vp[1] = {dp};
	if (count_rows(mh_qt(db, SQL_PURGE_LOGIN_SEEN, 1, vp, nullptr, I4), n, err, el) != 0 ||
	    count_rows(mh_qt(db, SQL_PURGE_USER_SESSIONS, 1, vp, nullptr, I4), n, err, el) != 0 ||
	    count_rows(mh_qt(db, SQL_PURGE_IP_BLOCKS, 1, vp, nullptr, I4), n, err, el) != 0 ||
	    count_rows(mh_qt(db, SQL_PURGE_DECIPEDE_SEEN, 1, vp, nullptr, I4), n, err, el) != 0 ||
	    count_rows(mh_qt(db, SQL_PURGE_PAIRING_REQUESTS, 1, vp, nullptr, I4), n, err, el) != 0 ||
	    count_rows(mh_qt(db, SQL_PURGE_MODERATION_LOG, 1, vp, nullptr, I4), n, err, el) != 0 ||
	    count_rows(mh_qt(db, SQL_PURGE_BASE_JOURNAL, 1, vp, nullptr, I4), n, err, el) != 0 ||
	    count_rows(mh_qt(db, SQL_PURGE_BASE_OWNER_NOTICES, 1, vp, nullptr, I4), n, err, el) != 0 ||
	    count_rows(mh_qt(db, SQL_PURGE_BASE_UPDATE_OFFERS, 1, vp, nullptr, I4), n, err, el) != 0 ||
	    count_rows(mh_qt(db, SQL_PURGE_ROVER_MESSAGES, 1, vp, nullptr, I4), n, err, el) != 0)
		return -1;
	/* Collectes des pages Vigie (collecte.h) : au plafond, comme les tables à identifiant. */
	if (mh_collectes_purger(db, cons.plafond, n, err, el) != 0)
		return -1;
	/* Alertes non résolues : 30 jours au moins (décision du propriétaire du 10/12/2026), pour qu'une
	 * panne qui dure ne relance pas son alerte chaque jour avec un réglage bas. */
	char da[16];
	snprintf(da, sizeof da, "%" PRId32, cons.alertes_ouvertes);
	const char *va[1] = {da};
	if (count_rows(mh_qt(db, SQL_PURGE_ALERTES_OUVERTES, 1, va, nullptr, I4), n, err, el) != 0)
		return -1;
	/* Âge des corrections (hub C seul) : plafond de conservation, comme les données à identifiant. */
	if (count_rows(mh_qt(db, SQL_PURGE_CORR_AGE, 1, vp, nullptr, I4), n, err, el) != 0)
		return -1;
	/* Historique des envois des notifications d'alerte (hub C seul, alertes_envois.h) : durée réglée
	 * par l'administrateur, 90 jours sans réglage, jamais plus que le plafond. */
	int32_t envois;
	bool envois_illisible;
	if (mh_db_envois_reglage(db, &envois, &envois_illisible, err, el) != 0)
		return -1;
	if (envois_illisible)
		mh_warn("historique des envois d'alerte : réglage illisible, %d jours appliqués", MH_ENVOIS_DEFAUT_JOURS);
	if (mh_db_envois_purger(db, mh_envois_jours(envois, cons.plafond), n, err, el) != 0)
		return -1;
	/* Demandes à l'assistant IA (hub C seul, conservation.h) : une demande restée « en cours » passe
	 * en échec ; le texte part après la durée réglée par l'administrateur (30 jours sans réglage,
	 * jamais plus que le plafond), la ligne quand ses chiffres ne servent plus au compte du mois. */
	int32_t ia;
	bool ia_illisible;
	uint64_t ia_abandons = 0, ia_textes = 0;
	if (mh_db_ia_demandes_reglage(db, &ia, &ia_illisible, err, el) != 0)
		return -1;
	if (ia_illisible)
		mh_warn("demandes à l'assistant IA : réglage illisible, %d jours appliqués", MH_IA_DEMANDES_DEFAUT_JOURS);
	if (mh_db_ia_demandes_abandonner(db, &ia_abandons, err, el) != 0 ||
	    mh_db_ia_demandes_purger(db, mh_ia_demandes_jours(ia, cons.plafond), &ia_textes, n, err, el) != 0)
		return -1;
	if (ia_abandons > 0)
		mh_info("assistant IA : %" PRIu64 " demande(s) restée(s) en cours passée(s) en échec", ia_abandons);
	if (ia_textes > 0)
		mh_info("assistant IA : texte de %" PRIu64 " demande(s) effacé (durée gardée dépassée)", ia_textes);
	int32_t days = cons.series, days_long = cons.longues;
	if (days < 1) {
		snprintf(err, el, "RETENTION_DAYS=%" PRId64 " : au moins 1 jour attendu, séries et sessions non purgées",
			 retention_days);
		return -1;
	}
	/* Bilan annuel des pages publiques (hub C seul, publiques_bilan.h) : trafic et sondes cumulés
	 * mois par mois AVANT leur purge, que la page /bilan soit allumée ou non (décision du
	 * 16/12/2026 : l'année reste complète le jour où elle est publiée). Le cumul ne garde que des
	 * sommes mensuelles (octets, sondes), aucune donnée personnelle. Un échec n'arrête pas la
	 * purge : le relevé dit la période réellement comptée. */
	char eb[200];
	if (mh_pub_cumul_mettre_a_jour(db, (int64_t)time(nullptr), (int64_t)days * 86400, eb, sizeof eb) != 0)
		mh_warn("bilan des pages publiques : cumul refusé (%s), purge continuée", eb);
	snprintf(d1, sizeof d1, "%" PRId32, days);
	snprintf(d4, sizeof d4, "%" PRId32, days_long);
	const char *v1[1] = {d1}, *v4[1] = {d4};
	/* Les journées UTC révolues partent par paire. La suppression à la
	 * seconde reste indispensable pour le jour entamé et la réserve. */
	PGresult *jours = mh_qt(db, "SELECT mesures_entretenir($1)", 1, v1, nullptr, I4);
	if (!mh_db_ok(jours))
		return dberr(jours, err, el);
	int64_t retires = mh_db_i64(jours, 0, 0);
	PQclear(jours);
	if (retires < 0)
		mh_warn("mesures : calendrier occupé, nouvel essai au passage suivant");
	else if (retires)
		mh_info("mesures : %" PRId64 " journée(s) retirée(s) en bloc", retires);
	/* for (table, col) in [...] : format! « DELETE FROM {table} WHERE {col} < … », un littéral par table */
	if (count_rows(mh_qt(db, SQL_PURGE_STREAM_QC, 1, v1, nullptr, I4), n, err, el) != 0 ||
	    count_rows(mh_qt(db, SQL_PURGE_ERROR_REPORTS, 1, v1, nullptr, I4), n, err, el) != 0 ||
	    count_rows(mh_qt(db, SQL_PURGE_TRAFFIC, 1, v1, nullptr, I4), n, err, el) != 0 ||
	    count_rows(mh_qt(db, SQL_PURGE_TELEMETRY, 1, v1, nullptr, I4), n, err, el) != 0 ||
	    (resume_ok && count_rows(mh_qt(db, SQL_PURGE_BASE_PPP, 1, v1, nullptr, I4), n, err, el) != 0) ||
	    count_rows(mh_qt(db, SQL_PURGE_BASE_RTK, 1, v1, nullptr, I4), n, err, el) != 0 ||
	    count_rows(mh_qt(db, SQL_PURGE_BASE_HYBRID, 1, v1, nullptr, I4), n, err, el) != 0 ||
	    count_rows(mh_qt(db, SQL_PURGE_BASE_NETWORK_HISTORY, 1, v1, nullptr, I4), n, err, el) != 0 ||
	    count_rows(mh_qt(db, SQL_PURGE_STREAM_SKY, 1, v1, nullptr, I4), n, err, el) != 0 ||
	    count_rows(mh_qt(db, SQL_PURGE_HOST_METRICS, 1, v1, nullptr, I4), n, err, el) != 0 ||
	    count_rows(mh_qt(db, SQL_PURGE_STATION_EVENTS, 1, v1, nullptr, I4), n, err, el) != 0 ||
	    count_rows(mh_qt(db, SQL_PURGE_SERVICE_PROBE_RESULTS, 1, v1, nullptr, I4), n, err, el) != 0)
		return -1;
	if (count_rows(mh_qt(db, "DELETE FROM sessions WHERE kind = 'client' AND ended_at < now() - make_interval(days => $1)",
			     1, v1, nullptr, I4),
		       n, err, el) != 0 ||
	    count_rows(mh_qt(db, "DELETE FROM sessions WHERE ended_at < now() - make_interval(days => $1)", 1, v4, nullptr,
			     I4),
		       n, err, el) != 0 ||
	    count_rows(mh_qt(db, "DELETE FROM alerts WHERE resolved_at < now() - make_interval(days => $1)", 1, v4, nullptr,
			     I4),
		       n, err, el) != 0 ||
	    count_rows(mh_qt(db, "DELETE FROM rover_flags WHERE closed_at < now() - make_interval(days => $1)", 1, v4,
			     nullptr, I4),
		       n, err, el) != 0)
		return -1;
	/* Résumé horaire du contrôle qualité (QC_DETAIL_DAYS) : seulement s'il laisse au moins un
	 * jour de résumés avant la purge générale. */
	bool bad;
	int32_t detail = mh_qc_detail_days(getenv("QC_DETAIL_DAYS"), &bad);
	if (bad)
		mh_warn("QC_DETAIL_DAYS illisible (entier de 0 à 36500 attendu) : contrôle qualité non résumé");
	else if (detail >= 1 && detail < days) {
		char dd[16];
		snprintf(dd, sizeof dd, "%" PRId32, detail);
		const char *vd[1] = {dd};
		if (count_rows(mh_qt(db, SQL_QC_RESUME_HORAIRE, 1, vd, nullptr, I4), n, err, el) != 0)
			return -1;
	}
	detail = mh_qc_detail_days(getenv("SKY_DETAIL_DAYS"), &bad);
	if (bad)
		mh_warn("SKY_DETAIL_DAYS illisible (entier de 0 à 36500 attendu) : ciel non résumé");
	else if (detail >= 1 && detail < days) {
		char dd[16];
		snprintf(dd, sizeof dd, "%" PRId32, detail);
		const char *vd[1] = {dd};
		if (count_rows(mh_qt(db, SQL_CIEL_RESUME_HORAIRE, 1, vd, nullptr, I4), n, err, el) != 0)
			return -1;
	}
	return 0;
}

int mh_privacy_check(mh_db *db, int64_t retention_days, mh_buf *out, char *err, size_t el)
{
	/* Hub C seul : la durée gardée des statistiques réglée dans le back-office remplace
	 * RETENTION_DAYS (conservation.h), comme pour la purge. */
	int32_t series;
	bool series_illisible;
	if (mh_db_conservation_series(db, &series, &series_illisible, err, el) != 0)
		return -1;
	retention_days = mh_conservation_r(retention_days, series);
	int32_t days;
	if (!mh_retention_interval_days(retention_days, 1, &days)) {
		mh_buf_putf(out, "RETENTION_DAYS=%" PRId64 " invalide (au moins 1 jour) : purge suspendue", retention_days);
		return 0;
	}
	int32_t track_h;
	mh_traces_origine track_o;
	bool track_ill;
	if (mh_db_traces_rovers(db, &track_h, &track_o, &track_ill, err, el) != 0)
		return -1;
	char th[16], d1[16];
	snprintf(th, sizeof th, "%" PRId32, track_h);
	snprintf(d1, sizeof d1, "%" PRId32, days);
	const char *v[2] = {th, d1};
	static const unsigned T[2] = {23, 23};
	PGresult *r = mh_qt(db, SQL_PRIVACY_CHECK, 2, v, nullptr, T);
	if (!mh_db_ok(r) || PQntuples(r) != 1)
		return dberr(r, err, el);
	int64_t gga = mh_db_i64(r, 0, 0), fine = mh_db_i64(r, 0, 1), old = mh_db_i64(r, 0, 2);
	PQclear(r);
	int k = 0;
	if (gga > 0)
		mh_buf_putf(out, "%s%" PRId64 " GGA de rover gardées au-delà de %" PRId32 " h", k++ ? " ; " : "", gga, track_h);
	if (fine > 0)
		mh_buf_putf(out, "%s%" PRId64 " sessions de rover terminées avec une position plus fine que 0,1°",
			    k++ ? " ; " : "", fine);
	if (old > 0)
		mh_buf_putf(out, "%s%" PRId64 " sessions de rover gardées au-delà de %" PRId64 " jours", k++ ? " ; " : "", old,
			    retention_days);
	return 0;
}
