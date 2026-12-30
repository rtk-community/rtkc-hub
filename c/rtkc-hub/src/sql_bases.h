/* Requêtes de api/bases.rs après format! (BASE_COLS et clause « w » remplacées), produites par
 * un script depuis le source Rust : texte identique, caractère pour caractère, à ce que le Rust
 * envoie à PostgreSQL. Ne pas modifier à la main.
 * Propre au hub C : ref_epoch et ref_vx, ref_vy, ref_vz (repere_reference.h). */
#ifndef MH_SQL_BASES_H
#define MH_SQL_BASES_H

/* $9 (propre au hub C) : seules bases à rendre, choisies pour un compte IA (routes_bases.c). */
#define SQL_BASES_LIST \
	"SELECT json_build_object('total', (SELECT count(*) FROM bases b WHERE ($1::text IS NULL OR b.origin = $1) AND ($2::text IS NULL OR b.state = $2)\n" \
	"             AND ($3::text IS NULL OR b.mountpoint ILIKE '%' || $3 || '%' OR b.identifier ILIKE '%' || $3 || '%')\n" \
	"             AND ($9::text[] IS NULL OR b.mountpoint = ANY($9))\n" \
	"             AND ($4::bool IS NULL OR b.qc_enabled = $4) AND ($5::text IS NULL OR b.bench = $5)\n" \
	"             AND ($6::bigint IS NULL OR b.owner_id = $6)),\n" \
	"                                  'items', COALESCE((SELECT json_agg(t) FROM (SELECT b.mountpoint, b.origin, b.state, b.owner_id, b.identifier, b.country, b.network, b.lat, b.lon,\n" \
	"    b.ref_x, b.ref_y, b.ref_z, b.ref_source, b.ref_frame, b.ref_point, b.antenna_real, b.arp_height_m, b.ref_epoch, b.ref_vx, b.ref_vy, b.ref_vz, b.remote_host, b.remote_port, b.bench, b.qc_enabled, b.health_score,\n" \
	"    b.health_detail, b.last_qc_at, b.receiver, b.last_seen_at, b.created_at, b.updated_at, b.str_line, b.vpn_required,\n" \
	"    b.vbs_excluded, b.ppp_enabled, b.rtk_enabled, b.rtk_reference, b.ginan_enabled, b.ginan_id, b.decipede_id, b.decipede,\n" \
	"    (SELECT row_to_json(d) FROM (SELECT served_at, reference_generation, base_mode FROM decipede_served ds\n" \
	"        WHERE ds.mountpoint = b.mountpoint ORDER BY served_at DESC LIMIT 1) d) AS decipede_served,\n" \
	"    (SELECT address FROM vpn_peers v WHERE v.mountpoint = b.mountpoint) AS vpn_address,\n" \
	"                                       (SELECT count(*) FROM sessions s WHERE s.ended_at IS NULL AND s.kind = 'client'\n" \
	"                                          AND (s.mountpoint = b.mountpoint OR s.virtual_mountpoint = b.mountpoint)) AS clients_now\n" \
	"                                     FROM bases b WHERE ($1::text IS NULL OR b.origin = $1) AND ($2::text IS NULL OR b.state = $2)\n" \
	"             AND ($3::text IS NULL OR b.mountpoint ILIKE '%' || $3 || '%' OR b.identifier ILIKE '%' || $3 || '%')\n" \
	"             AND ($9::text[] IS NULL OR b.mountpoint = ANY($9))\n" \
	"             AND ($4::bool IS NULL OR b.qc_enabled = $4) AND ($5::text IS NULL OR b.bench = $5)\n" \
	"             AND ($6::bigint IS NULL OR b.owner_id = $6)\n" \
	"                                     ORDER BY b.qc_enabled DESC, b.mountpoint LIMIT $7 OFFSET $8) t), '[]'::json))"

