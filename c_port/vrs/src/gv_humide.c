/* Sonde du retard humide par station : port de crates/gnss-vrs/src/humide.rs
 * (`gnss-vrs humide --donnees D --jour AAAA-JJJ --reseau rgp --cible MARS00FRA --csv SORTIE …`). */
#define _POSIX_C_SOURCE 200809L
#include "gnss_vrs/gv_humide.h"

#include <math.h>
#include <stdckdint.h>
#include <stdlib.h>
#include <string.h>

#include "c_port/linalg.h"
#include "gnss_codec/gc_geo.h"
#include "gnss_codec/gc_rs.h"
#include "gnss_codec/gc_sat.h"
#include "gnss_vrs/gv_champ.h"
#include "gnss_vrs/gv_commandes.h"
#include "gnss_vrs/gv_geometrie.h"
#include "gnss_vrs/gv_synthese.h"
#include "gnss_vrs/gv_temoin.h"
#include "gnss_vrs/gv_tropo.h"
#include "gv_preuve.h"

/* ---- Fonctions publiques ------------------------------------------------------------------- */
typedef struct {
    uint8_t sys;
    double r, m;
    size_t rang;
} mz;

static int cmp_mz(const void *a, const void *b)
{
    const mz *x = a, *y = b;
    if (x->sys != y->sys) return x->sys < y->sys ? -1 : 1;
    return x->rang < y->rang ? -1 : x->rang > y->rang;
}

int gv_ecart_zenithal(const gv_mesure_zenith *mesures, size_t n, double *dz, double *poids)
{
    if ((!mesures && n) || !dz || !poids) return GC_ERR_NULL;
    if (n < 4) return GC_NONE;
    mz *v = malloc(n * sizeof *v);
    if (!v) return GC_ERR_NOMEM;
    size_t k = 0;
    for (size_t i = 0; i < n; i++)
        if (isfinite(mesures[i].r) && isfinite(mesures[i].m)) v[k] = (mz){mesures[i].sys, mesures[i].r, mesures[i].m, i}, k++;
    qsort(v, k, sizeof *v, cmp_mz);
    /* Centres (r − r̄, m − m̄) par système d'au moins deux mesures, systèmes dans l'ordre. */
    double srm = 0.0, smm = 0.0;
    size_t n_sys = 0, n_centres = 0;
    double *cr = malloc((k + 1) * sizeof *cr), *cm = malloc((k + 1) * sizeof *cm);
    if (!cr || !cm) {
        free(v);
        free(cr);
        free(cm);
        return GC_ERR_NOMEM;
    }
    for (size_t i = 0; i < k;) {
        size_t j = i;
        while (j < k && v[j].sys == v[i].sys) j++;
        n_sys++;
        if (j - i >= 2) {
            double nn = (double)(j - i);
            double sr = -0.0, sm = -0.0;
            for (size_t q = i; q < j; q++) sr += v[q].r;
            for (size_t q = i; q < j; q++) sm += v[q].m;
            double mr = sr / nn, mm = sm / nn;
            for (size_t q = i; q < j; q++) {
                srm += (v[q].r - mr) * (v[q].m - mm);
                smm += (v[q].m - mm) * (v[q].m - mm);
                cr[n_centres] = v[q].r - mr;
                cm[n_centres] = v[q].m - mm;
                n_centres++;
            }
        }
        i = j;
    }
    free(v);
    int rc = GC_NONE;
    if (!(smm < 0.5 || n_centres < 4)) {
        double d = srm / smm;
        double ddl = fmax((double)n_centres - (double)n_sys - 1.0, 1.0);
        double s2 = -0.0;
        for (size_t q = 0; q < n_centres; q++) s2 += cp_powi(cr[q] - d * cm[q], 2);
        s2 = s2 / ddl;
        double sigma = fmax(sqrt(s2), 0.003);
        *dz = d;
        *poids = smm / (sigma * sigma);
        rc = GC_OK;
    }
    free(cr);
    free(cm);
    return rc;
}

