/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * GET /api/v1/stats/flows, PROPRE AU HUB C (ROUTES_C_SEUL de tools/routes_rust.py ; le hub Rust
 * répond 404). Voir donnees_flux.h et docs/api.md.
 *
 * Réponse :
 *   {minutes,
 *    flows   : [{mountpoint, kind, rx_bytes, tx_bytes, rx_bps, tx_bps, clients_max}] : octets reçus
 *              par le hub (sources, amont) et envoyés (rovers, abonnés) sur la fenêtre, débits
 *              moyens en bit/s sur toute la fenêtre (minutes × 60 s), plus grand nombre de clients
 *              d'une minute ; triés par genre puis par nom,
 *    by_kind : [{kind, mountpoints, rx_bytes, tx_bytes, rx_bps, tx_bps}],
 *    total   : {rx_bytes, tx_bytes, rx_bps, tx_bps},
 *    sky     : {bases, bursts, conform_pct} : salves de messages RTCM analysées par mh-qc sur la
 *              fenêtre (table stream_sky, une ligne par minute et par base suivie) : bases vues,
 *              salves comptées et part (%, 1 décimale) des salves dont la suite de messages est la
 *              suite habituelle de leur base (pattern_share pondérée par le nombre de salves) ;
 *              conform_pct null sans salve}
 * Un point de montage sans ligne dans la fenêtre n'est pas rendu.
 */
#include <stdio.h>

#include "donnees_flux.h"
#include "outils_routes.h"

#include "mh_common.h"

#define SQL_FLUX                                                                                                      \
	"WITH t AS (SELECT mountpoint, sum(rx_bytes)::bigint AS rx, sum(tx_bytes)::bigint AS tx,"                     \
	"                  max(clients_max) AS cmax FROM traffic"                                                     \
	"            WHERE minute > now() - make_interval(mins => $1) GROUP BY mountpoint),"                          \
	" v AS (SELECT x->>'name' AS name FROM settings,"                                                             \
	"        jsonb_array_elements(CASE WHEN jsonb_typeof(value->'mountpoints') = 'array'"                         \
	"                                  THEN value->'mountpoints' ELSE '[]'::jsonb END) x"                        \
	"        WHERE key = 'caster:virtual' AND jsonb_typeof(x) = 'object'),"                                       \
	" k AS (SELECT t.*, CASE"                                                                                     \
	"   WHEN t.mountpoint = $2 OR t.mountpoint = $2 || ':vbsd' OR t.mountpoint IN (SELECT name FROM v)"           \
	"     THEN 'virtual'"                                                                                         \
	"   WHEN EXISTS (SELECT 1 FROM ssr_config c WHERE t.mountpoint IN (c.output_mountpoint, c.ginan_mountpoint,"  \
	"                c.eph_mountpoint)) THEN 'ssr'"                                                               \
	"   WHEN EXISTS (SELECT 1 FROM transform_rules r WHERE r.target_mount = t.mountpoint) THEN 'transformation'"  \
	"   WHEN EXISTS (SELECT 1 FROM bases b WHERE b.mountpoint = t.mountpoint) THEN 'base'"                        \
	"   ELSE 'other' END AS kind FROM t)"                                                                         \
	" SELECT json_build_object('minutes', $1,"                                                                    \
	"  'flows', COALESCE((SELECT json_agg(json_build_object('mountpoint', mountpoint, 'kind', kind,"              \
	"        'rx_bytes', rx, 'tx_bytes', tx, 'rx_bps', round(rx * 8.0 / ($1 * 60)), 'tx_bps',"                    \
	"        round(tx * 8.0 / ($1 * 60)), 'clients_max', cmax) ORDER BY kind, mountpoint) FROM k), '[]'::json),"  \
	"  'by_kind', COALESCE((SELECT json_agg(json_build_object('kind', kind, 'mountpoints', n, 'rx_bytes', rx,"   \
	"        'tx_bytes', tx, 'rx_bps', round(rx * 8.0 / ($1 * 60)), 'tx_bps', round(tx * 8.0 / ($1 * 60)))"       \
	"        ORDER BY kind) FROM (SELECT kind, count(*) AS n, sum(rx)::bigint AS rx, sum(tx)::bigint AS tx"       \
	"                              FROM k GROUP BY kind) g), '[]'::json),"                                        \
	"  'total', (SELECT json_build_object('rx_bytes', COALESCE(sum(rx), 0)::bigint,"                              \
	"        'tx_bytes', COALESCE(sum(tx), 0)::bigint, 'rx_bps', round(COALESCE(sum(rx), 0) * 8.0 / ($1 * 60)),"  \
	"        'tx_bps', round(COALESCE(sum(tx), 0) * 8.0 / ($1 * 60))) FROM k),"                                    \
	"  'sky', (SELECT json_build_object('bases', count(DISTINCT mountpoint),"                                     \
	"        'bursts', COALESCE(sum(n), 0)::bigint,"                                                              \
	"        'conform_pct', round((sum(n * share) * 100 / NULLIF(sum(n), 0))::numeric, 1))"                       \
	"     FROM (SELECT mountpoint, COALESCE((suite->>'bursts')::float8, 0) AS n,"                                 \
	"                  COALESCE((suite->>'pattern_share')::float8, 0) AS share FROM stream_sky"                   \
	"            WHERE at > now() - make_interval(mins => $1)) s))"

/* GET /api/v1/stats/flows */
void mh_h_c_seul_stats_flows(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	int64_t minutes;
	if (mh_auth_user(c, db, &u) != 0)
		goto fin;
	if (mh_flux_params_lire(c, &minutes) == 0 && mh_staff(c, &u)) {
		char m[32];
		snprintf(m, sizeof m, "%lld", (long long)minutes);
		const char *vbs = c->app->cfg.vbs_mountpoint ? c->app->cfg.vbs_mountpoint : "";
		const char *v[2] = {m, vbs};
		static const unsigned t[2] = {MH_OID_INT4, MH_OID_TEXT};
		mh_json_reply(c, mh_qt(db, SQL_FLUX, 2, v, nullptr, t));
	}
	mh_user_free(&u);
fin:
	mh_db_release(c->app->db, db);
}
