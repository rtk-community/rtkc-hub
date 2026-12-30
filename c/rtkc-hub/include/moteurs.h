/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef MH_MOTEURS_H
#define MH_MOTEURS_H

#include <jansson.h>
#include <stdint.h>
#include "compat.h"

/* Les observations sont empruntées, les réponses appartiennent à l'appelant.
 * virtuals est le relevé local des points virtuels, sans liste des rovers.
 * Instants UTC en millisecondes. Une date absente ne permet aucune annonce. */
typedef struct {
	json_t *observed;
	json_t *desired;
	json_t *preferences;
	const json_t *virtuals;
	int64_t virtuals_ms, now_ms;
} mh_engine_inputs;

NODISCARD int64_t mh_virtual_time_ms(const json_t *doc);
NODISCARD json_t *mh_engines(const mh_engine_inputs *inputs);
NODISCARD json_t *mh_engine_mounts(const mh_engine_inputs *inputs);
NODISCARD json_t *mh_engine_get(const json_t *contract, const char *id); /* référence empruntée */
NODISCARD json_t *mh_engine_schema(void);
NODISCARD json_t *mh_engine_defaults(void);
NODISCARD bool mh_engine_valid(const json_t *settings);
NODISCARD json_t *mh_engine_load(const char *path);
NODISCARD int mh_engine_save(const char *path, json_t *body, int64_t actor, int64_t now, json_t **answer);

NODISCARD json_t *mh_engine_preferences(const char *path);
NODISCARD int mh_engine_recommend(const char *path, json_t *body, int64_t actor, int64_t now, json_t **answer);
NODISCARD json_t *mh_engine_choices(const json_t *doc, const mh_engine_inputs *inputs);
NODISCARD bool mh_engine_match(const char *usage, const char *id);

/* VBS+ est à l'étude : le Hub n'en livre aucun programme. Sans publication récente d'un moteur, une
 * demande « allumé » est refusée, et une ancienne demande déjà enregistrée est lue comme « éteint ». */
NODISCARD bool mh_vbs_plus_publishes(const json_t *observed);
void mh_vbs_plus_effective(json_t *desired, const json_t *observed);

#endif