int gv_ecarts(const ge_net_core *core, const ge_net_epoch *ep, double doy, gv_ecart_liaison **out, size_t *n)
{
    if (!core || !ep || !out || !n) return GC_ERR_NULL;
    *out = nullptr;
    *n = 0;
    gv_ecart_liaison *res = malloc((ep->n_links + 1) * sizeof *res);
    if (!res) return GC_ERR_NOMEM;
    size_t nr = 0;
    for (size_t i = 0; i < ep->n_links; i++) {
        const ge_link_epoch *l = &ep->links[i];
        if (l->link >= core->n_links) continue;
        const ge_net_link *lien = &core->links[l->link];
        if (lien->a >= core->n_stations || lien->b >= core->n_stations) continue;
        ge_geodetic ga = ge_geodetic_from_ecef(core->stations[lien->a].marker);
        ge_geodetic gb = ge_geodetic_from_ecef(core->stations[lien->b].marker);
        ge_geodetic milieu = {0.5 * (ga.lat + gb.lat), 0.5 * (ga.lon + gb.lon), 0.5 * (ga.h + gb.h)};
        gv_mesure_zenith *m = malloc((l->n_corr + 1) * sizeof *m);
        if (!m) {
            free(res);
            return GC_ERR_NOMEM;
        }
        size_t nm = 0;
        for (size_t s = 0; s < l->n_corr; s++) {
            const ge_sat_correction *c = &l->sats[s];
            if (!c->closed) continue;
            double mh, mw;
            ge_niell_mapping(&milieu, gc_to_radians(c->el_deg), doy, &mh, &mw);
            m[nm++] = (gv_mesure_zenith){(uint8_t)c->sat.sys, c->nondisp_m, mw};
        }
        double dz, poids;
        int rc = gv_ecart_zenithal(m, nm, &dz, &poids);
        free(m);
        if (rc == GC_ERR_NOMEM) {
            free(res);
            return rc;
        }
        if (rc == GC_OK) res[nr++] = (gv_ecart_liaison){lien->a, lien->b, dz, poids};
    }
    *out = res;
    *n = nr;
    return GC_OK;
}

/* `resoudre` : élimination de Gauss-Jordan, pivot partiel (dernier maximum, `max_by`).
 * a : k lignes de k + 1. GC_OK (x) ou GC_NONE. */
static int resoudre(double *a, size_t k, double *x)
{
    size_t w = k + 1;
    double *pivot = malloc(w * sizeof *pivot);
    if (!pivot) return GC_ERR_NOMEM;
    for (size_t c = 0; c < k; c++) {
        size_t p = c;
        for (size_t i = c + 1; i < k; i++)
            if (gc_total_cmp(fabs(a[i * w + c]), fabs(a[p * w + c])) >= 0) p = i;
        if (fabs(a[p * w + c]) < 1e-9) {
            free(pivot);
            return GC_NONE;
        }
        if (p != c)
            for (size_t j = 0; j < w; j++) {
                double t = a[c * w + j];
                a[c * w + j] = a[p * w + j];
                a[p * w + j] = t;
            }
        memcpy(pivot, a + c * w, w * sizeof *pivot);
        for (size_t r = 0; r < k; r++) {
            if (r == c) continue;
            double f = a[r * w + c] / pivot[c];
            if (f != 0.0)
                for (size_t j = c; j < w; j++) a[r * w + j] -= f * pivot[j];
        }
    }
    free(pivot);
    for (size_t i = 0; i < k; i++) x[i] = a[i * w + k] / a[i * w + i];
    return GC_OK;
}

int gv_ajuster(size_t n, const gv_ecart_liaison *liaisons, size_t nl, size_t jauge, bool *has, double *z)
{
    if ((!liaisons && nl) || ((!has || !z) && n)) return GC_ERR_NULL;
    bool *vu = calloc(n + 1, sizeof *vu);
    size_t *rang = malloc((n + 1) * sizeof *rang);
    if (!vu || !rang) {
        free(vu);
        free(rang);
        return GC_ERR_NOMEM;
    }
    if (jauge < n) vu[jauge] = true;
    for (bool change = true; change;) {
        change = false;
        for (size_t i = 0; i < nl; i++) {
            const gv_ecart_liaison *l = &liaisons[i];
            if (l->a < n && l->b < n && vu[l->a] != vu[l->b]) {
                vu[l->a] = vu[l->b] = true;
                change = true;
            }
        }
    }
    size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        has[i] = false;
        z[i] = 0.0;
        rang[i] = SIZE_MAX;
        if (vu[i] && i != jauge) rang[i] = k++;
    }
    if (jauge < n) has[jauge] = true, z[jauge] = 0.0;
    int rc = GC_OK;
    if (k > 0) {
        size_t w = k + 1, taille;
        double *a = nullptr, *x = nullptr;
        if (ckd_mul(&taille, k, w)) rc = GC_ERR_NOMEM;
        else {
            a = calloc(taille, sizeof *a);
            x = malloc(k * sizeof *x);
            if (!a || !x) rc = GC_ERR_NOMEM;
        }
        for (size_t q = 0; rc == GC_OK && q < nl; q++) {
            const gv_ecart_liaison *l = &liaisons[q];
            if (l->a >= n || l->b >= n) continue; /* le Rust panique ici */
            size_t ra = rang[l->a], rb = rang[l->b];
            if (!(vu[l->a] && vu[l->b])) continue;
            double wt = l->poids;
            if (rb != SIZE_MAX) {
                a[rb * w + rb] += wt;
                a[rb * w + k] += wt * l->dz_m;
            }
            if (ra != SIZE_MAX) {
                a[ra * w + ra] += wt;
                a[ra * w + k] -= wt * l->dz_m;
            }
            if (ra != SIZE_MAX && rb != SIZE_MAX) {
                a[ra * w + rb] -= wt;
                a[rb * w + ra] -= wt;
            }
        }
        if (rc == GC_OK) {
            int r = resoudre(a, k, x);
            if (r == GC_OK) {
                for (size_t i = 0; i < n; i++)
                    if (rang[i] != SIZE_MAX) has[i] = true, z[i] = x[rang[i]];
            } else if (r == GC_ERR_NOMEM) {
                rc = r;
            }
        }
        free(a);
        free(x);
    }
    free(vu);
    free(rang);
    return rc;
}

