/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
#ifndef MH_VBS_PLUS_READ_H
#define MH_VBS_PLUS_READ_H

#include <jansson.h>
#include <stdint.h>
#include "compat.h"

/* Le chemin de l'état est une configuration de l'exploitant. Les filtres
 * ne participent jamais à la construction de noms de fichiers.
 * -1 sélectionne toutes les tuiles. Bornes UTC incluses, 0 sans borne.
 * Le JSON retourné appartient à l'appelant, qui le libère avec json_decref.
 * nullptr en cas d'échec d'allocation ou de filtre invalide. */
NODISCARD json_t *mh_vbs_plus_read(const char *state_path, double now, int tile, int64_t from, int64_t to);

enum mh_vbs_plus_source {
	MH_VP_DIRECT, MH_VP_WORKERS, MH_VP_CELLS, MH_VP_EVENTS, MH_VP_WITNESS, MH_VP_VIGIE, MH_VP_SOURCES
};

enum {
	MH_VP_TILES = 1024,
	MH_VP_JSON_MAX = 1024 * 1024,
	MH_VP_LOG_MAX = 512 * 1024,
	MH_VP_EVENTS_MAX = 256
};

/* Même décodeur borné pour les tests et le fuzz. Emprunte les octets et
 * renvoie une référence possédée. Aucun accès au système de fichiers. */
NODISCARD json_t *mh_vbs_plus_parse(enum mh_vbs_plus_source source, const char *data, size_t size, double now,
				    int tile, int64_t from, int64_t to);

#endif