#define SQL_BASES_LOAD \
	"SELECT row_to_json(t) FROM (SELECT b.mountpoint, b.origin, b.state, b.owner_id, b.identifier, b.country, b.network, b.lat, b.lon,\n" \
	"    b.ref_x, b.ref_y, b.ref_z, b.ref_source, b.ref_frame, b.ref_point, b.antenna_real, b.arp_height_m, b.ref_epoch, b.ref_vx, b.ref_vy, b.ref_vz, b.remote_host, b.remote_port, b.bench, b.qc_enabled, b.health_score,\n" \
	"    b.health_detail, b.last_qc_at, b.receiver, b.last_seen_at, b.created_at, b.updated_at, b.str_line, b.vpn_required,\n" \
	"    b.vbs_excluded, b.ppp_enabled, b.rtk_enabled, b.rtk_reference, b.ginan_enabled, b.ginan_id, b.decipede_id, b.decipede,\n" \
	"    (SELECT row_to_json(d) FROM (SELECT served_at, reference_generation, base_mode FROM decipede_served ds\n" \
	"        WHERE ds.mountpoint = b.mountpoint ORDER BY served_at DESC LIMIT 1) d) AS decipede_served,\n" \
	"    (SELECT address FROM vpn_peers v WHERE v.mountpoint = b.mountpoint) AS vpn_address, b.network AS network_name,\n" \
	"            (SELECT row_to_json(q) FROM (SELECT * FROM stream_qc WHERE mountpoint = b.mountpoint ORDER BY at DESC LIMIT 1) q) AS last_qc,\n" \
	"            (SELECT count(*) FROM sessions s WHERE s.ended_at IS NULL AND s.kind = 'client'\n" \
	"               AND (s.mountpoint = b.mountpoint OR s.virtual_mountpoint = b.mountpoint)) AS clients_now,\n" \
	"            (SELECT count(*) FROM alerts a WHERE a.mountpoint = b.mountpoint AND a.resolved_at IS NULL) AS alerts_open,\n" \
	"            (SELECT row_to_json(w) FROM (SELECT verdict, confidence, summary, since, updated_at, last_action, action_at FROM base_watch WHERE mountpoint = b.mountpoint) w) AS watch,\n" \
	"            (SELECT row_to_json(k) FROM base_rtk_state k WHERE k.mountpoint = b.mountpoint) AS rtk,\n" \
	"            (SELECT COALESCE(json_agg(l ORDER BY l.is_primary DESC, l.baseline_km), '[]'::json) FROM base_rtk_links l WHERE l.mountpoint = b.mountpoint) AS rtk_links,\n" \
	"            (SELECT row_to_json(h) FROM (SELECT updated_at, at, mode, detail, frame, sigma_h, sigma_u, omega_rtk, score, threshold,\n" \
	"                    rtk_reference, de, dn, du, n_fused, n_single, n_inconsistent, n_refused, last_fused_at, inconsistent_since\n" \
	"               FROM base_hybrid_state WHERE mountpoint = b.mountpoint) h) AS hybrid,\n" \
	"            (SELECT row_to_json(n) FROM base_network n WHERE n.mountpoint = b.mountpoint) AS network\n" \
	"           FROM bases b WHERE b.mountpoint = $1) t"

#define SQL_BENCH_GET \
	"SELECT json_build_object('name', n.name, 'description', n.description,\n" \
	"            'comparison', (SELECT value FROM settings WHERE key = 'bench:' || n.name),\n" \
	"            'members', COALESCE((SELECT json_agg(t ORDER BY t.mountpoint) FROM (SELECT b.mountpoint, b.origin, b.state, b.owner_id, b.identifier, b.country, b.network, b.lat, b.lon,\n" \
	"    b.ref_x, b.ref_y, b.ref_z, b.ref_source, b.ref_frame, b.ref_point, b.antenna_real, b.arp_height_m, b.ref_epoch, b.ref_vx, b.ref_vy, b.ref_vz, b.remote_host, b.remote_port, b.bench, b.qc_enabled, b.health_score,\n" \
	"    b.health_detail, b.last_qc_at, b.receiver, b.last_seen_at, b.created_at, b.updated_at, b.str_line, b.vpn_required,\n" \
	"    b.vbs_excluded, b.ppp_enabled, b.rtk_enabled, b.rtk_reference, b.ginan_enabled, b.ginan_id, b.decipede_id, b.decipede,\n" \
	"    (SELECT row_to_json(d) FROM (SELECT served_at, reference_generation, base_mode FROM decipede_served ds\n" \
	"        WHERE ds.mountpoint = b.mountpoint ORDER BY served_at DESC LIMIT 1) d) AS decipede_served,\n" \
	"    (SELECT address FROM vpn_peers v WHERE v.mountpoint = b.mountpoint) AS vpn_address FROM bases b WHERE b.bench = n.name) t), '[]'::json))\n" \
	"         FROM benches n WHERE n.name = $1"

#endif