int gv_decalage(const gv_visee_humide *lignes, size_t n, double out[4], size_t *n_pos)
{
    if ((!lignes && n) || !out || !n_pos) return GC_ERR_NULL;
    uint8_t sys[256];
    size_t ns = 0;
    bool vu[256] = {false};
    for (size_t i = 0; i < n; i++) vu[lignes[i].sys] = true;
    for (int s = 0; s < 256; s++)
        if (vu[s]) sys[ns++] = (uint8_t)s;
    size_t k = 3 + ns;
    if (n < k + 2) return GC_NONE;
    size_t w = k + 1;
    double *a = malloc(k * w * sizeof *a), *v = malloc(k * sizeof *v), *x = malloc(k * sizeof *x),
           *mm = malloc(k * sizeof *mm);
    int rc = (a && v && x && mm) ? GC_OK : GC_ERR_NOMEM;
    for (int pass = 0; rc == GC_OK && pass < 2; pass++) {
        memset(a, 0, k * w * sizeof *a);
        for (size_t q = 0; q < n; q++) {
            const gv_visee_humide *l = &lignes[q];
            memset(v, 0, k * sizeof *v);
            v[0] = l->u[0];
            v[1] = l->u[1];
            v[2] = l->u[2];
            size_t s = 0;
            while (sys[s] != l->sys) s++;
            v[3 + s] = 1.0;
            double yy = pass == 0 ? l->e : l->mw;
            for (size_t i = 0; i < k; i++) {
                for (size_t j = 0; j < k; j++) a[i * w + j] += v[i] * v[j];
                a[i * w + k] += v[i] * yy;
            }
        }
        rc = resoudre(a, k, pass == 0 ? x : mm);
    }
    if (rc == GC_OK) {
        out[0] = x[0];
        out[1] = x[1];
        out[2] = x[2];
        out[3] = mm[2];
        *n_pos = n;
    }
    free(a);
    free(v);
    free(x);
    free(mm);
    return rc;
}

/* ---- Commande ------------------------------------------------------------------------------- */

/* `str::to_uppercase` des préfixes de `--sans` : ASCII, plus les caractères dont la majuscule
 * est ASCII (ı, ſ, ß, ligatures ﬀ…ﬆ) ; les autres restent tels quels (aucune majuscule non ASCII
 * ne peut préfixer un nom de station du catalogue, tous ASCII). */
static void majuscules(ge_ds *d, ge_sv s)
{
    for (size_t i = 0; i < s.n;) {
        uint32_t cp;
        size_t l = gc_utf8_decode((const uint8_t *)s.p + i, s.n - i, &cp);
        if (l == 0) {
            ge_ds_ch(d, s.p[i]);
            i++;
            continue;
        }
        if (cp >= 'a' && cp <= 'z') ge_ds_ch(d, (char)(cp - 32));
        else if (cp == 0x131) ge_ds_ch(d, 'I');
        else if (cp == 0x17F) ge_ds_ch(d, 'S');
        else if (cp == 0xDF) ge_ds_cat(d, "SS");
        else if (cp == 0xFB00) ge_ds_cat(d, "FF");
        else if (cp == 0xFB01) ge_ds_cat(d, "FI");
        else if (cp == 0xFB02) ge_ds_cat(d, "FL");
        else if (cp == 0xFB03) ge_ds_cat(d, "FFI");
        else if (cp == 0xFB04) ge_ds_cat(d, "FFL");
        else if (cp == 0xFB05 || cp == 0xFB06) ge_ds_cat(d, "ST");
        else ge_ds_catn(d, s.p + i, l);
        i += l;
    }
}

typedef struct {
    ge_ds nom;
    double apres_s, haut_m;
} deplacement;

typedef struct {
    gv_options o;
    ge_ds jour, chemin, texte, visees, err2;
    bool has_atx;
    ge_antex atx;
    ge_nav_store nav;
    gv_publies publies;
    gv_station *stations;
    size_t n_stations;
    ge_ds *sans;
    size_t n_sans;
    deplacement *dep;
    size_t n_dep;
    bool has_coeur, has_verite;
    ge_net_core coeur, verite;
} etat_humide;

static void liberer(etat_humide *e)
{
    gv_options_free(&e->o);
    ge_ds_free(&e->jour);
    ge_ds_free(&e->chemin);
    ge_ds_free(&e->texte);
    ge_ds_free(&e->visees);
    ge_ds_free(&e->err2);
    if (e->has_atx) ge_antex_free(&e->atx);
    ge_nav_store_free(&e->nav);
    gv_publies_free(&e->publies);
    for (size_t i = 0; i < e->n_stations; i++) gv_station_free(&e->stations[i]);
    free(e->stations);
    for (size_t i = 0; i < e->n_sans; i++) ge_ds_free(&e->sans[i]);
    free(e->sans);
    for (size_t i = 0; i < e->n_dep; i++) ge_ds_free(&e->dep[i].nom);
    free(e->dep);
    if (e->has_coeur) ge_net_core_free(&e->coeur);
    if (e->has_verite) ge_net_core_free(&e->verite);
}

