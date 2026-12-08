/* Diagnostic d'une ligne de base, époque par époque : port de crates/gnss-vrs/src/ligne.rs
 * (`gnss-vrs ligne --donnees D --jour AAAA-JJJ --reseau NOM --base AGDE --mobile SET1 …`). */
#define _POSIX_C_SOURCE 200809L
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_rs.h"
#include "gnss_engine/ge_baseline.h"
#include "gnss_vrs/gv_commandes.h"
#include "gv_preuve.h"
#include "gv_outils.h"

/* `cause` : nom court du refus. */
static const char *cause(ge_ar_refusal_kind k)
{
    switch (k) {
    case GE_AR_NO_PHASE_BIAS: return "pas de biais de phase";
    case GE_AR_TOO_FEW_CANDIDATES: return "trop peu de candidats (arc court, élévation, variance)";
    case GE_AR_NUMERICAL: return "covariance non définie";
    case GE_AR_SEARCH_INCOMPLETE: return "recherche interrompue";
    case GE_AR_SINGLE_CANDIDATE: return "un seul candidat";
    case GE_AR_SUCCESS_RATE: return "taux de réussite insuffisant";
    case GE_AR_RATIO: return "test du ratio refusé";
    case GE_AR_INCONSISTENT: return "flottant incohérent avec l'entier";
    case GE_AR_RESIDUAL: return "résidu de phase après fixation";
    case GE_AR_POSITION_NOT_FIXED: return "fixation partielle, position non déterminée";
    case GE_AR_POSITION_IMPRECISE: return "entiers validés, géométrie trop faible";
    case GE_AR_HOLD_RELEASED: return "maintien contredit, retour arrière";
    }
    return "";
}

/* `options` : `--cle valeur`, dans un BTreeMap. */
static int lire_options(size_t argc, char *const *argv, gv_options *o, ge_ds *err)
{
    for (size_t i = 0; i < argc; i += 2) {
        ge_sv cle = ge_sv_cstr(argv[i]);
        if (!ge_sv_starts_with(cle, "--")) {
            ge_ds_cat(err, "option attendue : ");
            ge_ds_sv(err, cle);
            return GC_ERR_DOMAIN;
        }
        ge_sv nom = ge_sv_of(cle.p + 2, cle.n - 2);
        if (i + 1 >= argc) {
            ge_ds_cat(err, "--");
            ge_ds_sv(err, nom);
            ge_ds_cat(err, " : valeur manquante");
            return GC_ERR_DOMAIN;
        }
        if (gv_options_mettre(o, nom, ge_sv_cstr(argv[i + 1])) != GC_OK) return GC_ERR_NOMEM;
    }
    return GC_OK;
}

/* `nombre` : GC_OK (*has, *v) ou GC_ERR_DOMAIN. */
static int nombre(const gv_options *o, const char *cle, bool *has, double *v, ge_ds *err)
{
    const ge_sv *s = gv_options_lire(o, cle);
    *has = false;
    if (!s) return GC_OK;
    if (!ge_parse_f64(*s, v)) {
        ge_ds_cat(err, "--");
        ge_ds_cat(err, cle);
        ge_ds_cat(err, " : nombre attendu, lu « ");
        ge_ds_sv(err, *s);
        ge_ds_cat(err, " »");
        return GC_ERR_DOMAIN;
    }
    *has = true;
    return GC_OK;
}

static int requis(const gv_options *o, const char *cle, ge_sv *v, ge_ds *err)
{
    const ge_sv *s = gv_options_lire(o, cle);
    if (!s) {
        ge_ds_cat(err, "--");
        ge_ds_cat(err, cle);
        ge_ds_cat(err, " manquant");
        return GC_ERR_DOMAIN;
    }
    *v = *s;
    return GC_OK;
}

/* Nom complet d'une station du réseau (`complet`). */
static int complet(const gv_reseau *r, ge_sv court, const char **nom, ge_ds *err)
{
    for (size_t i = 0; i < r->n_stations; i++) {
        ge_sv s = ge_sv_cstr(r->stations[i]);
        if (ge_sv_eq_sv(s, court) || (court.n == 4 && memcmp(s.p, court.p, 4) == 0)) {
            *nom = r->stations[i];
            return GC_OK;
        }
    }
    ge_ds_sv(err, court);
    ge_ds_cat(err, " : station absente du réseau");
    return GC_ERR_DOMAIN;
}

