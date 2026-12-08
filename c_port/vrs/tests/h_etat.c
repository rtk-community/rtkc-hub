/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Parité de l'état du moteur réseau (contrat 22, gv_etat) : heures ISO, JSON de serde_json et
 * bornage, maillage (bases, liaisons, triangles, témoins) au fil d'époques et d'événements
 * tirés, tuiles des rovers. Voir oracle-vrs/src/etat.rs. */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gc_test/harness.h"
#include "gnss_engine/ge_bases.h"
#include "gnss_engine/ge_models.h"
#include "gnss_engine/ge_netrtk.h"
#include "gnss_engine/ge_time.h"
#include "gnss_vrs/gv_etat.h"

#define FIXE "1970-01-01T00:00:00Z"

/* Chaîne `x…` en ge_string possédée. */
static bool tr_gs(tr_t *in, ge_string *o)
{
    size_t n;
    uint8_t *x = tr_x(in, &n);
    *o = (ge_string){0};
    if (in->err) return false;
    o->s = malloc(n + 1);
    if (!o->s) return false;
    if (n) memcpy(o->s, x, n);
    o->s[n] = 0;
    o->len = n;
    return true;
}

/* Chaîne `x…` dans un tableau fixe (faux si trop longue). */
static bool tr_fixe(tr_t *in, char *out, size_t cap)
{
    size_t n;
    uint8_t *x = tr_x(in, &n);
    if (in->err || n >= cap) return false;
    memcpy(out, x, n);
    out[n] = 0;
    return true;
}

static bool tr_of(tr_t *in, bool *has, double *v)
{
    *has = !tr_none(in);
    if (*has) *v = tr_f(in);
    return !in->err;
}

/* Sortie : heures du PC et charge mesurée remplacées, JSON complet (comme `etat_out`). */
bool h_etat_out(sb_t *o, gv_etat_reseau *e)
{
    snprintf(e->ecrit_le, sizeof e->ecrit_le, FIXE);
    snprintf(e->demarre_le, sizeof e->demarre_le, FIXE);
    e->charge.has_cpu_ms_par_s = e->charge.has_memoire_mio = false;
    ge_string j;
    if (gv_etat_json(e, &j) != GC_OK) return false;
    sb_x(o, j.s, j.len);
    ge_string_free(&j);
    return true;
}

static int cmp_x(const void *a, const void *b)
{
    const ge_string *x = a, *y = b;
    size_t n = x->len < y->len ? x->len : y->len;
    int c = n ? memcmp(x->s, y->s, n) : 0;
    return c ? c : (x->len > y->len) - (x->len < y->len);
}

/* `etat_out_sessions` : rovers sans session, triés par leur JSON, puis l'état sans rovers. */
bool h_etat_out_sessions(sb_t *o, gv_etat_reseau *e)
{
    size_t n = e->n_rovers;
    ge_string *v = calloc(n + 1, sizeof *v);
    if (!v) return false;
    bool ok = true;
    for (size_t i = 0; i < n && ok; i++) {
        e->rovers[i].session[0] = 0;
        ok = gv_rover_etat_json(&e->rovers[i], &v[i]) == GC_OK;
    }
    if (ok) {
        qsort(v, n, sizeof *v, cmp_x);
        sb_u(o, n);
        for (size_t i = 0; i < n; i++) sb_x(o, v[i].s, v[i].len);
    }
    for (size_t i = 0; i < n; i++) ge_string_free(&v[i]);
    free(v);
    free(e->rovers);
    e->rovers = nullptr;
    e->n_rovers = 0;
    return ok && h_etat_out(o, e);
}

static bool h_iso_utc(tr_t *in, sb_t *out)
{
    int64_t s = tr_i(in);
    char b[GV_ISO_MAX];
    gv_iso_utc(s, b);
    sb_x(out, b, strlen(b));
    return !in->err;
}

