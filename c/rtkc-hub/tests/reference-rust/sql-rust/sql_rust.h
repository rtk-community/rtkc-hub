/* Produit par tools/sql_rust_extract.py depuis le hub Rust : texte identique, caractère
 * pour caractère, à ce que le Rust envoie à PostgreSQL. Ne pas modifier à la main. */
#ifndef MH_SQL_RUST_H
#define MH_SQL_RUST_H

/* api/bases.rs : qc_series */
#define SQL_QC_SERIES \
	"SELECT COALESCE(json_agg(t ORDER BY t.at), '[]'::json) FROM (\n" \
	"           SELECT to_timestamp(floor(extract(epoch FROM at) / $3) * $3) AS at,\n" \
	"                  round(avg(score)) AS score, avg(latency_ms_avg) AS latency_ms, max(latency_ms_max) AS latency_ms_max,\n" \
	"                  sum(bytes) AS bytes, sum(frames) AS frames, sum(crc_errors) AS crc_errors, avg(pos_dev_m) AS pos_dev_m,\n" \
	"                  (array_agg(sats ORDER BY at DESC))[1] AS sats, (array_agg(bands ORDER BY at DESC))[1] AS bands\n" \
	"             FROM stream_qc WHERE mountpoint = $1 AND at > now() - make_interval(secs => $2)\n" \
	"             GROUP BY 1) t"

/* api/bases.rs : positions */
#define SQL_POSITIONS \
	"SELECT COALESCE(json_agg(t ORDER BY t.at DESC), '[]'::json) FROM\n" \
	"           (SELECT at, source, x, y, z, lat, lon, h FROM base_positions WHERE mountpoint = $1 ORDER BY at DESC LIMIT 500) t"

/* api/bases.rs : sky */
#define SQL_SKY_LAST \
	"SELECT at, sats, suite FROM stream_sky WHERE mountpoint = $1 ORDER BY at DESC LIMIT 1"

/* api/bases.rs : sky */
#define SQL_SKY_SERIES \
	"SELECT COALESCE(json_agg(t ORDER BY t.at), '[]'::json) FROM (\n" \
	"           SELECT to_timestamp(floor(extract(epoch FROM at) / $3) * $3) AS at,\n" \
	"                  avg(jsonb_array_length(sats)) AS n_sats,\n" \
	"                  avg((SELECT avg(v::text::float8) FROM jsonb_array_elements(sats) e, jsonb_each(e->'cnr') kv(k, v))) AS cnr_avg,\n" \
	"                  sum((SELECT sum((e->>'slips')::int) FROM jsonb_array_elements(sats) e)) AS slips,\n" \
	"                  avg((suite->>'cadence_s')::float8) AS cadence_s,\n" \
	"                  avg((suite->>'jitter_s')::float8) AS jitter_s\n" \
	"             FROM stream_sky WHERE mountpoint = $1 AND at > now() - make_interval(secs => $2)\n" \
	"             GROUP BY 1) t"

/* api/bases.rs : rtk_series */
#define SQL_RTK_SERIES \
	"SELECT COALESCE(json_agg(t ORDER BY t.at), '[]'::json) FROM (\n" \
	"           SELECT to_timestamp(floor(extract(epoch FROM at) / $3) * $3) AS at,\n" \
	"                  avg(de) AS de, avg(dn) AS dn, avg(du) AS du, avg(sigma_u) AS sigma_u, avg(n_sat) AS n_sat,\n" \
	"                  avg(CASE WHEN fixed THEN 1.0 ELSE 0.0 END) AS fixed_ratio, (array_agg(reference ORDER BY at DESC))[1] AS reference\n" \
	"             FROM base_rtk WHERE mountpoint = $1 AND at > now() - make_interval(secs => $2) GROUP BY 1) t"

/* api/bases.rs : hybrid_series */
#define SQL_HYBRID_SERIES \
	"SELECT COALESCE(json_agg(t ORDER BY t.at), '[]'::json) FROM (\n" \
	"           SELECT to_timestamp(floor(extract(epoch FROM at) / $3) * $3) AS at,\n" \
	"                  avg(de) AS de, avg(dn) AS dn, avg(du) AS du, avg(sigma_h) AS sigma_h, avg(sigma_u) AS sigma_u,\n" \
	"                  avg(score) AS score, avg(omega_rtk) AS omega_rtk,\n" \
	"                  avg(CASE WHEN mode = 'fused' THEN 1.0 ELSE 0.0 END) AS fused_ratio,\n" \
	"                  avg(CASE WHEN mode = 'inconsistent' THEN 1.0 ELSE 0.0 END) AS inconsistent_ratio\n" \
	"             FROM base_hybrid WHERE mountpoint = $1 AND at > now() - make_interval(secs => $2) GROUP BY 1) t"

/* api/bases.rs : network_series */
#define SQL_NETWORK_SERIES \
	"SELECT json_build_object(\n" \
	"           'points', COALESCE((SELECT json_agg(json_build_object('at', at, 'de', de, 'dn', dn, 'du', du, 'verdict', verdict) ORDER BY at)\n" \
	"                                 FROM base_network_history WHERE mountpoint = $1 AND at > now() - make_interval(secs => $2)), '[]'::json),\n" \
	"           'velocity', (SELECT CASE WHEN count(*) >= 6 AND extract(epoch FROM max(at) - min(at)) > 6 * 3600 THEN json_build_object(\n" \
	"                          'e_mm_day', regr_slope(de, extract(epoch FROM at)) * 86400000,\n" \
	"                          'n_mm_day', regr_slope(dn, extract(epoch FROM at)) * 86400000,\n" \
	"                          'u_mm_day', regr_slope(du, extract(epoch FROM at)) * 86400000,\n" \
	"                          'span_h', extract(epoch FROM max(at) - min(at)) / 3600) END\n" \
	"                          FROM base_network_history WHERE mountpoint = $1 AND at > now() - make_interval(secs => $2)))"

/* api/bases.rs : monitoring */
#define SQL_MONITORING \
	"SELECT COALESCE(json_agg(t ORDER BY t.followed DESC, t.mountpoint), '[]'::json) FROM (\n" \
	"           SELECT b.mountpoint, b.origin, b.state, b.identifier, b.qc_enabled, b.health_score,\n" \
	"                  (b.state NOT IN ('archived', 'quarantine') AND (b.qc_enabled OR b.origin = 'local')) AS followed,\n" \
	"                  k.at, k.n_sats, k.n_geo, k.by_sys, k.cnr_avg, k.slips,\n" \
	"                  (k.suite->>'cadence_s')::float8 AS cadence_s, (k.suite->>'jitter_s')::float8 AS jitter_s,\n" \
	"                  k.suite->>'pattern' AS pattern, (k.suite->>'pattern_share')::float8 AS pattern_share,\n" \
	"                  COALESCE(k.suite->'types' ?| ARRAY['1019','1020','1042','1044','1045','1046'], false) AS eph_in_stream\n" \
	"             FROM bases b\n" \
	"             LEFT JOIN LATERAL (\n" \
	"               SELECT s.at, s.suite, jsonb_array_length(s.sats) AS n_sats,\n" \
	"                      (SELECT count(*) FROM jsonb_array_elements(s.sats) e WHERE e ? 'el' AND e->>'el' IS NOT NULL) AS n_geo,\n" \
	"                      (SELECT jsonb_object_agg(sys, n) FROM (SELECT e->>'sys' AS sys, count(*) AS n\n" \
	"                         FROM jsonb_array_elements(s.sats) e GROUP BY 1) g) AS by_sys,\n" \
	"                      (SELECT round(avg(v::text::float8)::numeric, 1) FROM jsonb_array_elements(s.sats) e, jsonb_each(e->'cnr') kv(kk, v)) AS cnr_avg,\n" \
	"                      (SELECT COALESCE(sum((e->>'slips')::int), 0) FROM jsonb_array_elements(s.sats) e) AS slips\n" \
	"                 FROM stream_sky s WHERE s.mountpoint = b.mountpoint AND s.at > now() - interval '1 day'\n" \
	"                ORDER BY s.at DESC LIMIT 1) k ON true\n" \
	"            WHERE b.state <> 'archived' AND ($1::bigint IS NULL OR b.owner_id = $1)) t"

/* api/ops.rs : rovers_map */
#define SQL_ROVERS_MAP \
	"SELECT json_build_object('type', 'FeatureCollection', 'features', COALESCE((\n" \
	"           SELECT json_agg(f) FROM (\n" \
	"             SELECT json_build_object('type', 'Feature',\n" \
	"                      'geometry', json_build_object('type', 'Point', 'coordinates', json_build_array(round(lon::numeric, 3), round(lat::numeric, 3))),\n" \
	"                      'properties', json_build_object('kind', 'rover', 'mountpoint', COALESCE(virtual_mountpoint, mountpoint),\n" \
	"                                                      'distance_km', distance_km, 'since', started_at)) AS f\n" \
	"               FROM sessions WHERE ended_at IS NULL AND kind = 'client' AND lat IS NOT NULL\n" \
	"             UNION ALL\n" \
	"             SELECT json_build_object('type', 'Feature',\n" \
	"                      'geometry', json_build_object('type', 'Point', 'coordinates', json_build_array(lon, lat)),\n" \
	"                      'properties', json_build_object('kind', 'base', 'mountpoint', mountpoint, 'origin', origin, 'state', state,\n" \
	"                                                      'score', health_score, 'bench', bench))\n" \
	"               FROM bases WHERE lat IS NOT NULL AND state <> 'archived' AND (origin <> 'proxy' OR qc_enabled)\n" \
	"           ) x), '[]'::json))"

/* api/ops.rs : stats_network */
#define SQL_STATS_NETWORK \
	"SELECT json_build_object(\n" \
	"           'hours', $1,\n" \
	"           'traffic', COALESCE((SELECT json_agg(t ORDER BY t.hour) FROM (\n" \
	"               SELECT date_trunc('hour', minute) AS hour, sum(rx_bytes) AS rx_bytes, sum(tx_bytes) AS tx_bytes\n" \
	"                 FROM traffic WHERE minute > now() - make_interval(hours => $1) GROUP BY 1) t), '[]'::json),\n" \
	"           'sessions', COALESCE((SELECT json_agg(s ORDER BY s.hour) FROM (\n" \
	"               SELECT date_trunc('hour', started_at) AS hour, count(*) FILTER (WHERE kind = 'client') AS clients,\n" \
	"                      count(DISTINCT ip) FILTER (WHERE kind = 'client') AS distinct_ips\n" \
	"                 FROM sessions WHERE started_at > now() - make_interval(hours => $1) GROUP BY 1) s), '[]'::json),\n" \
	"           'top_mountpoints', COALESCE((SELECT json_agg(m) FROM (\n" \
	"               SELECT mountpoint, sum(tx_bytes) AS tx_bytes, max(clients_max) AS clients_max\n" \
	"                 FROM traffic WHERE minute > now() - make_interval(hours => $1)\n" \
	"                GROUP BY mountpoint ORDER BY sum(tx_bytes) DESC LIMIT 20) m), '[]'::json))"

/* api/ops.rs : stats_base */
#define SQL_STATS_BASE_OWNER \
	"SELECT owner_id FROM bases WHERE mountpoint = $1"

/* api/ops.rs : stats_base */
#define SQL_STATS_BASE \
	"SELECT json_build_object('mountpoint', $1::text, 'days', $2, 'daily', COALESCE((SELECT json_agg(d ORDER BY d.day) FROM (\n" \
	"            SELECT date_trunc('day', minute) AS day, sum(rx_bytes) AS rx_bytes, sum(tx_bytes) AS tx_bytes,\n" \
	"                   max(clients_max) AS clients_max, count(*) FILTER (WHERE rx_bytes > 0) AS minutes_with_data,\n" \
	"                   round(100.0 * count(*) FILTER (WHERE rx_bytes > 0) / 1440.0, 1) AS availability_pct\n" \
	"              FROM traffic WHERE mountpoint = $1 AND minute > now() - make_interval(days => $2) GROUP BY 1) d), '[]'::json),\n" \
	"           'sessions', (SELECT count(*) FROM sessions WHERE kind = 'client' AND (mountpoint = $1 OR virtual_mountpoint = $1)\n" \
	"                          AND started_at > now() - make_interval(days => $2)),\n" \
	"           'qc_avg', (SELECT round(avg(score)) FROM stream_qc WHERE mountpoint = $1 AND at > now() - make_interval(days => $2)))"

/* api/ops.rs : stats_export */
#define SQL_STATS_EXPORT \
	"SELECT date_trunc('day', minute), mountpoint, sum(rx_bytes)::bigint, sum(tx_bytes)::bigint, max(clients_max)\n" \
	"           FROM traffic WHERE minute > now() - make_interval(days => $1) GROUP BY 1, 2 ORDER BY 1, 2"

/* api/ops.rs : alerts */
#define SQL_ALERTS \
	"SELECT COALESCE(json_agg(t), '[]'::json) FROM (\n" \
	"           SELECT id, key, level, source, mountpoint, message, data, opened_at, resolved_at, acked_at, acked_by\n" \
	"             FROM alerts WHERE ($1::bool IS NULL OR (resolved_at IS NULL) = $1) AND ($2::text IS NULL OR mountpoint = $2)\n" \
	"              AND ($4::bigint IS NULL OR mountpoint IN (SELECT mountpoint FROM bases WHERE owner_id = $4))\n" \
	"            ORDER BY opened_at DESC LIMIT $3) t"

/* api/ops.rs : ack_alert */
#define SQL_ACK_ALERT \
	"UPDATE alerts SET acked_at = now(), acked_by = $2 WHERE id = $1 AND acked_at IS NULL"

/* api/ops.rs : ack_alert */
#define SQL_ACK_ALERT_EXISTS \
	"SELECT id FROM alerts WHERE id = $1"

/* api/ops.rs : list_transforms */
#define SQL_TRANSFORMS_LIST \
	"SELECT COALESCE(json_agg(t ORDER BY t.id), '[]'::json) FROM\n" \
	"           (SELECT id, name, source_mount, target_mount, rules, enabled, status, status_at, created_at FROM transform_rules) t"

/* api/ops.rs : create_transform */
#define SQL_TRANSFORM_TARGET_IS_BASE \
	"SELECT mountpoint FROM bases WHERE mountpoint = $1"

/* api/ops.rs : create_transform */
#define SQL_TRANSFORM_INSERT \
	"INSERT INTO transform_rules (name, source_mount, target_mount, rules, enabled, target_password) VALUES ($1, $2, $3, $4, $5, $6) RETURNING id"

/* api/ops.rs : update_transform */
#define SQL_TRANSFORM_SET_RULES \
	"UPDATE transform_rules SET rules = $2 WHERE id = $1"

/* api/ops.rs : update_transform */
#define SQL_TRANSFORM_SET_NAME \
	"UPDATE transform_rules SET name = $2 WHERE id = $1"

/* api/ops.rs : update_transform */
#define SQL_TRANSFORM_SET_ENABLED \
	"UPDATE transform_rules SET enabled = $2 WHERE id = $1"

/* api/ops.rs : delete_transform */
#define SQL_TRANSFORM_DELETE \
	"DELETE FROM transform_rules WHERE id = $1"

/* api/ops.rs : stats_rtcm */
#define SQL_STATS_RTCM \
	"SELECT DISTINCT ON (s.mountpoint) s.mountpoint, s.sats, s.suite FROM stream_sky s JOIN bases b USING (mountpoint)\n" \
	"          WHERE s.at > now() - interval '10 minutes' AND b.state <> 'archived' ORDER BY s.mountpoint, s.at DESC"

/* api/core.rs : metrics */
#define SQL_METRICS_BASES \
	"SELECT origin, state, count(*) FROM bases GROUP BY origin, state"

/* api/core.rs : metrics */
#define SQL_METRICS_SESSIONS \
	"SELECT kind, count(*) FROM sessions WHERE ended_at IS NULL GROUP BY kind"

/* api/core.rs : metrics */
#define SQL_METRICS_ALERTS \
	"SELECT level, count(*) FROM alerts WHERE resolved_at IS NULL GROUP BY level"

/* api/core.rs : metrics */
#define SQL_METRICS_SCORES \
	"SELECT mountpoint, health_score FROM bases WHERE (qc_enabled OR origin = 'local') AND health_score IS NOT NULL AND last_qc_at > now() - interval '5 minutes'"

/* api/core.rs : metrics */
#define SQL_METRICS_ROVERS \
	"SELECT COALESCE(r.class, 'inconnu'),\n" \
	"                CASE r.last_quality WHEN 4 THEN 'fixe' WHEN 5 THEN 'flottant' WHEN 2 THEN 'dgnss'\n" \
	"                                    WHEN 1 THEN 'autonome' ELSE 'sans_gga' END, count(*)\n" \
	"           FROM sessions s LEFT JOIN rover_sessions r ON r.session_id = s.id\n" \
	"          WHERE s.ended_at IS NULL AND s.kind = 'client' GROUP BY 1, 2"

/* api/core.rs : metrics */
#define SQL_METRICS_FLAGS \
	"SELECT code, level, count(*) FROM rover_flags WHERE closed_at IS NULL GROUP BY code, level"

/* service_probe_api.rs : metrics */
#define SQL_METRICS_PROBES \
	"SELECT p.name, p.mountpoint, p.state, p.last_public, r.connect_ms, r.first_frame_ms, r.latency_ms_avg\n" \
	"           FROM service_probes p\n" \
	"           LEFT JOIN LATERAL (SELECT connect_ms, first_frame_ms, latency_ms_avg FROM service_probe_results\n" \
	"                               WHERE probe_id = p.id ORDER BY at DESC LIMIT 1) r ON true\n" \
	"          WHERE p.enabled AND p.state IS NOT NULL\n" \
	"            AND p.last_at > now() - make_interval(secs => 3 * p.interval_s + 60)\n" \
	"          ORDER BY p.name"

/* api/bases.rs : vpn_create */
#define SQL_VPN_BASE_EXISTS \
	"SELECT mountpoint FROM bases WHERE mountpoint = $1"

/* api/bases.rs : vpn_create */
#define SQL_VPN_CURRENT \
	"SELECT address, public_key FROM vpn_peers WHERE mountpoint = $1"

/* api/bases.rs : vpn_create */
#define SQL_VPN_UPSERT \
	"INSERT INTO vpn_peers (mountpoint, address, public_key) VALUES ($1, $2, $3)\n" \
	"         ON CONFLICT (mountpoint) DO UPDATE SET public_key = EXCLUDED.public_key, created_at = now()"

/* api/bases.rs : vpn_create */
#define SQL_VPN_UNDO_DELETE \
	"DELETE FROM vpn_peers WHERE mountpoint = $1"

/* api/bases.rs : vpn_create */
#define SQL_VPN_UNDO_KEY \
	"UPDATE vpn_peers SET public_key = $2 WHERE mountpoint = $1"

/* api/bases.rs : vpn_delete */
#define SQL_VPN_DELETE \
	"DELETE FROM vpn_peers WHERE mountpoint = $1"

/* api/bases.rs : vpn_list */
#define SQL_VPN_LIST \
	"SELECT COALESCE(json_agg(t ORDER BY t.address), '[]'::json) FROM (\n" \
	"           SELECT v.mountpoint, v.address, v.public_key, v.created_at, b.vpn_required, b.last_seen_at\n" \
	"             FROM vpn_peers v JOIN bases b USING (mountpoint)) t"

/* vpn.rs : allocate */
#define SQL_VPN_ALLOCATE \
	"SELECT address FROM vpn_peers"

/* vpn.rs : write_peers */
#define SQL_VPN_PEERS \
	"SELECT mountpoint, address, public_key FROM vpn_peers ORDER BY address"

/* api/bases.rs : register */
#define SQL_REGISTER_PENDING \
	"SELECT count(*) FROM bases WHERE state = 'validation' AND created_at > now() - interval '1 hour'"

/* api/bases.rs : register */
#define SQL_REGISTER_INSERT \
	"INSERT INTO bases (mountpoint, origin, state, identifier, country, lat, lon, qc_enabled, source_user, source_password, api_token_hash, receiver)\n" \
	"         VALUES ($1, 'local', 'validation', $2, $3, $4, $5, true, $1, $6, $7, $8)"

/* api/engine.rs : mountpoint_taken */
#define SQL_TAKEN_BASE \
	"SELECT EXISTS (SELECT 1 FROM bases WHERE mountpoint = $1 AND state <> 'archived')"

/* api/engine.rs : hub_mountpoints */
#define SQL_HUB_MOUNTPOINTS \
	"SELECT output_mountpoint, eph_mountpoint, ginan_mountpoint FROM ssr_config WHERE id = 1"

/* api/bases.rs : telemetry */
#define SQL_TELEMETRY_HASH \
	"SELECT api_token_hash FROM bases WHERE mountpoint = $1"

/* api/bases.rs : telemetry */
#define SQL_TELEMETRY_INSERT \
	"INSERT INTO telemetry (mountpoint, data) VALUES ($1, $2)"

/* poller.rs : poll_sessions */
#define SQL_VPN_REQUIRED \
	"SELECT mountpoint FROM bases WHERE vpn_required"

/* vbs.rs : track_probes */
#define SQL_VBS_PROBES \
	"SELECT id, lat, lon FROM vbs_probes WHERE enabled"

/* vbs.rs : track_probes */
#define SQL_VBS_PROBE_UPDATE \
	"UPDATE vbs_probes SET vbs_active = $2,\n" \
	"                    served_by = CASE WHEN $3::text IS NOT NULL THEN $3 ELSE served_by END,\n" \
	"                    since = CASE WHEN vbs_active IS DISTINCT FROM $2 THEN now() ELSE since END\n" \
	"              WHERE id = $1"

/* api/rovers.rs : log_action */
#define SQL_MODERATION_LOG \
	"INSERT INTO moderation_log (actor, action, target, reason, details) VALUES ($1, $2, $3, $4, $5)"

/* api/rovers.rs : list */
#define SQL_ROVERS_LIST \
	"SELECT COALESCE(json_agg(t ORDER BY t.started_at DESC), '[]'::json) FROM (\n" \
	"           SELECT s.id AS session_id, s.caster_id, s.mountpoint AS requested,\n" \
	"                  COALESCE(s.virtual_mountpoint, s.mountpoint) AS served, s.ip, s.user_agent, s.started_at,\n" \
	"                  extract(epoch FROM now() - s.started_at)::bigint AS duration_s, s.sent_bytes,\n" \
	"                  round(s.distance_km::numeric, 1) AS distance_km,\n" \
	"                  round(s.lat::numeric, 3) AS lat, round(s.lon::numeric, 3) AS lon,\n" \
	"                  r.class, round(r.class_confidence::numeric, 2) AS confidence, r.dominant_class, r.software,\n" \
	"                  r.last_quality AS quality, r.last_nsats AS nsats, r.last_hdop AS hdop, r.last_diff_age AS diff_age,\n" \
	"                  round(r.speed_ms::numeric, 2) AS speed_ms, r.ttff_s, r.gga_count, r.gga_bad_count, r.fix_losses,\n" \
	"                  CASE WHEN (r.time_fix_s + r.time_float_s + r.time_dgnss_s + r.time_single_s) > 0\n" \
	"    THEN round((100 * r.time_fix_s / (r.time_fix_s + r.time_float_s + r.time_dgnss_s + r.time_single_s))::numeric, 1) END AS fix_pct,\n" \
	"                  (SELECT COALESCE(json_agg(json_build_object('id', f.id, 'code', f.code, 'level', f.level, 'message', f.message)\n" \
	"                                            ORDER BY f.opened_at), '[]'::json)\n" \
	"                     FROM rover_flags f WHERE f.closed_at IS NULL\n" \
	"                      AND (f.session_id = s.id OR (f.session_id IS NULL AND f.ip = s.ip))) AS flags\n" \
	"             FROM sessions s LEFT JOIN rover_sessions r ON r.session_id = s.id\n" \
	"            WHERE s.ended_at IS NULL AND s.kind = 'client') t"

/* api/rovers.rs : get_one */
#define SQL_ROVERS_GET \
	"SELECT json_build_object(\n" \
	"           'session', (SELECT row_to_json(x) FROM (\n" \
	"               SELECT s.id AS session_id, s.caster_id, s.kind, s.mountpoint AS requested,\n" \
	"                      COALESCE(s.virtual_mountpoint, s.mountpoint) AS served, s.ip, s.user_agent,\n" \
	"                      s.started_at, s.ended_at, extract(epoch FROM COALESCE(s.ended_at, now()) - s.started_at)::bigint AS duration_s,\n" \
	"                      s.sent_bytes, round(s.distance_km::numeric, 1) AS distance_km, CASE WHEN (r.time_fix_s + r.time_float_s + r.time_dgnss_s + r.time_single_s) > 0\n" \
	"    THEN round((100 * r.time_fix_s / (r.time_fix_s + r.time_float_s + r.time_dgnss_s + r.time_single_s))::numeric, 1) END AS fix_pct,\n" \
	"                      r.class, round(r.class_confidence::numeric, 2) AS confidence, r.dominant_class, r.software, r.last_quality AS quality, r.last_nsats AS nsats,\n" \
	"                      r.last_hdop AS hdop, r.last_diff_age AS diff_age, r.last_alt AS alt, r.speed_ms, r.gga_count, r.gga_bad_count,\n" \
	"                      r.first_gga_at, r.first_fix_at, r.ttff_s, r.time_fix_s, r.time_float_s, r.time_dgnss_s, r.time_single_s,\n" \
	"                      r.fix_losses, round(r.travelled_m::numeric) AS travelled_m, r.max_speed_ms, r.alt_min, r.alt_max,\n" \
	"                      r.distance_max_km, r.jumps, r.class_seconds\n" \
	"                 FROM sessions s LEFT JOIN rover_sessions r ON r.session_id = s.id WHERE s.id = $1) x),\n" \
	"           'track', COALESCE((SELECT json_agg(json_build_object('at', at, 'lat', round(lat::numeric, 4), 'lon', round(lon::numeric, 4),\n" \
	"                                   'alt', round(alt::numeric, 1), 'quality', quality, 'nsats', nsats, 'speed_ms', round(speed_ms::numeric, 2),\n" \
	"                                   'mountpoint', mountpoint) ORDER BY at)\n" \
	"                                FROM gga_points WHERE session_id = $1 AND at > now() - interval '24 hours'), '[]'::json),\n" \
	"           'flags', COALESCE((SELECT json_agg(f ORDER BY f.opened_at DESC) FROM (\n" \
	"               SELECT id, code, level, message, details, opened_at, last_seen_at, closed_at, acked_at,\n" \
	"                      (SELECT username FROM users WHERE id = acked_by) AS acked_by\n" \
	"                 FROM rover_flags WHERE session_id = $1) f), '[]'::json))"

/* api/rovers.rs : stats */
#define SQL_ROVERS_STATS_OWNER \
	"SELECT owner_id FROM bases WHERE mountpoint = $1"

/* api/rovers.rs : stats */
/*
   WITH rs AS (
              SELECT s.id, s.ip, s.started_at, COALESCE(s.ended_at, now()) AS ended,
                     COALESCE(s.virtual_mountpoint, s.mountpoint) AS served, s.distance_km,
                     extract(epoch FROM COALESCE(s.ended_at, now()) - s.started_at) AS dur_s,
                     r.dominant_class, r.software, r.ttff_s, r.time_fix_s, r.time_float_s, r.time_dgnss_s, r.time_single_s,
                     r.fix_losses, r.distance_max_km, r.gga_count
                FROM sessions s JOIN rover_sessions r ON r.session_id = s.id
               WHERE s.kind = 'client' AND s.started_at > now() - make_interval(days => $1)
                 AND ($2::text IS NULL OR s.mountpoint = $2 OR s.virtual_mountpoint = $2))
            SELECT json_build_object(
              'days', $1, 'mountpoint', $2::text,
              'sessions', (SELECT count(*) FROM rs),
              'distinct_ips', (SELECT count(DISTINCT ip) FROM rs),
              'hours', (SELECT round((COALESCE(sum(dur_s), 0) / 3600)::numeric, 1) FROM rs),
              'fix_pct', (SELECT round((100 * sum(time_fix_s) / NULLIF(sum(time_fix_s + time_float_s + time_dgnss_s + time_single_s), 0))::numeric, 1) FROM rs),
              'ttff_median_s', (SELECT round(percentile_cont(0.5) WITHIN GROUP (ORDER BY ttff_s)::numeric, 1) FROM rs WHERE ttff_s IS NOT NULL),
              'quality_hours', (SELECT json_build_object('fix', round((sum(time_fix_s) / 3600)::numeric, 2), 'float', round((sum(time_float_s) / 3600)::numeric, 2),
                                                        'dgnss', round((sum(time_dgnss_s) / 3600)::numeric, 2), 'single', round((sum(time_single_s) / 3600)::numeric, 2)) FROM rs),
              'by_class', COALESCE((SELECT json_agg(c ORDER BY c.sessions DESC) FROM (
                  SELECT dominant_class AS class, count(*) AS sessions, round((sum(dur_s) / 3600)::numeric, 1) AS hours FROM rs GROUP BY 1) c), '[]'::json),
              'by_software', COALESCE((SELECT json_agg(c ORDER BY c.sessions DESC) FROM (
                  SELECT COALESCE(software, 'inconnu') AS software, count(*) AS sessions FROM rs GROUP BY 1 ORDER BY 2 DESC LIMIT 15) c), '[]'::json),
              'by_base', COALESCE((SELECT json_agg(b ORDER BY b.sessions DESC) FROM (
                  SELECT served AS mountpoint, count(*) AS sessions, round((sum(dur_s) / 3600)::numeric, 1) AS hours,
                         round((100 * sum(time_fix_s) / NULLIF(sum(time_fix_s + time_float_s + time_dgnss_s + time_single_s), 0))::numeric, 1) AS fix_pct,
                         round(percentile_cont(0.5) WITHIN GROUP (ORDER BY ttff_s)::numeric, 1) AS ttff_median_s,
                         round(percentile_cont(0.5) WITHIN GROUP (ORDER BY distance_km)::numeric, 1) AS distance_median_km,
                         sum(fix_losses) AS fix_losses
                    FROM rs WHERE served IS NOT NULL GROUP BY served ORDER BY count(*) DESC LIMIT 50) b), '[]'::json),
              'distance_histogram', COALESCE((SELECT json_agg(h ORDER BY h.lo) FROM (
                  SELECT CASE WHEN distance_km < 5 THEN 0 WHEN distance_km < 10 THEN 5 WHEN distance_km < 20 THEN 10
                              WHEN distance_km < 35 THEN 20 WHEN distance_km < 50 THEN 35 ELSE 50 END AS lo, count(*) AS sessions
                    FROM rs WHERE distance_km IS NOT NULL GROUP BY 1) h), '[]'::json),
              'by_hour_utc', COALESCE((SELECT json_agg(h ORDER BY h.hour) FROM (
                  SELECT extract(hour FROM started_at AT TIME ZONE 'UTC')::int AS hour, count(*) AS sessions FROM rs GROUP BY 1) h), '[]'::json),
              'heatmap', COALESCE((SELECT json_agg(c) FROM (
                  SELECT round(g.lat::numeric, 1) AS lat, round(g.lon::numeric, 1) AS lon, count(DISTINCT g.session_id) AS sessions
                    FROM gga_points g WHERE g.session_id IN (SELECT id FROM rs) GROUP BY 1, 2
                  HAVING count(DISTINCT g.session_id) >= 3) c), '[]'::json),
              'flags', COALESCE((SELECT json_agg(f ORDER BY f.n DESC) FROM (
                  SELECT code, count(*) AS n FROM rover_flags
                   WHERE opened_at > now() - make_interval(days => $1)
                     AND (session_id IN (SELECT id FROM rs) OR ($2::text IS NULL AND session_id IS NULL))
                   GROUP BY code) f), '[]'::json))
 */
