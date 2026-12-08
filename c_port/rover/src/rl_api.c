/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* releve : api.rs (opérations JSON de l'application), couches comprises (session : projet ouvert).
 * Erreurs au format `{e:#}` d'anyhow : contextes puis cause, séparés par « : ». */
#include "rover/rl_couches.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Erreur : message dans e, rend faux. */
static bool bail(ge_ds *e, const char *msg)
{
    ge_ds_cat(e, msg);
    return false;
}

/* `.context(ctx)` : préfixe le message déjà écrit. */
static bool ctx(ge_ds *e, const char *c)
{
    ge_ds t = {0};
    ge_ds_cat(&t, c);
    ge_ds_cat(&t, ": ");
    ge_ds_catn(&t, e->s ? e->s : "", e->len);
    ge_ds_free(e);
    *e = t;
    return false;
}

static bool num(const rj *v, const char *k, double *out, ge_ds *e)
{
    if (rj_as_f64(rj_get(v, k), out) && isfinite(*out)) return true;
    ge_ds_cat(e, "« ");
    ge_ds_cat(e, k);
    ge_ds_cat(e, " » : nombre attendu");
    return false;
}

static bool opt_num(const rj *v, const char *k, double *out)
{
    return rj_as_f64(rj_get(v, k), out) && isfinite(*out);
}

static bool str_of(const rj *v, const char *k, const char **p, size_t *n) { return rj_as_str(rj_get(v, k), p, n); }

static bool projection(const rj *v, rl_projection *p, ge_ds *e)
{
    const char *s;
    size_t n;
    if (!str_of(v, "projection", &s, &n)) {
        *p = RL_L93;
        return true;
    }
    if (rl_projection_parse(s, n, p)) return true;
    ge_ds_cat(e, "projection « ");
    ge_ds_catn(e, s, n);
    ge_ds_cat(e, " » inconnue (L93, CC42 à CC50, EPSG:2154, 3942 à 3950)");
    return false;
}

static bool lat_lon(const rj *v, double *lat, double *lon, ge_ds *e)
{
    if (!num(v, "lat", lat, e) || !num(v, "lon", lon, e)) return false;
    if (!(*lat >= -90.0 && *lat <= 90.0) || !(*lon >= -180.0 && *lon <= 180.0))
        return bail(e, "latitude ou longitude hors limites");
    return true;
}

static rj pname(rl_projection p)
{
    char b[16];
    rl_projection_name(p, b);
    return rj_str(b);
}

static bool projeter(const rj *v, rj *out, ge_ds *e)
{
    double lat, lon;
    rl_projection p;
    if (!lat_lon(v, &lat, &lon, e) || !projection(v, &p, e)) return false;
    rl_plan pl = rl_projection_forward(p, lat, lon);
    double h;
    bool hh = opt_num(v, "h", &h);
    *out = rj_obj();
    rj_set(out, "projection", pname(p));
    rj_set(out, "epsg", rj_u64(rl_projection_epsg(p)));
    rj_set(out, "e", rj_f64(pl.e));
    rj_set(out, "n", rj_f64(pl.n));
    rj_set(out, "k", rj_f64(pl.k));
    rj_set(out, "convergence_deg", rj_f64(pl.convergence_deg));
    rj_set(out, "fr", rl_position_fr(lat, lon, hh, h));
    return true;
}

static bool inverse(const rj *v, rj *out, ge_ds *e)
{
    rl_projection p;
    double x, y;
    if (!projection(v, &p, e) || !num(v, "e", &x, e) || !num(v, "n", &y, e)) return false;
    double lat, lon;
    rl_projection_inverse(p, x, y, &lat, &lon);
    *out = rj_obj();
    rj_set(out, "projection", pname(p));
    rj_set(out, "lat", rj_f64(lat));
    rj_set(out, "lon", rj_f64(lon));
    return true;
}

static bool plan_point(rl_projection p, const rj *v, rl_pt *pt, ge_ds *e)
{
    if (rj_is_null(v)) return bail(e, "point attendu");
    if (v->k == RJ_OBJ) {
        bool has_e = false;
        for (size_t i = 0; i < v->o.n; i++)
            if (v->o.kv[i].kn == 1 && v->o.kv[i].k[0] == 'e') has_e = true;
        if (has_e) {
            if (!num(v, "e", &pt->e, e) || !num(v, "n", &pt->n, e)) return false;
            pt->has_alt = opt_num(v, "alt", &pt->alt);
            return true;
        }
    }
    double lat, lon;
    if (!lat_lon(v, &lat, &lon, e)) return false;
    rl_plan pl = rl_projection_forward(p, lat, lon);
    double h;
    bool hh = opt_num(v, "h", &h);
    rl_altitude a;
    pt->e = pl.e;
    pt->n = pl.n;
    pt->has_alt = rl_altitude_ngf(lat, lon, hh, h, &a) && a.has_h;
    pt->alt = pt->has_alt ? a.h : 0.0;
    return true;
}

static rj opt(bool has, double v) { return has ? rj_f64(v) : rj_null(); }

static bool implanter(const rj *v, rj *out, ge_ds *e)
{
    rl_projection p;
    if (!projection(v, &p, e)) return false;
    rl_pt pos, cible;
    if (!plan_point(p, rj_get(v, "position"), &pos, e)) return ctx(e, "position");
    if (!plan_point(p, rj_get(v, "cible"), &cible, e)) return ctx(e, "cible");
    rj o = rj_obj();
    rj_set(&o, "projection", pname(p));
    rj ps = rj_obj();
    rj_set(&ps, "e", rj_f64(pos.e));
    rj_set(&ps, "n", rj_f64(pos.n));
    rj_set(&ps, "alt", opt(pos.has_alt, pos.alt));
    rj_set(&o, "position", ps);
    if (rj_is_null(rj_get(v, "vers"))) {
        rl_vers_point vp = rl_vers_point_de(pos, cible);
        rj_set(&o, "point", rl_vers_point_json(&vp));
    } else {
        rl_pt b;
        if (!plan_point(p, rj_get(v, "vers"), &b, e)) {
            rj_free(&o);
            return ctx(e, "second point de la ligne");
        }
        rl_vers_ligne l;
        if (!rl_vers_ligne_de(pos, cible, b, &l)) {
            rj_free(&o);
            return bail(e, "ligne de longueur nulle");
        }
        rj_set(&o, "ligne", rl_vers_ligne_json(&l));
    }
    *out = o;
    return true;
}

static bool transformer(const rj *v, rj *out, ge_ds *e)
{
    double lat, lon, h, year;
    if (!lat_lon(v, &lat, &lon, e)) return false;
    if (!opt_num(v, "h", &h)) h = 0.0;
    if (!num(v, "annee", &year, e)) return false;
    const char *s;
    size_t n;
    if (!str_of(v, "depuis", &s, &n)) return bail(e, "« depuis » attendu (ITRF2020 ou RGF93 v2b) : pas de repère par défaut");
    rl_repere rep;
    if (!rl_repere_parse(s, n, &rep)) {
        ge_ds_cat(e, "repère « ");
        ge_ds_catn(e, s, n);
        ge_ds_cat(e, " » inconnu (ITRF2020, RGF93 v2b)");
        return false;
    }
    double lat2, lon2, h2, ecart;
    rl_deplacer(lat, lon, h, year, rep, &lat2, &lon2, &h2, &ecart);
    *out = rj_obj();
    rj_set(out, "repere", rj_str("RGF93 v2b"));
    rj_set(out, "lat", rj_f64(lat2));
    rj_set(out, "lon", rj_f64(lon2));
    rj_set(out, "h", rj_f64(h2));
    rj_set(out, "ecart_m", rj_f64(ecart));
    rj_set(out, "tolerance_proj_m", rj_f64(RL_TOLERANCE_PROJ_M));
    rj_set(out, "residu_plaque_m_par_an", rj_f64(RL_RESIDU_PLAQUE_M_PAR_AN));
    rj_set(out, "epoque", rj_str("coordonnées de la base, pas la date de mesure"));
    return true;
}

static bool antenne(const rj *v, rj *out, ge_ds *e)
{
    double lat, lon, h, hauteur;
    if (!lat_lon(v, &lat, &lon, e) || !num(v, "h", &h, e)) return false;
    if (!opt_num(v, "hauteur_arp", &hauteur)) hauteur = 0.0;
    rl_pco pco;
    const char *texte;
    size_t tn;
    if (str_of(v, "antex", &texte, &tn)) {
        const char *fr = "", *ta = "", *ra = "";
        size_t fn = 0, tan = 0, ran = 0;
        if (!str_of(v, "frequence", &fr, &fn)) fn = 0;
        if (!str_of(v, "antenne", &ta, &tan)) tan = 0;
        if (!str_of(v, "radome", &ra, &ran)) ran = 0;
        ge_sv tt = ge_sv_trim(ge_sv_of(ta, tan)), rt = ge_sv_trim(ge_sv_of(ra, ran));
        if (tt.n == 0) return bail(e, "antenne attendue pour lire l'ANTEX (TYPE / SERIAL NO)");
        if (!rl_pco_antex(texte, tn, tt.p, tt.n, rt.p, rt.n, fr, fn, &pco))
            return bail(e, "PCO introuvable dans l'ANTEX pour cette antenne et cette fréquence");
    } else {
        double x;
        pco.nord_m = (opt_num(v, "pco_nord_mm", &x) ? x : 0.0) / 1000.0;
        pco.est_m = (opt_num(v, "pco_est_mm", &x) ? x : 0.0) / 1000.0;
        pco.haut_m = (opt_num(v, "pco_haut_mm", &x) ? x : 0.0) / 1000.0;
    }
    double lat2, lon2, h2;
    rl_au_sol(lat, lon, h, hauteur, pco, &lat2, &lon2, &h2);
    *out = rj_obj();
    rj_set(out, "lat", rj_f64(lat2));
    rj_set(out, "lon", rj_f64(lon2));
    rj_set(out, "h", rj_f64(h2));
    rj m = rj_obj();
    rj_set(&m, "nord", rj_f64(pco.nord_m));
    rj_set(&m, "est", rj_f64(pco.est_m));
    rj_set(&m, "haut", rj_f64(pco.haut_m));
    rj_set(out, "pco_m", m);
    return true;
}

static bool controler(const rj *v, rj *out, ge_ds *e)
{
    rl_projection p;
    if (!projection(v, &p, e)) return false;
    rl_pt mesure, connu;
    if (!plan_point(p, rj_get(v, "mesure"), &mesure, e)) return ctx(e, "mesure");
    if (!plan_point(p, rj_get(v, "connu"), &connu, e)) return ctx(e, "connu");
    rl_vers_point r = rl_vers_point_de(connu, mesure);
    const char *q = "", *b = "";
    size_t qn = 0, bn = 0;
    if (!str_of(v, "qualite", &q, &qn)) qn = 0;
    if (!str_of(v, "base", &b, &bn)) bn = 0;
    double age;
    bool ha = opt_num(v, "age", &age);
    *out = rj_obj();
    rj_set(out, "projection", pname(p));
    rj_set(out, "ecart_horizontal_m", rj_f64(r.distance_m));
    rj_set(out, "de_m", rj_f64(r.de_m));
    rj_set(out, "dn_m", rj_f64(r.dn_m));
    rj_set(out, "dalt_m", opt(r.has_dalt, r.dalt_m));
    rj_set(out, "base", rj_strn(b, bn));
    rj_set(out, "age_s", opt(ha, age));
    rj_set(out, "qualite", rj_strn(q, qn));
    rj_set(out, "fixe", rj_bool(qn == 5 && memcmp(q, "fixed", 5) == 0));
    return true;
}

static bool entre_deux(const rj *v, rj *out, ge_ds *e)
{
    rl_projection p;
    if (!projection(v, &p, e)) return false;
    rl_pt a, b;
    if (!plan_point(p, rj_get(v, "a"), &a, e)) return ctx(e, "point a");
    if (!plan_point(p, rj_get(v, "b"), &b, e)) return ctx(e, "point b");
    rl_vers_point vp = rl_vers_point_de(a, b);
    *out = rj_obj();
    rj_set(out, "projection", pname(p));
    rj_set(out, "vers", rl_vers_point_json(&vp));
    return true;
}

static bool croiser(const rj *v, rj *out, ge_ds *e)
{
    rl_projection p;
    if (!projection(v, &p, e)) return false;
    rl_pt a, b, c, d;
    if (!plan_point(p, rj_get(v, "a"), &a, e)) return ctx(e, "première droite");
    if (!plan_point(p, rj_get(v, "b"), &b, e)) return ctx(e, "première droite");
    if (!plan_point(p, rj_get(v, "c"), &c, e)) return ctx(e, "seconde droite");
    if (!plan_point(p, rj_get(v, "d"), &d, e)) return ctx(e, "seconde droite");
    rl_croisement q;
    if (!rl_intersection(a, b, c, d, &q)) return bail(e, "droites parallèles");
    *out = rj_obj();
    rj_set(out, "projection", pname(p));
    rj_set(out, "e", rj_f64(q.point.e));
    rj_set(out, "n", rj_f64(q.point.n));
    rj_set(out, "alt", opt(q.point.has_alt, q.point.alt));
    rj_set(out, "angle_deg", rj_f64(q.angle_deg));
    rj_set(out, "t", rj_f64(q.t));
    rj_set(out, "s", rj_f64(q.s));
    return true;
}

static bool moyenne_de(const rj *v, const rj *ev, rl_moyenne *m, ge_ds *e)
{
    rl_epoque *ep;
    size_t n;
    if (!rl_epoques_from_json(ev, &ep, &n, e)) return ctx(e, "époques illisibles");
    rl_regles r = rl_regles_default();
    const rj *rv = rj_get(v, "regles");
    if (!rj_is_null(rv) && !rl_regles_from_json(rv, &r, e)) {
        rl_epoques_free(ep, n);
        return ctx(e, "règles illisibles");
    }
    double hi;
    if (!opt_num(v, "hauteur_instrument", &hi)) hi = 0.0;
    bool ok = rl_moyenne_de(ep, n, hi, &r, m);
    rl_epoques_free(ep, n);
    if (!ok) return bail(e, "aucune époque");
    return true;
}

struct rl_session {
    rl_projet *projet;
};

rl_session *rl_session_new(void)
{
    rl_session *s = rv_xmalloc(sizeof *s);
    s->projet = nullptr;
    return s;
}

void rl_session_free(rl_session *s)
{
    if (!s) return;
    rl_projet_free(s->projet);
    free(s);
}

static bool projet(rl_session *s, rl_projet **p, ge_ds *e)
{
    if (!s->projet) return bail(e, "aucun projet ouvert (projet_ouvrir)");
    *p = s->projet;
    return true;
}

static bool couche_nom(const rj *v, const char **c, size_t *n, ge_ds *e)
{
    if (str_of(v, "couche", c, n)) return true;
    return bail(e, "« couche » attendue");
}

static void ctx_sommet(ge_ds *e, size_t i)
{
    char b[48];
    snprintf(b, sizeof b, "sommet %zu", i + 1);
    ctx(e, b);
}

static bool op_couches(rl_session *s, const char *op, size_t n, const rj *v, rj *out, ge_ds *e)
{
#define IS(l) (n == sizeof(l) - 1 && memcmp(op, l, n) == 0)
    rl_projet *p;
    const char *cn;
    size_t cl;
    if (IS("projet_ouvrir")) {
        const char *ch;
        size_t chn;
        if (!str_of(v, "chemin", &ch, &chn)) return bail(e, "« chemin » attendu");
        rl_projet *np;
        if (!rl_projet_ouvrir(ch, chn, &np, e)) return false;
        rj cs;
        if (!rl_projet_couches(np, &cs, e)) {
            rl_projet_free(np);
            return false;
        }
        rl_projet_free(s->projet);
        s->projet = np;
        *out = rj_obj();
        rj_set(out, "chemin", rj_strn(ch, chn));
        rj_set(out, "couches", cs);
        return true;
    }
    if (IS("couches")) {
        rj cs;
        if (!projet(s, &p, e) || !rl_projet_couches(p, &cs, e)) return false;
        *out = rj_obj();
        rj_set(out, "couches", cs);
        return true;
    }
    if (IS("couche_creer")) {
        rl_couche c;
        if (!rl_couche_from_json(rj_get(v, "couche"), &c, e)) return ctx(e, "définition de couche");
        rj cs;
        bool ok = projet(s, &p, e) && rl_projet_creer(p, &c, e) && rl_projet_couches(p, &cs, e);
        rl_couche_free(&c);
        if (!ok) return false;
        *out = rj_obj();
        rj_set(out, "couches", cs);
        return true;
    }
    if (IS("objet_ajouter")) {
        if (!couche_nom(v, &cn, &cl, e)) return false;
        const rj *sv = rj_get(v, "sommets");
        if (sv->k != RJ_ARR) return bail(e, "« sommets » attendus (une liste d'époques par sommet)");
        rl_moyenne *ms = rv_xmalloc((sv->a.n ? sv->a.n : 1) * sizeof *ms);
        size_t nm = 0;
        bool ok = true;
        for (size_t i = 0; i < sv->a.n; i++) {
            if (!moyenne_de(v, &sv->a.v[i], &ms[nm], e)) {
                ctx_sommet(e, i);
                ok = false;
                break;
            }
            nm++;
        }
        rl_base base = {0};
        const rj *bv = rj_get(v, "base");
        if (ok && !rj_is_null(bv) && !rl_base_from_json(bv, &base, e)) ok = ctx(e, "base");
        const rj *attrs = rj_get(v, "attributs");
        bool acc = false;
        if (!rj_as_bool(rj_get(v, "accepter_refus"), &acc)) acc = false;
        int64_t fid = 0;
        if (ok)
            ok = projet(s, &p, e) &&
                 rl_projet_ajouter(p, cn, cl, ms, nm, attrs->k == RJ_OBJ ? attrs : nullptr, &base, acc, &fid, e);
        if (ok) {
            *out = rj_obj();
            rj_set(out, "fid", rj_i64(fid));
            rj a = rj_arr();
            for (size_t i = 0; i < nm; i++) rj_push(&a, rl_moyenne_json(&ms[i]));
            rj_set(out, "sommets", a);
        }
        for (size_t i = 0; i < nm; i++) rl_moyenne_free(&ms[i]);
        free(ms);
        rl_base_free(&base);
        return ok;
    }
    if (IS("objets")) {
        rj o;
        if (!projet(s, &p, e) || !couche_nom(v, &cn, &cl, e) || !rl_projet_objets(p, cn, cl, &o, e)) return false;
        *out = rj_obj();
        rj_set(out, "objets", o);
        return true;
    }
    if (IS("objet_supprimer")) {
        int64_t fid;
        if (!rj_as_i64(rj_get(v, "fid"), &fid)) return bail(e, "« fid » attendu");
        bool sup;
        if (!projet(s, &p, e) || !couche_nom(v, &cn, &cl, e) || !rl_projet_supprimer(p, cn, cl, fid, &sup, e))
            return false;
        *out = rj_obj();
        rj_set(out, "supprime", rj_bool(sup));
        return true;
    }
    if (IS("exporter")) {
        if (!couche_nom(v, &cn, &cl, e) || !projet(s, &p, e)) return false;
        const char *f = "geojson";
        size_t fn = 7;
        if (!str_of(v, "format", &f, &fn)) {
            f = "geojson";
            fn = 7;
        }
        ge_ds t = {0};
        bool ok;
        const char *ext;
        if (fn == 7 && memcmp(f, "geojson", 7) == 0) {
            ok = rl_projet_geojson(p, cn, cl, &t, e);
            ext = "geojson";
        } else if (fn == 3 && memcmp(f, "csv", 3) == 0) {
            ok = rl_projet_csv(p, cn, cl, &t, e);
            ext = "csv";
        } else if (fn == 3 && memcmp(f, "kml", 3) == 0) {
            ok = rl_projet_kml(p, cn, cl, &t, e);
            ext = "kml";
        } else if (fn == 3 && memcmp(f, "dxf", 3) == 0) {
            ok = rl_projet_dxf(p, cn, cl, &t, e);
            ext = "dxf";
        } else {
            ge_ds_cat(e, "format « ");
            ge_ds_catn(e, f, fn);
            ge_ds_cat(e, " » inconnu (geojson, csv, kml, dxf)");
            return false;
        }
        rj pieces;
        if (ok) ok = rl_projet_photos(p, cn, cl, &pieces, e);
        if (!ok) {
            ge_ds_free(&t);
            return false;
        }
        *out = rj_obj();
        rj_set(out, "texte", rj_strn(t.s ? t.s : "", t.len));
        ge_ds nom = {0};
        ge_ds_catn(&nom, cn, cl);
        ge_ds_ch(&nom, '.');
        ge_ds_cat(&nom, ext);
        rj_set(out, "nom", rj_strn(nom.s, nom.len));
        rj_set(out, "pieces", pieces);
        ge_ds_free(&nom);
        ge_ds_free(&t);
        return true;
    }
    if (IS("importer")) {
        if (!couche_nom(v, &cn, &cl, e)) return false;
        const char *tx;
        size_t tn;
        if (!str_of(v, "texte", &tx, &tn)) return bail(e, "« texte » du CSV attendu");
        rl_import_csv imp = {0};
        if (!projection(v, &imp.projection, e) || !projet(s, &p, e)) return false;
        static const char *const COLS[] = {"colonne_e", "colonne_n"};
        const char **dst[2] = {&imp.colonne_e, &imp.colonne_n};
        size_t *dn[2] = {&imp.colonne_e_n, &imp.colonne_n_n};
        for (int k = 0; k < 2; k++)
            if (!str_of(v, COLS[k], dst[k], dn[k])) {
                ge_ds_cat(e, "« ");
                ge_ds_cat(e, COLS[k]);
                ge_ds_cat(e, " » : nom de colonne attendu");
                return false;
            }
        if (!str_of(v, "colonne_alt", &imp.colonne_alt, &imp.colonne_alt_n)) imp.colonne_alt = nullptr;
        if (!str_of(v, "colonne_nom", &imp.colonne_nom, &imp.colonne_nom_n)) imp.colonne_nom = nullptr;
        if (!str_of(v, "champ_nom", &imp.champ_nom, &imp.champ_nom_n)) imp.champ_nom = nullptr;
        size_t nb;
        if (!rl_projet_importer(p, cn, cl, tx, tn, &imp, &nb, e)) return false;
        *out = rj_obj();
        rj_set(out, "importes", rj_u64(nb));
        return true;
    }
#undef IS
    return false;
}

static bool est_couches(const char *op, size_t n)
{
    static const char *const OPS[] = {"projet_ouvrir", "couches", "couche_creer", "objet_ajouter",
                                      "objets", "objet_supprimer", "exporter", "importer"};
    for (size_t i = 0; i < sizeof OPS / sizeof OPS[0]; i++)
        if (n == strlen(OPS[i]) && memcmp(op, OPS[i], n) == 0) return true;
    return false;
}

static bool dispatch(rl_session *s, const rj *v, rj *out, ge_ds *e)
{
    const char *op = "";
    size_t n = 0;
    if (!str_of(v, "op", &op, &n)) n = 0;
#define IS(l) (n == sizeof(l) - 1 && memcmp(op, l, n) == 0)
    if (IS("projeter")) return projeter(v, out, e);
    if (IS("inverse")) return inverse(v, out, e);
    if (IS("implanter")) return implanter(v, out, e);
    if (IS("transformer")) return transformer(v, out, e);
    if (IS("antenne")) return antenne(v, out, e);
    if (IS("controler")) return controler(v, out, e);
    if (IS("entre")) return entre_deux(v, out, e);
    if (IS("croiser")) return croiser(v, out, e);
    if (IS("moyenne")) {
        rl_moyenne m;
        if (!moyenne_de(v, rj_get(v, "epoques"), &m, e)) return false;
        *out = rj_obj();
        rj_set(out, "fr", rl_position_fr(m.lat, m.lon, m.has_h, m.h));
        rj_set(out, "moyenne", rl_moyenne_json(&m));
        rl_moyenne_free(&m);
        return true;
    }
#undef IS
    if (est_couches(op, n)) return op_couches(s, op, n, v, out, e);
    if (n == 0) return bail(e, "champ « op » attendu");
    ge_ds_cat(e, "opération « ");
    ge_ds_catn(e, op, n);
    ge_ds_cat(e, " » inconnue");
    return false;
}

char *rl_session_call(rl_session *s, const char *req, size_t n, size_t *out_len)
{
    ge_ds e = {0};
    rj v, out = rj_null();
    bool ok;
    if (!rj_parse(req, n, &v, &e)) {
        ctx(&e, "requête JSON illisible");
        ok = false;
    } else {
        ok = dispatch(s, &v, &out, &e);
        rj_free(&v);
    }
    char *r;
    if (ok) {
        if (out.k == RJ_OBJ) rj_set(&out, "ok", rj_bool(true));
        r = rj_to_string(&out, out_len);
    } else {
        rj o = rj_obj();
        rj_set(&o, "ok", rj_bool(false));
        rj_setn(&o, "erreur", 6, rj_strn(e.s ? e.s : "", e.len));
        r = rj_to_string(&o, out_len);
        rj_free(&o);
    }
    rj_free(&out);
    ge_ds_free(&e);
    return r;
}

char *rl_call(const char *req, size_t n, size_t *out_len)
{
    rl_session *s = rl_session_new();
    char *r = rl_session_call(s, req, n, out_len);
    rl_session_free(s);
    return r;
}
