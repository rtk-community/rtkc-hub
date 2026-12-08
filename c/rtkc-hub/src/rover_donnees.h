/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Données des pages Rovers de Vigie, PROPRES AU HUB C (décision du propriétaire du 16/12/2026) :
 * fonctions pures, essayées par tests/test_rover_donnees.c et fuzzées (fuzz/fuzz_rover_donnees.c).
 * Les routes sont dans routes_rover_donnees.c.
 *
 *   - description d'une application de flotte : texte court saisi par un opérateur ;
 *   - nom d'une mer (fond geo/mers.json, Natural Earth, domaine public) sous un point.
 */
#ifndef MH_ROVER_DONNEES_H
#define MH_ROVER_DONNEES_H

#include <stddef.h>

#include "buf.h"
#include "compat.h"
#include "rover_type.h"

enum { MH_RD_DESCRIPTION_MAX = 120 };

/* Description : UTF-8 valide, sans caractère de commande (ni octet nul), espaces du début et de la
 * fin retirés, 1 à MH_RD_DESCRIPTION_MAX caractères. 1 et le texte dans `out` ; 0 si vide après
 * nettoyage (la description est effacée) ; -1 et la raison (texte fixe) si refusée. */
NODISCARD int mh_rd_description(const char *s, size_t n, mh_buf *out, const char **raison);

/* Noms des mers : couche (identifiants des entités) et noms français et anglais, dans l'ordre de
 * la couche. */
typedef struct {
	mh_couche c;
	char (*nom)[64];
	char (*en)[64];
} mh_rd_mers;

/* GeoJSON des mers : FeatureCollection de Polygon ou MultiPolygon, propriétés `id`, `nom`, `en`
 * (textes de 1 à 63 octets, sans caractère de commande). 0, ou -1 (rien n'est gardé). */
NODISCARD int mh_rd_mers_lire(const char *json, size_t n, mh_rd_mers *out);
void mh_rd_mers_free(mh_rd_mers *m);
/* Indice de la mer qui contient le point, ou -1. */
NODISCARD int mh_rd_mer(const mh_rd_mers *m, double lat, double lon);

/* Règles du type en vigueur (réglage, sinon défaut) ; faux si la base est en échec
 * (routes_rovers_mouvement.c). */
typedef struct mh_db mh_db;
NODISCARD bool mh_rd_regles(mh_db *db, mh_type_regles *out);

#endif
