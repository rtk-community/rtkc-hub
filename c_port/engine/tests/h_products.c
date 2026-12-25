/* Parité de gnss_engine::products (lot 2c). */
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ge_test/eng.h"
#include "gnss_engine/ge_products.h"

#define CREATED 1793000000.5

static void sb_str(sb_t *o, const ge_string *s) { sb_x(o, s->s, s->len); }

static int cmp_key(ge_ant_key a, ge_ant_key b)
{
    if (a.sys != b.sys) return a.sys < b.sys ? -1 : 1;
    return a.band < b.band ? -1 : a.band > b.band;
}

/* Modèle d'antenne au format `antenna_in` de l'oracle (clés triées). */
void sb_antenna(sb_t *o, const ge_antenna_model *a)
{
    sb_str(o, &a->name);
    size_t n = a->n_pco;
    const ge_ant_pco **p = case_alloc((n + 1) * sizeof *p);
    for (size_t i = 0; i < n; i++) p[i] = &a->pco[i];
    for (size_t i = 1; i < n; i++)
        for (size_t j = i; j > 0 && cmp_key(p[j - 1]->key, p[j]->key) > 0; j--) {
            const ge_ant_pco *x = p[j];
            p[j] = p[j - 1];
            p[j - 1] = x;
        }
    sb_u(o, n);
    for (size_t i = 0; i < n; i++) {
        sb_u(o, p[i]->key.sys);
        sb_u(o, p[i]->key.band);
        for (int k = 0; k < 3; k++) sb_f(o, p[i]->v[k]);
    }
    for (int k = 0; k < 3; k++) sb_f(o, a->zen[k]);
    sb_f(o, a->dazi);
    n = a->n_pcv;
    const ge_ant_pcv **q = case_alloc((n + 1) * sizeof *q);
    for (size_t i = 0; i < n; i++) q[i] = &a->pcv[i];
    for (size_t i = 1; i < n; i++)
        for (size_t j = i; j > 0 && cmp_key(q[j - 1]->key, q[j]->key) > 0; j--) {
            const ge_ant_pcv *x = q[j];
            q[j] = q[j - 1];
            q[j - 1] = x;
        }
    sb_u(o, n);
    for (size_t i = 0; i < n; i++) {
        sb_u(o, q[i]->key.sys);
        sb_u(o, q[i]->key.band);
        sb_u(o, q[i]->noazi.n);
        for (size_t k = 0; k < q[i]->noazi.n; k++) sb_f(o, q[i]->noazi.v[k]);
        sb_u(o, q[i]->n_azi);
        for (size_t r = 0; r < q[i]->n_azi; r++) {
            sb_u(o, q[i]->azi[r].n);
            for (size_t k = 0; k < q[i]->azi[r].n; k++) sb_f(o, q[i]->azi[r].v[k]);
        }
    }
}

static void sb_err(sb_t *o, const ge_string *e)
{
    sb_tok(o, "E");
    sb_str(o, e);
}

static int cmp_types(const void *a, const void *b)
{
    return (int)((const ge_obs_types *)a)->sys - (int)((const ge_obs_types *)b)->sys;
}
static int cmp_glo(const void *a, const void *b)
{
    return gc_sat_cmp(((const ge_glo_channel *)a)->sat, ((const ge_glo_channel *)b)->sat);
}

