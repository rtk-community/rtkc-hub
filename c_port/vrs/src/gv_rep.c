/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Répétition du temps réel : port de crates/gnss-vrs/src/repetition/mod.rs (options, horloge,
 * jeu de fichiers, connexions NTRIP 1, `position`, `fusionner`) et la commande
 * `gnss-vrs repetition …`. */
#define _POSIX_C_SOURCE 200809L
#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdckdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_geo.h"
#include "gnss_codec/gc_rs.h"
#include "gnss_engine/ge_crinex.h"
#include "gnss_vrs/gv_commandes.h"
#include "gv_repetition.h"

static ge_sv sv_s(const ge_string *s) { return ge_sv_of(s->s ? s->s : "", s->len); }

static void err_vider(ge_ds *err)
{
    err->len = 0;
    if (err->s) err->s[0] = 0;
}

static void err3(ge_ds *err, const char *a, ge_sv b, const char *c)
{
    err_vider(err);
    ge_ds_cat(err, a);
    ge_ds_sv(err, b);
    ge_ds_cat(err, c);
}

char *gv_rep_cstr(ge_sv s)
{
    char *c = malloc(s.n + 1);
    if (!c) return nullptr;
    if (s.n) memcpy(c, s.p, s.n);
    c[s.n] = 0;
    return c;
}

/* ---- Options ----------------------------------------------------------------------------- */
int gv_rep_options_lire(gv_rep_options *o, size_t argc, char *const *argv, ge_ds *err)
{
    *o = (gv_rep_options){0};
    for (size_t i = 0; i < argc; i += 2) {
        ge_sv cle = ge_sv_cstr(argv[i]);
        if (!ge_sv_starts_with(cle, "--")) {
            err3(err, "option attendue : ", cle, "");
            return GC_ERR_DOMAIN;
        }
        ge_sv nom = ge_sv_of(cle.p + 2, cle.n - 2);
        if (i + 1 >= argc) {
            err3(err, "--", nom, " : valeur manquante");
            return GC_ERR_DOMAIN;
        }
        if (gv_options_mettre(&o->o, nom, ge_sv_cstr(argv[i + 1])) != GC_OK) return GC_ERR_NOMEM;
    }
    return GC_OK;
}

void gv_rep_options_free(gv_rep_options *o)
{
    if (o) gv_options_free(&o->o);
}

const ge_sv *gv_rep_texte(const gv_rep_options *o, const char *cle) { return gv_options_lire(&o->o, cle); }

bool gv_rep_texte_est(const gv_rep_options *o, const char *cle, const char *lit)
{
    const ge_sv *v = gv_rep_texte(o, cle);
    return v && ge_sv_eq(*v, lit);
}

int gv_rep_requis(const gv_rep_options *o, const char *cle, ge_sv *out, ge_ds *err)
{
    const ge_sv *v = gv_rep_texte(o, cle);
    if (!v) {
        err3(err, "--", ge_sv_cstr(cle), " manquant");
        return GC_ERR_DOMAIN;
    }
    *out = *v;
    return GC_OK;
}

int gv_rep_requis_c(const gv_rep_options *o, const char *cle, char **out, ge_ds *err)
{
    ge_sv v;
    int rc = gv_rep_requis(o, cle, &v, err);
    if (rc != GC_OK) return rc;
    *out = gv_rep_cstr(v);
    return *out ? GC_OK : GC_ERR_NOMEM;
}

int gv_rep_nombre(const gv_rep_options *o, const char *cle, double defaut, double *out, ge_ds *err)
{
    const ge_sv *v = gv_rep_texte(o, cle);
    if (!v) {
        *out = defaut;
        return GC_OK;
    }
    double x;
    if (!ge_parse_f64(*v, &x) || !isfinite(x)) {
        err_vider(err);
        ge_ds_cat(err, "--");
        ge_ds_cat(err, cle);
        ge_ds_cat(err, " : nombre attendu, lu « ");
        ge_ds_sv(err, *v);
        ge_ds_cat(err, " »");
        return GC_ERR_DOMAIN;
    }
    *out = x;
    return GC_OK;
}

int gv_rep_liste_lire(const gv_rep_options *o, const char *cle, gv_rep_liste *out)
{
    *out = (gv_rep_liste){0};
    const ge_sv *v = gv_rep_texte(o, cle);
    if (!v) return GC_OK;
    size_t cap = 1;
    for (size_t i = 0; i < v->n; i++) cap += v->p[i] == ',';
    out->v = malloc(cap * sizeof *out->v);
    if (!out->v) return GC_ERR_NOMEM;
    size_t a = 0;
    for (size_t i = 0; i <= v->n; i++) {
        if (i < v->n && v->p[i] != ',') continue;
        ge_sv s = ge_sv_trim(ge_sv_of(v->p + a, i - a));
        a = i + 1;
        if (s.n) out->v[out->n++] = s;
    }
    return GC_OK;
}

void gv_rep_liste_free(gv_rep_liste *l)
{
    if (!l) return;
    free(l->v);
    *l = (gv_rep_liste){0};
}

/* ---- Horloge ----------------------------------------------------------------------------- */
double gv_heure_du_pc(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts) != 0 || ts.tv_sec < 0) return 0.0;
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

void gv_dormir(double s)
{
    if (!(s > 0.0)) return;
    struct timespec ts = {.tv_sec = (time_t)s, .tv_nsec = (long)((s - floor(s)) * 1e9)};
    if (ts.tv_nsec >= 1000000000L) ts.tv_nsec = 999999999L;
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
    }
}