[[maybe_unused]] static const char SQL_ROVERS_STATS[] = {
	0x57, 0x49, 0x54, 0x48, 0x20, 0x72, 0x73, 0x20, 0x41, 0x53, 0x20, 0x28, 0x0a, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x53, 0x45, 0x4c, 0x45, 0x43, 0x54, 0x20, 0x73,
	0x2e, 0x69, 0x64, 0x2c, 0x20, 0x73, 0x2e, 0x69, 0x70, 0x2c, 0x20, 0x73, 0x2e, 0x73, 0x74, 0x61,
	0x72, 0x74, 0x65, 0x64, 0x5f, 0x61, 0x74, 0x2c, 0x20, 0x43, 0x4f, 0x41, 0x4c, 0x45, 0x53, 0x43,
	0x45, 0x28, 0x73, 0x2e, 0x65, 0x6e, 0x64, 0x65, 0x64, 0x5f, 0x61, 0x74, 0x2c, 0x20, 0x6e, 0x6f,
	0x77, 0x28, 0x29, 0x29, 0x20, 0x41, 0x53, 0x20, 0x65, 0x6e, 0x64, 0x65, 0x64, 0x2c, 0x0a, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x43, 0x4f, 0x41, 0x4c, 0x45, 0x53, 0x43, 0x45, 0x28, 0x73, 0x2e, 0x76, 0x69, 0x72, 0x74,
	0x75, 0x61, 0x6c, 0x5f, 0x6d, 0x6f, 0x75, 0x6e, 0x74, 0x70, 0x6f, 0x69, 0x6e, 0x74, 0x2c, 0x20,
	0x73, 0x2e, 0x6d, 0x6f, 0x75, 0x6e, 0x74, 0x70, 0x6f, 0x69, 0x6e, 0x74, 0x29, 0x20, 0x41, 0x53,
	0x20, 0x73, 0x65, 0x72, 0x76, 0x65, 0x64, 0x2c, 0x20, 0x73, 0x2e, 0x64, 0x69, 0x73, 0x74, 0x61,
	0x6e, 0x63, 0x65, 0x5f, 0x6b, 0x6d, 0x2c, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x65, 0x78, 0x74, 0x72, 0x61, 0x63,
	0x74, 0x28, 0x65, 0x70, 0x6f, 0x63, 0x68, 0x20, 0x46, 0x52, 0x4f, 0x4d, 0x20, 0x43, 0x4f, 0x41,
	0x4c, 0x45, 0x53, 0x43, 0x45, 0x28, 0x73, 0x2e, 0x65, 0x6e, 0x64, 0x65, 0x64, 0x5f, 0x61, 0x74,
	0x2c, 0x20, 0x6e, 0x6f, 0x77, 0x28, 0x29, 0x29, 0x20, 0x2d, 0x20, 0x73, 0x2e, 0x73, 0x74, 0x61,
	0x72, 0x74, 0x65, 0x64, 0x5f, 0x61, 0x74, 0x29, 0x20, 0x41, 0x53, 0x20, 0x64, 0x75, 0x72, 0x5f,
	0x73, 0x2c, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x72, 0x2e, 0x64, 0x6f, 0x6d, 0x69, 0x6e, 0x61, 0x6e, 0x74, 0x5f,
	0x63, 0x6c, 0x61, 0x73, 0x73, 0x2c, 0x20, 0x72, 0x2e, 0x73, 0x6f, 0x66, 0x74, 0x77, 0x61, 0x72,
	0x65, 0x2c, 0x20, 0x72, 0x2e, 0x74, 0x74, 0x66, 0x66, 0x5f, 0x73, 0x2c, 0x20, 0x72, 0x2e, 0x74,
	0x69, 0x6d, 0x65, 0x5f, 0x66, 0x69, 0x78, 0x5f, 0x73, 0x2c, 0x20, 0x72, 0x2e, 0x74, 0x69, 0x6d,
	0x65, 0x5f, 0x66, 0x6c, 0x6f, 0x61, 0x74, 0x5f, 0x73, 0x2c, 0x20, 0x72, 0x2e, 0x74, 0x69, 0x6d,
	0x65, 0x5f, 0x64, 0x67, 0x6e, 0x73, 0x73, 0x5f, 0x73, 0x2c, 0x20, 0x72, 0x2e, 0x74, 0x69, 0x6d,
	0x65, 0x5f, 0x73, 0x69, 0x6e, 0x67, 0x6c, 0x65, 0x5f, 0x73, 0x2c, 0x0a, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x72, 0x2e,
	0x66, 0x69, 0x78, 0x5f, 0x6c, 0x6f, 0x73, 0x73, 0x65, 0x73, 0x2c, 0x20, 0x72, 0x2e, 0x64, 0x69,
	0x73, 0x74, 0x61, 0x6e, 0x63, 0x65, 0x5f, 0x6d, 0x61, 0x78, 0x5f, 0x6b, 0x6d, 0x2c, 0x20, 0x72,
	0x2e, 0x67, 0x67, 0x61, 0x5f, 0x63, 0x6f, 0x75, 0x6e, 0x74, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x46, 0x52, 0x4f, 0x4d, 0x20, 0x73, 0x65, 0x73,
	0x73, 0x69, 0x6f, 0x6e, 0x73, 0x20, 0x73, 0x20, 0x4a, 0x4f, 0x49, 0x4e, 0x20, 0x72, 0x6f, 0x76,
	0x65, 0x72, 0x5f, 0x73, 0x65, 0x73, 0x73, 0x69, 0x6f, 0x6e, 0x73, 0x20, 0x72, 0x20, 0x4f, 0x4e,
	0x20, 0x72, 0x2e, 0x73, 0x65, 0x73, 0x73, 0x69, 0x6f, 0x6e, 0x5f, 0x69, 0x64, 0x20, 0x3d, 0x20,
	0x73, 0x2e, 0x69, 0x64, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x57, 0x48, 0x45, 0x52, 0x45, 0x20, 0x73, 0x2e, 0x6b, 0x69, 0x6e, 0x64, 0x20, 0x3d, 0x20,
	0x27, 0x63, 0x6c, 0x69, 0x65, 0x6e, 0x74, 0x27, 0x20, 0x41, 0x4e, 0x44, 0x20, 0x73, 0x2e, 0x73,
	0x74, 0x61, 0x72, 0x74, 0x65, 0x64, 0x5f, 0x61, 0x74, 0x20, 0x3e, 0x20, 0x6e, 0x6f, 0x77, 0x28,
	0x29, 0x20, 0x2d, 0x20, 0x6d, 0x61, 0x6b, 0x65, 0x5f, 0x69, 0x6e, 0x74, 0x65, 0x72, 0x76, 0x61,
	0x6c, 0x28, 0x64, 0x61, 0x79, 0x73, 0x20, 0x3d, 0x3e, 0x20, 0x24, 0x31, 0x29, 0x0a, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x41, 0x4e, 0x44, 0x20,
	0x28, 0x24, 0x32, 0x3a, 0x3a, 0x74, 0x65, 0x78, 0x74, 0x20, 0x49, 0x53, 0x20, 0x4e, 0x55, 0x4c,
	0x4c, 0x20, 0x4f, 0x52, 0x20, 0x73, 0x2e, 0x6d, 0x6f, 0x75, 0x6e, 0x74, 0x70, 0x6f, 0x69, 0x6e,
	0x74, 0x20, 0x3d, 0x20, 0x24, 0x32, 0x20, 0x4f, 0x52, 0x20, 0x73, 0x2e, 0x76, 0x69, 0x72, 0x74,
	0x75, 0x61, 0x6c, 0x5f, 0x6d, 0x6f, 0x75, 0x6e, 0x74, 0x70, 0x6f, 0x69, 0x6e, 0x74, 0x20, 0x3d,
	0x20, 0x24, 0x32, 0x29, 0x29, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x53,
	0x45, 0x4c, 0x45, 0x43, 0x54, 0x20, 0x6a, 0x73, 0x6f, 0x6e, 0x5f, 0x62, 0x75, 0x69, 0x6c, 0x64,
	0x5f, 0x6f, 0x62, 0x6a, 0x65, 0x63, 0x74, 0x28, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x27, 0x64, 0x61, 0x79, 0x73, 0x27, 0x2c, 0x20, 0x24, 0x31, 0x2c, 0x20,
	0x27, 0x6d, 0x6f, 0x75, 0x6e, 0x74, 0x70, 0x6f, 0x69, 0x6e, 0x74, 0x27, 0x2c, 0x20, 0x24, 0x32,
	0x3a, 0x3a, 0x74, 0x65, 0x78, 0x74, 0x2c, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x27, 0x73, 0x65, 0x73, 0x73, 0x69, 0x6f, 0x6e, 0x73, 0x27, 0x2c, 0x20, 0x28,
	0x53, 0x45, 0x4c, 0x45, 0x43, 0x54, 0x20, 0x63, 0x6f, 0x75, 0x6e, 0x74, 0x28, 0x2a, 0x29, 0x20,
	0x46, 0x52, 0x4f, 0x4d, 0x20, 0x72, 0x73, 0x29, 0x2c, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x27, 0x64, 0x69, 0x73, 0x74, 0x69, 0x6e, 0x63, 0x74, 0x5f, 0x69,
	0x70, 0x73, 0x27, 0x2c, 0x20, 0x28, 0x53, 0x45, 0x4c, 0x45, 0x43, 0x54, 0x20, 0x63, 0x6f, 0x75,
	0x6e, 0x74, 0x28, 0x44, 0x49, 0x53, 0x54, 0x49, 0x4e, 0x43, 0x54, 0x20, 0x69, 0x70, 0x29, 0x20,
	0x46, 0x52, 0x4f, 0x4d, 0x20, 0x72, 0x73, 0x29, 0x2c, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x27, 0x68, 0x6f, 0x75, 0x72, 0x73, 0x27, 0x2c, 0x20, 0x28, 0x53,
	0x45, 0x4c, 0x45, 0x43, 0x54, 0x20, 0x72, 0x6f, 0x75, 0x6e, 0x64, 0x28, 0x28, 0x43, 0x4f, 0x41,
	0x4c, 0x45, 0x53, 0x43, 0x45, 0x28, 0x73, 0x75, 0x6d, 0x28, 0x64, 0x75, 0x72, 0x5f, 0x73, 0x29,
	0x2c, 0x20, 0x30, 0x29, 0x20, 0x2f, 0x20, 0x33, 0x36, 0x30, 0x30, 0x29, 0x3a, 0x3a, 0x6e, 0x75,
	0x6d, 0x65, 0x72, 0x69, 0x63, 0x2c, 0x20, 0x31, 0x29, 0x20, 0x46, 0x52, 0x4f, 0x4d, 0x20, 0x72,
	0x73, 0x29, 0x2c, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x27,
	0x66, 0x69, 0x78, 0x5f, 0x70, 0x63, 0x74, 0x27, 0x2c, 0x20, 0x28, 0x53, 0x45, 0x4c, 0x45, 0x43,
	0x54, 0x20, 0x72, 0x6f, 0x75, 0x6e, 0x64, 0x28, 0x28, 0x31, 0x30, 0x30, 0x20, 0x2a, 0x20, 0x73,
	0x75, 0x6d, 0x28, 0x74, 0x69, 0x6d, 0x65, 0x5f, 0x66, 0x69, 0x78, 0x5f, 0x73, 0x29, 0x20, 0x2f,
	0x20, 0x4e, 0x55, 0x4c, 0x4c, 0x49, 0x46, 0x28, 0x73, 0x75, 0x6d, 0x28, 0x74, 0x69, 0x6d, 0x65,
	0x5f, 0x66, 0x69, 0x78, 0x5f, 0x73, 0x20, 0x2b, 0x20, 0x74, 0x69, 0x6d, 0x65, 0x5f, 0x66, 0x6c,
	0x6f, 0x61, 0x74, 0x5f, 0x73, 0x20, 0x2b, 0x20, 0x74, 0x69, 0x6d, 0x65, 0x5f, 0x64, 0x67, 0x6e,
	0x73, 0x73, 0x5f, 0x73, 0x20, 0x2b, 0x20, 0x74, 0x69, 0x6d, 0x65, 0x5f, 0x73, 0x69, 0x6e, 0x67,
	0x6c, 0x65, 0x5f, 0x73, 0x29, 0x2c, 0x20, 0x30, 0x29, 0x29, 0x3a, 0x3a, 0x6e, 0x75, 0x6d, 0x65,
	0x72, 0x69, 0x63, 0x2c, 0x20, 0x31, 0x29, 0x20, 0x46, 0x52, 0x4f, 0x4d, 0x20, 0x72, 0x73, 0x29,
	0x2c, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x27, 0x74, 0x74,
	0x66, 0x66, 0x5f, 0x6d, 0x65, 0x64, 0x69, 0x61, 0x6e, 0x5f, 0x73, 0x27, 0x2c, 0x20, 0x28, 0x53,
	0x45, 0x4c, 0x45, 0x43, 0x54, 0x20, 0x72, 0x6f, 0x75, 0x6e, 0x64, 0x28, 0x70, 0x65, 0x72, 0x63,
	0x65, 0x6e, 0x74, 0x69, 0x6c, 0x65, 0x5f, 0x63, 0x6f, 0x6e, 0x74, 0x28, 0x30, 0x2e, 0x35, 0x29,
	0x20, 0x57, 0x49, 0x54, 0x48, 0x49, 0x4e, 0x20, 0x47, 0x52, 0x4f, 0x55, 0x50, 0x20, 0x28, 0x4f,
	0x52, 0x44, 0x45, 0x52, 0x20, 0x42, 0x59, 0x20, 0x74, 0x74, 0x66, 0x66, 0x5f, 0x73, 0x29, 0x3a,
	0x3a, 0x6e, 0x75, 0x6d, 0x65, 0x72, 0x69, 0x63, 0x2c, 0x20, 0x31, 0x29, 0x20, 0x46, 0x52, 0x4f,
	0x4d, 0x20, 0x72, 0x73, 0x20, 0x57, 0x48, 0x45, 0x52, 0x45, 0x20, 0x74, 0x74, 0x66, 0x66, 0x5f,
	0x73, 0x20, 0x49, 0x53, 0x20, 0x4e, 0x4f, 0x54, 0x20, 0x4e, 0x55, 0x4c, 0x4c, 0x29, 0x2c, 0x0a,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x27, 0x71, 0x75, 0x61, 0x6c,
	0x69, 0x74, 0x79, 0x5f, 0x68, 0x6f, 0x75, 0x72, 0x73, 0x27, 0x2c, 0x20, 0x28, 0x53, 0x45, 0x4c,
	0x45, 0x43, 0x54, 0x20, 0x6a, 0x73, 0x6f, 0x6e, 0x5f, 0x62, 0x75, 0x69, 0x6c, 0x64, 0x5f, 0x6f,
	0x62, 0x6a, 0x65, 0x63, 0x74, 0x28, 0x27, 0x66, 0x69, 0x78, 0x27, 0x2c, 0x20, 0x72, 0x6f, 0x75,
	0x6e, 0x64, 0x28, 0x28, 0x73, 0x75, 0x6d, 0x28, 0x74, 0x69, 0x6d, 0x65, 0x5f, 0x66, 0x69, 0x78,
	0x5f, 0x73, 0x29, 0x20, 0x2f, 0x20, 0x33, 0x36, 0x30, 0x30, 0x29, 0x3a, 0x3a, 0x6e, 0x75, 0x6d,
	0x65, 0x72, 0x69, 0x63, 0x2c, 0x20, 0x32, 0x29, 0x2c, 0x20, 0x27, 0x66, 0x6c, 0x6f, 0x61, 0x74,
	0x27, 0x2c, 0x20, 0x72, 0x6f, 0x75, 0x6e, 0x64, 0x28, 0x28, 0x73, 0x75, 0x6d, 0x28, 0x74, 0x69,
	0x6d, 0x65, 0x5f, 0x66, 0x6c, 0x6f, 0x61, 0x74, 0x5f, 0x73, 0x29, 0x20, 0x2f, 0x20, 0x33, 0x36,
	0x30, 0x30, 0x29, 0x3a, 0x3a, 0x6e, 0x75, 0x6d, 0x65, 0x72, 0x69, 0x63, 0x2c, 0x20, 0x32, 0x29,
	0x2c, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x27, 0x64, 0x67, 0x6e, 0x73, 0x73, 0x27, 0x2c, 0x20,
	0x72, 0x6f, 0x75, 0x6e, 0x64, 0x28, 0x28, 0x73, 0x75, 0x6d, 0x28, 0x74, 0x69, 0x6d, 0x65, 0x5f,
	0x64, 0x67, 0x6e, 0x73, 0x73, 0x5f, 0x73, 0x29, 0x20, 0x2f, 0x20, 0x33, 0x36, 0x30, 0x30, 0x29,
	0x3a, 0x3a, 0x6e, 0x75, 0x6d, 0x65, 0x72, 0x69, 0x63, 0x2c, 0x20, 0x32, 0x29, 0x2c, 0x20, 0x27,
	0x73, 0x69, 0x6e, 0x67, 0x6c, 0x65, 0x27, 0x2c, 0x20, 0x72, 0x6f, 0x75, 0x6e, 0x64, 0x28, 0x28,
	0x73, 0x75, 0x6d, 0x28, 0x74, 0x69, 0x6d, 0x65, 0x5f, 0x73, 0x69, 0x6e, 0x67, 0x6c, 0x65, 0x5f,
	0x73, 0x29, 0x20, 0x2f, 0x20, 0x33, 0x36, 0x30, 0x30, 0x29, 0x3a, 0x3a, 0x6e, 0x75, 0x6d, 0x65,
	0x72, 0x69, 0x63, 0x2c, 0x20, 0x32, 0x29, 0x29, 0x20, 0x46, 0x52, 0x4f, 0x4d, 0x20, 0x72, 0x73,
	0x29, 0x2c, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x27, 0x62,
	0x79, 0x5f, 0x63, 0x6c, 0x61, 0x73, 0x73, 0x27, 0x2c, 0x20, 0x43, 0x4f, 0x41, 0x4c, 0x45, 0x53,
	0x43, 0x45, 0x28, 0x28, 0x53, 0x45, 0x4c, 0x45, 0x43, 0x54, 0x20, 0x6a, 0x73, 0x6f, 0x6e, 0x5f,
	0x61, 0x67, 0x67, 0x28, 0x63, 0x20, 0x4f, 0x52, 0x44, 0x45, 0x52, 0x20, 0x42, 0x59, 0x20, 0x63,
	0x2e, 0x73, 0x65, 0x73, 0x73, 0x69, 0x6f, 0x6e, 0x73, 0x20, 0x44, 0x45, 0x53, 0x43, 0x29, 0x20,
	0x46, 0x52, 0x4f, 0x4d, 0x20, 0x28, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x53, 0x45, 0x4c, 0x45, 0x43, 0x54, 0x20, 0x64, 0x6f, 0x6d,
	0x69, 0x6e, 0x61, 0x6e, 0x74, 0x5f, 0x63, 0x6c, 0x61, 0x73, 0x73, 0x20, 0x41, 0x53, 0x20, 0x63,
	0x6c, 0x61, 0x73, 0x73, 0x2c, 0x20, 0x63, 0x6f, 0x75, 0x6e, 0x74, 0x28, 0x2a, 0x29, 0x20, 0x41,
	0x53, 0x20, 0x73, 0x65, 0x73, 0x73, 0x69, 0x6f, 0x6e, 0x73, 0x2c, 0x20, 0x72, 0x6f, 0x75, 0x6e,
	0x64, 0x28, 0x28, 0x73, 0x75, 0x6d, 0x28, 0x64, 0x75, 0x72, 0x5f, 0x73, 0x29, 0x20, 0x2f, 0x20,
	0x33, 0x36, 0x30, 0x30, 0x29, 0x3a, 0x3a, 0x6e, 0x75, 0x6d, 0x65, 0x72, 0x69, 0x63, 0x2c, 0x20,
	0x31, 0x29, 0x20, 0x41, 0x53, 0x20, 0x68, 0x6f, 0x75, 0x72, 0x73, 0x20, 0x46, 0x52, 0x4f, 0x4d,
	0x20, 0x72, 0x73, 0x20, 0x47, 0x52, 0x4f, 0x55, 0x50, 0x20, 0x42, 0x59, 0x20, 0x31, 0x29, 0x20,
	0x63, 0x29, 0x2c, 0x20, 0x27, 0x5b, 0x5d, 0x27, 0x3a, 0x3a, 0x6a, 0x73, 0x6f, 0x6e, 0x29, 0x2c,
	0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x27, 0x62, 0x79, 0x5f,
	0x73, 0x6f, 0x66, 0x74, 0x77, 0x61, 0x72, 0x65, 0x27, 0x2c, 0x20, 0x43, 0x4f, 0x41, 0x4c, 0x45,
	0x53, 0x43, 0x45, 0x28, 0x28, 0x53, 0x45, 0x4c, 0x45, 0x43, 0x54, 0x20, 0x6a, 0x73, 0x6f, 0x6e,
	0x5f, 0x61, 0x67, 0x67, 0x28, 0x63, 0x20, 0x4f, 0x52, 0x44, 0x45, 0x52, 0x20, 0x42, 0x59, 0x20,
	0x63, 0x2e, 0x73, 0x65, 0x73, 0x73, 0x69, 0x6f, 0x6e, 0x73, 0x20, 0x44, 0x45, 0x53, 0x43, 0x29,
	0x20, 0x46, 0x52, 0x4f, 0x4d, 0x20, 0x28, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x53, 0x45, 0x4c, 0x45, 0x43, 0x54, 0x20, 0x43, 0x4f,
	0x41, 0x4c, 0x45, 0x53, 0x43, 0x45, 0x28, 0x73, 0x6f, 0x66, 0x74, 0x77, 0x61, 0x72, 0x65, 0x2c,
	0x20, 0x27, 0x69, 0x6e, 0x63, 0x6f, 0x6e, 0x6e, 0x75, 0x27, 0x29, 0x20, 0x41, 0x53, 0x20, 0x73,
	0x6f, 0x66, 0x74, 0x77, 0x61, 0x72, 0x65, 0x2c, 0x20, 0x63, 0x6f, 0x75, 0x6e, 0x74, 0x28, 0x2a,
	0x29, 0x20, 0x41, 0x53, 0x20, 0x73, 0x65, 0x73, 0x73, 0x69, 0x6f, 0x6e, 0x73, 0x20, 0x46, 0x52,
	0x4f, 0x4d, 0x20, 0x72, 0x73, 0x20, 0x47, 0x52, 0x4f, 0x55, 0x50, 0x20, 0x42, 0x59, 0x20, 0x31,
	0x20, 0x4f, 0x52, 0x44, 0x45, 0x52, 0x20, 0x42, 0x59, 0x20, 0x32, 0x20, 0x44, 0x45, 0x53, 0x43,
	0x20, 0x4c, 0x49, 0x4d, 0x49, 0x54, 0x20, 0x31, 0x35, 0x29, 0x20, 0x63, 0x29, 0x2c, 0x20, 0x27,
	0x5b, 0x5d, 0x27, 0x3a, 0x3a, 0x6a, 0x73, 0x6f, 0x6e, 0x29, 0x2c, 0x0a, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x27, 0x62, 0x79, 0x5f, 0x62, 0x61, 0x73, 0x65, 0x27,
	0x2c, 0x20, 0x43, 0x4f, 0x41, 0x4c, 0x45, 0x53, 0x43, 0x45, 0x28, 0x28, 0x53, 0x45, 0x4c, 0x45,
	0x43, 0x54, 0x20, 0x6a, 0x73, 0x6f, 0x6e, 0x5f, 0x61, 0x67, 0x67, 0x28, 0x62, 0x20, 0x4f, 0x52,
	0x44, 0x45, 0x52, 0x20, 0x42, 0x59, 0x20, 0x62, 0x2e, 0x73, 0x65, 0x73, 0x73, 0x69, 0x6f, 0x6e,
	0x73, 0x20, 0x44, 0x45, 0x53, 0x43, 0x29, 0x20, 0x46, 0x52, 0x4f, 0x4d, 0x20, 0x28, 0x0a, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x53, 0x45,
	0x4c, 0x45, 0x43, 0x54, 0x20, 0x73, 0x65, 0x72, 0x76, 0x65, 0x64, 0x20, 0x41, 0x53, 0x20, 0x6d,
	0x6f, 0x75, 0x6e, 0x74, 0x70, 0x6f, 0x69, 0x6e, 0x74, 0x2c, 0x20, 0x63, 0x6f, 0x75, 0x6e, 0x74,
	0x28, 0x2a, 0x29, 0x20, 0x41, 0x53, 0x20, 0x73, 0x65, 0x73, 0x73, 0x69, 0x6f, 0x6e, 0x73, 0x2c,
	0x20, 0x72, 0x6f, 0x75, 0x6e, 0x64, 0x28, 0x28, 0x73, 0x75, 0x6d, 0x28, 0x64, 0x75, 0x72, 0x5f,
	0x73, 0x29, 0x20, 0x2f, 0x20, 0x33, 0x36, 0x30, 0x30, 0x29, 0x3a, 0x3a, 0x6e, 0x75, 0x6d, 0x65,
	0x72, 0x69, 0x63, 0x2c, 0x20, 0x31, 0x29, 0x20, 0x41, 0x53, 0x20, 0x68, 0x6f, 0x75, 0x72, 0x73,
	0x2c, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x72, 0x6f, 0x75, 0x6e, 0x64, 0x28, 0x28, 0x31,
	0x30, 0x30, 0x20, 0x2a, 0x20, 0x73, 0x75, 0x6d, 0x28, 0x74, 0x69, 0x6d, 0x65, 0x5f, 0x66, 0x69,
	0x78, 0x5f, 0x73, 0x29, 0x20, 0x2f, 0x20, 0x4e, 0x55, 0x4c, 0x4c, 0x49, 0x46, 0x28, 0x73, 0x75,
	0x6d, 0x28, 0x74, 0x69, 0x6d, 0x65, 0x5f, 0x66, 0x69, 0x78, 0x5f, 0x73, 0x20, 0x2b, 0x20, 0x74,
	0x69, 0x6d, 0x65, 0x5f, 0x66, 0x6c, 0x6f, 0x61, 0x74, 0x5f, 0x73, 0x20, 0x2b, 0x20, 0x74, 0x69,
	0x6d, 0x65, 0x5f, 0x64, 0x67, 0x6e, 0x73, 0x73, 0x5f, 0x73, 0x20, 0x2b, 0x20, 0x74, 0x69, 0x6d,
	0x65, 0x5f, 0x73, 0x69, 0x6e, 0x67, 0x6c, 0x65, 0x5f, 0x73, 0x29, 0x2c, 0x20, 0x30, 0x29, 0x29,
	0x3a, 0x3a, 0x6e, 0x75, 0x6d, 0x65, 0x72, 0x69, 0x63, 0x2c, 0x20, 0x31, 0x29, 0x20, 0x41, 0x53,
	0x20, 0x66, 0x69, 0x78, 0x5f, 0x70, 0x63, 0x74, 0x2c, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x72, 0x6f, 0x75, 0x6e, 0x64, 0x28, 0x70, 0x65, 0x72, 0x63, 0x65, 0x6e, 0x74, 0x69, 0x6c, 0x65,
	0x5f, 0x63, 0x6f, 0x6e, 0x74, 0x28, 0x30, 0x2e, 0x35, 0x29, 0x20, 0x57, 0x49, 0x54, 0x48, 0x49,
	0x4e, 0x20, 0x47, 0x52, 0x4f, 0x55, 0x50, 0x20, 0x28, 0x4f, 0x52, 0x44, 0x45, 0x52, 0x20, 0x42,
	0x59, 0x20, 0x74, 0x74, 0x66, 0x66, 0x5f, 0x73, 0x29, 0x3a, 0x3a, 0x6e, 0x75, 0x6d, 0x65, 0x72,
	0x69, 0x63, 0x2c, 0x20, 0x31, 0x29, 0x20, 0x41, 0x53, 0x20, 0x74, 0x74, 0x66, 0x66, 0x5f, 0x6d,
	0x65, 0x64, 0x69, 0x61, 0x6e, 0x5f, 0x73, 0x2c, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x72,
	0x6f, 0x75, 0x6e, 0x64, 0x28, 0x70, 0x65, 0x72, 0x63, 0x65, 0x6e, 0x74, 0x69, 0x6c, 0x65, 0x5f,
	0x63, 0x6f, 0x6e, 0x74, 0x28, 0x30, 0x2e, 0x35, 0x29, 0x20, 0x57, 0x49, 0x54, 0x48, 0x49, 0x4e,
	0x20, 0x47, 0x52, 0x4f, 0x55, 0x50, 0x20, 0x28, 0x4f, 0x52, 0x44, 0x45, 0x52, 0x20, 0x42, 0x59,
	0x20, 0x64, 0x69, 0x73, 0x74, 0x61, 0x6e, 0x63, 0x65, 0x5f, 0x6b, 0x6d, 0x29, 0x3a, 0x3a, 0x6e,
	0x75, 0x6d, 0x65, 0x72, 0x69, 0x63, 0x2c, 0x20, 0x31, 0x29, 0x20, 0x41, 0x53, 0x20, 0x64, 0x69,
	0x73, 0x74, 0x61, 0x6e, 0x63, 0x65, 0x5f, 0x6d, 0x65, 0x64, 0x69, 0x61, 0x6e, 0x5f, 0x6b, 0x6d,
	0x2c, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x73, 0x75, 0x6d, 0x28, 0x66, 0x69, 0x78, 0x5f,
	0x6c, 0x6f, 0x73, 0x73, 0x65, 0x73, 0x29, 0x20, 0x41, 0x53, 0x20, 0x66, 0x69, 0x78, 0x5f, 0x6c,
	0x6f, 0x73, 0x73, 0x65, 0x73, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x46, 0x52, 0x4f, 0x4d, 0x20, 0x72, 0x73, 0x20, 0x57,
	0x48, 0x45, 0x52, 0x45, 0x20, 0x73, 0x65, 0x72, 0x76, 0x65, 0x64, 0x20, 0x49, 0x53, 0x20, 0x4e,
	0x4f, 0x54, 0x20, 0x4e, 0x55, 0x4c, 0x4c, 0x20, 0x47, 0x52, 0x4f, 0x55, 0x50, 0x20, 0x42, 0x59,
	0x20, 0x73, 0x65, 0x72, 0x76, 0x65, 0x64, 0x20, 0x4f, 0x52, 0x44, 0x45, 0x52, 0x20, 0x42, 0x59,
	0x20, 0x63, 0x6f, 0x75, 0x6e, 0x74, 0x28, 0x2a, 0x29, 0x20, 0x44, 0x45, 0x53, 0x43, 0x20, 0x4c,
	0x49, 0x4d, 0x49, 0x54, 0x20, 0x35, 0x30, 0x29, 0x20, 0x62, 0x29, 0x2c, 0x20, 0x27, 0x5b, 0x5d,
	0x27, 0x3a, 0x3a, 0x6a, 0x73, 0x6f, 0x6e, 0x29, 0x2c, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x27, 0x64, 0x69, 0x73, 0x74, 0x61, 0x6e, 0x63, 0x65, 0x5f, 0x68,
	0x69, 0x73, 0x74, 0x6f, 0x67, 0x72, 0x61, 0x6d, 0x27, 0x2c, 0x20, 0x43, 0x4f, 0x41, 0x4c, 0x45,
	0x53, 0x43, 0x45, 0x28, 0x28, 0x53, 0x45, 0x4c, 0x45, 0x43, 0x54, 0x20, 0x6a, 0x73, 0x6f, 0x6e,
	0x5f, 0x61, 0x67, 0x67, 0x28, 0x68, 0x20, 0x4f, 0x52, 0x44, 0x45, 0x52, 0x20, 0x42, 0x59, 0x20,
	0x68, 0x2e, 0x6c, 0x6f, 0x29, 0x20, 0x46, 0x52, 0x4f, 0x4d, 0x20, 0x28, 0x0a, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x53, 0x45, 0x4c, 0x45,
	0x43, 0x54, 0x20, 0x43, 0x41, 0x53, 0x45, 0x20, 0x57, 0x48, 0x45, 0x4e, 0x20, 0x64, 0x69, 0x73,
	0x74, 0x61, 0x6e, 0x63, 0x65, 0x5f, 0x6b, 0x6d, 0x20, 0x3c, 0x20, 0x35, 0x20, 0x54, 0x48, 0x45,
	0x4e, 0x20, 0x30, 0x20, 0x57, 0x48, 0x45, 0x4e, 0x20, 0x64, 0x69, 0x73, 0x74, 0x61, 0x6e, 0x63,
	0x65, 0x5f, 0x6b, 0x6d, 0x20, 0x3c, 0x20, 0x31, 0x30, 0x20, 0x54, 0x48, 0x45, 0x4e, 0x20, 0x35,
	0x20, 0x57, 0x48, 0x45, 0x4e, 0x20, 0x64, 0x69, 0x73, 0x74, 0x61, 0x6e, 0x63, 0x65, 0x5f, 0x6b,
	0x6d, 0x20, 0x3c, 0x20, 0x32, 0x30, 0x20, 0x54, 0x48, 0x45, 0x4e, 0x20, 0x31, 0x30, 0x0a, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x57, 0x48, 0x45, 0x4e, 0x20, 0x64,
	0x69, 0x73, 0x74, 0x61, 0x6e, 0x63, 0x65, 0x5f, 0x6b, 0x6d, 0x20, 0x3c, 0x20, 0x33, 0x35, 0x20,
	0x54, 0x48, 0x45, 0x4e, 0x20, 0x32, 0x30, 0x20, 0x57, 0x48, 0x45, 0x4e, 0x20, 0x64, 0x69, 0x73,
	0x74, 0x61, 0x6e, 0x63, 0x65, 0x5f, 0x6b, 0x6d, 0x20, 0x3c, 0x20, 0x35, 0x30, 0x20, 0x54, 0x48,
	0x45, 0x4e, 0x20, 0x33, 0x35, 0x20, 0x45, 0x4c, 0x53, 0x45, 0x20, 0x35, 0x30, 0x20, 0x45, 0x4e,
	0x44, 0x20, 0x41, 0x53, 0x20, 0x6c, 0x6f, 0x2c, 0x20, 0x63, 0x6f, 0x75, 0x6e, 0x74, 0x28, 0x2a,
	0x29, 0x20, 0x41, 0x53, 0x20, 0x73, 0x65, 0x73, 0x73, 0x69, 0x6f, 0x6e, 0x73, 0x0a, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x46,
	0x52, 0x4f, 0x4d, 0x20, 0x72, 0x73, 0x20, 0x57, 0x48, 0x45, 0x52, 0x45, 0x20, 0x64, 0x69, 0x73,
	0x74, 0x61, 0x6e, 0x63, 0x65, 0x5f, 0x6b, 0x6d, 0x20, 0x49, 0x53, 0x20, 0x4e, 0x4f, 0x54, 0x20,
	0x4e, 0x55, 0x4c, 0x4c, 0x20, 0x47, 0x52, 0x4f, 0x55, 0x50, 0x20, 0x42, 0x59, 0x20, 0x31, 0x29,
	0x20, 0x68, 0x29, 0x2c, 0x20, 0x27, 0x5b, 0x5d, 0x27, 0x3a, 0x3a, 0x6a, 0x73, 0x6f, 0x6e, 0x29,
	0x2c, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x27, 0x62, 0x79,
	0x5f, 0x68, 0x6f, 0x75, 0x72, 0x5f, 0x75, 0x74, 0x63, 0x27, 0x2c, 0x20, 0x43, 0x4f, 0x41, 0x4c,
	0x45, 0x53, 0x43, 0x45, 0x28, 0x28, 0x53, 0x45, 0x4c, 0x45, 0x43, 0x54, 0x20, 0x6a, 0x73, 0x6f,
	0x6e, 0x5f, 0x61, 0x67, 0x67, 0x28, 0x68, 0x20, 0x4f, 0x52, 0x44, 0x45, 0x52, 0x20, 0x42, 0x59,
	0x20, 0x68, 0x2e, 0x68, 0x6f, 0x75, 0x72, 0x29, 0x20, 0x46, 0x52, 0x4f, 0x4d, 0x20, 0x28, 0x0a,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x53,
	0x45, 0x4c, 0x45, 0x43, 0x54, 0x20, 0x65, 0x78, 0x74, 0x72, 0x61, 0x63, 0x74, 0x28, 0x68, 0x6f,
	0x75, 0x72, 0x20, 0x46, 0x52, 0x4f, 0x4d, 0x20, 0x73, 0x74, 0x61, 0x72, 0x74, 0x65, 0x64, 0x5f,
	0x61, 0x74, 0x20, 0x41, 0x54, 0x20, 0x54, 0x49, 0x4d, 0x45, 0x20, 0x5a, 0x4f, 0x4e, 0x45, 0x20,
	0x27, 0x55, 0x54, 0x43, 0x27, 0x29, 0x3a, 0x3a, 0x69, 0x6e, 0x74, 0x20, 0x41, 0x53, 0x20, 0x68,
	0x6f, 0x75, 0x72, 0x2c, 0x20, 0x63, 0x6f, 0x75, 0x6e, 0x74, 0x28, 0x2a, 0x29, 0x20, 0x41, 0x53,
	0x20, 0x73, 0x65, 0x73, 0x73, 0x69, 0x6f, 0x6e, 0x73, 0x20, 0x46, 0x52, 0x4f, 0x4d, 0x20, 0x72,
	0x73, 0x20, 0x47, 0x52, 0x4f, 0x55, 0x50, 0x20, 0x42, 0x59, 0x20, 0x31, 0x29, 0x20, 0x68, 0x29,
	0x2c, 0x20, 0x27, 0x5b, 0x5d, 0x27, 0x3a, 0x3a, 0x6a, 0x73, 0x6f, 0x6e, 0x29, 0x2c, 0x0a, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x27, 0x68, 0x65, 0x61, 0x74, 0x6d,
	0x61, 0x70, 0x27, 0x2c, 0x20, 0x43, 0x4f, 0x41, 0x4c, 0x45, 0x53, 0x43, 0x45, 0x28, 0x28, 0x53,
	0x45, 0x4c, 0x45, 0x43, 0x54, 0x20, 0x6a, 0x73, 0x6f, 0x6e, 0x5f, 0x61, 0x67, 0x67, 0x28, 0x63,
	0x29, 0x20, 0x46, 0x52, 0x4f, 0x4d, 0x20, 0x28, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x53, 0x45, 0x4c, 0x45, 0x43, 0x54, 0x20, 0x72,
	0x6f, 0x75, 0x6e, 0x64, 0x28, 0x67, 0x2e, 0x6c, 0x61, 0x74, 0x3a, 0x3a, 0x6e, 0x75, 0x6d, 0x65,
	0x72, 0x69, 0x63, 0x2c, 0x20, 0x31, 0x29, 0x20, 0x41, 0x53, 0x20, 0x6c, 0x61, 0x74, 0x2c, 0x20,
	0x72, 0x6f, 0x75, 0x6e, 0x64, 0x28, 0x67, 0x2e, 0x6c, 0x6f, 0x6e, 0x3a, 0x3a, 0x6e, 0x75, 0x6d,
	0x65, 0x72, 0x69, 0x63, 0x2c, 0x20, 0x31, 0x29, 0x20, 0x41, 0x53, 0x20, 0x6c, 0x6f, 0x6e, 0x2c,
	0x20, 0x63, 0x6f, 0x75, 0x6e, 0x74, 0x28, 0x44, 0x49, 0x53, 0x54, 0x49, 0x4e, 0x43, 0x54, 0x20,
	0x67, 0x2e, 0x73, 0x65, 0x73, 0x73, 0x69, 0x6f, 0x6e, 0x5f, 0x69, 0x64, 0x29, 0x20, 0x41, 0x53,
	0x20, 0x73, 0x65, 0x73, 0x73, 0x69, 0x6f, 0x6e, 0x73, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x46, 0x52, 0x4f, 0x4d, 0x20,
	0x67, 0x67, 0x61, 0x5f, 0x70, 0x6f, 0x69, 0x6e, 0x74, 0x73, 0x20, 0x67, 0x20, 0x57, 0x48, 0x45,
	0x52, 0x45, 0x20, 0x67, 0x2e, 0x73, 0x65, 0x73, 0x73, 0x69, 0x6f, 0x6e, 0x5f, 0x69, 0x64, 0x20,
	0x49, 0x4e, 0x20, 0x28, 0x53, 0x45, 0x4c, 0x45, 0x43, 0x54, 0x20, 0x69, 0x64, 0x20, 0x46, 0x52,
	0x4f, 0x4d, 0x20, 0x72, 0x73, 0x29, 0x20, 0x47, 0x52, 0x4f, 0x55, 0x50, 0x20, 0x42, 0x59, 0x20,
	0x31, 0x2c, 0x20, 0x32, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x48, 0x41, 0x56, 0x49, 0x4e, 0x47, 0x20, 0x63, 0x6f, 0x75, 0x6e, 0x74,
	0x28, 0x44, 0x49, 0x53, 0x54, 0x49, 0x4e, 0x43, 0x54, 0x20, 0x67, 0x2e, 0x73, 0x65, 0x73, 0x73,
	0x69, 0x6f, 0x6e, 0x5f, 0x69, 0x64, 0x29, 0x20, 0x3e, 0x3d, 0x20, 0x33, 0x29, 0x20, 0x63, 0x29,
	0x2c, 0x20, 0x27, 0x5b, 0x5d, 0x27, 0x3a, 0x3a, 0x6a, 0x73, 0x6f, 0x6e, 0x29, 0x2c, 0x0a, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x27, 0x66, 0x6c, 0x61, 0x67, 0x73,
	0x27, 0x2c, 0x20, 0x43, 0x4f, 0x41, 0x4c, 0x45, 0x53, 0x43, 0x45, 0x28, 0x28, 0x53, 0x45, 0x4c,
	0x45, 0x43, 0x54, 0x20, 0x6a, 0x73, 0x6f, 0x6e, 0x5f, 0x61, 0x67, 0x67, 0x28, 0x66, 0x20, 0x4f,
	0x52, 0x44, 0x45, 0x52, 0x20, 0x42, 0x59, 0x20, 0x66, 0x2e, 0x6e, 0x20, 0x44, 0x45, 0x53, 0x43,
	0x29, 0x20, 0x46, 0x52, 0x4f, 0x4d, 0x20, 0x28, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x53, 0x45, 0x4c, 0x45, 0x43, 0x54, 0x20, 0x63,
	0x6f, 0x64, 0x65, 0x2c, 0x20, 0x63, 0x6f, 0x75, 0x6e, 0x74, 0x28, 0x2a, 0x29, 0x20, 0x41, 0x53,
	0x20, 0x6e, 0x20, 0x46, 0x52, 0x4f, 0x4d, 0x20, 0x72, 0x6f, 0x76, 0x65, 0x72, 0x5f, 0x66, 0x6c,
	0x61, 0x67, 0x73, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x57, 0x48, 0x45, 0x52, 0x45, 0x20, 0x6f, 0x70, 0x65, 0x6e, 0x65, 0x64,
	0x5f, 0x61, 0x74, 0x20, 0x3e, 0x20, 0x6e, 0x6f, 0x77, 0x28, 0x29, 0x20, 0x2d, 0x20, 0x6d, 0x61,
	0x6b, 0x65, 0x5f, 0x69, 0x6e, 0x74, 0x65, 0x72, 0x76, 0x61, 0x6c, 0x28, 0x64, 0x61, 0x79, 0x73,
	0x20, 0x3d, 0x3e, 0x20, 0x24, 0x31, 0x29, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x41, 0x4e, 0x44, 0x20, 0x28, 0x73,
	0x65, 0x73, 0x73, 0x69, 0x6f, 0x6e, 0x5f, 0x69, 0x64, 0x20, 0x49, 0x4e, 0x20, 0x28, 0x53, 0x45,
	0x4c, 0x45, 0x43, 0x54, 0x20, 0x69, 0x64, 0x20, 0x46, 0x52, 0x4f, 0x4d, 0x20, 0x72, 0x73, 0x29,
	0x20, 0x4f, 0x52, 0x20, 0x28, 0x24, 0x32, 0x3a, 0x3a, 0x74, 0x65, 0x78, 0x74, 0x20, 0x49, 0x53,
	0x20, 0x4e, 0x55, 0x4c, 0x4c, 0x20, 0x41, 0x4e, 0x44, 0x20, 0x73, 0x65, 0x73, 0x73, 0x69, 0x6f,
	0x6e, 0x5f, 0x69, 0x64, 0x20, 0x49, 0x53, 0x20, 0x4e, 0x55, 0x4c, 0x4c, 0x29, 0x29, 0x0a, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x47,
	0x52, 0x4f, 0x55, 0x50, 0x20, 0x42, 0x59, 0x20, 0x63, 0x6f, 0x64, 0x65, 0x29, 0x20, 0x66, 0x29,
	0x2c, 0x20, 0x27, 0x5b, 0x5d, 0x27, 0x3a, 0x3a, 0x6a, 0x73, 0x6f, 0x6e, 0x29, 0x29, 0x00,
};

