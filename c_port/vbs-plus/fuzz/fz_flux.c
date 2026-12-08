/* libFuzzer : le lecteur de flux RTCM (vp_flux) sur des octets quelconques, poussés par morceaux de
 * tailles variables. Un octet de tête choisit le mode : octets bruts (tramage et CRC compris), ou
 * charges utiles que l'essai met lui-même en trames à CRC juste, pour atteindre les décodeurs de
 * messages (un CRC tiré au hasard n'est presque jamais bon). Il ne doit ni planter ni fuir ; ce qu'il rend doit rester cohérent (une époque a
 * au moins un satellite, les époques rendues avancent dans le temps). Le corpus part de zéro : aucune
 * graine binaire n'est gardée dans Git. */
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include "gnss_codec/gc_common.h"
#include "gnss_codec/gc_frame.h"
#include "vbs_plus/vp_flux.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    vp_flux *f = nullptr;
    if (vp_flux_creer(1.0, &f) != GC_OK) return 0;
    ge_epoch pres = {.sec = INT64_C(1447000000)};
    if (size == 0) {
        vp_flux_liberer(f);
        return 0;
    }
    bool en_trames = data[0] & 1;
    size_t i = 1, pousses = 0;
    bool has_avant = false;
    ge_epoch avant = {0};
    while (i < size) {
        /* Le premier octet de chaque morceau donne sa taille. */
        size_t n = 1 + data[i] % 97;
        if (en_trames) n = 1 + (size_t)data[i] * 4;
        i++;
        if (n > size - i) n = size - i;
        int rc;
        if (en_trames) {
            uint8_t trame[GC_MAX_FRAME];
            size_t w = 0;
            gc_frame_error fe;
            if (gc_try_encode_frame(data + i, n, trame, sizeof trame, &w, &fe) != GC_OK) abort();
            rc = vp_flux_pousser(f, trame, w, pres);
            pousses += w;
        } else {
            rc = vp_flux_pousser(f, data + i, n, pres);
            pousses += n;
        }
        if (rc != GC_OK && rc != GC_ERR_NOMEM) abort();
        i += n;
        vp_flux_epoque e;
        while (vp_flux_prendre(f, &e)) {
            if (e.obs.n_sats == 0) abort();
            if (has_avant && ge_epoch_diff(e.obs.t, avant) <= 0.0) abort();
            has_avant = true;
            avant = e.obs.t;
            ge_epoch_obs_free(&e.obs);
        }
    }
    const vp_flux_compteurs *c = vp_flux_cumuls(f);
    if (c->octets > pousses) abort();
    if (en_trames && c->crc_faux != 0) abort();
    vp_flux_liberer(f);
    return 0;
}
