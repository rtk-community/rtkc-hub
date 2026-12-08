/* Entrée du fuzzer : un RINEX d'observations quelconque, lu comme une station du cœur
 * (ge_parse_rinex_obs ou CRINEX, bandes et codes de phase, suivi de L2), et le même texte lu
 * comme coordonnees.csv. clang 18 : « make fuzz » (voir README). */
#include "liaison.h"

#include <stdint.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t n)
{
    (void)mnet_station_texte((const char *)data, n);
    (void)mnet_coordonnees_texte((const char *)data, n);
    return 0;
}
