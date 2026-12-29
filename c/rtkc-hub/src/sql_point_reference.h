/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Requêtes PROPRES AU HUB C qui lisent la référence d'une base avec son point (ref_point), l'antenne
 * annoncée et la hauteur de l'ARP (point_reference.h). Les requêtes du Rust qu'elles remplacent
 * restent dans sql_rust.h, inchangées ; les quatre colonnes relatives au point se
 * lisent par mh_position_antenne_lue.
 */
#ifndef MH_SQL_POINT_REFERENCE_H
#define MH_SQL_POINT_REFERENCE_H

#include <stdlib.h>
#include <jansson.h>
#include "chrono.h"

#include "db.h"
#include "point_reference.h"

/* Point, antenne annoncée, hauteur de l'ARP au hub, hauteur déclarée par la Station. */
#define SQL_POINT_COLONNES                                                                         \
	"b.ref_point, b.receiver->>'antenna' AS announced_antenna, b.arp_height_m,"                 \
	" (SELECT CASE WHEN jsonb_typeof(pm.doc->'antenna'->'arp_height_m') = 'number'"             \
	" THEN (pm.doc->'antenna'->>'arp_height_m')::float8 END"                                    \
	" FROM station_metadata pm WHERE pm.mountpoint = b.mountpoint) AS station_arp_height_m"

/* mh_position_antenne_de sur la ligne `i`, SQL_POINT_COLONNES à partir de la colonne `col`. */
NODISCARD static inline bool mh_position_antenne_lue(const PGresult *r, int i, int col, const double ref[3],
						     mh_position_antenne *out, char *err, size_t el)
{
	const char *t[4];
	for (int k = 0; k < 4; k++)
		t[k] = PQgetisnull(r, i, col + k) ? nullptr : PQgetvalue(r, i, col + k);
	mh_hauteur_arp h = {.a_hub = t[2] != nullptr, .a_station = t[3] != nullptr,
			    .hub_m = t[2] ? strtod(t[2], nullptr) : 0.0, .station_m = t[3] ? strtod(t[3], nullptr) : 0.0};
	return mh_position_antenne_de(ref, t[0], t[1], h, out, err, el);
}

/* Relais (SQL_TRANSFORM_REFERENCE) : 0 à 3 position et repère, 4 à 7 le point. */
#define SQL_TRANSFORM_REFERENCE_POINT                                                              \
	"SELECT b.ref_x, b.ref_y, b.ref_z, b.ref_frame, " SQL_POINT_COLONNES                         \
	" FROM bases b WHERE b.mountpoint = $1"

/* Même instantané que les coordonnées. L'historique date les changements
 * sans garantir que les coordonnées antérieures sont disponibles. */
#define SQL_DERNIERE_REFERENCE                                                                    \
	", (SELECT max(g.started_at) FROM station_generations g WHERE g.mountpoint = b.mountpoint" \
	" AND g.kind = 'reference') AS derniere_reference"

NODISCARD static inline bool mh_reference_periode(const PGresult *r, int col, int64_t debut, int32_t ns, json_t *ref)
{
	if (PQgetisnull(r, 0, col))
		return true;
	int64_t sec;
	int32_t nano;
	if (!mh_chrono_from_pg(PQgetvalue(r, 0, col), &sec, &nano))
		return false;
	if (sec < debut || (sec == debut && nano <= ns))
		return true;
	char date[64];
	const char *note = json_string_value(json_object_get(ref, "note"));
	if (!note || !mh_chrono_ser(sec, nano, date))
		return false;
	const char *precision = json_is_number(json_object_get(ref, "x_m")) ?
	    " Les coordonnées sont celles de la référence actuelle." : "";
	json_t *texte = json_sprintf("%s. La référence a changé le %s.%s", note, date, precision);
	return texte && !json_object_set_new(ref, "note", texte) && !json_object_set_new(ref, "changed_since", json_true()) &&
	       !json_object_set_new(ref, "changed_at", json_string(date));
}