static void header_out(sb_t *o, const ge_rinex_obs_header *h)
{
    sb_f(o, h->version);
    sb_str(o, &h->marker);
    sb_str(o, &h->receiver_type);
    sb_str(o, &h->antenna_type);
    sb_str(o, &h->antenna_serial);
    if (h->has_approx_xyz)
        sb_v3(o, h->approx_xyz);
    else
        sb_none(o);
    sb_v3(o, h->antenna_delta_hen);
    sb_of(o, h->has_interval, h->interval);
    ge_obs_types *t = case_alloc((h->n_obs_types + 1) * sizeof *t);
    if (h->n_obs_types) memcpy(t, h->obs_types, h->n_obs_types * sizeof *t);
    qsort(t, h->n_obs_types, sizeof *t, cmp_types);
    sb_u(o, h->n_obs_types);
    for (size_t i = 0; i < h->n_obs_types; i++) {
        sb_u(o, (uint64_t)t[i].sys);
        sb_u(o, t[i].n);
        for (size_t k = 0; k < t[i].n; k++) sb_str(o, &t[i].types[k]);
    }
    ge_glo_channel *c = case_alloc((h->n_glo_channels + 1) * sizeof *c);
    if (h->n_glo_channels) memcpy(c, h->glo_channels, h->n_glo_channels * sizeof *c);
    qsort(c, h->n_glo_channels, sizeof *c, cmp_glo);
    sb_u(o, h->n_glo_channels);
    for (size_t i = 0; i < h->n_glo_channels; i++) {
        sb_u(o, (uint64_t)c[i].sat.sys);
        sb_u(o, c[i].sat.prn);
        sb_i(o, c[i].channel);
    }
}

static bool h_obs(tr_t *in, sb_t *out)
{
    size_t n;
    const char *text = (const char *)tr_x(in, &n);
    ge_rinex_obs r;
    ge_string err;
    int rc = ge_parse_rinex_obs(text, n, &r, &err);
    if (rc == GC_ERR_DOMAIN) {
        sb_err(out, &err);
        ge_string_free(&err);
        return true;
    }
    if (rc != GC_OK) return false;
    header_out(out, &r.header);
    sb_u(out, r.n_epochs);
    for (size_t i = 0; i < r.n_epochs; i++) sb_epoch_obs(out, &r.epochs[i]);
    ge_string back = {0};
    bool ok = ge_write_rinex_obs_dated(&r.header, r.epochs, r.n_epochs, CREATED, &back) == GC_OK;
    if (ok) sb_str(out, &back);
    ge_string_free(&back);
    ge_rinex_obs_header hh;
    ok = ok && ge_rinex_obs_header_clone(&hh, &r.header) == GC_OK;
    if (ok) {
        ge_string s = {0};
        ok = ge_add_glo_channels(&hh, r.epochs, r.n_epochs) == GC_OK;
        for (size_t i = 0; ok && i < r.n_epochs; i++) ok = ge_rinex_obs_epoch(&hh, &r.epochs[i], &s) == GC_OK;
        if (ok) sb_str(out, &s);
        ge_string_free(&s);
        ge_rinex_obs_header_free(&hh);
    }
    ge_rinex_obs_free(&r);
    return ok;
}

static bool set_str(ge_string *s, tr_t *in)
{
    size_t n;
    uint8_t *p = tr_x(in, &n);
    s->s = nullptr;
    s->len = 0;
    if (!n) return true;
    s->s = malloc(n + 1);
    if (!s->s) return false;
    memcpy(s->s, p, n);
    s->s[n] = 0;
    s->len = n;
    return true;
}

