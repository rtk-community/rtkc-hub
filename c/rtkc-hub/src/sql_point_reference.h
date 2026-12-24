/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Requêtes PROPRES AU HUB C qui lisent la référence d'une base avec son point (ref_point), l'antenne
 * annoncée et la hauteur de l'ARP (point_reference.h). Les requêtes du Rust qu'elles remplacent
 * restent dans sql_rust.h, inchangées ; les trois colonnes ajoutées sont toujours les dernières.
 */
#ifndef MH_SQL_POINT_REFERENCE_H
#define MH_SQL_POINT_REFERENCE_H

#define SQL_POINT_COLONNES "b.ref_point, b.receiver->>'antenna' AS announced_antenna, b.arp_height_m"

/* Relais (SQL_TRANSFORM_REFERENCE) : 0 à 3 position et repère, 4 à 6 le point. */
#define SQL_TRANSFORM_REFERENCE_POINT                                                              \
	"SELECT b.ref_x, b.ref_y, b.ref_z, b.ref_frame, " SQL_POINT_COLONNES                         \
	" FROM bases b WHERE b.mountpoint = $1"

/* RINEX (SQL_RJ_PRODUCE) : 0 à 6 comme elle, 7 à 9 le point. */
#define SQL_RJ_PRODUCE_POINT                                                                       \
	"SELECT b.ref_x, b.ref_y, b.ref_z, b.ref_source, COALESCE(s.reference_generation, 0) AS gen," \
	" m.doc AS meta, base_antenna(b.mountpoint, b.receiver) AS antenna, " SQL_POINT_COLONNES     \
	" FROM bases b LEFT JOIN station_state s ON s.mountpoint = b.mountpoint"                     \
	" LEFT JOIN station_metadata m ON m.mountpoint = b.mountpoint"                               \
	" WHERE b.mountpoint = $1"

/* PPK (SQL_PPK_BASE_REF) : 0 à 7 comme elle, 8 à 10 le point. */
#define SQL_PPK_BASE_REF_POINT                                                                     \
	"SELECT b.ref_x, b.ref_y, b.ref_z, b.ref_source, b.ref_frame, b.receiver,"                   \
	" COALESCE(s.reference_generation, 0) AS gen,"                                               \
	" base_antenna(b.mountpoint, b.receiver) AS antenna, " SQL_POINT_COLONNES                    \
	" FROM bases b LEFT JOIN station_state s ON s.mountpoint = b.mountpoint"                     \
	" WHERE b.mountpoint = $1"

/* Correction automatique (watch_db.c), $2 = source de la correction : une ligne si la position
 * proposée n'est pas sûrement au point de la référence (écart de toute la hauteur d'antenne). La
 * moyenne PPP dit son point ; RTK et réseau ne le disent pas : refusés pour un repère au sol. */
#define SQL_WATCH_AUTRE_POINT                                                                      \
	"SELECT 1 FROM bases b LEFT JOIN base_ppp_state s ON s.mountpoint = b.mountpoint"             \
	" WHERE b.mountpoint = $1 AND (COALESCE(b.ref_point, '') = 'marker') IS DISTINCT FROM"       \
	" ($2::text NOT IN ('rtk', 'réseau') AND COALESCE(s.feed->>'point', '') LIKE 'solutions exprimées au repère au sol de la référence%')"

#endif
