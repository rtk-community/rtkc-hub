/* Lecture des jeux publics et réglages du banc : port des parties partagées de
 * crates/gnss-vrs/src/preuve.rs (RESEAUX, lire_sinex, placer, charger_station, reglage,
 * coeur_de…). */
#define _POSIX_C_SOURCE 200809L
#include "gv_preuve.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_rs.h"
#include "gnss_engine/ge_crinex.h"
#include "gv_outils.h"

/* ---- Réseaux du catalogue ------------------------------------------------------------------- */
static const char *const TOULOUSE[] = {"TLSE00FRA", "TLSG00FRA", "TLMF00FRA"};
static const char *const MARSEILLE[] = {"MARS00FRA", "AXPV00FRA", "GRAS00FRA"};
static const char *const RGP[] = {"AGDE00FRA", "SET100FRA", "MTP200FRA", "STMR00FRA", "PALI00FRA",
                                  "MARS00FRA", "EXL200FRA", "AXPV00FRA", "MICH00FRA", "TLTG00FRA"};
static const char *const RGP_BORD[] = {"AGDE00FRA", "SET100FRA", "MTP200FRA", "STMR00FRA", "PALI00FRA", "MARS00FRA",
                                       "EXL200FRA", "AXPV00FRA", "MICH00FRA", "TLTG00FRA", "PARD00FRA"};
static const char *const RGP9[] = {"AGDE00FRA", "SET100FRA", "MTP200FRA", "STMR00FRA", "PALI00FRA",
                                   "MARS00FRA", "EXL200FRA", "AXPV00FRA", "MICH00FRA"};
#define N(a) (sizeof(a) / sizeof *(a))

const gv_reseau GV_RESEAUX[] = {
    {"toulouse", "epn", TOULOUSE, N(TOULOUSE)}, {"marseille", "epn", MARSEILLE, N(MARSEILLE)},
    {"rgp", "rgp", RGP, N(RGP)},                {"rgp-bord", "rgp", RGP_BORD, N(RGP_BORD)},
    {"rgp9", "rgp", RGP9, N(RGP9)},
};
const size_t GV_N_RESEAUX = N(GV_RESEAUX);

const gv_reseau *gv_reseau_de(const char *nom, size_t n)
{
    if (!nom && n) return nullptr;
    for (size_t i = 0; i < GV_N_RESEAUX; i++)
        if (strlen(GV_RESEAUX[i].nom) == n && memcmp(GV_RESEAUX[i].nom, nom, n) == 0) return &GV_RESEAUX[i];
    return nullptr;
}

/* ---- Table des points publiés --------------------------------------------------------------- */
static ge_sv sv_str(const ge_string *s) { return ge_sv_of(s->s ? s->s : "", s->len); }

static int str_de(ge_sv v, ge_string *out)
{
    ge_ds d = {0};
    ge_ds_sv(&d, v);
    if (!d.s && !d.oom) ge_ds_cat(&d, "");
    return gv_ds_give(&d, out);
}

void gv_publie_free(gv_publie *x)
{
    if (!x) return;
    ge_string_free(&x->code);
    ge_string_free(&x->epoque);
}

void gv_publies_free(gv_publies *p)
{
    if (!p) return;
    for (size_t i = 0; i < p->n; i++) gv_publie_free(&p->v[i]);
    free(p->v);
    *p = (gv_publies){0};
}

static size_t publies_rang(const gv_publies *p, ge_sv k, bool *trouve)
{
    size_t lo = 0, hi = p->n;
    while (lo < hi) {
        size_t m = lo + (hi - lo) / 2;
        int c = ge_sv_cmp(sv_str(&p->v[m].code), k);
        if (c == 0) {
            *trouve = true;
            return m;
        }
        if (c < 0) lo = m + 1;
        else hi = m;
    }
    *trouve = false;
    return lo;
}

const gv_publie *gv_publies_get(const gv_publies *p, const char *code, size_t n)
{
    if (!p || (!code && n)) return nullptr;
    bool t;
    size_t i = publies_rang(p, ge_sv_of(code ? code : "", n), &t);
    return t ? &p->v[i] : nullptr;
}

