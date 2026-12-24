/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Rapport de qualité journalier d'une base : base de données (voir rapport_qualite_db.h). Ne lit que
 * des mesures de bases (stream_qc, stream_sky, base_ppp, alerts, host_metrics), jamais un rover.
 */
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "rapport_qualite_db.h"

#include "conservation_db.h"
#include "log.h"

static int dberr(PGresult *r, char *err, size_t el)
{
	snprintf(err, el, "%s", r ? PQresultErrorMessage(r) : "base injoignable");
	PQclear(r);
	return -1;
}

static double reel(const PGresult *r, int i, int c)
{
	return PQgetisnull(r, i, c) ? NAN : strtod(PQgetvalue(r, i, c), nullptr);
}

/* Somme absente : 0. */
static double somme(const PGresult *r, int i, int c)
{
	double v = reel(r, i, c);
	return isfinite(v) ? v : 0;
}

int mh_db_rq_reglage(mh_db *db, mh_rq_reglage *g, bool *illisible, char *err, size_t el)
{
	*g = (mh_rq_reglage){0};
	*illisible = false;
	const char *v[1] = {MH_RQ_CLE};
	PGresult *r = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	if (!mh_db_ok(r))
		return dberr(r, err, el);
	if (PQntuples(r) > 0)
		*illisible = PQgetisnull(r, 0, 0) ||
			     !mh_rq_reglage_lire(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0), g);
	PQclear(r);
	return 0;
}

/* Une fenêtre est datée de sa fin : elle appartient à la minute où elle commence. */
static int lire_minutes(mh_db *db, const char *const *v, mh_rq_jour *j, char *err, size_t el)
{
	PGresult *r = mh_q(
	    db,
	    "SELECT floor(extract(epoch FROM q.debut - d.d0) / 60)::int, sum(q.window_s),"
	    " sum(q.window_s) FILTER (WHERE q.frames = 0), max(q.latency_ms_avg) FILTER (WHERE q.frames > 0),"
	    " max(q.crc_errors::float8 / q.frames) FILTER (WHERE q.frames > 0), min(q.score) FILTER (WHERE q.frames > 0),"
	    /* mh-qc recalcule l'écart sur la dernière position reçue, même très ancienne : il ne vaut que si la
	     * 1005 (ou 1006) arrive encore. */
	    " max(q.pos_dev_m) FILTER (WHERE q.frames > 0 AND q.has_1005),"
	    " bool_or(COALESCE(jsonb_typeof(q.health_detail->'resume_horaire_hub') = 'object', false))"
	    " FROM (SELECT $2::date::timestamp AT TIME ZONE 'UTC' AS d0,"
	    "              ($2::date + 1)::timestamp AT TIME ZONE 'UTC' AS d1) d"
	    " JOIN LATERAL (SELECT s.*, CASE WHEN jsonb_typeof(s.health_detail->'resume_horaire_hub') = 'object'"
	    "    THEN s.at ELSE s.at - make_interval(secs => s.window_s) END AS debut FROM stream_qc s"
	    "    WHERE s.mountpoint = $1 AND s.at >= d.d0 AND s.at < d.d1 + interval '1 minute') q"
	    "   ON q.debut >= d.d0 AND q.debut < d.d1"
	    " GROUP BY 1",
	    2, v, nullptr);
	if (!mh_db_ok(r))
		return dberr(r, err, el);
	for (int i = 0; i < PQntuples(r); i++) {
		int64_t m = mh_db_i64(r, i, 0);
		if (m < 0 || m >= MH_RQ_MINUTES)
			continue;
		mh_rq_minute *x = &j->m[m];
		x->couvert_s = (uint16_t)fmin(somme(r, i, 1), UINT16_MAX);
		x->muet_s = (uint16_t)fmin(somme(r, i, 2), UINT16_MAX);
		x->latence_ms = reel(r, i, 3);
		x->crc = reel(r, i, 4);
		x->score = reel(r, i, 5);
		x->ecart_m = reel(r, i, 6);
		j->resume = j->resume || mh_db_bool(r, i, 7);
	}
	PQclear(r);
	return 0;
}

