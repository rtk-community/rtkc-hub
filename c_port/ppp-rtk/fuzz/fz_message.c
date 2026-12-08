/* libFuzzer : le lecteur des messages du flux PPP-RTK (pr_reception) sur des octets quelconques. Un octet
 * de tête choisit le mode : octets bruts (tramage et CRC compris), ou charges utiles que l'essai met
 * lui-même en trames à CRC juste, pour atteindre les décodeurs. Il ne doit ni planter ni fuir ; un état
 * rendu doit rester dans ses bornes, et le modèle d'atmosphère relu doit pouvoir être interrogé sans
 * dommage même s'il porte des valeurs absurdes. Le corpus part de zéro : aucune graine binaire dans Git. */
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include "gnss_codec/gc_common.h"
#include "gnss_codec/gc_frame.h"
#include "ppp_rtk/pr_message.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size == 0) return 0;
    pr_reception *r = nullptr;
    if (pr_reception_creer(&r) != GC_OK) return 0;
    static pr_etat etat;
    pr_reglages_modele rm;
    pr_reglages_modele_defaut(&rm);
    bool en_trames = data[0] & 1;
    size_t i = 1;
    while (i < size) {
        size_t n = en_trames ? 1 + (size_t)data[i] * 4 : 1 + data[i] % 97;
        i++;
        if (n > size - i) n = size - i;
        int rc;
        if (en_trames) {
            uint8_t trame[GC_MAX_FRAME];
            size_t w = 0;
            gc_frame_error fe;
            if (gc_try_encode_frame(data + i, n, trame, sizeof trame, &w, &fe) != GC_OK) abort();
            rc = pr_reception_pousser(r, trame, w);
        } else {
            rc = pr_reception_pousser(r, data + i, n);
        }
        if (rc != GC_OK && rc != GC_ERR_NOMEM) abort();
        i += n;
        while (pr_reception_etat(r, &etat)) {
            if (etat.n_sats > PR_MAX_SATS || etat.atmo.n_iono > PR_MAX_SATS || etat.atmo.n_stations > PR_MAX_STATIONS) abort();
            for (size_t k = 0; k < etat.n_sats; k++)
                if (etat.sats[k].n_sig > PR_MAX_SIG) abort();
            for (size_t k = 0; k < etat.atmo.n_iono; k++) {
                if (etat.atmo.iono[k].n > PR_MAX_STATIONS) abort();
                double v, s;
                int ri = pr_modele_iono(&etat.atmo, &rm, etat.atmo.iono[k].sat, etat.atmo.lat0, etat.atmo.lon0, &v, &s);
                if (ri != GC_OK && ri != GC_NONE) abort();
                if (ri == GC_OK && (!isfinite(v) || !isfinite(s))) abort();
            }
            double z, sz;
            int rt = pr_modele_tropo(&etat.atmo, &rm, etat.atmo.lat0, etat.atmo.lon0, 100.0, &z, &sz);
            if (rt != GC_OK && rt != GC_NONE) abort();
        }
    }
    const pr_reception_compteurs *c = pr_reception_cumuls(r);
    if (en_trames && c->crc_faux != 0) abort();
    pr_reception_liberer(r);
    return 0;
}
