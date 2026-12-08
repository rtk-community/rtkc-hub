/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Cœur réseau sur c_port (voir liaison.h). La lecture suit, pas à pas, celle de
 * `gnss-vrs repetition fabrique --simule` (crates/gnss-vrs : Jeu::simule, Jeu::charger,
 * placer, bandes_de, codes_de, station_du_coeur, gps_galileo, fenetre, sod) ; le calcul est
 * NetCore de c_port (ge_netrtk), au bit près du Rust. */
#include "liaison.h"

#include "gnss_codec/gc_sat.h"
#include "gnss_engine/ge_crinex.h"
#include "gnss_engine/ge_eph.h"
#include "gnss_engine/ge_models.h"
#include "gnss_engine/ge_netrtk.h"
#include "gnss_engine/ge_products.h"
#include "gnss_engine/ge_time.h"

#include <math.h>
#include <stdckdint.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Bornes de lecture (fichier quelconque) : une journée de RINEX à 1 Hz tient largement. */
#define TEXTE_MAX ((size_t)1 << 30)
#define NOM_MAX 64
#define STATIONS_MAX 16

/* ---- Fichiers ---------------------------------------------------------------------------------- */

/* Lit un fichier entier (octets bruts : le Rust remplace l'UTF-8 invalide par U+FFFD, ce qui
 * ne change rien pour un RINEX ASCII). */
static char *lire_fichier(const char *chemin, size_t *n)
{
    FILE *f = fopen(chemin, "rb");
    char *t = nullptr;
    size_t cap = 0, lu = 0;
    if (!f) return nullptr;
    for (;;) {
        if (lu == cap) {
            size_t nc;
            char *q;
            if (cap >= TEXTE_MAX || ckd_mul(&nc, cap ? cap : (size_t)65536, (size_t)2) || ckd_add(&nc, nc, (size_t)1)) {
                free(t);
                fclose(f);
                return nullptr;
            }
            q = realloc(t, nc);
            if (!q) {
                free(t);
                fclose(f);
                return nullptr;
            }
            t = q;
            cap = nc - 1;
        }
        size_t k = fread(t + lu, 1, cap - lu, f);
        lu += k;
        if (k == 0) break;
    }
    if (ferror(f)) {
        free(t);
        fclose(f);
        return nullptr;
    }
    fclose(f);
    t[lu] = '\0';
    *n = lu;
    return t;
}

static bool existe(const char *chemin)
{
    FILE *f = fopen(chemin, "rb");
    if (!f) return false;
    fclose(f);
    return true;
}

static bool contient(const char *t, size_t n, const char *motif)
{
    size_t m = strlen(motif);
    for (size_t i = 0; i + m <= n; i++)
        if (memcmp(t + i, motif, m) == 0) return true;
    return false;
}

/* `lire_obs` de gnss-vrs : CRINEX décompressé s'il le faut, puis parse_rinex_obs. */
static int lire_obs_texte(const char *texte, size_t n, ge_rinex_obs *out)
{
    ge_string err = {};
    int rc;
    if (contient(texte, n, "CRINEX VERS")) {
        ge_string rnx = {};
        ge_crx_error ce;
        memset(&ce, 0, sizeof ce);
        if (ge_crx_decompress(texte, n, &rnx, &ce) != GC_OK) {
            ge_crx_error_free(&ce);
            ge_string_free(&rnx);
            return 0;
        }
        ge_crx_error_free(&ce);
        rc = ge_parse_rinex_obs(rnx.s ? rnx.s : "", rnx.len, out, &err);
        ge_string_free(&rnx);
    } else {
        rc = ge_parse_rinex_obs(texte, n, out, &err);
    }
    ge_string_free(&err);
    return rc == GC_OK;
}

static int lire_obs(const char *chemin, ge_rinex_obs *out)
{
    size_t n = 0;
    char *t = lire_fichier(chemin, &n);
    int ok;
    if (!t) return 0;
    ok = lire_obs_texte(t, n, out);
    free(t);
    return ok;
}