int gv_horloge_nouvelle(const gv_rep_options *o, gv_horloge *out, ge_ds *err)
{
    double vitesse, decalage, depart;
    int rc = gv_rep_nombre(o, "vitesse", 1.0, &vitesse, err);
    if (rc != GC_OK) return rc;
    if (vitesse < 1.0) {
        err3(err, "--vitesse : au moins 1", ge_sv_cstr(""), "");
        return GC_ERR_DOMAIN;
    }
    if ((rc = gv_rep_nombre(o, "decalage", 0.0, &decalage, err)) != GC_OK) return rc;
    if ((rc = gv_rep_nombre(o, "depart-mur", 0.0, &depart, err)) != GC_OK) return rc;
    *out = (gv_horloge){decalage, vitesse, depart, 1.0, -INFINITY};
    return GC_OK;
}

double gv_horloge_debut_simule(const gv_horloge *h) { return h->depart_mur - h->decalage_s; }

gv_horloge gv_horloge_relancee(const gv_horloge *h, double depart_mur, double rattrapage, double fin_rattrapage)
{
    return (gv_horloge){depart_mur - gv_horloge_debut_simule(h), h->vitesse, depart_mur, fmax(rattrapage, 1.0),
                        fin_rattrapage};
}

double gv_horloge_simule(const gv_horloge *h, double unix_s)
{
    double debut = gv_horloge_debut_simule(h);
    double a_rattraper = fmax(h->fin_rattrapage - debut, 0.0);
    double ecoule = unix_s - h->depart_mur;
    if (a_rattraper > 0.0 && ecoule * h->rattrapage < a_rattraper) return debut + ecoule * h->rattrapage;
    return debut + a_rattraper + (ecoule - a_rattraper / h->rattrapage) * h->vitesse;
}

ge_epoch gv_horloge_maintenant(const gv_horloge *h)
{
    return ge_epoch_from_unix_utc(gv_horloge_simule(h, gv_heure_du_pc()), ge_leap_global());
}

double gv_horloge_cadence(const gv_horloge *h)
{
    return gv_horloge_simule(h, gv_heure_du_pc()) < h->fin_rattrapage ? h->rattrapage : h->vitesse;
}

double gv_horloge_retard_s(const gv_horloge *h, ge_epoch t)
{
    return ge_epoch_diff(gv_horloge_maintenant(h), t) / gv_horloge_cadence(h);
}

double gv_horloge_duree_mur(const gv_horloge *h, double secondes) { return fmax(secondes / gv_horloge_cadence(h), 0.0); }

void gv_horloge_attendre(const gv_horloge *h, ge_epoch t, void (*veille)(void *), void *ctx)
{
    for (;;) {
        double reste = -gv_horloge_retard_s(h, t);
        if (!(reste > 0.0)) return;
        gv_dormir(fmin(reste, 0.5));
        if (veille) veille(ctx);
    }
}

/* ---- Jeu de fichiers ----------------------------------------------------------------------- */
void gv_rep_fichier_free(gv_rep_fichier *f)
{
    if (!f) return;
    ge_string_free(&f->nom);
    ge_rinex_obs_free(&f->obs);
    *f = (gv_rep_fichier){0};
}

/* `s.get(..4)` : un préfixe de quatre octets qui finit à une limite de caractère. */
static bool prefixe4(ge_sv s, ge_sv *out)
{
    if (s.n < 4) return false;
    if (s.n > 4 && ((unsigned char)s.p[4] & 0xC0) == 0x80) return false;
    *out = ge_sv_of(s.p, 4);
    return true;
}

ge_sv gv_rep_court_nom(ge_sv nom)
{
    ge_sv p;
    return prefixe4(nom, &p) ? p : nom;
}

ge_sv gv_rep_court(const gv_rep_fichier *f) { return gv_rep_court_nom(sv_s(&f->nom)); }

void gv_rep_jeu_free(gv_rep_jeu *j)
{
    if (!j) return;
    ge_ds_free(&j->jour);
    for (size_t i = 0; i < j->n_stations; i++) ge_string_free(&j->stations[i]);
    free(j->stations);
    gv_publies_free(&j->publies);
    ge_antex_free(&j->atx);
    ge_nav_store_free(&j->nav);
    *j = (gv_rep_jeu){0};
}

static int chaine(ge_sv v, ge_string *out)
{
    ge_ds d = {0};
    ge_ds_sv(&d, v);
    if (!d.s && !d.oom) ge_ds_cat(&d, "");
    return gv_ds_give(&d, out);
}

int gv_rep_lire_coordonnees(const char *texte, size_t n, ge_string **noms, size_t *n_noms, gv_publies *publies,
                            ge_ds *err)
{
    *noms = nullptr;
    *n_noms = 0;
    *publies = (gv_publies){0};
    size_t cap = 0;
    ge_lines it;
    ge_lines_init(&it, texte ? texte : "", n);
    ge_sv ligne;
    bool premiere = true;
    int rc = GC_OK;
    while (rc == GC_OK && ge_lines_next(&it, &ligne)) {
        if (premiere) {
            premiere = false;
            continue;
        }
        if (ge_sv_trim(ligne).n == 0) continue;
        ge_sv p[5];
        size_t np = 0, a = 0;
        for (size_t i = 0; i <= ligne.n; i++) {
            if (i < ligne.n && ligne.p[i] != ',') continue;
            if (np < 5) p[np] = ge_sv_trim(ge_sv_of(ligne.p + a, i - a));
            np++;
            a = i + 1;
        }
        double xyz[3];
        bool ok = np == 4 && p[0].n > 0;
        for (int k = 0; ok && k < 3; k++) ok = ge_parse_f64(p[k + 1], &xyz[k]) && isfinite(xyz[k]);
        if (!ok) {
            err3(err, "coordonnees.csv : station,x,y,z attendu, lu « ", ligne, " »");
            rc = GC_ERR_DOMAIN;
            break;
        }
        if (gv_publies_get(publies, p[0].p, p[0].n)) {
            err3(err, "coordonnees.csv : ", p[0], " en double");
            rc = GC_ERR_DOMAIN;
            break;
        }
        if (*n_noms == cap) {
            size_t nc = cap ? 2 * cap : 8;
            ge_string *g = realloc(*noms, nc * sizeof *g);
            if (!g) {
                rc = GC_ERR_NOMEM;
                break;
            }
            *noms = g;
            cap = nc;
        }
        gv_publie x = {0};
        rc = chaine(p[0], &(*noms)[*n_noms]);
        if (rc != GC_OK) break;
        (*n_noms)++;
        rc = chaine(p[0], &x.code);
        if (rc == GC_OK) rc = chaine(ge_sv_cstr(""), &x.epoque);
        memcpy(x.xyz, xyz, sizeof xyz);
        if (rc == GC_OK) rc = gv_publies_mettre(publies, &x);
        gv_publie_free(&x);
    }
    if (rc == GC_OK && *n_noms == 0) {
        err3(err, "coordonnees.csv : aucune station", ge_sv_cstr(""), "");
        rc = GC_ERR_DOMAIN;
    }
    if (rc != GC_OK) {
        for (size_t i = 0; i < *n_noms; i++) ge_string_free(&(*noms)[i]);
        free(*noms);
        *noms = nullptr;
        *n_noms = 0;
        gv_publies_free(publies);
    }
    return rc;
}