static bool h_obs_write(tr_t *in, sb_t *out)
{
    double created = tr_f(in);
    ge_rinex_obs_header h;
    memset(&h, 0, sizeof h);
    h.version = tr_f(in);
    bool ok = set_str(&h.marker, in) && set_str(&h.receiver_type, in) && set_str(&h.antenna_type, in) &&
              set_str(&h.antenna_serial, in);
    if (!tr_none(in)) {
        h.has_approx_xyz = true;
        tr_v3(in, h.approx_xyz);
    }
    tr_v3(in, h.antenna_delta_hen);
    if (!tr_none(in)) {
        h.has_interval = true;
        h.interval = tr_f(in);
    }
    size_t ns = (size_t)tr_u(in);
    for (size_t i = 0; ok && i < ns && !in->err; i++) {
        gc_constellation sys = tr_sys(in);
        size_t nt = (size_t)tr_u(in);
        ok = ge_rinex_obs_header_add_sys(&h, sys) == GC_OK;
        for (size_t k = 0; ok && k < nt && !in->err; k++) {
            size_t tn;
            const char *t = (const char *)tr_x(in, &tn);
            ok = ge_rinex_obs_header_add_type(&h, sys, t, tn) == GC_OK;
        }
    }
    size_t nc = (size_t)tr_u(in);
    for (size_t i = 0; ok && i < nc && !in->err; i++) {
        gc_sat s = {GC_GLONASS, (uint8_t)tr_u(in)};
        ok = ge_rinex_obs_header_set_glo(&h, s, (int8_t)tr_i(in)) == GC_OK;
    }
    ok = ok && set_str(&h.program, in) && set_str(&h.agency, in);
    size_t ne = (size_t)tr_u(in);
    ge_epoch_obs *e = case_alloc((ne + 1) * sizeof *e);
    size_t got = 0;
    for (; ok && got < ne && !in->err; got++) ok = tr_epoch_obs(in, &e[got]);
    ge_string s = {0};
    if (ok && ge_write_rinex_obs_dated(&h, e, ne, created, &s) == GC_OK)
        sb_str(out, &s);
    else
        ok = false;
    ge_string_free(&s);
    if (ok && ge_rinex_obs_header_text(&h, nullptr, &s) == GC_OK) {
        /* Ligne PGM (horloge du système) retirée ; lignes jointes par '\n'. */
        bool first;
        size_t a;
        /* Construction directe de la chaîne jointe. */
        char *j = case_alloc(s.len + 1);
        size_t jn = 0;
        first = true;
        a = 0;
        while (a < s.len) {
            const char *nl = memchr(s.s + a, '\n', s.len - a);
            size_t b = nl ? (size_t)(nl - s.s) : s.len;
            static const char lab[] = "PGM / RUN BY / DATE";
            size_t ll = b - a, lb = sizeof lab - 1;
            if (!(ll >= lb && memcmp(s.s + b - lb, lab, lb) == 0)) {
                if (!first) j[jn++] = '\n';
                memcpy(j + jn, s.s + a, ll);
                jn += ll;
                first = false;
            }
            a = nl ? b + 1 : s.len;
        }
        sb_x(out, j, jn);
    } else {
        ok = false;
    }
    ge_string_free(&s);
    for (size_t i = 0; i < got; i++) ge_epoch_obs_free(&e[i]);
    ge_rinex_obs_header_free(&h);
    return ok;
}

void sb_eph(sb_t *o, const ge_ephemeris *e)
{
    if (!e->glonass) {
        const ge_kepler_eph *k = &e->k;
        sb_u(o, 0);
        sb_u(o, (uint64_t)k->sat.sys);
        sb_u(o, k->sat.prn);
        sb_u(o, (uint64_t)k->source);
        sb_u(o, k->iode);
        sb_u(o, k->iodc);
        sb_i(o, k->toe.sec);
        sb_fc(o, k->toe.frac);
        sb_i(o, k->toc.sec);
        sb_fc(o, k->toc.frac);
        double v[20] = {k->sqrt_a, k->e,   k->i0,  k->omega0, k->omega,  k->m0,     k->delta_n,
                        k->omega_dot, k->idot, k->cuc, k->cus,    k->crc,    k->crs,    k->cic,
                        k->cis,    k->af0, k->af1, k->af2,    k->tgd[0], k->tgd[1]};
        for (int i = 0; i < 20; i++) sb_fc(o, v[i]);
        sb_u(o, k->ura_index);
        sb_u(o, k->health);
        sb_b(o, k->healthy);
    } else {
        const ge_glo_eph *g = &e->g;
        sb_u(o, 1);
        sb_u(o, g->sat.prn);
        sb_i(o, g->channel);
        sb_u(o, g->iode);
        sb_i(o, g->toe.sec);
        sb_fc(o, g->toe.frac);
        sb_v3(o, g->pos);
        sb_v3(o, g->vel);
        sb_v3(o, g->acc);
        sb_fc(o, g->taun);
        sb_fc(o, g->gamn);
        sb_fc(o, g->dtaun);
        sb_u(o, g->age_days);
        sb_b(o, g->healthy);
    }
}

