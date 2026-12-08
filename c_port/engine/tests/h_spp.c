/* Parité de gnss_engine::spp (début du lot suivant). */
#include <stdlib.h>
#include <string.h>

#include "ge_test/eng.h"
#include "gnss_engine/ge_spp.h"

static bool h_spp(tr_t *in, sb_t *out)
{
    ge_sim_config cfg;
    if (!tr_sim_config(in, &cfg)) return false;
    ge_sim_world w;
    if (ge_sim_world_new(&w, &cfg) != GC_OK) return false;
    ge_epoch_obs *eps;
    size_t n;
    if (ge_sim_generate(&w, &eps, nullptr, &n) != GC_OK) {
        ge_sim_world_free(&w);
        return false;
    }
    bool ok = (size_t)tr_u(in) == n;
    for (size_t k = 0; ok && k < n && !in->err; k++) {
        ge_epoch_obs *e = &eps[k];
        uint64_t alt = tr_u(in);
        size_t a1 = (size_t)tr_u(in);
        double a2 = tr_f(in);
        if (e->n_sats) {
            size_t j = a1 < e->n_sats - 1 ? a1 : e->n_sats - 1;
            if (alt == 0) {
                ge_sat_obs d = e->sats[j];
                ok = ge_epoch_obs_push(e, &d) == GC_OK;
            } else if (alt == 1) {
                for (size_t q = 0; q < e->sats[j].n_signals; q++)
                    if (e->sats[j].signals[q].has_code) e->sats[j].signals[q].code += a2;
            } else if (alt == 2) {
                for (size_t q = j; q < e->n_sats; q++) ge_sat_obs_free(&e->sats[q]);
                e->n_sats = j;
            }
        }
        double ap[3], *app = nullptr;
        if (!tr_none(in)) {
            tr_v3(in, ap);
            app = ap;
        }
        ge_spp_solution s;
        int rc = ge_spp_solve(e, &w.nav, app, &s);
        if (rc == GC_OK) {
            sb_v3(out, s.pos);
            sb_u(out, s.n_sats);
            sb_fc(out, s.rms_m);
            sb_b(out, s.iono_free);
        } else if (rc == GC_NONE) {
            sb_none(out);
        } else {
            ok = false;
        }
    }
    for (size_t k = 0; k < n; k++) ge_epoch_obs_free(&eps[k]);
    free(eps);
    ge_sim_world_free(&w);
    return ok;
}

const handler_t SPP_HANDLERS[] = {{"spp_solve", h_spp}, {nullptr, nullptr}};