/* api/rovers.rs : flags */
#define SQL_FLAGS \
	"SELECT COALESCE(json_agg(t ORDER BY t.opened_at DESC), '[]'::json) FROM (\n" \
	"           SELECT f.id, f.session_id, f.ip, f.code, f.level, f.message, f.details, f.opened_at, f.last_seen_at, f.closed_at,\n" \
	"                  f.acked_at, (SELECT username FROM users WHERE id = f.acked_by) AS acked_by,\n" \
	"                  s.caster_id, s.user_agent, COALESCE(s.virtual_mountpoint, s.mountpoint) AS served, (s.ended_at IS NULL) AS live,\n" \
	"                  r.software, r.dominant_class\n" \
	"             FROM rover_flags f LEFT JOIN sessions s ON s.id = f.session_id LEFT JOIN rover_sessions r ON r.session_id = f.session_id\n" \
	"            WHERE ($1::bool IS NULL OR (f.closed_at IS NULL) = $1)\n" \
	"            ORDER BY f.opened_at DESC LIMIT $2) t"

/* api/rovers.rs : flags_summary */
#define SQL_FLAGS_SUMMARY \
	"SELECT json_build_object('open', count(*), 'warnings', count(*) FILTER (WHERE level = 'warning'),\n" \
	"                'warnings_unacked', count(*) FILTER (WHERE level = 'warning' AND acked_at IS NULL),\n" \
	"                'infos', count(*) FILTER (WHERE level = 'info'))\n" \
	"           FROM rover_flags WHERE closed_at IS NULL"

/* api/rovers.rs : ack_flag */
#define SQL_ACK_FLAG \
	"UPDATE rover_flags SET acked_by = $2, acked_at = now() WHERE id = $1 RETURNING code"

/* api/rovers.rs : drop_rover */
#define SQL_DROP_ROVER \
	"SELECT caster_id, ip, user_agent FROM sessions WHERE id = $1 AND ended_at IS NULL AND kind = 'client'"

/* api/rovers.rs : list_blocks */
#define SQL_BLOCKS_LIST \
	"SELECT COALESCE(json_agg(t ORDER BY t.created_at DESC), '[]'::json) FROM (\n" \
	"           SELECT b.id, b.prefix, b.quota, b.reason, b.created_at, b.expires_at, b.lifted_at,\n" \
	"                  (SELECT username FROM users WHERE id = b.created_by) AS created_by,\n" \
	"                  (b.lifted_at IS NULL AND (b.expires_at IS NULL OR b.expires_at > now())) AS active\n" \
	"             FROM ip_blocks b WHERE b.lifted_at IS NULL OR b.lifted_at > now() - interval '30 days'\n" \
	"            ORDER BY b.created_at DESC LIMIT 500) t"

/* api/rovers.rs : create_block */
#define SQL_BLOCK_HUB_IPS \
	"SELECT DISTINCT ip FROM sessions WHERE kind = 'hub' AND ended_at IS NULL AND ip IS NOT NULL"

/* api/rovers.rs : create_block */
#define SQL_BLOCK_INSERT \
	"INSERT INTO ip_blocks (prefix, quota, reason, created_by, expires_at)\n" \
	"         VALUES ($1, $2, $3, $4, CASE WHEN $5::bigint IS NULL THEN NULL ELSE now() + make_interval(hours => ($5::bigint)::int) END)\n" \
	"         RETURNING id"

/* api/rovers.rs : create_block */
#define SQL_BLOCK_OPEN_SESSIONS \
	"SELECT id, caster_id, ip FROM sessions WHERE ended_at IS NULL AND kind = 'client' AND ip IS NOT NULL"

/* api/rovers.rs : lift_block */
#define SQL_BLOCK_LIFT \
	"UPDATE ip_blocks SET lifted_at = now(), lifted_by = $2 WHERE id = $1 AND lifted_at IS NULL RETURNING prefix"

/* api/rovers.rs : journal */
#define SQL_JOURNAL \
	"SELECT COALESCE(json_agg(t ORDER BY t.at DESC), '[]'::json) FROM (\n" \
	"           SELECT l.id, l.at, (SELECT username FROM users WHERE id = l.actor) AS actor, l.action, l.target, l.reason, l.details\n" \
	"             FROM moderation_log l ORDER BY l.at DESC LIMIT $1) t"

/* rover_watch.rs : upsert_flag */
#define SQL_RW_UPSERT_FLAG \
	"INSERT INTO rover_flags (session_id, ip, code, level, message, details) VALUES ($1, $2, $3, $4, $5, $6)\n" \
	"         ON CONFLICT (code, COALESCE(session_id, 0), COALESCE(ip, '')) WHERE closed_at IS NULL\n" \
	"         DO UPDATE SET last_seen_at = now(), level = EXCLUDED.level, message = EXCLUDED.message, details = EXCLUDED.details\n" \
	"         RETURNING (xmax = 0)"

/* rover_watch.rs : observe */
#define SQL_RW_GGA_POINT \
	"INSERT INTO gga_points (session_id, lat, lon, mountpoint, alt, quality, nsats, hdop, diff_age, speed_ms)\n" \
	"                     VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9, $10)"

/* rover_watch.rs : observe */
#define SQL_RW_SUMMARY \
	"INSERT INTO rover_sessions (session_id, class, class_confidence, dominant_class, software, last_quality, last_nsats,\n" \
	"                    last_hdop, last_diff_age, last_alt, speed_ms, gga_count, gga_bad_count, first_gga_at, first_fix_at, ttff_s,\n" \
	"                    time_fix_s, time_float_s, time_dgnss_s, time_single_s, fix_losses, travelled_m, max_speed_ms, alt_min, alt_max,\n" \
	"                    distance_max_km, jumps, class_seconds, updated_at, time_vbs_s)\n" \
	"                 VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9, $10, $11, $12, $13, $14, $15, $16, $17, $18, $19, $20, $21, $22, $23,\n" \
	"                    $24, $25, $26, $27, $28, now(), $29)\n" \
	"                 ON CONFLICT (session_id) DO UPDATE SET class = EXCLUDED.class, class_confidence = EXCLUDED.class_confidence,\n" \
	"                    dominant_class = EXCLUDED.dominant_class, software = EXCLUDED.software, last_quality = EXCLUDED.last_quality,\n" \
	"                    last_nsats = EXCLUDED.last_nsats, last_hdop = EXCLUDED.last_hdop, last_diff_age = EXCLUDED.last_diff_age,\n" \
	"                    last_alt = EXCLUDED.last_alt, speed_ms = EXCLUDED.speed_ms, gga_count = EXCLUDED.gga_count,\n" \
	"                    gga_bad_count = EXCLUDED.gga_bad_count, first_gga_at = EXCLUDED.first_gga_at, first_fix_at = EXCLUDED.first_fix_at,\n" \
	"                    ttff_s = EXCLUDED.ttff_s, time_fix_s = EXCLUDED.time_fix_s, time_float_s = EXCLUDED.time_float_s,\n" \
	"                    time_dgnss_s = EXCLUDED.time_dgnss_s, time_single_s = EXCLUDED.time_single_s, fix_losses = EXCLUDED.fix_losses,\n" \
	"                    travelled_m = EXCLUDED.travelled_m, max_speed_ms = EXCLUDED.max_speed_ms, alt_min = EXCLUDED.alt_min,\n" \
	"                    alt_max = EXCLUDED.alt_max, distance_max_km = EXCLUDED.distance_max_km, jumps = EXCLUDED.jumps,\n" \
	"                    class_seconds = EXCLUDED.class_seconds, updated_at = now(), time_vbs_s = EXCLUDED.time_vbs_s"

/* rover_watch.rs : observe */
#define SQL_RW_CLOSE_FLAGS \
	"UPDATE rover_flags SET closed_at = now() WHERE closed_at IS NULL AND session_id = $1 AND NOT (code = ANY($2))"

/* service_probe_api.rs : list_probes */
#define SQL_SP_LIST \
	"SELECT COALESCE(json_agg(t ORDER BY t.name), '[]'::json) FROM (\n" \
	"           SELECT p.id, p.name, p.mountpoint, p.lat, p.lon, p.alt, p.via_public, p.enabled, p.interval_s,\n" \
	"                  CASE WHEN NOT p.enabled THEN 'disabled' ELSE COALESCE(p.state, 'pending') END AS state,\n" \
	"                  p.state_since, p.last_at, p.last_public, p.last_endpoint, p.last_error, p.last_reasons,\n" \
	"                  p.failures, p.successes, p.alert_open, p.created_at,\n" \
	"                  (SELECT row_to_json(r) FROM (\n" \
	"                     SELECT at, ok, state, public_path, endpoint, connect_ms, first_frame_ms, frames, bytes, crc_errors,\n" \
	"                            epochs, latency_ms_avg, latency_ms_max, sats, has_1005, station_id, served_by, error, reasons\n" \
	"                       FROM service_probe_results WHERE probe_id = p.id ORDER BY at DESC, id DESC LIMIT 1) r) AS last_result,\n" \
	"                  (SELECT COALESCE(json_agg(h ORDER BY h.at, h.id), '[]'::json) FROM (\n" \
	"                     SELECT id, at, state, public_path, connect_ms, first_frame_ms, round(latency_ms_avg) AS latency_ms_avg\n" \
	"                       FROM service_probe_results WHERE probe_id = p.id ORDER BY at DESC, id DESC LIMIT 30) h) AS history,\n" \
	"                  (SELECT round(100.0 * count(*) FILTER (WHERE ok) / NULLIF(count(*), 0), 1)\n" \
	"                     FROM service_probe_results WHERE probe_id = p.id AND at > now() - interval '24 hours') AS ok_pct_24h\n" \
	"             FROM service_probes p) t"

/* service_probe_api.rs : probe_results */
#define SQL_SP_KNOWN \
	"SELECT id FROM service_probes WHERE id = $1"

/* service_probe_api.rs : probe_results */
#define SQL_SP_RESULTS \
	"SELECT COALESCE(json_agg(r ORDER BY r.at DESC, r.id DESC), '[]'::json) FROM (\n" \
	"           SELECT id, at, ok, state, public_path, endpoint, connect_ms, first_frame_ms, frames, bytes, crc_errors, epochs,\n" \
	"                  latency_ms_avg, latency_ms_max, sats, has_1005, station_id, served_by, error, reasons\n" \
	"             FROM service_probe_results\n" \
	"            WHERE probe_id = $1 AND at > now() - make_interval(hours => $2)\n" \
	"            ORDER BY at DESC, id DESC LIMIT $3) r"

/* service_probe_api.rs : check_capacity */
#define SQL_SP_CAPACITY \
	"SELECT count(*) FROM service_probes WHERE enabled AND id IS DISTINCT FROM $1"

/* service_probe_api.rs : insert_probe */
#define SQL_SP_INSERT \
	"INSERT INTO service_probes (name, mountpoint, lat, lon, alt, via_public, enabled, interval_s)\n" \
	"         VALUES ($1, $2, $3, $4, $5, $6, $7, $8) RETURNING id"

/* service_probe_api.rs : apply_patch */
#define SQL_SP_PATCH \
	"UPDATE service_probes SET\n" \
	"                mountpoint = COALESCE($2, mountpoint),\n" \
	"                lat = CASE WHEN $6 THEN NULL ELSE COALESCE($3, lat) END,\n" \
	"                lon = CASE WHEN $6 THEN NULL ELSE COALESCE($4, lon) END,\n" \
	"                alt = CASE WHEN $6 THEN NULL\n" \
	"                           WHEN COALESCE($3, lat) IS NULL THEN NULL\n" \
	"                           ELSE COALESCE($5, alt, 100) END,\n" \
	"                via_public = COALESCE($7, via_public),\n" \
	"                enabled = COALESCE($8, enabled),\n" \
	"                interval_s = COALESCE($9, interval_s),\n" \
	"                state = NULL, state_since = NULL, last_error = NULL, last_reasons = NULL,\n" \
	"                failures = 0, successes = 0\n" \
	"          WHERE id = $1 RETURNING name"

/* service_probe_api.rs : close_alert */
#define SQL_SP_ALERT_CLOSED \
	"UPDATE service_probes SET alert_open = false WHERE id = $1"

/* service_probe_api.rs : delete_probe */
#define SQL_SP_DELETE \
	"DELETE FROM service_probes WHERE id = $1 RETURNING name"

/* api/vbs.rs : list_coordinates */
#define SQL_VBS_COORDS \
	"SELECT COALESCE(json_agg(t ORDER BY t.mountpoint), '[]'::json) FROM (\n" \
	"           SELECT c.mountpoint, c.reference_frame, c.quality, c.document, c.imported_at,\n" \
	"                  (SELECT username FROM users WHERE id = c.imported_by) AS imported_by,\n" \
	"                  EXISTS (SELECT 1 FROM bases b WHERE b.mountpoint = c.mountpoint) AS known\n" \
	"             FROM vbs_coordinates c) t"

/* api/vbs.rs : coverage */
#define SQL_VBS_COVERAGE \
	"SELECT json_build_object(\n" \
	"           'computed_at', (SELECT max(computed_at) FROM vbs_coverage),\n" \
	"           'tiles', COALESCE((SELECT json_agg(t) FROM (\n" \
	"               SELECT tile, clat, clon, h, staid, served, rule, reason, nearest_km, family, master, naux, longest_km, inside_hull\n" \
	"                 FROM vbs_coverage ORDER BY tile) t), '[]'::json))"

/* api/vbs.rs : probes */
#define SQL_VBS_PROBES_LIST \
	"SELECT COALESCE(json_agg(t ORDER BY t.name), '[]'::json) FROM (\n" \
	"           SELECT p.id, p.name, p.lat, p.lon, p.alt, p.enabled, p.vbs_active, p.served_kind, p.served_by, p.station_id,\n" \
	"                  CASE WHEN NOT p.enabled THEN 'disabled'\n" \
	"                       WHEN p.served_kind IN ('down', 'synthesised', 'refused') THEN p.served_kind\n" \
	"                       WHEN p.served_kind = 'passthrough' AND p.vbs_active THEN 'passthrough'\n" \
	"                       WHEN p.served_kind = 'passthrough' AND NOT p.vbs_active THEN 'nearest'\n" \
	"                       WHEN p.served_kind = 'passthrough' THEN 'base'\n" \
	"                       ELSE 'pending' END AS state,\n" \
	"                  round(p.pos_lat::numeric, 4) AS pos_lat, round(p.pos_lon::numeric, 4) AS pos_lon,\n" \
	"                  round(p.pos_dist_km::numeric, 2) AS pos_dist_km, p.score, p.last_qc_at, p.since, p.detail, p.created_at,\n" \
	"                  (SELECT round(avg(score)) FROM stream_qc q WHERE q.mountpoint = 'VBS:' || p.name AND q.at > now() - interval '1 hour') AS score_1h,\n" \
	"                  (SELECT c.tile FROM vbs_coverage c ORDER BY (c.clat - p.lat)^2 + ((c.clon - p.lon) * cos(radians(p.lat)))^2 LIMIT 1) AS tile\n" \
	"             FROM vbs_probes p) t"

/* api/vbs.rs : create_probe */
#define SQL_VBS_PROBES_ACTIVE \
	"SELECT count(*) FROM vbs_probes WHERE enabled"

/* api/vbs.rs : create_probe */
#define SQL_VBS_PROBE_INSERT \
	"INSERT INTO vbs_probes (name, lat, lon, alt) VALUES ($1, $2, $3, $4) RETURNING id"

/* api/vbs.rs : update_probe */
#define SQL_VBS_PROBE_ENABLE \
	"UPDATE vbs_probes SET enabled = $2, vbs_active = NULL, served_kind = NULL WHERE id = $1"

/* api/vbs.rs : delete_probe */
#define SQL_VBS_PROBE_DELETE \
	"DELETE FROM vbs_probes WHERE id = $1"

/* api/vbs.rs : rovers */
#define SQL_VBS_ROVERS \
	"SELECT COALESCE(json_agg(t ORDER BY t.started_at DESC), '[]'::json) FROM (\n" \
	"           SELECT s.id AS session_id, s.caster_id, s.vbs_active, s.virtual_mountpoint, s.ip, s.user_agent, s.started_at,\n" \
	"                  extract(epoch FROM now() - s.started_at)::bigint AS duration_s, round(s.lat::numeric, 3) AS lat,\n" \
	"                  round(s.lon::numeric, 3) AS lon, round(s.distance_km::numeric, 1) AS distance_km,\n" \
	"                  r.class, r.software, r.last_quality AS quality, r.last_nsats AS nsats, r.ttff_s, r.fix_losses, r.time_vbs_s,\n" \
	"                  CASE WHEN (r.time_fix_s + r.time_float_s + r.time_dgnss_s + r.time_single_s) > 0\n" \
	"                       THEN round((100 * r.time_fix_s / (r.time_fix_s + r.time_float_s + r.time_dgnss_s + r.time_single_s))::numeric, 1) END AS fix_pct\n" \
	"             FROM sessions s LEFT JOIN rover_sessions r ON r.session_id = s.id\n" \
	"            WHERE s.ended_at IS NULL AND s.kind = 'client' AND s.mountpoint = $1) t"

/* api/vbs.rs : stats */
#define SQL_VBS_STATS \
	"WITH rs AS (\n" \
	"           SELECT s.id, s.started_at, extract(epoch FROM COALESCE(s.ended_at, now()) - s.started_at) AS dur_s,\n" \
	"                  r.time_vbs_s, r.time_fix_s, r.time_float_s, r.time_dgnss_s, r.time_single_s, r.ttff_s, r.fix_losses, r.dominant_class\n" \
	"             FROM sessions s LEFT JOIN rover_sessions r ON r.session_id = s.id\n" \
	"            WHERE s.kind = 'client' AND s.mountpoint = $2 AND s.started_at > now() - make_interval(days => $1))\n" \
	"         SELECT json_build_object(\n" \
	"           'days', $1, 'mountpoint', $2::text,\n" \
	"           'sessions', (SELECT count(*) FROM rs),\n" \
	"           'sessions_served', (SELECT count(*) FROM rs WHERE time_vbs_s > 0),\n" \
	"           'hours', (SELECT round((COALESCE(sum(dur_s), 0) / 3600)::numeric, 1) FROM rs),\n" \
	"           'hours_vbs', (SELECT round((COALESCE(sum(time_vbs_s), 0) / 3600)::numeric, 1) FROM rs),\n" \
	"           'fix_pct_served', (SELECT round((100 * sum(time_fix_s) / NULLIF(sum(time_fix_s + time_float_s + time_dgnss_s + time_single_s), 0))::numeric, 1) FROM rs WHERE time_vbs_s > dur_s / 2),\n" \
	"           'fix_pct_fallback', (SELECT round((100 * sum(time_fix_s) / NULLIF(sum(time_fix_s + time_float_s + time_dgnss_s + time_single_s), 0))::numeric, 1) FROM rs WHERE COALESCE(time_vbs_s, 0) <= dur_s / 2),\n" \
	"           'ttff_median_served_s', (SELECT round(percentile_cont(0.5) WITHIN GROUP (ORDER BY ttff_s)::numeric, 1) FROM rs WHERE time_vbs_s > dur_s / 2 AND ttff_s IS NOT NULL),\n" \
	"           'ttff_median_fallback_s', (SELECT round(percentile_cont(0.5) WITHIN GROUP (ORDER BY ttff_s)::numeric, 1) FROM rs WHERE COALESCE(time_vbs_s, 0) <= dur_s / 2 AND ttff_s IS NOT NULL),\n" \
	"           'by_class', COALESCE((SELECT json_agg(c ORDER BY c.sessions DESC) FROM (\n" \
	"               SELECT COALESCE(dominant_class, 'inconnu') AS class, count(*) AS sessions FROM rs GROUP BY 1) c), '[]'::json),\n" \
	"           'probe_scores', COALESCE((SELECT json_agg(p) FROM (\n" \
	"               SELECT replace(mountpoint, 'VBS:', '') AS probe, round(avg(score)) AS score, count(*) AS windows\n" \
	"                 FROM stream_qc WHERE mountpoint LIKE 'VBS:%' AND at > now() - make_interval(days => $1) GROUP BY mountpoint) p), '[]'::json))"

/* api/vbs.rs : status */
#define SQL_VBS_STATUS_SESSIONS \
	"SELECT json_build_object(\n" \
	"           'rovers_vbs', (SELECT count(*) FROM sessions WHERE ended_at IS NULL AND kind = 'client' AND vbs_active),\n" \
	"           'rovers_on_mountpoint', (SELECT count(*) FROM sessions WHERE ended_at IS NULL AND kind = 'client' AND mountpoint = $1),\n" \
	"           'vbsd_feeds', (SELECT count(*) FROM sessions WHERE ended_at IS NULL AND kind = 'vbsd'),\n" \
	"           'vbsd_feed_mounts', (SELECT COALESCE(json_agg(DISTINCT mountpoint), '[]'::json) FROM sessions WHERE ended_at IS NULL AND kind = 'vbsd'),\n" \
	"           'upstreams', (SELECT count(*) FROM sessions WHERE ended_at IS NULL AND kind = 'vbs_upstream'),\n" \
	"           'vbsd_seen', (SELECT max(last_seen_at) FROM sessions WHERE kind = 'vbsd'))"

/* api/vbs.rs : status */
#define SQL_VBS_STATUS_COVERAGE \
	"SELECT json_build_object('tiles', count(*), 'served', count(*) FILTER (WHERE served),\n" \
	"                'computed_at', max(computed_at),\n" \
	"                'by_rule', (SELECT COALESCE(json_object_agg(rule, n), '{}'::json) FROM (SELECT rule, count(*) AS n FROM vbs_coverage GROUP BY rule) r))\n" \
	"           FROM vbs_coverage"

/* api/vbs.rs : status */
#define SQL_VBS_STATUS_PROBES \
	"SELECT json_build_object('total', count(*), 'enabled', count(*) FILTER (WHERE enabled),\n" \
	"                'served', count(*) FILTER (WHERE enabled AND vbs_active), 'synthesised', count(*) FILTER (WHERE enabled AND served_kind = 'synthesised'))\n" \
	"           FROM vbs_probes"

/* api/vbs.rs : import_coordinates */
#define SQL_VBS_IMPORT_LOG \
	"INSERT INTO moderation_log (actor, action, target, reason, details) VALUES ($1, 'coordonnees_vbs', $2, NULL, $3)"

/* vbs.rs : bases */
#define SQL_VBS_BASES \
	"SELECT b.mountpoint, b.origin, b.state, b.identifier, b.lat, b.lon, b.str_line, b.ref_x, b.ref_y, b.ref_z,\n" \
	"                b.receiver, b.last_seen_at, b.bench, b.vbs_excluded,\n" \
	"                EXISTS (SELECT 1 FROM transform_rules t WHERE t.target_mount = b.mountpoint) AS is_relay,\n" \
	"                (SELECT array_agg(DISTINCT x) FROM stream_qc q, jsonb_array_elements_text(q.bands->'G') AS x\n" \
	"                   WHERE q.mountpoint = b.mountpoint AND q.at > now() - interval '1 hour') AS gps_bands,\n" \
	"                c.x_m AS cx, c.y_m AS cy, c.z_m AS cz, c.reference_frame AS cframe, c.quality AS cquality,\n" \
	"                (SELECT m.doc FROM station_metadata m WHERE m.mountpoint = b.mountpoint) AS declared\n" \
	"           FROM bases b LEFT JOIN vbs_coordinates c ON c.mountpoint = b.mountpoint\n" \
	"          WHERE b.state <> 'archived' ORDER BY b.mountpoint"

/* vbs.rs : render */
#define SQL_VBS_RENDER_COORDS \
	"SELECT mountpoint, x_m, y_m, z_m, reference_frame, quality FROM vbs_coordinates ORDER BY mountpoint"

/* vbs.rs : import_coordinates */
#define SQL_VBS_IMPORT_KNOWN \
	"SELECT mountpoint FROM bases"

/* vbs.rs : import_coordinates */
#define SQL_VBS_IMPORT_UPSERT \
	"INSERT INTO vbs_coordinates (mountpoint, x_m, y_m, z_m, reference_frame, quality, document, imported_at, imported_by)\n" \
	"             VALUES ($1, $2, $3, $4, $5, $6, $7, now(), $8)\n" \
	"             ON CONFLICT (mountpoint) DO UPDATE SET x_m = EXCLUDED.x_m, y_m = EXCLUDED.y_m, z_m = EXCLUDED.z_m,\n" \
	"               reference_frame = EXCLUDED.reference_frame, quality = EXCLUDED.quality, document = EXCLUDED.document,\n" \
	"               imported_at = now(), imported_by = EXCLUDED.imported_by"

/* vbs.rs : compute_coverage */
#define SQL_VBS_COVERAGE_UPSERT \
	"INSERT INTO vbs_coverage (tile, clat, clon, h, staid, served, rule, reason, nearest_km, family, master, naux,\n" \
	"                                       longest_km, inside_hull, cluster, computed_at)\n" \
	"             VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9, $10, $11, $12, $13, $14, $15, now())\n" \
	"             ON CONFLICT (tile) DO UPDATE SET clat = EXCLUDED.clat, clon = EXCLUDED.clon, h = EXCLUDED.h, staid = EXCLUDED.staid,\n" \
	"               served = EXCLUDED.served, rule = EXCLUDED.rule, reason = EXCLUDED.reason, nearest_km = EXCLUDED.nearest_km,\n" \
	"               family = EXCLUDED.family, master = EXCLUDED.master, naux = EXCLUDED.naux, longest_km = EXCLUDED.longest_km,\n" \
	"               inside_hull = EXCLUDED.inside_hull, cluster = EXCLUDED.cluster, computed_at = now()"

/* vbs.rs : compute_coverage */
#define SQL_VBS_COVERAGE_PURGE \
	"DELETE FROM vbs_coverage WHERE computed_at < $1"

/* streams.rs : endpoint_for */
#define SQL_STREAM_ENDPOINT \
	"SELECT origin, remote_host, remote_port, remote_user, remote_password FROM bases WHERE mountpoint = $1"

/* api/agent.rs : authenticate */
#define SQL_AG_AUTH \
	"SELECT a.token_hash, a.user_id, a.name, u.disabled,\n" \
	"                        a.revoked_at IS NOT NULL AS revoked, a.expires_at < now() AS expired\n" \
	"                   FROM ai_agents a JOIN users u ON u.id = a.user_id WHERE a.id = $1"

/* api/agent.rs : authenticate */
#define SQL_AG_TOUCH \
	"UPDATE ai_agents SET last_used_at = now() WHERE id = $1"

/* api/agent.rs : create */
#define SQL_AG_USER \
	"INSERT INTO users (username, password_hash, role, kind) VALUES ($1, '!', 'viewer', 'agent') RETURNING id"

/* api/agent.rs : create */
#define SQL_AG_INSERT \
	"INSERT INTO ai_agents (id, user_id, name, missions, token_hash, created_by, expires_at)\n" \
	"         VALUES ($1, $2, $3, $4, $5, NULLIF($6, 0), now() + make_interval(days => $7)) RETURNING expires_at"

/* api/agent.rs : create */
#define SQL_AG_LOG_CREATED \
	"INSERT INTO moderation_log (actor, action, target, details) VALUES (NULLIF($1, 0), 'agent_created', $2, $3)"

/* api/agent.rs : list */
#define SQL_AG_LIST \
	"SELECT a.id, a.name, a.missions, a.created_at, a.expires_at, a.last_used_at, a.revoked_at,\n" \
	"                (SELECT count(*) FROM agent_proposals p WHERE p.agent_id = a.id AND p.status = 'pending') AS pending,\n" \
	"                (SELECT count(*) FROM agent_proposals p WHERE p.agent_id = a.id) AS total\n" \
	"           FROM ai_agents a ORDER BY a.created_at DESC"

/* api/agent.rs : revoke */
#define SQL_AG_REVOKE \
	"UPDATE ai_agents SET revoked_at = now() WHERE id = $1 AND revoked_at IS NULL RETURNING user_id"

/* api/agent.rs : revoke */
#define SQL_AG_DISABLE \
	"UPDATE users SET disabled = true WHERE id = $1"

/* api/agent.rs : revoke */
#define SQL_AG_EXPIRE_PENDING \
	"UPDATE agent_proposals SET status = 'expired', decided_at = now(), decision_note = 'agent révoqué' WHERE agent_id = $1 AND status = 'pending'"

/* api/agent.rs : revoke */
#define SQL_AG_LOG_REVOKED \
	"INSERT INTO moderation_log (actor, action, target) VALUES (NULLIF($1, 0), 'agent_revoked', $2)"

/* api/agent.rs : validate */
#define SQL_AG_BASE \
	"SELECT mountpoint FROM bases WHERE mountpoint = $1"

/* api/agent.rs : validate */
#define SQL_AG_ALERT_OPEN \
	"SELECT id FROM alerts WHERE id = $1 AND acked_at IS NULL"

/* api/agent.rs : propose */
#define SQL_AG_ME \
	"SELECT id, name FROM ai_agents WHERE user_id = $1"

/* api/agent.rs : propose */
#define SQL_AG_PENDING \
	"SELECT count(*) FROM agent_proposals WHERE agent_id = $1 AND status = 'pending'"

/* api/agent.rs : propose */
#define SQL_AG_PROPOSE \
	"INSERT INTO agent_proposals (agent_id, kind, mountpoint, params, title, rationale, evidence)\n" \
	"         VALUES ($1, $2, $3, $4, $5, $6, $7) RETURNING id"

/* api/agent.rs : proposals */
#define SQL_AG_EXPIRE_OLD \
	"UPDATE agent_proposals SET status = 'expired', decided_at = now() WHERE status = 'pending' AND created_at < now() - interval '7 days'"

/* api/agent.rs : proposals */
#define SQL_AG_PROPOSALS \
	"SELECT p.*, a.name AS agent_name, d.username AS decided_by_name FROM agent_proposals p\n" \
	"           JOIN ai_agents a ON a.id = p.agent_id LEFT JOIN users d ON d.id = p.decided_by\n" \
	"          WHERE ($1::text IS NULL OR p.status = $1) AND ($2::bigint IS NULL OR a.user_id = $2)\n" \
	"          ORDER BY p.status = 'pending' DESC, p.created_at DESC LIMIT $3"

/* api/agent.rs : execute */
#define SQL_AG_STATION_EVENT \
	"SELECT station_event($1, 'operator_message', $2, $3, $4)"

/* api/agent.rs : execute */
#define SQL_AG_PPP \
	"UPDATE bases SET ppp_enabled = $2, updated_at = now() WHERE mountpoint = $1"

/* api/agent.rs : execute */
#define SQL_AG_RTK \
	"UPDATE bases SET rtk_enabled = $2, updated_at = now() WHERE mountpoint = $1"

/* api/agent.rs : execute */
#define SQL_AG_ACK \
	"UPDATE alerts SET acked_at = now(), acked_by = $2 WHERE id = $1 AND acked_at IS NULL"

/* api/agent.rs : decide */
#define SQL_AG_DECIDE_SELECT \
	"SELECT kind, mountpoint, params FROM agent_proposals WHERE id = $1 AND status = 'pending' FOR UPDATE SKIP LOCKED"

/* api/agent.rs : decide */
#define SQL_AG_DECIDE_UPDATE \
	"UPDATE agent_proposals SET status = $2, decided_by = NULLIF($3, 0), decided_at = now(), decision_note = $4, result = $5\n" \
	"          WHERE id = $1 AND status = 'pending'"

/* api/agent.rs : decide */
#define SQL_AG_DECIDE_LOG \
	"INSERT INTO moderation_log (actor, action, target, details) VALUES (NULLIF($1, 0), $2, $3, $4)"

/* api/agent.rs : ai_set_budget */
#define SQL_AI_MONTHLY \
	"UPDATE ai_budget SET monthly_eur = $1, updated_at = now() WHERE id = 1"

/* api/agent.rs : ai_set_budget */
#define SQL_AI_PER_REQUEST \
	"UPDATE ai_budget SET per_request_max_eur = $1, updated_at = now() WHERE id = 1"

/* api/agent.rs : ai_set_budget */
#define SQL_AI_MODEL \
	"UPDATE ai_budget SET model = $1, updated_at = now() WHERE id = 1"

/* api/agent.rs : ai_requests */
#define SQL_AI_REQUESTS \
	"SELECT r.id, r.created_at, u.username AS by, r.mountpoint, r.question, r.model, r.status,\n" \
	"                r.answer, r.error, r.input_tokens, r.output_tokens, r.cost_eur, r.context_chars\n" \
	"           FROM ai_requests r LEFT JOIN users u ON u.id = r.created_by\n" \
	"          ORDER BY r.id DESC LIMIT 50"

/* api/agent.rs : ai_ask */
#define SQL_AI_SKY \
	"SELECT suite FROM stream_sky WHERE mountpoint = $1 ORDER BY at DESC LIMIT 1"

/* api/agent.rs : ai_ask */
#define SQL_AI_REFUSED \
	"INSERT INTO ai_requests (created_by, mountpoint, question, model, context_chars, status, error, finished_at)\n" \
	"                 VALUES ($1, $2, $3, $4, $5, 'refused', $6, now())"

/* api/agent.rs : ai_ask */
#define SQL_AI_PENDING \
	"INSERT INTO ai_requests (created_by, mountpoint, question, model, context_chars, status, cost_eur)\n" \
	"         VALUES ($1, $2, $3, $4, $5, 'pending', $6) RETURNING id"

/* api/agent.rs : ai_ask */
#define SQL_AI_DONE \
	"UPDATE ai_requests SET status = 'done', answer = $2, model = $3, input_tokens = $4,\n" \
	"                        output_tokens = $5, cost_eur = $6, finished_at = now() WHERE id = $1"

/* api/agent.rs : ai_ask */
#define SQL_AI_FAILED \
	"UPDATE ai_requests SET status = 'failed', error = $2, cost_eur = NULL, finished_at = now() WHERE id = $1"

/* ai.rs : budget */
#define SQL_AI_BUDGET \
	"SELECT monthly_eur, per_request_max_eur, model FROM ai_budget WHERE id = 1"

/* ai.rs : budget */
#define SQL_AI_SPENT \
	"SELECT sum(cost_eur), count(*) FROM ai_requests\n" \
	"          WHERE created_at >= date_trunc('month', now()) AND status IN ('done', 'pending')"

/* api/decipede.rs : network_create */
#define SQL_DC_NETWORK_UPSERT \
	"INSERT INTO decipede_network (id, secret_hash, created_by) VALUES (1, $1, $2)\n" \
	"         ON CONFLICT (id) DO UPDATE SET previous_hash = decipede_network.secret_hash,\n" \
	"                                        previous_until = now() + make_interval(hours => $3::int),\n" \
	"                                        secret_hash = EXCLUDED.secret_hash, rotated_at = now()\n" \
	"         RETURNING rotated_at IS NOT NULL"

/* api/decipede.rs : network_create */
#define SQL_DC_NETWORK_LOG \
	"INSERT INTO moderation_log (actor, action, target, details) VALUES (NULLIF($1, 0), 'decipede_network_token', 'decipede', $2)"

/* api/decipede.rs : network_get */
#define SQL_DC_NETWORK_GET \
	"SELECT created_at, rotated_at, previous_until FROM decipede_network WHERE id = 1"

/* api/decipede.rs : seen_list */
#define SQL_DC_SEEN \
	"SELECT s.hardware_id, s.first_seen_at, s.last_seen_at, s.last_ip, s.hits\n" \
	"           FROM decipede_seen s LEFT JOIN bases b ON b.decipede_id = s.hardware_id\n" \
	"          WHERE b.mountpoint IS NULL ORDER BY s.last_seen_at DESC LIMIT 200"

/* api/decipede.rs : seen_delete */
#define SQL_DC_SEEN_DELETE \
	"DELETE FROM decipede_seen WHERE hardware_id = $1"

/* api/station.rs : mint_token_tx */
#define SQL_ST_MINT_EXISTS \
	"SELECT EXISTS (SELECT 1 FROM bases WHERE mountpoint = $1)"

/* api/station.rs : mint_token_tx */
#define SQL_ST_MINT_INSERT \
	"INSERT INTO station_tokens (token_id, mountpoint, secret_hash, scopes, created_by, expires_at)\n" \
	"         VALUES ($1, $2, $3, $4, NULLIF($5, 0), CASE WHEN $6::int IS NULL THEN NULL ELSE now() + make_interval(days => $6::int) END)"

/* api/station.rs : mint_token_tx */
#define SQL_ST_MINT_LOG \
	"INSERT INTO moderation_log (actor, action, target, details) VALUES (NULLIF($1, 0), 'station_token_issued', $2, $3)"

/* api/station.rs : list_tokens */
#define SQL_ST_TOKENS \
	"SELECT COALESCE(json_agg(json_build_object('token_id', token_id, 'scopes', scopes,\n" \
	"                 'created_at', created_at, 'expires_at', expires_at, 'revoked_at', revoked_at,\n" \
	"                 'last_used_at', last_used_at, 'rotated_to', rotated_to) ORDER BY created_at DESC), '[]'::json)\n" \
	"           FROM station_tokens WHERE mountpoint = $1"

