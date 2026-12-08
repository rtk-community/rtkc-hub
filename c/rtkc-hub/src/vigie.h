/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Interface Vigie du hub C : fichiers intégrés au programme (feuille de style, scripts, polices),
 * table produite à la construction par c_port/vigie/embarquer.c depuis vigie/ et c_port/vigie/
 * (liste fermée : vigie.mk). Servis par GET /vigie/{*name} (routes_vigie.c), propre au hub C.
 */
#ifndef MH_VIGIE_H
#define MH_VIGIE_H

#include "vigie_fichiers.h"

extern const vg_fichier mh_vigie[];
extern const size_t mh_vigie_n;

#endif
