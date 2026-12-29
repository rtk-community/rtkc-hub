/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * GET /api/v1/rovers/stats : paramètres `hours` et `max_km`, PROPRES AU HUB C (pages Vigie : part
 * en RTK fixé sur la dernière heure à l'accueil, des rovers à moins de 20 km sur la fiche d'une
 * base). Sans ces deux paramètres, la route reste celle du hub Rust, requête identique
 * (SQL_ROVERS_STATS de sql_rust.h) ; le hub Rust ignore ces deux paramètres.
 *
 *   ?hours=H   (1 à 24) : sessions actives pendant les H dernières heures (et non commencées
 *              dedans) ; durées et temps par qualité ramenés à la part de chaque session passée
 *              dans la fenêtre (qualité supposée égale sur toute la session) ; `days` vaut null ;
 *   ?max_km=D  (plus de 0, 20 000 au plus) : sessions dont la distance à la base est connue et
 *              inférieure à D km ; les signalements par adresse (sans session) ne sont plus comptés.
 *              Pour un compte IA, D passe à la borne au-dessus : 5, 10, 20, 35, 50 ou 20 000 km.
 *
 * Mêmes champs que la route du Rust, plus `window_hours` et `max_km` (null s'ils sont absents).
 * Calculé des tables sessions et rover_sessions : rien de nouveau n'est collecté.
 */
#ifndef MH_DONNEES_FIXE_H
#define MH_DONNEES_FIXE_H

#include <stdint.h>

#include "app.h"
#include "compat.h"
#include "db.h"

enum { MH_FIXE_HEURES_MAX = 24 };
#define MH_FIXE_KM_MAX 20000.0

typedef struct {
	bool actif;     /* hours ou max_km présent : variante du hub C */
	bool a_heures;
	int64_t heures; /* 1 à 24 */
	bool a_km;
	double max_km; /* ]0, 20 000] */
} mh_fixe_params;

/* Lit hours et max_km (les autres paramètres sont lus par la route) : 0, ou -1 et la réponse
 * 400 écrite. Paramètre hours hors bornes ramené dans les bornes ; max_km hors bornes refusé. */
NODISCARD int mh_fixe_params_lire(mh_ctx *c, mh_fixe_params *p);

/* Variante du hub C de GET /api/v1/rovers/stats ; droits déjà vérifiés par la route. */
void mh_fixe_repondre(mh_ctx *c, mh_db *db, int64_t jours, const char *mountpoint, const mh_fixe_params *p);

#endif