/* `parse_rinex_nav(lire_texte(chemin))` dans un NavStore « unbounded » sans préférence I/NAV. */
static int lire_nav(gv_rep_jeu *j, const char *nom, ge_ds *err)
{
    ge_ds chemin = {0};
    gv_chemin_joindre(&chemin, ge_sv_of(j->jour.s, j->jour.len), ge_sv_cstr(nom));
    if (chemin.oom) return GC_ERR_NOMEM;
    ge_string t = {0};
    int rc = gv_lire_texte(chemin.s, &t, err);
    ge_ds_free(&chemin);
    if (rc != GC_OK) return rc;
    ge_nav_store_unbounded(&j->nav);
    j->nav.gal_prefer_inav = false;
    size_t n_aj = 0;
    ge_string pe = {0};
    rc = ge_parse_rinex_nav(t.s ? t.s : "", t.len, &j->nav, &n_aj, &pe);
    ge_string_free(&t);
    if (rc == GC_ERR_DOMAIN) err3(err, "navigation : ", sv_s(&pe), "");
    ge_string_free(&pe);
    if (rc != GC_OK) return rc;
    if (n_aj == 0) {
        err_vider(err);
        ge_ds_cat(err, "aucune éphéméride dans ");
        ge_ds_cat(err, nom);
        return GC_ERR_DOMAIN;
    }
    return GC_OK;
}

static int lire_sinex_jour(const gv_rep_jeu *j, const char *nom, gv_publies *out, ge_ds *err)
{
    ge_ds chemin = {0};
    gv_chemin_joindre(&chemin, ge_sv_of(j->jour.s, j->jour.len), ge_sv_cstr(nom));
    if (chemin.oom) return GC_ERR_NOMEM;
    ge_string t = {0};
    int rc = gv_lire_texte(chemin.s, &t, err);
    ge_ds_free(&chemin);
    if (rc != GC_OK) return rc;
    rc = gv_lire_sinex(t.s ? t.s : "", t.len, out, err);
    ge_string_free(&t);
    return rc;
}

static bool fichier_du_jour(const gv_rep_jeu *j, const char *nom)
{
    ge_ds chemin = {0};
    gv_chemin_joindre(&chemin, ge_sv_of(j->jour.s, j->jour.len), ge_sv_cstr(nom));
    bool r = !chemin.oom && gv_est_fichier(chemin.s);
    ge_ds_free(&chemin);
    return r;
}

static int ouvrir_simule(const gv_rep_options *o, ge_sv dossier, gv_rep_jeu *j, ge_ds *err)
{
    ge_ds_sv(&j->jour, dossier);
    ge_ds_cat(&j->jour, "");
    if (j->jour.oom) return GC_ERR_NOMEM;
    ge_ds chemin = {0};
    gv_chemin_joindre(&chemin, dossier, ge_sv_cstr("coordonnees.csv"));
    if (chemin.oom) return GC_ERR_NOMEM;
    ge_string t = {0};
    int rc = gv_lire_texte(chemin.s, &t, err);
    ge_ds_free(&chemin);
    if (rc != GC_OK) return rc;
    rc = gv_rep_lire_coordonnees(t.s, t.len, &j->stations, &j->n_stations, &j->publies, err);
    ge_string_free(&t);
    if (rc != GC_OK) return rc;
    if ((rc = lire_nav(j, "brdc.nav", err)) != GC_OK) return rc;
    const ge_sv *atx = gv_rep_texte(o, "atx");
    if (atx) {
        char *c = gv_rep_cstr(*atx);
        if (!c) return GC_ERR_NOMEM;
        rc = gv_charger_atx(c, &j->atx, err);
        free(c);
        return rc;
    }
    return GC_OK;
}