/* Minutes entières de silence prouvé par une alerte ouverte (base locale sans source connectée, ou flux
 * que le contrôle qualité n'arrive pas à lire). Il faut que le hub ait été en marche cette minute-là
 * (relevé de la machine, ou contrôle d'une autre base), et que ni son caster ni son contrôle qualité
 * n'aient été en panne : sinon la minute reste « non mesurée ». */
static int lire_silences(mh_db *db, const char *const *v, mh_rq_jour *j, char *err, size_t el)
{
	PGresult *r = mh_q(
	    db,
	    "WITH d AS (SELECT $2::date::timestamp AT TIME ZONE 'UTC' AS d0,"
	    "                  ($2::date + 1)::timestamp AT TIME ZONE 'UTC' AS d1),"
	    " a AS (SELECT key, opened_at, COALESCE(resolved_at, 'infinity') AS fin FROM alerts, d"
	    "        WHERE key IN ('base:silent:' || $1::text, 'qc:unreachable:' || $1::text, 'caster:down', 'hub:qc_stalled')"
	    "          AND opened_at < d.d1 AND COALESCE(resolved_at, 'infinity') > d.d0),"
	    " m AS (SELECT g AS i, d.d0 + g * interval '1 minute' AS t FROM d, generate_series(0, 1439) g)"
	    " SELECT m.i FROM m"
	    "  WHERE EXISTS (SELECT 1 FROM a WHERE key LIKE '%:' || $1::text AND opened_at <= m.t"
	    "                 AND fin >= m.t + interval '1 minute')"
	    "    AND NOT EXISTS (SELECT 1 FROM a WHERE key IN ('caster:down', 'hub:qc_stalled')"
	    "                     AND opened_at < m.t + interval '1 minute' AND fin > m.t)"
	    "    AND (EXISTS (SELECT 1 FROM host_metrics h WHERE h.at >= m.t AND h.at < m.t + interval '1 minute')"
	    "      OR EXISTS (SELECT 1 FROM stream_qc q WHERE q.at >= m.t AND q.at < m.t + interval '1 minute'"
	    "                  AND q.mountpoint <> $1))",
	    2, v, nullptr);
	if (!mh_db_ok(r))
		return dberr(r, err, el);
	for (int i = 0; i < PQntuples(r); i++) {
		int64_t m = mh_db_i64(r, i, 0);
		if (m >= 0 && m < MH_RQ_MINUTES)
			j->m[m].hors_ligne = true;
	}
	PQclear(r);
	return 0;
}

/* Multitrajet : moyenne quadratique de l'heure par constellation, puis la PIRE constellation. */
static int lire_signal(mh_db *db, const char *const *v, mh_rq_jour *j, char *err, size_t el)
{
	PGresult *r = mh_q(
	    db,
	    "WITH d AS (SELECT $2::date::timestamp AT TIME ZONE 'UTC' AS d0,"
	    "                  ($2::date + 1)::timestamp AT TIME ZONE 'UTC' AS d1),"
	    " s AS (SELECT floor(extract(epoch FROM y.at - make_interval(secs => y.window_s) - d.d0) / 3600)::int AS h,"
	    "              y.window_s, y.suite->'sigqc' AS q FROM d JOIN stream_sky y ON y.mountpoint = $1"
	    "               AND y.at >= d.d0 AND y.at < d.d1 + interval '10 minutes'"
	    "         WHERE jsonb_typeof(y.suite->'sigqc'->'mp_rms_sys_m') = 'object'"
	    "           AND jsonb_typeof(y.suite->'sigqc'->'slips') = 'number' AND jsonb_typeof(y.suite->'sigqc'->'phases') = 'number'"
	    "           AND jsonb_typeof(y.suite->'sigqc'->'observed') = 'number'"
	    "           AND jsonb_typeof(y.suite->'sigqc'->'expected') = 'number'),"
	    " g AS (SELECT h, sqrt(avg(x * x)) AS mp FROM (SELECT s.h, e.key,"
	    "              CASE WHEN jsonb_typeof(e.value) = 'number' THEN e.value::text::float8 END AS x"
	    "              FROM s, jsonb_each(s.q->'mp_rms_sys_m') e) k GROUP BY h, key)"
	    " SELECT s.h, sum(s.window_s) / 60.0, (SELECT max(g.mp) FROM g WHERE g.h = s.h),"
	    " sum((s.q->>'slips')::float8), sum((s.q->>'phases')::float8),"
	    " sum((s.q->>'observed')::float8), sum((s.q->>'expected')::float8)"
	    " FROM s WHERE s.h BETWEEN 0 AND 23 AND (s.q->>'phases')::float8 > 0 AND (s.q->>'expected')::float8 > 0"
	    " GROUP BY s.h",
	    2, v, nullptr);
	if (!mh_db_ok(r))
		return dberr(r, err, el);
	for (int i = 0; i < PQntuples(r); i++) {
		int64_t h = mh_db_i64(r, i, 0);
		if (h < 0 || h >= MH_RQ_HEURES)
			continue;
		j->s[h] = (mh_rq_signal){.minutes = somme(r, i, 1),
					 .multitrajet_m = reel(r, i, 2),
					 .sauts = somme(r, i, 3),
					 .phases = somme(r, i, 4),
					 .observees = somme(r, i, 5),
					 .attendues = somme(r, i, 6)};
	}
	PQclear(r);
	return 0;
}