static bool rover_lire(tr_t *in, gv_rover_etat *r)
{
    if (!tr_fixe(in, r->session, sizeof r->session)) return false;
    r->mode = (gv_mode_rover)tr_u(in);
    r->has_tuile = !tr_none(in);
    if (r->has_tuile) r->tuile = (uint16_t)tr_u(in);
    r->regle = (gv_regle)tr_u(in);
    r->servi_par = (gv_servi_par)tr_u(in);
    if (!tr_fixe(in, r->depuis, sizeof r->depuis)) return false;
    r->has_fixe_annonce = !tr_none(in);
    if (r->has_fixe_annonce) r->fixe_annonce = tr_b(in);
    return !in->err && r->mode <= GV_ROVER_VBS && r->regle <= GV_REGLE_OUVERT && r->servi_par <= GV_SERVI_BASE_PROCHE;
}

/* L'état tiré par `etat_hasard`. */
static bool etat_lire(tr_t *in, gv_etat_reseau *e)
{
    *e = (gv_etat_reseau){0};
    if (!tr_fixe(in, e->moteur_nom, sizeof e->moteur_nom) ||
        !tr_fixe(in, e->moteur_version, sizeof e->moteur_version) ||
        !tr_fixe(in, e->demarre_le, sizeof e->demarre_le) || !tr_fixe(in, e->ecrit_le, sizeof e->ecrit_le))
        return false;
    e->has_epoque = !tr_none(in);
    if (e->has_epoque && !tr_fixe(in, e->epoque, sizeof e->epoque)) return false;
    e->has_cadence_s = !tr_none(in);
    if (e->has_cadence_s) e->cadence_s = tr_u(in);
    gv_reglages_etat *r = &e->reglages;
    r->mode = (gv_mode_etat)tr_u(in);
    tr_of(in, &r->has_tuile_km, &r->tuile_km);
    tr_of(in, &r->has_pente_max_cm, &r->pente_max_cm);
    tr_of(in, &r->has_refus_avant_renvoi_s, &r->refus_avant_renvoi_s);
    r->has_tuiles = !tr_none(in);
    if (r->has_tuiles) {
        r->tuiles.forme = (gv_forme_tuile)tr_u(in);
        tr_of(in, &r->tuiles.has_taille_km, &r->tuiles.taille_km);
        tr_of(in, &r->tuiles.has_taille_deg, &r->tuiles.taille_deg);
        r->tuiles.orientation_deg = tr_f(in);
    }
    size_t nb = (size_t)tr_u(in);
    if (in->err || nb > 100) return false;
    e->bases = calloc(nb + 1, sizeof *e->bases);
    if (!e->bases) return false;
    for (size_t k = 0; k < nb; k++) {
        gv_base_etat *b = &e->bases[e->n_bases++];
        bool nom_ok = tr_gs(in, &b->nom);
        b->lat = tr_f(in);
        b->lon = tr_f(in);
        b->dans_le_reseau = tr_b(in);
        b->etat = (gv_etat_base)tr_u(in);
        b->has_raison = !tr_none(in);
        if (b->has_raison && !tr_gs(in, &b->raison)) return false;
        b->has_raison_code = !tr_none(in);
        if (b->has_raison_code) b->raison_code = (gv_raison_base)tr_u(in);
        if (!nom_ok || !tr_fixe(in, b->depuis, sizeof b->depuis)) return false;
        b->liaisons = (size_t)tr_u(in);
        b->liaisons_fixees = (size_t)tr_u(in);
        b->has_position_proposee = !tr_none(in);
        if (b->has_position_proposee) {
            gv_position_proposee *p = &b->position_proposee;
            p->lat = tr_f(in);
            p->lon = tr_f(in);
            p->h = tr_f(in);
            p->ecart_cm = tr_f(in);
            p->has_repere = tr_b(in);
            p->has_point = !tr_none(in);
            if (p->has_point) p->point = (gv_point_antenne)tr_u(in);
            tr_of(in, &p->has_ecart_plan_cm, &p->ecart_plan_cm);
            tr_of(in, &p->has_ecart_h_cm, &p->ecart_h_cm);
        }
    }
    size_t nl = (size_t)tr_u(in);
    if (in->err || nl > 100) return false;
    e->liaisons = calloc(nl + 1, sizeof *e->liaisons);
    if (!e->liaisons) return false;
    for (size_t k = 0; k < nl; k++) {
        gv_liaison_etat *l = &e->liaisons[e->n_liaisons++];
        bool ab = tr_gs(in, &l->a) && tr_gs(in, &l->b);
        l->km = tr_f(in);
        l->fixee = tr_b(in);
        l->satellites_fixes = (size_t)tr_u(in);
        if (!ab || !tr_fixe(in, l->depuis, sizeof l->depuis)) return false;
    }
    size_t nt = (size_t)tr_u(in);
    if (in->err || nt > 100) return false;
    e->triangles = calloc(nt + 1, sizeof *e->triangles);
    if (!e->triangles) return false;
    for (size_t k = 0; k < nt; k++) {
        gv_triangle_etat *t = &e->triangles[e->n_triangles++];
        size_t q = (size_t)tr_u(in);
        if (in->err || q > 3) return false;
        for (size_t z = 0; z < q; z++) {
            t->n_bases = z + 1;
            if (!tr_gs(in, &t->bases[z])) return false;
        }
        t->ferme = tr_b(in);
        tr_of(in, &t->has_ecart, &t->ecart_max_cycles);
    }
    size_t nw = (size_t)tr_u(in);
    if (in->err || nw > 100) return false;
    for (size_t k = 0; k < nw; k++) {
        gv_temoin_etat t = {0};
        bool nom_ok = tr_gs(in, &t.nom);
        tr_of(in, &t.has_lat, &t.lat);
        tr_of(in, &t.has_lon, &t.lon);
        t.zone_retiree = tr_b(in);
        tr_of(in, &t.has_ecart_cm, &t.ecart_cm);
        bool ok = nom_ok && tr_fixe(in, t.depuis, sizeof t.depuis) && gv_etat_ajouter_temoin(e, &t) == GC_OK;
        gv_temoin_etat_free(&t);
        if (!ok) return false;
    }
    size_t ntu = (size_t)tr_u(in);
    if (in->err || ntu > 100) return false;
    e->tuiles = calloc(ntu + 1, sizeof *e->tuiles);
    if (!e->tuiles) return false;
    for (size_t k = 0; k < ntu; k++) {
        gv_tuile_etat *t = &e->tuiles[e->n_tuiles++];
        t->id = (uint16_t)tr_u(in);
        t->lat = tr_f(in);
        t->lon = tr_f(in);
        t->servie = tr_b(in);
        t->regle = (gv_regle)tr_u(in);
        size_t q = (size_t)tr_u(in);
        if (in->err || q > 3) return false;
        for (size_t z = 0; z < q; z++) {
            t->n_bases = z + 1;
            if (!tr_gs(in, &t->bases[z])) return false;
        }
        tr_of(in, &t->has_pente_cm, &t->pente_cm);
        t->abonnes = (size_t)tr_u(in);
        t->n_sommets = (size_t)tr_u(in);
        if (in->err || t->n_sommets > 6) return false;
        for (size_t z = 0; z < t->n_sommets; z++) {
            t->sommets[z][0] = tr_f(in);
            t->sommets[z][1] = tr_f(in);
        }
    }
    size_t nr = (size_t)tr_u(in);
    if (in->err || nr > 1000) return false;
    e->rovers = calloc(nr + 1, sizeof *e->rovers);
    if (!e->rovers) return false;
    for (size_t k = 0; k < nr; k++) {
        if (!rover_lire(in, &e->rovers[k])) return false;
        e->n_rovers = k + 1;
    }
    e->rovers_tronques = tr_u(in);
    e->charge.rovers = (size_t)tr_u(in);
    e->charge.flux_tuiles = (size_t)tr_u(in);
    e->charge.flux_personnels = (size_t)tr_u(in);
    tr_of(in, &e->charge.has_cpu_ms_par_s, &e->charge.cpu_ms_par_s);
    tr_of(in, &e->charge.has_memoire_mio, &e->charge.memoire_mio);
    return !in->err;
}