void sb_nav(sb_t *o, const ge_nav_store *nav)
{
    size_t total = 0;
    (void)ge_nav_store_sats(nav, nullptr, 0, &total);
    gc_sat *s = case_alloc((total + 1) * sizeof *s);
    size_t n = ge_nav_store_sats(nav, s, total, &total);
    sb_u(o, n);
    for (size_t i = 0; i < n; i++) {
        size_t k = 0;
        while (ge_nav_store_all(nav, s[i], k)) k++;
        sb_u(o, k);
        for (size_t j = 0; j < k; j++) sb_eph(o, ge_nav_store_all(nav, s[i], j));
    }
}

/* Vérifier et compter chaque valeur C avant de rétablir les seuls champs
 * historiques pour la comparaison intégrale des octets avec l'oracle. */
static bool nav_d19(char buf[32], double v)
{
    if (snprintf(buf, 32, "%19.12E", v) != 19 || buf[15] != 'E') return false;
    buf[15] = 'D';
    return true;
}

static bool nav_remettre(char *p, double valeur, double ancienne)
{
    char champ[32];
    if (!nav_d19(champ, valeur) || memcmp(p, champ, 19) || !nav_d19(champ, ancienne)) return false;
    memcpy(p, champ, 19);
    return true;
}

static bool nav_parite(const ge_nav_store *st, ge_rinex_version ver, ge_string *s)
{
    char *p = strstr(s->s, "END OF HEADER");
    if (!p || !(p = strchr(p, '\n'))) return false;
    char *dest = ++p;
    size_t ns = 0;
    (void)ge_nav_store_sats(st, nullptr, 0, &ns);
    gc_sat *sats = case_alloc((ns + 1) * sizeof *sats);
    (void)ge_nav_store_sats(st, sats, ns, &ns);
    for (size_t i = 0; i < ns; i++) {
        size_t n = 0;
        while (ge_nav_store_all(st, sats[i], n)) n++;
        const ge_ephemeris **ep = case_alloc((n + 1) * sizeof *ep);
        for (size_t j = 0; j < n; j++) {
            size_t k = j;
            const ge_ephemeris *e = ge_nav_store_all(st, sats[i], j);
            while (k && ge_epoch_diff(ge_eph_toe(ep[k - 1]), ge_eph_toe(e)) > 0) {
                ep[k] = ep[k - 1];
                k--;
            }
            ep[k] = e;
        }
        for (size_t j = 0; j < n; j++) {
            const ge_ephemeris *e = ep[j];
            int suite = e->glonass ? (ver == GE_RINEX_V304 ? 3 : 4) : 7;
            for (int l = ver == GE_RINEX_V402 ? -1 : 0; l <= suite; l++) {
                char *fin = strchr(p, '\n');
                if (!fin) return false;
                size_t len = (size_t)(fin - p) + 1;
                if (l == 6 && sats[i].sys == GC_GALILEO) {
                    unsigned h = e->k.health;
                    unsigned bits = e->k.source == GE_SRC_GAL_FNAV ? (h % 8) * 8 : h % 8 + (h / 8 % 8) * 64;
                    if (len < 43 || !nav_remettre(p + 23, bits, h)) return false;
                    c_ok();
                }
                if (e->glonass && l == 0) {
                    double utc = ge_epoch_to_unix_utc(e->g.toe, nullptr);
                    double t = fmod(utc + 4 * 86400.0, 604800.0);
                    if (t < 0) t += 604800.0;
                    if (len < 81 || !nav_remettre(p + 61, t, ge_epoch_to_glonass_tod(e->g.toe, nullptr))) return false;
                    c_ok();
                }
                if (e->glonass && l == 4 && ver == GE_RINEX_V305) {
                    char champ[32];
                    if (len != 81 || strspn(p, " ") < 23 || !nav_d19(champ, e->g.dtaun) ||
                        memcmp(p + 23, champ, 19) || memcmp(p + 42, " 1.500000000000D+01", 19) ||
                        strspn(p + 61, " ") != 19) return false;
                    c_ok();
                } else {
                    memmove(dest, p, len);
                    dest += len;
                }
                p = fin + 1;
            }
        }
    }
    if (p != s->s + s->len) return false;
    s->len = (size_t)(dest - s->s);
    *dest = '\0';
    return true;
}