/* api/station.rs : rotate_token */
#define SQL_ST_ROT_OLD \
	"SELECT mountpoint, scopes, expires_at,\n" \
	"                (expires_at IS NULL OR expires_at > now()) AND revoked_at IS NULL AS alive,\n" \
	"                rotated_to\n" \
	"           FROM station_tokens WHERE token_id = $1 FOR UPDATE"

/* api/station.rs : rotate_token */
#define SQL_ST_ROT_INSERT \
	"INSERT INTO station_tokens (token_id, mountpoint, secret_hash, scopes, created_by, expires_at)\n" \
	"         VALUES ($1, $2, $3, $4, NULLIF($5, 0), CASE WHEN $6::int IS NULL THEN NULL ELSE now() + make_interval(days => $6::int) END)"

/* api/station.rs : rotate_token */
#define SQL_ST_ROT_UPDATE \
	"UPDATE station_tokens SET rotated_to = $2,\n" \
	"                expires_at = LEAST(COALESCE(expires_at, now() + interval '24 hours'), now() + interval '24 hours'),\n" \
	"                rotation_notified_at = now()\n" \
	"          WHERE token_id = $1 RETURNING expires_at"

/* api/station.rs : rotate_token */
#define SQL_ST_ROT_EVENT \
	"SELECT station_event($1, 'token_rotation_due', 'warning', $2, $3)"

/* api/station.rs : rotate_token */
#define SQL_ST_ROT_LOG \
	"INSERT INTO moderation_log (actor, action, target, details) VALUES (NULLIF($1, 0), 'station_token_rotated', $2, $3)"

/* api/station.rs : revoke_token */
#define SQL_ST_REV_SELECT \
	"SELECT mountpoint, revoked_at FROM station_tokens WHERE token_id=$1 FOR UPDATE"

/* api/station.rs : revoke_token */
#define SQL_ST_REV_UPDATE \
	"UPDATE station_tokens SET revoked_at=now() WHERE token_id=$1"

/* api/station.rs : revoke_token */
#define SQL_ST_REV_LOG \
	"INSERT INTO moderation_log (actor, action, target, details) VALUES (NULLIF($1,0),'station_token_revoked',$2,$3)"

/* api/station.rs : operator_message */
#define SQL_ST_OPERATOR_MESSAGE \
	"SELECT count(station_event(mountpoint, 'operator_message', $2, $3, '{}'::jsonb))\n" \
	"           FROM bases WHERE ($1 = '*' AND state <> 'archived') OR mountpoint = $1"

/* api/invitations.rs : list */
#define SQL_INV_LIST \
	"SELECT jsonb_build_object('id',id,'batch_id',batch_id,'station_id',station_id,'mountpoint',mountpoint,'scopes',scopes,'state',CASE WHEN state='issued' AND expires_at<=now() THEN 'expired' ELSE state END,'expires_at',expires_at,'revoked_at',revoked_at,'token_id',token_id) FROM station_invitations WHERE id>$1 ORDER BY id LIMIT $2"

/* api/invitations.rs : revoke */
#define SQL_INV_STATE \
	"SELECT state FROM station_invitations WHERE id=$1 FOR UPDATE"

/* api/invitations.rs : revoke */
#define SQL_INV_REVOKE \
	"UPDATE station_invitations SET state='revoked',revoked_at=now(),receipt_token=NULL WHERE id=$1"

/* api/invitations.rs : revoke */
#define SQL_INV_LOG \
	"INSERT INTO moderation_log(actor,action,target,details) VALUES(NULLIF($1,0),'station_invitation_revoked',$2,'{}')"

/* api/station.rs : instance_id */
#define SQL_INSTANCE_ID \
	"SELECT instance_id::text FROM hub_instance"

/* api/rover.rs : public_bases */
#define SQL_RV_PUBLIC_BASES \
	"SELECT b.mountpoint, b.origin, b.state, b.network, b.lat, b.lon,\n" \
	"                extract(epoch FROM now() - b.last_seen_at)::float8 AS age_s,\n" \
	"                q.score, q.sats, q.bands, q.msg_counts,\n" \
	"                COALESCE(s.reference_generation, 0) AS reference_generation,\n" \
	"                CASE WHEN n.mountpoint IS NULL OR n.updated_at < now() - interval '10 minutes' THEN 'unknown'\n" \
	"                     WHEN NOT n.identifiable THEN 'ambiguous'\n" \
	"                     ELSE n.verdict END AS verdict,\n" \
	"                (k.suite -> 'sigqc' ->> 'igs_ok')::bool AS igs_ok,\n" \
	"                b.ref_frame, b.ref_point, b.receiver->>'antenna' AS announced_antenna\n" \
	"           FROM bases b\n" \
	"           LEFT JOIN LATERAL (\n" \
	"                SELECT score, sats, bands, msg_counts FROM stream_qc\n" \
	"                 WHERE mountpoint = b.mountpoint AND at > now() - make_interval(secs => $1)\n" \
	"                 ORDER BY at DESC LIMIT 1) q ON true\n" \
	"           LEFT JOIN LATERAL (\n" \
	"                SELECT suite FROM stream_sky\n" \
	"                 WHERE mountpoint = b.mountpoint AND at > now() - interval '10 minutes'\n" \
	"                 ORDER BY at DESC LIMIT 1) k ON true\n" \
	"           LEFT JOIN station_state s ON s.mountpoint = b.mountpoint\n" \
	"           LEFT JOIN base_network n ON n.mountpoint = b.mountpoint\n" \
	"          WHERE b.origin IN ('local', 'proxy') AND b.state <> 'archived'\n" \
	"            AND b.lat IS NOT NULL AND b.lon IS NOT NULL\n" \
	"          ORDER BY b.mountpoint"

/* api/rover.rs : vbs_available */
#define SQL_RV_VBS_TILES \
	"SELECT clat, clon, served FROM vbs_coverage\n" \
	"          WHERE clat BETWEEN $1 - 1 AND $1 + 1 AND clon BETWEEN $2 - 1.5 AND $2 + 1.5"

/* api/rover_apps.rs : create */
#define SQL_RA_INSERT \
	"INSERT INTO rover_apps (id, name, created_by, token_hash, quota_per_min, max_devices)\n" \
	"         VALUES ($1, $2, $3, $4, $5, $6)"

/* api/rover_apps.rs : list */
#define SQL_RA_LIST \
	"SELECT a.id, a.name, a.quota_per_min, a.max_devices, a.created_at, a.last_used_at, a.revoked_at,\n" \
	"                (SELECT count(*) FROM rover_devices d WHERE d.app_id = a.id AND d.revoked_at IS NULL) AS devices\n" \
	"           FROM rover_apps a ORDER BY a.created_at DESC LIMIT 500"

/* api/rover_apps.rs : revoke */
#define SQL_RA_REVOKE \
	"UPDATE rover_apps SET revoked_at = now() WHERE id = $1 AND revoked_at IS NULL"

/* api/rover_apps.rs : revoke */
#define SQL_RA_REVOKE_DEVICES \
	"UPDATE rover_devices SET revoked_at = now() WHERE app_id = $1 AND revoked_at IS NULL RETURNING id"

/* api/station.rs : from_request_parts#2 */
#define SQL_ST_AUTH \
	"SELECT mountpoint, secret_hash, scopes, revoked_at IS NOT NULL AS revoked,\n" \
	"                    (expires_at IS NOT NULL AND expires_at < now()) AS expired,\n" \
	"                    (last_used_at IS NULL OR last_used_at < now() - interval '60 seconds') AS touch\n" \
	"               FROM station_tokens WHERE token_id = $1"

/* api/station.rs : from_request_parts#2 */
#define SQL_ST_AUTH_TOUCH \
	"WITH sans_attente AS MATERIALIZED (SELECT set_config('synchronous_commit', 'off', true))\n" \
	"                 UPDATE station_tokens SET last_used_at = now() FROM sans_attente WHERE token_id = $1"

/* api/station.rs : counters */
#define SQL_ST_COUNTERS \
	"SELECT source_generation, reference_generation, event_seq FROM station_state WHERE mountpoint = $1"

/* api/station.rs : counters */
#define SQL_ST_COUNTERS_INIT \
	"INSERT INTO station_state (mountpoint) VALUES ($1) ON CONFLICT (mountpoint) DO UPDATE\n" \
	"                   SET mountpoint = EXCLUDED.mountpoint\n" \
	"                 RETURNING source_generation, reference_generation, event_seq"

/* api/station.rs : stream_health */
#define SQL_ST_HEALTH_OWNER \
	"SELECT owner_id FROM bases WHERE mountpoint = $1"

/* api/station.rs : stream_health */
#define SQL_ST_HEALTH_EXISTS \
	"SELECT mountpoint FROM bases WHERE mountpoint = $1"

/* api/station.rs : status_body */
#define SQL_ST_STATUS_QC \
	"SELECT at, seq, window_s, bytes, frames, crc_errors, epochs, latency_ms_avg, latency_ms_max,\n" \
	"                msg_counts, sats, bands, has_1005, has_1033, pos_dev_m, score, health_detail, station_snapshot,\n" \
	"                last_by_type\n" \
	"           FROM stream_qc WHERE mountpoint = $1 AND seq IS NOT NULL AND station_snapshot IS NOT NULL\n" \
	"          ORDER BY at DESC LIMIT 1"

/* api/station.rs : generations */
#define SQL_ST_GENERATIONS \
	"SELECT g.kind, g.generation, g.started_at, g.ended_at, g.reason, g.caster_session_id,\n" \
	"                CASE WHEN g.kind = 'source' THEN g.bytes END AS bytes\n" \
	"           FROM station_generations g\n" \
	"          WHERE g.mountpoint = $1 ORDER BY g.started_at DESC, g.generation DESC LIMIT $2"

/* api/station.rs : generations */
#define SQL_ST_BASE_STATE \
	"SELECT state FROM bases WHERE mountpoint = $1"

/* api/station.rs : ginan_view */
#define SQL_ST_GINAN_BASE \
	"SELECT ginan_enabled FROM bases WHERE mountpoint = $1"

/* api/station.rs : ginan_view */
#define SQL_ST_GINAN_RUNNING \
	"SELECT COALESCE((SELECT ginan_enabled FROM ssr_config WHERE id = 1), false)"

/* api/station.rs : ginan_view */
#define SQL_ST_GINAN_SKIPPED \
	"SELECT skipped FROM ginan_state WHERE id = 1"

/* api/station.rs : position_check */
#define SQL_ST_PC_REF_SOURCE \
	"SELECT ref_source FROM bases WHERE mountpoint = $1"

/* api/station.rs : position_check */
#define SQL_ST_PC_NETWORK \
	"SELECT updated_at, verdict, de, dn, du, prior_weight, n_links, component_size, identifiable,\n" \
	"                updated_at > now() - interval '10 minutes' AS fresh\n" \
	"           FROM base_network WHERE mountpoint = $1"

/* api/station.rs : position_check */
#define SQL_ST_PC_LINKS \
	"SELECT reference, baseline_km, status, updated_at, de, dn, du, sigma_u, n_epochs, n_fixed, detail\n" \
	"           FROM base_rtk_links WHERE mountpoint = $1 ORDER BY is_primary DESC, baseline_km NULLS LAST"

/* api/station.rs : position_check */
#define SQL_ST_PC_PPP \
	"SELECT status, updated_at, de, dn, du, sigma_u FROM base_ppp_state WHERE mountpoint = $1"

/* api/station.rs : position_check */
#define SQL_ST_PC_DRIFT \
	"SELECT (regr_slope(de, extract(epoch FROM at)::float8) * 86400000)::float8 AS e,\n" \
	"                (regr_slope(dn, extract(epoch FROM at)::float8) * 86400000)::float8 AS n,\n" \
	"                (regr_slope(du, extract(epoch FROM at)::float8) * 86400000)::float8 AS u,\n" \
	"                (extract(epoch FROM max(at) - min(at)) / 3600)::float8 AS span_h, count(*) AS k\n" \
	"           FROM base_network_history WHERE mountpoint = $1 AND at > now() - interval '168 hours'"

/* api/station.rs : reference_vs_declared */
#define SQL_ST_REF_BASE \
	"SELECT ref_x, ref_y, ref_z, ref_source FROM bases WHERE mountpoint = $1 AND ref_x IS NOT NULL"

/* api/station.rs : reference_vs_declared */
#define SQL_ST_REF_1005 \
	"SELECT x, y, z FROM base_positions WHERE mountpoint = $1 AND source = 'rtcm1005' ORDER BY at DESC LIMIT 1"

/* api/station.rs : position_history */
#define SQL_ST_HISTORY \
	"SELECT date_trunc('hour', at) AS h, avg(de) AS de, avg(dn) AS dn, avg(du) AS du,\n" \
	"                (array_agg(verdict ORDER BY at DESC))[1] AS verdict, count(*) AS k\n" \
	"           FROM base_network_history WHERE mountpoint = $1 AND at > now() - make_interval(secs => $2)\n" \
	"          GROUP BY 1 ORDER BY 1"

/* api/station.rs : stream_advice */
#define SQL_ST_ADVICE_BASE \
	"SELECT b.receiver, m.doc FROM bases b\n" \
	"           LEFT JOIN station_metadata m ON m.mountpoint = b.mountpoint WHERE b.mountpoint = $1"

/* api/station.rs : stream_advice */
#define SQL_ST_ADVICE_SKY \
	"SELECT at, sats, suite FROM stream_sky WHERE mountpoint = $1 ORDER BY at DESC LIMIT 1"

/* api/station.rs : stream_advice */
#define SQL_ST_ADVICE_OTHERS \
	"SELECT DISTINCT ON (mountpoint) suite FROM stream_sky\n" \
	"          WHERE mountpoint <> $1 AND at > now() - interval '1 hour'\n" \
	"          ORDER BY mountpoint, at DESC"

/* api/station.rs : stream_advice */
#define SQL_ST_ADVICE_TELEMETRY \
	"SELECT data FROM telemetry WHERE mountpoint = $1 AND at > now() - interval '1 hour'\n" \
	"          ORDER BY at DESC LIMIT 1"

/* api/station.rs : events */
#define SQL_ST_EVENTS_MIN \
	"SELECT min(seq) FROM station_events WHERE mountpoint = $1"

/* api/station.rs : events */
#define SQL_ST_EVENTS \
	"SELECT seq, at, type, severity, message, data FROM station_events\n" \
	"                  WHERE mountpoint = $1 AND seq > $2 ORDER BY seq LIMIT 256"

/* api/station.rs : metadata */
#define SQL_ST_META_RECEIVER \
	"SELECT receiver FROM bases WHERE mountpoint = $1"

/* api/station.rs : metadata */
#define SQL_ST_META_DECLARED \
	"SELECT doc, revision, updated_at FROM station_metadata WHERE mountpoint = $1"

/* api/station.rs : idempotent */
#define SQL_ST_IDEM_SANS_ATTENTE \
	"SELECT set_config('synchronous_commit', 'off', true)"

/* api/station.rs : idempotent */
#define SQL_ST_IDEM_HASH \
	"SELECT encode(sha256($1::bytea), 'hex')"

/* api/station.rs : idempotent */
#define SQL_ST_IDEM_INSERT \
	"INSERT INTO station_idempotency (mountpoint, idem_key, kind, body_sha256)\n" \
	"         VALUES ($1, $2, $3, $4) ON CONFLICT DO NOTHING"

/* api/station.rs : idempotent */
#define SQL_ST_IDEM_SEEN \
	"SELECT kind, body_sha256, http_status, response FROM station_idempotency\n" \
	"              WHERE mountpoint = $1 AND idem_key = $2"

/* api/station.rs : idempotent */
#define SQL_ST_IDEM_STATE \
	"INSERT INTO station_state (mountpoint) VALUES ($1) ON CONFLICT DO NOTHING"

/* api/station.rs : idempotent */
#define SQL_ST_IDEM_LOCK \
	"SELECT source_generation, reference_generation FROM station_state WHERE mountpoint = $1 FOR UPDATE"

/* api/station.rs : idempotent */
#define SQL_ST_IDEM_UPDATE \
	"UPDATE station_idempotency SET http_status = $3, response = $4, source_generation = $5,\n" \
	"                reference_generation = $6 WHERE mountpoint = $1 AND idem_key = $2"

/* api/station.rs : operation */
#define SQL_ST_OPERATION \
	"SELECT kind, body_sha256, http_status, response, created_at, source_generation, reference_generation\n" \
	"           FROM station_idempotency WHERE mountpoint = $1 AND idem_key = $2 AND response IS NOT NULL"

/* api/station.rs : replay_known */
#define SQL_ST_REPLAY \
	"SELECT kind, body_sha256 = encode(sha256($3::bytea), 'hex') AS same, http_status, response\n" \
	"           FROM station_idempotency WHERE mountpoint = $1 AND idem_key = $2 AND response IS NOT NULL"

/* api/station.rs : telemetry */
#define SQL_ST_TELEMETRY_INSERT \
	"INSERT INTO telemetry (mountpoint, at, data) VALUES ($1, $2, $3)"

/* api/station.rs : reference_change */
#define SQL_ST_REFCHG_INSERT \
	"INSERT INTO station_reference_declarations\n" \
	"                   (mountpoint, effective_at, reason, comment, source_generation, reference_generation_at_declaration, idem_key)\n" \
	"                 VALUES ($1, $2, $3, $4, $5, $6, $7) RETURNING id"

/* api/station.rs : reference_change */
#define SQL_ST_REFCHG_EVENT \
	"SELECT station_event($1, 'reference_change_declared', 'info', $2, $3)"

/* api/station.rs : metadata_put */
#define SQL_ST_META_UPSERT \
	"INSERT INTO station_metadata (mountpoint, doc) VALUES ($1, $2)\n" \
	"                 ON CONFLICT (mountpoint) DO UPDATE SET doc = $2, revision = station_metadata.revision + 1, updated_at = now()\n" \
	"                 RETURNING revision"

/* api/station.rs : metadata_put */
#define SQL_ST_META_EVENT \
	"SELECT station_event($1, 'metadata_declared', 'info', $2, $3)"

/* api/station.rs : metadata_put */
#define SQL_ST_META_GINAN \
	"UPDATE bases SET ginan_enabled = true, updated_at = now()\n" \
	"                      WHERE mountpoint = $1 AND NOT ginan_enabled AND state <> 'archived'"

/* api/station.rs : metadata_put */
#define SQL_ST_META_GINAN_LOG \
	"INSERT INTO moderation_log (action, target, details) VALUES ('ginan_auto_enabled', $1, $2)"

/* api/updates.rs : public_key */
#define SQL_UPD_DECLARED_KEY \
	"SELECT new_key FROM update_key_rotations ORDER BY seq DESC LIMIT 1"

/* api/updates.rs : key_rotations */
#define SQL_UPD_KEY_ROTATIONS \
	"SELECT json_build_object('statement', statement, 'signature_old', signature_old,\n" \
	"                'signature_new', signature_new)::jsonb FROM update_key_rotations ORDER BY seq"

/* api/invitations.rs : claim */
#define SQL_INV_CLAIM_ROW \
	"SELECT station_id,mountpoint,secret_sha256,scopes,state,expires_at,station_pub,token_id,receipt_token,receipt_until,receipt_ca_fp FROM station_invitations WHERE id=$1 FOR UPDATE"

/* api/invitations.rs : claim */
#define SQL_INV_CLAIM_UPDATE \
	"UPDATE station_invitations SET state='claimed',station_pub=$2,token_id=$3,receipt_token=$4,receipt_until=clock_timestamp()+interval '10 minutes',receipt_ca_fp=$5 WHERE id=$1 AND expires_at>clock_timestamp()"

/* api/invitations.rs : claim */
#define SQL_INV_CLAIM_LOG \
	"INSERT INTO moderation_log(actor,action,target,details) VALUES(NULL,'station_invitation_claimed',$1,$2)"

/* api/invitations.rs : claim */
#define SQL_INV_CLAIM_ACTIVE \
	"SELECT EXISTS(SELECT 1 FROM station_tokens WHERE token_id=$1 AND revoked_at IS NULL AND (expires_at IS NULL OR expires_at>clock_timestamp()))"

/* api/invitations.rs : confirm */
#define SQL_INV_CONFIRM_ROW \
	"SELECT state,station_pub,receipt_until FROM station_invitations WHERE id=$1 FOR UPDATE"

/* api/invitations.rs : confirm */
#define SQL_INV_CONFIRM_UPDATE \
	"UPDATE station_invitations SET state='confirmed',receipt_token=NULL WHERE id=$1"

/* api/invitations.rs : confirm */
#define SQL_INV_CONFIRM_LOG \
	"INSERT INTO moderation_log(actor,action,target,details) VALUES(NULL,'station_invitation_confirmed',$1,'{}')"

/* api/invitations.rs : expire */
#define SQL_INV_EXPIRE \
	"UPDATE station_invitations SET state='expired',receipt_token=NULL WHERE (state='issued' AND expires_at<=clock_timestamp()) OR (state='claimed' AND receipt_until<=clock_timestamp())"

/* api/pairing.rs : expire */
#define SQL_PAIRING_EXPIRE \
	"UPDATE pairing_requests SET state = 'expired', token = NULL, links = (SELECT jsonb_agg(l - 'token') FROM jsonb_array_elements(links) l), updated_at = now()\n" \
	"          WHERE state IN ('opened', 'pending', 'accepted') AND expires_at <= now() RETURNING id"

/* api/pairing.rs : load */
#define SQL_PAIRING_LOAD \
	"SELECT id, state, station_pub, commitment, station_nonce, hub_nonce, ca_fp, code, expires_at,\n" \
	"    reveal_before, mountpoint, token, scopes, name FROM pairing_requests WHERE id = $1"

/* api/pairing.rs : open */
#define SQL_PAIRING_OPEN_LOCK \
	"SELECT pg_advisory_xact_lock(2047110820)"

/* api/pairing.rs : open */
#define SQL_PAIRING_OPEN_COUNTS \
	"SELECT count(*), count(*) FILTER (WHERE peer_ip = $1)\n" \
	"           FROM pairing_requests WHERE state IN ('opened', 'pending', 'accepted') AND expires_at > clock_timestamp()"

/* api/pairing.rs : open */
#define SQL_PAIRING_OPEN_INSERT \
	"INSERT INTO pairing_requests (id, state, station_pub, commitment, hub_nonce, ca_fp, name, edition,\n" \
	"                                       version, proposed, peer_ip, expires_at, reveal_before, lat, lon, receivers, pipelines)\n" \
	"         VALUES ($1, 'opened', $2, $3, $4, $5, $6, $7, $8, $9, $10,\n" \
	"                 now() + make_interval(mins => $11), now() + make_interval(mins => $12), $13, $14, $15, $16)\n" \
	"         RETURNING expires_at, reveal_before"

/* api/pairing.rs : reveal */
#define SQL_PAIRING_REVEAL \
	"UPDATE pairing_requests SET state = 'pending', station_nonce = $2, code = $3, updated_at = now()\n" \
	"          WHERE id = $1 AND state = 'opened' AND reveal_before > clock_timestamp() AND expires_at > clock_timestamp()"

/* api/pairing.rs : reveal */
#define SQL_PAIRING_REVEAL_IP \
	"SELECT peer_ip FROM pairing_requests WHERE id = $1"

/* api/pairing.rs : poll */
#define SQL_PAIRING_POLL_DECISION \
	"SELECT decided_how, reason, decided_at FROM pairing_requests WHERE id = $1"

/* api/pairing.rs : station_bases */
#define SQL_PAIRING_LINKS \
	"SELECT links FROM pairing_requests WHERE id = $1"

/* api/pairing.rs : station_bases */
#define SQL_PAIRING_SOURCE \
	"SELECT source_user, source_password FROM bases WHERE mountpoint = $1 AND origin = 'local'"

/* api/pairing.rs : link_bases */
#define SQL_PAIRING_LINK_EXISTS \
	"SELECT EXISTS (SELECT 1 FROM bases WHERE mountpoint = $1)"

/* api/pairing.rs : link_bases */
#define SQL_PAIRING_SOURCE_IDS \
	"UPDATE bases SET source_user = COALESCE(NULLIF(source_user, ''), mountpoint),\n" \
	"                    source_password = COALESCE(NULLIF(source_password, ''), $2), updated_at = now()\n" \
	"              WHERE mountpoint = $1 AND origin = 'local'"

/* api/pairing.rs : confirm */
#define SQL_PAIRING_CONFIRM \
	"UPDATE pairing_requests SET state = 'done', token = NULL, links = (SELECT jsonb_agg(l - 'token') FROM jsonb_array_elements(links) l), updated_at = now()\n" \
	"         WHERE id = $1 AND state = 'accepted' AND expires_at > clock_timestamp()"

/* api/pairing.rs : cancel */
#define SQL_PAIRING_WITHDRAW \
	"UPDATE pairing_requests SET state = 'cancelled', decided_by = 'station', token = NULL,\n" \
	"                updated_at = now()\n" \
	"          WHERE id = $1 AND state IN ('opened', 'pending') RETURNING state"

/* api/pairing.rs : cancel */
#define SQL_PAIRING_WITHDRAW_STATE \
	"SELECT state FROM pairing_requests WHERE id = $1"

/* api/pairing.rs : list */
#define SQL_PAIRING_LIST \
	"SELECT COALESCE(json_agg(json_build_object('id', id, 'state', state, 'name', name,\n" \
	"                 'edition', edition, 'version', version, 'peer_ip', peer_ip,\n" \
	"                 'proposed', proposed, 'mountpoint', mountpoint, 'created_at', created_at,\n" \
	"                 'expires_at', expires_at, 'decided_by', decided_by, 'decided_how', decided_how,\n" \
	"                 'decided_at', decided_at, 'reason', reason, 'lat', lat, 'lon', lon, 'receivers', receivers,\n" \
	"                 'created_base', created_base, 'auto_checks', auto_checks, 'pipelines', pipelines,\n" \
	"                 'existing_base', (SELECT state FROM bases b WHERE b.mountpoint = proposed[1])) ORDER BY created_at DESC), '[]'::json)\n" \
	"           FROM pairing_requests\n" \
	"          WHERE state = 'pending' OR (state <> 'opened' AND updated_at > now() - interval '1 day')"

/* api/pairing.rs : accept */
#define SQL_PAIRING_ACCEPT_ROW \
	"SELECT state, expires_at, code FROM pairing_requests WHERE id=$1 FOR UPDATE"

/* api/pairing.rs : accept */
#define SQL_PAIRING_ACCEPT_POS \
	"SELECT lat, lon FROM pairing_requests WHERE id = $1"

/* api/pairing.rs : accept */
#define SQL_PAIRING_ACCEPT_PIPES \
	"SELECT pipelines FROM pairing_requests WHERE id = $1"

/* api/pairing.rs : accept */
#define SQL_PAIRING_ACCEPT_UPDATE \
	"UPDATE pairing_requests SET state='accepted', mountpoint=$2, token=$3, token_id=$4,\n" \
	"          scopes=$5, decided_by=$6, decided_how='admin', decided_at=now(), created_base=$7, links=$8, updated_at=now()\n" \
	"         WHERE id=$1 AND state='pending' AND expires_at > clock_timestamp()"

/* api/pairing.rs : refuse */
#define SQL_PAIRING_REFUSE \
	"UPDATE pairing_requests SET state = 'refused', decided_by = $2, decided_how = 'admin', decided_at = now(),\n" \
	"                reason = $3, token = NULL, links = (SELECT jsonb_agg(l - 'token') FROM jsonb_array_elements(links) l), updated_at = now()\n" \
	"          WHERE id = $1 AND state IN ('opened', 'pending')"

/* api/pairing_auto.rs : policy */
#define SQL_PAIRING_POLICY \
	"SELECT value FROM settings WHERE key = $1"

/* api/pairing_auto.rs : get_policy */
#define SQL_PAIRING_AUTO_TODAY \
	"SELECT count(*) FROM pairing_requests WHERE decided_how = 'auto' AND decided_at > now() - interval '1 day'"

/* api/pairing_auto.rs : put_policy */
#define SQL_PAIRING_POLICY_SAVE \
	"INSERT INTO settings (key, value, updated_at) VALUES ($1, $2, now())\n" \
	"         ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()"

/* api/pairing_auto.rs : put_policy */
#define SQL_PAIRING_POLICY_LOG \
	"INSERT INTO moderation_log (actor, action, target, details) VALUES (NULLIF($1, 0), 'pairing_auto_settings', 'appairage', $2)"

/* api/pairing_auto.rs : create_base_tx */
#define SQL_PAIRING_BASE_TAKEN \
	"SELECT EXISTS (SELECT 1 FROM bases WHERE mountpoint = $1)"

/* api/pairing_auto.rs : create_base_tx */
#define SQL_PAIRING_BASE_INSERT \
	"INSERT INTO bases (mountpoint, origin, state, identifier, country, lat, lon, qc_enabled, source_user, source_password)\n" \
	"         VALUES ($1, 'local', 'validation', $1, 'FRA', $2, $3, true, $1, $4)"

/* api/pairing_auto.rs : hub_stream_named */
#define SQL_PAIRING_HUB_STREAM \
	"SELECT EXISTS (SELECT 1 FROM ssr_config WHERE $1 IN (output_mountpoint, eph_mountpoint, ginan_mountpoint))"

/* api/pairing_auto.rs : accept_inner */
#define SQL_PAIRING_AUTO_LOCK \
	"SELECT pg_advisory_xact_lock($1)"

/* api/pairing_auto.rs : accept_inner */
#define SQL_PAIRING_AUTO_PENDING \
	"SELECT name, peer_ip, proposed, pipelines, lat, lon FROM pairing_requests\n" \
	"          WHERE id = $1 AND state = 'pending' AND expires_at > clock_timestamp() FOR UPDATE"

/* api/pairing_auto.rs : accept_inner */
#define SQL_PAIRING_AUTO_COUNTS \
	"SELECT count(*), count(*) FILTER (WHERE peer_ip = $1) FROM pairing_requests\n" \
	"          WHERE decided_how = 'auto' AND decided_at > now() - interval '1 day'"

/* api/pairing_auto.rs : accept_inner */
#define SQL_PAIRING_AUTO_EXISTS \
	"SELECT EXISTS (SELECT 1 FROM bases WHERE mountpoint = $1)"

/* api/pairing_auto.rs : accept_inner */
#define SQL_PAIRING_AUTO_CHECKS \
	"UPDATE pairing_requests SET auto_checks = $2 WHERE id = $1"

/* api/pairing_auto.rs : accept_inner */
#define SQL_PAIRING_AUTO_ACCEPT \
	"UPDATE pairing_requests SET state = 'accepted', mountpoint = $2, token = $3, token_id = $4, scopes = $5,\n" \
	"                decided_by = 'validation automatique', decided_how = 'auto', decided_at = now(),\n" \
	"                created_base = true, auto_checks = $6, links = $7, updated_at = now()\n" \
	"          WHERE id = $1 AND state = 'pending' AND expires_at > clock_timestamp()"

/* api/pairing_auto.rs : accept_inner */
#define SQL_PAIRING_AUTO_LOG \
	"INSERT INTO moderation_log (action, target, details) VALUES ('pairing_auto_accepted', $1, $2)"

/* api/pairing_auto.rs : try_accept */
#define SQL_PAIRING_AUTO_NAME_IP \
	"SELECT name, peer_ip FROM pairing_requests WHERE id = $1"

/* api/pairing_auto.rs : cancel */
#define SQL_PAIRING_CANCEL_ROW \
	"SELECT state, decided_how, token_id, mountpoint, created_base FROM pairing_requests WHERE id = $1 FOR UPDATE"

/* api/pairing_auto.rs : cancel */
#define SQL_PAIRING_CANCEL_TOKEN \
	"UPDATE station_tokens SET revoked_at = now() WHERE token_id = $1 AND revoked_at IS NULL"

/* api/pairing_auto.rs : cancel */
#define SQL_PAIRING_CANCEL_LINK_TOKENS \
	"UPDATE station_tokens SET revoked_at = now() WHERE revoked_at IS NULL AND token_id IN\n" \
	"           (SELECT l->>'token_id' FROM pairing_requests, jsonb_array_elements(COALESCE(links, '[]'::jsonb)) l WHERE id = $1)"

/* api/pairing_auto.rs : cancel */
#define SQL_PAIRING_CANCEL_LINK_BASES \
	"UPDATE bases SET state = 'archived' WHERE state = 'validation' AND mountpoint IN\n" \
	"           (SELECT l->>'mountpoint' FROM pairing_requests, jsonb_array_elements(COALESCE(links, '[]'::jsonb)) l\n" \
	"             WHERE id = $1 AND (l->>'created')::boolean)"

/* api/pairing_auto.rs : cancel */
#define SQL_PAIRING_CANCEL_BASE \
	"UPDATE bases SET state = 'archived' WHERE mountpoint = $1 AND state = 'validation'"

/* api/pairing_auto.rs : cancel */
#define SQL_PAIRING_CANCEL_UPDATE \
	"UPDATE pairing_requests SET state = 'refused', token = NULL, links = (SELECT jsonb_agg(l - 'token') FROM jsonb_array_elements(links) l), reason = $2, decided_by = $3,\n" \
	"                updated_at = now() WHERE id = $1"

/* api/pairing_auto.rs : cancel */
#define SQL_PAIRING_CANCEL_LOG \
	"INSERT INTO moderation_log (actor, action, target, details) VALUES (NULLIF($1, 0), 'pairing_auto_cancelled', $2, $3)"

/* api/rover_apps.rs : app_from_token */
#define SQL_RA_AUTH \
	"SELECT token_hash, quota_per_min, max_devices, revoked_at IS NOT NULL AS revoked,\n" \
	"                (last_used_at IS NULL OR last_used_at < now() - interval '60 seconds') AS touch\n" \
	"           FROM rover_apps WHERE id = $1"

/* api/rover_apps.rs : app_from_token */
#define SQL_RA_TOUCH \
	"UPDATE rover_apps SET last_used_at = now() WHERE id = $1"

/* api/rover_devices.rs : device_from_parts */
#define SQL_RV_DEVICE_AUTH \
	"SELECT token_hash, ntrip_user_hash, scopes, revoked_at IS NOT NULL AS revoked,\n" \
	"                (last_used_at IS NULL OR last_used_at < now() - interval '60 seconds') AS touch\n" \
	"           FROM rover_devices WHERE id = $1"

/* api/rover_devices.rs : device_from_parts */
#define SQL_RV_DEVICE_TOUCH \
	"UPDATE rover_devices SET last_used_at = now() WHERE id = $1"

/* api/rover_devices.rs : create */
#define SQL_RV_DEVICES_COUNT_OWNER \
	"SELECT count(*) FROM rover_devices WHERE owner_id = $1 AND revoked_at IS NULL"

/* api/rover_devices.rs : create */
#define SQL_RV_DEVICES_COUNT_APP \
	"SELECT count(*) FROM rover_devices WHERE app_id = $1 AND revoked_at IS NULL"

/* api/rover_devices.rs : create */
#define SQL_RV_DEVICES_INSERT \
	"INSERT INTO rover_devices (id, owner_id, app_id, name, token_hash, ntrip_user_hash, scopes)\n" \
	"         VALUES ($1, $2, $3, $4, $5, $6, $7)"

/* api/rover_devices.rs : list */
#define SQL_RV_DEVICES_LIST \
	"SELECT d.id, d.name, d.scopes, d.app_id, d.created_at, d.last_used_at, d.revoked_at,\n" \
	"                (SELECT count(*) FROM sessions s WHERE s.ended_at IS NULL AND s.user_hash = d.ntrip_user_hash) AS open_sessions\n" \
	"           FROM rover_devices d\n" \
	"          WHERE ($1 OR d.owner_id = $2 OR d.app_id = $3) ORDER BY d.created_at DESC LIMIT 500"

/* api/rover_devices.rs : revoke */
#define SQL_RV_DEVICES_REVOKE \
	"UPDATE rover_devices SET revoked_at = now()\n" \
	"          WHERE id = $1 AND revoked_at IS NULL AND ($2 OR owner_id = $3 OR app_id = $4)"

/* api/rover_devices.rs : erase */
#define SQL_RV_ERASED \
	"SELECT owner_id, app_id, erased_at FROM rover_erasures WHERE device_id = $1"

/* api/rover_devices.rs : erase */
#define SQL_RV_ERASE_DEVICE \
	"SELECT owner_id, app_id, ntrip_user_hash FROM rover_devices WHERE id = $1"

/* api/rover_devices.rs : erase */
#define SQL_RV_ERASE_JOBS \
	"SELECT id FROM rinex_jobs WHERE device_id = $1\n" \
	"         UNION ALL SELECT id FROM ppk_jobs WHERE device_id = $1"

/* api/rover_devices.rs : erase */
#define SQL_RV_ERASE_OPEN \
	"SELECT caster_id FROM sessions WHERE user_hash = ANY($1) AND ended_at IS NULL"

/* api/rover_devices.rs : erase */
#define SQL_RV_ERASE_GGA \
	"DELETE FROM gga_points WHERE session_id IN (SELECT id FROM sessions WHERE user_hash = ANY($1))"

/* api/rover_devices.rs : erase */
#define SQL_RV_ERASE_SESSIONS \
	"DELETE FROM sessions WHERE user_hash = ANY($1) AND ended_at IS NOT NULL"

/* api/rover_devices.rs : erase */
#define SQL_RV_ERASE_DETACH \
	"UPDATE sessions SET user_hash = NULL,\n" \
	"                lat = round(lat::numeric, 1)::float8, lon = round(lon::numeric, 1)::float8\n" \
	"          WHERE user_hash = ANY($1)"

/* api/rover_devices.rs : erase */
#define SQL_RV_ERASE_DELETE \
	"DELETE FROM rover_devices WHERE id = $1"

