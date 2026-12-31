/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Règles automatiques des bases côté back-office, PROPRES AU HUB C (bases_regles.h ; routes dans
 * routes_bases_regles.c). Liens avec les modules voisins du back-office.
 */
#ifndef MH_ROUTES_BASES_REGLES_H
#define MH_ROUTES_BASES_REGLES_H

#include <jansson.h>
#include <stddef.h>

#include "buf.h"
#include "compat.h"
#include "db.h"

/* Mouvement des bases (routes_bases_mouvement.c) : copie du calcul en cache, {mp: item} comme
 * GET /api/v1/bases-motion, refait s'il est trop vieux. Nul en cas d'erreur (err rempli). */
NODISCARD json_t *mh_bases_mouvement_copie(mh_db *db, mh_buf *err);

/* Vrai si le point tombe en mer d'après les fonds de carte du hub (milieu au sol des rovers,
 * routes_rovers_mouvement.c) ; inconnu (côte incertaine, fonds absents) : faux. */
NODISCARD bool mh_point_en_mer(double lat, double lon);
/* Même lecture, pour la carte de couverture VBS (vbs_couverture.h) : 1 en mer, 0 terre ou côte
 * incertaine, -1 sans fond de carte (`arg` inutilisé). */
NODISCARD int mh_point_mer_ou_sans_fond(double lat, double lon, void *arg);

/* Même règle sur les données déjà lues pour l'affichage et sur celles relues à la validation. */
#define MH_BR_MER_ACTIVE "EXISTS (SELECT 1 FROM base_rules WHERE code = 'mer' AND enabled)"
NODISCARD const char *mh_br_refus_mer_position(double lat, double lon, const char *situation);

/* Règle « mer » (bases_regles.h) au moment de valider la base `mp` (n octets) : texte du refus si
 * la règle est allumée, la base en mer et sans situation « en mer » ni « mobile » déclarée ; nul
 * sinon (et nul si la lecture échoue : la validation reste à l'opérateur). */
NODISCARD const char *mh_br_refus_mer(mh_db *db, const char *mp, size_t n);

#endif