static bool h_nav(tr_t *in, sb_t *out)
{
    ge_rinex_version ver = (ge_rinex_version)tr_u(in);
    double created = tr_f(in);
    size_t n = (size_t)tr_u(in);
    ge_nav_store st;
    ge_nav_store_unbounded(&st);
    bool ok = true;
    for (size_t i = 0; i < n && !in->err; i++) {
        ge_ephemeris e;
        tr_eph(in, &e);
        bool added;
        ok = ok && ge_nav_store_insert(&st, &e, &added) == GC_OK;
    }
    size_t tn;
    const char *text = (const char *)tr_x(in, &tn);
    ge_string s = {0};
    if (ok && ge_write_rinex_nav_dated(&st, ver, created, &s) == GC_OK && nav_parite(&st, ver, &s))
        sb_str(out, &s);
    else
        ok = false;
    ge_string_free(&s);
    ge_nav_store nav2;
    ge_nav_store_new(&nav2);
    size_t added = 0;
    ge_string err;
    int rc = ge_parse_rinex_nav(text, tn, &nav2, &added, &err);
    if (rc == GC_ERR_DOMAIN) {
        sb_err(out, &err);
        ge_string_free(&err);
    } else if (rc == GC_OK) {
        sb_u(out, added);
        sb_nav(out, &nav2);
    } else {
        ok = false;
    }
    ge_nav_store_free(&nav2);
    ge_nav_store_free(&st);
    return ok;
}

static gc_sat tr_sat(tr_t *in)
{
    gc_sat s;
    s.sys = tr_sys(in);
    s.prn = (uint8_t)tr_u(in);
    return s;
}

static int cmp_osb(const void *pa, const void *pb)
{
    const ge_osb_series *a = *(const ge_osb_series *const *)pa, *b = *(const ge_osb_series *const *)pb;
    int c = gc_sat_cmp(a->sat, b->sat);
    if (c) return c;
    c = gc_signal_cmp(a->sig, b->sig);
    if (c) return c;
    return (int)a->phase - (int)b->phase;
}