int gv_publies_mettre(gv_publies *p, gv_publie *x)
{
    bool t;
    size_t i = publies_rang(p, sv_str(&x->code), &t);
    if (t) {
        gv_publie_free(&p->v[i]);
        p->v[i] = *x;
        *x = (gv_publie){0};
        return GC_OK;
    }
    if (p->n == p->cap) {
        size_t nc = p->cap ? 2 * p->cap : 16;
        gv_publie *g = realloc(p->v, nc * sizeof *g);
        if (!g) return GC_ERR_NOMEM;
        p->v = g;
        p->cap = nc;
    }
    memmove(p->v + i + 1, p->v + i, (p->n - i) * sizeof *p->v);
    p->v[i] = *x;
    *x = (gv_publie){0};
    p->n++;
    return GC_OK;
}

/* `to_ascii_uppercase`. */
static int majuscules(ge_sv v, ge_string *out)
{
    int rc = str_de(v, out);
    if (rc != GC_OK) return rc;
    for (size_t i = 0; i < out->len; i++)
        if (out->s[i] >= 'a' && out->s[i] <= 'z') out->s[i] = (char)(out->s[i] - 'a' + 'A');
    return GC_OK;
}

static void err_texte(ge_ds *err, const char *t)
{
    if (!err) return;
    err->len = 0;
    if (err->s) err->s[0] = 0;
    ge_ds_cat(err, t);
}

/* Brouillon : coordonnées en cours de lecture (`BTreeMap<String, Brouillon>`). */
typedef struct {
    ge_string code;
    bool has[3];
    double xyz[3];
    ge_string epoque;
} brouillon;

#define SPLIT_MAX 10

int gv_lire_sinex(const char *texte, size_t n, gv_publies *out, ge_ds *err)
{
    if ((!texte && n) || !out) return GC_ERR_NULL;
    *out = (gv_publies){0};
    gv_publies exc = {0};      /* code -> excentricité (has_exc) */
    brouillon *br = nullptr;   /* triés par code */
    size_t nbr = 0, cbr = 0;
    int rc = GC_OK;
    bool dans = false, bloc_exc = false;
    ge_lines it;
    ge_lines_init(&it, texte ? texte : "", n);
    ge_sv ligne;
    while (rc == GC_OK && ge_lines_next(&it, &ligne)) {
        if (ge_sv_starts_with(ligne, "+SITE/ECCENTRICITY")) {
            bloc_exc = true;
        } else if (ge_sv_starts_with(ligne, "-SITE/ECCENTRICITY")) {
            bloc_exc = false;
        } else if (bloc_exc && !ge_sv_starts_with(ligne, "*")) {
            ge_sv p[SPLIT_MAX];
            size_t np = 0;
            ge_ws_iter w = ge_ws(ligne);
            ge_sv tok;
            while (ge_ws_next(&w, &tok)) {
                if (np < SPLIT_MAX) p[np] = tok;
                np++;
            }
            double v;
            if (np >= 8 && ge_sv_eq(p[6], "UNE") && ge_parse_f64(p[7], &v)) {
                gv_publie x = {0};
                rc = majuscules(p[0], &x.code);
                if (rc == GC_OK) {
                    x.has_exc = true;
                    x.exc_haut_m = v;
                    rc = gv_publies_mettre(&exc, &x);
                }
                gv_publie_free(&x);
            }
        } else if (ge_sv_starts_with(ligne, "+SOLUTION/ESTIMATE")) {
            dans = true;
        } else if (ge_sv_starts_with(ligne, "-SOLUTION/ESTIMATE")) {
            break;
        } else if (dans && !ge_sv_starts_with(ligne, "*")) {
            ge_sv p[SPLIT_MAX];
            size_t np = 0;
            ge_ws_iter w = ge_ws(ligne);
            ge_sv tok;
            while (ge_ws_next(&w, &tok)) {
                if (np < SPLIT_MAX) p[np] = tok;
                np++;
            }
            if (np < 9) continue;
            int axe = ge_sv_eq(p[1], "STAX") ? 0 : ge_sv_eq(p[1], "STAY") ? 1 : ge_sv_eq(p[1], "STAZ") ? 2 : -1;
            if (axe < 0) continue;
            double valeur;
            if (!ge_parse_f64(p[8], &valeur)) continue;
            ge_string code = {0};
            rc = majuscules(p[2], &code);
            if (rc != GC_OK) break;
            size_t lo = 0, hi = nbr;
            bool t = false;
            while (lo < hi) {
                size_t m = lo + (hi - lo) / 2;
                int c = ge_sv_cmp(sv_str(&br[m].code), sv_str(&code));
                if (c == 0) {
                    t = true;
                    lo = m;
                    break;
                }
                if (c < 0) lo = m + 1;
                else hi = m;
            }
            if (!t) {
                if (nbr == cbr) {
                    size_t nc = cbr ? 2 * cbr : 16;
                    brouillon *g = realloc(br, nc * sizeof *g);
                    if (!g) {
                        ge_string_free(&code);
                        rc = GC_ERR_NOMEM;
                        break;
                    }
                    br = g;
                    cbr = nc;
                }
                memmove(br + lo + 1, br + lo, (nbr - lo) * sizeof *br);
                br[lo] = (brouillon){.code = code};
                nbr++;
            } else {
                ge_string_free(&code);
            }
            brouillon *s = &br[lo];
            s->has[axe] = true;
            s->xyz[axe] = valeur;
            ge_string_free(&s->epoque);
            rc = str_de(p[5], &s->epoque);
        }
    }
    for (size_t i = 0; rc == GC_OK && i < nbr; i++) {
        brouillon *s = &br[i];
        if (!(s->has[0] && s->has[1] && s->has[2])) continue;
        gv_publie x = {0};
        rc = str_de(sv_str(&s->code), &x.code);
        if (rc == GC_OK) {
            memcpy(x.xyz, s->xyz, sizeof x.xyz);
            x.epoque = s->epoque;
            s->epoque = (ge_string){0};
            const gv_publie *e = gv_publies_get(&exc, s->code.s, s->code.len);
            if (e) {
                x.has_exc = true;
                x.exc_haut_m = e->exc_haut_m;
            }
            rc = gv_publies_mettre(out, &x);
        }
        gv_publie_free(&x);
    }
    for (size_t i = 0; i < nbr; i++) {
        ge_string_free(&br[i].code);
        ge_string_free(&br[i].epoque);
    }
    free(br);
    gv_publies_free(&exc);
    if (rc == GC_OK && out->n == 0) {
        err_texte(err, "SINEX sans coordonnées STAX/STAY/STAZ");
        rc = GC_ERR_DOMAIN;
    }
    if (rc != GC_OK) gv_publies_free(out);
    return rc;
}

