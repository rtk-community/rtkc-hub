/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Gestionnaires du programme d'essai d'espace-rover (lot D). */
#include "gc_test/harness.h"

extern const handler_t RELEVE_HANDLERS[];
extern const handler_t COEUR_HANDLERS[];
extern const handler_t CONFIG_HANDLERS[];
extern const handler_t SERVICES_HANDLERS[];
extern const handler_t COUCHES_HANDLERS[];

const handler_t *const HANDLER_SETS[] = {RELEVE_HANDLERS, COEUR_HANDLERS, CONFIG_HANDLERS, SERVICES_HANDLERS, COUCHES_HANDLERS,
                                       nullptr};