/* RINEX (SQL_RJ_PRODUCE) : 0 à 6 comme elle, 7 à 10 le point. */
#define SQL_RJ_PRODUCE_POINT                                                                       \
	"SELECT b.ref_x, b.ref_y, b.ref_z, b.ref_source, COALESCE(s.reference_generation, 0) AS gen," \
	" m.doc AS meta, base_antenna(b.mountpoint, b.receiver) AS antenna, " SQL_POINT_COLONNES SQL_DERNIERE_REFERENCE \
	" FROM bases b LEFT JOIN station_state s ON s.mountpoint = b.mountpoint"                     \
	" LEFT JOIN station_metadata m ON m.mountpoint = b.mountpoint"                               \
	" WHERE b.mountpoint = $1"

/* PPK (SQL_PPK_BASE_REF) : 0 à 7 comme elle, 8 à 11 le point. */
#define SQL_PPK_BASE_REF_POINT                                                                     \
	"SELECT b.ref_x, b.ref_y, b.ref_z, b.ref_source, b.ref_frame, b.receiver,"                   \
	" COALESCE(s.reference_generation, 0) AS gen,"                                               \
	" base_antenna(b.mountpoint, b.receiver) AS antenna, " SQL_POINT_COLONNES SQL_DERNIERE_REFERENCE \
	" FROM bases b LEFT JOIN station_state s ON s.mountpoint = b.mountpoint"                     \
	" WHERE b.mountpoint = $1"

/* Écart suggéré à la Station (SQL_ST_REF_BASE) : 0 à 3 comme elle, 4 à 7 le point. */
#define SQL_ST_REF_BASE_POINT                                                                      \
	"SELECT b.ref_x, b.ref_y, b.ref_z, b.ref_source, " SQL_POINT_COLONNES                        \
	" FROM bases b WHERE b.mountpoint = $1 AND b.ref_x IS NOT NULL"

/* Moyenne ou écart montré avant l'accord : à 5 mm près de la valeur écrite. Un calcul en marche bouge
 * sa moyenne de bien moins entre deux lectures ; une antenne déplacée, de bien plus. */
#define MH_ADOPTION_ECART_VU_M 0.005

/* Alignement sur le réseau (SQL_ENG_NETWORK_ADOPT) : la solution ne dit pas son point, elle n'est pas
 * enregistrée comme repère au sol. Même filtre et mêmes colonnes ; $2 à $4, écart montré avant l'accord
 * (E, N, U ; NULL sans objet), à $5 mètres près. Puis les bases écartées. */
#define SQL_RESEAU_ALIGNABLES                                                                      \
	" n.mountpoint = b.mountpoint AND n.identifiable AND n.updated_at > now() - interval '10 minutes'" \
	" AND ($1::text[] IS NULL OR b.mountpoint = ANY($1))"
#define SQL_RESEAU_ALIGNER_POINT                                                                   \
	"UPDATE bases b SET ref_x = n.x, ref_y = n.y, ref_z = n.z, ref_source = 'réseau', updated_at = now()" \
	" FROM base_network n WHERE" SQL_RESEAU_ALIGNABLES " AND b.ref_point IS DISTINCT FROM 'marker'" \
	" AND ($2::float8 IS NULL OR sqrt((n.de - $2)^2 + (n.dn - $3)^2 + (n.du - $4)^2) <= $5)"      \
	" RETURNING b.mountpoint, n.de, n.dn, n.du, n.x, n.y, n.z"
/* Une base alignable reste-t-elle après un refus ? Alors c'est l'écart montré ($2 à $4) qui a changé. */
#define SQL_RESEAU_ALIGNABLE "SELECT 1 FROM bases b, base_network n WHERE" SQL_RESEAU_ALIGNABLES " LIMIT 1"
#define SQL_RESEAU_ECARTEES                                                                        \
	"SELECT b.mountpoint FROM bases b, base_network n WHERE" SQL_RESEAU_ALIGNABLES                \
	" AND b.ref_point = 'marker' ORDER BY b.mountpoint"