/* Même choix de solutions et mêmes médianes que la surveillance des bases (SQL_WATCH_RUN_ONCE). */
static int lire_ppp(mh_db *db, const char *const *v, mh_rq_jour *j, char *err, size_t el)
{
	PGresult *r = mh_q(
	    db,
	    "SELECT extract(hour FROM at AT TIME ZONE 'UTC')::int, count(*),"
	    " percentile_cont(0.5) WITHIN GROUP (ORDER BY sqrt(de*de + dn*dn)), percentile_cont(0.5) WITHIN GROUP (ORDER BY du),"
	    " avg(CASE WHEN sqrt(de*de + dn*dn) > $3::float8 OR abs(du) > $3::float8 THEN 1.0 ELSE 0.0 END)"
	    " FROM base_ppp WHERE mountpoint = $1 AND at >= $2::date::timestamp AT TIME ZONE 'UTC'"
	    " AND at < ($2::date + 1)::timestamp AT TIME ZONE 'UTC'"
	    " AND fixed AND de IS NOT NULL AND sigma_u IS NOT NULL AND sigma_u < 0.05 GROUP BY 1",
	    3, v, nullptr);
	if (!mh_db_ok(r))
		return dberr(r, err, el);
	for (int i = 0; i < PQntuples(r); i++) {
		int64_t h = mh_db_i64(r, i, 0);
		if (h < 0 || h >= MH_RQ_HEURES)
			continue;
		j->p[h] = (mh_rq_ppp){.n = (int32_t)mh_db_i64(r, i, 1),
				      .horizontal_m = reel(r, i, 2),
				      .vertical_m = reel(r, i, 3),
				      .part = reel(r, i, 4)};
	}
	PQclear(r);
	return 0;
}

static int figer(mh_db *db, const char *const *v, const mh_rq_jour *j, const mh_rq_seuils *s, char *err, size_t el)
{
	mh_rq_rapport rap;
	mh_rq_juger(j, s, &rap);
	json_t *doc = mh_rq_json(&rap);
	char *txt = doc ? json_dumps(doc, JSON_COMPACT) : nullptr;
	json_decref(doc);
	if (!txt) {
		snprintf(err, el, "mémoire");
		return -1;
	}
	const char *w[4] = {v[0], v[1], mh_rq_etat_nom(rap.verdict), txt};
	/* Base supprimée pendant le calcul : rien n'est écrit. */
	PGresult *r = mh_q(db,
			   "INSERT INTO base_quality_daily (mountpoint, day, verdict, report)"
			   " SELECT mountpoint, $2::date, $3, $4::jsonb FROM bases WHERE mountpoint = $1"
			   " ON CONFLICT (mountpoint, day) DO NOTHING",
			   4, w, nullptr);
	free(txt);
	if (!mh_db_ok(r))
		return dberr(r, err, el);
	PQclear(r);
	return 0;
}

