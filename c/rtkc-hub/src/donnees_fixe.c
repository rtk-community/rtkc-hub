/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * GET /api/v1/rovers/stats?hours=&max_km= : variante PROPRE AU HUB C (voir
 * donnees_fixe.h et docs/api.md). Même requête que celle du hub Rust
 * (SQL_ROVERS_STATS, api/rovers.rs : stats), sauf :
 *   - fenêtre en heures ($3, secondes) : sessions actives pendant la fenêtre ;
 * durée `dur_s` et temps par qualité multipliés par la part de la session
 * passée dans la fenêtre (`f`) ; points GGA de la carte et signalements pris
 * dans la fenêtre ;
 *   - distance ($4, km) : sessions dont la distance à la base est connue et
 * inférieure ; signalements par adresse exclus ;
 *   - champs `window_hours` et `max_km` en plus, `days` null avec une fenêtre
 * en heures.
 * Carte de chaleur : même résultat que la forme du Rust, récrite pour aller plus vite
 * (rovers_carte_sql.h).
 */
#include <stdio.h>

#include "donnees_fixe.h"
#include "outils_routes.h"
#include "rovers_carte_sql.h"

#include "mh_common.h"

#define FIXE_FENETRE                                                                                                   \
	"CASE WHEN $3::float8 IS NULL THEN make_interval(days => $1) ELSE "                                            \
	"make_interval(secs => $3) END"

/* Sessions retenues (tables et conditions de rs0). */
#define FIXE_DE                                                                                                        \
	" FROM sessions s JOIN rover_sessions r ON r.session_id = s.id"                                                \
	" WHERE s.kind = 'client'"                                                                                     \
	" AND CASE WHEN $3::float8 IS NULL THEN s.started_at > now() - "                                               \
	"make_interval(days => $1)"                                                                                    \
	" ELSE s.started_at <= now() AND COALESCE(s.ended_at, now()) > now() - "                                       \
	"make_interval(secs => $3) END"                                                                                \
	" AND ($2::text IS NULL OR s.mountpoint = $2 OR s.virtual_mountpoint = $2)"                                    \
	" AND ($4::float8 IS NULL OR s.distance_km < $4)"

#define FIXE_RS                                                                                                        \
	"WITH rs0 AS ("                                                                                                \
	" SELECT s.id, s.ip, s.started_at, COALESCE(s.ended_at, now()) AS ended,"                                      \
	" COALESCE(s.virtual_mountpoint, s.mountpoint) AS served, s.distance_km,"                                      \
	" extract(epoch FROM COALESCE(s.ended_at, now()) - s.started_at) AS "                                          \
	"dur_tot,"                                                                                                     \
	" CASE WHEN $3::float8 IS NULL THEN extract(epoch FROM "                                                       \
	"COALESCE(s.ended_at, now()) - s.started_at)"                                                                  \
	" ELSE extract(epoch FROM COALESCE(s.ended_at, now())"                                                         \
	" - GREATEST(s.started_at, now() - make_interval(secs => $3))) END AS "                                        \
	"dur_s,"                                                                                                       \
	" r.dominant_class, r.software, r.ttff_s, r.time_fix_s, r.time_float_s, "                                      \
	"r.time_dgnss_s, r.time_single_s,"                                                                             \
	" r.fix_losses, r.distance_max_km, r.gga_count" FIXE_DE "),"                                                  \
	" rs AS ("                                                                                                     \
	" SELECT id, ip, started_at, ended, served, distance_km, dur_s, "                                              \
	"dominant_class, software, ttff_s,"                                                                            \
	" time_fix_s * f AS time_fix_s, time_float_s * f AS time_float_s, "                                            \
	"time_dgnss_s * f AS time_dgnss_s,"                                                                            \
	" time_single_s * f AS time_single_s, fix_losses, distance_max_km, "                                           \
	"gga_count"                                                                                                    \
	" FROM (SELECT *, CASE WHEN dur_tot > 0 THEN LEAST(1, GREATEST(0, dur_s / "                                    \
	"dur_tot))::float8 ELSE 1 END AS f"                                                                            \
	" FROM rs0) x)"

#define SQL_FIXE_A                                                                                                     \
	FIXE_RS                                                                                                        \
	"SELECT json_build_object("                                                                                    \
	" 'days', CASE WHEN $3::float8 IS NULL THEN $1 END, 'mountpoint', $2::text,"                                   \
	" 'window_hours', ($3::float8 / 3600)::int, 'max_km', $4::float8,"                                             \
	" 'sessions', (SELECT count(*) FROM rs),"                                                                      \
	" 'distinct_ips', (SELECT count(DISTINCT ip) FROM rs),"                                                        \
	" 'hours', (SELECT round((COALESCE(sum(dur_s), 0) / 3600)::numeric, 1) "                                       \
	"FROM rs),"                                                                                                    \
	" 'fix_pct', (SELECT round((100 * sum(time_fix_s) / NULLIF(sum(time_fix_s "                                    \
	"+ time_float_s + time_dgnss_s + time_single_s), 0))::numeric, 1) FROM rs),"                                   \
	" 'ttff_median_s', (SELECT round(percentile_cont(0.5) WITHIN GROUP (ORDER "                                    \
	"BY ttff_s)::numeric, 1) FROM rs WHERE ttff_s IS NOT NULL),"                                                   \
	" 'quality_hours', (SELECT json_build_object('fix', round((sum(time_fix_s) "                                   \
	"/ 3600)::numeric, 2), 'float', round((sum(time_float_s) / 3600)::numeric, "                                   \
	"2),"                                                                                                          \
	" 'dgnss', round((sum(time_dgnss_s) / 3600)::numeric, 2), 'single', "                                          \
	"round((sum(time_single_s) / 3600)::numeric, 2)) FROM rs),"                                                    \
	" 'by_class', COALESCE((SELECT json_agg(c ORDER BY c.sessions DESC) FROM ("                                    \
	" SELECT dominant_class AS class, count(*) AS sessions, round((sum(dur_s) "                                    \
	"/ 3600)::numeric, 1) AS hours FROM rs GROUP BY 1) c), '[]'::json),"                                           \
	" 'by_software', COALESCE((SELECT json_agg(c ORDER BY c.sessions DESC) "                                       \
	"FROM ("                                                                                                       \
	" SELECT COALESCE(software, 'inconnu') AS software, count(*) AS sessions "                                     \
	"FROM rs GROUP BY 1 ORDER BY 2 DESC LIMIT 15) c), '[]'::json))"