static bool h_etat_json(tr_t *in, sb_t *out)
{
    gv_etat_reseau e;
    bool ok = etat_lire(in, &e);
    size_t max = ok ? (size_t)tr_u(in) : 0;
    ok = ok && !in->err;
    if (ok) {
        ge_string j, err;
        int rc = gv_etat_borner(&e, max, &j, &err);
        if (rc == GC_OK) {
            sb_x(out, j.s, j.len);
            ge_string_free(&j);
        } else if (rc == GC_ERR_DOMAIN) {
            sb_tok(out, "E");
            sb_x(out, err.s, err.len);
            ge_string_free(&err);
        } else {
            ok = false;
        }
        sb_u(out, e.n_rovers);
        sb_u(out, e.rovers_tronques);
    }
    gv_etat_free(&e);
    return ok;
}

/* Le réseau tiré : n stations (nom, ECEF), réglages de surveillance. Noms gardés pour la durée
 * du cas (les ge_name du cœur les empruntent). */
typedef struct {
    ge_net_core core;
    bool has_core;
    ge_name *noms;
    size_t n;
} reseau_t;

static bool reseau_lire(tr_t *in, reseau_t *r, bool avec_cfg)
{
    *r = (reseau_t){0};
    size_t n = (size_t)tr_u(in);
    if (in->err || n == 0 || n > 64) return false;
    ge_net_station *st = case_alloc(n * sizeof *st);
    r->noms = case_alloc(n * sizeof *r->noms);
    r->n = n;
    for (size_t k = 0; k < n; k++) {
        size_t l;
        uint8_t *x = tr_x(in, &l);
        double m[3] = {tr_f(in), tr_f(in), tr_f(in)};
        if (in->err) return false;
        r->noms[k] = (ge_name){(const char *)x, l};
        ge_net_station_new(&st[k], (const char *)x, l, m);
    }
    ge_net_config cfg;
    ge_net_config_default(&cfg);
    if (avec_cfg) {
        cfg.max_link_km = tr_f(in);
        size_t ns = (size_t)tr_u(in);
        if (in->err || ns > 16) return false;
        ge_name *so = case_alloc((ns + 1) * sizeof *so);
        for (size_t k = 0; k < ns; k++) {
            size_t l;
            uint8_t *x = tr_x(in, &l);
            so[k] = (ge_name){(const char *)x, l};
        }
        size_t nl = (size_t)tr_u(in);
        if (in->err || nl > 16) return false;
        ge_name_pair *sl = case_alloc((nl + 1) * sizeof *sl);
        for (size_t k = 0; k < nl; k++) {
            size_t la, lb;
            uint8_t *a = tr_x(in, &la);
            uint8_t *b = tr_x(in, &lb);
            sl[k] = (ge_name_pair){{(const char *)a, la}, {(const char *)b, lb}};
        }
        cfg.surveillance_only = so;
        cfg.n_surveillance_only = ns;
        cfg.surveillance_links = sl;
        cfg.n_surveillance_links = nl;
    }
    if (in->err || ge_net_core_new(&r->core, &cfg, st, n) != GC_OK) return false;
    r->has_core = true;
    return true;
}