int gv_rep_jeu_ouvrir(const gv_rep_options *o, gv_rep_jeu *j, ge_ds *err)
{
    *j = (gv_rep_jeu){0};
    ge_nav_store_unbounded(&j->nav);
    const ge_sv *sim = gv_rep_texte(o, "simule");
    if (sim) return ouvrir_simule(o, *sim, j, err);
    ge_sv donnees, jour;
    int rc = gv_rep_requis(o, "donnees", &donnees, err);
    if (rc != GC_OK) return rc;
    const ge_sv *rn = gv_rep_texte(o, "reseau");
    ge_sv nom = rn ? *rn : ge_sv_cstr("rgp");
    const gv_reseau *reseau = gv_reseau_de(nom.p, nom.n);
    if (!reseau) {
        err3(err, "réseau inconnu : ", nom, "");
        return GC_ERR_DOMAIN;
    }
    if ((rc = gv_rep_requis(o, "jour", &jour, err)) != GC_OK) return rc;
    gv_chemin_joindre(&j->jour, donnees, jour);
    ge_ds chemin = {0};
    gv_chemin_joindre(&chemin, donnees, ge_sv_cstr("igs20.atx"));
    if (chemin.oom || j->jour.oom) {
        ge_ds_free(&chemin);
        return GC_ERR_NOMEM;
    }
    rc = gv_charger_atx(chemin.s, &j->atx, err);
    ge_ds_free(&chemin);
    if (rc != GC_OK) return rc;
    if ((rc = lire_nav(j, "nav.rnx", err)) != GC_OK) return rc;
    if (fichier_du_jour(j, "epn.snx") && (rc = lire_sinex_jour(j, "epn.snx", &j->publies, err)) != GC_OK) return rc;
    bool rgp = strcmp(reseau->sinex, "rgp") == 0;
    if (fichier_du_jour(j, "rgp.snx")) {
        gv_publies r = {0};
        if ((rc = lire_sinex_jour(j, "rgp.snx", &r, err)) != GC_OK) return rc;
        for (size_t i = 0; rc == GC_OK && i < r.n; i++)
            if (rgp || !gv_publies_get(&j->publies, r.v[i].code.s, r.v[i].code.len))
                rc = gv_publies_mettre(&j->publies, &r.v[i]);
        gv_publies_free(&r);
        if (rc != GC_OK) return rc;
    } else if (rgp) {
        err3(err, "", ge_sv_of(j->jour.s, j->jour.len), " : pas de rgp.snx");
        return GC_ERR_DOMAIN;
    }
    j->stations = calloc(reseau->n_stations + 1, sizeof *j->stations);
    if (!j->stations) return GC_ERR_NOMEM;
    for (size_t i = 0; i < reseau->n_stations; i++) {
        if ((rc = chaine(ge_sv_cstr(reseau->stations[i]), &j->stations[i])) != GC_OK) return rc;
        j->n_stations++;
    }
    return GC_OK;
}

int gv_rep_nom_complet(const gv_rep_jeu *j, ge_sv nom, size_t *rang, ge_ds *err)
{
    for (size_t i = 0; i < j->n_stations; i++) {
        ge_sv s = sv_s(&j->stations[i]), p;
        if (ge_sv_eq_sv(s, nom) || (prefixe4(s, &p) && ge_sv_eq_sv(p, nom))) {
            *rang = i;
            return GC_OK;
        }
    }
    err3(err, "", nom, " : station absente du réseau");
    return GC_ERR_DOMAIN;
}

int gv_rep_charger(const gv_rep_jeu *j, ge_sv nom, gv_rep_fichier *out, ge_ds *err)
{
    *out = (gv_rep_fichier){0};
    size_t k4 = nom.n < 4 ? nom.n : 4;
    const gv_publie *publi = gv_publies_get(&j->publies, nom.p, k4);
    if (!publi) publi = gv_publies_get(&j->publies, nom.p, nom.n);
    if (!publi) {
        err3(err, "", nom, " : absente du SINEX");
        return GC_ERR_DOMAIN;
    }
    static const char *const EXT[] = {".crx", ".obs", ".rnx"};
    ge_ds f = {0}, chemin = {0};
    for (int k = 0; k < 3; k++) {
        f.len = 0;
        ge_ds_sv(&f, nom);
        ge_ds_cat(&f, EXT[k]);
        gv_chemin_joindre(&chemin, ge_sv_of(j->jour.s, j->jour.len), ge_sv_of(f.s, f.len));
        if (k == 2 || chemin.oom || gv_est_fichier(chemin.s)) break;
    }
    ge_ds_free(&f);
    if (chemin.oom) {
        ge_ds_free(&chemin);
        return GC_ERR_NOMEM;
    }
    int rc = gv_lire_obs(chemin.s, &out->obs, err);
    ge_ds_free(&chemin);
    if (rc != GC_OK) return rc;
    const ge_rinex_obs_header *h = &out->obs.header;
    double dec = 0;
    bool has_dec = gv_decalage_inscrit(nom.p, nom.n, publi->has_exc, publi->exc_haut_m, h->antenna_delta_hen[0], &dec);
    gv_points pts;
    rc = gv_placer(publi, h->antenna_delta_hen, has_dec, dec, &pts, err);
    if (rc != GC_OK) {
        gv_rep_fichier_free(out);
        return rc;
    }
    ge_string_free(&pts.note);
    memcpy(out->arp, pts.arp, sizeof out->arp);
    ge_string calib = {0};
    rc = gv_calibration_de(&j->atx, h, &out->antenne, &calib);
    ge_string_free(&calib);
    if (rc == GC_OK) rc = chaine(nom, &out->nom);
    if (rc != GC_OK) gv_rep_fichier_free(out);
    return rc;
}

/* ---- Fenêtre, éphémérides ------------------------------------------------------------------- */
int gv_rep_fenetre(const gv_rep_options *o, int64_t *debut, int64_t *fin, ge_ds *err)
{
    double d, h;
    int rc = gv_rep_nombre(o, "debut-h", 0.0, &d, err);
    if (rc != GC_OK) return rc;
    if ((rc = gv_rep_nombre(o, "heures", 24.0, &h, err)) != GC_OK) return rc;
    *debut = gc_f64_as_i64(round(d * 3600.0));
    *fin = gc_f64_as_i64(round((d + h) * 3600.0));
    return GC_OK;
}

int64_t gv_rep_sod(ge_epoch t) { return gc_rem_euclid(t.sec, GE_DAY_S); }

ge_epoch gv_rep_diffusee_a(const ge_ephemeris *e)
{
    ge_eph_source s = ge_eph_source_of(e);
    if (s == GE_SRC_GPS_LNAV || s == GE_SRC_QZSS_LNAV) return ge_epoch_add_secs(ge_eph_toe(e), -7200.0);
    return ge_eph_toe(e);
}