#define SQL_FIXE_B                                                                                                     \
	FIXE_RS                                                                                                        \
	"SELECT json_build_object("                                                                                    \
	" 'by_base', COALESCE((SELECT json_agg(b ORDER BY b.sessions DESC) FROM ("                                     \
	" SELECT served AS mountpoint, count(*) AS sessions, round((sum(dur_s) / "                                     \
	"3600)::numeric, 1) AS hours,"                                                                                 \
	" round((100 * sum(time_fix_s) / NULLIF(sum(time_fix_s + time_float_s + "                                      \
	"time_dgnss_s + time_single_s), 0))::numeric, 1) AS fix_pct,"                                                  \
	" round(percentile_cont(0.5) WITHIN GROUP (ORDER BY ttff_s)::numeric, 1) "                                     \
	"AS ttff_median_s,"                                                                                            \
	" round(percentile_cont(0.5) WITHIN GROUP (ORDER BY distance_km)::numeric, "                                   \
	"1) AS distance_median_km,"                                                                                    \
	" sum(fix_losses) AS fix_losses"                                                                               \
	" FROM rs WHERE served IS NOT NULL GROUP BY served ORDER BY count(*) DESC "                                    \
	"LIMIT 50) b), '[]'::json),"                                                                                   \
	" 'distance_histogram', COALESCE((SELECT json_agg(h ORDER BY h.lo) FROM ("                                     \
	" SELECT CASE WHEN distance_km < 5 THEN 0 WHEN distance_km < 10 THEN 5 "                                       \
	"WHEN distance_km < 20 THEN 10"                                                                                \
	" WHEN distance_km < 35 THEN 20 WHEN distance_km < 50 THEN 35 ELSE 50 END "                                    \
	"AS lo, count(*) AS sessions"                                                                                  \
	" FROM rs WHERE distance_km IS NOT NULL GROUP BY 1) h), '[]'::json),"                                          \
	" 'by_hour_utc', COALESCE((SELECT json_agg(h ORDER BY h.hour) FROM ("                                          \
	" SELECT extract(hour FROM started_at AT TIME ZONE 'UTC')::int AS hour, "                                      \
	"count(*) AS sessions FROM rs GROUP BY 1) h), '[]'::json),"                                                    \
	" 'flags', COALESCE((SELECT json_agg(f ORDER BY f.n DESC) FROM ("                                              \
	" SELECT code, count(*) AS n FROM rover_flags"                                                                 \
	" WHERE opened_at > now() - " FIXE_FENETRE ""                                                                  \
	" AND (session_id IN (SELECT id FROM rs) OR ($2::text IS NULL AND "                                            \
	"$4::float8 IS NULL AND session_id IS NULL))"                                                                  \
	" GROUP BY code) f), '[]'::json))"

/* Carte de chaleur, à part (texte trop long pour SQL_FIXE_B) : même résultat que l'ancienne forme
 * (round(…::numeric, 1), count(DISTINCT session_id) sur les points des sessions de rs), récrite
 * pour aller plus vite (rovers_carte_sql.h) ; sessions reprises des conditions de rs0. */
#define SQL_FIXE_C                                                                                                     \
	"SELECT json_build_object('heatmap', "                                                                         \
	MH_CARTE_SQL("SELECT s.id" FIXE_DE, " AND ($3::float8 IS NULL OR g.at > now() - make_interval(secs => $3))")   \
	")"

void mh_fixe_repondre(mh_ctx *c, mh_db *db, int64_t jours, const char *mountpoint, const mh_fixe_params *p)
{
	char d[32], s[32], k[64];
	snprintf(d, sizeof d, "%lld", (long long)jours);
	snprintf(s, sizeof s, "%lld", (long long)(p->heures * 3600));
	snprintf(k, sizeof k, "%.17g", p->max_km);
	const char *v[4] = {d, mountpoint, p->a_heures ? s : nullptr, p->a_km ? k : nullptr};
	static const unsigned t[4] = {MH_OID_INT4, MH_OID_TEXT, MH_OID_FLOAT8, MH_OID_FLOAT8};
	json_t *a = mh_json_cell(c, mh_qt(db, SQL_FIXE_A, 4, v, nullptr, t));
	if (!a)
		return;
	for (int i = 0; i < 2; i++) { /* suite de la réponse, puis la carte de chaleur */
		json_t *b = mh_json_cell(c, i == 0 ? mh_qt(db, SQL_FIXE_B, 4, v, nullptr, t)
						   : mh_qt(db, SQL_FIXE_C, 4, v, nullptr, t));
		if (!b) {
			json_decref(a);
			return;
		}
		if (json_object_update(a, b) != 0) {
			json_decref(a);
			json_decref(b);
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
			return;
		}
		json_decref(b);
	}
	mh_resp_json(c, 200, a);
}
