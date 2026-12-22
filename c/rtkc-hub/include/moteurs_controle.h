/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef MH_MOTEURS_CONTROLE_H
#define MH_MOTEURS_CONTROLE_H

#include <jansson.h>
#include <stdint.h>
#include "compat.h"

/* Le catalogue est emprunté. L'appelant libère le résultat avec json_decref.
 * enable_id == nullptr contrôle le cumul actuel. Sinon, le moteur demandé
 * est inclus une seule fois. nullptr en cas de catalogue invalide ou d'erreur
 * d'allocation. La confirmation ne peut lever qu'un refus de budget. */
NODISCARD json_t *mh_engine_control(const json_t *contract, const char *enable_id, bool override_budget);

/* Parties déterministes du contrôle pour les essais sur catalogues simulés.
 * 0 indique une capacité inconnue. Les limites cgroup sont celles de
 * memory.max et cpu.max. nullptr signifie absence de limite additionnelle. */
typedef struct {
	uint64_t memory_mib, cpu_milli;
} mh_engine_limits;

NODISCARD mh_engine_limits mh_engine_cap(mh_engine_limits current, const char *memory_max, const char *cpu_max);
NODISCARD json_t *mh_engine_assess(const json_t *contract, const char *enable_id, bool override_budget,
				  mh_engine_limits limits);

#endif