static int purger(mh_db *db, const mh_config *cfg, char *err, size_t el)
{
	mh_conservation cons;
	int32_t reglage;
	bool illisible;
	if (mh_db_conservation(db, cfg->retention_days, &cons, &reglage, &illisible, err, el) != 0)
		return -1;
	char jours[16];
	snprintf(jours, sizeof jours, "%" PRId32, cons.plafond);
	const char *v[1] = {jours};
	PGresult *r = mh_q(db, "DELETE FROM base_quality_daily WHERE day < (now() AT TIME ZONE 'UTC')::date - $1::int", 1, v,
			   nullptr);
	if (!mh_db_ok(r))
		return dberr(r, err, el);
	PQclear(r);
	return 0;
}

int mh_db_rq_passage(mh_db *db, const mh_config *cfg, uint64_t *ecrits, char *err, size_t el)
{
	*ecrits = 0;
	if (purger(db, cfg, err, el) != 0)
		return -1;
	mh_rq_reglage g;
	bool illisible;
	if (mh_db_rq_reglage(db, &g, &illisible, err, el) != 0)
		return -1;
	if (illisible)
		mh_warn("rapports de qualité : réglage illisible, rapports éteints");
	if (!g.enabled)
		return 0;
	/* Mêmes bases que le contrôle qualité (qc_main.c), quarantaine comprise : elle n'est plus
	 * contrôlée, son rapport dit « ne peut pas juger ». */
	char jours[16];
	snprintf(jours, sizeof jours, "%d", (int)MH_RQ_RATTRAPAGE_J);
	const char *vl[2] = {g.depuis, jours};
	PGresult *l = mh_q(db,
			   "SELECT b.mountpoint, d.day::date::text, b.ref_x IS NOT NULL AND b.ref_y IS NOT NULL AND b.ref_z IS NOT NULL,"
			   " b.ppp_enabled, COALESCE((SELECT move_warn_m FROM watch_config WHERE id = 1), 0.05)"
			   " FROM generate_series(greatest($1::date - 1, (now() AT TIME ZONE 'UTC')::date - $2::int)::timestamp,"
			   "                      ((now() AT TIME ZONE 'UTC' - interval '5 minutes')::date - 1)::timestamp,"
			   "                      interval '1 day') d(day)"
			   " JOIN bases b ON b.state <> 'archived' AND (b.qc_enabled OR b.origin = 'local')"
			   "  AND b.created_at < (d.day + interval '1 day') AT TIME ZONE 'UTC'"
			   " WHERE NOT EXISTS (SELECT 1 FROM base_quality_daily q WHERE q.mountpoint = b.mountpoint AND q.day = d.day::date)"
			   " ORDER BY d.day, b.mountpoint",
			   2, vl, nullptr);
	if (!mh_db_ok(l))
		return dberr(l, err, el);
	mh_rq_jour *j = PQntuples(l) > 0 ? malloc(sizeof *j) : nullptr;
	if (PQntuples(l) > 0 && !j) {
		PQclear(l);
		snprintf(err, el, "mémoire");
		return -1;
	}
	int rc = 0;
	for (int i = 0; i < PQntuples(l) && rc == 0; i++) {
		mh_rq_jour_vide(j);
		j->reference = mh_db_bool(l, i, 2);
		j->ppp_actif = mh_db_bool(l, i, 3);
		const char *v[3] = {PQgetvalue(l, i, 0), PQgetvalue(l, i, 1), PQgetvalue(l, i, 4)};
		mh_rq_seuils s = {.latence_ms = cfg->latency_warn_ms,
				  .annoncee_m = cfg->position_warn_m,
				  .deplacement_m = strtod(v[2], nullptr)};
		if (lire_minutes(db, v, j, err, el) != 0 || lire_silences(db, v, j, err, el) != 0 ||
		    lire_signal(db, v, j, err, el) != 0 || lire_ppp(db, v, j, err, el) != 0 || figer(db, v, j, &s, err, el) != 0)
			rc = -1;
		else
			++*ecrits;
	}
	free(j);
	PQclear(l);
	return rc;
}