/* ---- Placement ------------------------------------------------------------------------------- */
bool gv_decalage_inscrit(const char *nom, size_t n, bool has_exc, double exc, double h_rinex_m, double *decalage)
{
    if (!has_exc) return false;
    if (fabs(exc - h_rinex_m) <= GV_TOLERANCE_HAUTEUR_M) return false;
    if (n == 9 && nom && memcmp(nom, "SET100FRA", 9) == 0 &&
        fabs((exc - h_rinex_m) - GV_DECALAGE_SET1_M) <= GV_TOLERANCE_HAUTEUR_M) {
        if (decalage) *decalage = GV_DECALAGE_SET1_M;
        return true;
    }
    return false;
}

static void decaler(const double xyz[3], double haut_m, double out[3])
{
    ge_geodetic g = ge_geodetic_from_ecef(xyz);
    double e[3], no[3], u[3], s[3];
    ge_geodetic_enu_axes(&g, e, no, u);
    ge_scale(u, haut_m, s);
    ge_add(xyz, s, out);
}

int gv_placer(const gv_publie *publi, const double hen[3], bool has_decalage, double attendu, gv_points *out, ge_ds *err)
{
    if (!publi || !hen || !out) return GC_ERR_NULL;
    *out = (gv_points){0};
    double h = hen[0], e = hen[1], n = hen[2];
    ge_ds note = {0};
    double marqueur[3];
    if (has_decalage) {
        if (publi->has_exc) {
            double exc = publi->exc_haut_m;
            double constate = exc - h;
            if (fabs(constate - attendu) > GV_TOLERANCE_HAUTEUR_M) {
                if (err) {
                    err->len = 0;
                    ge_ds_cat(err, "décalage inscrit ");
                    gv_ds_plus(err, attendu, 4);
                    ge_ds_cat(err, " m, constaté ");
                    gv_ds_plus(err, constate, 4);
                    ge_ds_cat(err, " m (antenne à ");
                    gv_ds_f(err, exc, 4);
                    ge_ds_cat(err, " m dans le SINEX, ");
                    gv_ds_f(err, h, 4);
                    ge_ds_cat(err, " m dans le RINEX)");
                }
                return GC_ERR_DOMAIN;
            }
        }
        decaler(publi->xyz, attendu, marqueur);
        ge_ds_cat(&note, "repère ramené de ");
        gv_ds_plus(&note, attendu, 2);
        ge_ds_cat(&note, " m (SET1, catalogue)");
    } else {
        if (publi->has_exc) {
            double exc = publi->exc_haut_m;
            if (fabs(exc - h) > GV_TOLERANCE_HAUTEUR_M) {
                if (err) {
                    err->len = 0;
                    ge_ds_cat(err, "hauteur d'antenne : ");
                    gv_ds_f(err, h, 4);
                    ge_ds_cat(err, " m dans le RINEX, ");
                    gv_ds_f(err, exc, 4);
                    ge_ds_cat(err, " m dans le SINEX");
                }
                return GC_ERR_DOMAIN;
            }
        }
        memcpy(marqueur, publi->xyz, sizeof marqueur);
        ge_ds_cat(&note, "");
    }
    ge_geodetic g = ge_geodetic_from_ecef(marqueur);
    double est[3], nord[3], haut[3], a[3], b[3], c[3], s[3];
    ge_geodetic_enu_axes(&g, est, nord, haut);
    ge_scale(est, e, s);
    ge_add(marqueur, s, a);
    ge_scale(nord, n, s);
    ge_add(a, s, b);
    ge_scale(haut, h, s);
    ge_add(b, s, c);
    memcpy(out->marqueur, marqueur, sizeof marqueur);
    memcpy(out->arp, c, sizeof c);
    return gv_ds_give(&note, &out->note);
}