int gv_rep_diffusees(const ge_nav_store *nav, ge_epoch t, ge_ephemeris **out, size_t *n)
{
    *out = nullptr;
    *n = 0;
    size_t total = 0, cap = 0;
    (void)ge_nav_store_sats(nav, nullptr, 0, &total);
    gc_sat *sats = malloc((total + 1) * sizeof *sats);
    if (!sats) return GC_ERR_NOMEM;
    size_t ns = ge_nav_store_sats(nav, sats, total, &total);
    for (size_t i = 0; i < ns; i++) {
        if (sats[i].sys != GC_GPS && sats[i].sys != GC_GALILEO) continue;
        const ge_ephemeris *e;
        for (size_t k = 0; (e = ge_nav_store_all(nav, sats[i], k)); k++) {
            if (!(ge_epoch_diff(gv_rep_diffusee_a(e), t) <= 0.0 && ge_epoch_diff(t, ge_eph_toe(e)) <= ge_eph_max_age(e)))
                continue;
            if (*n == cap) {
                size_t nc = cap ? 2 * cap : 64;
                ge_ephemeris *g = realloc(*out, nc * sizeof *g);
                if (!g) {
                    free(sats);
                    free(*out);
                    *out = nullptr;
                    *n = 0;
                    return GC_ERR_NOMEM;
                }
                *out = g;
                cap = nc;
            }
            (*out)[(*n)++] = *e;
        }
    }
    free(sats);
    return GC_OK;
}

int gv_rep_epoque_clone(const ge_epoch_obs *e, ge_epoch_obs *out)
{
    *out = (ge_epoch_obs){.t = e->t, .station_id = e->station_id};
    for (size_t i = 0; i < e->n_sats; i++)
        if (ge_epoch_obs_push(out, &e->sats[i]) != GC_OK) {
            ge_epoch_obs_free(out);
            return GC_ERR_NOMEM;
        }
    return GC_OK;
}

int gv_rep_gps_galileo(const ge_epoch_obs *e, ge_epoch_obs *out)
{
    *out = (ge_epoch_obs){.t = e->t, .station_id = e->station_id};
    for (size_t i = 0; i < e->n_sats; i++) {
        if (e->sats[i].sat.sys != GC_GPS && e->sats[i].sat.sys != GC_GALILEO) continue;
        if (ge_epoch_obs_push(out, &e->sats[i]) != GC_OK) {
            ge_epoch_obs_free(out);
            return GC_ERR_NOMEM;
        }
    }
    return GC_OK;
}

static int cmp_total(const void *a, const void *b) { return gc_total_cmp(*(const double *)a, *(const double *)b); }

bool gv_rep_centile(const double *v, size_t n, double p, double *out)
{
    double *w = malloc((n + 1) * sizeof *w);
    if (!w) return false;
    size_t m = 0;
    for (size_t i = 0; i < n; i++)
        if (isfinite(v[i])) w[m++] = v[i];
    if (m == 0) {
        free(w);
        return false;
    }
    qsort(w, m, sizeof *w, cmp_total);
    size_t i = (size_t)gc_f64_as_u64(round((p / 100.0) * (double)(m - 1)));
    *out = w[i < m - 1 ? i : m - 1];
    free(w);
    return true;
}

/* ---- Trames -------------------------------------------------------------------------------- */
void gv_rep_trame(ge_ds *out, const uint8_t *charge, size_t n)
{
    uint8_t f[GC_MAX_FRAME];
    size_t k = 0;
    if (gc_encode_frame(charge, n, f, sizeof f, &k) == GC_OK) ge_ds_catn(out, (const char *)f, k);
}

void gv_rep_trames(ge_ds *out, const ge_payloads *p)
{
    for (size_t i = 0; i < p->n; i++) gv_rep_trame(out, p->items[i].data, p->items[i].len);
}

/* ---- Connexions ------------------------------------------------------------------------------ */
int gv_rep_ecrire_tout(int fd, const uint8_t *p, size_t n)
{
    while (n > 0) {
        ssize_t k = send(fd, p, n, MSG_NOSIGNAL);
        if (k < 0) {
            if (errno == EINTR) continue;
            return errno;
        }
        p += k;
        n -= (size_t)k;
    }
    return 0;
}

/* `TcpStream::connect(adresse)` : résolution comme `ToSocketAddrs` pour une chaîne. */
static int connecter(const char *adresse, int *fd, ge_ds *err)
{
    const char *dp = strrchr(adresse, ':');
    if (!dp) {
        err3(err, "invalid socket address", ge_sv_cstr(""), "");
        return GC_ERR_DOMAIN;
    }
    char hote[256];
    size_t hn = (size_t)(dp - adresse);
    const char *port = dp + 1;
    /* Port : u16 décimal (« + » admis comme `u16::from_str`). */
    const char *q = port + (*port == '+');
    unsigned long pv = 0;
    bool ok = *q != 0;
    for (; *q && ok; q++) {
        ok = *q >= '0' && *q <= '9';
        pv = pv * 10 + (unsigned long)(*q - '0');
        if (pv > 65535) ok = false;
    }
    if (!ok) {
        err3(err, "invalid port value", ge_sv_cstr(""), "");
        return GC_ERR_DOMAIN;
    }
    if (hn >= sizeof hote) hn = sizeof hote - 1;
    memcpy(hote, adresse, hn);
    hote[hn] = 0;
    /* « [v6]:port » */
    char *h = hote;
    if (hn >= 2 && hote[0] == '[' && hote[hn - 1] == ']') {
        hote[hn - 1] = 0;
        h = hote + 1;
    }
    char ps[8];
    snprintf(ps, sizeof ps, "%lu", pv);
    struct addrinfo indices = {.ai_socktype = SOCK_STREAM}, *res = nullptr;
    int g = getaddrinfo(h, ps, &indices, &res);
    if (g != 0) {
        err_vider(err);
        ge_ds_cat(err, "failed to lookup address information: ");
        ge_ds_cat(err, gai_strerror(g));
        return GC_ERR_DOMAIN;
    }
    int derniere = ECONNREFUSED;
    for (struct addrinfo *a = res; a; a = a->ai_next) {
        int s = socket(a->ai_family, a->ai_socktype | SOCK_CLOEXEC, a->ai_protocol);
        if (s < 0) {
            derniere = errno;
            continue;
        }
        int r;
        while ((r = connect(s, a->ai_addr, a->ai_addrlen)) != 0 && errno == EINTR) {
        }
        if (r == 0) {
            freeaddrinfo(res);
            int un = 1;
            (void)setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &un, sizeof un);
            *fd = s;
            return GC_OK;
        }
        derniere = errno;
        close(s);
    }
    freeaddrinfo(res);
    err_vider(err);
    gv_ds_io(err, derniere);
    return GC_ERR_DOMAIN;
}

