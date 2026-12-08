/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Rover simulé : les vraies mesures de la station retirée, rejouées au rythme de l'horloge,
 * abonné au caster avec une GGA (voie « vrs ») et, avec `--proche`, à la base réelle la plus
 * proche (voie « proche »). Port de crates/gnss-vrs/src/repetition/mobile.rs.
 *
 * Le Rust lit chaque abonnement dans un fil (`suivre`) et passe les événements par un canal ;
 * ici les abonnements sont dans la boucle libevent du programme (gv_rep_abo.c), qui tourne
 * pendant les attentes du rover. Les événements sont rangés dans le même ordre ; l'heure de
 * réception notée (`delai_s`, une mesure du temps) peut différer de quelques millisecondes. */
#define _POSIX_C_SOURCE 200809L
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_geo.h"
#include "gnss_codec/gc_rs.h"
#include "gnss_codec/gc_station.h"
#include "gnss_engine/ge_baseline.h"
#include "gnss_engine/ge_stream.h"
#include "gv_rep_abo.h"
#include "gv_repetition.h"

#define ENTETE "sod,voie,etat,delai_s,station,plan_mm,haut_mm,n_sat,ratio,ecart_reference_m"

static ge_sv sv_s(const ge_string *s) { return ge_sv_of(s->s ? s->s : "", s->len); }

typedef struct {
    int64_t k;
    ge_epoch_obs obs;
    ge_epoch recu;
} recue;

typedef struct {
    uint64_t fixes, fausses, justes;
    double somme_plan, somme_haut, pire_plan, pire_haut;
    bool has_premiere;
    double premiere_s;
} mesures;

typedef struct {
    const char *nom;
    recue *ep; /* triées par clé */
    size_t n_ep, cap_ep;
    bool has_position, non_physique;
    uint16_t id;
    double xyz[3];
    bool has_materiel;
    gc_receiver_info materiel;
    bool has_ligne;
    ge_baseline ligne;
    bool has_reference;
    double reference[3];
    mesures m;
    double *delais;
    size_t n_delais, cap_delais;
    uint64_t calculees, sans, repli, reprises, echecs;
} voie;

/* Un abonnement : sa voie, son décodeur (gardé d'une connexion à l'autre), ses trames. */
typedef struct {
    struct prog *p;
    size_t voie;
    ge_feeder dec;
    gc_framer trames;
    gv_abo *abo;
    bool ok;
} suivi;

typedef struct prog {
    struct event_base *base;
    gv_horloge h;
    voie voies[2];
    size_t n_voies;
    int rc;
} prog;

static void voie_free(voie *v)
{
    for (size_t i = 0; i < v->n_ep; i++) ge_epoch_obs_free(&v->ep[i].obs);
    free(v->ep);
    if (v->has_ligne) ge_baseline_free(&v->ligne);
    free(v->delais);
}

static size_t rang_ep(const voie *v, int64_t k, bool *t)
{
    size_t lo = 0, hi = v->n_ep;
    while (lo < hi) {
        size_t m = lo + (hi - lo) / 2;
        if (v->ep[m].k == k) {
            *t = true;
            return m;
        }
        if (v->ep[m].k < k) lo = m + 1;
        else hi = m;
    }
    *t = false;
    return lo;
}

static bool a_epoque(const voie *v, int64_t k)
{
    bool t;
    (void)rang_ep(v, k, &t);
    return t;
}

/* `retain(|cle| *cle > k)`. */
static void garder_apres(voie *v, int64_t k)
{
    size_t j = 0;
    for (size_t i = 0; i < v->n_ep; i++) {
        if (v->ep[i].k > k) v->ep[j++] = v->ep[i];
        else ge_epoch_obs_free(&v->ep[i].obs);
    }
    v->n_ep = j;
}

/* `ranger(Epoque)` : l'époque est prise. */
static int ranger_epoque(voie *v, ge_epoch_obs *obs, ge_epoch recu)
{
    int64_t k = gc_wrap_add(obs->t.sec, gc_f64_as_i64(round(obs->t.frac)));
    bool t;
    size_t i = rang_ep(v, k, &t);
    if (t) {
        ge_epoch_obs_free(&v->ep[i].obs);
        v->ep[i] = (recue){k, *obs, recu};
        return GC_OK;
    }
    if (v->n_ep == v->cap_ep) {
        size_t nc = v->cap_ep ? 2 * v->cap_ep : 16;
        recue *g = realloc(v->ep, nc * sizeof *g);
        if (!g) return GC_ERR_NOMEM;
        v->ep = g;
        v->cap_ep = nc;
    }
    memmove(v->ep + i + 1, v->ep + i, (v->n_ep - i) * sizeof *v->ep);
    v->ep[i] = (recue){k, *obs, recu};
    v->n_ep++;
    return GC_OK;
}