static void reseau_free(reseau_t *r)
{
    if (r->has_core) ge_net_core_free(&r->core);
}

static bool h_etat_maillage(tr_t *in, sb_t *out)
{
    reseau_t rs;
    if (!reseau_lire(in, &rs, true)) {
        reseau_free(&rs);
        return false;
    }
    const ge_net_core *core = &rs.core;
    size_t n = rs.n;
    double (*reperes)[3] = case_alloc(n * sizeof *reperes);
    for (size_t k = 0; k < n; k++) memcpy(reperes[k], core->stations[k].marker, sizeof reperes[k]);
    ge_reglages_bases rb;
    ge_reglages_bases_default(&rb);
    rb.liaisons_min = 2;
    ge_surveillance_bases *surv = nullptr;
    gv_suivi *suivi = nullptr;
    bool ok = ge_surveillance_bases_new(&surv, n, &rb) == GC_OK && gv_suivi_nouveau(&suivi) == GC_OK;
    sb_u(out, core->n_links);
    sb_u(out, core->n_triangles);
    size_t pas = (size_t)tr_u(in);
    int64_t t = tr_i(in);
    ok = ok && !in->err && pas <= 100;
    for (size_t p = 0; p < pas && ok; p++) {
        t = tr_i(in);
        ge_epoch te = ge_epoch_new(t, 0.0);
        uint64_t saut = tr_u(in);
        size_t base = (size_t)tr_u(in);
        (void)tr_f(in);
        ge_evenement_base *evs = nullptr;
        size_t nev = 0;
        if (saut != 0) {
            ge_variation *v = case_alloc((core->n_links + 1) * sizeof *v);
            for (size_t k = 0; k < core->n_links; k++) {
                v[k] = (ge_variation){k, core->links[k].a, core->links[k].b, false, {0, 0, 0}};
                if (!tr_none(in)) {
                    v[k].has_d = true;
                    v[k].d_m[2] = tr_f(in);
                }
            }
            ok = ge_surveillance_bases_avancer(surv, te, v, core->n_links, (const double (*)[3])reperes, n, &evs,
                                               &nev) == GC_OK;
            if (!ok) break;
        }
        (void)base;
        size_t nf = (size_t)tr_u(in);
        if (in->err || nf > 10) {
            free(evs);
            ok = false;
            break;
        }
        ge_evenement_base *tous = case_alloc((nev + nf + 1) * sizeof *tous);
        if (nev) memcpy(tous, evs, nev * sizeof *evs);
        free(evs);
        for (size_t k = 0; k < nf; k++) {
            ge_evenement_base *e = &tous[nev + k];
            *e = (ge_evenement_base){0};
            e->kind = (ge_evenement_kind)tr_u(in);
            e->base = (size_t)tr_u(in);
            int64_t ts = tr_i(in);
            double fr = tr_f(in);
            e->t = ge_epoch_new(ts, fr);
            for (int z = 0; z < 3; z++) e->saut_m[z] = tr_f(in);
            for (int z = 0; z < 3; z++) e->repere[z] = tr_f(in);
        }
        bool aut = tr_b(in);
        sb_u(out, nev + nf);
        for (size_t k = 0; k < nev + nf && ok; k++) ok = gv_suivi_noter_base(suivi, &tous[k], rs.noms, n, aut) == GC_OK;
        ge_net_epoch ep = {0};
        bool has_ep = !tr_none(in);
        if (has_ep) {
            ep.n_links = (size_t)tr_u(in);
            if (in->err || ep.n_links > 1000) {
                ok = false;
                break;
            }
            ep.links = case_alloc((ep.n_links + 1) * sizeof *ep.links);
            for (size_t k = 0; k < ep.n_links; k++) {
                ep.links[k] = (ge_link_epoch){0};
                ep.links[k].link = (size_t)tr_u(in);
                ep.links[k].n_nl = (size_t)tr_u(in);
            }
            ep.n_failures = (size_t)tr_u(in);
            if (in->err || ep.n_failures > 1000) {
                ok = false;
                break;
            }
            ep.failures = case_alloc((ep.n_failures + 1) * sizeof *ep.failures);
            for (size_t k = 0; k < ep.n_failures; k++) {
                ep.failures[k] = (ge_closure_failure){0};
                ep.failures[k].triangle = (size_t)tr_u(in);
                ep.failures[k].misclosure = tr_i(in);
            }
        }
        size_t nm = (size_t)tr_u(in);
        if (in->err || nm > 100) {
            ok = false;
            break;
        }
        bool *muettes = case_alloc((nm + 1) * sizeof *muettes);
        for (size_t k = 0; k < nm; k++) muettes[k] = tr_b(in);
        bool avec_surv = tr_b(in);
        gv_entree_reseau en = {core, has_ep ? &ep : nullptr, avec_surv ? surv : nullptr, muettes, nm, t};
        if (tr_b(in)) {
            ok = gv_suivi_observer(suivi, &en) == GC_OK;
            continue;
        }
        gv_maillage m;
        if (gv_suivi_maillage(suivi, &en, &m) != GC_OK) {
            ok = false;
            break;
        }
        gv_reglages_etat rg = {.mode = GV_MODE_VRS_TUILES,
                               .has_pente_max_cm = true,
                               .pente_max_cm = 2.0,
                               .has_refus_avant_renvoi_s = true,
                               .refus_avant_renvoi_s = 3.0,
                               .has_tuiles = true};
        gv_geometrie_grille_degres(&rg.tuiles);
        gv_etat_reseau e;
        gv_suivi_etat(suivi, true, t, &rg, &m, &e);
        size_t nw = (size_t)tr_u(in);
        ok = !in->err && nw <= 10;
        for (size_t k = 0; k < nw && ok; k++) {
            size_t l;
            uint8_t *nom = tr_x(in, &l);
            double pos[3];
            bool has_pos = !tr_none(in);
            if (has_pos)
                for (int z = 0; z < 3; z++) pos[z] = tr_f(in);
            bool zone = tr_b(in);
            bool has_ec;
            double ec = 0;
            tr_of(in, &has_ec, &ec);
            gv_temoin_etat te2;
            ok = !in->err && gv_suivi_temoin(suivi, (const char *)nom, l, has_pos ? pos : nullptr, zone, has_ec, ec, t,
                                             &te2) == GC_OK;
            if (ok) ok = gv_etat_ajouter_temoin(&e, &te2) == GC_OK;
            gv_temoin_etat_free(&te2);
        }
        ok = ok && h_etat_out(out, &e);
        gv_etat_free(&e);
    }
    gv_suivi_free(suivi);
    ge_surveillance_bases_free(surv);
    reseau_free(&rs);
    return ok && !in->err;
}