static void ds_err(ge_ds *err, const char *a, ge_sv b, const char *c)
{
    ge_ds_cat(err, a);
    ge_ds_sv(err, b);
    ge_ds_cat(err, c);
}

static ge_sv sv_s(const ge_string *s) { return ge_sv_of(s->s ? s->s : "", s->len); }

/* `garder` : aucun préfixe de `sans` ne désigne la station. */
static bool garder(const char *nom, const ge_ds *sans, size_t n)
{
    size_t ln = strlen(nom);
    for (size_t i = 0; i < n; i++)
        if (sans[i].len <= ln && memcmp(nom, sans[i].s ? sans[i].s : "", sans[i].len) == 0) return false;
    return true;
}

/* `s.nom[..4]` (noms du catalogue, ASCII). */
static ge_sv court4(const gv_station *s) { return ge_sv_of(s->nom.s, s->nom.len < 4 ? s->nom.len : 4); }

static int clone_epoque(const ge_epoch_obs *src, ge_epoch_obs *dst)
{
    *dst = (ge_epoch_obs){.t = src->t, .station_id = src->station_id};
    for (size_t i = 0; i < src->n_sats; i++)
        if (ge_epoch_obs_push(dst, &src->sats[i]) != GC_OK) {
            ge_epoch_obs_free(dst);
            return GC_ERR_NOMEM;
        }
    return GC_OK;
}

int gv_erreur_position(const ge_net_core *coeur, const ge_net_core *verite, const ge_net_epoch *ep_v,
                       const ge_nav_store *nav, const gv_resultat *champ, const double arp[3], size_t cible, ge_epoch t,
                       gv_vue_humide **vues, size_t *n_vues, bool *has_pos, double pos[4], size_t *n_pos)
{
    *has_pos = false;
    if (vues) *vues = nullptr;
    if (n_vues) *n_vues = 0;
    if (!champ->has_ancrage || !champ->has_triangle) return GC_OK;
    size_t lien;
    int8_t signe;
    if (ge_net_core_link_between(verite, champ->ancrage, cible, &lien, &signe) != GC_OK) return GC_OK;
    const ge_link_epoch *liaison = nullptr;
    for (size_t i = 0; i < ep_v->n_links && !liaison; i++)
        if (ep_v->links[i].link == lien) liaison = &ep_v->links[i];
    if (!liaison) return GC_OK;
    ge_geodetic geo = ge_geodetic_from_ecef(arp);
    double doy = ge_day_of_year(t);
    gv_visee_humide *lignes = calloc(champ->n_satellites + 1, sizeof *lignes);
    gv_vue_humide *vv = vues ? malloc((champ->n_satellites + 1) * sizeof *vv) : nullptr;
    if (!lignes || (vues && !vv)) {
        free(lignes);
        free(vv);
        return GC_ERR_NOMEM;
    }
    size_t nl = 0;
    for (size_t q = 0; q < champ->n_satellites; q++) {
        const gv_erreur_point *point = &champ->satellites[q];
        const ge_sat_correction *corr = nullptr;
        for (size_t s = 0; s < liaison->n_corr && !corr; s++)
            if (gc_sat_cmp(liaison->sats[s].sat, point->sat) == 0 && liaison->sats[s].closed) corr = &liaison->sats[s];
        if (!corr) continue;
        double rho, sat[3];
        if (gv_visee(nav, point->sat, t, arp, 0.0, &rho, sat) != GC_OK) continue;
        double d_tropo = gv_tropo_ecart_altitude(coeur, champ->triangle, champ->poids, sat, arp, t);
        double vrai = (double)signe * (corr->nondisp_m + corr->tropo_model_m);
        double err = point->nondisp_m + d_tropo - vrai;
        double az, el;
        ge_azimuth_elevation(&geo, arp, sat, &az, &el);
        if (!(isfinite(el) && el > 0.0)) continue;
        double mh, mw;
        ge_niell_mapping(&geo, el, doy, &mh, &mw);
        gv_visee_humide *l = &lignes[nl];
        *l = (gv_visee_humide){(uint8_t)point->sat.sys, err, mw, {cos(el) * sin(az), cos(el) * cos(az), sin(el)}};
        if (vv) vv[nl] = (gv_vue_humide){point->sat, gc_to_degrees(az), gc_to_degrees(el), err, *l};
        nl++;
    }
    int rc = gv_decalage(lignes, nl, pos, n_pos);
    free(lignes);
    if (vues) {
        *vues = vv;
        *n_vues = nl;
    }
    if (rc == GC_OK) *has_pos = true;
    return rc == GC_ERR_NOMEM ? rc : GC_OK;
}