/* SQL_SURVEY_ROW, et l'instant du calcul en microsecondes depuis 1970 (NULL : inconnu), lus ensemble. */
#define SQL_LEVE_LIGNE                                                                             \
	"SELECT mountpoint, result, status, (extract(epoch FROM computed_at) * 1000000)::int8 FROM abs_surveys WHERE id = $1"

/* Adoption d'un levé (SQL_SURVEY_ADOPT_FRAME), $2 = numéro du levé, $3 = point : 0 comme elle ; 1, le
 * repère au sol du levé a été calculé avec une autre hauteur que celle de la base, qui y sera ajoutée ;
 * 2, le levé a été calculé avec un autre modèle d'antenne (espaces et « NONE » ignorés ; antenne inconnue
 * lors du levé : admis, comme avant). La base doit être DÉJÀ verrouillée par une requête précédente de la
 * même transaction : si celle-ci attendait elle-même le verrou, base_antenna() relirait la base d'avant. */
#define SQL_LEVE_ANTENNE(x) "regexp_replace(regexp_replace(upper(btrim(" x ")), '\\s+', ' ', 'g'), ' NONE$', '')"
#define SQL_LEVE_ADOPTION                                                                          \
	"SELECT b.ref_frame, $3 = 'marker' AND s.arp_height_m IS DISTINCT FROM b.arp_height_m,"      \
	" COALESCE(btrim(s.antenna), '') <> '' AND " SQL_LEVE_ANTENNE("s.antenna") " IS DISTINCT FROM " \
	SQL_LEVE_ANTENNE("base_antenna(b.mountpoint, b.receiver)")                                   \
	" FROM bases b, abs_surveys s WHERE b.mountpoint = $1 AND s.id = $2"

/* Alertes de relais dont le relais n'existe plus (règle supprimée, désactivée ou autre cible). */
#define SQL_TRANSFORM_ALERTES_ORPHELINES                                                           \
	"SELECT a.key FROM alerts a WHERE a.resolved_at IS NULL AND a.key LIKE 'transform:%'"        \
	" AND NOT EXISTS (SELECT 1 FROM transform_rules t WHERE t.enabled AND 'transform:' || t.target_mount = a.key)"

/* Moyenne PPP et réglages (migration 0191) : ceux qui ont servi à la calculer sont notés ; ceux de la
 * base sont les mêmes. */
#define SQL_MOYENNE_REGLAGES                                                                       \
	"EXISTS (SELECT 1 FROM base_ppp_mean_settings g WHERE g.mountpoint = $1),"                   \
	" EXISTS (SELECT 1 FROM base_ppp_mean_settings g WHERE g.mountpoint = $1"                    \
	" AND g.settings = ppp_mean_settings($1))"

/* Correction automatique (watch_db.c), $2 = source de la correction : 0, la position proposée n'est pas
 * sûrement au point de la référence (écart de toute la hauteur d'antenne) ; 1 et 2, réglages de la
 * moyenne PPP (SQL_MOYENNE_REGLAGES). La moyenne PPP dit son point ; RTK et réseau ne le disent pas :
 * refusés pour un repère au sol. */
#define SQL_WATCH_AUTRE_POINT                                                                      \
	"SELECT (COALESCE(b.ref_point, '') = 'marker') IS DISTINCT FROM"                             \
	" ($2::text NOT IN ('rtk', 'réseau') AND COALESCE(s.feed->>'point', '') LIKE 'solutions exprimées au repère au sol de la référence%')," \
	" " SQL_MOYENNE_REGLAGES                                                                     \
	" FROM bases b LEFT JOIN base_ppp_state s ON s.mountpoint = b.mountpoint"                    \
	" WHERE b.mountpoint = $1"

#endif