/* api/rover_devices.rs : erase */
#define SQL_RV_ERASE_RECORD \
	"INSERT INTO rover_erasures (device_id, owner_id, app_id) VALUES ($1, $2, $3) RETURNING erased_at"

/* api/rover_devices.rs : session */
#define SQL_RV_SESSION \
	"SELECT s.id, s.started_at, s.mountpoint, s.virtual_mountpoint, s.distance_km, s.sent_bytes,\n" \
	"                s.user_agent, s.vbs_active,\n" \
	"                r.class, r.last_quality, r.gga_count, r.gga_bad_count, r.last_diff_age, r.fix_losses,\n" \
	"                COALESCE((SELECT array_agg(f.code ORDER BY f.code) FROM rover_flags f\n" \
	"                           WHERE f.session_id = s.id AND f.closed_at IS NULL), '{}') AS flags\n" \
	"           FROM sessions s LEFT JOIN rover_sessions r ON r.session_id = s.id\n" \
	"          WHERE s.ended_at IS NULL AND s.kind = 'client' AND s.user_hash = ANY($1)\n" \
	"          ORDER BY s.started_at DESC LIMIT 4"

/* api/rover_devices.rs : session */
#define SQL_RV_SESSION_LATENCY \
	"SELECT DISTINCT ON (mountpoint) mountpoint, latency_ms_avg FROM stream_qc\n" \
	"              WHERE mountpoint = ANY($1) AND at > now() - interval '2 minutes'\n" \
	"              ORDER BY mountpoint, at DESC"

/* api/updates.rs : release_create */
#define SQL_UPD_REL_EXISTS \
	"SELECT EXISTS (SELECT 1 FROM update_releases WHERE version = $1 AND edition = $2 AND arch = $3)"

/* api/updates.rs : release_create */
#define SQL_UPD_REL_INSERT \
	"INSERT INTO update_releases (version, edition, arch, size, sha256, notes, manifest, signature, published_at, published_by)\n" \
	"         VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9, $10) RETURNING id"

/* api/updates.rs : release_create */
#define SQL_UPD_REL_LOG \
	"INSERT INTO moderation_log (actor, action, target, details) VALUES (NULLIF($1, 0), 'update_release_published', $2, $3)"

/* api/updates.rs : release_list */
#define SQL_UPD_REL_LIST \
	"SELECT r.*, (SELECT count(*) FROM update_rollouts o WHERE o.release_id = r.id) AS rollouts\n" \
	"           FROM update_releases r ORDER BY published_at DESC LIMIT 200"

/* api/updates.rs : release_signed */
#define SQL_UPD_REL_SIGNED \
	"SELECT version, edition, arch, manifest, signature FROM update_releases WHERE id = $1"

/* api/updates.rs : release_binary */
#define SQL_UPD_REL_BINARY \
	"SELECT version, edition, arch FROM update_releases WHERE id = $1"

/* api/updates.rs : release_delete */
#define SQL_UPD_REL_ACTIVE \
	"SELECT EXISTS (SELECT 1 FROM update_rollouts WHERE release_id = $1 AND state IN ('planned', 'running', 'paused'))"

/* api/updates.rs : release_delete */
#define SQL_UPD_REL_DELETE \
	"DELETE FROM update_releases WHERE id = $1 RETURNING version, edition, arch"

/* api/updates.rs : candidates */
#define SQL_UPD_CANDIDATES \
	"SELECT b.mountpoint, v.edition, v.arch FROM bases b\n" \
	"           LEFT JOIN station_versions v ON v.mountpoint = b.mountpoint\n" \
	"          WHERE b.origin = 'local' AND b.state IN ('active', 'degraded')\n" \
	"            AND ($1 OR b.mountpoint = ANY($2) OR ($3::text IS NOT NULL AND b.network = $3))\n" \
	"          ORDER BY b.mountpoint"

/* api/updates.rs : rollout_create */
#define SQL_UPD_RO_RELEASE \
	"SELECT version, edition, arch FROM update_releases WHERE id = $1"

/* api/updates.rs : rollout_create */
#define SQL_UPD_RO_INSERT \
	"INSERT INTO update_rollouts (release_id, name, plan, max_failures, created_by) VALUES ($1, $2, $3, $4, $5) RETURNING id"

/* api/updates.rs : rollout_create */
#define SQL_UPD_RO_SLOT \
	"INSERT INTO station_updates (rollout_id, release_id, mountpoint, batch, not_before, not_after) VALUES ($1, $2, $3, $4, $5, $6)"

/* api/updates.rs : rollout_create */
#define SQL_UPD_RO_EVENT \
	"SELECT station_event($1, 'update_planned', 'info', $2, $3)"

/* api/updates.rs : rollout_create */
#define SQL_UPD_RO_LOG \
	"INSERT INTO moderation_log (actor, action, target, details) VALUES (NULLIF($1, 0), 'update_rollout_created', $2, $3)"

/* api/updates.rs : rollout_json */
#define SQL_UPD_RO_GET \
	"SELECT o.*, r.version, r.edition, r.arch FROM update_rollouts o JOIN update_releases r ON r.id = o.release_id WHERE o.id = $1"

/* api/updates.rs : rollout_json */
#define SQL_UPD_RO_STATIONS \
	"SELECT id, mountpoint, batch, not_before, not_after, state, reason, served_at, reported_at, duration_s, stream_gap_s\n" \
	"           FROM station_updates WHERE rollout_id = $1 ORDER BY batch, mountpoint"

/* api/updates.rs : rollout_list */
#define SQL_UPD_RO_LIST \
	"SELECT o.id, o.name, o.state, o.failures, o.max_failures, o.created_at, r.version, r.edition, r.arch,\n" \
	"                (SELECT count(*) FROM station_updates s WHERE s.rollout_id = o.id) AS n,\n" \
	"                (SELECT count(*) FROM station_updates s WHERE s.rollout_id = o.id AND s.state = 'confirmed') AS confirmed\n" \
	"           FROM update_rollouts o JOIN update_releases r ON r.id = o.release_id ORDER BY o.created_at DESC LIMIT 100"

/* api/updates.rs : set_rollout_state */
#define SQL_UPD_RO_STATE \
	"UPDATE update_rollouts SET state = $2, updated_at = now() WHERE id = $1 AND state = ANY($3)"

/* api/updates.rs : set_rollout_state */
#define SQL_UPD_RO_CANCEL_ENTRIES \
	"UPDATE station_updates SET state = 'cancelled', updated_at = now() WHERE rollout_id = $1 AND state IN ('planned', 'served', 'skipped')"

/* api/updates.rs : set_rollout_state */
#define SQL_UPD_RO_STATE_LOG \
	"INSERT INTO moderation_log (actor, action, target, details) VALUES (NULLIF($1, 0), $2, $3, '{}'::jsonb)"

/* api/updates.rs : rollout_resume */
#define SQL_UPD_RO_RESUME \
	"UPDATE update_rollouts SET failures = 0 WHERE id = $1 AND state = 'paused'"

/* api/updates.rs : fleet */
#define SQL_UPD_FLEET \
	"SELECT COALESCE(edition, '?') AS edition, COALESCE(arch, '?') AS arch, COALESCE(version, '?') AS version,\n" \
	"                count(*) AS n, max(v.updated_at) AS updated_at\n" \
	"           FROM station_versions v JOIN bases b ON b.mountpoint = v.mountpoint AND b.state <> 'archived'\n" \
	"          GROUP BY 1, 2, 3 ORDER BY 1, 2, 3"

/* api/updates.rs : rotate_key */
#define SQL_UPD_ROT_SEQ \
	"SELECT COALESCE(max(seq), 0) + 1 FROM update_key_rotations"

/* api/updates.rs : rotate_key */
#define SQL_UPD_ROT_RELEASES \
	"SELECT id, manifest FROM update_releases"

/* api/updates.rs : rotate_key */
#define SQL_UPD_ROT_FIRMWARES \
	"SELECT id, manifest FROM receiver_firmwares"

/* api/updates.rs : rotate_key */
#define SQL_UPD_ROT_INSERT \
	"INSERT INTO update_key_rotations (seq, old_key, new_key, statement, signature_old, signature_new, reason, rotated_by)\n" \
	"             VALUES ($1, $2, $3, $4, $5, $6, $7, NULLIF($8, 0))"

/* api/updates.rs : rotate_key */
#define SQL_UPD_ROT_REL_SIG \
	"UPDATE update_releases SET signature = $2 WHERE id = $1"

/* api/updates.rs : rotate_key */
#define SQL_UPD_ROT_FW_SIG \
	"UPDATE receiver_firmwares SET signature = $2 WHERE id = $1"

/* api/updates.rs : rotate_key */
#define SQL_UPD_ROT_EVENTS \
	"SELECT count(station_event(mountpoint, 'update_key_rotation', 'warning', $1, $2))\n" \
	"               FROM bases WHERE state <> 'archived'"

/* api/updates.rs : rotate_key */
#define SQL_UPD_ROT_LOG \
	"INSERT INTO moderation_log (actor, action, target, details) VALUES (NULLIF($1, 0), 'update_key_rotated', '*', $2)"

/* api/updates.rs : current_entry */
#define SQL_UPD_ST_ENTRY \
	"SELECT s.id, s.rollout_id, s.release_id, s.not_before, s.not_after, s.state, o.state AS rollout_state,\n" \
	"                r.version, r.edition, r.arch, r.size, r.sha256, r.notes, r.manifest, r.signature\n" \
	"           FROM station_updates s\n" \
	"           JOIN update_rollouts o ON o.id = s.rollout_id\n" \
	"           JOIN update_releases r ON r.id = s.release_id\n" \
	"          WHERE s.mountpoint = $1 AND s.state IN ('planned', 'served', 'skipped', 'downloading')\n" \
	"            AND o.state IN ('planned', 'running') AND s.not_after > now()\n" \
	"          ORDER BY s.not_before LIMIT 1"

/* api/updates.rs : station_update */
#define SQL_UPD_ST_SERVED \
	"UPDATE station_updates SET state = 'served', served_at = now(), updated_at = now() WHERE id = $1 AND state = 'planned'"

/* api/updates.rs : station_update */
#define SQL_UPD_ST_RUNNING \
	"UPDATE update_rollouts SET state = 'running', updated_at = now() WHERE id = $1 AND state = 'planned'"

/* api/updates.rs : station_binary */
#define SQL_UPD_ST_BINARY \
	"SELECT r.version, r.edition, r.arch, r.size, r.sha256 FROM station_updates s JOIN update_releases r ON r.id = s.release_id\n" \
	"          WHERE s.id = $1 AND s.mountpoint = $2 AND s.state NOT IN ('cancelled')"

/* api/updates.rs : station_binary */
#define SQL_UPD_ST_DOWNLOADING \
	"UPDATE station_updates SET state = 'downloading', updated_at = now() WHERE id = $1 AND state IN ('planned', 'served', 'skipped')"

/* api/updates.rs : station_report */
#define SQL_UPD_REP_SELECT \
	"SELECT s.rollout_id, s.release_id, s.state, s.served_at, r.version, r.edition, r.arch\n" \
	"           FROM station_updates s JOIN update_releases r ON r.id = s.release_id WHERE s.id = $1 AND s.mountpoint = $2"

/* api/updates.rs : station_report */
#define SQL_UPD_REP_UPDATE \
	"UPDATE station_updates SET state = $2, reason = $3, reported_at = now(), duration_s = $4, stream_gap_s = $5, updated_at = now() WHERE id = $1"

/* api/updates.rs : station_report */
#define SQL_UPD_REP_VERSION \
	"INSERT INTO station_versions (mountpoint, edition, arch, version, source, updated_at) VALUES ($1, $2, $3, $4, 'confirmed', now())\n" \
	"                 ON CONFLICT (mountpoint) DO UPDATE SET edition = EXCLUDED.edition, arch = EXCLUDED.arch, version = EXCLUDED.version, source = 'confirmed', updated_at = now()"

/* api/updates.rs : station_report */
#define SQL_UPD_REP_FAILURES \
	"UPDATE update_rollouts SET failures = failures + 1, updated_at = now() WHERE id = $1 RETURNING failures, max_failures, state"

/* api/updates.rs : station_report */
#define SQL_UPD_REP_PAUSED \
	"UPDATE update_rollouts SET state = 'paused', updated_at = now() WHERE id = $1"

/* api/updates.rs : station_report */
#define SQL_UPD_REP_DONE \
	"UPDATE update_rollouts SET state = 'done', updated_at = now() WHERE id = $1 AND state = 'running'\n" \
	"               AND NOT EXISTS (SELECT 1 FROM station_updates WHERE rollout_id = $1 AND state IN ('planned', 'served', 'skipped', 'downloading', 'applied'))"

/* api/updates.rs : station_report */
#define SQL_UPD_REP_EVENT \
	"SELECT station_event($1, 'update_reported', $2, $3, $4)"

/* api/receivers.rs : firmware_upload */
#define SQL_FW_EXISTS \
	"SELECT EXISTS (SELECT 1 FROM receiver_firmwares WHERE brand = $1 AND product = $2 AND version = $3)"

/* api/receivers.rs : firmware_upload */
#define SQL_FW_INSERT \
	"INSERT INTO receiver_firmwares (brand, product, version, file_name, size, sha256, notes, manifest, signature, uploaded_at, uploaded_by)\n" \
	"         VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9, $10, $11) RETURNING id"

/* api/receivers.rs : firmware_upload */
#define SQL_FW_LOG \
	"INSERT INTO moderation_log (actor, action, target, details) VALUES (NULLIF($1, 0), 'receiver_firmware_uploaded', $2, $3)"

/* api/receivers.rs : firmware_list */
#define SQL_FW_LIST \
	"SELECT f.*, (SELECT count(*) FROM receiver_updates r WHERE r.firmware_id = f.id) AS orders,\n" \
	"                (SELECT count(*) FROM receiver_updates r WHERE r.firmware_id = f.id AND r.state = 'installed') AS installed\n" \
	"           FROM receiver_firmwares f ORDER BY brand, product, uploaded_at DESC LIMIT 500"

/* api/receivers.rs : firmware_delete */
#define SQL_FW_DEL_ACTIVE \
	"SELECT EXISTS (SELECT 1 FROM receiver_updates WHERE firmware_id = $1 AND state IN ('planned', 'served', 'downloading', 'running'))"

/* api/receivers.rs : firmware_delete */
#define SQL_FW_DEL_USED \
	"SELECT EXISTS (SELECT 1 FROM receiver_updates WHERE firmware_id = $1)"

/* api/receivers.rs : firmware_delete */
#define SQL_FW_DEL_SHA \
	"SELECT sha256 FROM receiver_firmwares WHERE id = $1"

/* api/receivers.rs : firmware_delete */
#define SQL_FW_DEL_KEEP \
	"UPDATE receiver_firmwares SET notes = notes || ' [fichier retiré]' WHERE id = $1 AND notes NOT LIKE '%[fichier retiré]%'"

/* api/receivers.rs : firmware_delete */
#define SQL_FW_DEL_DELETE \
	"DELETE FROM receiver_firmwares WHERE id = $1"

/* api/receivers.rs : firmware_delete */
#define SQL_FW_DEL_STILL \
	"SELECT EXISTS (SELECT 1 FROM receiver_firmwares WHERE sha256 = $1 AND notes NOT LIKE '%[fichier retiré]%')"

/* api/receivers.rs : firmware_delete */
#define SQL_FW_DEL_LOG \
	"INSERT INTO moderation_log (actor, action, target, details) VALUES (NULLIF($1, 0), 'receiver_firmware_deleted', $2, $3)"

/* api/receivers.rs : order_create */
#define SQL_RO_FW \
	"SELECT brand, product, version, notes FROM receiver_firmwares WHERE id = $1"

/* api/receivers.rs : order_create */
#define SQL_RO_KNOWN \
	"SELECT EXISTS (SELECT 1 FROM bases WHERE mountpoint = $1)"

/* api/receivers.rs : order_create */
#define SQL_RO_INSERT \
	"INSERT INTO receiver_updates (firmware_id, mountpoint, not_before, not_after, created_by) VALUES ($1, $2, $3, $4, $5) RETURNING id"

/* api/receivers.rs : order_create */
#define SQL_RO_EVENT \
	"SELECT station_event($1, 'receiver_update_planned', 'info', $2, $3)"

/* api/receivers.rs : order_create */
#define SQL_RO_LOG \
	"INSERT INTO moderation_log (actor, action, target, details) VALUES (NULLIF($1, 0), 'receiver_update_ordered', $2, $3)"

/* api/receivers.rs : check_stalled */
#define SQL_RO_STALLED \
	"SELECT r.id, r.mountpoint, f.product, f.version FROM receiver_updates r\n" \
	"           JOIN receiver_firmwares f ON f.id = r.firmware_id\n" \
	"          WHERE r.state = 'served' AND r.not_after > now()\n" \
	"            AND GREATEST(r.served_at, r.not_before) < now() - make_interval(mins => $1)"

/* api/receivers.rs : check_stalled */
#define SQL_RO_STALLED_OPEN \
	"SELECT key FROM alerts WHERE resolved_at IS NULL AND key LIKE 'receiver:update-stalled:%'"

/* api/receivers.rs : order_list */
#define SQL_RO_LIST \
	"SELECT r.*, f.brand, f.product, f.version FROM receiver_updates r JOIN receiver_firmwares f ON f.id = r.firmware_id\n" \
	"          WHERE ($1::text IS NULL OR r.mountpoint = $1) ORDER BY r.created_at DESC LIMIT $2"

/* api/receivers.rs : order_cancel */
#define SQL_RO_CANCEL \
	"UPDATE receiver_updates SET state = 'cancelled', reason = 'annulé par un administrateur', updated_at = now()\n" \
	"          WHERE id = $1 AND state IN ('planned', 'served') RETURNING mountpoint"

/* api/receivers.rs : order_cancel */
#define SQL_RO_CANCEL_EVENT \
	"SELECT station_event($1, 'receiver_update_planned', 'info', 'mise à jour du récepteur annulée', $2)"

/* api/receivers.rs : order_cancel */
#define SQL_RO_CANCEL_LOG \
	"INSERT INTO moderation_log (actor, action, target, details) VALUES (NULLIF($1, 0), 'receiver_update_cancelled', $2, $3)"

/* api/receivers.rs : base_receiver */
#define SQL_RO_BASE \
	"SELECT b.receiver, m.doc AS declared, m.revision, m.updated_at AS declared_at,\n" \
	"                a.codes AS advice, a.at AS advice_at, v.edition, v.arch, v.version AS station_version, v.source AS version_source,\n" \
	"                t.data AS telemetry, t.at AS telemetry_at\n" \
	"           FROM bases b\n" \
	"           LEFT JOIN station_metadata m ON m.mountpoint = b.mountpoint\n" \
	"           LEFT JOIN station_advice_state a ON a.mountpoint = b.mountpoint\n" \
	"           LEFT JOIN station_versions v ON v.mountpoint = b.mountpoint\n" \
	"           LEFT JOIN LATERAL (SELECT data, at FROM telemetry WHERE mountpoint = b.mountpoint\n" \
	"                               AND at > now() - interval '1 hour' ORDER BY at DESC LIMIT 1) t ON true\n" \
	"          WHERE b.mountpoint = $1"

/* api/receivers.rs : base_receiver */
#define SQL_RO_BASE_ORDERS \
	"SELECT r.*, f.brand, f.product, f.version FROM receiver_updates r JOIN receiver_firmwares f ON f.id = r.firmware_id\n" \
	"          WHERE r.mountpoint = $1 ORDER BY r.created_at DESC LIMIT 20"

/* api/receivers.rs : station_order */
#define SQL_RO_ST_ORDER \
	"SELECT r.id, r.state, r.not_before, r.not_after, f.brand, f.product, f.version, f.file_name, f.size,\n" \
	"                f.sha256, f.notes, f.manifest, f.signature\n" \
	"           FROM receiver_updates r JOIN receiver_firmwares f ON f.id = r.firmware_id\n" \
	"          WHERE r.mountpoint = $1 AND r.state IN ('planned', 'served', 'downloading', 'running')\n" \
	"            AND r.not_after > now()\n" \
	"          ORDER BY r.not_before LIMIT 1"

/* api/receivers.rs : station_order */
#define SQL_RO_ST_SERVED \
	"UPDATE receiver_updates SET state = 'served', served_at = now(), updated_at = now() WHERE id = $1 AND state = 'planned'"

/* api/receivers.rs : station_file */
#define SQL_RO_ST_FILE \
	"SELECT f.sha256 FROM receiver_updates r JOIN receiver_firmwares f ON f.id = r.firmware_id\n" \
	"          WHERE r.id = $1 AND r.mountpoint = $2 AND r.state IN ('planned', 'served', 'downloading', 'running')"

/* api/receivers.rs : station_report */
#define SQL_RO_REP_SELECT \
	"SELECT r.state, f.product, f.version FROM receiver_updates r JOIN receiver_firmwares f ON f.id = r.firmware_id\n" \
	"          WHERE r.id = $1 AND r.mountpoint = $2"

/* api/receivers.rs : station_report */
#define SQL_RO_REP_UPDATE \
	"UPDATE receiver_updates SET state = $2, reason = $3, before_version = COALESCE($4, before_version),\n" \
	"                after_version = COALESCE($5, after_version), reported_at = now(), updated_at = now() WHERE id = $1"

/* api/receivers.rs : station_report */
#define SQL_RO_REP_EVENT \
	"SELECT station_event($1, 'receiver_update_reported', 'info', $2, $3)"

/* api/rover_events.rs : emit */
#define SQL_RE_EMIT_SEQ \
	"UPDATE rover_devices SET event_seq = event_seq + 1 WHERE id = $1 RETURNING event_seq"

/* api/rover_events.rs : emit */
#define SQL_RE_EMIT_INSERT \
	"INSERT INTO rover_events (device_id, seq, type, severity, session_id, mountpoint, data, message)\n" \
	"         VALUES ($1, $2, $3, $4, $5, $6, $7, $8)"

/* api/rover_events.rs : load_events */
#define SQL_RE_LOAD \
	"SELECT seq, at, type, severity, session_id, mountpoint, data, message\n" \
	"           FROM rover_events WHERE device_id = $1 AND seq > $2 ORDER BY seq LIMIT 200"

/* api/rover_events.rs : events */
#define SQL_RE_CURSOR \
	"SELECT d.event_seq, (SELECT min(seq) FROM rover_events e WHERE e.device_id = d.id)\n" \
	"               FROM rover_devices d WHERE d.id = $1"

/* api/rover_events.rs : operator_message */
#define SQL_RE_MSG_ALL \
	"SELECT id FROM rover_devices WHERE revoked_at IS NULL ORDER BY id"

/* api/rover_events.rs : operator_message */
#define SQL_RE_MSG_SERVED \
	"SELECT DISTINCT w.device_id FROM rover_watch w\n" \
	"               JOIN rover_devices d ON d.id = w.device_id AND d.revoked_at IS NULL\n" \
	"              WHERE w.served = ANY($1) ORDER BY 1"

/* api/rover_rinex.rs : own_job */
#define SQL_RJ_OWN \
	"SELECT * FROM rinex_jobs WHERE id = $1 AND device_id = $2"

/* api/rover_ws.rs : session */
#define SQL_RWS_CURSOR \
	"SELECT COALESCE(max(seq), 0) FROM rover_events WHERE device_id = $1"

/* api/rover_rinex.rs : create */
#define SQL_RJ_IDEM \
	"SELECT * FROM rinex_jobs WHERE device_id = $1 AND idem_key = $2"

/* api/rover_rinex.rs : create */
#define SQL_RJ_BASE \
	"SELECT origin, state, rinex_allowed FROM bases WHERE mountpoint = $1"

/* api/rover_rinex.rs : create */
#define SQL_RJ_TODAY \
	"SELECT count(*) FROM rinex_jobs WHERE device_id = $1 AND created_at > now() - interval '24 hours'"

/* api/rover_rinex.rs : create */
#define SQL_RJ_INSERT \
	"INSERT INTO rinex_jobs (id, device_id, idem_key, body_sha256, mountpoint, from_utc, to_utc, interval_s, systems)\n" \
	"         VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9)\n" \
	"         ON CONFLICT (device_id, idem_key) DO NOTHING RETURNING *"

/* api/rover_rinex.rs : create */
#define SQL_RJ_IDEM2 \
	"SELECT * FROM rinex_jobs WHERE device_id = $1 AND idem_key = $2"

/* api/rover_rinex.rs : run_job */
#define SQL_RJ_FAILED \
	"UPDATE rinex_jobs SET state = 'failed', error = $2, finished_at = now() WHERE id = $1"

/* api/rover_rinex.rs : run_job_inner */
#define SQL_RJ_RUNNING \
	"UPDATE rinex_jobs SET state = 'running' WHERE id = $1"

/* api/rover_rinex.rs : run_job_inner */
#define SQL_RJ_LOAD \
	"SELECT * FROM rinex_jobs WHERE id = $1"

/* api/rover_rinex.rs : run_job_inner */
#define SQL_RJ_DONE \
	"UPDATE rinex_jobs SET state = $2, receipt = $3, finished_at = now() WHERE id = $1"

/* api/rover_rinex.rs : produce */
#define SQL_RJ_PRODUCE \
	"SELECT b.ref_x, b.ref_y, b.ref_z, b.ref_source, COALESCE(s.reference_generation, 0) AS gen,\n" \
	"                m.doc AS meta, base_antenna(b.mountpoint, b.receiver) AS antenna\n" \
	"           FROM bases b LEFT JOIN station_state s ON s.mountpoint = b.mountpoint\n" \
	"           LEFT JOIN station_metadata m ON m.mountpoint = b.mountpoint\n" \
	"          WHERE b.mountpoint = $1"

/* api/rover_ppk.rs : create */
#define SQL_PPK_IDEM \
	"SELECT * FROM ppk_jobs WHERE device_id = $1 AND idem_key = $2"

/* api/rover_ppk.rs : create */
#define SQL_PPK_BASE \
	"SELECT origin, state, rinex_allowed FROM bases WHERE mountpoint = $1"

/* api/rover_ppk.rs : create */
#define SQL_PPK_TODAY \
	"SELECT count(*) FROM ppk_jobs WHERE device_id = $1 AND created_at > now() - interval '24 hours'"

/* api/rover_ppk.rs : create */
#define SQL_PPK_INSERT \
	"INSERT INTO ppk_jobs (id, device_id, idem_key, body_sha256, mountpoint, rover_bytes, q)\n" \
	"         VALUES ($1, $2, $3, $4, $5, $6, $7)\n" \
	"         ON CONFLICT (device_id, idem_key) DO NOTHING RETURNING *"

/* api/rover_ppk.rs : create */
#define SQL_PPK_IDEM2 \
	"SELECT * FROM ppk_jobs WHERE device_id = $1 AND idem_key = $2"

/* api/rover_ppk.rs : own_job */
#define SQL_PPK_OWN \
	"SELECT * FROM ppk_jobs WHERE id = $1 AND device_id = $2"

/* api/rover_ppk.rs : run_job */
#define SQL_PPK_FAILED \
	"UPDATE ppk_jobs SET state = 'failed', error = $2, finished_at = now() WHERE id = $1"

/* api/rover_ppk.rs : run_job_inner */
#define SQL_PPK_RUNNING \
	"UPDATE ppk_jobs SET state = 'running' WHERE id = $1"

/* api/rover_ppk.rs : run_job_inner */
#define SQL_PPK_LOAD \
	"SELECT * FROM ppk_jobs WHERE id = $1"

/* api/rover_ppk.rs : run_job_inner */
#define SQL_PPK_BASE_REF \
	"SELECT b.ref_x, b.ref_y, b.ref_z, b.ref_source, b.ref_frame, b.receiver,\n" \
	"                COALESCE(s.reference_generation, 0) AS gen, base_antenna(b.mountpoint, b.receiver) AS antenna\n" \
	"           FROM bases b LEFT JOIN station_state s ON s.mountpoint = b.mountpoint\n" \
	"          WHERE b.mountpoint = $1"

/* api/rover_ppk.rs : run_job_inner */
#define SQL_PPK_DONE \
	"UPDATE ppk_jobs SET state = $2, summary = $3, from_utc = $4, to_utc = $5, finished_at = now() WHERE id = $1"

/* reports.rs : record */
#define SQL_REP_RECORD \
	"INSERT INTO error_reports (origin, reporter, software, version, platform, level, code, message,\n" \
	"                                    context, fingerprint, hour, last_report_id)\n" \
	"         VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9, $10, date_trunc('hour', now()), $11)\n" \
	"         ON CONFLICT (origin, reporter, fingerprint, hour) DO UPDATE SET\n" \
	"           count = error_reports.count + CASE WHEN EXCLUDED.last_report_id IS NOT NULL\n" \
	"                     AND EXCLUDED.last_report_id = error_reports.last_report_id THEN 0 ELSE 1 END,\n" \
	"           last_at = now(), message = EXCLUDED.message, context = EXCLUDED.context,\n" \
	"           version = EXCLUDED.version, last_report_id = EXCLUDED.last_report_id"

/* api/reports.rs : groups */
#define SQL_REP_GROUPS \
	"SELECT r.fingerprint, min(r.origin) AS origin, min(r.software) AS software, min(r.code) AS code,\n" \
	"                max(r.level) AS level, sum(r.count)::bigint AS total, count(DISTINCT r.reporter) AS reporters,\n" \
	"                min(r.first_at) AS first_at, max(r.last_at) AS last_at,\n" \
	"                array_agg(DISTINCT r.version) AS versions,\n" \
	"                COALESCE(s.status, 'open') AS status, COALESCE(s.note, '') AS note,\n" \
	"                (array_agg(r.message ORDER BY r.last_at DESC))[1] AS message,\n" \
	"                (array_agg(r.context ORDER BY r.last_at DESC))[1:$4] AS contexts,\n" \
	"                (array_agg(DISTINCT r.reporter))[1:20] AS reporter_list\n" \
	"           FROM error_reports r LEFT JOIN error_report_status s ON s.fingerprint = r.fingerprint\n" \
	"          WHERE r.last_at > now() - make_interval(hours => $1::int)\n" \
	"            AND ($2::text IS NULL OR r.origin = $2)\n" \
	"          GROUP BY r.fingerprint, s.status, s.note\n" \
	"         HAVING ($3::text IS NULL OR COALESCE(s.status, 'open') = $3)\n" \
	"          ORDER BY max(r.level) ASC, sum(r.count) DESC\n" \
	"          LIMIT 500"

/* api/reports.rs : export */
#define SQL_REP_INSTANCE \
	"SELECT instance_id::text FROM hub_instance"

/* api/reports.rs : set_status */
#define SQL_REP_STATUS \
	"INSERT INTO error_report_status (fingerprint, status, note, updated_by)\n" \
	"         SELECT $1, $2, $3, $4 WHERE EXISTS (SELECT 1 FROM error_reports WHERE fingerprint = $1)\n" \
	"         ON CONFLICT (fingerprint) DO UPDATE SET status = EXCLUDED.status, note = EXCLUDED.note,\n" \
	"           updated_by = EXCLUDED.updated_by, updated_at = now()"

/* api/search.rs : search */
#define SQL_SEARCH_BASES \
	"SELECT mountpoint, identifier, network, country, state, origin FROM bases\n" \
	"          WHERE ($3::bigint IS NULL OR owner_id = $3)\n" \
	"            AND (mountpoint ILIKE $1 OR identifier ILIKE $1 OR network ILIKE $1 OR country ILIKE $1)\n" \
	"          ORDER BY (mountpoint ILIKE $4) DESC, mountpoint LIMIT $2"

/* api/search.rs : search */
#define SQL_SEARCH_RTCM \
	"SELECT b.mountpoint, b.receiver, s.suite FROM bases b\n" \
	"           LEFT JOIN LATERAL (SELECT suite FROM stream_sky k WHERE k.mountpoint = b.mountpoint\n" \
	"                               AND k.at > now() - interval '1 hour' ORDER BY k.at DESC LIMIT 1) s ON true\n" \
	"          WHERE ($3::bigint IS NULL OR b.owner_id = $3)\n" \
	"            AND ($4::text IS NOT NULL AND s.suite->'types' ? $4\n" \
	"                 OR b.receiver->>'receiver' ILIKE $1 OR b.receiver->>'antenna' ILIKE $1\n" \
	"                 OR b.receiver->>'firmware' ILIKE $1)\n" \
	"          ORDER BY b.mountpoint LIMIT $2"

/* api/search.rs : search */
#define SQL_SEARCH_ALERTS \
	"SELECT a.key, a.level, a.message, a.mountpoint, a.resolved_at IS NULL AS open FROM alerts a\n" \
	"          WHERE (a.resolved_at IS NULL OR a.opened_at > now() - interval '7 days')\n" \
	"            AND ($3::bigint IS NULL OR a.mountpoint IN (SELECT mountpoint FROM bases WHERE owner_id = $3))\n" \
	"            AND (a.key ILIKE $1 OR a.message ILIKE $1 OR a.mountpoint ILIKE $1)\n" \
	"          ORDER BY a.resolved_at IS NULL DESC, a.opened_at DESC LIMIT $2"

/* api/search.rs : search */
#define SQL_SEARCH_SESSIONS \
	"SELECT id, kind, mountpoint, virtual_mountpoint, user_agent, ip, ended_at IS NULL AS open FROM sessions\n" \
	"              WHERE (ended_at IS NULL OR ended_at > now() - interval '24 hours')\n" \
	"                AND (id = $3 OR mountpoint ILIKE $1 OR virtual_mountpoint ILIKE $1 OR user_agent ILIKE $1 OR ip ILIKE $1)\n" \
	"              ORDER BY ended_at IS NULL DESC, started_at DESC LIMIT $2"

/* api/search.rs : search */
#define SQL_SEARCH_REPORTS \
	"SELECT DISTINCT ON (fingerprint) fingerprint, origin, software, code, message FROM error_reports\n" \
	"              WHERE last_at > now() - interval '7 days'\n" \
	"                AND (message ILIKE $1 OR code ILIKE $1 OR software ILIKE $1 OR reporter ILIKE $1)\n" \
	"              ORDER BY fingerprint, last_at DESC LIMIT $2"

/* api/search.rs : search */
#define SQL_SEARCH_RELAYS \
	"SELECT name, source_mount, target_mount, enabled, status FROM transform_rules\n" \
	"              WHERE name ILIKE $1 OR source_mount ILIKE $1 OR target_mount ILIKE $1\n" \
	"              ORDER BY name LIMIT $2"

/* api/search.rs : search */
#define SQL_SEARCH_ENGINE \
	"SELECT 'PPP' AS kind, mountpoint, NULL::text AS reference, status, detail FROM base_ppp_state\n" \
	"              WHERE mountpoint ILIKE $1 OR status ILIKE $1\n" \
	"             UNION ALL\n" \
	"             SELECT 'RTK', mountpoint, reference, status, detail FROM base_rtk_links\n" \
	"              WHERE mountpoint ILIKE $1 OR reference ILIKE $1 OR status ILIKE $1\n" \
	"             ORDER BY 2 LIMIT $2"

/* api/search.rs : search */
#define SQL_SEARCH_SSR \
	"SELECT name, kind, host, mountpoint, tls FROM ssr_sources\n" \
	"              WHERE name ILIKE $1 OR host ILIKE $1 OR mountpoint ILIKE $1 OR notes ILIKE $1\n" \
	"              ORDER BY name LIMIT $2"

/* api/search.rs : search */
#define SQL_SEARCH_DEVICES \
	"SELECT id, name, revoked_at IS NOT NULL AS revoked FROM rover_devices\n" \
	"              WHERE id ILIKE $1 OR name ILIKE $1 ORDER BY created_at DESC LIMIT $2"

/* api/search.rs : search */
#define SQL_SEARCH_APPS \
	"SELECT id, name, revoked_at IS NOT NULL AS revoked FROM rover_apps\n" \
	"              WHERE id ILIKE $1 OR name ILIKE $1 ORDER BY created_at DESC LIMIT $2"

/* api/search.rs : search */
#define SQL_SEARCH_ACCOUNTS \
	"SELECT username, role, disabled FROM users\n" \
	"              WHERE username ILIKE $1 OR email ILIKE $1 ORDER BY username LIMIT $2"

/* api/invitations.rs : create */
#define SQL_INV_LOCK \
	"SELECT pg_advisory_xact_lock(hashtextextended($1, 481108))"

/* api/invitations.rs : create */
#define SQL_INV_EXISTING \
	"SELECT body_sha256 FROM station_invitation_batches WHERE id=$1"

/* api/invitations.rs : create */
#define SQL_INV_BATCH \
	"INSERT INTO station_invitation_batches(id,body_sha256,created_by) VALUES($1,$2,NULLIF($3,0))"

/* api/invitations.rs : create */
#define SQL_INV_ENTRY \
	"INSERT INTO station_invitations(id,batch_id,station_id,mountpoint,secret_sha256,scopes,expires_at) VALUES($1,$2,$3,$4,$5,$6,$7)"

/* api/invitations.rs : create */
#define SQL_INV_CREATED_LOG \
	"INSERT INTO moderation_log(actor,action,target,details) VALUES(NULLIF($1,0),'station_invitations_created',$2,$3)"

/* api/decipede.rs : token_ok */
#define SQL_DCF_TOKEN \
	"SELECT secret_hash, previous_hash, previous_until FROM decipede_network WHERE id = 1"

/* api/decipede.rs : paired_base */
#define SQL_DCF_BASE \
	"SELECT b.mountpoint, b.state, b.source_user, b.source_password, b.ref_x, b.ref_y, b.ref_z,\n" \
	"                b.ref_source, b.decipede, COALESCE(s.reference_generation, 0) AS gen\n" \
	"           FROM bases b LEFT JOIN station_state s ON s.mountpoint = b.mountpoint\n" \
	"          WHERE b.decipede_id = $1"

