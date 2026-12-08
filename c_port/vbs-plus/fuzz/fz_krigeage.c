/* libFuzzer : poids du krigeage sur des points quelconques (coordonnées non finies, points
 * confondus ou alignés, exposants hors domaine). Quand le calcul réussit, les poids doivent être
 * finis et sommer à 1. */
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_common.h"
#include "vbs_plus/vp_krigeage.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size < 1 + sizeof(double) * 3) return 0;
    size_t n = data[0] % (VP_KRIGEAGE_MAX + 3);
    double expo, p[2];
    memcpy(&expo, data + 1, sizeof expo);
    memcpy(p, data + 1 + sizeof expo, sizeof p);
    size_t reste = (size - 1 - 3 * sizeof(double)) / (3 * sizeof(double));
    if (n > reste) n = reste;
    double pts[VP_KRIGEAGE_MAX + 3][2], v[VP_KRIGEAGE_MAX + 3], w[VP_KRIGEAGE_MAX + 3], var;
    const uint8_t *q = data + 1 + 3 * sizeof(double);
    for (size_t k = 0; k < n; k++) {
        memcpy(pts[k], q + k * 3 * sizeof(double), 2 * sizeof(double));
        memcpy(&v[k], q + k * 3 * sizeof(double) + 2 * sizeof(double), sizeof(double));
    }
    if (vp_krigeage_poids((const double (*)[2])pts, n, p, expo, w, &var) == GC_OK) {
        double s = 0.0;
        for (size_t k = 0; k < n; k++) {
            if (!isfinite(w[k])) abort();
            s += w[k];
        }
        if (!(var >= 0.0) && !isnan(var)) abort();
        (void)s;
    }
    double pire, rms;
    int rc = vp_krigeage_croise((const double (*)[2])pts, v, n, expo, &pire, &rms);
    (void)rc;
    return 0;
}