/* ---- Fichiers ---------------------------------------------------------------------------------- */
int gv_charger_atx(const char *chemin, ge_antex *out, ge_ds *err)
{
    if (!chemin || !out) return GC_ERR_NULL;
    ge_string t;
    int rc = gv_lire_texte(chemin, &t, err);
    if (rc != GC_OK) return rc;
    rc = ge_parse_antex(t.s ? t.s : "", t.len, out);
    ge_string_free(&t);
    return rc;
}

static bool contient(const char *s, size_t n, const char *aig)
{
    size_t k = strlen(aig);
    for (size_t i = 0; i + k <= n; i++)
        if (memcmp(s + i, aig, k) == 0) return true;
    return false;
}

static void err_chemin_msg(ge_ds *err, const char *chemin, const char *msg, size_t mn)
{
    if (!err) return;
    err->len = 0;
    if (err->s) err->s[0] = 0;
    size_t n = strlen(chemin);
    char *l = malloc(3 * n + 1);
    size_t ln = 0;
    if (l && gc_utf8_lossy((const uint8_t *)chemin, n, l, 3 * n + 1, &ln) == GC_OK) ge_ds_catn(err, l, ln);
    else err->oom = true;
    free(l);
    ge_ds_cat(err, " : ");
    ge_ds_catn(err, msg, mn);
}

int gv_lire_obs(const char *chemin, ge_rinex_obs *out, ge_ds *err)
{
    if (!chemin || !out) return GC_ERR_NULL;
    *out = (ge_rinex_obs){0};
    ge_string t;
    int rc = gv_lire_texte(chemin, &t, err);
    if (rc != GC_OK) return rc;
    if (contient(t.s ? t.s : "", t.len, "CRINEX VERS")) {
        ge_string rnx = {0};
        ge_crx_error ce = {0};
        rc = ge_crx_decompress(t.s, t.len, &rnx, &ce);
        ge_string_free(&t);
        if (rc == GC_ERR_DOMAIN) {
            size_t k = ge_crx_error_format(&ce, nullptr, 0);
            char *m = malloc(k + 1);
            if (!m) {
                ge_crx_error_free(&ce);
                return GC_ERR_NOMEM;
            }
            (void)ge_crx_error_format(&ce, m, k + 1);
            err_chemin_msg(err, chemin, m, k);
            free(m);
            ge_crx_error_free(&ce);
            return GC_ERR_DOMAIN;
        }
        ge_crx_error_free(&ce);
        if (rc != GC_OK) return rc;
        t = rnx;
    }
    ge_string pe = {0};
    rc = ge_parse_rinex_obs(t.s ? t.s : "", t.len, out, &pe);
    ge_string_free(&t);
    if (rc == GC_ERR_DOMAIN) err_chemin_msg(err, chemin, pe.s ? pe.s : "", pe.len);
    ge_string_free(&pe);
    return rc;
}