/* Cases : nom -> compte, dans l'ordre des noms. */
typedef struct {
    const char *etat;
    uint64_t n;
} gv_case;

static int case_plus(gv_case **c, size_t *n, size_t *cap, const char *etat)
{
    size_t lo = 0, hi = *n;
    while (lo < hi) {
        size_t m = lo + (hi - lo) / 2;
        int x = strcmp((*c)[m].etat, etat);
        if (x == 0) {
            (*c)[m].n++;
            return GC_OK;
        }
        if (x < 0) lo = m + 1;
        else hi = m;
    }
    if (*n == *cap) {
        size_t nc = *cap ? 2 * *cap : 16;
        gv_case *g = realloc(*c, nc * sizeof *g);
        if (!g) return GC_ERR_NOMEM;
        *c = g;
        *cap = nc;
    }
    memmove(*c + lo + 1, *c + lo, (*n - lo) * sizeof **c);
    (*c)[lo] = (gv_case){etat, 1};
    (*n)++;
    return GC_OK;
}

typedef struct {
    double *v;
    size_t n, cap;
} vecf;

static int vecf_push(vecf *v, double x)
{
    if (v->n == v->cap) {
        size_t nc = v->cap ? 2 * v->cap : 64;
        double *g = realloc(v->v, nc * sizeof *g);
        if (!g) return GC_ERR_NOMEM;
        v->v = g;
        v->cap = nc;
    }
    v->v[v->n++] = x;
    return GC_OK;
}

static int cmp_total(const void *a, const void *b) { return gc_total_cmp(*(const double *)a, *(const double *)b); }

/* Tri stable par compte décroissant (insertion : peu de cases). */
static void trier_cases(gv_case *c, size_t n)
{
    for (size_t i = 1; i < n; i++) {
        gv_case x = c[i];
        size_t j = i;
        while (j > 0 && c[j - 1].n < x.n) {
            c[j] = c[j - 1];
            j--;
        }
        c[j] = x;
    }
}

static int64_t arrondi_i64(double x) { return gc_f64_as_i64(round(x)); }

typedef struct {
    gv_options o;
    ge_antex atx;
    bool has_atx;
    ge_nav_store nav;
    gv_publies publies;
    gv_station base, mobile;
    bool has_ligne;
    ge_baseline ligne;
    gv_fichier csv;
    gv_case *cases;
    size_t n_cases, cap_cases;
    vecf ratios, candidats;
    ge_ds chemin, txt;
} etat_ligne;

static void liberer(etat_ligne *e)
{
    gv_options_free(&e->o);
    if (e->has_atx) ge_antex_free(&e->atx);
    ge_nav_store_free(&e->nav);
    gv_publies_free(&e->publies);
    gv_station_free(&e->base);
    gv_station_free(&e->mobile);
    if (e->has_ligne) ge_baseline_free(&e->ligne);
    gv_fichier_fermer(&e->csv);
    free(e->cases);
    free(e->ratios.v);
    free(e->candidats.v);
    ge_ds_free(&e->chemin);
    ge_ds_free(&e->txt);
}

