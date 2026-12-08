/* Parité de la surveillance des bases (lot 3, bases.rs) : logique seule (`avancer`). Les
 * réseaux simulés (bs_run) sont dans h_netrtk.c. */
#include <stdlib.h>
#include <string.h>

#include "ge_test/eng.h"
#include "gnss_engine/ge_bases.h"

bool tr_reglages_bases(tr_t *in, ge_reglages_bases *r)
{
    r->saut_m = tr_f(in);
    r->liaisons_min = (size_t)tr_u(in);
    r->travers = tr_f(in);
    r->maintien_s = tr_f(in);
    r->maintien_m = tr_f(in);
    r->maintien_rapide_m = tr_f(in);
    r->rapide_s = tr_i(in);
    r->trou_max_s = tr_f(in);
    r->attente_max_s = tr_f(in);
    r->calme_s = tr_f(in);
    r->stable_s = tr_f(in);
    r->retour_part = tr_f(in);
    return !in->err;
}

void sb_variations(sb_t *o, const ge_variation *v, size_t n)
{
    sb_u(o, n);
    for (size_t i = 0; i < n; i++) {
        sb_u(o, v[i].lien);
        sb_u(o, v[i].a);
        sb_u(o, v[i].b);
        if (v[i].has_d)
            for (int c = 0; c < 3; c++) sb_fc(o, v[i].d_m[c]);
        else
            sb_none(o);
    }
}

void sb_evenements(sb_t *o, const ge_evenement_base *ev, size_t n)
{
    sb_u(o, n);
    for (size_t i = 0; i < n; i++) {
        const ge_evenement_base *e = &ev[i];
        sb_u(o, e->kind);
        sb_i(o, e->t.sec);
        sb_f(o, e->t.frac);
        sb_u(o, e->base);
        if (e->kind == GE_EV_ECARTEE || e->kind == GE_EV_NOUVELLE_POSITION)
            for (int c = 0; c < 3; c++) sb_fc(o, e->saut_m[c]);
        if (e->kind == GE_EV_NOUVELLE_POSITION)
            for (int c = 0; c < 3; c++) sb_fc(o, e->repere[c]);
    }
}

typedef struct {
    size_t e, base;
    double v[3];
} saut_t;

static bool h_avancer(tr_t *in, sb_t *out)
{
    size_t n = (size_t)tr_u(in), nl = (size_t)tr_u(in);
    if (in->err || n > 64 || nl > 4096) return false;
    size_t (*liens)[3] = case_alloc((nl + 1) * sizeof *liens);
    for (size_t q = 0; q < nl; q++)
        for (int z = 0; z < 3; z++) liens[q][z] = (size_t)tr_u(in);
    size_t nrep = (size_t)tr_u(in);
    if (in->err || nrep > 64) return false;
    double (*rep)[3] = case_alloc((nrep + 1) * sizeof *rep);
    for (size_t i = 0; i < nrep; i++)
        for (int c = 0; c < 3; c++) rep[i][c] = tr_f(in);
    ge_reglages_bases r;
    if (!tr_reglages_bases(in, &r)) return false;
    size_t n_bases = (size_t)tr_u(in);
    int64_t pas = tr_i(in);
    size_t nep = (size_t)tr_u(in);
    double bruit = tr_f(in);
    int64_t t0 = tr_i(in);
    double frac = tr_f(in);
    bool appliquer = tr_b(in);
    if (in->err) return false;
    size_t ns = (size_t)tr_u(in);
    if (in->err || ns > 64) return false;
    saut_t *sauts = case_alloc((ns + 1) * sizeof *sauts);
    for (size_t i = 0; i < ns; i++) {
        sauts[i].e = (size_t)tr_u(in);
        sauts[i].base = (size_t)tr_u(in);
        for (int c = 0; c < 3; c++) sauts[i].v[c] = tr_f(in);
    }
    if (in->err) return false;
    ge_surveillance_bases *s;
    if (ge_surveillance_bases_new(&s, n_bases, &r) != GC_OK) return false;
    const ge_reglages_bases *rr = ge_surveillance_bases_reglages(s);
    sb_f(out, rr->saut_m);
    sb_u(out, rr->liaisons_min);
    ge_variation *vs = case_alloc((nl + 1) * sizeof *vs);
    bool ok = true;
    for (size_t e = 0; e < nep && ok; e++) {
        size_t nv = 0;
        for (size_t q = 0; q < nl; q++) {
            uint64_t kind = tr_u(in);
            if (kind == 2) continue;
            ge_variation *v = &vs[nv++];
            *v = (ge_variation){.lien = liens[q][0], .a = liens[q][1], .b = liens[q][2], .has_d = kind == 0};
            if (kind != 0) continue;
            double sgn = (e + q) % 2 == 0 ? 1.0 : -1.0;
            double d[3] = {bruit * sgn, -0.5 * bruit * sgn, 0.3 * bruit * sgn};
            for (size_t z = 0; z < ns; z++)
                if (sauts[z].e == e)
                    for (int c = 0; c < 3; c++) {
                        if (v->b == sauts[z].base)
                            d[c] += sauts[z].v[c];
                        else if (v->a == sauts[z].base)
                            d[c] -= sauts[z].v[c];
                    }
            memcpy(v->d_m, d, sizeof d);
        }
        if (in->err) {
            ok = false;
            break;
        }
        /* Epoch::new(t0 + e·pas, frac). */
        ge_epoch t = ge_epoch_new(gc_wrap_add(t0, gc_wrap_mul((int64_t)e, pas)), frac);
        ge_evenement_base *ev;
        size_t nev;
        if (ge_surveillance_bases_avancer(s, t, vs, nv, (const double (*)[3])rep, nrep, &ev, &nev) != GC_OK) {
            ok = false;
            break;
        }
        sb_evenements(out, ev, nev);
        for (size_t i = 0; i < nev; i++)
            if (ev[i].kind == GE_EV_NOUVELLE_POSITION && appliquer) ge_surveillance_bases_position_appliquee(s, ev[i].base, t);
        free(ev);
        uint64_t flags = 0;
        for (size_t b = 0; b < n + 1; b++)
            if (ge_surveillance_bases_ecartee(s, b)) flags |= (uint64_t)1 << b;
        sb_u(out, flags);
    }
    if (ok) {
        const size_t z3[3] = {0, 1, 2};
        sb_b(out, ge_surveillance_bases_zone_ecartee(s, z3, 3));
        sb_b(out, ge_surveillance_bases_zone_ecartee(s, z3, 0));
    }
    ge_surveillance_bases_free(s);
    return ok && !in->err;
}

const handler_t BASES_HANDLERS[] = {{"bs_avancer", h_avancer}, {nullptr, nullptr}};