static void sur_connexion(void *ctx)
{
    suivi *s = ctx;
    ge_feeder_reset_framing(&s->dec);
    gc_framer_free(&s->trames);
    gc_framer_init(&s->trames);
}

static void sur_donnees(void *ctx, const uint8_t *p, size_t n)
{
    suivi *s = ctx;
    prog *pr = s->p;
    if (pr->rc != GC_OK) return;
    voie *v = &pr->voies[s->voie];
    ge_epoch recu = gv_horloge_maintenant(&pr->h);
    if (gc_framer_push(&s->trames, p, n) != GC_OK) {
        pr->rc = GC_ERR_NOMEM;
        return;
    }
    gc_frame f;
    while (gc_framer_next_frame(&s->trames, &f) == GC_OK) {
        size_t off, len;
        gc_frame_payload(f.raw, f.len, &off, &len);
        uint16_t t = gc_frame_msg_type(f.raw, f.len);
        if (t == 1005 || t == 1006) {
            gc_station_position sp;
            if (gc_decode_1005(f.raw + off, len, &sp) == GC_OK) {
                v->has_position = true;
                v->id = sp.station_id;
                v->xyz[0] = sp.x;
                v->xyz[1] = sp.y;
                v->xyz[2] = sp.z;
                v->non_physique = sp.non_physical;
            }
        } else if (t == 1033) {
            gc_receiver_info info;
            if (gc_decode_1033(f.raw + off, len, &info) == GC_OK) {
                v->has_materiel = true;
                v->materiel = info;
            }
        }
    }
    ge_epoch_obs *eps = nullptr;
    size_t ne = 0;
    if (ge_feeder_push(&s->dec, p, n, recu, &eps, &ne) != GC_OK) pr->rc = GC_ERR_NOMEM;
    for (size_t i = 0; i < ne; i++) {
        if (pr->rc == GC_OK && ranger_epoque(v, &eps[i], recu) == GC_OK) continue;
        if (pr->rc == GC_OK) pr->rc = GC_ERR_NOMEM;
        ge_epoch_obs_free(&eps[i]);
    }
    free(eps);
}

static int suivi_nouveau(prog *pr, suivi *s, size_t voie_i, const char *caster, ge_sv mountpoint, bool gga,
                         ge_geodetic vrai, const bool *arret)
{
    *s = (suivi){.p = pr, .voie = voie_i};
    ge_feeder_new(&s->dec);
    gc_framer_init(&s->trames);
    s->ok = true;
    gv_abo_reglages r = {.base = pr->base,
                         .mode = GV_ABO_ROVER,
                         .caster = caster,
                         .horloge = &pr->h,
                         .avec_gga = gga,
                         .lat_deg = gc_to_degrees(vrai.lat),
                         .lon_deg = gc_to_degrees(vrai.lon),
                         .alt_m = vrai.h,
                         .arret = arret,
                         .donnees = sur_donnees,
                         .connecte = sur_connexion,
                         .ctx = s};
    return gv_abo_nouveau(&r, mountpoint.p, mountpoint.n, &s->abo);
}

static void suivi_free(suivi *s)
{
    if (!s->ok) return;
    gv_abo_free(s->abo);
    ge_feeder_free(&s->dec);
    gc_framer_free(&s->trames);
    s->ok = false;
}

/* `noter` : rend l'écart en plan et en hauteur (m). */
static void noter(const ge_ppp_solution *sol, const double vrai[3], mesures *m, ge_epoch depart, double *plan,
                  double *haut)
{
    ge_geodetic g = ge_geodetic_from_ecef(vrai);
    double d[3], enu[3];
    ge_sub(sol->pos, vrai, d);
    ge_geodetic_to_enu(&g, d, enu);
    *plan = sqrt(enu[0] * enu[0] + enu[1] * enu[1]);
    *haut = enu[2];
    if (!sol->fixed) return;
    m->fixes++;
    if (*plan > GV_SEUIL_PLAN_M || fabs(*haut) > GV_SEUIL_HAUT_M) {
        m->fausses++;
    } else {
        m->justes++;
        m->somme_plan += *plan;
        m->somme_haut += *haut;
    }
    if (*plan > m->pire_plan) m->pire_plan = *plan;
    if (fabs(*haut) > fabs(m->pire_haut)) m->pire_haut = *haut;
    if (!m->has_premiere) {
        m->has_premiere = true;
        m->premiere_s = ge_epoch_diff(sol->t, depart);
    }
}

