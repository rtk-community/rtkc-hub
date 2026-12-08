/* libFuzzer : relecture d'un fichier de compteurs du banc (seule entrée extérieure du banc). */
#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "vp_mesures.h"
#include "vp_scene.h"
#include "vp_voies.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size == 0) return 0;
    static vp_table table;
    FILE *f = fmemopen((void *)(uintptr_t)data, size, "r");
    if (!f) return 0;
    int rc = vp_table_lire(&table, VP_SCENARIOS, VP_N_SCENARIOS, VP_VOIES, VP_N_VOIES, f);
    (void)rc;
    fclose(f);
    /* Ce qui a été lu doit pouvoir se résumer et s'écrire sans faute. */
    FILE *nul = fopen("/dev/null", "w");
    if (nul) {
        rc = vp_table_markdown(&table, SIZE_MAX, VP_VOIES, VP_N_VOIES, nul);
        (void)rc;
        rc = vp_table_ecrire(&table, VP_SCENARIOS, VP_N_SCENARIOS, VP_VOIES, VP_N_VOIES, nul);
        (void)rc;
        fclose(nul);
    }
    return 0;
}
