/* Gestionnaires du programme d'essai de gnss-vrs (lot 3). */
#include "gc_test/harness.h"

extern const handler_t VRS_HANDLERS[];
extern const handler_t ETAT_HANDLERS[];

const handler_t *const HANDLER_SETS[] = {VRS_HANDLERS, ETAT_HANDLERS, nullptr};