static bool h_sp3(tr_t *in, sb_t *out)
{
    double dt = tr_f(in);
    size_t ne = (size_t)tr_u(in);
    ge_sp3_epoch *se = case_alloc((ne + 1) * sizeof *se);
    for (size_t i = 0; i < ne && !in->err; i++) {
        se[i].t = tr_epoch(in);
        se[i].n = (size_t)tr_u(in);
        ge_sp3_sat_value *v = case_alloc((se[i].n + 1) * sizeof *v);
        for (size_t k = 0; k < se[i].n && !in->err; k++) {
            v[k].sat = tr_sat(in);
            tr_v3(in, v[k].pos);
            v[k].has_clk = !tr_none(in);
            v[k].clk = v[k].has_clk ? tr_f(in) : 0.0;
        }
        se[i].v = v;
    }
    size_t nc = (size_t)tr_u(in);
    ge_clk_epoch *ce = case_alloc((nc + 1) * sizeof *ce);
    for (size_t i = 0; i < nc && !in->err; i++) {
        ce[i].t = tr_epoch(in);
        ce[i].n = (size_t)tr_u(in);
        ge_clk_sat_value *v = case_alloc((ce[i].n + 1) * sizeof *v);
        for (size_t k = 0; k < ce[i].n && !in->err; k++) {
            v[k].sat = tr_sat(in);
            v[k].bias = tr_f(in);
        }
        ce[i].v = v;
    }
    size_t no = (size_t)tr_u(in);
    ge_osb_value *ov = case_alloc((no + 1) * sizeof *ov);
    for (size_t i = 0; i < no && !in->err; i++) {
        ov[i].sat = tr_sat(in);
        ov[i].sig.band = (uint8_t)tr_u(in);
        ov[i].sig.attr = (uint32_t)tr_u(in);
        ov[i].phase = tr_b(in);
        ov[i].ns = tr_f(in);
    }
    ge_epoch start = tr_epoch(in), bend = tr_epoch(in);
    size_t n1, n2, n3;
    const char *t1 = (const char *)tr_x(in, &n1), *t2 = (const char *)tr_x(in, &n2), *t3 = (const char *)tr_x(in, &n3);
    ge_string s = {0};
    if (ge_write_sp3(se, ne, dt, &s) != GC_OK) return false;
    sb_str(out, &s);
    ge_string_free(&s);
    if (ge_write_clk(ce, nc, &s) != GC_OK) return false;
    sb_str(out, &s);
    ge_string_free(&s);
    if (ge_write_bia(ov, no, start, bend, &s) != GC_OK) return false;
    sb_str(out, &s);
    ge_string_free(&s);
    ge_sp3 sp;
    ge_string err;
    int rc = ge_parse_sp3(t1, n1, &sp, &err);
    if (rc == GC_ERR_DOMAIN) {
        sb_err(out, &err);
        ge_string_free(&err);
        return true;
    }
    if (rc != GC_OK) return false;
    sb_str(out, &sp.agency);
    sb_str(out, &sp.coord_sys);
    sb_str(out, &sp.time_sys);
    sb_fc(out, sp.interval);
    const ge_sp3_series **ss = case_alloc((sp.n_sats + 1) * sizeof *ss);
    for (size_t i = 0; i < sp.n_sats; i++) ss[i] = &sp.sats[i];
    for (size_t i = 1; i < sp.n_sats; i++)
        for (size_t j = i; j > 0 && gc_sat_cmp(ss[j - 1]->sat, ss[j]->sat) > 0; j--) {
            const ge_sp3_series *x = ss[j];
            ss[j] = ss[j - 1];
            ss[j - 1] = x;
        }
    sb_u(out, sp.n_sats);
    for (size_t i = 0; i < sp.n_sats; i++) {
        sb_u(out, (uint64_t)ss[i]->sat.sys);
        sb_u(out, ss[i]->sat.prn);
        sb_u(out, ss[i]->n);
        for (size_t k = 0; k < ss[i]->n; k++) {
            const ge_sp3_point *p = &ss[i]->v[k];
            sb_i(out, p->t.sec);
            sb_fc(out, p->t.frac);
            sb_v3(out, p->pos);
            if (p->has_clk)
                sb_fc(out, p->clk);
            else
                sb_none(out);
        }
    }
    ge_clock_file clk;
    ge_bias_file bia;
    bool ok = ge_parse_clk(t2, n2, &clk) == GC_OK;
    if (!ok) {
        ge_sp3_free(&sp);
        return false;
    }
    const ge_clk_series **cs = case_alloc((clk.n_sats + 1) * sizeof *cs);
    for (size_t i = 0; i < clk.n_sats; i++) cs[i] = &clk.sats[i];
    for (size_t i = 1; i < clk.n_sats; i++)
        for (size_t j = i; j > 0 && gc_sat_cmp(cs[j - 1]->sat, cs[j]->sat) > 0; j--) {
            const ge_clk_series *x = cs[j];
            cs[j] = cs[j - 1];
            cs[j - 1] = x;
        }
    sb_u(out, clk.n_sats);
    for (size_t i = 0; i < clk.n_sats; i++) {
        sb_u(out, (uint64_t)cs[i]->sat.sys);
        sb_u(out, cs[i]->sat.prn);
        sb_u(out, cs[i]->n);
        for (size_t k = 0; k < cs[i]->n; k++) {
            sb_i(out, cs[i]->v[k].t.sec);
            sb_fc(out, cs[i]->v[k].t.frac);
            sb_fc(out, cs[i]->v[k].bias);
        }
    }
    if (ge_parse_bia(t3, n3, &bia) != GC_OK) {
        ge_sp3_free(&sp);
        ge_clock_file_free(&clk);
        return false;
    }
    const ge_osb_series **bs = case_alloc((bia.n + 1) * sizeof *bs);
    for (size_t i = 0; i < bia.n; i++) bs[i] = &bia.osb[i];
    qsort(bs, bia.n, sizeof *bs, cmp_osb);
    sb_u(out, bia.n);
    for (size_t i = 0; i < bia.n; i++) {
        sb_u(out, (uint64_t)bs[i]->sat.sys);
        sb_u(out, bs[i]->sat.prn);
        sb_u(out, bs[i]->sig.band);
        sb_u(out, bs[i]->sig.attr);
        sb_b(out, bs[i]->phase);
        sb_u(out, bs[i]->n);
        for (size_t k = 0; k < bs[i]->n; k++) {
            sb_i(out, bs[i]->v[k].start.sec);
            sb_fc(out, bs[i]->v[k].start.frac);
            sb_i(out, bs[i]->v[k].end.sec);
            sb_fc(out, bs[i]->v[k].end.frac);
            sb_fc(out, bs[i]->v[k].value);
        }
    }
    bool use_clk = tr_b(in), use_bia = tr_b(in);
    ge_precise_provider pp = {&sp, use_clk ? &clk : nullptr, use_bia ? &bia : nullptr, nullptr, nullptr,
                              (size_t)tr_u(in)};
    ge_sat_provider p = ge_precise_provider_as(&pp);
    size_t nq = (size_t)tr_u(in);
    for (size_t q = 0; q < nq && !in->err; q++) {
        gc_sat s2 = tr_sat(in);
        ge_epoch t = tr_epoch(in);
        gc_signal sig = {(uint8_t)tr_u(in), (uint32_t)tr_u(in)};
        ge_sat_state st;
        int r = ge_provider_sat_state(&p, s2, t, &st);
        sb_state(out, r, &st);
        double v;
        r = ge_provider_code_bias(&p, s2, sig, t, &v);
        sb_of(out, r == GC_OK, v);
        bool integer;
        if (ge_provider_phase_bias(&p, s2, sig, t, &v, &integer) == GC_OK) {
            sb_fc(out, v);
            sb_b(out, integer);
        } else {
            sb_none(out);
        }
        double d3[3];
        r = ge_provider_sat_pco_delta(&p, s2, 2, t, d3);
        sb_ob(out, r == GC_OK, true);
        r = ge_bias_osb_ns(&bia, s2, sig, t, &v);
        sb_of(out, r == GC_OK, v);
        r = ge_bias_phase_osb_ns(&bia, s2, sig, t, &v);
        sb_of(out, r == GC_OK, v);
    }
    sb_xs(out, ge_provider_name(&p));
    ge_sp3_free(&sp);
    ge_clock_file_free(&clk);
    ge_bias_file_free(&bia);
    return !in->err;
}

