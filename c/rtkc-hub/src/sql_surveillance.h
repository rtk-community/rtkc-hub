/* SPDX-License-Identifier: AGPL-3.0-or-later
 * SQL_WATCH_RUN_ONCE avec les deux agrégats historiques de la migration 0203.
 * Écart volontaire au Rust figé : part des rejets sur tous les candidats des dix minutes.
 * Outils de comparaison dans tools/essai_surveillance_heures.py. */
#ifndef MH_SQL_SURVEILLANCE_H
#define MH_SQL_SURVEILLANCE_H
#define SQL_SURVEILLANCE \
	"SELECT b.mountpoint, b.state, b.origin, b.owner_id, " \
	"CASE WHEN b.last_seen_at IS NULL THEN NULL ELSE extract(epoch FROM now() - b.last_seen_at)::float8 END AS silent_s, " \
	"(SELECT count(*) FROM sessions s WHERE s.kind = 'source' AND s.mountpoint = b.mountpoint AND s.started_at > now() - interval '1 hour') ::bigint AS reconnects_1h, " \
	"(SELECT q.pos_dev_m FROM stream_qc q WHERE q.mountpoint = b.mountpoint ORDER BY q.at DESC LIMIT 1) AS pos1005_dev_m, " \
	"(SELECT avg(latency_ms_avg) FROM stream_qc q WHERE q.mountpoint = b.mountpoint AND q.at > now() - interval '10 minutes') ::float8 AS latency_ms, " \
	"hist.latence AS latency_ms_24h, " \
	"(SELECT sum(crc_errors)::float8 / NULLIF(sum(frames) + sum(crc_errors), 0) FROM stream_qc q WHERE q.mountpoint = b.mountpoint AND q.at > now() - interval '10 minutes') ::float8 AS crc_ratio, " \
	"(SELECT CASE WHEN sum(window_s) > 0 AND EXISTS (SELECT 1 FROM stream_qc o WHERE o.mountpoint = b.mountpoint AND o.at > now() - interval '24 hours' AND o.epochs > 0) " \
	"THEN greatest(0, 1 - sum(epochs)::float8 / sum(window_s)) END FROM stream_qc q WHERE q.mountpoint = b.mountpoint AND q.at > now() - interval '10 minutes' AND q.frames > 0) ::float8 AS epoch_gap_ratio, " \
	"(SELECT avg((SELECT sum(v::text::float8) FROM jsonb_each(q.sats) kv(k, v))) FROM stream_qc q WHERE q.mountpoint = b.mountpoint AND q.at > now() - interval '10 minutes' AND q.frames > 0) ::float8 AS sats, " \
	"hist.satellites AS sats_24h, " \
	"p.n AS ppp_n, p.dh_med AS ppp_dh_med, p.du_med AS ppp_du_med, p.off_ratio AS ppp_off_ratio, pp.dh_prev AS ppp_dh_prev, " \
	"k.n AS rtk_n, k.dh_med AS rtk_dh_med, k.du_med AS rtk_du_med, k.off_ratio AS rtk_off_ratio, kp.dh_prev AS rtk_dh_prev, " \
	"(SELECT count(*) FROM base_rtk_links l WHERE l.mountpoint = b.mountpoint)::bigint AS rtk_links, " \
	"nw.verdict AS net_verdict, nw.de AS net_de, nw.dn AS net_dn, nw.du AS net_du, nw.n_obs AS net_n, nw.identifiable AS net_identifiable " \
	"FROM bases b CROSS JOIN LATERAL watch_historique(b.mountpoint,now()) hist " \
	"LEFT JOIN base_network nw ON nw.mountpoint = b.mountpoint AND nw.updated_at > now() - interval '5 minutes' " \
	"LEFT JOIN LATERAL ( " \
	"SELECT count(*)::bigint AS n, " \
	"percentile_cont(0.5) WITHIN GROUP (ORDER BY sqrt(de*de + dn*dn)) ::float8 AS dh_med, " \
	"percentile_cont(0.5) WITHIN GROUP (ORDER BY du) ::float8 AS du_med, " \
	"avg(CASE WHEN sqrt(de*de + dn*dn) > $2 OR abs(du) > $2 THEN 1.0 ELSE 0.0 END)::float8 AS off_ratio " \
	"FROM base_ppp x WHERE x.mountpoint = b.mountpoint AND x.fixed AND x.de IS NOT NULL " \
	"AND x.sigma_u IS NOT NULL AND x.sigma_u < 0.05 AND x.at > now() - make_interval(mins => $1) " \
	") p ON true " \
	"LEFT JOIN LATERAL ( " \
	"SELECT percentile_cont(0.5) WITHIN GROUP (ORDER BY sqrt(de*de + dn*dn)) ::float8 AS dh_prev " \
	"FROM base_ppp x WHERE x.mountpoint = b.mountpoint AND x.fixed AND x.de IS NOT NULL " \
	"AND x.at BETWEEN now() - interval '24 hours' - make_interval(mins => $1) AND now() - interval '24 hours' " \
	") pp ON true " \
	"LEFT JOIN LATERAL ( " \
	"SELECT count(*)::bigint AS n, " \
	"percentile_cont(0.5) WITHIN GROUP (ORDER BY sqrt(de*de + dn*dn))::float8 AS dh_med, " \
	"percentile_cont(0.5) WITHIN GROUP (ORDER BY du)::float8 AS du_med, " \
	"avg(CASE WHEN sqrt(de*de + dn*dn) > $2 OR abs(du) > $2 THEN 1.0 ELSE 0.0 END)::float8 AS off_ratio " \
	"FROM base_rtk x WHERE x.mountpoint = b.mountpoint AND x.fixed AND x.de IS NOT NULL " \
	"AND x.reference = (SELECT reference FROM base_rtk_state s WHERE s.mountpoint = b.mountpoint) " \
	"AND x.sigma_u IS NOT NULL AND x.sigma_u < 0.03 AND x.at > now() - make_interval(mins => $1) " \
	") k ON true " \
	"LEFT JOIN LATERAL ( " \
	"SELECT percentile_cont(0.5) WITHIN GROUP (ORDER BY sqrt(de*de + dn*dn))::float8 AS dh_prev " \
	"FROM base_rtk x WHERE x.mountpoint = b.mountpoint AND x.fixed AND x.de IS NOT NULL " \
	"AND x.reference = (SELECT reference FROM base_rtk_state s WHERE s.mountpoint = b.mountpoint) " \
	"AND x.at BETWEEN now() - interval '24 hours' - make_interval(mins => $1) AND now() - interval '24 hours' " \
	") kp ON true " \
	"WHERE b.state IN ('active', 'degraded', 'quarantine') AND (b.origin = 'local' OR b.qc_enabled OR b.ppp_enabled OR b.rtk_enabled) "
#endif
