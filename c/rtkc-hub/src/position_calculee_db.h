/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Position calculée par la Station : contrôle, alerte et purge (position_calculee_db.c). */
#ifndef MH_POSITION_CALCULEE_DB_H
#define MH_POSITION_CALCULEE_DB_H

#include <stddef.h>

#include "config.h"
#include "db.h"
#include "position_calculee.h"

enum { MH_PC_PAR_TOUR = 50 }; /* envois contrôlés par tour, le moins récemment essayé d'abord */

/* Seuils du fichier MH_SEUILS_SURVEILLANCE ; sans lui, rien d'éprouvé. */
mh_pc_seuils mh_pc_seuils_de(const mh_config *cfg);
/* Ouvre l'alerte de déplacement d'une base, sauf si elle l'est déjà ; lève celle de la Station. */
void mh_pc_signaler(mh_db *db, const char *mp, const char *message);
void mh_pc_lever(mh_db *db, const char *mp);
/* Contrôle les envois en attente (`mp` : d'une seule base, ou nullptr). 0, ou -1. */
NODISCARD int mh_pc_controler(mh_db *db, const mh_config *cfg, const char *mp);
/* Tâche de la minute : purge (400 jours) puis un tour de contrôle. 0, ou -1 et `err`. */
NODISCARD int mh_pc_tour(mh_db *db, const mh_config *cfg, char *err, size_t el);

#endif