typedef struct {
    const ge_antex_rcv *r;
} rref;

static int cmp_rec(const void *pa, const void *pb)
{
    const ge_antex_rcv *a = ((const rref *)pa)->r, *b = ((const rref *)pb)->r;
    int c;
    size_t m = a->model.name.len < b->model.name.len ? a->model.name.len : b->model.name.len;
    c = m ? memcmp(a->model.name.s, b->model.name.s, m) : 0;
    if (c) return c;
    if (a->model.name.len != b->model.name.len) return a->model.name.len < b->model.name.len ? -1 : 1;
    m = a->serial.len < b->serial.len ? a->serial.len : b->serial.len;
    c = m ? memcmp(a->serial.s, b->serial.s, m) : 0;
    if (c) return c;
    return a->serial.len < b->serial.len ? -1 : a->serial.len > b->serial.len;
}

static void receivers_out(sb_t *o, const ge_antex *a, bool models)
{
    rref *r = case_alloc((a->n_receivers + 1) * sizeof *r);
    for (size_t i = 0; i < a->n_receivers; i++) r[i].r = &a->receivers[i];
    qsort(r, a->n_receivers, sizeof *r, cmp_rec);
    sb_u(o, a->n_receivers);
    for (size_t i = 0; i < a->n_receivers; i++) {
        sb_str(o, &r[i].r->model.name);
        sb_str(o, &r[i].r->serial);
        if (models) sb_antenna(o, &r[i].r->model);
    }
}