static int delai_push(voie *v, double d)
{
    if (v->n_delais == v->cap_delais) {
        size_t nc = v->cap_delais ? 2 * v->cap_delais : 256;
        double *g = realloc(v->delais, nc * sizeof *g);
        if (!g) return GC_ERR_NOMEM;
        v->delais = g;
        v->cap_delais = nc;
    }
    v->delais[v->n_delais++] = d;
    return GC_OK;
}

/* `calculer` : la fin de la ligne du journal dans *l. */
static int calculer(voie *v, int64_t k, const ge_epoch_obs *obs, const gv_rep_fichier *cible, const ge_antex *atx,
                    const ge_nav_store *nav, ge_epoch depart, ge_ds *l)
{
    bool t;
    size_t i = rang_ep(v, k, &t);
    if (!t) {
        v->sans++;
        ge_ds_cat(l, "sans,,,,,,,");
        return GC_OK;
    }
    recue r = v->ep[i];
    memmove(v->ep + i, v->ep + i + 1, (v->n_ep - i - 1) * sizeof *v->ep);
    v->n_ep--;
    int rc = GC_OK;
    double delai = ge_epoch_diff(r.recu, obs->t);
    if (!v->has_position) {
        v->sans++;
        ge_ds_cat(l, "sans_position,");
        gv_ds_f(l, delai, 3);
        ge_ds_cat(l, ",,,,,,");
        goto fin;
    }
    if (strcmp(v->nom, "vrs") == 0 && !v->non_physique) {
        v->repli++;
        ge_ds_cat(l, "repli,");
        gv_ds_f(l, delai, 3);
        ge_ds_ch(l, ',');
        gv_ds_u(l, v->id);
        ge_ds_cat(l, ",,,,,");
        goto fin;
    }
    if ((rc = delai_push(v, delai)) != GC_OK) goto fin;
    double d3[3];
    bool deplace = true;
    if (v->has_reference) {
        ge_sub(v->reference, v->xyz, d3);
        deplace = ge_norm(d3) > 0.01;
    }
    if (deplace) {
        if (v->has_ligne) {
            v->reprises++;
            ge_baseline_free(&v->ligne);
            v->has_ligne = false;
        }
        ge_baseline_config cfg;
        ge_baseline_config_default(&cfg);
        const ge_antenna_model *ref = nullptr;
        if (v->has_materiel) {
            ge_antenna_match how;
            ref = ge_antex_receiver_or_no_radome(atx, v->materiel.antenna.s, v->materiel.antenna.len,
                                                 v->materiel.antenna_serial.s, v->materiel.antenna_serial.len, &how);
        }
        /* `antennes_ligne` */
        if (v->non_physique) {
            cfg.ref_antenna = nullptr;
            cfg.ppp.rcv_antenna = cible->antenne;
        } else if (ref && cible->antenne) {
            cfg.ref_antenna = ref;
            cfg.ppp.rcv_antenna = cible->antenne;
        } else {
            cfg.ref_antenna = nullptr;
            cfg.ppp.rcv_antenna = nullptr;
        }
        cfg.avoid_gps_l2w_a = v->has_materiel && ge_l2w_unreliable(v->materiel.receiver.s, v->materiel.receiver.len);
        ge_sv rt = sv_s(&cible->obs.header.receiver_type);
        cfg.avoid_gps_l2w_b = ge_l2w_unreliable(rt.p, rt.n);
        if (cfg.ppp.has_ar) cfg.ppp.ar.min_arc_step_s = 30.0;
        cfg.ppp.noise_correlation_s = GV_CORRELATION_MESURES_S;
        if ((rc = ge_baseline_new(&v->ligne, &cfg, v->xyz)) != GC_OK) goto fin;
        v->has_ligne = true;
        v->has_reference = true;
        memcpy(v->reference, v->xyz, sizeof v->reference);
    }
    v->calculees++;
    ge_sub(v->xyz, cible->arp, d3);
    double ecart = ge_norm(d3);
    ge_ppp_solution sol;
    ge_ppp_error perr;
    int r2 = ge_baseline_process_pair(&v->ligne, &r.obs, obs, nav, &sol, &perr);
    if (r2 == GC_OK) {
        double plan, haut;
        noter(&sol, cible->arp, &v->m, depart, &plan, &haut);
        ge_ds_cat(l, sol.fixed ? "fixe," : "flottant,");
        gv_ds_f(l, delai, 3);
        ge_ds_ch(l, ',');
        gv_ds_u(l, v->id);
        ge_ds_ch(l, ',');
        gv_ds_f(l, plan * 1000.0, 1);
        ge_ds_ch(l, ',');
        gv_ds_f(l, haut * 1000.0, 1);
        ge_ds_ch(l, ',');
        gv_ds_u(l, sol.n_sat);
        ge_ds_ch(l, ',');
        gv_ds_f(l, sol.ratio, 2);
        ge_ds_ch(l, ',');
        gv_ds_f(l, ecart, 3);
        ge_ppp_solution_free(&sol);
    } else if (r2 == GC_ERR_DOMAIN) {
        v->echecs++;
        ge_ds_cat(l, "echec,");
        gv_ds_f(l, delai, 3);
        ge_ds_ch(l, ',');
        gv_ds_u(l, v->id);
        ge_ds_cat(l, ",,,,,");
        gv_ds_f(l, ecart, 3);
    } else {
        rc = r2;
    }
fin:
    ge_epoch_obs_free(&r.obs);
    if (rc == GC_OK && l->oom) rc = GC_ERR_NOMEM;
    return rc;
}