/* `erreur_position` : GC_OK (*pos rempli, *has_pos) ; les vues s'ajoutent au texte des visées. */
static int erreur_position(const etat_humide *e, const ge_net_epoch *ep_v, const gv_resultat *champ, const double arp[3],
                           size_t cible, ge_epoch t, int64_t sod, ge_ds *visees, bool *has_pos, double pos[4],
                           size_t *n_pos)
{
    gv_vue_humide *vues = nullptr;
    size_t nv = 0;
    int rc = gv_erreur_position(&e->coeur, &e->verite, ep_v, &e->nav, champ, arp, cible, t, visees ? &vues : nullptr,
                                visees ? &nv : nullptr, has_pos, pos, n_pos);
    for (size_t i = 0; visees && i < nv; i++) {
        char b[32];
        gv_ds_i(visees, sod);
        ge_ds_ch(visees, ',');
        size_t k = gc_sat_format(vues[i].sat, b, sizeof b);
        ge_ds_catn(visees, b, k < sizeof b ? k : sizeof b - 1);
        ge_ds_ch(visees, ',');
        gv_ds_f(visees, vues[i].az_deg, 1);
        ge_ds_ch(visees, ',');
        gv_ds_f(visees, vues[i].el_deg, 1);
        ge_ds_ch(visees, ',');
        gv_ds_f(visees, vues[i].e_m * 1e3, 1);
        ge_ds_ch(visees, '\n');
    }
    free(vues);
    return rc;
}

static int lire_args(etat_humide *e, size_t argc, char *const *argv, ge_ds *err)
{
    for (size_t i = 0; i < argc; i += 2) {
        ge_sv cle = ge_sv_cstr(argv[i]);
        if (!ge_sv_starts_with(cle, "--")) {
            ds_err(err, "option attendue : ", cle, "");
            return GC_ERR_DOMAIN;
        }
        ge_sv nom = ge_sv_of(cle.p + 2, cle.n - 2);
        if (i + 1 >= argc) {
            ds_err(err, "--", nom, " : valeur manquante");
            return GC_ERR_DOMAIN;
        }
        if (gv_options_mettre(&e->o, nom, ge_sv_cstr(argv[i + 1])) != GC_OK) return GC_ERR_NOMEM;
    }
    return GC_OK;
}

static int requis(const etat_humide *e, const char *c, ge_sv *v, ge_ds *err)
{
    const ge_sv *s = gv_options_lire(&e->o, c);
    if (!s) {
        ds_err(err, "--", ge_sv_cstr(c), " manquant");
        return GC_ERR_DOMAIN;
    }
    *v = *s;
    return GC_OK;
}

static int nombre(const etat_humide *e, const char *c, double defaut, double *v, ge_ds *err)
{
    const ge_sv *s = gv_options_lire(&e->o, c);
    if (!s) {
        *v = defaut;
        return GC_OK;
    }
    if (!ge_parse_f64(*s, v)) {
        ds_err(err, "--", ge_sv_cstr(c), " : nombre attendu");
        return GC_ERR_DOMAIN;
    }
    return GC_OK;
}