static ssize_t chercher(const uint8_t *b, size_t n, const char *aig)
{
    size_t k = strlen(aig);
    for (size_t i = 0; i + k <= n; i++)
        if (memcmp(b + i, aig, k) == 0) return (ssize_t)i;
    return -1;
}

int gv_rep_entete(const uint8_t *buf, size_t n, ge_ds *ligne, size_t *debut)
{
    *debut = 0;
    ssize_t i = chercher(buf, n, "\r\n");
    if (i < 0) return GC_NONE;
    char *l = malloc(3 * (size_t)i + 1);
    size_t ln = 0;
    if (!l || gc_utf8_lossy(buf, (size_t)i, l, 3 * (size_t)i + 1, &ln) != GC_OK) {
        free(l);
        return GC_ERR_NOMEM;
    }
    ligne->len = 0;
    if (ligne->s) ligne->s[0] = 0;
    ge_ds_catn(ligne, l, ln);
    ge_ds_cat(ligne, "");
    free(l);
    if (ligne->oom) return GC_ERR_NOMEM;
    ssize_t j;
    if (ge_sv_starts_with(ge_sv_of(ligne->s, ligne->len), "ICY") ||
        ge_sv_starts_with(ge_sv_of(ligne->s, ligne->len), "SOURCETABLE"))
        *debut = (size_t)i + 2;
    else if ((j = chercher(buf, n, "\r\n\r\n")) >= 0)
        *debut = (size_t)j + 4;
    else
        return GC_NONE;
    return GC_OK;
}

/* `lire_entete` : première ligne (lossy) dans *ligne, reste dans *reste. */
static int lire_entete(int fd, ge_ds *ligne, ge_string *reste, ge_ds *err)
{
    struct timeval tv = {.tv_sec = 10};
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    uint8_t *buf = nullptr;
    size_t n = 0, cap = 0;
    int rc = GC_OK;
    for (;;) {
        size_t debut;
        int r = gv_rep_entete(buf, n, ligne, &debut);
        if (r == GC_ERR_NOMEM) {
            rc = r;
            break;
        }
        if (r == GC_OK) {
            ge_ds rs = {0};
            ge_ds_catn(&rs, (const char *)buf + debut, n - debut);
            ge_ds_cat(&rs, "");
            free(buf);
            return gv_ds_give(&rs, reste);
        }
        if (n > 16384) {
            err3(err, "en-tête trop long", ge_sv_cstr(""), "");
            rc = GC_ERR_DOMAIN;
            break;
        }
        if (n + 2048 > cap) {
            size_t nc = cap ? 2 * cap : 4096;
            uint8_t *g = realloc(buf, nc);
            if (!g) {
                rc = GC_ERR_NOMEM;
                break;
            }
            buf = g;
            cap = nc;
        }
        ssize_t k = recv(fd, buf + n, 2048, 0);
        if (k < 0 && errno == EINTR) continue;
        if (k < 0) {
            err_vider(err);
            gv_ds_io(err, errno);
            rc = GC_ERR_DOMAIN;
            break;
        }
        if (k == 0) {
            err3(err, "connexion fermée pendant l'en-tête", ge_sv_cstr(""), "");
            rc = GC_ERR_DOMAIN;
            break;
        }
        n += (size_t)k;
    }
    free(buf);
    return rc;
}

int gv_rep_ouvrir_client(const char *caster, ge_sv mountpoint, const char *gga, size_t gga_len, int *fd,
                         ge_string *reste, ge_ds *err)
{
    *fd = -1;
    *reste = (ge_string){0};
    int s;
    int rc = connecter(caster, &s, err);
    if (rc != GC_OK) return rc;
    ge_ds req = {0}, ligne = {0};
    ge_ds_cat(&req, "GET /");
    ge_ds_sv(&req, mountpoint);
    ge_ds_cat(&req, " HTTP/1.0\r\nUser-Agent: " GV_REP_AGENT "\r\n\r\n");
    if (gga) {
        ge_ds_sv(&req, ge_sv_trim_end(ge_sv_of(gga, gga_len)));
        ge_ds_cat(&req, "\r\n");
    }
    if (req.oom) rc = GC_ERR_NOMEM;
    int e = rc == GC_OK ? gv_rep_ecrire_tout(s, (const uint8_t *)req.s, req.len) : 0;
    ge_ds_free(&req);
    if (e) {
        err_vider(err);
        gv_ds_io(err, e);
        rc = GC_ERR_DOMAIN;
    }
    if (rc == GC_OK) rc = lire_entete(s, &ligne, reste, err);
    if (rc == GC_OK) {
        ge_sv l = ge_sv_of(ligne.s, ligne.len);
        if (ge_sv_starts_with(l, "SOURCETABLE") || chercher((const uint8_t *)l.p, l.n, " 200") < 0) {
            err_vider(err);
            ge_ds_sv(err, mountpoint);
            ge_ds_cat(err, " : ");
            ge_ds_sv(err, l);
            ge_string_free(reste);
            rc = GC_ERR_DOMAIN;
        }
    }
    ge_ds_free(&ligne);
    if (rc != GC_OK) {
        close(s);
        return rc;
    }
    *fd = s;
    return GC_OK;
}

