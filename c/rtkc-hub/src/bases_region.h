/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Pays, région et département d'une base, PROPRES AU HUB C (données des maquettes Vigie, chantier
 * 10), déduits de sa position (lat, lon) et des fonds de carte déjà livrés avec le hub
 * (crates/hub/static/geo/, chargés et contrôlés par statics_carte.c ; Natural Earth, domaine
 * public, et IGN ADMIN EXPRESS, Licence Ouverte 2.0 : voir THIRD_PARTY.md et geo/SOURCES.md).
 * Les contours sont simplifiés (12 km pour les pays, 3 km pour les régions) : près d'une frontière
 * ou du trait de côte, le résultat peut manquer (null) ou désigner le voisin.
 *
 * Recherche pure (fuzzée, fuzz/fuzz_bases_region.c) dans une FeatureCollection GeoJSON.
 */
#ifndef MH_BASES_REGION_H
#define MH_BASES_REGION_H

#include <jansson.h>
#include <stddef.h>

#include "compat.h"

/* Taille maximale d'un fond de carte lu (octets). */
enum { MH_REGION_GEO_MAX = 16 * 1024 * 1024 };

/* Vrai si (lon, lat) en degrés est dans la géométrie GeoJSON `geom` (Polygon ou MultiPolygon ;
 * anneaux intérieurs = trous, règle pair-impair). Géométrie illisible : faux. */
NODISCARD bool mh_geo_contient(const json_t *geom, double lon, double lat);

/* Première entité de la FeatureCollection `fc` qui contient le point : ses propriétés (référence
 * empruntée), ou nul. */
const json_t *mh_geo_trouver(const json_t *fc, double lon, double lat);

/* Lit le texte GeoJSON (n octets) : la collection (à libérer par json_decref), ou nul si illisible
 * ou trop grand. */
json_t *mh_geo_lire(const char *s, size_t n);

#endif