/* Éphéméride à livrer au récepteur du rover, à son instant de diffusion. */
typedef struct {
    ge_epoch d;
    size_t ordre;
    ge_ephemeris e;
} a_venir;

/* Tri du Rust (`b.0.diff(a.0)` comparé à 0, stable) : instants décroissants. */
static int cmp_a_venir(const void *x, const void *y)
{
    const a_venir *a = x, *b = y;
    int c = gc_total_cmp(ge_epoch_diff(b->d, a->d), 0.0);
    if (c) return c;
    return a->ordre < b->ordre ? -1 : a->ordre > b->ordre;
}

/* `nombre(v, d)` : `null` sans valeur finie. */
static void nombre(ge_ds *d, bool has, double v, int dec)
{
    if (has && isfinite(v)) gv_ds_f(d, v, dec);
    else ge_ds_cat(d, "null");
}

static void bilan(ge_ds *d, const gv_rep_fichier *cible, uint64_t epoques, const voie *voies, size_t nv)
{
    ge_ds_cat(d, "{\n  \"cible\": \"");
    ge_ds_sv(d, gv_rep_court(cible));
    ge_ds_cat(d, "\",\n  \"epoques\": ");
    gv_ds_u(d, epoques);
    ge_ds_cat(d, ",\n  \"voies\": {\n");
    for (size_t i = 0; i < nv; i++) {
        const voie *v = &voies[i];
        const mesures *m = &v->m;
        double c;
        if (i) ge_ds_cat(d, ",\n");
        ge_ds_cat(d, "    \"");
        ge_ds_cat(d, v->nom);
        ge_ds_cat(d, "\": {\"calculees\": ");
        gv_ds_u(d, v->calculees);
        ge_ds_cat(d, ", \"sans_correction\": ");
        gv_ds_u(d, v->sans);
        ge_ds_cat(d, ", \"repli_base_proche\": ");
        gv_ds_u(d, v->repli);
        ge_ds_cat(d, ", \"echecs\": ");
        gv_ds_u(d, v->echecs);
        ge_ds_cat(d, ", \"reprises\": ");
        gv_ds_u(d, v->reprises);
        ge_ds_cat(d, ", \"fixees\": ");
        gv_ds_u(d, m->fixes);
        ge_ds_cat(d, ", \"justes\": ");
        gv_ds_u(d, m->justes);
        ge_ds_cat(d, ", \"fausses\": ");
        gv_ds_u(d, m->fausses);
        ge_ds_cat(d, ", \"plan_mm\": ");
        nombre(d, m->justes > 0, m->somme_plan / (double)(m->justes ? m->justes : 1) * 1000.0, 1);
        ge_ds_cat(d, ", \"haut_mm\": ");
        nombre(d, m->justes > 0, m->somme_haut / (double)(m->justes ? m->justes : 1) * 1000.0, 1);
        ge_ds_cat(d, ", \"pire_plan_mm\": ");
        nombre(d, true, m->pire_plan * 1000.0, 1);
        ge_ds_cat(d, ", \"pire_haut_mm\": ");
        nombre(d, true, m->pire_haut * 1000.0, 1);
        ge_ds_cat(d, ", \"premiere_fixation_s\": ");
        nombre(d, m->has_premiere, m->premiere_s, 0);
        ge_ds_cat(d, ", \"delai_median_s\": ");
        bool h = gv_rep_centile(v->delais, v->n_delais, 50.0, &c);
        nombre(d, h, c, 3);
        ge_ds_cat(d, ", \"delai_p95_s\": ");
        h = gv_rep_centile(v->delais, v->n_delais, 95.0, &c);
        nombre(d, h, c, 3);
        ge_ds_cat(d, ", \"delai_max_s\": ");
        h = gv_rep_centile(v->delais, v->n_delais, 100.0, &c);
        nombre(d, h, c, 3);
        ge_ds_ch(d, '}');
    }
    ge_ds_cat(d, "\n  }\n}");
}

