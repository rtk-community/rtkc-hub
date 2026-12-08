/* libFuzzer : les lecteurs de la scène réelle sur des octets quelconques (fichiers d'archives publiques :
 * entrées extérieures du banc). gzip, « .Z », Hatanaka 1.0 et 3.0, RINEX 2, 3 et 4, coordonnées CRD. */
#define _POSIX_C_SOURCE 200809L
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include "gnss_codec/gc_common.h"
#include "vbs_plus/vp_gz.h"
#include "vp_reel.h"

#define BORNE ((size_t)1 << 20) /* sortie bornée : une entrée ne fait pas allouer plus */

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    uint8_t *out = nullptr;
    size_t n = 0;
    if (vp_gz_lire(data, size, BORNE, &out, &n) == GC_OK) {
        if (out[n] != 0) abort();
        free(out);
    }
    if (vp_z_lire(data, size, BORNE, &out, &n) == GC_OK) {
        if (out[n] != 0) abort();
        free(out);
    }
    ge_rinex_obs o;
    char err[120];
    if (vp_reel_lire_obs_borne(data, size, BORNE, &o, err, sizeof err) == GC_OK) {
        vp_reel_iono x;
        int rc = vp_reel_indice_iono(&o, &x);
        (void)rc;
        ge_rinex_obs_free(&o);
    }
    if (vp_reel_lire_rinex2((const char *)data, size, &o, err, sizeof err) == GC_OK) ge_rinex_obs_free(&o);
    vp_reel_coords c;
    if (vp_reel_lire_crd(data, size, &c) == GC_OK) {
        if (c.n == 0 || vp_reel_coord_de(&c, c.c[0].nom) == nullptr) abort();
        vp_reel_coords_liberer(&c);
    }
    return 0;
}
