/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Requêtes de l'adoption d'une position de référence, PROPRES AU HUB C (migration 0182,
 * docs/hub-c/adoption-ppp.md). Les requêtes reprises du Rust (référence, historique) restent dans
 * sql_rust.h (SQL_ENG_PPP_ADOPT, SQL_ENG_PPP_POSITION), inchangées.
 */
#ifndef MH_SQL_ADOPTION_H
#define MH_SQL_ADOPTION_H

#include "sql_point_reference.h"

/* Clé du réglage « minimum de solutions moyennées » (settings, {"min_n": n}). */
#define MH_ADOPTION_REGLAGE "ppp:adoption_min_n"
/* Minimum du serveur sans réglage, bornes du réglage. */
#define MH_ADOPTION_MIN_N_DEFAUT 720
#define MH_ADOPTION_MIN_N_MIN 1
#define MH_ADOPTION_MIN_N_MAX 100000

#define SQL_ADOPTION_REGLAGE_LIRE "SELECT (value->>'min_n')::bigint FROM settings WHERE key = 'ppp:adoption_min_n'"

#define SQL_ADOPTION_REGLAGE_ECRIRE                                                                \
	"INSERT INTO settings (key, value, updated_at) VALUES ('ppp:adoption_min_n',"               \
	" jsonb_build_object('min_n', $1::bigint), now())"                                          \
	" ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()"

/* Attente bornée du verrou de la ligne de la base : une autre écriture en cours donne 409. */
#define SQL_ADOPTION_DELAI_VERROU "SET LOCAL lock_timeout = '2s'"

/* Référence en vigueur, verrouillée pour la transaction : ref_x/y/z, ref_source, ref_frame,
 * ref_point, antenne annoncée (la génération se relit à part, après le verrou). */
#define SQL_ADOPTION_BASE                                                                          \
	"SELECT b.ref_x, b.ref_y, b.ref_z, b.ref_source, b.ref_frame, b.ref_point,"                 \
	" b.receiver->>'antenna' AS announced_antenna"                                             \
	" FROM bases b WHERE b.mountpoint = $1 FOR UPDATE OF b"

/* Moyenne PPP, instant de la dernière solution, point auquel elle se rapporte et réglages. */
#define SQL_ADOPTION_MOYENNE                                                                       \
	"SELECT mean_x, mean_y, mean_z, mean_n, at, feed->>'point', " SQL_MOYENNE_REGLAGES            \
	", COALESCE(fixed AND status <> 'down' AND at > now() - interval '10 minutes' "            \
	"AND at <= now(), false) FROM base_ppp_state WHERE mountpoint = $1"

#define SQL_ADOPTION_GENERATION                                                                    \
	"SELECT COALESCE((SELECT reference_generation FROM station_state WHERE mountpoint = $1), 0)"

/* Relais du hub qui diffusent la référence de la base (règle position_from_reference). */
#define SQL_ADOPTION_RELAIS                                                                        \
	"SELECT target_mount FROM transform_rules WHERE enabled AND source_mount = $1"              \
	" AND rules @> '{\"position_from_reference\": true}'::jsonb ORDER BY target_mount"

#define SQL_ADOPTION_REMPLACER                                                                     \
	"UPDATE base_reference_adoptions SET etat = 'remplacee',"                                   \
	" detail = 'remplacée par une nouvelle adoption', controle_a = now()"                       \
	" WHERE mountpoint = $1 AND etat <> 'remplacee'"

#define SQL_ADOPTION_INSERER                                                                       \
	"INSERT INTO base_reference_adoptions (mountpoint, request_id, source, x, y, z, old_x, old_y," \
	" old_z, old_source, frame, point, epoch, n, min_n, generation, actor, etat, relais)"       \
	" VALUES ($1, $2, 'ppp', $3, $4, $5, $6, $7, $8, $9, $10, $11, $12::timestamptz,"           \
	" $13, $14, $15, NULLIF($16, 0), $17, $18::jsonb) RETURNING id"

#define SQL_ADOPTION_SOURCETABLE "UPDATE base_reference_adoptions SET sourcetable = $2 WHERE id = $1"

/* Adoption en JSON (texte) : par numéro, par clé, dernières d'une base. */
#define SQL_ADOPTION_JSON_COLONNES                                                                 \
	"json_build_object('id', a.id, 'mountpoint', a.mountpoint, 'request_id', a.request_id,"     \
	" 'source', a.source, 'ecef', json_build_array(a.x, a.y, a.z),"                              \
	" 'ancienne', json_build_object('ecef', CASE WHEN a.old_x IS NULL OR a.old_y IS NULL"        \
	" OR a.old_z IS NULL THEN NULL ELSE json_build_array(a.old_x, a.old_y, a.old_z) END,"        \
	" 'source', a.old_source), 'repere', a.frame, 'point', a.point, 'epoque', a.epoch,"          \
	" 'n', a.n, 'min_n', a.min_n, 'generation', a.generation,"                                  \
	" 'auteur', CASE WHEN a.actor IS NULL THEN NULL ELSE json_build_object('id', a.actor,"      \
	" 'nom', u.username) END, 'etat', a.etat, 'relais', a.relais, 'detail', a.detail,"           \
	" 'sourcetable', a.sourcetable, 'enregistree_a', a.created_at, 'controle_a', a.controle_a,"  \
	" 'verifiee_a', a.verifiee_a)"

#define SQL_ADOPTION_PAR_ID                                                                        \
	"SELECT " SQL_ADOPTION_JSON_COLONNES "::text FROM base_reference_adoptions a"               \
	" LEFT JOIN users u ON u.id = a.actor WHERE a.id = $1"

#define SQL_ADOPTION_PAR_CLE                                                                       \
	"SELECT a.id FROM base_reference_adoptions a WHERE a.mountpoint = $1 AND a.request_id = $2"

#define SQL_ADOPTION_LISTE                                                                         \
	"SELECT COALESCE(json_agg(x.j ORDER BY x.id DESC), '[]'::json)::text FROM (SELECT a.id, "   \
	SQL_ADOPTION_JSON_COLONNES " AS j FROM base_reference_adoptions a"                          \
	" LEFT JOIN users u ON u.id = a.actor WHERE a.mountpoint = $1 ORDER BY a.id DESC LIMIT 20) x"

/* ---- contrôle de la diffusion (mh-poller, adoption_diffusion.c) ---- */

/* Adoptions en attente : numéro, base, valeur adoptée, référence en vigueur, âge (s), dernière
 * cause notée, puis point de la référence (sql_point_reference.h). */
#define SQL_ADOPTION_EN_ATTENTE                                                                    \
	"SELECT a.id, a.mountpoint, a.x, a.y, a.z, b.ref_x, b.ref_y, b.ref_z,"                       \
	" extract(epoch FROM now() - a.created_at)::float8, COALESCE(a.detail, ''),"                \
	" " SQL_POINT_COLONNES                                                                       \
	" FROM base_reference_adoptions a JOIN bases b ON b.mountpoint = a.mountpoint"              \
	" WHERE a.etat = 'diffusion_en_attente' ORDER BY a.id LIMIT 20"

#define SQL_ADOPTION_NOTER                                                                         \
	"UPDATE base_reference_adoptions SET etat = $2, relais = $3::jsonb, detail = NULLIF($4, ''),"  \
	" controle_a = now(), verifiee_a = CASE WHEN $2 = 'diffusee_verifiee' THEN now() ELSE NULL END" \
	" WHERE id = $1 AND etat = 'diffusion_en_attente'"

#endif