static bool h_etat_rovers(tr_t *in, sb_t *out)
{
    reseau_t rs = {0};
    bool avec_core = tr_b(in);
    if (avec_core && !reseau_lire(in, &rs, false)) {
        reseau_free(&rs);
        return false;
    }
    size_t nr = (size_t)tr_u(in);
    if (in->err || nr > 100) {
        reseau_free(&rs);
        return false;
    }
    gv_rover_vu *rv = case_alloc((nr + 1) * sizeof *rv);
    for (size_t k = 0; k < nr; k++) {
        gv_rover_vu *r = &rv[k];
        *r = (gv_rover_vu){0};
        if (!tr_fixe(in, r->session, sizeof r->session)) break;
        r->mode = (gv_mode_rover)tr_u(in);
        r->has_tuile = !tr_none(in);
        if (r->has_tuile) {
            r->tuile_id = (uint16_t)tr_u(in);
            r->tuile_lat = tr_f(in);
            r->tuile_lon = tr_f(in);
        }
        r->regle = (gv_regle)tr_u(in);
        r->servi_par = (gv_servi_par)tr_u(in);
        r->servi = tr_b(in);
        r->depuis = tr_i(in);
        r->has_fixe_annonce = !tr_none(in);
        if (r->has_fixe_annonce) r->fixe_annonce = tr_b(in);
        r->has_triangle = !tr_none(in);
        if (r->has_triangle) r->triangle = (size_t)tr_u(in);
    }
    bool ok = !in->err;
    gv_suivi *suivi = nullptr;
    ok = ok && gv_suivi_nouveau(&suivi) == GC_OK;
    if (ok) {
        gv_reglages_etat rg = {.mode = GV_MODE_TUILES, .has_tuiles = true};
        gv_geometrie_grille_degres(&rg.tuiles);
        gv_etat_reseau e;
        gv_suivi_etat(suivi, false, 0, &rg, nullptr, &e);
        ok = gv_tuiles_des_rovers(rv, nr, avec_core ? &rs.core : nullptr, &e.tuiles, &e.n_tuiles) == GC_OK &&
             gv_rovers_etat(rv, nr, &e.rovers) == GC_OK;
        if (ok) e.n_rovers = nr;
        ok = ok && h_etat_out(out, &e);
        gv_etat_free(&e);
    }
    gv_suivi_free(suivi);
    reseau_free(&rs);
    return ok;
}

const handler_t ETAT_HANDLERS[] = {{"gv_iso_utc", h_iso_utc},
                                   {"gv_etat_json", h_etat_json},
                                   {"gv_etat_maillage", h_etat_maillage},
                                   {"gv_etat_rovers", h_etat_rovers},
                                   {nullptr, nullptr}};