static int executer(etat_ligne *e, size_t argc, char *const *argv, ge_ds *err)
{
    int rc = lire_options(argc, argv, &e->o, err);
    if (rc != GC_OK) return rc;
    const gv_options *o = &e->o;
    ge_sv donnees, jour_nom;
    if ((rc = requis(o, "donnees", &donnees, err)) != GC_OK) return rc;
    if ((rc = requis(o, "jour", &jour_nom, err)) != GC_OK) return rc;
    ge_ds jour = {0};
    gv_chemin_joindre(&jour, donnees, jour_nom);
    if (jour.oom) return GC_ERR_NOMEM;
    const ge_sv *rn = gv_options_lire(o, "reseau");
    ge_sv reseau_nom = rn ? *rn : ge_sv_cstr("rgp9");
    const gv_reseau *reseau = gv_reseau_de(reseau_nom.p, reseau_nom.n);
    if (!reseau) {
        ge_ds_cat(err, "réseau inconnu : ");
        ge_ds_sv(err, reseau_nom);
        ge_ds_free(&jour);
        return GC_ERR_DOMAIN;
    }
    bool h1, h2, h3, h4;
    double debut_h = 8.0, heures = 2.0, pas_v = 0, fixer_v = 0;
    double x;
    if ((rc = nombre(o, "debut-h", &h1, &x, err)) != GC_OK) goto fin;
    if (h1) debut_h = x;
    int64_t debut = arrondi_i64(debut_h * 3600.0);
    if ((rc = nombre(o, "heures", &h2, &x, err)) != GC_OK) goto fin;
    if (h2) heures = x;
    int64_t fin_s = gc_wrap_add(debut, arrondi_i64(heures * 3600.0));
    if ((rc = nombre(o, "pas", &h3, &pas_v, err)) != GC_OK) goto fin;
    int64_t pas = h3 ? arrondi_i64(pas_v) : 0;
    bool has_pas = h3 && pas > 1;
    if ((rc = nombre(o, "fixer-pas", &h4, &fixer_v, err)) != GC_OK) goto fin;
    int64_t fixer_pas = h4 ? arrondi_i64(fixer_v) : 0;
    bool has_fixer = h4 && fixer_pas > 1;

    gv_chemin_joindre(&e->chemin, donnees, ge_sv_cstr("igs20.atx"));
    if (e->chemin.oom) {
        rc = GC_ERR_NOMEM;
        goto fin;
    }
    if ((rc = gv_charger_atx(e->chemin.s, &e->atx, err)) != GC_OK) goto fin;
    e->has_atx = true;
    ge_nav_store_default(&e->nav);
    gv_chemin_joindre(&e->chemin, ge_sv_of(jour.s, jour.len), ge_sv_cstr("nav.rnx"));
    ge_string t = {0};
    if ((rc = gv_lire_texte(e->chemin.s, &t, err)) != GC_OK) goto fin;
    size_t n_aj = 0;
    ge_string pe = {0};
    rc = ge_parse_rinex_nav(t.s ? t.s : "", t.len, &e->nav, &n_aj, &pe);
    ge_string_free(&t);
    if (rc == GC_ERR_DOMAIN) {
        ge_ds_cat(err, "navigation : ");
        ge_ds_catn(err, pe.s ? pe.s : "", pe.len);
    }
    ge_string_free(&pe);
    if (rc != GC_OK) goto fin;
    gv_chemin_joindre(&e->chemin, ge_sv_of(jour.s, jour.len), ge_sv_cstr("rgp.snx"));
    if ((rc = gv_lire_texte(e->chemin.s, &t, err)) != GC_OK) goto fin;
    rc = gv_lire_sinex(t.s, t.len, &e->publies, err);
    ge_string_free(&t);
    if (rc != GC_OK) goto fin;
    ge_sv court;
    const char *nom;
    if ((rc = requis(o, "base", &court, err)) != GC_OK) goto fin;
    if ((rc = complet(reseau, court, &nom, err)) != GC_OK) goto fin;
    if ((rc = gv_charger_station(jour.s, nom, strlen(nom), &e->publies, &e->atx, &e->base, err)) != GC_OK) goto fin;
    if ((rc = requis(o, "mobile", &court, err)) != GC_OK) goto fin;
    if ((rc = complet(reseau, court, &nom, err)) != GC_OK) goto fin;
    if ((rc = gv_charger_station(jour.s, nom, strlen(nom), &e->publies, &e->atx, &e->mobile, err)) != GC_OK) goto fin;

    ge_baseline_config cfg;
    gv_reglage(&e->base, &e->mobile, &cfg, nullptr);
    bool hc;
    if ((rc = nombre(o, "correlation-s", &hc, &x, err)) != GC_OK) goto fin;
    if (hc) cfg.ppp.noise_correlation_s = x;
    if ((rc = nombre(o, "arc-s", &hc, &x, err)) != GC_OK) goto fin;
    if (hc && cfg.ppp.has_ar) cfg.ppp.ar.min_arc_step_s = x;
    double correlation = cfg.ppp.noise_correlation_s;
    if ((rc = ge_baseline_new(&e->ligne, &cfg, e->base.arp)) != GC_OK) goto fin;
    e->has_ligne = true;
    const ge_sv *csvp = gv_options_lire(o, "csv");
    bool has_csv = false;
    e->csv.fd = -1;
    if (csvp) {
        ge_ds c = {0};
        ge_ds_sv(&c, *csvp);
        if (c.oom) {
            rc = GC_ERR_NOMEM;
            goto fin;
        }
        rc = gv_fichier_creer(&e->csv, c.s ? c.s : "", err);
        ge_ds_free(&c);
        if (rc != GC_OK) goto fin;
        has_csv = true;
        const char *tete = "sod,etat,plan_mm,haut_mm,n_sat,n_rejetes,ratio,candidats,fixes,taux_reussite\n";
        gv_fichier_ecrire(&e->csv, tete, strlen(tete));
    }

    uint64_t epoques = 0, sans_base = 0, fausses = 0, justes = 0, rejets = 0;
    double somme_plan = 0.0, somme_haut = 0.0;
    bool has_premiere = false;
    int64_t premiere = 0;
    const gv_station *mob = &e->mobile;
    ge_geodetic vrai = ge_geodetic_from_ecef(mob->arp);
    for (size_t k = 0; k < mob->n_index; k++) {
        int64_t cle = mob->index[k].sec;
        int64_t sod = gc_rem_euclid(cle, GE_DAY_S);
        if (sod < debut || sod >= fin_s || (has_pas && sod % pas != 0)) continue;
        epoques++;
        const ge_epoch_obs *obs_base = gv_station_a(&e->base, cle);
        if (!obs_base) {
            sans_base++;
            continue;
        }
        const ge_epoch_obs *obs = &mob->obs.epochs[mob->index[k].i];
        const char *etat;
        ge_ds lc = {0};
        ge_ppp_solution sol;
        ge_ppp_error perr;
        int r = ge_baseline_process_pair(&e->ligne, obs_base, obs, &e->nav, &sol, &perr);
        if (r == GC_OK) {
            rejets += (uint64_t)sol.n_rejected;
            double d[3], enu[3];
            ge_sub(sol.pos, mob->arp, d);
            ge_geodetic_to_enu(&vrai, d, enu);
            double plan = sqrt(enu[0] * enu[0] + enu[1] * enu[1]);
            double haut = enu[2];
            bool compte = !has_fixer || sod % fixer_pas == 0;
            if (sol.has_ar && vecf_push(&e->candidats, (double)sol.ar.n_candidates) != GC_OK) r = GC_ERR_NOMEM;
            if (sol.fixed && compte) {
                if (plan > GV_SEUIL_PLAN_M || fabs(haut) > GV_SEUIL_HAUT_M) {
                    fausses++;
                    etat = "fixée fausse";
                } else {
                    justes++;
                    somme_plan += plan;
                    somme_haut += haut;
                    etat = "fixée juste";
                }
                if (!has_premiere) {
                    has_premiere = true;
                    premiere = gc_wrap_sub(sod, debut);
                }
            } else if (sol.fixed) {
                etat = "fixée hors du pas de fixation";
            } else if (sol.has_ar && sol.ar.has_refusal) {
                if (sol.ar.refusal.kind == GE_AR_RATIO && vecf_push(&e->ratios, sol.ar.refusal.ratio) != GC_OK)
                    r = GC_ERR_NOMEM;
                etat = cause(sol.ar.refusal.kind);
            } else {
                etat = "aucune tentative";
            }
            gv_ds_f(&lc, plan * 1000.0, 1);
            ge_ds_ch(&lc, ',');
            gv_ds_f(&lc, haut * 1000.0, 1);
            ge_ds_ch(&lc, ',');
            gv_ds_u(&lc, sol.n_sat);
            ge_ds_ch(&lc, ',');
            gv_ds_u(&lc, sol.n_rejected);
            ge_ds_ch(&lc, ',');
            gv_ds_f(&lc, sol.ratio, 2);
            ge_ds_ch(&lc, ',');
            gv_ds_u(&lc, sol.has_ar ? sol.ar.n_candidates : 0);
            ge_ds_ch(&lc, ',');
            gv_ds_u(&lc, sol.has_ar ? sol.ar.n_fixed : 0);
            ge_ds_ch(&lc, ',');
            gv_ds_f(&lc, sol.has_ar ? sol.ar.success_rate : 0.0, 4);
            ge_ppp_solution_free(&sol);
        } else if (r == GC_ERR_DOMAIN) {
            etat = "calcul impossible";
            r = GC_OK;
        } else {
            ge_ds_free(&lc);
            rc = r;
            goto fin;
        }
        if (r != GC_OK || case_plus(&e->cases, &e->n_cases, &e->cap_cases, etat) != GC_OK) {
            ge_ds_free(&lc);
            rc = GC_ERR_NOMEM;
            goto fin;
        }
        if (has_csv) {
            ge_ds l = {0};
            gv_ds_i(&l, sod);
            ge_ds_ch(&l, ',');
            ge_ds_cat(&l, etat);
            ge_ds_ch(&l, ',');
            ge_ds_catn(&l, lc.s ? lc.s : "", lc.len);
            ge_ds_ch(&l, '\n');
            if (!l.oom) gv_fichier_ecrire(&e->csv, l.s, l.len);
            ge_ds_free(&l);
        }
        ge_ds_free(&lc);
    }

    double moyenne = NAN;
    if (e->candidats.n) {
        double s = -0.0;
        for (size_t i = 0; i < e->candidats.n; i++) s += e->candidats.v[i];
        moyenne = s / (double)e->candidats.n;
    }
    if (e->ratios.n) qsort(e->ratios.v, e->ratios.n, sizeof *e->ratios.v, cmp_total);
    double mediane = e->ratios.n ? e->ratios.v[e->ratios.n / 2] : NAN;
    ge_ds *d = &e->txt;
    double emax = (double)(epoques > 0 ? epoques : 1);
    ge_ds_cat(d, "# ");
    ge_ds_sv(d, ge_sv_of(e->base.nom.s, e->base.nom.len));
    ge_ds_cat(d, " → ");
    ge_ds_sv(d, ge_sv_of(mob->nom.s, mob->nom.len));
    ge_ds_cat(d, ", ");
    gv_ds_u(d, epoques);
    ge_ds_cat(d, " époques");
    if (has_pas) {
        ge_ds_cat(d, " (une toutes les ");
        gv_ds_i(d, pas);
        ge_ds_cat(d, " s)");
    }
    ge_ds_cat(d, ", corrélation ");
    ge_ds_disp(d, correlation);
    ge_ds_cat(d, " s\n");
    trier_cases(e->cases, e->n_cases);
    for (size_t i = 0; i < e->n_cases; i++) {
        ge_ds_uint(d, e->cases[i].n, 7, false);
        ge_ds_cat(d, " (");
        ge_ds_fixed(d, 100.0 * (double)e->cases[i].n / emax, 5, 1);
        ge_ds_cat(d, " %)  ");
        ge_ds_cat(d, e->cases[i].etat);
        ge_ds_ch(d, '\n');
    }
    if (sans_base > 0) {
        ge_ds_uint(d, sans_base, 7, false);
        ge_ds_cat(d, "            sans mesure de la base\n");
    }
    double jmax = (double)(justes > 0 ? justes : 1);
    ge_ds_cat(d, "fixées justes ");
    gv_ds_u(d, justes);
    ge_ds_cat(d, " (");
    gv_ds_f(d, 100.0 * (double)justes / emax, 1);
    ge_ds_cat(d, " %), fausses ");
    gv_ds_u(d, fausses);
    ge_ds_cat(d, ", 1re fixation ");
    if (has_premiere) {
        gv_ds_i(d, premiere);
        ge_ds_cat(d, " s");
    } else {
        ge_ds_cat(d, "jamais");
    }
    ge_ds_cat(d, ", plan/haut ");
    gv_ds_f(d, somme_plan / jmax * 1000.0, 0);
    ge_ds_ch(d, '/');
    gv_ds_f(d, somme_haut / jmax * 1000.0, 0);
    ge_ds_cat(d, " mm\n");
    ge_ds_cat(d, "candidats par époque ");
    gv_ds_f(d, moyenne, 1);
    ge_ds_cat(d, " ; ratio médian des refus ");
    gv_ds_f(d, mediane, 2);
    ge_ds_cat(d, " ; mesures rejetées par époque ");
    gv_ds_f(d, (double)rejets / emax, 2);
    ge_ds_ch(d, '\n');
    if (d->oom) rc = GC_ERR_NOMEM;
    else gv_sortie(d);
fin:
    ge_ds_free(&jour);
    return rc;
}

int gv_ligne_lancer(size_t argc, char *const *argv)
{
    etat_ligne e = {0};
    e.csv.fd = -1;
    ge_ds err = {0};
    int rc = executer(&e, argc, argv, &err);
    liberer(&e);
    if (rc == GC_OK) {
        ge_ds_free(&err);
        return 0;
    }
    ge_ds m = {0};
    ge_ds_cat(&m, "gnss-vrs ligne : ");
    if (rc == GC_ERR_DOMAIN) ge_ds_catn(&m, err.s ? err.s : "", err.len);
    else ge_ds_cat(&m, "mémoire insuffisante");
    ge_ds_ch(&m, '\n');
    gv_sortie_erreur(&m);
    ge_ds_free(&m);
    ge_ds_free(&err);
    return 1;
}