/* ---- coordonnees.csv (`lire_coordonnees`) ------------------------------------------------------ */

typedef struct {
    char nom[NOM_MAX];
    double xyz[3];
} Coord;

static bool blanc(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f'; }

/* Champ [a, b) sans blancs autour, copié dans buf (NUL). Faux s'il est trop long. */
static bool champ(const char *a, const char *b, char *buf, size_t cap)
{
    while (a < b && blanc(*a)) a++;
    while (b > a && blanc(b[-1])) b--;
    if ((size_t)(b - a) >= cap) return false;
    memcpy(buf, a, (size_t)(b - a));
    buf[b - a] = '\0';
    return true;
}

/* `str::parse::<f64>` puis `is_finite` : chiffres, point, exposant, signe ; pas d'hexadécimal
 * ni d'« inf »/« nan » (que strtod accepterait). */
static bool reel_rust(const char *s, double *v)
{
    char *fin;
    const char *p = s;
    bool chiffre = false;
    if (*p == '+' || *p == '-') p++;
    while (*p >= '0' && *p <= '9') p++, chiffre = true;
    if (*p == '.') {
        p++;
        while (*p >= '0' && *p <= '9') p++, chiffre = true;
    }
    if (!chiffre) return false;
    if (*p == 'e' || *p == 'E') {
        p++;
        if (*p == '+' || *p == '-') p++;
        if (!(*p >= '0' && *p <= '9')) return false;
        while (*p >= '0' && *p <= '9') p++;
    }
    if (*p) return false;
    *v = strtod(s, &fin);
    return *fin == '\0' && isfinite(*v);
}

/* Rend le nombre de stations (> 0), ou -1. *out alloué. */
static int lire_coordonnees(const char *texte, size_t n, Coord **out)
{
    Coord *c = nullptr;
    int nc = 0, cap = 0;
    size_t i = 0;
    bool premiere = true;
    *out = nullptr;
    while (i < n) {
        size_t j = i;
        while (j < n && texte[j] != '\n') j++;
        const char *a = texte + i, *b = texte + j;
        i = j + 1;
        /* `lines()` : la fin de ligne \r\n est retirée. */
        if (b > a && b[-1] == '\r') b--;
        if (premiere) {
            premiere = false;
            continue;
        }
        {
            const char *p = a;
            while (p < b && blanc(*p)) p++;
            if (p == b) continue;
        }
        const char *bornes[5];
        int nf = 0;
        bornes[0] = a;
        for (const char *p = a; p < b && nf < 4; p++)
            if (*p == ',') bornes[++nf] = p + 1;
        if (nf != 3 || memchr(bornes[3], ',', (size_t)(b - bornes[3]))) goto refus;
        bornes[4] = b + 1;
        char nom[NOM_MAX], buf[64];
        double v[3];
        if (!champ(bornes[0], bornes[1] - 1, nom, sizeof nom) || !nom[0]) goto refus;
        for (int k = 0; k < 3; k++) {
            if (!champ(bornes[k + 1], bornes[k + 2] - 1, buf, sizeof buf) || !reel_rust(buf, &v[k])) goto refus;
        }
        for (int k = 0; k < nc; k++)
            if (strcmp(c[k].nom, nom) == 0) goto refus;
        if (nc == cap) {
            int ncap;
            size_t octets;
            Coord *q;
            if (ckd_mul(&ncap, cap ? cap : 8, 2) || ckd_mul(&octets, (size_t)ncap, sizeof *c)) goto refus;
            q = realloc(c, octets);
            if (!q) goto refus;
            c = q;
            cap = ncap;
        }
        memcpy(c[nc].nom, nom, sizeof nom);
        memcpy(c[nc].xyz, v, sizeof v);
        nc++;
    }
    if (nc == 0) goto refus;
    *out = c;
    return nc;
refus:
    free(c);
    return -1;
}

int mnet_coordonnees_texte(const char *texte, size_t n)
{
    Coord *c = nullptr;
    int k = lire_coordonnees(texte, n, &c);
    free(c);
    return k;
}

/* ---- Stations (`charger`, `placer`, `bandes_de`, `codes_de`, `station_du_coeur`) ------------- */

typedef struct {
    char nom[NOM_MAX];
    char court[8];
    int rang_bases; /* rang dans --bases (gnss_net) */
    double arp[3];
    ge_rinex_obs obs;
    char *recepteur;
    ge_net_station st;
    /* Époques de la fenêtre : (seconde GPS, rang), triées, une par seconde (la dernière). */
    int64_t *sec;
    size_t *rang;
    size_t n_fen;
} Station;

/* `placer` sans décalage inscrit ni SINEX : repère + H/E/N dans les axes de Geodetic::from_ecef,
 * additionnés dans l'ordre du Rust (repère + E·e, + N·n, + U·h). */
static void placer(const double xyz[3], const double hen[3], double arp[3])
{
    ge_geodetic g = ge_geodetic_from_ecef(xyz);
    double e[3], n[3], u[3], se[3], sn[3], su[3], a1[3], a2[3];
    ge_geodetic_enu_axes(&g, e, n, u);
    ge_scale(e, hen[1], se);
    ge_scale(n, hen[2], sn);
    ge_scale(u, hen[0], su);
    ge_add(xyz, se, a1);
    ge_add(a1, sn, a2);
    ge_add(a2, su, arp);
}

/* `bandes_de` et `codes_de` (comme gv_bandes_codes de c_port/vrs). */
static void bandes_codes(const ge_rinex_obs_header *h, ge_net_station *st)
{
    for (size_t i = 0; i < h->n_obs_types; i++) {
        const ge_obs_types *t = &h->obs_types[i];
        int sys = (int)t->sys;
        uint32_t masque = 0;
        if (sys < 0 || sys >= GE_NET_MAX_SYS) continue;
        for (size_t j = 0; j < t->n; j++) {
            const ge_string *c = &t->types[j];
            if (c->len < 2 || c->s[0] != 'L') continue;
            unsigned char d = (unsigned char)c->s[1];
            if (d < '0' || d > '9') continue;
            uint8_t b = (uint8_t)(d - '0');
            masque |= 1u << b;
            if (c->len <= 2) continue;
            ge_phase_codes *pc = nullptr;
            for (size_t k = 0; k < st->n_phase_codes; k++)
                if (st->phase_codes[k].sys == t->sys && st->phase_codes[k].band == b) pc = &st->phase_codes[k];
            if (!pc) {
                if (st->n_phase_codes >= GE_NET_MAX_PHASE_CODES) continue;
                pc = &st->phase_codes[st->n_phase_codes++];
                *pc = (ge_phase_codes){.sys = t->sys, .band = b};
            }
            unsigned char a = (unsigned char)c->s[2];
            if (a < 128) pc->chars[a / 64] |= UINT64_C(1) << (a % 64);
        }
        if (masque) {
            st->has_bands[sys] = true;
            st->bands[sys] = masque;
        }
    }
}

/* Station du cœur depuis un RINEX déjà lu (nom et récepteur empruntés à s). */
static int poser_station(Station *s)
{
    const ge_string *r = &s->obs.header.receiver_type;
    const char *a = r->s ? r->s : "", *b = a + r->len;
    while (a < b && blanc(*a)) a++;
    while (b > a && blanc(b[-1])) b--;
    s->recepteur = malloc((size_t)(b - a) + 1);
    if (!s->recepteur) return 0;
    memcpy(s->recepteur, a, (size_t)(b - a));
    s->recepteur[b - a] = '\0';
    ge_net_station_new(&s->st, s->court, strlen(s->court), s->arp);
    s->st.antenna = nullptr;
    s->st.receiver = s->recepteur;
    s->st.receiver_len = (size_t)(b - a);
    bandes_codes(&s->obs.header, &s->st);
    s->st.has_l2_tracked = true;
    for (size_t k = 0; k < s->obs.n_epochs; k++) ge_l2_tracked_add(&s->st.l2_tracked, &s->obs.epochs[k]);
    return 1;
}

static void liberer_station(Station *s)
{
    ge_rinex_obs_free(&s->obs);
    free(s->recepteur);
    free(s->sec);
    free(s->rang);
    memset(s, 0, sizeof *s);
}

int mnet_station_texte(const char *texte, size_t n)
{
    Station s;
    int ok;
    memset(&s, 0, sizeof s);
    memcpy(s.court, "FUZZ", 5);
    if (!lire_obs_texte(texte, n, &s.obs)) return 0;
    ok = poser_station(&s);
    liberer_station(&s);
    return ok;
}

/* `charger` : NOM.crx, sinon NOM.obs, sinon NOM.rnx. */
static int charger(const char *dossier, const Coord *c, Station *s)
{
    char chemin[1024];
    static const char *const ext[3] = {"crx", "obs", "rnx"};
    int k;
    for (k = 0; k < 3; k++) {
        int w = snprintf(chemin, sizeof chemin, "%s/%s.%s", dossier, c->nom, ext[k]);
        if (w < 0 || (size_t)w >= sizeof chemin) return 0;
        if (k == 2 || existe(chemin)) break;
    }
    if (!lire_obs(chemin, &s->obs)) return 0;
    snprintf(s->nom, sizeof s->nom, "%s", c->nom);
    /* `court` : les quatre premiers octets (le nom entier s'il est plus court). */
    {
        size_t L = strlen(c->nom);
        if (L > 4) L = 4;
        memcpy(s->court, c->nom, L);
        s->court[L] = '\0';
    }
    placer(c->xyz, s->obs.header.antenna_delta_hen, s->arp);
    return poser_station(s);
}

/* ---- Fenêtre (`fenetre`, `sod`, index des époques) -------------------------------------------- */

static int64_t sod(int64_t sec)
{
    int64_t r = sec % 86400;
    return r < 0 ? r + 86400 : r;
}

/* `(x).round() as i64` (saturé, NaN → 0). */
static int64_t arrondi_i64(double x)
{
    if (x != x) return 0;
    x = round(x);
    if (x >= 9223372036854775807.0) return INT64_MAX;
    if (x <= -9223372036854775808.0) return INT64_MIN;
    return (int64_t)x;
}

static int cmp_i64(const void *a, const void *b)
{
    int64_t x = *(const int64_t *)a, y = *(const int64_t *)b;
    return (x > y) - (x < y);
}

typedef struct {
    int64_t sec;
    size_t rang;
} Cle;

static int cmp_cle(const void *a, const void *b)
{
    const Cle *x = a, *y = b;
    if (x->sec != y->sec) return (x->sec > y->sec) - (x->sec < y->sec);
    return (x->rang > y->rang) - (x->rang < y->rang);
}

/* BTreeMap<sec, rang> : pour une seconde répétée, le dernier rang gagne. */
static int indexer(Station *s, int64_t debut, int64_t fin)
{
    size_t n = 0, m = 0;
    Cle *c;
    if (s->obs.n_epochs == 0) return 1;
    c = calloc(s->obs.n_epochs, sizeof *c);
    if (!c) return 0;
    for (size_t k = 0; k < s->obs.n_epochs; k++) {
        int64_t sec = s->obs.epochs[k].t.sec, d = sod(sec);
        if (d >= debut && d < fin) c[n++] = (Cle){sec, k};
    }
    qsort(c, n, sizeof *c, cmp_cle);
    s->sec = calloc(n ? n : 1, sizeof *s->sec);
    s->rang = calloc(n ? n : 1, sizeof *s->rang);
    if (!s->sec || !s->rang) {
        free(c);
        return 0;
    }
    for (size_t k = 0; k < n; k++) {
        if (m > 0 && s->sec[m - 1] == c[k].sec) {
            s->rang[m - 1] = c[k].rang;
        } else {
            s->sec[m] = c[k].sec;
            s->rang[m] = c[k].rang;
            m++;
        }
    }
    s->n_fen = m;
    free(c);
    return 1;
}

static const ge_epoch_obs *epoque_de(const Station *s, int64_t sec)
{
    size_t a = 0, b = s->n_fen;
    while (a < b) {
        size_t m = a + (b - a) / 2;
        if (s->sec[m] < sec)
            a = m + 1;
        else
            b = m;
    }
    if (a < s->n_fen && s->sec[a] == sec) return &s->obs.epochs[s->rang[a]];
    return nullptr;
}

/* ---- Réseau --------------------------------------------------------------------------------- */

/* Noms de --bases, dans l'ordre (comme gnss_net et l'ancien cœur). */
static int decouper_bases(const char *bases, char noms[][NOM_MAX], int max)
{
    int n = 0;
    const char *p = bases;
    while (p && *p && n < max) {
        int k = 0;
        while (*p && *p != ',' && k < NOM_MAX - 1) noms[n][k++] = *p++;
        while (*p && *p != ',') p++;
        noms[n][k] = '\0';
        if (*p == ',') p++;
        if (noms[n][0]) n++;
    }
    return n;
}

int mnet_reseau(const char *dossier, const char *maitre, const char *bases, double debut_h, double heures, FILE *csv)
{
    return mnet_reseau_ex(dossier, maitre, bases, debut_h, heures, csv, nullptr, nullptr);
}

int mnet_reseau_ex(const char *dossier, const char *maitre, const char *bases, double debut_h, double heures,
                   FILE *csv, MnetCrochet crochet, void *ud)
{
    char noms[STATIONS_MAX][NOM_MAX], chemin[1024];
    Coord *coords = nullptr;
    Station *sta = nullptr;
    ge_nav_store nav;
    ge_net_core coeur;
    ge_net_config cfg;
    ge_net_station *st = nullptr;
    int64_t *instants = nullptr;
    size_t ninst = 0;
    int nb, nc, nsta = 0, im = -1, code = 2;
    long nlignes = 0;
    bool coeur_pret = false;
    int64_t debut = arrondi_i64(debut_h * 3600.0), fin = arrondi_i64((debut_h + heures) * 3600.0);
    char *texte;
    size_t n;

    memset(&coeur, 0, sizeof coeur);
    ge_nav_store_unbounded(&nav);
    nav.gal_prefer_inav = false;
    nb = decouper_bases(bases, noms, STATIONS_MAX);
    if (nb < 2) {
        fprintf(stderr, "réseau : --bases doit nommer au moins deux bases\n");
        goto fin;
    }
    if (snprintf(chemin, sizeof chemin, "%s/coordonnees.csv", dossier) >= (int)sizeof chemin) goto fin;
    texte = lire_fichier(chemin, &n);
    if (!texte) {
        fprintf(stderr, "réseau : %s illisible\n", chemin);
        goto fin;
    }
    nc = lire_coordonnees(texte, n, &coords);
    free(texte);
    if (nc < 0) {
        fprintf(stderr, "réseau : coordonnees.csv illisible\n");
        goto fin;
    }
    if (snprintf(chemin, sizeof chemin, "%s/brdc.nav", dossier) >= (int)sizeof chemin) goto fin;
    texte = lire_fichier(chemin, &n);
    {
        size_t ajoutees = 0;
        ge_string err = {};
        int rc = texte ? ge_parse_rinex_nav(texte, n, &nav, &ajoutees, &err) : GC_ERR_NULL;
        ge_string_free(&err);
        free(texte);
        if (rc != GC_OK || ajoutees == 0) {
            fprintf(stderr, "réseau : brdc.nav illisible ou vide\n");
            goto fin;
        }
    }
    /* Ordre de coordonnees.csv, filtré par --bases (comme fabrique). */
    sta = calloc((size_t)nc, sizeof *sta);
    if (!sta) goto fin;
    for (int k = 0; k < nc; k++) {
        int r = -1;
        for (int j = 0; j < nb; j++)
            if (strcmp(noms[j], coords[k].nom) == 0) r = j;
        if (r < 0) continue;
        sta[nsta].rang_bases = r;
        if (!charger(dossier, &coords[k], &sta[nsta])) {
            fprintf(stderr, "réseau : %s illisible\n", coords[k].nom);
            nsta++;
            goto fin;
        }
        nsta++;
    }
    for (int k = 0; k < nsta; k++)
        if (strcmp(sta[k].court, maitre) == 0 || strcmp(sta[k].nom, maitre) == 0) {
            im = k;
            break;
        }
    if (nsta < 2 || im < 0) {
        fprintf(stderr, "réseau : la maîtresse et une autre base de coordonnees.csv sont requises\n");
        goto fin;
    }
    st = calloc((size_t)nsta, sizeof *st);
    if (!st) goto fin;
    for (int k = 0; k < nsta; k++) st[k] = sta[k].st;
    ge_net_config_default(&cfg);
    if (ge_net_core_new(&coeur, &cfg, st, (size_t)nsta) != GC_OK) goto fin;
    coeur_pret = true;
    /* Instants : union des secondes de la fenêtre, toutes bases confondues. */
    {
        size_t total = 0, m = 0;
        for (int k = 0; k < nsta; k++) {
            if (!indexer(&sta[k], debut, fin)) goto fin;
            if (ckd_add(&total, total, sta[k].n_fen)) goto fin;
        }
        instants = calloc(total ? total : 1, sizeof *instants);
        if (!instants) goto fin;
        for (int k = 0; k < nsta; k++)
            for (size_t j = 0; j < sta[k].n_fen; j++) instants[m++] = sta[k].sec[j];
        qsort(instants, m, sizeof *instants, cmp_i64);
        for (size_t j = 0; j < m; j++)
            if (ninst == 0 || instants[ninst - 1] != instants[j]) instants[ninst++] = instants[j];
    }
    {
        const ge_epoch_obs **lot = calloc((size_t)nsta, sizeof *lot);
        ge_epoch_obs *vues = calloc((size_t)nsta, sizeof *vues);
        ge_sat_obs **sats = calloc((size_t)nsta, sizeof *sats);
        if (!lot || !vues || !sats) {
            free(lot);
            free(vues);
            free(sats);
            goto fin;
        }
        code = 0;
        for (size_t ii = 0; ii < ninst && code == 0; ii++) {
            int64_t k = instants[ii];
            ge_epoch t = ge_epoch_new(k, 0.0);
            ge_net_epoch ep;
            ge_civil cv = ge_epoch_to_gps_civil(t);
            memset(&ep, 0, sizeof ep);
            /* `gps_galileo` : vue des seuls satellites GPS et Galileo (copie superficielle). */
            for (int b = 0; b < nsta; b++) {
                const ge_epoch_obs *e = epoque_de(&sta[b], k);
                lot[b] = nullptr;
                free(sats[b]);
                sats[b] = nullptr;
                if (!e) continue;
                sats[b] = calloc(e->n_sats ? e->n_sats : 1, sizeof **sats);
                if (!sats[b]) {
                    code = 2;
                    break;
                }
                vues[b] = (ge_epoch_obs){.t = e->t, .station_id = e->station_id, .sats = sats[b]};
                for (size_t s = 0; s < e->n_sats; s++)
                    if (e->sats[s].sat.sys == GC_GPS || e->sats[s].sat.sys == GC_GALILEO)
                        sats[b][vues[b].n_sats++] = e->sats[s];
                vues[b].cap_sats = vues[b].n_sats;
                lot[b] = &vues[b];
            }
            if (code) break;
            if (ge_net_core_process(&coeur, t, lot, (size_t)nsta, &nav, &ep) != GC_OK) {
                ge_net_epoch_free(&ep);
                code = 2;
                break;
            }
            if (crochet) {
                MnetPoint balise;
                memset(&balise, 0, sizeof balise);
                balise.y = (int)cv.y;
                balise.mo = (int)cv.m;
                balise.d = (int)cv.d;
                balise.h = (int)cv.h;
                balise.mi = (int)cv.min;
                balise.sec = cv.s;
                balise.gps_sec = (long)k;
                balise.base = -1;
                balise.maitre = -1;
                crochet(ud, &balise);
            }
            /* Maîtresses : celle du CSV, et avec un crochet toutes, dans l'ordre de --bases. */
            for (int r = 0; r < (crochet ? nb : 1) && code == 0; r++) {
                int m = -1;
                if (!crochet) {
                    m = im;
                } else {
                    for (int j = 0; j < nsta; j++)
                        if (sta[j].rang_bases == r) m = j;
                    if (m < 0) continue;
                }
                ge_base_corrections *bc = nullptr;
                size_t nbc = 0;
                if (ge_net_core_corrections_from(&coeur, (size_t)m, &ep, false, &bc, &nbc) != GC_OK) {
                    code = 2;
                    break;
                }
                for (size_t q = 0; q < nbc; q++) {
                    const Station *base = &sta[bc[q].station];
                    for (size_t u = 0; u < bc[q].n_sats; u++) {
                        const ge_sat_correction *c = &bc[q].sats[u];
                        char id[8];
                        (void)gc_sat_format(c->sat, id, sizeof id);
                        if (m == im) {
                            if (csv)
                                fprintf(csv,
                                        "%04lld %02u %02u %02u %02u %06.3f,%s,%s,%.4f,%.4f,%.4f,%.4f,%d,%lld,%lld\n",
                                        (long long)cv.y, cv.m, cv.d, cv.h, cv.min, cv.s, base->court, id, c->iono_m,
                                        c->nondisp_m + c->tropo_model_m, c->sigma_iono_m, c->sigma_nondisp_m,
                                        c->closed ? 1 : 0, (long long)c->wl, (long long)c->n1);
                            nlignes++;
                        }
                        if (crochet) {
                            MnetPoint p;
                            memset(&p, 0, sizeof p);
                            p.y = (int)cv.y;
                            p.mo = (int)cv.m;
                            p.d = (int)cv.d;
                            p.h = (int)cv.h;
                            p.mi = (int)cv.min;
                            p.sec = cv.s;
                            p.gps_sec = (long)k;
                            p.frac = 0.0;
                            p.base = base->rang_bases;
                            p.maitre = sta[m].rang_bases;
                            p.hops = (int)bc[q].hops;
                            p.sys = c->sat.sys == GC_GPS ? 1 : 3;
                            p.prn = c->sat.prn;
                            p.ferme = c->closed ? 1 : 0;
                            p.wl = (long)c->wl;
                            p.n1 = (long)c->n1;
                            p.iono = c->iono_m;
                            p.nondisp = c->nondisp_m;
                            p.tropo = c->tropo_model_m;
                            p.sig_i = c->sigma_iono_m;
                            p.sig_n = c->sigma_nondisp_m;
                            p.el = c->el_deg;
                            snprintf(p.nom, sizeof p.nom, "%s", base->court);
                            crochet(ud, &p);
                        }
                    }
                }
                ge_base_corrections_free(bc, nbc);
            }
            ge_net_epoch_free(&ep);
        }
        for (int b = 0; b < nsta; b++) free(sats[b]);
        free(sats);
        free(vues);
        free(lot);
    }
    if (code == 0) {
        fprintf(stderr, "mnet-etat : réseau, %ld lignes, %zu liaisons\n", nlignes, coeur.n_links);
        code = nlignes > 0 ? 0 : 3;
    }
fin:
    if (coeur_pret) ge_net_core_free(&coeur);
    free(st);
    for (int k = 0; k < nsta; k++) liberer_station(&sta[k]);
    free(sta);
    free(coords);
    free(instants);
    ge_nav_store_free(&nav);
    return code;
}

/* ---- Aides de test-suite -------------------------------------------------------------------- */

static gc_constellation sys_de_lettre(char c, bool *ok)
{
    *ok = c == 'G' || c == 'E';
    return c == 'E' ? GC_GALILEO : GC_GPS;
}

int mnet_lister_types(const char *chemin, char sys, char *buf, int cap)
{
    ge_rinex_obs r;
    bool ok;
    gc_constellation s = sys_de_lettre(sys, &ok);
    int pos = 0;
    if (!buf || cap < 1 || !ok) return -1;
    buf[0] = '\0';
    memset(&r, 0, sizeof r);
    if (!lire_obs(chemin, &r)) return -1;
    const ge_obs_types *t = ge_rinex_obs_types(&r.header, s);
    if (!t) {
        ge_rinex_obs_free(&r);
        return -1;
    }
    for (size_t i = 0; i < t->n; i++) {
        int w = snprintf(buf + pos, (size_t)(cap - pos), "%s%s", pos ? " " : "", t->types[i].s ? t->types[i].s : "");
        if (w < 0 || w >= cap - pos) break;
        pos += w;
    }
    ge_rinex_obs_free(&r);
    return pos;
}

int mnet_mesure_obs(const char *chemin, char sys, int prn, int band, char attr, int phase, double *val)
{
    ge_rinex_obs r;
    bool ok;
    gc_constellation s = sys_de_lettre(sys, &ok);
    int trouve = 0;
    if (!ok) return 0;
    memset(&r, 0, sizeof r);
    if (!lire_obs(chemin, &r)) return 0;
    for (size_t e = 0; e < r.n_epochs && !trouve; e++) {
        const ge_epoch_obs *ep = &r.epochs[e];
        for (size_t k = 0; k < ep->n_sats && !trouve; k++) {
            const ge_sat_obs *so = &ep->sats[k];
            if (so->sat.sys != s || so->sat.prn != prn) continue;
            for (size_t g = 0; g < so->n_signals; g++) {
                const ge_obs_signal *x = &so->signals[g];
                if (x->sig.band != band || x->sig.attr != (uint32_t)(unsigned char)attr) continue;
                if (phase ? x->has_phase : x->has_code) {
                    if (val) *val = phase ? x->phase : x->code;
                    trouve = 1;
                    break;
                }
            }
        }
    }
    ge_rinex_obs_free(&r);
    return trouve;
}

int mnet_plan_bandes(const char *const *chemins, int n, char sys, int *b1, int *b2)
{
    Station sta[8];
    ge_net_station st[8];
    ge_band_plan plan;
    bool ok;
    gc_constellation s = sys_de_lettre(sys, &ok), systemes[2] = {GC_GPS, GC_GALILEO};
    int k, rc = 0;
    if (!chemins || n < 1 || n > 8 || !ok || !b1 || !b2) return 0;
    memset(sta, 0, sizeof sta);
    for (k = 0; k < n; k++) {
        memcpy(sta[k].court, "PLAN", 5);
        if (!lire_obs(chemins[k], &sta[k].obs) || !poser_station(&sta[k])) goto fin;
        st[k] = sta[k].st;
    }
    ge_band_plan_of(st, (size_t)n, systemes, 2, &plan);
    if (plan.has[s]) {
        *b1 = plan.b1[s];
        *b2 = plan.b2[s];
        rc = 1;
    }
fin:
    for (k = 0; k < n; k++) liberer_station(&sta[k]);
    return rc;
}