/* api/decipede.rs : paired_base */
#define SQL_DCF_SEEN \
	"INSERT INTO decipede_seen (hardware_id, last_ip) VALUES ($1, $2)\n" \
	"             ON CONFLICT (hardware_id) DO UPDATE SET last_seen_at = now(), last_ip = EXCLUDED.last_ip,\n" \
	"                                                  hits = decipede_seen.hits + 1"

/* api/decipede.rs : config */
#define SQL_DCF_SERVED \
	"INSERT INTO decipede_served (mountpoint, hardware_id, reference_generation, base_mode, etag)\n" \
	"         VALUES ($1, $2, $3, $4, $5)"

/* api/decipede.rs : telemetry */
#define SQL_DCF_TEL_DUP \
	"SELECT EXISTS (SELECT 1 FROM telemetry WHERE mountpoint = $1 AND at = $2 AND data->'station'->>'kind' = 'decipede')"

/* api/decipede.rs : telemetry */
#define SQL_DCF_TEL_INSERT \
	"INSERT INTO telemetry (mountpoint, at, data) VALUES ($1, $2, $3)"

/* watch.rs : run_once */
/*
   SELECT b.mountpoint, b.state, b.origin, b.owner_id,
              CASE WHEN b.last_seen_at IS NULL THEN NULL ELSE extract(epoch FROM now() - b.last_seen_at)::float8 END AS silent_s,
              (SELECT count(*) FROM sessions s WHERE s.kind = 'source' AND s.mountpoint = b.mountpoint AND s.started_at > now() - interval '1 hour') ::bigint AS reconnects_1h,
              (SELECT q.pos_dev_m FROM stream_qc q WHERE q.mountpoint = b.mountpoint ORDER BY q.at DESC LIMIT 1) AS pos1005_dev_m,
              (SELECT avg(latency_ms_avg) FROM stream_qc q WHERE q.mountpoint = b.mountpoint AND q.at > now() - interval '10 minutes') ::float8 AS latency_ms,
              (SELECT percentile_cont(0.5) WITHIN GROUP (ORDER BY latency_ms_avg) FROM stream_qc q WHERE q.mountpoint = b.mountpoint AND q.at > now() - interval '24 hours' AND q.at < now() - interval '1 hour') ::float8 AS latency_ms_24h,
              (SELECT CASE WHEN sum(frames) > 0 THEN sum(crc_errors)::float8 / sum(frames) END FROM stream_qc q WHERE q.mountpoint = b.mountpoint AND q.at > now() - interval '10 minutes') ::float8 AS crc_ratio,
              (SELECT CASE WHEN sum(window_s) > 0 AND EXISTS (SELECT 1 FROM stream_qc o WHERE o.mountpoint = b.mountpoint AND o.at > now() - interval '24 hours' AND o.epochs > 0)
                   THEN greatest(0, 1 - sum(epochs)::float8 / sum(window_s)) END FROM stream_qc q WHERE q.mountpoint = b.mountpoint AND q.at > now() - interval '10 minutes' AND q.frames > 0) ::float8 AS epoch_gap_ratio,
              (SELECT avg((SELECT sum(v::text::float8) FROM jsonb_each(q.sats) kv(k, v))) FROM stream_qc q WHERE q.mountpoint = b.mountpoint AND q.at > now() - interval '10 minutes' AND q.frames > 0) ::float8 AS sats,
              (SELECT avg((SELECT sum(v::text::float8) FROM jsonb_each(q.sats) kv(k, v))) FROM stream_qc q WHERE q.mountpoint = b.mountpoint AND q.at > now() - interval '24 hours' AND q.at < now() - interval '1 hour' AND q.frames > 0) ::float8 AS sats_24h,
              p.n AS ppp_n, p.dh_med AS ppp_dh_med, p.du_med AS ppp_du_med, p.off_ratio AS ppp_off_ratio, pp.dh_prev AS ppp_dh_prev,
              k.n AS rtk_n, k.dh_med AS rtk_dh_med, k.du_med AS rtk_du_med, k.off_ratio AS rtk_off_ratio, kp.dh_prev AS rtk_dh_prev,
              (SELECT count(*) FROM base_rtk_links l WHERE l.mountpoint = b.mountpoint)::bigint AS rtk_links,
              nw.verdict AS net_verdict, nw.de AS net_de, nw.dn AS net_dn, nw.du AS net_du, nw.n_obs AS net_n, nw.identifiable AS net_identifiable
            FROM bases b
            LEFT JOIN base_network nw ON nw.mountpoint = b.mountpoint AND nw.updated_at > now() - interval '5 minutes'
            LEFT JOIN LATERAL (
              SELECT count(*)::bigint AS n,
                     percentile_cont(0.5) WITHIN GROUP (ORDER BY sqrt(de*de + dn*dn)) ::float8 AS dh_med,
                     percentile_cont(0.5) WITHIN GROUP (ORDER BY du) ::float8 AS du_med,
                     avg(CASE WHEN sqrt(de*de + dn*dn) > $2 OR abs(du) > $2 THEN 1.0 ELSE 0.0 END)::float8 AS off_ratio
                FROM base_ppp x WHERE x.mountpoint = b.mountpoint AND x.fixed AND x.de IS NOT NULL
                 AND x.sigma_u IS NOT NULL AND x.sigma_u < 0.05 AND x.at > now() - make_interval(mins => $1)
            ) p ON true
            LEFT JOIN LATERAL (
              SELECT percentile_cont(0.5) WITHIN GROUP (ORDER BY sqrt(de*de + dn*dn)) ::float8 AS dh_prev
                FROM base_ppp x WHERE x.mountpoint = b.mountpoint AND x.fixed AND x.de IS NOT NULL
                 AND x.at BETWEEN now() - interval '24 hours' - make_interval(mins => $1) AND now() - interval '24 hours'
            ) pp ON true
            LEFT JOIN LATERAL (
              SELECT count(*)::bigint AS n,
                     percentile_cont(0.5) WITHIN GROUP (ORDER BY sqrt(de*de + dn*dn))::float8 AS dh_med,
                     percentile_cont(0.5) WITHIN GROUP (ORDER BY du)::float8 AS du_med,
                     avg(CASE WHEN sqrt(de*de + dn*dn) > $2 OR abs(du) > $2 THEN 1.0 ELSE 0.0 END)::float8 AS off_ratio
                FROM base_rtk x WHERE x.mountpoint = b.mountpoint AND x.fixed AND x.de IS NOT NULL
                 AND x.reference = (SELECT reference FROM base_rtk_state s WHERE s.mountpoint = b.mountpoint)
                 AND x.sigma_u IS NOT NULL AND x.sigma_u < 0.03 AND x.at > now() - make_interval(mins => $1)
            ) k ON true
            LEFT JOIN LATERAL (
              SELECT percentile_cont(0.5) WITHIN GROUP (ORDER BY sqrt(de*de + dn*dn))::float8 AS dh_prev
                FROM base_rtk x WHERE x.mountpoint = b.mountpoint AND x.fixed AND x.de IS NOT NULL
                 AND x.reference = (SELECT reference FROM base_rtk_state s WHERE s.mountpoint = b.mountpoint)
                 AND x.at BETWEEN now() - interval '24 hours' - make_interval(mins => $1) AND now() - interval '24 hours'
            ) kp ON true
            WHERE b.state IN ('active', 'degraded', 'quarantine') AND (b.origin = 'local' OR b.qc_enabled OR b.ppp_enabled OR b.rtk_enabled)
 */
[[maybe_unused]] static const char SQL_WATCH_RUN_ONCE[] = {
	0x53, 0x45, 0x4c, 0x45, 0x43, 0x54, 0x20, 0x62, 0x2e, 0x6d, 0x6f, 0x75, 0x6e, 0x74, 0x70, 0x6f,
	0x69, 0x6e, 0x74, 0x2c, 0x20, 0x62, 0x2e, 0x73, 0x74, 0x61, 0x74, 0x65, 0x2c, 0x20, 0x62, 0x2e,
	0x6f, 0x72, 0x69, 0x67, 0x69, 0x6e, 0x2c, 0x20, 0x62, 0x2e, 0x6f, 0x77, 0x6e, 0x65, 0x72, 0x5f,
	0x69, 0x64, 0x2c, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x43,
	0x41, 0x53, 0x45, 0x20, 0x57, 0x48, 0x45, 0x4e, 0x20, 0x62, 0x2e, 0x6c, 0x61, 0x73, 0x74, 0x5f,
	0x73, 0x65, 0x65, 0x6e, 0x5f, 0x61, 0x74, 0x20, 0x49, 0x53, 0x20, 0x4e, 0x55, 0x4c, 0x4c, 0x20,
	0x54, 0x48, 0x45, 0x4e, 0x20, 0x4e, 0x55, 0x4c, 0x4c, 0x20, 0x45, 0x4c, 0x53, 0x45, 0x20, 0x65,
	0x78, 0x74, 0x72, 0x61, 0x63, 0x74, 0x28, 0x65, 0x70, 0x6f, 0x63, 0x68, 0x20, 0x46, 0x52, 0x4f,
	0x4d, 0x20, 0x6e, 0x6f, 0x77, 0x28, 0x29, 0x20, 0x2d, 0x20, 0x62, 0x2e, 0x6c, 0x61, 0x73, 0x74,
	0x5f, 0x73, 0x65, 0x65, 0x6e, 0x5f, 0x61, 0x74, 0x29, 0x3a, 0x3a, 0x66, 0x6c, 0x6f, 0x61, 0x74,
	0x38, 0x20, 0x45, 0x4e, 0x44, 0x20, 0x41, 0x53, 0x20, 0x73, 0x69, 0x6c, 0x65, 0x6e, 0x74, 0x5f,
	0x73, 0x2c, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x28, 0x53,
	0x45, 0x4c, 0x45, 0x43, 0x54, 0x20, 0x63, 0x6f, 0x75, 0x6e, 0x74, 0x28, 0x2a, 0x29, 0x20, 0x46,
	0x52, 0x4f, 0x4d, 0x20, 0x73, 0x65, 0x73, 0x73, 0x69, 0x6f, 0x6e, 0x73, 0x20, 0x73, 0x20, 0x57,
	0x48, 0x45, 0x52, 0x45, 0x20, 0x73, 0x2e, 0x6b, 0x69, 0x6e, 0x64, 0x20, 0x3d, 0x20, 0x27, 0x73,
	0x6f, 0x75, 0x72, 0x63, 0x65, 0x27, 0x20, 0x41, 0x4e, 0x44, 0x20, 0x73, 0x2e, 0x6d, 0x6f, 0x75,
	0x6e, 0x74, 0x70, 0x6f, 0x69, 0x6e, 0x74, 0x20, 0x3d, 0x20, 0x62, 0x2e, 0x6d, 0x6f, 0x75, 0x6e,
	0x74, 0x70, 0x6f, 0x69, 0x6e, 0x74, 0x20, 0x41, 0x4e, 0x44, 0x20, 0x73, 0x2e, 0x73, 0x74, 0x61,
	0x72, 0x74, 0x65, 0x64, 0x5f, 0x61, 0x74, 0x20, 0x3e, 0x20, 0x6e, 0x6f, 0x77, 0x28, 0x29, 0x20,
	0x2d, 0x20, 0x69, 0x6e, 0x74, 0x65, 0x72, 0x76, 0x61, 0x6c, 0x20, 0x27, 0x31, 0x20, 0x68, 0x6f,
	0x75, 0x72, 0x27, 0x29, 0x20, 0x3a, 0x3a, 0x62, 0x69, 0x67, 0x69, 0x6e, 0x74, 0x20, 0x41, 0x53,
	0x20, 0x72, 0x65, 0x63, 0x6f, 0x6e, 0x6e, 0x65, 0x63, 0x74, 0x73, 0x5f, 0x31, 0x68, 0x2c, 0x0a,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x28, 0x53, 0x45, 0x4c, 0x45,
	0x43, 0x54, 0x20, 0x71, 0x2e, 0x70, 0x6f, 0x73, 0x5f, 0x64, 0x65, 0x76, 0x5f, 0x6d, 0x20, 0x46,
	0x52, 0x4f, 0x4d, 0x20, 0x73, 0x74, 0x72, 0x65, 0x61, 0x6d, 0x5f, 0x71, 0x63, 0x20, 0x71, 0x20,
	0x57, 0x48, 0x45, 0x52, 0x45, 0x20, 0x71, 0x2e, 0x6d, 0x6f, 0x75, 0x6e, 0x74, 0x70, 0x6f, 0x69,
	0x6e, 0x74, 0x20, 0x3d, 0x20, 0x62, 0x2e, 0x6d, 0x6f, 0x75, 0x6e, 0x74, 0x70, 0x6f, 0x69, 0x6e,
	0x74, 0x20, 0x4f, 0x52, 0x44, 0x45, 0x52, 0x20, 0x42, 0x59, 0x20, 0x71, 0x2e, 0x61, 0x74, 0x20,
	0x44, 0x45, 0x53, 0x43, 0x20, 0x4c, 0x49, 0x4d, 0x49, 0x54, 0x20, 0x31, 0x29, 0x20, 0x41, 0x53,
	0x20, 0x70, 0x6f, 0x73, 0x31, 0x30, 0x30, 0x35, 0x5f, 0x64, 0x65, 0x76, 0x5f, 0x6d, 0x2c, 0x0a,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x28, 0x53, 0x45, 0x4c, 0x45,
	0x43, 0x54, 0x20, 0x61, 0x76, 0x67, 0x28, 0x6c, 0x61, 0x74, 0x65, 0x6e, 0x63, 0x79, 0x5f, 0x6d,
	0x73, 0x5f, 0x61, 0x76, 0x67, 0x29, 0x20, 0x46, 0x52, 0x4f, 0x4d, 0x20, 0x73, 0x74, 0x72, 0x65,
	0x61, 0x6d, 0x5f, 0x71, 0x63, 0x20, 0x71, 0x20, 0x57, 0x48, 0x45, 0x52, 0x45, 0x20, 0x71, 0x2e,
	0x6d, 0x6f, 0x75, 0x6e, 0x74, 0x70, 0x6f, 0x69, 0x6e, 0x74, 0x20, 0x3d, 0x20, 0x62, 0x2e, 0x6d,
	0x6f, 0x75, 0x6e, 0x74, 0x70, 0x6f, 0x69, 0x6e, 0x74, 0x20, 0x41, 0x4e, 0x44, 0x20, 0x71, 0x2e,
	0x61, 0x74, 0x20, 0x3e, 0x20, 0x6e, 0x6f, 0x77, 0x28, 0x29, 0x20, 0x2d, 0x20, 0x69, 0x6e, 0x74,
	0x65, 0x72, 0x76, 0x61, 0x6c, 0x20, 0x27, 0x31, 0x30, 0x20, 0x6d, 0x69, 0x6e, 0x75, 0x74, 0x65,
	0x73, 0x27, 0x29, 0x20, 0x3a, 0x3a, 0x66, 0x6c, 0x6f, 0x61, 0x74, 0x38, 0x20, 0x41, 0x53, 0x20,
	0x6c, 0x61, 0x74, 0x65, 0x6e, 0x63, 0x79, 0x5f, 0x6d, 0x73, 0x2c, 0x0a, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x28, 0x53, 0x45, 0x4c, 0x45, 0x43, 0x54, 0x20, 0x70,
	0x65, 0x72, 0x63, 0x65, 0x6e, 0x74, 0x69, 0x6c, 0x65, 0x5f, 0x63, 0x6f, 0x6e, 0x74, 0x28, 0x30,
	0x2e, 0x35, 0x29, 0x20, 0x57, 0x49, 0x54, 0x48, 0x49, 0x4e, 0x20, 0x47, 0x52, 0x4f, 0x55, 0x50,
	0x20, 0x28, 0x4f, 0x52, 0x44, 0x45, 0x52, 0x20, 0x42, 0x59, 0x20, 0x6c, 0x61, 0x74, 0x65, 0x6e,
	0x63, 0x79, 0x5f, 0x6d, 0x73, 0x5f, 0x61, 0x76, 0x67, 0x29, 0x20, 0x46, 0x52, 0x4f, 0x4d, 0x20,
	0x73, 0x74, 0x72, 0x65, 0x61, 0x6d, 0x5f, 0x71, 0x63, 0x20, 0x71, 0x20, 0x57, 0x48, 0x45, 0x52,
	0x45, 0x20, 0x71, 0x2e, 0x6d, 0x6f, 0x75, 0x6e, 0x74, 0x70, 0x6f, 0x69, 0x6e, 0x74, 0x20, 0x3d,
	0x20, 0x62, 0x2e, 0x6d, 0x6f, 0x75, 0x6e, 0x74, 0x70, 0x6f, 0x69, 0x6e, 0x74, 0x20, 0x41, 0x4e,
	0x44, 0x20, 0x71, 0x2e, 0x61, 0x74, 0x20, 0x3e, 0x20, 0x6e, 0x6f, 0x77, 0x28, 0x29, 0x20, 0x2d,
	0x20, 0x69, 0x6e, 0x74, 0x65, 0x72, 0x76, 0x61, 0x6c, 0x20, 0x27, 0x32, 0x34, 0x20, 0x68, 0x6f,
	0x75, 0x72, 0x73, 0x27, 0x20, 0x41, 0x4e, 0x44, 0x20, 0x71, 0x2e, 0x61, 0x74, 0x20, 0x3c, 0x20,
	0x6e, 0x6f, 0x77, 0x28, 0x29, 0x20, 0x2d, 0x20, 0x69, 0x6e, 0x74, 0x65, 0x72, 0x76, 0x61, 0x6c,
	0x20, 0x27, 0x31, 0x20, 0x68, 0x6f, 0x75, 0x72, 0x27, 0x29, 0x20, 0x3a, 0x3a, 0x66, 0x6c, 0x6f,
	0x61, 0x74, 0x38, 0x20, 0x41, 0x53, 0x20, 0x6c, 0x61, 0x74, 0x65, 0x6e, 0x63, 0x79, 0x5f, 0x6d,
	0x73, 0x5f, 0x32, 0x34, 0x68, 0x2c, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x28, 0x53, 0x45, 0x4c, 0x45, 0x43, 0x54, 0x20, 0x43, 0x41, 0x53, 0x45, 0x20, 0x57,
	0x48, 0x45, 0x4e, 0x20, 0x73, 0x75, 0x6d, 0x28, 0x66, 0x72, 0x61, 0x6d, 0x65, 0x73, 0x29, 0x20,
	0x3e, 0x20, 0x30, 0x20, 0x54, 0x48, 0x45, 0x4e, 0x20, 0x73, 0x75, 0x6d, 0x28, 0x63, 0x72, 0x63,
	0x5f, 0x65, 0x72, 0x72, 0x6f, 0x72, 0x73, 0x29, 0x3a, 0x3a, 0x66, 0x6c, 0x6f, 0x61, 0x74, 0x38,
	0x20, 0x2f, 0x20, 0x73, 0x75, 0x6d, 0x28, 0x66, 0x72, 0x61, 0x6d, 0x65, 0x73, 0x29, 0x20, 0x45,
	0x4e, 0x44, 0x20, 0x46, 0x52, 0x4f, 0x4d, 0x20, 0x73, 0x74, 0x72, 0x65, 0x61, 0x6d, 0x5f, 0x71,
	0x63, 0x20, 0x71, 0x20, 0x57, 0x48, 0x45, 0x52, 0x45, 0x20, 0x71, 0x2e, 0x6d, 0x6f, 0x75, 0x6e,
	0x74, 0x70, 0x6f, 0x69, 0x6e, 0x74, 0x20, 0x3d, 0x20, 0x62, 0x2e, 0x6d, 0x6f, 0x75, 0x6e, 0x74,
	0x70, 0x6f, 0x69, 0x6e, 0x74, 0x20, 0x41, 0x4e, 0x44, 0x20, 0x71, 0x2e, 0x61, 0x74, 0x20, 0x3e,
	0x20, 0x6e, 0x6f, 0x77, 0x28, 0x29, 0x20, 0x2d, 0x20, 0x69, 0x6e, 0x74, 0x65, 0x72, 0x76, 0x61,
	0x6c, 0x20, 0x27, 0x31, 0x30, 0x20, 0x6d, 0x69, 0x6e, 0x75, 0x74, 0x65, 0x73, 0x27, 0x29, 0x20,
	0x3a, 0x3a, 0x66, 0x6c, 0x6f, 0x61, 0x74, 0x38, 0x20, 0x41, 0x53, 0x20, 0x63, 0x72, 0x63, 0x5f,
	0x72, 0x61, 0x74, 0x69, 0x6f, 0x2c, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x28, 0x53, 0x45, 0x4c, 0x45, 0x43, 0x54, 0x20, 0x43, 0x41, 0x53, 0x45, 0x20, 0x57,
	0x48, 0x45, 0x4e, 0x20, 0x73, 0x75, 0x6d, 0x28, 0x77, 0x69, 0x6e, 0x64, 0x6f, 0x77, 0x5f, 0x73,
	0x29, 0x20, 0x3e, 0x20, 0x30, 0x20, 0x41, 0x4e, 0x44, 0x20, 0x45, 0x58, 0x49, 0x53, 0x54, 0x53,
	0x20, 0x28, 0x53, 0x45, 0x4c, 0x45, 0x43, 0x54, 0x20, 0x31, 0x20, 0x46, 0x52, 0x4f, 0x4d, 0x20,
	0x73, 0x74, 0x72, 0x65, 0x61, 0x6d, 0x5f, 0x71, 0x63, 0x20, 0x6f, 0x20, 0x57, 0x48, 0x45, 0x52,
	0x45, 0x20, 0x6f, 0x2e, 0x6d, 0x6f, 0x75, 0x6e, 0x74, 0x70, 0x6f, 0x69, 0x6e, 0x74, 0x20, 0x3d,
	0x20, 0x62, 0x2e, 0x6d, 0x6f, 0x75, 0x6e, 0x74, 0x70, 0x6f, 0x69, 0x6e, 0x74, 0x20, 0x41, 0x4e,
	0x44, 0x20, 0x6f, 0x2e, 0x61, 0x74, 0x20, 0x3e, 0x20, 0x6e, 0x6f, 0x77, 0x28, 0x29, 0x20, 0x2d,
	0x20, 0x69, 0x6e, 0x74, 0x65, 0x72, 0x76, 0x61, 0x6c, 0x20, 0x27, 0x32, 0x34, 0x20, 0x68, 0x6f,
	0x75, 0x72, 0x73, 0x27, 0x20, 0x41, 0x4e, 0x44, 0x20, 0x6f, 0x2e, 0x65, 0x70, 0x6f, 0x63, 0x68,
	0x73, 0x20, 0x3e, 0x20, 0x30, 0x29, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x54, 0x48, 0x45, 0x4e, 0x20, 0x67, 0x72, 0x65, 0x61,
	0x74, 0x65, 0x73, 0x74, 0x28, 0x30, 0x2c, 0x20, 0x31, 0x20, 0x2d, 0x20, 0x73, 0x75, 0x6d, 0x28,
	0x65, 0x70, 0x6f, 0x63, 0x68, 0x73, 0x29, 0x3a, 0x3a, 0x66, 0x6c, 0x6f, 0x61, 0x74, 0x38, 0x20,
	0x2f, 0x20, 0x73, 0x75, 0x6d, 0x28, 0x77, 0x69, 0x6e, 0x64, 0x6f, 0x77, 0x5f, 0x73, 0x29, 0x29,
	0x20, 0x45, 0x4e, 0x44, 0x20, 0x46, 0x52, 0x4f, 0x4d, 0x20, 0x73, 0x74, 0x72, 0x65, 0x61, 0x6d,
	0x5f, 0x71, 0x63, 0x20, 0x71, 0x20, 0x57, 0x48, 0x45, 0x52, 0x45, 0x20, 0x71, 0x2e, 0x6d, 0x6f,
	0x75, 0x6e, 0x74, 0x70, 0x6f, 0x69, 0x6e, 0x74, 0x20, 0x3d, 0x20, 0x62, 0x2e, 0x6d, 0x6f, 0x75,
	0x6e, 0x74, 0x70, 0x6f, 0x69, 0x6e, 0x74, 0x20, 0x41, 0x4e, 0x44, 0x20, 0x71, 0x2e, 0x61, 0x74,
	0x20, 0x3e, 0x20, 0x6e, 0x6f, 0x77, 0x28, 0x29, 0x20, 0x2d, 0x20, 0x69, 0x6e, 0x74, 0x65, 0x72,
	0x76, 0x61, 0x6c, 0x20, 0x27, 0x31, 0x30, 0x20, 0x6d, 0x69, 0x6e, 0x75, 0x74, 0x65, 0x73, 0x27,
	0x20, 0x41, 0x4e, 0x44, 0x20, 0x71, 0x2e, 0x66, 0x72, 0x61, 0x6d, 0x65, 0x73, 0x20, 0x3e, 0x20,
	0x30, 0x29, 0x20, 0x3a, 0x3a, 0x66, 0x6c, 0x6f, 0x61, 0x74, 0x38, 0x20, 0x41, 0x53, 0x20, 0x65,
	0x70, 0x6f, 0x63, 0x68, 0x5f, 0x67, 0x61, 0x70, 0x5f, 0x72, 0x61, 0x74, 0x69, 0x6f, 0x2c, 0x0a,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x28, 0x53, 0x45, 0x4c, 0x45,
	0x43, 0x54, 0x20, 0x61, 0x76, 0x67, 0x28, 0x28, 0x53, 0x45, 0x4c, 0x45, 0x43, 0x54, 0x20, 0x73,
	0x75, 0x6d, 0x28, 0x76, 0x3a, 0x3a, 0x74, 0x65, 0x78, 0x74, 0x3a, 0x3a, 0x66, 0x6c, 0x6f, 0x61,
	0x74, 0x38, 0x29, 0x20, 0x46, 0x52, 0x4f, 0x4d, 0x20, 0x6a, 0x73, 0x6f, 0x6e, 0x62, 0x5f, 0x65,
	0x61, 0x63, 0x68, 0x28, 0x71, 0x2e, 0x73, 0x61, 0x74, 0x73, 0x29, 0x20, 0x6b, 0x76, 0x28, 0x6b,
	0x2c, 0x20, 0x76, 0x29, 0x29, 0x29, 0x20, 0x46, 0x52, 0x4f, 0x4d, 0x20, 0x73, 0x74, 0x72, 0x65,
	0x61, 0x6d, 0x5f, 0x71, 0x63, 0x20, 0x71, 0x20, 0x57, 0x48, 0x45, 0x52, 0x45, 0x20, 0x71, 0x2e,
	0x6d, 0x6f, 0x75, 0x6e, 0x74, 0x70, 0x6f, 0x69, 0x6e, 0x74, 0x20, 0x3d, 0x20, 0x62, 0x2e, 0x6d,
	0x6f, 0x75, 0x6e, 0x74, 0x70, 0x6f, 0x69, 0x6e, 0x74, 0x20, 0x41, 0x4e, 0x44, 0x20, 0x71, 0x2e,
	0x61, 0x74, 0x20, 0x3e, 0x20, 0x6e, 0x6f, 0x77, 0x28, 0x29, 0x20, 0x2d, 0x20, 0x69, 0x6e, 0x74,
	0x65, 0x72, 0x76, 0x61, 0x6c, 0x20, 0x27, 0x31, 0x30, 0x20, 0x6d, 0x69, 0x6e, 0x75, 0x74, 0x65,
	0x73, 0x27, 0x20, 0x41, 0x4e, 0x44, 0x20, 0x71, 0x2e, 0x66, 0x72, 0x61, 0x6d, 0x65, 0x73, 0x20,
	0x3e, 0x20, 0x30, 0x29, 0x20, 0x3a, 0x3a, 0x66, 0x6c, 0x6f, 0x61, 0x74, 0x38, 0x20, 0x41, 0x53,
	0x20, 0x73, 0x61, 0x74, 0x73, 0x2c, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x28, 0x53, 0x45, 0x4c, 0x45, 0x43, 0x54, 0x20, 0x61, 0x76, 0x67, 0x28, 0x28, 0x53,
	0x45, 0x4c, 0x45, 0x43, 0x54, 0x20, 0x73, 0x75, 0x6d, 0x28, 0x76, 0x3a, 0x3a, 0x74, 0x65, 0x78,
	0x74, 0x3a, 0x3a, 0x66, 0x6c, 0x6f, 0x61, 0x74, 0x38, 0x29, 0x20, 0x46, 0x52, 0x4f, 0x4d, 0x20,
	0x6a, 0x73, 0x6f, 0x6e, 0x62, 0x5f, 0x65, 0x61, 0x63, 0x68, 0x28, 0x71, 0x2e, 0x73, 0x61, 0x74,
	0x73, 0x29, 0x20, 0x6b, 0x76, 0x28, 0x6b, 0x2c, 0x20, 0x76, 0x29, 0x29, 0x29, 0x20, 0x46, 0x52,
	0x4f, 0x4d, 0x20, 0x73, 0x74, 0x72, 0x65, 0x61, 0x6d, 0x5f, 0x71, 0x63, 0x20, 0x71, 0x20, 0x57,
	0x48, 0x45, 0x52, 0x45, 0x20, 0x71, 0x2e, 0x6d, 0x6f, 0x75, 0x6e, 0x74, 0x70, 0x6f, 0x69, 0x6e,
	0x74, 0x20, 0x3d, 0x20, 0x62, 0x2e, 0x6d, 0x6f, 0x75, 0x6e, 0x74, 0x70, 0x6f, 0x69, 0x6e, 0x74,
	0x20, 0x41, 0x4e, 0x44, 0x20, 0x71, 0x2e, 0x61, 0x74, 0x20, 0x3e, 0x20, 0x6e, 0x6f, 0x77, 0x28,
	0x29, 0x20, 0x2d, 0x20, 0x69, 0x6e, 0x74, 0x65, 0x72, 0x76, 0x61, 0x6c, 0x20, 0x27, 0x32, 0x34,
	0x20, 0x68, 0x6f, 0x75, 0x72, 0x73, 0x27, 0x20, 0x41, 0x4e, 0x44, 0x20, 0x71, 0x2e, 0x61, 0x74,
	0x20, 0x3c, 0x20, 0x6e, 0x6f, 0x77, 0x28, 0x29, 0x20, 0x2d, 0x20, 0x69, 0x6e, 0x74, 0x65, 0x72,
	0x76, 0x61, 0x6c, 0x20, 0x27, 0x31, 0x20, 0x68, 0x6f, 0x75, 0x72, 0x27, 0x20, 0x41, 0x4e, 0x44,
	0x20, 0x71, 0x2e, 0x66, 0x72, 0x61, 0x6d, 0x65, 0x73, 0x20, 0x3e, 0x20, 0x30, 0x29, 0x20, 0x3a,
	0x3a, 0x66, 0x6c, 0x6f, 0x61, 0x74, 0x38, 0x20, 0x41, 0x53, 0x20, 0x73, 0x61, 0x74, 0x73, 0x5f,
	0x32, 0x34, 0x68, 0x2c, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x70, 0x2e, 0x6e, 0x20, 0x41, 0x53, 0x20, 0x70, 0x70, 0x70, 0x5f, 0x6e, 0x2c, 0x20, 0x70, 0x2e,
	0x64, 0x68, 0x5f, 0x6d, 0x65, 0x64, 0x20, 0x41, 0x53, 0x20, 0x70, 0x70, 0x70, 0x5f, 0x64, 0x68,
	0x5f, 0x6d, 0x65, 0x64, 0x2c, 0x20, 0x70, 0x2e, 0x64, 0x75, 0x5f, 0x6d, 0x65, 0x64, 0x20, 0x41,
	0x53, 0x20, 0x70, 0x70, 0x70, 0x5f, 0x64, 0x75, 0x5f, 0x6d, 0x65, 0x64, 0x2c, 0x20, 0x70, 0x2e,
	0x6f, 0x66, 0x66, 0x5f, 0x72, 0x61, 0x74, 0x69, 0x6f, 0x20, 0x41, 0x53, 0x20, 0x70, 0x70, 0x70,
	0x5f, 0x6f, 0x66, 0x66, 0x5f, 0x72, 0x61, 0x74, 0x69, 0x6f, 0x2c, 0x20, 0x70, 0x70, 0x2e, 0x64,
	0x68, 0x5f, 0x70, 0x72, 0x65, 0x76, 0x20, 0x41, 0x53, 0x20, 0x70, 0x70, 0x70, 0x5f, 0x64, 0x68,
	0x5f, 0x70, 0x72, 0x65, 0x76, 0x2c, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x6b, 0x2e, 0x6e, 0x20, 0x41, 0x53, 0x20, 0x72, 0x74, 0x6b, 0x5f, 0x6e, 0x2c, 0x20,
	0x6b, 0x2e, 0x64, 0x68, 0x5f, 0x6d, 0x65, 0x64, 0x20, 0x41, 0x53, 0x20, 0x72, 0x74, 0x6b, 0x5f,
	0x64, 0x68, 0x5f, 0x6d, 0x65, 0x64, 0x2c, 0x20, 0x6b, 0x2e, 0x64, 0x75, 0x5f, 0x6d, 0x65, 0x64,
	0x20, 0x41, 0x53, 0x20, 0x72, 0x74, 0x6b, 0x5f, 0x64, 0x75, 0x5f, 0x6d, 0x65, 0x64, 0x2c, 0x20,
	0x6b, 0x2e, 0x6f, 0x66, 0x66, 0x5f, 0x72, 0x61, 0x74, 0x69, 0x6f, 0x20, 0x41, 0x53, 0x20, 0x72,
	0x74, 0x6b, 0x5f, 0x6f, 0x66, 0x66, 0x5f, 0x72, 0x61, 0x74, 0x69, 0x6f, 0x2c, 0x20, 0x6b, 0x70,
	0x2e, 0x64, 0x68, 0x5f, 0x70, 0x72, 0x65, 0x76, 0x20, 0x41, 0x53, 0x20, 0x72, 0x74, 0x6b, 0x5f,
	0x64, 0x68, 0x5f, 0x70, 0x72, 0x65, 0x76, 0x2c, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x28, 0x53, 0x45, 0x4c, 0x45, 0x43, 0x54, 0x20, 0x63, 0x6f, 0x75, 0x6e,
	0x74, 0x28, 0x2a, 0x29, 0x20, 0x46, 0x52, 0x4f, 0x4d, 0x20, 0x62, 0x61, 0x73, 0x65, 0x5f, 0x72,
	0x74, 0x6b, 0x5f, 0x6c, 0x69, 0x6e, 0x6b, 0x73, 0x20, 0x6c, 0x20, 0x57, 0x48, 0x45, 0x52, 0x45,
	0x20, 0x6c, 0x2e, 0x6d, 0x6f, 0x75, 0x6e, 0x74, 0x70, 0x6f, 0x69, 0x6e, 0x74, 0x20, 0x3d, 0x20,
	0x62, 0x2e, 0x6d, 0x6f, 0x75, 0x6e, 0x74, 0x70, 0x6f, 0x69, 0x6e, 0x74, 0x29, 0x3a, 0x3a, 0x62,
	0x69, 0x67, 0x69, 0x6e, 0x74, 0x20, 0x41, 0x53, 0x20, 0x72, 0x74, 0x6b, 0x5f, 0x6c, 0x69, 0x6e,
	0x6b, 0x73, 0x2c, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x6e,
	0x77, 0x2e, 0x76, 0x65, 0x72, 0x64, 0x69, 0x63, 0x74, 0x20, 0x41, 0x53, 0x20, 0x6e, 0x65, 0x74,
	0x5f, 0x76, 0x65, 0x72, 0x64, 0x69, 0x63, 0x74, 0x2c, 0x20, 0x6e, 0x77, 0x2e, 0x64, 0x65, 0x20,
	0x41, 0x53, 0x20, 0x6e, 0x65, 0x74, 0x5f, 0x64, 0x65, 0x2c, 0x20, 0x6e, 0x77, 0x2e, 0x64, 0x6e,
	0x20, 0x41, 0x53, 0x20, 0x6e, 0x65, 0x74, 0x5f, 0x64, 0x6e, 0x2c, 0x20, 0x6e, 0x77, 0x2e, 0x64,
	0x75, 0x20, 0x41, 0x53, 0x20, 0x6e, 0x65, 0x74, 0x5f, 0x64, 0x75, 0x2c, 0x20, 0x6e, 0x77, 0x2e,
	0x6e, 0x5f, 0x6f, 0x62, 0x73, 0x20, 0x41, 0x53, 0x20, 0x6e, 0x65, 0x74, 0x5f, 0x6e, 0x2c, 0x20,
	0x6e, 0x77, 0x2e, 0x69, 0x64, 0x65, 0x6e, 0x74, 0x69, 0x66, 0x69, 0x61, 0x62, 0x6c, 0x65, 0x20,
	0x41, 0x53, 0x20, 0x6e, 0x65, 0x74, 0x5f, 0x69, 0x64, 0x65, 0x6e, 0x74, 0x69, 0x66, 0x69, 0x61,
	0x62, 0x6c, 0x65, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x46, 0x52, 0x4f,
	0x4d, 0x20, 0x62, 0x61, 0x73, 0x65, 0x73, 0x20, 0x62, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x4c, 0x45, 0x46, 0x54, 0x20, 0x4a, 0x4f, 0x49, 0x4e, 0x20, 0x62, 0x61, 0x73,
	0x65, 0x5f, 0x6e, 0x65, 0x74, 0x77, 0x6f, 0x72, 0x6b, 0x20, 0x6e, 0x77, 0x20, 0x4f, 0x4e, 0x20,
	0x6e, 0x77, 0x2e, 0x6d, 0x6f, 0x75, 0x6e, 0x74, 0x70, 0x6f, 0x69, 0x6e, 0x74, 0x20, 0x3d, 0x20,
	0x62, 0x2e, 0x6d, 0x6f, 0x75, 0x6e, 0x74, 0x70, 0x6f, 0x69, 0x6e, 0x74, 0x20, 0x41, 0x4e, 0x44,
	0x20, 0x6e, 0x77, 0x2e, 0x75, 0x70, 0x64, 0x61, 0x74, 0x65, 0x64, 0x5f, 0x61, 0x74, 0x20, 0x3e,
	0x20, 0x6e, 0x6f, 0x77, 0x28, 0x29, 0x20, 0x2d, 0x20, 0x69, 0x6e, 0x74, 0x65, 0x72, 0x76, 0x61,
	0x6c, 0x20, 0x27, 0x35, 0x20, 0x6d, 0x69, 0x6e, 0x75, 0x74, 0x65, 0x73, 0x27, 0x0a, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x4c, 0x45, 0x46, 0x54, 0x20, 0x4a, 0x4f, 0x49, 0x4e,
	0x20, 0x4c, 0x41, 0x54, 0x45, 0x52, 0x41, 0x4c, 0x20, 0x28, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x53, 0x45, 0x4c, 0x45, 0x43, 0x54, 0x20, 0x63, 0x6f, 0x75,
	0x6e, 0x74, 0x28, 0x2a, 0x29, 0x3a, 0x3a, 0x62, 0x69, 0x67, 0x69, 0x6e, 0x74, 0x20, 0x41, 0x53,
	0x20, 0x6e, 0x2c, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x70, 0x65, 0x72, 0x63, 0x65, 0x6e, 0x74, 0x69, 0x6c, 0x65,
	0x5f, 0x63, 0x6f, 0x6e, 0x74, 0x28, 0x30, 0x2e, 0x35, 0x29, 0x20, 0x57, 0x49, 0x54, 0x48, 0x49,
	0x4e, 0x20, 0x47, 0x52, 0x4f, 0x55, 0x50, 0x20, 0x28, 0x4f, 0x52, 0x44, 0x45, 0x52, 0x20, 0x42,
	0x59, 0x20, 0x73, 0x71, 0x72, 0x74, 0x28, 0x64, 0x65, 0x2a, 0x64, 0x65, 0x20, 0x2b, 0x20, 0x64,
	0x6e, 0x2a, 0x64, 0x6e, 0x29, 0x29, 0x20, 0x3a, 0x3a, 0x66, 0x6c, 0x6f, 0x61, 0x74, 0x38, 0x20,
	0x41, 0x53, 0x20, 0x64, 0x68, 0x5f, 0x6d, 0x65, 0x64, 0x2c, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x70, 0x65, 0x72,
	0x63, 0x65, 0x6e, 0x74, 0x69, 0x6c, 0x65, 0x5f, 0x63, 0x6f, 0x6e, 0x74, 0x28, 0x30, 0x2e, 0x35,
	0x29, 0x20, 0x57, 0x49, 0x54, 0x48, 0x49, 0x4e, 0x20, 0x47, 0x52, 0x4f, 0x55, 0x50, 0x20, 0x28,
	0x4f, 0x52, 0x44, 0x45, 0x52, 0x20, 0x42, 0x59, 0x20, 0x64, 0x75, 0x29, 0x20, 0x3a, 0x3a, 0x66,
	0x6c, 0x6f, 0x61, 0x74, 0x38, 0x20, 0x41, 0x53, 0x20, 0x64, 0x75, 0x5f, 0x6d, 0x65, 0x64, 0x2c,
	0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x61, 0x76, 0x67, 0x28, 0x43, 0x41, 0x53, 0x45, 0x20, 0x57, 0x48, 0x45, 0x4e,
	0x20, 0x73, 0x71, 0x72, 0x74, 0x28, 0x64, 0x65, 0x2a, 0x64, 0x65, 0x20, 0x2b, 0x20, 0x64, 0x6e,
	0x2a, 0x64, 0x6e, 0x29, 0x20, 0x3e, 0x20, 0x24, 0x32, 0x20, 0x4f, 0x52, 0x20, 0x61, 0x62, 0x73,
	0x28, 0x64, 0x75, 0x29, 0x20, 0x3e, 0x20, 0x24, 0x32, 0x20, 0x54, 0x48, 0x45, 0x4e, 0x20, 0x31,
	0x2e, 0x30, 0x20, 0x45, 0x4c, 0x53, 0x45, 0x20, 0x30, 0x2e, 0x30, 0x20, 0x45, 0x4e, 0x44, 0x29,
	0x3a, 0x3a, 0x66, 0x6c, 0x6f, 0x61, 0x74, 0x38, 0x20, 0x41, 0x53, 0x20, 0x6f, 0x66, 0x66, 0x5f,
	0x72, 0x61, 0x74, 0x69, 0x6f, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x46, 0x52, 0x4f, 0x4d, 0x20, 0x62, 0x61, 0x73, 0x65, 0x5f, 0x70, 0x70, 0x70,
	0x20, 0x78, 0x20, 0x57, 0x48, 0x45, 0x52, 0x45, 0x20, 0x78, 0x2e, 0x6d, 0x6f, 0x75, 0x6e, 0x74,
	0x70, 0x6f, 0x69, 0x6e, 0x74, 0x20, 0x3d, 0x20, 0x62, 0x2e, 0x6d, 0x6f, 0x75, 0x6e, 0x74, 0x70,
	0x6f, 0x69, 0x6e, 0x74, 0x20, 0x41, 0x4e, 0x44, 0x20, 0x78, 0x2e, 0x66, 0x69, 0x78, 0x65, 0x64,
	0x20, 0x41, 0x4e, 0x44, 0x20, 0x78, 0x2e, 0x64, 0x65, 0x20, 0x49, 0x53, 0x20, 0x4e, 0x4f, 0x54,
	0x20, 0x4e, 0x55, 0x4c, 0x4c, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x41, 0x4e, 0x44, 0x20, 0x78, 0x2e, 0x73, 0x69, 0x67, 0x6d, 0x61, 0x5f,
	0x75, 0x20, 0x49, 0x53, 0x20, 0x4e, 0x4f, 0x54, 0x20, 0x4e, 0x55, 0x4c, 0x4c, 0x20, 0x41, 0x4e,
	0x44, 0x20, 0x78, 0x2e, 0x73, 0x69, 0x67, 0x6d, 0x61, 0x5f, 0x75, 0x20, 0x3c, 0x20, 0x30, 0x2e,
	0x30, 0x35, 0x20, 0x41, 0x4e, 0x44, 0x20, 0x78, 0x2e, 0x61, 0x74, 0x20, 0x3e, 0x20, 0x6e, 0x6f,
	0x77, 0x28, 0x29, 0x20, 0x2d, 0x20, 0x6d, 0x61, 0x6b, 0x65, 0x5f, 0x69, 0x6e, 0x74, 0x65, 0x72,
	0x76, 0x61, 0x6c, 0x28, 0x6d, 0x69, 0x6e, 0x73, 0x20, 0x3d, 0x3e, 0x20, 0x24, 0x31, 0x29, 0x0a,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x29, 0x20, 0x70, 0x20, 0x4f, 0x4e, 0x20,
	0x74, 0x72, 0x75, 0x65, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x4c, 0x45,
	0x46, 0x54, 0x20, 0x4a, 0x4f, 0x49, 0x4e, 0x20, 0x4c, 0x41, 0x54, 0x45, 0x52, 0x41, 0x4c, 0x20,
	0x28, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x53, 0x45, 0x4c,
	0x45, 0x43, 0x54, 0x20, 0x70, 0x65, 0x72, 0x63, 0x65, 0x6e, 0x74, 0x69, 0x6c, 0x65, 0x5f, 0x63,
	0x6f, 0x6e, 0x74, 0x28, 0x30, 0x2e, 0x35, 0x29, 0x20, 0x57, 0x49, 0x54, 0x48, 0x49, 0x4e, 0x20,
	0x47, 0x52, 0x4f, 0x55, 0x50, 0x20, 0x28, 0x4f, 0x52, 0x44, 0x45, 0x52, 0x20, 0x42, 0x59, 0x20,
	0x73, 0x71, 0x72, 0x74, 0x28, 0x64, 0x65, 0x2a, 0x64, 0x65, 0x20, 0x2b, 0x20, 0x64, 0x6e, 0x2a,
	0x64, 0x6e, 0x29, 0x29, 0x20, 0x3a, 0x3a, 0x66, 0x6c, 0x6f, 0x61, 0x74, 0x38, 0x20, 0x41, 0x53,
	0x20, 0x64, 0x68, 0x5f, 0x70, 0x72, 0x65, 0x76, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x46, 0x52, 0x4f, 0x4d, 0x20, 0x62, 0x61, 0x73, 0x65, 0x5f,
	0x70, 0x70, 0x70, 0x20, 0x78, 0x20, 0x57, 0x48, 0x45, 0x52, 0x45, 0x20, 0x78, 0x2e, 0x6d, 0x6f,
	0x75, 0x6e, 0x74, 0x70, 0x6f, 0x69, 0x6e, 0x74, 0x20, 0x3d, 0x20, 0x62, 0x2e, 0x6d, 0x6f, 0x75,
	0x6e, 0x74, 0x70, 0x6f, 0x69, 0x6e, 0x74, 0x20, 0x41, 0x4e, 0x44, 0x20, 0x78, 0x2e, 0x66, 0x69,
	0x78, 0x65, 0x64, 0x20, 0x41, 0x4e, 0x44, 0x20, 0x78, 0x2e, 0x64, 0x65, 0x20, 0x49, 0x53, 0x20,
	0x4e, 0x4f, 0x54, 0x20, 0x4e, 0x55, 0x4c, 0x4c, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x41, 0x4e, 0x44, 0x20, 0x78, 0x2e, 0x61, 0x74, 0x20,
	0x42, 0x45, 0x54, 0x57, 0x45, 0x45, 0x4e, 0x20, 0x6e, 0x6f, 0x77, 0x28, 0x29, 0x20, 0x2d, 0x20,
	0x69, 0x6e, 0x74, 0x65, 0x72, 0x76, 0x61, 0x6c, 0x20, 0x27, 0x32, 0x34, 0x20, 0x68, 0x6f, 0x75,
	0x72, 0x73, 0x27, 0x20, 0x2d, 0x20, 0x6d, 0x61, 0x6b, 0x65, 0x5f, 0x69, 0x6e, 0x74, 0x65, 0x72,
	0x76, 0x61, 0x6c, 0x28, 0x6d, 0x69, 0x6e, 0x73, 0x20, 0x3d, 0x3e, 0x20, 0x24, 0x31, 0x29, 0x20,
	0x41, 0x4e, 0x44, 0x20, 0x6e, 0x6f, 0x77, 0x28, 0x29, 0x20, 0x2d, 0x20, 0x69, 0x6e, 0x74, 0x65,
	0x72, 0x76, 0x61, 0x6c, 0x20, 0x27, 0x32, 0x34, 0x20, 0x68, 0x6f, 0x75, 0x72, 0x73, 0x27, 0x0a,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x29, 0x20, 0x70, 0x70, 0x20, 0x4f, 0x4e,
	0x20, 0x74, 0x72, 0x75, 0x65, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x4c,
	0x45, 0x46, 0x54, 0x20, 0x4a, 0x4f, 0x49, 0x4e, 0x20, 0x4c, 0x41, 0x54, 0x45, 0x52, 0x41, 0x4c,
	0x20, 0x28, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x53, 0x45,
	0x4c, 0x45, 0x43, 0x54, 0x20, 0x63, 0x6f, 0x75, 0x6e, 0x74, 0x28, 0x2a, 0x29, 0x3a, 0x3a, 0x62,
	0x69, 0x67, 0x69, 0x6e, 0x74, 0x20, 0x41, 0x53, 0x20, 0x6e, 0x2c, 0x0a, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x70, 0x65,
	0x72, 0x63, 0x65, 0x6e, 0x74, 0x69, 0x6c, 0x65, 0x5f, 0x63, 0x6f, 0x6e, 0x74, 0x28, 0x30, 0x2e,
	0x35, 0x29, 0x20, 0x57, 0x49, 0x54, 0x48, 0x49, 0x4e, 0x20, 0x47, 0x52, 0x4f, 0x55, 0x50, 0x20,
	0x28, 0x4f, 0x52, 0x44, 0x45, 0x52, 0x20, 0x42, 0x59, 0x20, 0x73, 0x71, 0x72, 0x74, 0x28, 0x64,
	0x65, 0x2a, 0x64, 0x65, 0x20, 0x2b, 0x20, 0x64, 0x6e, 0x2a, 0x64, 0x6e, 0x29, 0x29, 0x3a, 0x3a,
	0x66, 0x6c, 0x6f, 0x61, 0x74, 0x38, 0x20, 0x41, 0x53, 0x20, 0x64, 0x68, 0x5f, 0x6d, 0x65, 0x64,
	0x2c, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x70, 0x65, 0x72, 0x63, 0x65, 0x6e, 0x74, 0x69, 0x6c, 0x65, 0x5f, 0x63,
	0x6f, 0x6e, 0x74, 0x28, 0x30, 0x2e, 0x35, 0x29, 0x20, 0x57, 0x49, 0x54, 0x48, 0x49, 0x4e, 0x20,
	0x47, 0x52, 0x4f, 0x55, 0x50, 0x20, 0x28, 0x4f, 0x52, 0x44, 0x45, 0x52, 0x20, 0x42, 0x59, 0x20,
	0x64, 0x75, 0x29, 0x3a, 0x3a, 0x66, 0x6c, 0x6f, 0x61, 0x74, 0x38, 0x20, 0x41, 0x53, 0x20, 0x64,
	0x75, 0x5f, 0x6d, 0x65, 0x64, 0x2c, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x61, 0x76, 0x67, 0x28, 0x43, 0x41, 0x53,
	0x45, 0x20, 0x57, 0x48, 0x45, 0x4e, 0x20, 0x73, 0x71, 0x72, 0x74, 0x28, 0x64, 0x65, 0x2a, 0x64,
	0x65, 0x20, 0x2b, 0x20, 0x64, 0x6e, 0x2a, 0x64, 0x6e, 0x29, 0x20, 0x3e, 0x20, 0x24, 0x32, 0x20,
	0x4f, 0x52, 0x20, 0x61, 0x62, 0x73, 0x28, 0x64, 0x75, 0x29, 0x20, 0x3e, 0x20, 0x24, 0x32, 0x20,
	0x54, 0x48, 0x45, 0x4e, 0x20, 0x31, 0x2e, 0x30, 0x20, 0x45, 0x4c, 0x53, 0x45, 0x20, 0x30, 0x2e,
	0x30, 0x20, 0x45, 0x4e, 0x44, 0x29, 0x3a, 0x3a, 0x66, 0x6c, 0x6f, 0x61, 0x74, 0x38, 0x20, 0x41,
	0x53, 0x20, 0x6f, 0x66, 0x66, 0x5f, 0x72, 0x61, 0x74, 0x69, 0x6f, 0x0a, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x46, 0x52, 0x4f, 0x4d, 0x20, 0x62, 0x61,
	0x73, 0x65, 0x5f, 0x72, 0x74, 0x6b, 0x20, 0x78, 0x20, 0x57, 0x48, 0x45, 0x52, 0x45, 0x20, 0x78,
	0x2e, 0x6d, 0x6f, 0x75, 0x6e, 0x74, 0x70, 0x6f, 0x69, 0x6e, 0x74, 0x20, 0x3d, 0x20, 0x62, 0x2e,
	0x6d, 0x6f, 0x75, 0x6e, 0x74, 0x70, 0x6f, 0x69, 0x6e, 0x74, 0x20, 0x41, 0x4e, 0x44, 0x20, 0x78,
	0x2e, 0x66, 0x69, 0x78, 0x65, 0x64, 0x20, 0x41, 0x4e, 0x44, 0x20, 0x78, 0x2e, 0x64, 0x65, 0x20,
	0x49, 0x53, 0x20, 0x4e, 0x4f, 0x54, 0x20, 0x4e, 0x55, 0x4c, 0x4c, 0x0a, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x41, 0x4e, 0x44, 0x20, 0x78, 0x2e,
	0x72, 0x65, 0x66, 0x65, 0x72, 0x65, 0x6e, 0x63, 0x65, 0x20, 0x3d, 0x20, 0x28, 0x53, 0x45, 0x4c,
	0x45, 0x43, 0x54, 0x20, 0x72, 0x65, 0x66, 0x65, 0x72, 0x65, 0x6e, 0x63, 0x65, 0x20, 0x46, 0x52,
	0x4f, 0x4d, 0x20, 0x62, 0x61, 0x73, 0x65, 0x5f, 0x72, 0x74, 0x6b, 0x5f, 0x73, 0x74, 0x61, 0x74,
	0x65, 0x20, 0x73, 0x20, 0x57, 0x48, 0x45, 0x52, 0x45, 0x20, 0x73, 0x2e, 0x6d, 0x6f, 0x75, 0x6e,
	0x74, 0x70, 0x6f, 0x69, 0x6e, 0x74, 0x20, 0x3d, 0x20, 0x62, 0x2e, 0x6d, 0x6f, 0x75, 0x6e, 0x74,
	0x70, 0x6f, 0x69, 0x6e, 0x74, 0x29, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x41, 0x4e, 0x44, 0x20, 0x78, 0x2e, 0x73, 0x69, 0x67, 0x6d, 0x61,
	0x5f, 0x75, 0x20, 0x49, 0x53, 0x20, 0x4e, 0x4f, 0x54, 0x20, 0x4e, 0x55, 0x4c, 0x4c, 0x20, 0x41,
	0x4e, 0x44, 0x20, 0x78, 0x2e, 0x73, 0x69, 0x67, 0x6d, 0x61, 0x5f, 0x75, 0x20, 0x3c, 0x20, 0x30,
	0x2e, 0x30, 0x33, 0x20, 0x41, 0x4e, 0x44, 0x20, 0x78, 0x2e, 0x61, 0x74, 0x20, 0x3e, 0x20, 0x6e,
	0x6f, 0x77, 0x28, 0x29, 0x20, 0x2d, 0x20, 0x6d, 0x61, 0x6b, 0x65, 0x5f, 0x69, 0x6e, 0x74, 0x65,
	0x72, 0x76, 0x61, 0x6c, 0x28, 0x6d, 0x69, 0x6e, 0x73, 0x20, 0x3d, 0x3e, 0x20, 0x24, 0x31, 0x29,
	0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x29, 0x20, 0x6b, 0x20, 0x4f, 0x4e,
	0x20, 0x74, 0x72, 0x75, 0x65, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x4c,
	0x45, 0x46, 0x54, 0x20, 0x4a, 0x4f, 0x49, 0x4e, 0x20, 0x4c, 0x41, 0x54, 0x45, 0x52, 0x41, 0x4c,
	0x20, 0x28, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x53, 0x45,
	0x4c, 0x45, 0x43, 0x54, 0x20, 0x70, 0x65, 0x72, 0x63, 0x65, 0x6e, 0x74, 0x69, 0x6c, 0x65, 0x5f,
	0x63, 0x6f, 0x6e, 0x74, 0x28, 0x30, 0x2e, 0x35, 0x29, 0x20, 0x57, 0x49, 0x54, 0x48, 0x49, 0x4e,
	0x20, 0x47, 0x52, 0x4f, 0x55, 0x50, 0x20, 0x28, 0x4f, 0x52, 0x44, 0x45, 0x52, 0x20, 0x42, 0x59,
	0x20, 0x73, 0x71, 0x72, 0x74, 0x28, 0x64, 0x65, 0x2a, 0x64, 0x65, 0x20, 0x2b, 0x20, 0x64, 0x6e,
	0x2a, 0x64, 0x6e, 0x29, 0x29, 0x3a, 0x3a, 0x66, 0x6c, 0x6f, 0x61, 0x74, 0x38, 0x20, 0x41, 0x53,
	0x20, 0x64, 0x68, 0x5f, 0x70, 0x72, 0x65, 0x76, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x46, 0x52, 0x4f, 0x4d, 0x20, 0x62, 0x61, 0x73, 0x65, 0x5f,
	0x72, 0x74, 0x6b, 0x20, 0x78, 0x20, 0x57, 0x48, 0x45, 0x52, 0x45, 0x20, 0x78, 0x2e, 0x6d, 0x6f,
	0x75, 0x6e, 0x74, 0x70, 0x6f, 0x69, 0x6e, 0x74, 0x20, 0x3d, 0x20, 0x62, 0x2e, 0x6d, 0x6f, 0x75,
	0x6e, 0x74, 0x70, 0x6f, 0x69, 0x6e, 0x74, 0x20, 0x41, 0x4e, 0x44, 0x20, 0x78, 0x2e, 0x66, 0x69,
	0x78, 0x65, 0x64, 0x20, 0x41, 0x4e, 0x44, 0x20, 0x78, 0x2e, 0x64, 0x65, 0x20, 0x49, 0x53, 0x20,
	0x4e, 0x4f, 0x54, 0x20, 0x4e, 0x55, 0x4c, 0x4c, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x41, 0x4e, 0x44, 0x20, 0x78, 0x2e, 0x72, 0x65, 0x66,
	0x65, 0x72, 0x65, 0x6e, 0x63, 0x65, 0x20, 0x3d, 0x20, 0x28, 0x53, 0x45, 0x4c, 0x45, 0x43, 0x54,
	0x20, 0x72, 0x65, 0x66, 0x65, 0x72, 0x65, 0x6e, 0x63, 0x65, 0x20, 0x46, 0x52, 0x4f, 0x4d, 0x20,
	0x62, 0x61, 0x73, 0x65, 0x5f, 0x72, 0x74, 0x6b, 0x5f, 0x73, 0x74, 0x61, 0x74, 0x65, 0x20, 0x73,
	0x20, 0x57, 0x48, 0x45, 0x52, 0x45, 0x20, 0x73, 0x2e, 0x6d, 0x6f, 0x75, 0x6e, 0x74, 0x70, 0x6f,
	0x69, 0x6e, 0x74, 0x20, 0x3d, 0x20, 0x62, 0x2e, 0x6d, 0x6f, 0x75, 0x6e, 0x74, 0x70, 0x6f, 0x69,
	0x6e, 0x74, 0x29, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x41, 0x4e, 0x44, 0x20, 0x78, 0x2e, 0x61, 0x74, 0x20, 0x42, 0x45, 0x54, 0x57, 0x45,
	0x45, 0x4e, 0x20, 0x6e, 0x6f, 0x77, 0x28, 0x29, 0x20, 0x2d, 0x20, 0x69, 0x6e, 0x74, 0x65, 0x72,
	0x76, 0x61, 0x6c, 0x20, 0x27, 0x32, 0x34, 0x20, 0x68, 0x6f, 0x75, 0x72, 0x73, 0x27, 0x20, 0x2d,
	0x20, 0x6d, 0x61, 0x6b, 0x65, 0x5f, 0x69, 0x6e, 0x74, 0x65, 0x72, 0x76, 0x61, 0x6c, 0x28, 0x6d,
	0x69, 0x6e, 0x73, 0x20, 0x3d, 0x3e, 0x20, 0x24, 0x31, 0x29, 0x20, 0x41, 0x4e, 0x44, 0x20, 0x6e,
	0x6f, 0x77, 0x28, 0x29, 0x20, 0x2d, 0x20, 0x69, 0x6e, 0x74, 0x65, 0x72, 0x76, 0x61, 0x6c, 0x20,
	0x27, 0x32, 0x34, 0x20, 0x68, 0x6f, 0x75, 0x72, 0x73, 0x27, 0x0a, 0x20, 0x20, 0x20, 0x20, 0x20,
	0x20, 0x20, 0x20, 0x20, 0x29, 0x20, 0x6b, 0x70, 0x20, 0x4f, 0x4e, 0x20, 0x74, 0x72, 0x75, 0x65,
	0x0a, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x57, 0x48, 0x45, 0x52, 0x45, 0x20,
	0x62, 0x2e, 0x73, 0x74, 0x61, 0x74, 0x65, 0x20, 0x49, 0x4e, 0x20, 0x28, 0x27, 0x61, 0x63, 0x74,
	0x69, 0x76, 0x65, 0x27, 0x2c, 0x20, 0x27, 0x64, 0x65, 0x67, 0x72, 0x61, 0x64, 0x65, 0x64, 0x27,
	0x2c, 0x20, 0x27, 0x71, 0x75, 0x61, 0x72, 0x61, 0x6e, 0x74, 0x69, 0x6e, 0x65, 0x27, 0x29, 0x20,
	0x41, 0x4e, 0x44, 0x20, 0x28, 0x62, 0x2e, 0x6f, 0x72, 0x69, 0x67, 0x69, 0x6e, 0x20, 0x3d, 0x20,
	0x27, 0x6c, 0x6f, 0x63, 0x61, 0x6c, 0x27, 0x20, 0x4f, 0x52, 0x20, 0x62, 0x2e, 0x71, 0x63, 0x5f,
	0x65, 0x6e, 0x61, 0x62, 0x6c, 0x65, 0x64, 0x20, 0x4f, 0x52, 0x20, 0x62, 0x2e, 0x70, 0x70, 0x70,
	0x5f, 0x65, 0x6e, 0x61, 0x62, 0x6c, 0x65, 0x64, 0x20, 0x4f, 0x52, 0x20, 0x62, 0x2e, 0x72, 0x74,
	0x6b, 0x5f, 0x65, 0x6e, 0x61, 0x62, 0x6c, 0x65, 0x64, 0x29, 0x00,
};