int gv_calibration_de(const ge_antex *atx, const ge_rinex_obs_header *h, const ge_antenna_model **modele,
                      ge_string *texte)
{
    if (!atx || !h || !modele || !texte) return GC_ERR_NULL;
    ge_antenna_match how = GE_ANTENNA_MATCH_EXACT;
    const ge_antenna_model *m = ge_antex_receiver_or_no_radome(atx, h->antenna_type.s ? h->antenna_type.s : "",
                                                               h->antenna_type.len, h->antenna_serial.s ? h->antenna_serial.s : "",
                                                               h->antenna_serial.len, &how);
    *modele = m;
    ge_ds d = {0};
    if (m && how == GE_ANTENNA_MATCH_EXACT) {
        ge_ds_cat(&d, "exacte");
    } else if (m) {
        ge_ds_cat(&d, "sans radôme (");
        ge_ds_sv(&d, sv_str(&m->name));
        ge_ds_ch(&d, ')');
    } else {
        ge_ds_cat(&d, "absente (");
        ge_ds_sv(&d, ge_sv_trim(sv_str(&h->antenna_type)));
        ge_ds_ch(&d, ')');
    }
    return gv_ds_give(&d, texte);
}

/* ---- Bandes et codes de l'en-tête ------------------------------------------------------------ */
static bool chiffre(ge_sv c, size_t k, uint8_t *d)
{
    if (c.n <= k) return false;
    unsigned char x = (unsigned char)c.p[k];
    if (x < '0' || x > '9') return false;
    *d = (uint8_t)(x - '0');
    return true;
}

void gv_bandes_codes(const ge_rinex_obs_header *h, ge_net_station *st)
{
    if (!h || !st) return;
    for (size_t i = 0; i < h->n_obs_types; i++) {
        const ge_obs_types *t = &h->obs_types[i];
        int sys = (int)t->sys;
        if (sys < 0 || sys >= GE_NET_MAX_SYS) continue;
        uint32_t mask = 0;
        for (size_t j = 0; j < t->n; j++) {
            ge_sv c = sv_str(&t->types[j]);
            if (!ge_sv_starts_with(c, "L")) continue;
            uint8_t b;
            if (!chiffre(c, 1, &b)) continue;
            mask |= 1u << b;
            /* `codes_de` : un attribut après la bande (premier caractère, peut-être multioctet). */
            if (c.n <= 2) continue;
            ge_phase_codes *pc = nullptr;
            for (size_t k = 0; k < st->n_phase_codes; k++)
                if (st->phase_codes[k].sys == t->sys && st->phase_codes[k].band == b) pc = &st->phase_codes[k];
            if (!pc) {
                if (st->n_phase_codes >= GE_NET_MAX_PHASE_CODES) continue;
                pc = &st->phase_codes[st->n_phase_codes++];
                *pc = (ge_phase_codes){.sys = t->sys, .band = b};
            }
            unsigned char a = (unsigned char)c.p[2];
            if (a < 128) pc->chars[a / 64] |= UINT64_C(1) << (a % 64);
        }
        if (mask) {
            st->has_bands[sys] = true;
            st->bands[sys] = mask;
        }
    }
}

/* ---- Stations ---------------------------------------------------------------------------------- */
void gv_station_free(gv_station *s)
{
    if (!s) return;
    ge_string_free(&s->nom);
    ge_string_free(&s->antenne_nom);
    ge_string_free(&s->recepteur);
    ge_rinex_obs_free(&s->obs);
    ge_string_free(&s->note);
    ge_string_free(&s->epoque_sinex);
    free(s->index);
    *s = (gv_station){0};
}