/* Lignes déjà au journal : (seconde, voie) -> reste de la ligne. */
typedef struct {
    int64_t s;
    ge_sv voie, reste;
    bool pris;
} deja_t;

static int cmp_deja(const void *x, const void *y)
{
    const deja_t *a = x, *b = y;
    if (a->s != b->s) return a->s < b->s ? -1 : 1;
    return ge_sv_cmp(a->voie, b->voie);
}

static deja_t *trouver_deja(deja_t *d, size_t n, int64_t s, const char *voie)
{
    deja_t cle = {.s = s, .voie = ge_sv_cstr(voie)};
    deja_t *r = bsearch(&cle, d, n, sizeof *d, cmp_deja);
    return r && !r->pris ? r : nullptr;
}

typedef struct {
    prog *p;
    int64_t k;
    const bool *telle_quelle;
} attente_ctx;

static bool toutes_la(void *c)
{
    attente_ctx *a = c;
    for (size_t i = 0; i < a->p->n_voies; i++)
        if (!a->telle_quelle[i] && !a_epoque(&a->p->voies[i], a->k)) return false;
    return a->p->rc != GC_OK || true;
}

static bool jamais(void *c)
{
    (void)c;
    return false;
}

static void dire(ge_ds *d)
{
    if (!d->oom) gv_sortie_erreur(d);
    d->len = 0;
    if (d->s) d->s[0] = 0;
}

typedef struct {
    uint64_t lignes, identiques, differentes;
} rejoue_t;

static void rejoue_noter(rejoue_t *r, bool identique, int64_t seconde, const char *voie, ge_ds *msg)
{
    r->lignes++;
    if (identique) {
        r->identiques++;
        return;
    }
    r->differentes++;
    if (r->differentes <= 20) {
        ge_ds_cat(msg, "mobile : rattrapage : ");
        gv_ds_i(msg, seconde);
        ge_ds_cat(msg, " s, voie ");
        ge_ds_cat(msg, voie);
        ge_ds_cat(msg, " : ligne différente de l'origine\n");
        dire(msg);
    }
}