int gv_rep_ouvrir_source(const char *caster, ge_sv mountpoint, ge_sv mdp, int *fd, ge_ds *err)
{
    *fd = -1;
    int s;
    int rc = connecter(caster, &s, err);
    if (rc != GC_OK) return rc;
    ge_ds req = {0}, ligne = {0};
    ge_ds_cat(&req, "SOURCE ");
    ge_ds_sv(&req, mdp);
    ge_ds_cat(&req, " /");
    ge_ds_sv(&req, mountpoint);
    ge_ds_cat(&req, "\r\nSource-Agent: " GV_REP_AGENT "\r\n\r\n");
    if (req.oom) rc = GC_ERR_NOMEM;
    int e = rc == GC_OK ? gv_rep_ecrire_tout(s, (const uint8_t *)req.s, req.len) : 0;
    ge_ds_free(&req);
    if (e) {
        err_vider(err);
        gv_ds_io(err, e);
        rc = GC_ERR_DOMAIN;
    }
    ge_string reste = {0};
    if (rc == GC_OK) rc = lire_entete(s, &ligne, &reste, err);
    ge_string_free(&reste);
    if (rc == GC_OK && chercher((const uint8_t *)(ligne.s ? ligne.s : ""), ligne.len, " 200") < 0) {
        err_vider(err);
        ge_ds_sv(err, mountpoint);
        ge_ds_cat(err, " : ");
        ge_ds_catn(err, ligne.s ? ligne.s : "", ligne.len);
        rc = GC_ERR_DOMAIN;
    }
    ge_ds_free(&ligne);
    if (rc != GC_OK) {
        close(s);
        return rc;
    }
    *fd = s;
    return GC_OK;
}

/* ---- position ----------------------------------------------------------------------------- */
int gv_rep_position(const gv_rep_options *o, ge_ds *err)
{
    gv_rep_jeu jeu;
    int rc = gv_rep_jeu_ouvrir(o, &jeu, err);
    ge_ds d = {0};
    for (size_t i = 0; rc == GC_OK && i < jeu.n_stations; i++) {
        gv_rep_fichier f;
        rc = gv_rep_charger(&jeu, sv_s(&jeu.stations[i]), &f, err);
        if (rc != GC_OK) break;
        ge_geodetic g = ge_geodetic_from_ecef(f.arp);
        d.len = 0;
        ge_ds_sv(&d, gv_rep_court(&f));
        ge_ds_ch(&d, ' ');
        gv_ds_f(&d, gc_to_degrees(g.lat), 8);
        ge_ds_ch(&d, ' ');
        gv_ds_f(&d, gc_to_degrees(g.lon), 8);
        ge_ds_ch(&d, ' ');
        gv_ds_f(&d, g.h, 4);
        ge_ds_ch(&d, '\n');
        gv_rep_fichier_free(&f);
        if (d.oom) rc = GC_ERR_NOMEM;
        else gv_sortie(&d);
    }
    ge_ds_free(&d);
    gv_rep_jeu_free(&jeu);
    return rc;
}

/* ---- fusionner ------------------------------------------------------------------------------ */
static int cmp_noms(const void *a, const void *b)
{
    const ge_string *x = a, *y = b;
    return ge_sv_cmp(sv_s(x), sv_s(y));
}

static bool finit_par(ge_sv s, const char *f)
{
    size_t k = strlen(f);
    return s.n >= k && memcmp(s.p + s.n - k, f, k) == 0;
}