/* alerts.rs : demote */
#define SQL_ALERT_DEMOTE \
	"UPDATE alerts SET level = $2, message = $3\n" \
	"          WHERE key = $1 AND resolved_at IS NULL AND CASE level WHEN 'critical' THEN 3 WHEN 'warning' THEN 2 ELSE 1 END > $4\n" \
	"            AND opened_at > now() - interval '20 minutes'"

/* watch.rs : corrected_position */
#define SQL_WATCH_CORRECTED_RTK \
	"SELECT mean_x, mean_y, mean_z, mean_n FROM base_rtk_state WHERE mountpoint = $1"

/* watch.rs : corrected_position */
#define SQL_WATCH_CORRECTED_PPP \
	"SELECT mean_x, mean_y, mean_z, mean_n FROM base_ppp_state WHERE mountpoint = $1"

/* api/receivers.rs : check_stalled */
#define SQL_RECEIVERS_STALLED \
	"SELECT r.id, r.mountpoint, f.product, f.version FROM receiver_updates r\n" \
	"           JOIN receiver_firmwares f ON f.id = r.firmware_id\n" \
	"          WHERE r.state = 'served' AND r.not_after > now()\n" \
	"            AND GREATEST(r.served_at, r.not_before) < now() - make_interval(mins => $1)"

/* db.rs : privacy_check */
#define SQL_PRIVACY_CHECK \
	"SELECT (SELECT count(*) FROM gga_points WHERE at < now() - make_interval(hours => $1 + 2)),\n" \
	"                (SELECT count(*) FROM sessions WHERE kind = 'client' AND ended_at IS NOT NULL AND lat IS NOT NULL\n" \
	"                    AND (lat <> round(lat::numeric, 1)::float8 OR lon <> round(lon::numeric, 1)::float8)),\n" \
	"                (SELECT count(*) FROM sessions WHERE kind = 'client'\n" \
	"                    AND ended_at < now() - make_interval(days => $2 + 1))"

/* alerts.rs : dispatch */
#define SQL_ALERT_NOTIFIED \
	"UPDATE alerts SET notified_at = now() WHERE id = $1"

/* api/rover_events.rs : watch_once */
#define SQL_RW_SESSIONS \
	"SELECT s.id, s.user_hash, s.mountpoint, s.virtual_mountpoint, s.distance_km, s.vbs_active,\n" \
	"                d.id AS device_id\n" \
	"           FROM sessions s LEFT JOIN rover_devices d ON d.ntrip_user_hash = s.user_hash AND d.revoked_at IS NULL\n" \
	"          WHERE s.ended_at IS NULL AND s.kind = 'client' AND s.user_hash IS NOT NULL"

/* api/rover_events.rs : watch_once */
#define SQL_RW_FORGET \
	"DELETE FROM rover_watch w WHERE NOT EXISTS\n" \
	"           (SELECT 1 FROM sessions s WHERE s.id = w.session_id AND s.ended_at IS NULL)"

/* api/rover_events.rs : watch_once */
#define SQL_RW_OLD \
	"SELECT served, degraded, quarantined, reference_generation, out_of_coverage\n" \
	"               FROM rover_watch WHERE device_id = $1 AND session_id = $2"

/* api/rover_events.rs : watch_once */
#define SQL_RW_UPSERT \
	"INSERT INTO rover_watch (device_id, session_id, served, degraded, quarantined, reference_generation, out_of_coverage)\n" \
	"             VALUES ($1, $2, $3, $4, $5, $6, $7)\n" \
	"             ON CONFLICT (device_id, session_id) DO UPDATE SET served = EXCLUDED.served,\n" \
	"               degraded = EXCLUDED.degraded, quarantined = EXCLUDED.quarantined,\n" \
	"               reference_generation = EXCLUDED.reference_generation,\n" \
	"               out_of_coverage = EXCLUDED.out_of_coverage, updated_at = now()"

/* api/rover_events.rs : spawn */
#define SQL_RW_RINEX_INTERRUPTED \
	"UPDATE rinex_jobs SET state = 'failed', error = 'interrompu par un redémarrage du hub', finished_at = now()\n" \
	"              WHERE state IN ('queued', 'running')"

/* api/rover_events.rs : spawn */
#define SQL_RW_EVENTS_PURGE \
	"DELETE FROM rover_events WHERE at < now() - make_interval(days => $1)"

/* api/rover_rinex.rs : purge_jobs */
#define SQL_RINEX_OLD_JOBS \
	"SELECT id FROM rinex_jobs WHERE finished_at < now() - make_interval(hours => $1)"

/* api/rover_ppk.rs : purge_jobs */
#define SQL_PPK_OLD_JOBS \
	"SELECT id FROM ppk_jobs WHERE finished_at < now() - make_interval(hours => $1)"

/* api/station.rs : notify_expiring_tokens */
#define SQL_TOKENS_EXPIRING \
	"UPDATE station_tokens SET rotation_notified_at = now()\n" \
	"          WHERE revoked_at IS NULL AND rotated_to IS NULL AND rotation_notified_at IS NULL\n" \
	"            AND expires_at IS NOT NULL AND expires_at > now() AND expires_at < now() + interval '7 days'\n" \
	"          RETURNING token_id, mountpoint, expires_at"

/* api/station.rs : advice_watch */
#define SQL_ADVICE_WATCH \
	"SELECT DISTINCT ON (s.mountpoint) s.mountpoint, s.sats, s.suite, b.receiver, a.codes,\n" \
	"                m.doc AS declared, t.data AS telemetry\n" \
	"           FROM stream_sky s JOIN bases b USING (mountpoint)\n" \
	"           LEFT JOIN station_advice_state a USING (mountpoint)\n" \
	"           LEFT JOIN station_metadata m USING (mountpoint)\n" \
	"           LEFT JOIN LATERAL (\n" \
	"                SELECT data FROM telemetry\n" \
	"                 WHERE mountpoint = s.mountpoint AND at > now() - interval '1 hour'\n" \
	"                 ORDER BY at DESC LIMIT 1) t ON true\n" \
	"          WHERE s.at > now() - interval '1 hour'\n" \
	"          ORDER BY s.mountpoint, s.at DESC"

/* api/station.rs : advice_watch */
#define SQL_ADVICE_EVENT \
	"SELECT station_event($1, 'advice_changed', $2, $3, $4)"

/* api/station.rs : advice_watch */
#define SQL_ADVICE_EVENT_GONE \
	"SELECT station_event($1, 'advice_changed', 'info', $2, $3)"

/* api/station.rs : advice_watch */
#define SQL_ADVICE_STATE \
	"INSERT INTO station_advice_state (mountpoint, codes) VALUES ($1, $2)\n" \
	"             ON CONFLICT (mountpoint) DO UPDATE SET codes = EXCLUDED.codes, at = now()"

/* api/station.rs : notify_expiring_tokens */
#define SQL_TOKENS_EVENT \
	"SELECT station_event($1, 'token_rotation_due', 'warning', $2, $3)"

/* alerts.rs : dispatch */
#define SQL_ALERT_NOTIFIED_RESOLVE \
	"UPDATE alerts SET resolve_notified_at = now() WHERE id = $1"

/* bin/gnss_transform.rs : main */
#define SQL_TRANSFORM_READY \
	"SELECT 1 FROM transform_rules LIMIT 1"

/* bin/gnss_transform.rs : main */
#define SQL_TRANSFORM_RULES \
	"SELECT id, source_mount, target_mount, rules, target_password FROM transform_rules WHERE enabled"

/* bin/gnss_transform.rs : status */
#define SQL_TRANSFORM_STATUS \
	"UPDATE transform_rules SET status = $2, status_at = now() WHERE id = $1"

/* bin/gnss_transform.rs : relay */
#define SQL_TRANSFORM_REFERENCE \
	"SELECT ref_x, ref_y, ref_z, ref_frame FROM bases WHERE mountpoint = $1"

/* streams.rs : endpoint_for */
#define SQL_STREAMS_ENDPOINT \
	"SELECT origin, remote_host, remote_port, remote_user, remote_password FROM bases WHERE mountpoint = $1"

/* bin/gnss_qc.rs : main */
#define SQL_QC_READY \
	"SELECT 1 FROM stream_qc LIMIT 1"

/* bin/gnss_qc.rs : main */
#define SQL_QC_TARGETS \
	"SELECT mountpoint, origin, ref_x, ref_y, ref_z, bench FROM bases\n" \
	"              WHERE state NOT IN ('archived', 'quarantine') AND (qc_enabled OR origin = 'local')"

/* bin/gnss_qc.rs : main */
#define SQL_QC_VBS_PROBES \
	"SELECT id, name, lat, lon, alt FROM vbs_probes WHERE enabled ORDER BY id"

/* bin/gnss_qc.rs : main */
#define SQL_QC_SERVICE_PROBES \
	"SELECT id, name, mountpoint, lat, lon, alt, via_public, interval_s\n" \
	"               FROM service_probes WHERE enabled ORDER BY id"

/* bin/gnss_qc.rs : follow_service_probe */
#define SQL_QC_ALERT_OPEN \
	"SELECT EXISTS (SELECT 1 FROM alerts WHERE key = $1 AND resolved_at IS NULL)"

/* bin/gnss_qc.rs : follow_probe */
#define SQL_QC_PROBE_DOWN \
	"UPDATE vbs_probes SET served_kind = 'down', detail = $2, last_qc_at = now() WHERE id = $1"

/* bin/gnss_qc.rs : store_probe */
#define SQL_QC_PROBE_STREAM_QC \
	"INSERT INTO stream_qc (mountpoint, window_s, bytes, frames, crc_errors, epochs, latency_ms_avg, latency_ms_max, msg_counts,\n" \
	"                                sats, bands, has_1005, has_1033, has_1230, has_eph, pos_x, pos_y, pos_z, pos_dev_m, score)\n" \
	"         VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9, $10, $11, $12, $13, $14, $15, $16, $17, $18, $19, $20)"

/* bin/gnss_qc.rs : store_probe */
#define SQL_QC_PROBE_BASES \
	"SELECT mountpoint, ref_x, ref_y, ref_z FROM bases WHERE ref_x IS NOT NULL AND state <> 'archived'"

/* bin/gnss_qc.rs : store_probe */
#define SQL_QC_PROBE_UPDATE \
	"UPDATE vbs_probes SET served_kind = COALESCE($2, served_kind), served_by = CASE WHEN $2 = 'synthesised' THEN NULL ELSE COALESCE($3, served_by) END,\n" \
	"                station_id = COALESCE($4, station_id), pos_lat = COALESCE($5, pos_lat), pos_lon = COALESCE($6, pos_lon),\n" \
	"                pos_dist_km = COALESCE($7, pos_dist_km), score = $8, last_qc_at = now(),\n" \
	"                detail = $9\n" \
	"          WHERE id = $1"

/* bin/gnss_qc.rs : run */
#define SQL_QC_STREAM_SKY \
	"INSERT INTO stream_sky (mountpoint, window_s, sats, suite) VALUES ($1, $2, $3, $4)"

/* bin/gnss_qc.rs : eph_publisher */
#define SQL_QC_EPH_CONFIG \
	"SELECT eph_enabled, eph_mountpoint, eph_password FROM ssr_config WHERE id = 1"

/* bin/gnss_qc.rs : store */
#define SQL_QC_STREAM_QC \
	"INSERT INTO stream_qc (mountpoint, window_s, bytes, frames, crc_errors, epochs, latency_ms_avg, latency_ms_max, msg_counts,\n" \
	"                                sats, bands, has_1005, has_1033, has_1230, has_eph, pos_x, pos_y, pos_z, pos_dev_m, score,\n" \
	"                                health_detail, last_by_type)\n" \
	"         VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9, $10, $11, $12, $13, $14, $15, $16, $17, $18, $19, $20, $21, $22)"

/* bin/gnss_qc.rs : store */
#define SQL_QC_BASE_HEALTH \
	"UPDATE bases SET health_score = $2, health_detail = $3, last_qc_at = now(),\n" \
	"                last_seen_at = CASE WHEN $4 > 0 THEN now() ELSE last_seen_at END,\n" \
	"                receiver = CASE WHEN $5::jsonb IS NOT NULL THEN COALESCE(receiver, '{}'::jsonb) || $5::jsonb ELSE receiver END\n" \
	"          WHERE mountpoint = $1"

/* bin/gnss_qc.rs : benches */
#define SQL_QC_BENCH_ROWS \
	"SELECT bench, mountpoint FROM bases WHERE bench IS NOT NULL ORDER BY bench, mountpoint"

/* bin/gnss_qc.rs : benches */
#define SQL_QC_BENCH_SETTING \
	"INSERT INTO settings (key, value, updated_at) VALUES ($1, $2, now()) ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()"

/* service_probe_api.rs : record */
#define SQL_SP_RECORD_BASES \
	"SELECT mountpoint, ref_x, ref_y, ref_z FROM bases WHERE ref_x IS NOT NULL AND state <> 'archived'"

