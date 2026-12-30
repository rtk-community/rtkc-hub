/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Position donnée à une base Decipede dans sa configuration. PROPRE AU HUB C
 * (docs/hub-c/point-reference.md, « Bases Decipede »).
 *
 * « fixed » seulement pour une position de référence contrôlée et ramenée à l'antenne ; sinon la base
 * reste en relevé (« time »). La première position lue dans le flux vient d'un relevé de quelques
 * minutes, juste à quelques mètres : la figer la ferait passer pour exacte.
 */
#ifndef MH_DECIPEDE_POSITION_H
#define MH_DECIPEDE_POSITION_H

#include <jansson.h>

#include "app.h"
#include "compat.h"
#include "db.h"
#include "sql_point_reference.h"

/* Base associée à l'identifiant matériel $1 : 0 à 9 comme SQL_DCF_BASE (sql_rust.h), 10 à 13 le point. */
#define SQL_DECIPEDE_BASE_POINT                                                                    \
	"SELECT b.mountpoint, b.state, b.source_user, b.source_password, b.ref_x, b.ref_y, b.ref_z," \
	" b.ref_source, b.decipede, COALESCE(s.reference_generation, 0) AS gen, " SQL_POINT_COLONNES \
	" FROM bases b LEFT JOIN station_state s ON s.mountpoint = b.mountpoint"                     \
	" WHERE b.decipede_id = $1"

typedef enum {
	MH_DP_FIXE,	      /* contrôlée, ramenée à l'antenne */
	MH_DP_SANS_REFERENCE, /* aucune position de référence */
	MH_DP_NON_CONTROLEE,  /* lue dans le flux, ou d'origine inconnue */
	MH_DP_HAUTEUR,	      /* repère au sol sans hauteur d'antenne sûre */
} mh_dp_etat;

/* Origine (bases.ref_source) d'une position contrôlée. Liste fermée : une origine nouvelle ou inconnue
 * laisse la base en relevé. */
NODISCARD bool mh_dp_source_controlee(const char *source);

/* Ligne `i` : position en `ref` (trois colonnes), origine en `ref` + 3, SQL_POINT_COLONNES en `point`.
 * pos est écrit pour MH_DP_FIXE seulement. */
NODISCARD mh_dp_etat mh_dp_lire(const PGresult *r, int i, int ref, int point, double pos[3]);

/* Ajoute « decipede_position » {mode, reason} aux bases qui ont une station Decipede : la base `doc`,
 * ou celles de sa liste « items ». Aucune requête s'il n'y en a pas. 0, ou -1 : erreur écrite et doc
 * libéré. */
NODISCARD int mh_dp_joindre_ou_liberer(mh_ctx *c, mh_db *db, json_t *doc);

#endif