const ge_epoch_obs *gv_station_a(const gv_station *s, int64_t cle)
{
    if (!s) return nullptr;
    size_t lo = 0, hi = s->n_index;
    while (lo < hi) {
        size_t m = lo + (hi - lo) / 2;
        if (s->index[m].sec == cle) return &s->obs.epochs[s->index[m].i];
        if (s->index[m].sec < cle) lo = m + 1;
        else hi = m;
    }
    return nullptr;
}

static int cmp_index(const void *a, const void *b)
{
    const gv_index *x = a, *y = b;
    if (x->sec != y->sec) return x->sec < y->sec ? -1 : 1;
    return x->i < y->i ? -1 : x->i > y->i;
}

int gv_charger_station(const char *jour, const char *nom, size_t nom_len, const gv_publies *publies, const ge_antex *atx,
                       gv_station *out, ge_ds *err)
{
    if (!jour || !nom || !publies || !atx || !out) return GC_ERR_NULL;
    *out = (gv_station){0};
    size_t k4 = nom_len < 4 ? nom_len : 4;
    const gv_publie *publi = gv_publies_get(publies, nom, k4);
    if (!publi) publi = gv_publies_get(publies, nom, nom_len);
    if (!publi) {
        if (err) {
            err->len = 0;
            ge_ds_catn(err, nom, nom_len);
            ge_ds_cat(err, " : absente du SINEX");
        }
        return GC_ERR_DOMAIN;
    }
    ge_ds fichier = {0}, chemin = {0};
    ge_ds_catn(&fichier, nom, nom_len);
    ge_ds_cat(&fichier, ".crx");
    gv_chemin_joindre(&chemin, ge_sv_cstr(jour), ge_sv_of(fichier.s, fichier.len));
    if (!chemin.oom && !gv_est_fichier(chemin.s)) {
        fichier.len -= 4;
        ge_ds_cat(&fichier, ".rnx");
        gv_chemin_joindre(&chemin, ge_sv_cstr(jour), ge_sv_of(fichier.s, fichier.len));
    }
    ge_ds_free(&fichier);
    if (chemin.oom) {
        ge_ds_free(&chemin);
        return GC_ERR_NOMEM;
    }
    gv_station *s = out;
    int rc = gv_lire_obs(chemin.s, &s->obs, err);
    ge_ds_free(&chemin);
    if (rc != GC_OK) return rc;
    const ge_rinex_obs_header *h = &s->obs.header;
    double dec = 0;
    bool has_dec = gv_decalage_inscrit(nom, nom_len, publi->has_exc, publi->exc_haut_m, h->antenna_delta_hen[0], &dec);
    gv_points pts;
    rc = gv_placer(publi, h->antenna_delta_hen, has_dec, dec, &pts, err);
    if (rc != GC_OK) {
        gv_station_free(s);
        return rc;
    }
    ge_string calib = {0};
    rc = gv_calibration_de(atx, h, &s->antenne, &calib);
    if (rc != GC_OK) {
        ge_string_free(&pts.note);
        gv_station_free(s);
        return rc;
    }
    /* Index : la dernière époque d'une seconde l'emporte (`BTreeMap::insert`). */
    s->index = malloc((s->obs.n_epochs + 1) * sizeof *s->index);
    if (!s->index) rc = GC_ERR_NOMEM;
    if (rc == GC_OK) {
        for (size_t i = 0; i < s->obs.n_epochs; i++) s->index[i] = (gv_index){s->obs.epochs[i].t.sec, i};
        qsort(s->index, s->obs.n_epochs, sizeof *s->index, cmp_index);
        size_t m = 0;
        for (size_t i = 0; i < s->obs.n_epochs; i++) {
            if (m > 0 && s->index[m - 1].sec == s->index[i].sec) s->index[m - 1] = s->index[i];
            else s->index[m++] = s->index[i];
        }
        s->n_index = m;
    }
    ge_ds note = {0};
    ge_ds_sv(&note, sv_str(&pts.note));
    if (!(calib.len == 6 && memcmp(calib.s, "exacte", 6) == 0)) {
        if (note.len) ge_ds_cat(&note, " ; ");
        ge_ds_cat(&note, "calibration ");
        ge_ds_sv(&note, sv_str(&calib));
    }
    ge_string_free(&calib);
    ge_string_free(&pts.note);
    if (rc == GC_OK) rc = gv_ds_give(&note, &s->note);
    else ge_ds_free(&note);
    /* `antenne_nom` : les mots du type d'antenne, séparés par une espace. */
    ge_ds an = {0};
    ge_ws_iter w = ge_ws(sv_str(&h->antenna_type));
    ge_sv tok;
    bool premier = true;
    while (ge_ws_next(&w, &tok)) {
        if (!premier) ge_ds_ch(&an, ' ');
        ge_ds_sv(&an, tok);
        premier = false;
    }
    if (rc == GC_OK) rc = gv_ds_give(&an, &s->antenne_nom);
    else ge_ds_free(&an);
    if (rc == GC_OK) rc = str_de(ge_sv_of(nom, nom_len), &s->nom);
    if (rc == GC_OK) rc = str_de(sv_str(&h->receiver_type), &s->recepteur);
    if (rc == GC_OK) rc = str_de(sv_str(&publi->epoque), &s->epoque_sinex);
    if (rc != GC_OK) {
        gv_station_free(s);
        return rc;
    }
    memcpy(s->marqueur, pts.marqueur, sizeof s->marqueur);
    memcpy(s->arp, pts.arp, sizeof s->arp);
    ge_net_station_new(&s->coeur, s->nom.s, s->nom.len, s->arp);
    gv_bandes_codes(h, &s->coeur);
    return GC_OK;
}