static int executer(etat_humide *e, size_t argc, char *const *argv, ge_ds *err)
{
    int rc = lire_args(e, argc, argv, err);
    if (rc != GC_OK) return rc;
    ge_sv donnees, jour_nom, cible_nom, sortie;
    if ((rc = requis(e, "donnees", &donnees, err)) != GC_OK) return rc;
    if ((rc = requis(e, "jour", &jour_nom, err)) != GC_OK) return rc;
    gv_chemin_joindre(&e->jour, donnees, jour_nom);
    const ge_sv *rn = gv_options_lire(&e->o, "reseau");
    ge_sv reseau_nom = rn ? *rn : ge_sv_cstr("rgp");
    const gv_reseau *reseau = gv_reseau_de(reseau_nom.p, reseau_nom.n);
    if (!reseau) {
        ds_err(err, "réseau inconnu : ", reseau_nom, "");
        return GC_ERR_DOMAIN;
    }
    if ((rc = requis(e, "cible", &cible_nom, err)) != GC_OK) return rc;
    double x;
    if ((rc = nombre(e, "debut-h", 0.0, &x, err)) != GC_OK) return rc;
    int64_t debut = gc_f64_as_i64(round(x * 3600.0));
    if ((rc = nombre(e, "heures", 24.0, &x, err)) != GC_OK) return rc;
    int64_t fin = gc_wrap_add(debut, gc_f64_as_i64(round(x * 3600.0)));
    if ((rc = requis(e, "csv", &sortie, err)) != GC_OK) return rc;
    const ge_sv *dv = gv_options_lire(&e->o, "deplacer");
    if (dv) {
        size_t cap = 1;
        for (size_t i = 0; i < dv->n; i++) cap += dv->p[i] == ',';
        e->dep = calloc(cap, sizeof *e->dep);
        if (!e->dep) return GC_ERR_NOMEM;
        size_t a = 0;
        for (size_t i = 0; i <= dv->n; i++) {
            if (i < dv->n && dv->p[i] != ',') continue;
            ge_sv part = ge_sv_of(dv->p + a, i - a);
            a = i + 1;
            ge_sv c[3];
            size_t nc = 0, b = 0;
            for (size_t j = 0; j <= part.n; j++) {
                if (j < part.n && part.p[j] != ':') continue;
                if (nc < 3) c[nc] = ge_sv_of(part.p + b, j - b);
                nc++;
                b = j + 1;
            }
            double ap, h;
            if (nc != 3 || !ge_parse_f64(c[1], &ap) || !ge_parse_f64(c[2], &h)) {
                ds_err(err, "--deplacer : ", part, "");
                return GC_ERR_DOMAIN;
            }
            deplacement *d = &e->dep[e->n_dep++];
            ge_ds_sv(&d->nom, c[0]);
            d->apres_s = ap;
            d->haut_m = h;
        }
    }
    const ge_sv *atxp = gv_options_lire(&e->o, "atx");
    if (atxp) {
        e->chemin.len = 0;
        ge_ds_sv(&e->chemin, *atxp);
        ge_ds_cat(&e->chemin, "");
    } else {
        gv_chemin_joindre(&e->chemin, donnees, ge_sv_cstr("igs20.atx"));
    }
    if (e->chemin.oom || e->jour.oom) return GC_ERR_NOMEM;
    if ((rc = gv_charger_atx(e->chemin.s, &e->atx, err)) != GC_OK) return rc;
    e->has_atx = true;
    gv_chemin_joindre(&e->chemin, ge_sv_of(e->jour.s, e->jour.len), ge_sv_cstr("nav.rnx"));
    ge_string t = {0};
    if ((rc = gv_lire_texte(e->chemin.s, &t, err)) != GC_OK) return rc;
    size_t n_aj;
    ge_string pe = {0};
    rc = ge_parse_rinex_nav(t.s ? t.s : "", t.len, &e->nav, &n_aj, &pe);
    ge_string_free(&t);
    if (rc == GC_ERR_DOMAIN) ds_err(err, "navigation : ", sv_s(&pe), "");
    ge_string_free(&pe);
    if (rc != GC_OK) return rc;
    gv_chemin_joindre(&e->chemin, ge_sv_of(e->jour.s, e->jour.len), ge_sv_cstr("rgp.snx"));
    if ((rc = gv_lire_texte(e->chemin.s, &t, err)) != GC_OK) return rc;
    rc = gv_lire_sinex(t.s, t.len, &e->publies, err);
    ge_string_free(&t);
    if (rc != GC_OK) return rc;
    const ge_sv *sv = gv_options_lire(&e->o, "sans");
    if (sv) {
        size_t cap = 1;
        for (size_t i = 0; i < sv->n; i++) cap += sv->p[i] == ',';
        e->sans = calloc(cap, sizeof *e->sans);
        if (!e->sans) return GC_ERR_NOMEM;
        size_t a = 0;
        for (size_t i = 0; i <= sv->n; i++) {
            if (i < sv->n && sv->p[i] != ',') continue;
            majuscules(&e->sans[e->n_sans], ge_sv_trim(ge_sv_of(sv->p + a, i - a)));
            if (e->sans[e->n_sans].oom) return GC_ERR_NOMEM;
            e->n_sans++;
            a = i + 1;
        }
    }
    e->stations = calloc(reseau->n_stations + 1, sizeof *e->stations);
    if (!e->stations) return GC_ERR_NOMEM;
    for (size_t i = 0; i < reseau->n_stations; i++) {
        const char *nom = reseau->stations[i];
        if (!garder(nom, e->sans, e->n_sans)) continue;
        rc = gv_charger_station(e->jour.s, nom, strlen(nom), &e->publies, &e->atx, &e->stations[e->n_stations], err);
        if (rc != GC_OK) return rc;
        e->n_stations++;
    }
    size_t ci = SIZE_MAX;
    for (size_t i = 0; i < e->n_stations && ci == SIZE_MAX; i++) {
        ge_sv nom = sv_s(&e->stations[i].nom);
        if (ge_sv_eq_sv(nom, cible_nom) || (nom.n >= 4 && cible_nom.n == 4 && memcmp(nom.p, cible_nom.p, 4) == 0)) ci = i;
    }
    if (ci == SIZE_MAX) {
        ds_err(err, "", cible_nom, " : absente du réseau");
        return GC_ERR_DOMAIN;
    }
    const gv_station *cible = &e->stations[ci];
    size_t n = e->n_stations - 1;
    const gv_station **tous = malloc((n + 1) * sizeof *tous);
    double (*marq)[3] = malloc((n + 1) * sizeof *marq);
    double *coords = malloc((2 * n + 1) * sizeof *coords);
    if (!tous || !marq || !coords) {
        free(tous);
        free(marq);
        free(coords);
        return GC_ERR_NOMEM;
    }
    for (size_t i = 0, k = 0; i < e->n_stations; i++)
        if (i != ci) tous[k++] = &e->stations[i];
    tous[n] = cible;
    const gv_station *const *autres = tous;
    rc = gv_coeur_de(autres, n, &e->coeur);
    if (rc == GC_OK) e->has_coeur = true, rc = gv_coeur_de(tous, n + 1, &e->verite);
    if (rc == GC_OK) e->has_verite = true;
    gv_plan plan;
    if (rc == GC_OK) {
        for (size_t i = 0; i < n; i++) memcpy(marq[i], autres[i]->arp, sizeof marq[i]);
        int r = gv_plan_du_reseau((const double (*)[3])marq, n, &plan);
        if (r == GC_NONE) {
            ge_ds_cat(err, "plan du réseau");
            rc = GC_ERR_DOMAIN;
        } else rc = r;
    }
    double est = 0, nord = 0;
    ge_ds *tx = &e->texte;
    if (rc == GC_OK) {
        for (size_t i = 0; i < n; i++) gv_plan_projeter(&plan, marq[i], &coords[2 * i], &coords[2 * i + 1]);
        gv_plan_projeter(&plan, cible->arp, &est, &nord);
        ge_ds_cat(tx, "# station,est_m,nord_m,h_m\n");
        for (size_t i = 0; i <= n; i++) {
            const gv_station *s = tous[i];
            ge_ds_cat(tx, "# ");
            ge_ds_sv(tx, sv_s(&s->nom));
            ge_ds_ch(tx, ',');
            gv_ds_f(tx, i < n ? coords[2 * i] : est, 1);
            ge_ds_ch(tx, ',');
            gv_ds_f(tx, i < n ? coords[2 * i + 1] : nord, 1);
            ge_ds_ch(tx, ',');
            gv_ds_f(tx, ge_geodetic_from_ecef(s->arp).h, 1);
            ge_ds_ch(tx, '\n');
        }
        ge_ds_cat(tx, "sod,ancre,t0,t1,t2,w0,w1,w2,de_mm,dn_mm,du_mm,ku,n_pos,z_vrai_mm");
        for (size_t i = 0; i < n; i++) ge_ds_ch(tx, ','), ge_ds_sv(tx, court4(autres[i]));
        for (size_t i = 0; i <= n; i++) ge_ds_cat(tx, ",v_"), ge_ds_sv(tx, court4(tous[i]));
        ge_ds_ch(tx, '\n');
    }
    bool has_visees = gv_options_lire(&e->o, "visees") != nullptr;
    if (has_visees) ge_ds_cat(&e->visees, "sod,sat,az_deg,el_deg,e_mm\n");
    ge_epoch_obs *deplacees = calloc(n + 1, sizeof *deplacees);
    bool *a_dep = calloc(n + 1, sizeof *a_dep);
    const ge_epoch_obs **bases = calloc(n + 2, sizeof *bases);
    bool *hz = calloc(n + 2, sizeof *hz);
    double *z = calloc(n + 2, sizeof *z);
    bool *hzv = calloc(n + 2, sizeof *hzv);
    double *zv = calloc(n + 2, sizeof *zv);
    if (!deplacees || !a_dep || !bases || !hz || !z || !hzv || !zv) rc = GC_ERR_NOMEM;
    for (size_t k = 0; rc == GC_OK && k < cible->n_index; k++) {
        int64_t cle = cible->index[k].sec;
        int64_t sod = gc_rem_euclid(cle, GE_DAY_S);
        if (sod < debut || sod >= fin) continue;
        const ge_epoch_obs *obs_c = &cible->obs.epochs[cible->index[k].i];
        double depuis = (double)gc_wrap_sub(sod, debut);
        for (size_t i = 0; rc == GC_OK && i < n; i++) {
            const gv_station *s = autres[i];
            double h = -0.0;
            for (size_t q = 0; q < e->n_dep; q++) {
                const deplacement *d = &e->dep[q];
                if (s->nom.len >= d->nom.len && memcmp(s->nom.s, d->nom.s ? d->nom.s : "", d->nom.len) == 0 &&
                    depuis >= d->apres_s)
                    h += d->haut_m;
            }
            a_dep[i] = false;
            const ge_epoch_obs *o = gv_station_a(s, cle);
            if (h != 0.0 && o) {
                if ((rc = clone_epoque(o, &deplacees[i])) != GC_OK) break;
                gv_deplacer_antenne(&deplacees[i], s->arp, h, &e->nav);
                a_dep[i] = true;
            }
            bases[i] = a_dep[i] ? &deplacees[i] : o;
        }
        ge_net_epoch ep = {0}, ep_v = {0};
        gv_resultat champ = {0};
        gv_ecart_liaison *ec = nullptr, *ecv = nullptr;
        size_t nec = 0, necv = 0;
        if (rc == GC_OK) rc = ge_net_core_process(&e->coeur, obs_c->t, bases, n, &e->nav, &ep);
        bases[n] = obs_c;
        if (rc == GC_OK) rc = ge_net_core_process(&e->verite, obs_c->t, bases, n + 1, &e->nav, &ep_v);
        if (rc == GC_OK) rc = gv_interpoler(&e->coeur, &ep, est, nord, coords, n, GV_LINEAIRE, &champ);
        if (rc == GC_OK && champ.has_ancrage && champ.has_triangle && champ.interieur) {
            size_t ancre = champ.ancrage, tr = champ.triangle;
            double doy = ge_day_of_year(obs_c->t);
            rc = gv_ecarts(&e->coeur, &ep, doy, &ec, &nec);
            if (rc == GC_OK) rc = gv_ajuster(n, ec, nec, ancre, hz, z);
            if (rc == GC_OK) rc = gv_ecarts(&e->verite, &ep_v, doy, &ecv, &necv);
            if (rc == GC_OK) rc = gv_ajuster(n + 1, ecv, necv, ancre, hzv, zv);
            bool has_pos = false;
            double pos[4];
            size_t npos = 0;
            if (rc == GC_OK)
                rc = erreur_position(e, &ep_v, &champ, cible->arp, n, obs_c->t, sod, has_visees ? &e->visees : nullptr,
                                     &has_pos, pos, &npos);
            if (rc == GC_OK) {
                const size_t *tri = e->coeur.triangles[tr].stations;
                gv_ds_i(tx, sod);
                ge_ds_ch(tx, ',');
                ge_ds_sv(tx, court4(autres[ancre]));
                for (int q = 0; q < 3; q++) ge_ds_ch(tx, ','), ge_ds_sv(tx, court4(autres[tri[q]]));
                for (int q = 0; q < 3; q++) ge_ds_ch(tx, ','), gv_ds_f(tx, champ.poids[q], 3);
                ge_ds_ch(tx, ',');
                if (has_pos) {
                    gv_ds_f(tx, pos[0] * 1e3, 1);
                    ge_ds_ch(tx, ',');
                    gv_ds_f(tx, pos[1] * 1e3, 1);
                    ge_ds_ch(tx, ',');
                    gv_ds_f(tx, pos[2] * 1e3, 1);
                    ge_ds_ch(tx, ',');
                    gv_ds_f(tx, pos[3], 3);
                    ge_ds_ch(tx, ',');
                    gv_ds_u(tx, npos);
                } else {
                    ge_ds_cat(tx, ",,,,0");
                }
                ge_ds_ch(tx, ',');
                if (hzv[n]) gv_ds_f(tx, zv[n] * 1e3, 1);
                for (size_t i = 0; i < n; i++) {
                    ge_ds_ch(tx, ',');
                    if (hz[i]) gv_ds_f(tx, z[i] * 1e3, 1);
                }
                for (size_t i = 0; i <= n; i++) {
                    ge_ds_ch(tx, ',');
                    if (hzv[i]) gv_ds_f(tx, zv[i] * 1e3, 1);
                }
                ge_ds_ch(tx, '\n');
            }
        }
        free(ec);
        free(ecv);
        gv_resultat_free(&champ);
        ge_net_epoch_free(&ep);
        ge_net_epoch_free(&ep_v);
        for (size_t i = 0; i < n; i++)
            if (a_dep[i]) ge_epoch_obs_free(&deplacees[i]), a_dep[i] = false;
        if (tx->oom || e->visees.oom) rc = GC_ERR_NOMEM;
    }
    free(deplacees);
    free(a_dep);
    free(bases);
    free(hz);
    free(z);
    free(hzv);
    free(zv);
    free(tous);
    free(marq);
    free(coords);
    if (rc != GC_OK) return rc;
    ge_ds_sv(&e->chemin, ge_sv_cstr(""));
    e->chemin.len = 0;
    ge_ds_sv(&e->chemin, sortie);
    ge_ds_cat(&e->chemin, "");
    if (e->chemin.oom) return GC_ERR_NOMEM;
    if ((rc = gv_ecrire_fichier(e->chemin.s, tx->s, tx->len, err)) != GC_OK) return rc;
    if (has_visees) {
        const ge_sv *vp = gv_options_lire(&e->o, "visees");
        e->chemin.len = 0;
        ge_ds_sv(&e->chemin, *vp);
        ge_ds_cat(&e->chemin, "");
        if (e->chemin.oom) return GC_ERR_NOMEM;
        if ((rc = gv_ecrire_fichier(e->chemin.s, e->visees.s, e->visees.len, err)) != GC_OK) return rc;
    }
    return GC_OK;
}

int gv_humide_lancer(size_t argc, char *const *argv)
{
    etat_humide e = {0};
    ge_nav_store_default(&e.nav);
    ge_ds err = {0};
    int rc = executer(&e, argc, argv, &err);
    liberer(&e);
    if (rc == GC_OK) {
        ge_ds_free(&err);
        return 0;
    }
    ge_ds m = {0};
    ge_ds_cat(&m, "gnss-vrs humide : ");
    if (rc == GC_ERR_DOMAIN) ge_ds_catn(&m, err.s ? err.s : "", err.len);
    else ge_ds_cat(&m, "mémoire insuffisante");
    ge_ds_ch(&m, '\n');
    gv_sortie_erreur(&m);
    ge_ds_free(&m);
    ge_ds_free(&err);
    return 1;
}
