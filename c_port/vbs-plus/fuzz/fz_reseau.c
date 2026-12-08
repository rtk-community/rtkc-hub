/* libFuzzer : lecture d'une sourcetable NTRIP et du CSV M³G (entrées extérieures du banc). */
#define _POSIX_C_SOURCE 200809L
#include <stddef.h>
#include <stdint.h>

#include "gnss_codec/gc_common.h"
#include "vp_reseau.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    vp_reseau r;
    if (vp_reseau_lire_sourcetable(data, size, &r) == GC_OK) {
        vp_couverture c;
        if (r.n > 0 && r.n < 40) {
            int rc = vp_reseau_couverture(&r, &c);
            (void)rc;
        }
        vp_reseau_liberer(&r);
    }
    if (vp_reseau_lire_m3g(data, size, &r) == GC_OK) vp_reseau_liberer(&r);
    return 0;
}