/* ---- Réglages ---------------------------------------------------------------------------------- */
void gv_reglage(const gv_station *reference, const gv_station *mobile, ge_baseline_config *cfg, bool *applique)
{
    ge_baseline_config_default(cfg);
    bool app = reference->antenne && mobile->antenne;
    if (app) {
        cfg->ref_antenna = reference->antenne;
        cfg->ppp.rcv_antenna = mobile->antenne;
    }
    cfg->avoid_gps_l2w_a = ge_l2w_unreliable(reference->recepteur.s ? reference->recepteur.s : "", reference->recepteur.len);
    cfg->avoid_gps_l2w_b = ge_l2w_unreliable(mobile->recepteur.s ? mobile->recepteur.s : "", mobile->recepteur.len);
    if (cfg->ppp.has_ar) cfg->ppp.ar.min_arc_step_s = 30.0;
    cfg->ppp.noise_correlation_s = GV_CORRELATION_MESURES_S;
    if (applique) *applique = app;
}

void gv_reglage_virtuelle(const gv_station *ancre, const gv_station *mobile, ge_baseline_config *cfg)
{
    gv_reglage(ancre, mobile, cfg, nullptr);
    cfg->ref_antenna = nullptr;
    cfg->ppp.rcv_antenna = mobile->antenne;
}

int gv_coeur_de(const gv_station *const *stations, size_t n, ge_net_core *out)
{
    if ((!stations && n) || !out) return GC_ERR_NULL;
    ge_net_station *liste = calloc(n + 1, sizeof *liste);
    if (!liste) return GC_ERR_NOMEM;
    for (size_t i = 0; i < n; i++) {
        const gv_station *s = stations[i];
        ge_net_station *st = &liste[i];
        *st = s->coeur;
        ge_net_station_new(st, s->nom.s, s->nom.len, s->arp);
        memcpy(st->has_bands, s->coeur.has_bands, sizeof st->has_bands);
        memcpy(st->bands, s->coeur.bands, sizeof st->bands);
        memcpy(st->phase_codes, s->coeur.phase_codes, sizeof st->phase_codes);
        st->n_phase_codes = s->coeur.n_phase_codes;
        st->antenna = s->antenne;
        st->receiver = s->recepteur.s ? s->recepteur.s : "";
        st->receiver_len = s->recepteur.len;
        st->has_l2_tracked = true;
        for (size_t k = 0; k < s->obs.n_epochs; k++) ge_l2_tracked_add(&st->l2_tracked, &s->obs.epochs[k]);
    }
    ge_net_config cfg;
    ge_net_config_default(&cfg);
    int rc = ge_net_core_new(out, &cfg, liste, n);
    free(liste);
    return rc;
}