/* service_probe_api.rs : record */
#define SQL_SP_RECORD_INSERT \
	"INSERT INTO service_probe_results (probe_id, ok, state, public_path, endpoint, connect_ms, first_frame_ms, frames, bytes,\n" \
	"                                            crc_errors, epochs, latency_ms_avg, latency_ms_max, sats, has_1005, station_id,\n" \
	"                                            served_by, error, reasons)\n" \
	"         VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9, $10, $11, $12, $13, $14, $15, $16, $17, $18, $19)"

/* service_probe_api.rs : record */
#define SQL_SP_RECORD_UPDATE \
	"UPDATE service_probes SET state = $2,\n" \
	"                state_since = CASE WHEN state_since IS NULL OR state IS DISTINCT FROM $2 THEN now() ELSE state_since END,\n" \
	"                last_at = now(), last_public = $3, last_endpoint = $4, last_error = $5, last_reasons = $6,\n" \
	"                failures = $7, successes = $8, alert_open = $9\n" \
	"          WHERE id = $1"

/* alerts.rs : escalate */
#define SQL_ALERT_ESCALATE \
	"UPDATE alerts SET level = $2, message = $3, notified_at = NULL, owner_notified_at = NULL\n" \
	"          WHERE key = $1 AND resolved_at IS NULL AND CASE level WHEN 'critical' THEN 3 WHEN 'warning' THEN 2 ELSE 1 END < $4"

/* bin/hubctl.rs : main */
#define SQL_HUBCTL_USER_ADD \
	"INSERT INTO users (username, password_hash, role) VALUES ($1, $2, $3)"

/* bin/hubctl.rs : main */
#define SQL_HUBCTL_TOTP_OFF \
	"UPDATE users SET totp_secret = NULL, totp_pending = NULL, totp_enabled_at = NULL, mfa_until = NULL\n" \
	"                  WHERE username = $1 AND kind = 'human' RETURNING id"

/* bin/hubctl.rs : main */
#define SQL_HUBCTL_TOTP_OFF_CODES \
	"DELETE FROM user_recovery_codes WHERE user_id = $1"

/* bin/hubctl.rs : main */
#define SQL_HUBCTL_TOTP_OFF_LOG \
	"INSERT INTO moderation_log (actor, action, target, details) VALUES (NULL, 'totp_reset_hubctl', $1, '{}'::jsonb)"

/* bin/hubctl.rs : main */
#define SQL_HUBCTL_CHECK_USERS \
	"SELECT count(*) FROM users"

/* securite.rs : reset_password_local */
#define SQL_RESET_PASSWORD_LOCAL \
	"UPDATE users SET password_hash = $2, disabled = false, session_gen = session_gen + 1\n" \
	"          WHERE username = $1 AND kind = 'human' RETURNING id"

/* securite.rs : reset_password_local */
#define SQL_RESET_PASSWORD_LOCAL_LINKS \
	"UPDATE password_resets SET used_at = now() WHERE user_id = $1 AND used_at IS NULL"

/* sessions.rs : revoke_all */
#define SQL_SESSIONS_REVOKE_ALL \
	"UPDATE user_sessions SET revoked_at = now() WHERE user_id = $1 AND revoked_at IS NULL"

/* securite.rs : alerte */
#define SQL_SECURITE_ADMIN_EMAILS \
	"SELECT email FROM users WHERE role = 'admin' AND NOT disabled AND kind = 'human' AND email IS NOT NULL AND email <> ''"

/* db.rs : purge */
#define SQL_PURGE_STREAM_QC \
	"DELETE FROM stream_qc WHERE at < now() - make_interval(days => $1)"

/* db.rs : purge */
#define SQL_PURGE_ERROR_REPORTS \
	"DELETE FROM error_reports WHERE last_at < now() - make_interval(days => $1)"

/* db.rs : purge */
#define SQL_PURGE_TRAFFIC \
	"DELETE FROM traffic WHERE minute < now() - make_interval(days => $1)"

/* db.rs : purge */
#define SQL_PURGE_TELEMETRY \
	"DELETE FROM telemetry WHERE at < now() - make_interval(days => $1)"

/* db.rs : purge */
#define SQL_PURGE_BASE_PPP \
	"DELETE FROM base_ppp WHERE at < now() - make_interval(days => $1)"

/* db.rs : purge */
#define SQL_PURGE_BASE_RTK \
	"DELETE FROM base_rtk WHERE at < now() - make_interval(days => $1)"

/* db.rs : purge */
#define SQL_PURGE_BASE_HYBRID \
	"DELETE FROM base_hybrid WHERE at < now() - make_interval(days => $1)"

/* db.rs : purge */
#define SQL_PURGE_BASE_NETWORK_HISTORY \
	"DELETE FROM base_network_history WHERE at < now() - make_interval(days => $1)"

/* db.rs : purge */
#define SQL_PURGE_STREAM_SKY \
	"DELETE FROM stream_sky WHERE at < now() - make_interval(days => $1)"

/* db.rs : purge */
#define SQL_PURGE_HOST_METRICS \
	"DELETE FROM host_metrics WHERE at < now() - make_interval(days => $1)"

/* db.rs : purge */
#define SQL_PURGE_STATION_EVENTS \
	"DELETE FROM station_events WHERE at < now() - make_interval(days => $1)"

/* db.rs : purge */
#define SQL_PURGE_SERVICE_PROBE_RESULTS \
	"DELETE FROM service_probe_results WHERE at < now() - make_interval(days => $1)"

/* api/public_casters.rs : lock */
#define SQL_PC_LOCK \
	"SELECT pg_advisory_xact_lock(8162,1)"

/* api/public_casters.rs : audit */
#define SQL_PC_AUDIT \
	"INSERT INTO moderation_log(actor,action,target,details) VALUES(NULLIF($1,0),$2,$3,$4)"

/* api/public_casters.rs : list */
#define SQL_PC_LIST \
	"SELECT to_jsonb(c) || jsonb_build_object('mountpoint_count',(SELECT count(*) FROM public_caster_mountpoints m WHERE m.caster_id=c.id)) FROM public_casters c WHERE observed_state<>'removed' ORDER BY c.domain LIMIT 64"

/* api/public_casters.rs : readiness */
#define SQL_PC_EXISTS \
	"SELECT EXISTS(SELECT 1 FROM public_casters WHERE id=$1)"

/* api/public_casters.rs : for_base */
#define SQL_PC_BASE_EXISTS \
	"SELECT EXISTS(SELECT 1 FROM bases WHERE mountpoint=$1)"

/* api/public_casters.rs : for_base */
#define SQL_PC_FOR_BASE \
	"SELECT jsonb_build_object('id',c.id,'domain',c.domain,'plain_port',c.plain_port,\n" \
	"        'tls_port',c.tls_port,'desired_state',c.desired_state,'observed_state',c.observed_state,\n" \
	"        'revision',c.revision,'applied_revision',c.applied_revision)\n" \
	"        FROM public_casters c JOIN public_caster_mountpoints m ON m.caster_id=c.id\n" \
	"        WHERE m.mountpoint=$1 AND c.observed_state<>'removed' ORDER BY c.domain LIMIT 64"

/* api/public_casters.rs : create */
#define SQL_PC_COUNT \
	"SELECT count(*) FROM public_casters WHERE observed_state<>'removed'"

/* api/public_casters.rs : create */
#define SQL_PC_COLLISION \
	"SELECT EXISTS(SELECT 1 FROM public_casters WHERE plain_port=$1 OR tls_port=$1 OR plain_port=$2)"

/* api/public_casters.rs : create */
#define SQL_PC_INSERT \
	"INSERT INTO public_casters(id,domain,plain_port,tls_port,contact_email) VALUES($1,$2,$3,$4,$5)"

/* api/public_casters.rs : list_members */
#define SQL_PC_MEMBERS_REVISION \
	"SELECT revision FROM public_casters WHERE id=$1 FOR SHARE"

/* api/public_casters.rs : list_members */
#define SQL_PC_MEMBERS_PAGE \
	"SELECT mountpoint FROM public_caster_mountpoints WHERE caster_id=$1 AND mountpoint>$2 ORDER BY mountpoint LIMIT 101"

/* api/public_casters.rs : dns_access */
#define SQL_PC_DNS_LOCK \
	"SELECT pg_advisory_xact_lock(8165,1)"

/* api/public_casters.rs : dns_access */
#define SQL_PC_DNS_ZONE \
	"SELECT zone FROM dns_credentials WHERE id=$1"

/* api/public_casters.rs : dns_access */
#define SQL_PC_DNS_DOMAIN \
	"SELECT domain FROM public_casters WHERE id=$1"

/* api/public_casters.rs : dns_access */
#define SQL_PC_DNS_SET \
	"UPDATE public_casters SET dns_credential_id=$2,revision=revision+1,updated_at=now() WHERE id=$1 RETURNING revision"

/* api/public_casters.rs : revision */
#define SQL_PC_REVISION \
	"SELECT revision,desired_state FROM public_casters WHERE id=$1 FOR UPDATE"

/* api/public_casters.rs : action */
#define SQL_PC_ACTION \
	"UPDATE public_casters SET desired_state=COALESCE($2,desired_state),renewal_requested=$3,revision=revision+1,updated_at=now() WHERE id=$1 RETURNING revision"

/* api/public_casters.rs : members */
#define SQL_PC_MEMBERS_DELETE \
	"DELETE FROM public_caster_mountpoints WHERE caster_id=$1"

/* api/public_casters.rs : members */
#define SQL_PC_MEMBERS_INSERT \
	"INSERT INTO public_caster_mountpoints(caster_id,mountpoint) SELECT $1,unnest($2::text[])"

/* api/public_casters.rs : members */
#define SQL_PC_MEMBERS_BUMP \
	"UPDATE public_casters SET revision=revision+1,updated_at=now() WHERE id=$1 RETURNING revision"

/* public_caster_snapshot.rs : load */
#define SQL_PCS_REVISION \
	"SELECT revision FROM public_casters WHERE id=$1"

/* public_caster_snapshot.rs : load */
#define SQL_PCS_MEMBERS \
	"SELECT b.mountpoint,b.origin,b.state,b.str_line,b.source_user,b.source_password FROM bases b JOIN public_caster_mountpoints m ON m.mountpoint=b.mountpoint WHERE m.caster_id=$1 ORDER BY b.mountpoint LIMIT 10001"

/* api/dns_credentials.rs : list */
#define SQL_DNS_LIST \
	"SELECT jsonb_build_object('id',id,'provider',provider,'zone',zone,'revision',revision,'created_at',created_at,'access_verified',false,'checked_at',checked_at,'check_result',check_result) FROM dns_credentials ORDER BY provider,zone LIMIT 64"

/* api/dns_credentials.rs : create */
#define SQL_DNS_LOCK \
	"SELECT pg_advisory_xact_lock(8165,1)"

/* api/dns_credentials.rs : create */
#define SQL_DNS_COUNT \
	"SELECT count(*) FROM dns_credentials"

/* api/dns_credentials.rs : create */
#define SQL_DNS_INSERT \
	"INSERT INTO dns_credentials(id,provider,zone,sealed) VALUES($1,$2,$3,$4)"

/* api/dns_credentials.rs : create */
#define SQL_DNS_LOG_CREATED \
	"INSERT INTO moderation_log(actor,action,target,details) VALUES(NULLIF($1,0),'dns_credentials_created',$2,'{}')"

/* api/dns_credentials.rs : remove */
#define SQL_DNS_USED \
	"SELECT EXISTS(SELECT 1 FROM public_casters WHERE dns_credential_id=$1)"

/* api/dns_credentials.rs : remove */
#define SQL_DNS_DELETE \
	"DELETE FROM dns_credentials WHERE id=$1 AND revision=$2"

/* api/dns_credentials.rs : remove */
#define SQL_DNS_LOG_REMOVED \
	"INSERT INTO moderation_log(actor,action,target,details) VALUES(NULLIF($1,0),'dns_credentials_removed',$2,'{}')"

/* api/dns_credentials.rs : check */
#define SQL_DNS_CHECK_START \
	"UPDATE dns_credentials SET check_ticket=$3,check_started_at=clock_timestamp(),checked_at=NULL,check_result='pending' WHERE id=$1 AND revision=$2 AND (check_started_at IS NULL OR check_started_at < clock_timestamp()-interval '60 seconds') RETURNING provider,zone,sealed"

/* api/dns_credentials.rs : check */
#define SQL_DNS_LOG_CHECK_REQUESTED \
	"INSERT INTO moderation_log(actor,action,target,details) VALUES(NULLIF($1,0),'dns_credentials_check_requested',$2,'{}')"

/* api/dns_credentials.rs : check */
#define SQL_DNS_CHECK_DONE \
	"UPDATE dns_credentials SET checked_at=clock_timestamp(),check_result=$3 WHERE id=$1 AND revision=$2 AND check_result='pending' AND check_ticket=$4"

/* api/dns_credentials.rs : check */
#define SQL_DNS_LOG_CHECKED \
	"INSERT INTO moderation_log(actor,action,target,details) VALUES(NULLIF($1,0),'dns_credentials_checked',$2,jsonb_build_object('result',$3::text))"

/* api/host.rs : report */
#define SQL_HOST_REPORT_METRICS \
	"INSERT INTO host_metrics (cpu_pct, load_1, temp_c, mem_used_pct, swap_used_pct, disk_used_pct, net_rx_bps, net_tx_bps, throttled, data)\n" \
	"         VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9, $10)"

/* api/host.rs : report */
#define SQL_HOST_REPORT_INVENTORY \
	"UPDATE host_state SET inventory = $1, updated_at = now() WHERE id = 1"

/* api/host.rs : report */
#define SQL_HOST_REPORT_UPDATES \
	"UPDATE host_state SET updates = $1 WHERE id = 1"

/* api/host.rs : report */
#define SQL_HOST_REPORT_LAST_ACTION \
	"UPDATE host_state SET last_action = $1,\n" \
	"               request = CASE WHEN request = $1->>'action' AND requested_at < ($1->>'finished_at')::timestamptz THEN NULL ELSE request END,\n" \
	"               request_sent_at = CASE WHEN request = $1->>'action' AND requested_at < ($1->>'finished_at')::timestamptz THEN NULL ELSE request_sent_at END\n" \
	"             WHERE id = 1"

/* api/host.rs : report */
#define SQL_HOST_REPORT_TOUCH \
	"UPDATE host_state SET updated_at = now() WHERE id = 1"

/* api/host.rs : report */
#define SQL_HOST_REPORT_EXPIRE \
	"UPDATE host_state SET request = NULL, request_sent_at = NULL WHERE id = 1 AND request IS NOT NULL AND requested_at < now() - interval '30 minutes'"

/* api/host.rs : report */
#define SQL_HOST_REPORT_PENDING \
	"UPDATE host_state SET request_sent_at = now() WHERE id = 1 AND request IS NOT NULL AND request_sent_at IS NULL RETURNING request"

/* api/host.rs : get */
#define SQL_HOST_LAST \
	"SELECT row_to_json(m) FROM (SELECT at, cpu_pct, load_1, temp_c, mem_used_pct, swap_used_pct, disk_used_pct, net_rx_bps, net_tx_bps, throttled, data FROM host_metrics ORDER BY at DESC LIMIT 1) m"

/* api/host.rs : get */
#define SQL_HOST_STATE \
	"SELECT row_to_json(h) FROM (SELECT updated_at, inventory, updates, request, requested_by, requested_at, request_sent_at, last_action FROM host_state WHERE id = 1) h"

/* api/host.rs : get */
#define SQL_HOST_AVERAGES \
	"SELECT avg(cpu_pct), max(temp_c), avg(mem_used_pct), max(swap_used_pct), percentile_cont(0.95) WITHIN GROUP (ORDER BY cpu_pct)\n" \
	"           FROM host_metrics WHERE at > now() - interval '24 hours'"

/* api/host.rs : get */
#define SQL_HOST_DB \
	"SELECT json_build_object('size_bytes', pg_database_size(current_database()),\n" \
	"            'tables', (SELECT json_agg(json_build_object('table', relname, 'bytes', pg_total_relation_size(oid), 'rows', reltuples::bigint) ORDER BY pg_total_relation_size(oid) DESC)\n" \
	"                       FROM pg_class WHERE relkind = 'r' AND relnamespace = 'public'::regnamespace))"

/* api/host.rs : history */
#define SQL_HOST_HISTORY \
	"SELECT COALESCE(json_agg(t ORDER BY t.at), '[]'::json) FROM (\n" \
	"           SELECT to_timestamp(floor(extract(epoch FROM at) / $2) * $2) AS at,\n" \
	"                  avg(cpu_pct) AS cpu_pct, max(temp_c) AS temp_c, avg(mem_used_pct) AS mem_used_pct, avg(swap_used_pct) AS swap_used_pct,\n" \
	"                  avg(disk_used_pct) AS disk_used_pct, avg(net_rx_bps) AS net_rx_bps, avg(net_tx_bps) AS net_tx_bps, avg(load_1) AS load_1\n" \
	"             FROM host_metrics WHERE at > now() - make_interval(secs => $1) GROUP BY 1) t"

/* api/host.rs : request */
#define SQL_HOST_REQUEST \
	"UPDATE host_state SET request = $1, requested_by = $2, requested_at = now(), request_sent_at = NULL WHERE id = 1"

/* api/host.rs : cancel_request */
#define SQL_HOST_CANCEL \
	"UPDATE host_state SET request = NULL, request_sent_at = NULL WHERE id = 1"

/* api/resources.rs : observation */
#define SQL_RES_OBSERVATION \
	"SELECT jsonb_build_object('at',at,'capacity',data->'capacity','services',data->'containers','fresh',at<=now() AND at>now()-interval '120 seconds') FROM host_metrics ORDER BY at DESC LIMIT 1"

/* api/resources.rs : get */
#define SQL_RES_POLICY \
	"SELECT to_jsonb(r) FROM resource_policy r WHERE id=1"

/* api/resources.rs : get */
#define SQL_RES_LAST_APPLICATION \
	"SELECT jsonb_build_object('request_id',request_id,'revision',revision,'outcome',outcome) FROM resource_applications ORDER BY created_at DESC LIMIT 1"

/* api/resources.rs : save */
#define SQL_RES_LOCK \
	"SELECT id FROM resource_policy WHERE id=1 FOR UPDATE"

/* api/resources.rs : save */
#define SQL_RES_BUSY \
	"SELECT EXISTS(SELECT 1 FROM resource_applications WHERE outcome IN ('pending','uncertain'))"

/* api/resources.rs : save */
#define SQL_RES_SAVE \
	"UPDATE resource_policy SET desired=$1,revision=revision+1,updated_by=NULLIF($2,0),updated_at=now() WHERE id=1 AND revision=$3 RETURNING revision"

/* api/resources.rs : save */
#define SQL_RES_LOG_DESIRED \
	"INSERT INTO moderation_log(actor,action,target,details) VALUES(NULLIF($1,0),'resources.desired','ginan',$2)"

/* api/resources.rs : apply */
#define SQL_RES_DESIRED \
	"SELECT desired FROM resource_policy WHERE id=1 AND revision=$1 FOR UPDATE"

/* api/resources.rs : apply */
#define SQL_RES_INSERT \
	"INSERT INTO resource_applications(request_id,revision,actor,outcome) VALUES($1,$2,$3,'pending') ON CONFLICT DO NOTHING"

/* api/resources.rs : apply */
#define SQL_RES_LOG_APPLY \
	"INSERT INTO moderation_log(actor,action,target,details) VALUES(NULLIF($1,0),'resources.apply_requested','ginan',$2)"

/* api/resources.rs : apply */
#define SQL_RES_OUTCOME \
	"UPDATE resource_applications SET outcome=$2,finished_at=clock_timestamp() WHERE request_id=$1"

/* api/resources.rs : apply */
#define SQL_RES_LOG_RESULT \
	"INSERT INTO moderation_log(actor,action,target,details) VALUES(NULLIF($1,0),'resources.apply_result','ginan',$2)"

/* api/resources.rs : reconcile */
#define SQL_RES_RECONCILE_OUTCOME \
	"SELECT outcome FROM resource_applications WHERE request_id=$1 AND revision=$2 FOR UPDATE"

/* api/resources.rs : reconcile */
#define SQL_RES_RECONCILED \
	"UPDATE resource_applications SET outcome='applied',finished_at=clock_timestamp() WHERE request_id=$1"

/* api/resources.rs : reconcile */
#define SQL_RES_LOG_RECONCILED \
	"INSERT INTO moderation_log(actor,action,target,details) VALUES(NULLIF($1,0),'resources.reconciled','ginan',$2)"

/* api/storage.rs : action */
#define SQL_STO_INSERT \
	"INSERT INTO storage_applications(plan_token,actor) VALUES($1,$2) ON CONFLICT DO NOTHING"

/* api/storage.rs : action */
#define SQL_STO_LOG \
	"INSERT INTO moderation_log(actor,action,target,details) VALUES(NULLIF($1,0),'storage.requested','local',$2)"

/* api/failover.rs : action */
#define SQL_FO_INSERT \
	"INSERT INTO failover_requests(request_id,command,generation,actor,outcome) VALUES($1,$2,$3,$4,'pending') ON CONFLICT DO NOTHING"

/* api/failover.rs : action */
#define SQL_FO_LOG_REQUESTED \
	"INSERT INTO moderation_log(actor,action,target,details) VALUES(NULLIF($1,0),'failover_requested',$2,jsonb_build_object('command',$3::text,'generation',$4::bigint))"

/* api/failover.rs : action */
#define SQL_FO_OUTCOME \
	"UPDATE failover_requests SET outcome=$2,finished_at=clock_timestamp() WHERE request_id=$1"

/* api/failover.rs : action */
#define SQL_FO_LOG_RESULT \
	"INSERT INTO moderation_log(actor,action,target,details) VALUES(NULLIF($1,0),'failover_result',$2,jsonb_build_object('outcome',$3::text))"

/* api/engine.rs : ppp_status */
#define SQL_ENG_PPP_BASES \
	"SELECT COALESCE(json_agg(row_to_json(r) ORDER BY r.mountpoint), '[]'::json) FROM (\n" \
	"            SELECT b.mountpoint, b.identifier, b.origin, b.state, b.ref_source, b.ref_x IS NOT NULL AS has_reference,\n" \
	"                   s.status, s.detail, s.updated_at, s.since, s.at, s.x, s.y, s.z, s.lat, s.lon, s.h,\n" \
	"    s.sigma_e, s.sigma_n, s.sigma_u, s.de, s.dn, s.du, s.n_sat, s.n_obs, s.n_rejected, s.fixed, s.ratio, s.rms_code, s.rms_phase,\n" \
	"    s.ztd_wet, s.epochs, s.mean_x, s.mean_y, s.mean_z, s.mean_n, s.ssr_mountpoint, s.ssr_age_s, s.feed, s.ar\n" \
	"              FROM bases b LEFT JOIN base_ppp_state s ON s.mountpoint = b.mountpoint\n" \
	"             WHERE b.ppp_enabled) r"

/* api/engine.rs : ppp_status */
#define SQL_ENG_SSR_STATE \
	"SELECT COALESCE((SELECT row_to_json(s) FROM ssr_state s WHERE id = 1), 'null'::json)"

/* api/engine.rs : ppp_base */
#define SQL_ENG_PPP_BASE \
	"SELECT row_to_json(r) FROM (\n" \
	"            SELECT b.mountpoint, b.ppp_enabled, b.ref_source, b.ref_x, b.ref_y, b.ref_z, s.status, s.detail, s.updated_at, s.since, s.at, s.x, s.y, s.z, s.lat, s.lon, s.h,\n" \
	"    s.sigma_e, s.sigma_n, s.sigma_u, s.de, s.dn, s.du, s.n_sat, s.n_obs, s.n_rejected, s.fixed, s.ratio, s.rms_code, s.rms_phase,\n" \
	"    s.ztd_wet, s.epochs, s.mean_x, s.mean_y, s.mean_z, s.mean_n, s.ssr_mountpoint, s.ssr_age_s, s.feed, s.ar\n" \
	"              FROM bases b LEFT JOIN base_ppp_state s ON s.mountpoint = b.mountpoint WHERE b.mountpoint = $1) r"

/* api/engine.rs : ppp_history */
#define SQL_ENG_PPP_HISTORY \
	"SELECT COALESCE(json_agg(row_to_json(r) ORDER BY r.at), '[]'::json) FROM (\n" \
	"            SELECT at, de, dn, du, sigma_e, sigma_n, sigma_u, n_sat, fixed, ratio, ztd_wet, x, y, z\n" \
	"              FROM base_ppp WHERE mountpoint = $1 AND at > now() - make_interval(secs => $2)) r"

/* api/engine.rs : ppp_update_settings */
#define SQL_ENG_PPP_SET_MOUNTPOINT \
	"UPDATE ssr_config SET ppp_mountpoint = NULLIF($1, ''), updated_at = now() WHERE id = 1"

/* api/engine.rs : ppp_update_settings */
#define SQL_ENG_PPP_SET_INTERVAL \
	"UPDATE ssr_config SET ppp_interval_s = $1, updated_at = now() WHERE id = 1"

/* api/engine.rs : ppp_update_settings */
#define SQL_ENG_PPP_SET_LOG_INTERVAL \
	"UPDATE ssr_config SET ppp_log_interval_s = $1, updated_at = now() WHERE id = 1"

/* api/engine.rs : ppp_update_settings */
#define SQL_ENG_PPP_SET_OFFSET_WARN \
	"UPDATE ssr_config SET ppp_offset_warn_m = $1, updated_at = now() WHERE id = 1"

/* api/engine.rs : ppp_update_settings */
#define SQL_ENG_PPP_SET_AR \
	"UPDATE ssr_config SET ppp_ar = $1, updated_at = now() WHERE id = 1"

/* api/engine.rs : ppp_update_settings */
#define SQL_ENG_PPP_SET_ATMO \
	"UPDATE ssr_config SET atmo_enabled = $1, updated_at = now() WHERE id = 1"

/* api/engine.rs : ppp_update_settings */
#define SQL_ENG_PPP_SET_IONO \
	"UPDATE ssr_config SET ppp_iono_constraint = $1, updated_at = now() WHERE id = 1"

/* api/engine.rs : ppp_update_settings */
#define SQL_ENG_PPP_SET_RTK_MAX_KM \
	"UPDATE ssr_config SET rtk_max_km = $1, updated_at = now() WHERE id = 1"

/* api/engine.rs : ppp_update_settings */
#define SQL_ENG_PPP_SET_RTK_NEIGHBOURS \
	"UPDATE ssr_config SET rtk_neighbours = $1, updated_at = now() WHERE id = 1"

/* api/engine.rs : ssr_status */
#define SQL_ENG_SSR_STATES \
	"SELECT source_id, row_to_json(s) FROM ssr_source_state s"

/* api/engine.rs : ssr_status */
#define SQL_ENG_SSR_NOTES \
	"SELECT id, notes FROM ssr_sources"

/* api/engine.rs : ssr_status */
#define SQL_ENG_SSR_STATE2 \
	"SELECT COALESCE((SELECT row_to_json(s) FROM ssr_state s WHERE id = 1), 'null'::json)"

/* api/engine.rs : ssr_status */
#define SQL_ENG_SSR_CONSUMERS \
	"SELECT json_build_object(\n" \
	"            'sessions', (SELECT count(*) FROM sessions WHERE ended_at IS NULL AND kind = 'client' AND mountpoint = $1),\n" \
	"            'ppp_bases', (SELECT count(*) FROM bases WHERE ppp_enabled))"

/* api/engine.rs : ssr_status */
#define SQL_ENG_GINAN_STATE \
	"SELECT COALESCE((SELECT row_to_json(g) FROM ginan_state g WHERE id = 1), 'null'::json)"

/* api/engine.rs : ssr_update_config */
#define SQL_ENG_SSR_BASE_TAKEN \
	"SELECT EXISTS (SELECT 1 FROM bases WHERE mountpoint = $1 AND state <> 'archived')"

/* api/engine.rs : ssr_update_config */
#define SQL_ENG_SSR_SET_ORBIT \
	"UPDATE ssr_config SET ginan_orbit_mountpoint = $1, updated_at = now() WHERE id = 1"

/* api/engine.rs : ssr_create_source */
#define SQL_ENG_SSR_SOURCE_INSERT \
	"INSERT INTO ssr_sources (name, kind, host, port, mountpoint, auth_env, weight, enabled, notes, username, password, failover_group, priority, tls)\n" \
	"         VALUES ($1, $2, $3, $4, $5, NULLIF($6, ''), $7, $8, $9, NULLIF($10, ''), NULLIF($11, ''), NULLIF($12, ''), $13, $14) RETURNING id"

/* api/engine.rs : ssr_update_source */
#define SQL_ENG_SSR_SOURCE_CUR \
	"SELECT username, auth_env, host, enabled FROM ssr_sources WHERE id = $1"

/* api/engine.rs : ssr_update_source */
#define SQL_ENG_SSR_SOURCE_NAME \
	"SELECT name FROM ssr_sources WHERE id = $1"

/* api/engine.rs : ssr_update_source */
#define SQL_ENG_SSR_SOURCE_GET \
	"SELECT id, name, kind, host, port, mountpoint, auth_env, username, password, weight, enabled, failover_group, priority, tls FROM ssr_sources WHERE id = $1"

/* api/engine.rs : ssr_delete_source */
#define SQL_ENG_SSR_SOURCE_DELETE \
	"DELETE FROM ssr_sources WHERE id = $1"

/* api/engine.rs : watch_get */
#define SQL_ENG_WATCH_COUNTS \
	"SELECT COALESCE(json_object_agg(verdict, n), '{}'::json) FROM (SELECT verdict, count(*) AS n FROM base_watch w JOIN bases b USING (mountpoint) WHERE b.state <> 'archived' GROUP BY verdict) t"

/* api/engine.rs : watch_bases */
#define SQL_ENG_WATCH_BASES \
	"SELECT COALESCE(json_agg(t), '[]'::json) FROM (\n" \
	"           SELECT w.mountpoint, w.verdict, w.confidence, w.summary, w.evidence, w.since, w.updated_at, w.last_action, w.action_at, w.prior_state,\n" \
	"                  b.state, b.origin, b.identifier, b.owner_id, b.health_score, b.last_seen_at,\n" \
	"                  (SELECT username FROM users WHERE id = b.owner_id) AS owner\n" \
	"             FROM base_watch w JOIN bases b USING (mountpoint)\n" \
	"            WHERE b.state <> 'archived' AND ($1::text IS NULL OR w.verdict = $1) AND ($3::bigint IS NULL OR b.owner_id = $3)\n" \
	"            ORDER BY CASE w.verdict WHEN 'moved' THEN 0 WHEN 'silent' THEN 1 WHEN 'equipment' THEN 2 WHEN 'network' THEN 3 WHEN 'unknown' THEN 4 ELSE 5 END,\n" \
	"                     w.confidence DESC, w.mountpoint LIMIT $2) t"

/* api/engine.rs : network */
#define SQL_ENG_NETWORK \
	"SELECT json_build_object(\n" \
	"           'stations', COALESCE((SELECT json_agg(t ORDER BY CASE t.verdict WHEN 'moved' THEN 0 WHEN 'ambiguous' THEN 1 ELSE 2 END, t.mountpoint)\n" \
	"              FROM (SELECT n.*, b.state, b.identifier, b.ref_source FROM base_network n JOIN bases b USING (mountpoint)) t), '[]'::json),\n" \
	"           'links', COALESCE((SELECT json_agg(l ORDER BY l.mountpoint, l.is_primary DESC, l.baseline_km) FROM base_rtk_links l), '[]'::json),\n" \
	"           'window_min', $1)"

/* api/engine.rs : network_adopt */
#define SQL_ENG_NETWORK_ADOPT \
	"UPDATE bases b SET ref_x = n.x, ref_y = n.y, ref_z = n.z, ref_source = 'réseau', updated_at = now()\n" \
	"           FROM base_network n\n" \
	"          WHERE n.mountpoint = b.mountpoint AND n.identifiable AND n.updated_at > now() - interval '10 minutes'\n" \
	"            AND ($1::text[] IS NULL OR b.mountpoint = ANY($1))\n" \
	"          RETURNING b.mountpoint, n.de, n.dn, n.du, n.x, n.y, n.z"

/* api/engine.rs : network_adopt */
#define SQL_ENG_NETWORK_RESET \
	"UPDATE base_network SET de = 0, dn = 0, du = 0, verdict = 'stable' WHERE mountpoint = ANY($1)"

/* ppp.rs : settings */
#define SQL_ENG_PPP_SETTINGS \
	"SELECT enabled, output_mountpoint, ppp_mountpoint, ppp_interval_s, ppp_log_interval_s, ppp_offset_warn_m, ppp_ar,\n" \
	"                atmo_enabled, ppp_iono_constraint, rtk_max_km, rtk_neighbours\n" \
	"           FROM ssr_config WHERE id = 1"

/* ppp.rs : adopt_reference */
#define SQL_ENG_PPP_MEAN \
	"SELECT mean_x, mean_y, mean_z, mean_n FROM base_ppp_state WHERE mountpoint = $1"

/* ppp.rs : adopt_reference */
#define SQL_ENG_PPP_ADOPT \
	"UPDATE bases SET ref_x = $2, ref_y = $3, ref_z = $4, ref_source = 'ppp', updated_at = now() WHERE mountpoint = $1"

/* ppp.rs : adopt_reference */
#define SQL_ENG_PPP_POSITION \
	"INSERT INTO base_positions (mountpoint, source, x, y, z) VALUES ($1, 'ppp', $2, $3, $4)"

/* ssr.rs : config */
#define SQL_ENG_SSR_CONFIG \
	"SELECT enabled, output_mountpoint, output_password, update_interval_s, max_clock_dev_m, max_orbit_dev_m,\n" \
	"                min_providers, phase_bias_from, provider_id, solution_id, ppp_mountpoint, ppp_interval_s,\n" \
	"                ppp_log_interval_s, ppp_offset_warn_m, ppp_ar, atmo_enabled, ppp_iono_constraint,\n" \
	"                eph_enabled, eph_mountpoint, ginan_enabled, ginan_mountpoint, ginan_orbit_mountpoint\n" \
	"           FROM ssr_config WHERE id = 1"

/* ssr.rs : sources */
#define SQL_ENG_SSR_SOURCES \
	"SELECT id, name, kind, host, port, mountpoint, auth_env, username, password, weight, enabled, failover_group, priority, tls FROM ssr_sources ORDER BY id"

/* ssr.rs : daily_comparison */
#define SQL_ENG_SSR_DAILY \
	"SELECT source_id, json_build_object('day', day, 'samples', samples, 'ok_samples', ok_samples,\n" \
	"                'rms_mean', ARRAY(SELECT x / greatest(samples, 1) FROM unnest(rms_sum) AS x), 'rms_max', rms_max)\n" \
	"           FROM ssr_source_daily\n" \
	"          WHERE day > (now() AT TIME ZONE 'UTC')::date - $1\n" \
	"          ORDER BY source_id, day DESC"

/* ginan.rs : settings */
#define SQL_ENG_GINAN_SETTINGS \
	"SELECT ginan_enabled, ginan_mountpoint, ginan_password, ginan_orbit_mountpoint, enabled,\n" \
	"                output_mountpoint, eph_enabled, eph_mountpoint, provider_id, solution_id\n" \
	"           FROM ssr_config WHERE id = 1"

/* watch.rs : config */
#define SQL_ENG_WATCH_CONFIG \
	"SELECT enabled, move_warn_m, move_crit_m, sustain_min, auto_degrade, auto_quarantine, auto_restore, notify_owner, auto_correct, correct_after_h FROM watch_config WHERE id = 1"

/* api/survey.rs : create */
#define SQL_SURVEY_BASE \
	"SELECT base_antenna(mountpoint, receiver), arp_height_m FROM bases WHERE mountpoint = $1 AND state <> 'archived'"

/* api/survey.rs : create */
#define SQL_SURVEY_BUSY \
	"SELECT EXISTS (SELECT 1 FROM abs_surveys WHERE mountpoint = $1 AND status IN ('recording', 'waiting_products', 'computing'))"

/* api/survey.rs : create */
#define SQL_SURVEY_INSERT \
	"INSERT INTO abs_surveys (mountpoint, created_by, ends_at, antenna, arp_height_m)\n" \
	"         VALUES ($1, $2, now() + make_interval(secs => $3), $4, $5) RETURNING id"

/* api/survey.rs : list */
#define SQL_SURVEY_OWNER \
	"SELECT owner_id FROM bases WHERE mountpoint = $1"

/* api/survey.rs : list */
#define SQL_SURVEY_LIST \
	"SELECT COALESCE(json_agg(t ORDER BY t.id DESC), '[]'::json) FROM (SELECT id, mountpoint, created_by, created_at, starts_at, ends_at, status, detail, bytes, epochs,\n" \
	"    antenna, arp_height_m, products, product_files, next_try_at, result, computed_at, updated_at FROM abs_surveys WHERE mountpoint = $1) t"

/* api/survey.rs : list */
#define SQL_SURVEY_FRAME \
	"SELECT ref_frame FROM bases WHERE mountpoint = $1"

/* api/survey.rs : cancel */
#define SQL_SURVEY_CANCEL \
	"UPDATE abs_surveys SET status = 'cancelled', next_try_at = NULL, detail = $2, updated_at = now()\n" \
	"          WHERE id = $1 AND status IN ('recording', 'waiting_products', 'computing', 'done')"

/* api/survey.rs : adopt */
#define SQL_SURVEY_ROW \
	"SELECT mountpoint, result, status FROM abs_surveys WHERE id = $1"

/* api/survey.rs : adopt */
#define SQL_SURVEY_ADOPT_FRAME \
	"SELECT ref_frame FROM bases WHERE mountpoint = $1"

/* api/survey.rs : adopt */
#define SQL_SURVEY_ADOPT \
	"UPDATE bases SET ref_x = $2, ref_y = $3, ref_z = $4, ref_source = $5, ref_point = $6, updated_at = now() WHERE mountpoint = $1"

#endif