int gv_rep_mobile(const gv_rep_options *o, ge_ds *err)
{
    prog pr = {0};
    gv_reprise reprise = {0};
    gv_rep_jeu jeu = {0};
    gv_rep_fichier cible = {0};
    suivi suivis[3] = {0};
    ge_ds msg = {0}, ligne = {0}, b = {0};
    ge_string *anciennes = nullptr;
    size_t n_anciennes = 0;
    deja_t *deja = nullptr;
    size_t n_deja = 0;
    FILE *journal = nullptr;
    char *caster = nullptr, *service = nullptr, *chemin = nullptr;
    a_venir *av = nullptr;
    size_t n_av = 0;
    ge_nav_store nav;
    ge_nav_store_default(&nav);
    nav.gal_prefer_inav = false;
    bool fin_du_direct = false, retour_en_attente = false;
    int rc = gv_reprise_rejoindre(o, &pr.h, &reprise, err);
    if (rc != GC_OK) {
        ge_nav_store_free(&nav);
        return rc;
    }
    pr.base = event_base_new();
    if (!pr.base) {
        rc = GC_ERR_NOMEM;
        goto sortie;
    }
    if ((rc = gv_rep_jeu_ouvrir(o, &jeu, err)) != GC_OK) goto sortie;
    ge_sv cn;
    size_t ci;
    if ((rc = gv_rep_requis(o, "cible", &cn, err)) != GC_OK) goto sortie;
    if ((rc = gv_rep_nom_complet(&jeu, cn, &ci, err)) != GC_OK) goto sortie;
    if ((rc = gv_rep_charger(&jeu, sv_s(&jeu.stations[ci]), &cible, err)) != GC_OK) goto sortie;
    int64_t debut, fin;
    if ((rc = gv_rep_fenetre(o, &debut, &fin, err)) != GC_OK) goto sortie;
    if ((rc = gv_rep_requis_c(o, "caster", &caster, err)) != GC_OK) goto sortie;
    double attente;
    if ((rc = gv_rep_nombre(o, "attente-s", 10.0, &attente, err)) != GC_OK) goto sortie;
    attente = fmax(attente, 0.0);
    ge_geodetic vrai = ge_geodetic_from_ecef(cible.arp);
    ge_ds_cat(&msg, "mobile : ");
    ge_ds_sv(&msg, gv_rep_court(&cible));
    ge_ds_cat(&msg, " à ");
    gv_ds_f(&msg, gc_to_degrees(vrai.lat), 6);
    ge_ds_ch(&msg, ' ');
    gv_ds_f(&msg, gc_to_degrees(vrai.lon), 6);
    ge_ds_ch(&msg, ' ');
    gv_ds_f(&msg, vrai.h, 3);
    ge_ds_cat(&msg, " m, ");
    gv_ds_u(&msg, cible.obs.n_epochs);
    ge_ds_cat(&msg, " époques dans le fichier\n");
    dire(&msg);

    pr.voies[0] = (voie){.nom = "vrs"};
    pr.n_voies = 1;
    const ge_sv *proche = gv_rep_texte(o, "proche");
    if (proche) {
        pr.voies[1] = (voie){.nom = "proche"};
        pr.n_voies = 2;
        if ((rc = suivi_nouveau(&pr, &suivis[1], 1, caster, *proche, false, vrai, nullptr)) != GC_OK) goto sortie;
    }
    const ge_sv *jv = gv_rep_texte(o, "journal");
    if (jv) {
        chemin = gv_rep_cstr(*jv);
        if (!chemin) {
            rc = GC_ERR_NOMEM;
            goto sortie;
        }
        if ((rc = gv_reprise_journal(&reprise, chemin, ENTETE, &journal, &anciennes, &n_anciennes, err)) != GC_OK)
            goto sortie;
        deja = calloc(n_anciennes + 1, sizeof *deja);
        if (!deja) {
            rc = GC_ERR_NOMEM;
            goto sortie;
        }
        for (size_t i = 0; i < n_anciennes; i++) {
            ge_sv l = sv_s(&anciennes[i]);
            const char *c1 = memchr(l.p, ',', l.n);
            if (!c1) continue;
            const char *c2 = memchr(c1 + 1, ',', l.n - (size_t)(c1 + 1 - l.p));
            if (!c2) continue;
            int64_t s;
            if (!ge_parse_int(ge_sv_of(l.p, (size_t)(c1 - l.p)), INT64_MIN, INT64_MAX, &s)) continue;
            deja_t d = {s, ge_sv_of(c1 + 1, (size_t)(c2 - c1 - 1)), ge_sv_of(c2 + 1, l.n - (size_t)(c2 + 1 - l.p)), false};
            /* `BTreeMap::insert` : la dernière ligne d'une clé l'emporte. */
            bool remplace = false;
            for (size_t k = 0; k < n_deja && !remplace; k++)
                if (deja[k].s == d.s && ge_sv_eq_sv(deja[k].voie, d.voie)) deja[k] = d, remplace = true;
            if (!remplace) deja[n_deja++] = d;
        }
        qsort(deja, n_deja, sizeof *deja, cmp_deja);
    }
    bool has_derniere = n_deja > 0;
    int64_t derniere_ancienne = has_derniere ? deja[n_deja - 1].s : 0;
    rejoue_t rejoue = {0};
    const ge_sv *mpv = gv_rep_texte(o, "mountpoint");
    ge_sv mountpoint = mpv ? *mpv : ge_sv_cstr("VBS");
    const ge_sv *sv = gv_rep_texte(o, "service");
    if (has_derniere && sv) {
        ge_ds c = {0};
        gv_ds_f(&c, gc_to_degrees(vrai.lat), 6);
        ge_ds_ch(&c, '/');
        gv_ds_f(&c, gc_to_degrees(vrai.lon), 6);
        ge_ds_ch(&c, '/');
        gv_ds_f(&c, vrai.h, 1);
        service = gv_rep_cstr(*sv);
        if (c.oom || !service) {
            ge_ds_free(&c);
            rc = GC_ERR_NOMEM;
            goto sortie;
        }
        rc = suivi_nouveau(&pr, &suivis[2], 0, service, ge_sv_of(c.s, c.len), false, vrai, &fin_du_direct);
        ge_ds_free(&c);
        if (rc != GC_OK) goto sortie;
        retour_en_attente = true;
    } else {
        if ((rc = suivi_nouveau(&pr, &suivis[0], 0, caster, mountpoint, true, vrai, nullptr)) != GC_OK) goto sortie;
    }

    /* Éphémérides du récepteur du rover : celles du fichier, livrées quand elles sont diffusées. */
    size_t total = 0;
    (void)ge_nav_store_sats(&jeu.nav, nullptr, 0, &total);
    gc_sat *sats = malloc((total + 1) * sizeof *sats);
    if (!sats) {
        rc = GC_ERR_NOMEM;
        goto sortie;
    }
    size_t ns = ge_nav_store_sats(&jeu.nav, sats, total, &total);
    size_t cap_av = 0;
    for (size_t i = 0; i < ns && rc == GC_OK; i++) {
        const ge_ephemeris *e;
        for (size_t k = 0; (e = ge_nav_store_all(&jeu.nav, sats[i], k)); k++) {
            if (n_av == cap_av) {
                size_t nc = cap_av ? 2 * cap_av : 256;
                a_venir *g = realloc(av, nc * sizeof *g);
                if (!g) {
                    rc = GC_ERR_NOMEM;
                    break;
                }
                av = g;
                cap_av = nc;
            }
            av[n_av] = (a_venir){gv_rep_diffusee_a(e), n_av, *e};
            n_av++;
        }
    }
    free(sats);
    if (rc != GC_OK) goto sortie;
    qsort(av, n_av, sizeof *av, cmp_a_venir);

    bool has_depart = false;
    ge_epoch depart = {0};
    uint64_t epoques = 0;
    for (size_t q = 0; q < cible.obs.n_epochs && rc == GC_OK; q++) {
        const ge_epoch_obs *obs = &cible.obs.epochs[q];
        int64_t seconde = gv_rep_sod(obs->t);
        if (seconde < debut || seconde >= fin) continue;
        bool ancienne = has_derniere && seconde <= derniere_ancienne;
        bool rejouee = false;
        for (size_t i = 0; ancienne && i < pr.n_voies && !rejouee; i++)
            rejouee = trouver_deja(deja, n_deja, seconde, pr.voies[i].nom) != nullptr;
        if (ancienne && !rejouee) continue;
        if (!rejouee && gv_horloge_retard_s(&pr.h, obs->t) > 5.0) continue;
        /* `horloge.attendre(obs.t)`, la boucle d'événements tournant pendant l'attente. */
        for (;;) {
            double reste = -gv_horloge_retard_s(&pr.h, obs->t);
            if (!(reste > 0.0)) break;
            gv_boucle_jusqua(pr.base, fmin(reste, 0.5), jamais, nullptr);
            gv_reprise_veiller(&reprise);
        }
        while (n_av > 0 && ge_epoch_diff(av[n_av - 1].d, obs->t) <= 0.0) {
            bool ajoute;
            if ((rc = ge_nav_store_insert(&nav, &av[n_av - 1].e, &ajoute)) != GC_OK) break;
            n_av--;
        }
        if (rc != GC_OK) break;
        if (!has_depart) {
            has_depart = true;
            depart = obs->t;
        }
        epoques++;
        int64_t k = obs->t.sec;
        deja_t *origines[2] = {nullptr, nullptr};
        bool telle_quelle[2] = {false, false};
        for (size_t i = 0; i < pr.n_voies; i++) {
            origines[i] = trouver_deja(deja, n_deja, seconde, pr.voies[i].nom);
            if (origines[i]) {
                origines[i]->pris = true;
                ge_sv r = origines[i]->reste;
                telle_quelle[i] = ge_sv_starts_with(r, "sans,") || ge_sv_starts_with(r, "sans_position,") ||
                                  ge_sv_starts_with(r, "repli,");
            }
        }
        attente_ctx ac = {&pr, k, telle_quelle};
        gv_boucle_jusqua(pr.base, gv_horloge_duree_mur(&pr.h, attente), toutes_la, &ac);
        event_base_loop(pr.base, EVLOOP_NONBLOCK);
        if ((rc = pr.rc) != GC_OK) break;
        for (size_t i = 0; i < pr.n_voies && rc == GC_OK; i++) {
            voie *v = &pr.voies[i];
            if (telle_quelle[i]) {
                if (ge_sv_starts_with(origines[i]->reste, "repli,")) v->repli++;
                else v->sans++;
                rejoue_noter(&rejoue, true, seconde, v->nom, &msg);
                garder_apres(v, k);
                continue;
            }
            size_t n_del = v->n_delais;
            ligne.len = 0;
            if (ligne.s) ligne.s[0] = 0;
            if ((rc = calculer(v, k, obs, &cible, &jeu.atx, &nav, depart, &ligne)) != GC_OK) break;
            if (origines[i]) {
                ge_sv r = origines[i]->reste;
                const char *c1 = memchr(r.p, ',', r.n);
                double d;
                if (c1) {
                    const char *c2 = memchr(c1 + 1, ',', r.n - (size_t)(c1 + 1 - r.p));
                    ge_sv champ = ge_sv_of(c1 + 1, (c2 ? (size_t)(c2 - c1 - 1) : r.n - (size_t)(c1 + 1 - r.p)));
                    if (v->n_delais > n_del && ge_parse_f64(champ, &d)) v->delais[v->n_delais - 1] = d;
                }
                static const size_t IGN[] = {1};
                rejoue_noter(&rejoue, gv_memes_colonnes(r, ge_sv_of(ligne.s, ligne.len), IGN, 1), seconde, v->nom,
                             &msg);
            } else if (journal) {
                fprintf(journal, "%lld,%s,%.*s\n", (long long)seconde, v->nom, (int)ligne.len, ligne.s);
            }
            garder_apres(v, k);
        }
        if (rc != GC_OK) break;
        if (journal) fflush(journal);
        if (rejouee) {
            if (derniere_ancienne == seconde) {
                gv_reprise_rattrape(&reprise, rejoue.lignes, rejoue.identiques, rejoue.differentes);
                fin_du_direct = true;
                if (retour_en_attente) {
                    retour_en_attente = false;
                    if ((rc = suivi_nouveau(&pr, &suivis[0], 0, caster, mountpoint, true, vrai, nullptr)) != GC_OK)
                        break;
                }
            }
        } else {
            gv_reprise_point(&reprise, obs->t, journal);
        }
        if (epoques % 20 == 0) {
            for (size_t i = 0; i < pr.n_voies; i++) {
                const voie *v = &pr.voies[i];
                ge_ds_cat(&msg, "mobile : ");
                gv_ds_i(&msg, seconde);
                ge_ds_cat(&msg, " s, voie ");
                ge_ds_cat(&msg, v->nom);
                ge_ds_cat(&msg, " : ");
                gv_ds_u(&msg, v->calculees);
                ge_ds_cat(&msg, " calculées, ");
                gv_ds_u(&msg, v->m.fixes);
                ge_ds_cat(&msg, " fixées, ");
                gv_ds_u(&msg, v->m.fausses);
                ge_ds_cat(&msg, " fausses, ");
                gv_ds_u(&msg, v->sans);
                ge_ds_cat(&msg, " sans correction, ");
                gv_ds_u(&msg, v->repli);
                ge_ds_cat(&msg, " en repli\n");
                dire(&msg);
            }
        }
    }
    if (rc != GC_OK) goto sortie;
    bilan(&b, &cible, epoques, pr.voies, pr.n_voies);
    ge_ds_ch(&b, '\n');
    if (b.oom) {
        rc = GC_ERR_NOMEM;
        goto sortie;
    }
    gv_sortie(&b);
    const ge_sv *bv = gv_rep_texte(o, "bilan");
    if (bv) {
        char *c = gv_rep_cstr(*bv);
        if (!c) rc = GC_ERR_NOMEM;
        else rc = gv_ecrire_fichier(c, b.s, b.len - 1, err);
        free(c);
    }
sortie:
    for (size_t i = 0; i < 3; i++) suivi_free(&suivis[i]);
    for (size_t i = 0; i < pr.n_voies; i++) voie_free(&pr.voies[i]);
    if (pr.base) event_base_free(pr.base);
    if (journal) fclose(journal);
    for (size_t i = 0; i < n_anciennes; i++) ge_string_free(&anciennes[i]);
    free(anciennes);
    free(deja);
    free(av);
    free(caster);
    free(service);
    free(chemin);
    ge_nav_store_free(&nav);
    ge_ds_free(&msg);
    ge_ds_free(&ligne);
    ge_ds_free(&b);
    gv_rep_fichier_free(&cible);
    gv_rep_jeu_free(&jeu);
    gv_reprise_free(&reprise);
    return rc;
}