static bool h_antex(tr_t *in, sb_t *out)
{
    size_t n;
    const char *text = (const char *)tr_x(in, &n);
    ge_antex atx;
    if (ge_parse_antex(text, n, &atx) != GC_OK) return false;
    receivers_out(out, &atx, true);
    const ge_antex_sat **ss = case_alloc((atx.n_sats + 1) * sizeof *ss);
    for (size_t i = 0; i < atx.n_sats; i++) ss[i] = &atx.sats[i];
    for (size_t i = 1; i < atx.n_sats; i++)
        for (size_t j = i; j > 0 && gc_sat_cmp(ss[j - 1]->sat, ss[j]->sat) > 0; j--) {
            const ge_antex_sat *x = ss[j];
            ss[j] = ss[j - 1];
            ss[j - 1] = x;
        }
    sb_u(out, atx.n_sats);
    for (size_t i = 0; i < atx.n_sats; i++) {
        sb_u(out, (uint64_t)ss[i]->sat.sys);
        sb_u(out, ss[i]->sat.prn);
        sb_u(out, ss[i]->n);
        for (size_t k = 0; k < ss[i]->n; k++) {
            sb_i(out, ss[i]->v[k].from.sec);
            sb_fc(out, ss[i]->v[k].from.frac);
            sb_i(out, ss[i]->v[k].until.sec);
            sb_fc(out, ss[i]->v[k].until.frac);
            sb_antenna(out, &ss[i]->v[k].model);
        }
    }
    ge_strings names;
    bool ok = ge_antex_receiver_names(&atx, &names) == GC_OK;
    if (ok) {
        sb_u(out, names.n);
        for (size_t i = 0; i < names.n; i++) sb_str(out, &names.v[i]);
        ge_strings_free(&names);
    }
    size_t nq = (size_t)tr_u(in);
    for (size_t q = 0; ok && q < nq && !in->err; q++) {
        size_t tn, sn;
        const char *t = (const char *)tr_x(in, &tn), *s = (const char *)tr_x(in, &sn);
        const ge_antenna_model *m = ge_antex_receiver(&atx, t, tn, s, sn);
        if (m)
            sb_str(out, &m->name);
        else
            sb_none(out);
        ge_antenna_match how;
        m = ge_antex_receiver_or_no_radome(&atx, t, tn, s, sn, &how);
        if (m) {
            sb_str(out, &m->name);
            sb_xs(out, ge_antenna_match_label(how));
        } else {
            sb_none(out);
        }
        ge_string a, b;
        ok = ge_antenna_key(t, tn, &a, &b) == GC_OK;
        if (ok) {
            sb_str(out, &a);
            sb_str(out, &b);
            ge_string_free(&a);
            ge_string_free(&b);
        }
    }
    size_t ns = (size_t)tr_u(in);
    for (size_t q = 0; ok && q < ns && !in->err; q++) {
        gc_sat s = tr_sat(in);
        ge_epoch t = tr_epoch(in);
        const ge_antenna_model *m = ge_antex_satellite(&atx, s, t);
        if (m)
            sb_antenna(out, m);
        else
            sb_none(out);
    }
    size_t n2;
    const char *t2 = (const char *)tr_x(in, &n2);
    ge_antex a1, a2;
    if (ok && ge_parse_antex(text, n, &a1) == GC_OK) {
        if (ge_parse_antex(t2, n2, &a2) == GC_OK) {
            ok = ge_antex_merge_receivers(&a1, &a2) == GC_OK;
            if (ok) receivers_out(out, &a1, false);
            ge_antex_free(&a2);
        } else {
            ok = false;
        }
        ge_antex_free(&a1);
    } else {
        ok = false;
    }
    ge_rinex_obs_header h;
    memset(&h, 0, sizeof h);
    h.antenna_type = (ge_string){(char *)"TRM59800.00     NONE", 20};
    h.antenna_serial = (ge_string){(char *)"SN12345", 7};
    ge_antenna_model m;
    int rc = ge_receiver_antenna(&atx, &h, &m);
    sb_b(out, rc == GC_OK);
    if (rc == GC_OK) ge_antenna_model_free(&m);
    ge_antex_free(&atx);
    return ok;
}

const handler_t PRODUCTS_HANDLERS[] = {
    {"pr_obs", h_obs}, {"pr_obs_write", h_obs_write}, {"pr_nav", h_nav}, {"pr_nav_sbas", h_nav},
    {"pr_sp3", h_sp3}, {"pr_antex", h_antex},         {nullptr, nullptr},
};