int gv_rep_fusionner(const gv_rep_options *o, ge_ds *err)
{
    ge_sv dossier, station;
    int rc = gv_rep_requis(o, "dossier", &dossier, err);
    if (rc != GC_OK) return rc;
    if ((rc = gv_rep_requis(o, "station", &station, err)) != GC_OK) return rc;
    char *dc = gv_rep_cstr(dossier);
    if (!dc) return GC_ERR_NOMEM;
    DIR *dir = opendir(dc);
    free(dc);
    if (!dir) {
        err_vider(err);
        ge_ds_sv(err, dossier);
        ge_ds_cat(err, " : ");
        gv_ds_io(err, errno);
        return GC_ERR_DOMAIN;
    }
    ge_string *noms = nullptr;
    size_t n = 0, cap = 0;
    struct dirent *de;
    while (rc == GC_OK && (de = readdir(dir))) {
        ge_sv nom = ge_sv_cstr(de->d_name);
        if (ge_sv_eq(nom, ".") || ge_sv_eq(nom, "..") || !ge_utf8_valid(nom.p, nom.n)) continue;
        if (!(nom.n >= station.n && memcmp(nom.p, station.p, station.n) == 0)) continue;
        if (!finit_par(nom, ".crx") && !finit_par(nom, ".rnx")) continue;
        if (n == cap) {
            size_t nc = cap ? 2 * cap : 16;
            ge_string *g = realloc(noms, nc * sizeof *g);
            if (!g) {
                rc = GC_ERR_NOMEM;
                break;
            }
            noms = g;
            cap = nc;
        }
        rc = chaine(nom, &noms[n]);
        if (rc == GC_OK) n++;
    }
    closedir(dir);
    if (rc == GC_OK && n > 0) qsort(noms, n, sizeof *noms, cmp_noms);
    if (rc == GC_OK && n == 0) {
        err_vider(err);
        ge_ds_sv(err, dossier);
        ge_ds_cat(err, " : aucune tranche pour ");
        ge_ds_sv(err, station);
        rc = GC_ERR_DOMAIN;
    }
    ge_ds sortie = {0}, chemin = {0};
    for (size_t i = 0; rc == GC_OK && i < n; i++) {
        gv_chemin_joindre(&chemin, dossier, sv_s(&noms[i]));
        if (chemin.oom) {
            rc = GC_ERR_NOMEM;
            break;
        }
        ge_string t = {0};
        if ((rc = gv_lire_texte(chemin.s, &t, err)) != GC_OK) break;
        ge_sv rinex = sv_s(&t);
        ge_string rnx = {0};
        if (chercher((const uint8_t *)rinex.p, rinex.n, "CRINEX VERS") >= 0) {
            ge_crx_error ce = {0};
            rc = ge_crx_decompress(rinex.p, rinex.n, &rnx, &ce);
            if (rc == GC_ERR_DOMAIN) {
                size_t k = ge_crx_error_format(&ce, nullptr, 0);
                char *m = malloc(k + 1);
                if (m) {
                    (void)ge_crx_error_format(&ce, m, k + 1);
                    err_vider(err);
                    ge_ds_catn(err, chemin.s, chemin.len);
                    ge_ds_cat(err, " : ");
                    ge_ds_catn(err, m, k);
                    free(m);
                } else {
                    rc = GC_ERR_NOMEM;
                }
            }
            ge_crx_error_free(&ce);
            if (rc != GC_OK) {
                ge_string_free(&t);
                break;
            }
            rinex = sv_s(&rnx);
        }
        if (i == 0) {
            ge_ds_sv(&sortie, rinex);
        } else {
            ssize_t k = chercher((const uint8_t *)rinex.p, rinex.n, "END OF HEADER");
            ssize_t nl = -1;
            if (k >= 0) {
                const char *p = memchr(rinex.p + k, '\n', rinex.n - (size_t)k);
                if (p) nl = p - rinex.p;
            }
            if (nl < 0) {
                err_vider(err);
                ge_ds_catn(err, chemin.s, chemin.len);
                ge_ds_cat(err, " : en-tête sans fin");
                rc = GC_ERR_DOMAIN;
            } else {
                ge_ds_catn(&sortie, rinex.p + nl + 1, rinex.n - (size_t)nl - 1);
            }
        }
        ge_string_free(&rnx);
        ge_string_free(&t);
        if (rc == GC_OK && (sortie.len == 0 || sortie.s[sortie.len - 1] != '\n')) ge_ds_ch(&sortie, '\n');
        if (sortie.oom) rc = GC_ERR_NOMEM;
    }
    ge_ds_free(&chemin);
    char *cible = nullptr;
    if (rc == GC_OK) rc = gv_rep_requis_c(o, "sortie", &cible, err);
    if (rc == GC_OK) {
        ge_ds e2 = {0};
        rc = gv_ecrire_fichier(cible, sortie.s ? sortie.s : "", sortie.len, &e2);
        if (rc == GC_ERR_DOMAIN) {
            /* `{cible} : {e}` : le chemin tel quel (une chaîne, pas un Path). */
            err_vider(err);
            ge_ds_catn(err, e2.s ? e2.s : "", e2.len);
        }
        ge_ds_free(&e2);
    }
    if (rc == GC_OK) {
        ge_ds d = {0};
        ge_ds_sv(&d, station);
        ge_ds_cat(&d, " : ");
        gv_ds_u(&d, n);
        ge_ds_cat(&d, " tranches assemblées dans ");
        ge_ds_cat(&d, cible);
        ge_ds_ch(&d, '\n');
        if (d.oom) rc = GC_ERR_NOMEM;
        else gv_sortie(&d);
        ge_ds_free(&d);
    }
    free(cible);
    ge_ds_free(&sortie);
    for (size_t i = 0; i < n; i++) ge_string_free(&noms[i]);
    free(noms);
    return rc;
}

/* ---- Commande ------------------------------------------------------------------------------ */
int gv_repetition_lancer(size_t argc, char *const *argv)
{
    static const struct {
        const char *nom;
        int (*f)(const gv_rep_options *, ge_ds *);
    } SOUS[] = {{"rejeu", gv_rep_rejeu},       {"reseau", gv_rep_reseau},       {"jumeau", gv_rep_jumeau},
                {"mobile", gv_rep_mobile},     {"position", gv_rep_position}, {"fusionner", gv_rep_fusionner},
                {"fabrique", gv_rep_fabrique}};
    ge_ds err = {0};
    int rc = GC_ERR_DOMAIN;
    bool trouve = false;
    for (size_t k = 0; argc > 0 && k < sizeof SOUS / sizeof *SOUS; k++) {
        if (strcmp(argv[0], SOUS[k].nom) != 0) continue;
        trouve = true;
        gv_rep_options o;
        rc = gv_rep_options_lire(&o, argc - 1, argv + 1, &err);
        if (rc == GC_OK) rc = SOUS[k].f(&o, &err);
        gv_rep_options_free(&o);
        break;
    }
    if (!trouve)
        ge_ds_cat(&err, "usage : gnss-vrs repetition rejeu|reseau|jumeau|mobile|position|fusionner|fabrique --cle "
                        "valeur…");
    if (rc == GC_OK) {
        ge_ds_free(&err);
        return 0;
    }
    ge_ds m = {0};
    ge_ds_cat(&m, "gnss-vrs repetition : ");
    if (rc == GC_ERR_DOMAIN && !err.oom) ge_ds_catn(&m, err.s ? err.s : "", err.len);
    else ge_ds_cat(&m, "mémoire insuffisante");
    ge_ds_ch(&m, '\n');
    gv_sortie_erreur(&m);
    ge_ds_free(&m);
    ge_ds_free(&err);
    return 1;
}
