/*
 * Banc VBS+ : lecture des fichiers d'observations RINEX 2.x, en clair ou compressés Hatanaka
 * version 1.0 (« Compact RINEX 1.0 »). Écrit ici : les modules portés de c_port ne lisent que
 * RINEX 3 et 4. Voir vp_reel.h.
 *
 * Un RINEX 2 ne nomme pas la voie suivie (« L2 » sans dire P(Y) ou L2C). Les observables sont
 * rendus sous les noms RINEX 3 que le reste du banc connaît :
 *   GPS      L1/C1 → 1C ; L2/P2 → 2W (la phase L2 n'est gardée que si le code P2 est là : sinon
 *            elle peut venir du L2C) ; L5/C5 → 5Q ;
 *   Galileo  L1/C1 → 1C ; L5/C5 → 5Q ; L7/C7 → 7Q ; L8/C8 → 8Q.
 * Les autres systèmes (GLONASS, SBAS) ne sont pas rendus.
 */
#define _POSIX_C_SOURCE 200809L
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_common.h"
#include "vp_reel.h"

#define R2_MAX_TYPES 40
#define R2_MAX_SATS 80
#define R2_ORDRE_MAX 5
#define R2_LIGNE 2048

typedef struct {
    const char *p;
    size_t n, pos, numero;
} lignes;

/* Ligne suivante, sans fin de ligne : faux à la fin du texte. */
static bool ligne_suivante(lignes *l, const char **s, size_t *n)
{
    if (l->pos >= l->n) return false;
    size_t d = l->pos;
    while (l->pos < l->n && l->p[l->pos] != '\n') l->pos++;
    size_t f = l->pos;
    if (l->pos < l->n) l->pos++;
    if (f > d && l->p[f - 1] == '\r') f--;
    *s = l->p + d;
    *n = f - d;
    l->numero++;
    return true;
}

typedef struct {
    bool has;
    int ordre, arc;
    int64_t u[R2_ORDRE_MAX + 1];
} champ_diff;

typedef struct {
    char id[4];
    champ_diff c[R2_MAX_TYPES];
    char drapeaux[2 * R2_MAX_TYPES];
} etat_sat;

typedef struct {
    char types[R2_MAX_TYPES][3];
    size_t n_types;
    bool compact;
    char *err;
    size_t cap_err;
    size_t ligne;
} lecteur;

static int refuser(lecteur *r, const char *quoi)
{
    if (r->err && r->cap_err) snprintf(r->err, r->cap_err, "RINEX 2, ligne %zu : %s", r->ligne, quoi);
    return GC_ERR_DOMAIN;
}

/* Copie un champ de colonnes fixes (rang `d`, longueur `w`), sans les espaces autour. */
static void colonnes(const char *s, size_t n, size_t d, size_t w, char *out, size_t cap)
{
    size_t f = d + w;
    if (f > n) f = n;
    while (d < f && s[d] == ' ') d++;
    while (f > d && s[f - 1] == ' ') f--;
    size_t k = f > d ? f - d : 0;
    if (k >= cap) k = cap - 1;
    if (k) memcpy(out, s + d, k);
    out[k] = '\0';
}

static bool nombre(const char *s, size_t n, size_t d, size_t w, double *v)
{
    char t[40];
    colonnes(s, n, d, w, t, sizeof t);
    if (!t[0]) return false;
    char *fin;
    errno = 0;
    double x = strtod(t, &fin);
    if (errno != 0 || fin == t || *fin != '\0' || !isfinite(x)) return false;
    *v = x;
    return true;
}

static int chaine(ge_string *dst, const char *s)
{
    size_t n = strlen(s);
    if (n == 0) return GC_OK;
    char *p = malloc(n + 1);
    if (!p) return GC_ERR_NOMEM;
    memcpy(p, s, n + 1);
    free(dst->s);
    dst->s = p;
    dst->len = n;
    return GC_OK;
}

static bool etiquette(const char *s, size_t n, const char *nom)
{
    size_t k = strlen(nom);
    return n >= 60 + k && memcmp(s + 60, nom, k) == 0;
}

static int entete(lecteur *r, lignes *l, ge_rinex_obs_header *h)
{
    const char *s;
    size_t n;
    bool version = false, fin = false;
    size_t attendus = 0;
    while (!fin && ligne_suivante(l, &s, &n)) {
        r->ligne = l->numero;
        char t[64];
        if (etiquette(s, n, "RINEX VERSION / TYPE")) {
            double v;
            if (!nombre(s, n, 0, 9, &v) || v < 2.0 || v >= 3.0) return refuser(r, "version autre que 2.x");
            if (n < 21 || s[20] != 'O') return refuser(r, "ce n'est pas un fichier d'observations");
            h->version = v;
            version = true;
        } else if (etiquette(s, n, "MARKER NAME")) {
            colonnes(s, n, 0, 60, t, sizeof t);
            if (chaine(&h->marker, t) != GC_OK) return GC_ERR_NOMEM;
        } else if (etiquette(s, n, "REC # / TYPE / VERS")) {
            colonnes(s, n, 20, 20, t, sizeof t);
            if (chaine(&h->receiver_type, t) != GC_OK) return GC_ERR_NOMEM;
        } else if (etiquette(s, n, "ANT # / TYPE")) {
            colonnes(s, n, 0, 20, t, sizeof t);
            if (chaine(&h->antenna_serial, t) != GC_OK) return GC_ERR_NOMEM;
            colonnes(s, n, 20, 20, t, sizeof t);
            if (chaine(&h->antenna_type, t) != GC_OK) return GC_ERR_NOMEM;
        } else if (etiquette(s, n, "APPROX POSITION XYZ")) {
            h->has_approx_xyz = nombre(s, n, 0, 14, &h->approx_xyz[0]) && nombre(s, n, 14, 14, &h->approx_xyz[1]) &&
                                nombre(s, n, 28, 14, &h->approx_xyz[2]);
        } else if (etiquette(s, n, "ANTENNA: DELTA H/E/N")) {
            for (size_t k = 0; k < 3; k++)
                if (!nombre(s, n, 14 * k, 14, &h->antenna_delta_hen[k])) h->antenna_delta_hen[k] = 0.0;
        } else if (etiquette(s, n, "INTERVAL")) {
            h->has_interval = nombre(s, n, 0, 10, &h->interval);
        } else if (etiquette(s, n, "# / TYPES OF OBSERV")) {
            double v;
            if (attendus == 0) {
                if (!nombre(s, n, 0, 6, &v) || v < 1.0 || v > R2_MAX_TYPES) return refuser(r, "nombre de types d'observation");
                attendus = (size_t)v;
            }
            for (size_t k = 0; k < 9 && r->n_types < attendus; k++) {
                colonnes(s, n, 6 + 6 * k, 6, t, sizeof t);
                if (strlen(t) != 2) return refuser(r, "type d'observation mal écrit");
                memcpy(r->types[r->n_types++], t, 3);
            }
        } else if (etiquette(s, n, "END OF HEADER")) {
            fin = true;
        }
    }
    if (!fin) return refuser(r, "en-tête sans fin");
    if (!version) return refuser(r, "en-tête sans version");
    if (r->n_types == 0 || r->n_types != attendus) return refuser(r, "types d'observation absents");
    return GC_OK;
}

/* Différence de texte de Hatanaka : espace = caractère gardé, « & » = espace, autre = remplacé. */
static void texte_diff(char *etat, size_t *n_etat, size_t cap, const char *s, size_t n)
{
    for (size_t i = 0; i < n && i + 1 < cap; i++) {
        if (i >= *n_etat) {
            while (*n_etat < i) etat[(*n_etat)++] = ' ';
            *n_etat = i + 1;
            etat[i] = ' ';
        }
        if (s[i] == '&') etat[i] = ' ';
        else if (s[i] != ' ') etat[i] = s[i];
    }
    etat[*n_etat < cap ? *n_etat : cap - 1] = '\0';
}

typedef struct {
    int phase, code, cnr; /* rang du type, −1 s'il manque */
    int code_exige;       /* rang du code sans lequel la phase n'est pas gardée, −1 : aucun */
    int code_exclu;       /* rang du code dont la présence rend l'origine de la phase incertaine, −1 : aucun */
    uint8_t bande;
    char attr;
} voie;

typedef struct {
    voie gps[3], gal[4];
    bool l2c_quart; /* la phase L2 des satellites suivis en L2C est décalée d'un quart de cycle (voir vp_reel.h) */
} voies;

static int rang_type(const lecteur *r, const char *t)
{
    for (size_t k = 0; k < r->n_types; k++)
        if (strcmp(r->types[k], t) == 0) return (int)k;
    return -1;
}

static void preparer_voies(const lecteur *r, voies *v)
{
    v->gps[0] = (voie){rang_type(r, "L1"), rang_type(r, "C1"), rang_type(r, "S1"), -1, -1, 1, 'C'};
    v->gps[1] = (voie){rang_type(r, "L2"), rang_type(r, "P2"), rang_type(r, "S2"), rang_type(r, "P2"), rang_type(r, "C2"), 2, 'W'};
    if (v->gps[1].code < 0) v->gps[1].phase = -1;
    v->gps[2] = (voie){rang_type(r, "L5"), rang_type(r, "C5"), rang_type(r, "S5"), -1, -1, 5, 'Q'};
    v->gal[0] = (voie){rang_type(r, "L1"), rang_type(r, "C1"), rang_type(r, "S1"), -1, -1, 1, 'C'};
    v->gal[1] = (voie){rang_type(r, "L5"), rang_type(r, "C5"), rang_type(r, "S5"), -1, -1, 5, 'Q'};
    v->gal[2] = (voie){rang_type(r, "L7"), rang_type(r, "C7"), rang_type(r, "S7"), -1, -1, 7, 'Q'};
    v->gal[3] = (voie){rang_type(r, "L8"), rang_type(r, "C8"), rang_type(r, "S8"), -1, -1, 8, 'Q'};
    v->l2c_quart = false;
}

/* Un satellite lu : valeurs en millièmes (présentes ou non) et drapeaux. */
typedef struct {
    bool has[R2_MAX_TYPES];
    int64_t milli[R2_MAX_TYPES];
    char lli[R2_MAX_TYPES];
} mesures_sat;

static int ajouter_sat(ge_epoch_obs *e, const char id[4], const mesures_sat *m, const voies *v)
{
    gc_constellation sys;
    const voie *vv;
    size_t nv;
    if (id[0] == 'G' || id[0] == ' ') {
        sys = GC_GPS;
        vv = v->gps;
        nv = 3;
    } else if (id[0] == 'E') {
        sys = GC_GALILEO;
        vv = v->gal;
        nv = 4;
    } else {
        return GC_OK;
    }
    if (!isdigit((unsigned char)id[1]) && id[1] != ' ') return GC_OK;
    if (!isdigit((unsigned char)id[2])) return GC_OK;
    unsigned prn = (unsigned)(id[1] == ' ' ? 0 : id[1] - '0') * 10u + (unsigned)(id[2] - '0');
    if (prn == 0) return GC_OK;
    ge_sat_obs so = {.sat = gc_sat_new(sys, (uint8_t)prn)};
    int rc = GC_OK;
    for (size_t k = 0; k < nv && rc == GC_OK; k++) {
        const voie *w = &vv[k];
        ge_obs_signal x = {.sig = gc_signal_new(w->bande, (uint32_t)w->attr)};
        /* Une valeur nulle vaut « absente » (convention RINEX 2). */
        if (w->code >= 0 && m->has[w->code] && m->milli[w->code] != 0) {
            x.has_code = true;
            x.code = (double)m->milli[w->code] / 1000.0;
        }
        bool exige = w->code_exige < 0 || (m->has[w->code_exige] && m->milli[w->code_exige] != 0);
        if (w->phase >= 0 && exige && m->has[w->phase] && m->milli[w->phase] != 0) {
            x.has_phase = true;
            x.phase = (double)m->milli[w->phase] / 1000.0;
            /* Récepteur dont la phase « L2 » est celle du L2C, non alignée, quand il suit le L2C (code C2 présent) : le
             * quart de cycle de la convention RINEX 3 (« G L2S −0,25 ») la ramène sur celle du L2 P(Y). */
            if (v->l2c_quart && w->code_exclu >= 0 && m->has[w->code_exclu] && m->milli[w->code_exclu] != 0) x.phase -= 0.25;
            char d = m->lli[w->phase];
            if (d >= '0' && d <= '9') {
                x.slip = ((d - '0') & 1) != 0;
                x.half_cycle = ((d - '0') & 2) != 0;
            }
        }
        if (w->cnr >= 0 && m->has[w->cnr] && m->milli[w->cnr] > 0) {
            x.has_cnr = true;
            x.cnr = (double)m->milli[w->cnr] / 1000.0;
        }
        if (x.has_code || x.has_phase) rc = ge_sat_obs_push(&so, &x);
    }
    if (rc == GC_OK && so.n_signals > 0) rc = ge_epoch_obs_push(e, &so);
    ge_sat_obs_free(&so);
    return rc;
}

/* En-tête d'époque RINEX 2 (texte complet) : date, drapeau, nombre de satellites. */
static bool lire_epoque(const char *s, size_t n, ge_epoch *t, int *drapeau, size_t *nsat)
{
    double v[6], f, ns;
    static const size_t d[6] = {1, 4, 7, 10, 13, 15}, w[6] = {2, 2, 2, 2, 2, 11};
    for (int k = 0; k < 6; k++)
        if (!nombre(s, n, d[k], w[k], &v[k])) return false;
    if (!nombre(s, n, 26, 3, &f) || !nombre(s, n, 29, 3, &ns)) return false;
    if (v[0] < 0.0 || v[0] > 99.0 || v[1] < 1.0 || v[1] > 12.0 || v[2] < 1.0 || v[2] > 31.0 || v[3] < 0.0 || v[3] > 24.0 ||
        v[4] < 0.0 || v[4] > 60.0 || v[5] < 0.0 || v[5] > 61.0 || f < 0.0 || f > 9.0 || ns < 0.0 || ns > 999.0)
        return false;
    int annee = (int)v[0] + ((int)v[0] >= 80 ? 1900 : 2000);
    *t = ge_epoch_from_gps_civil(annee, (uint32_t)v[1], (uint32_t)v[2], (uint32_t)v[3], (uint32_t)v[4], v[5]);
    *drapeau = (int)f;
    *nsat = (size_t)ns;
    return true;
}

static int pousser_epoque(ge_rinex_obs *o, ge_epoch_obs *e)
{
    if (o->n_epochs == o->cap_epochs) {
        size_t c = o->cap_epochs ? o->cap_epochs * 2 : 1024;
        ge_epoch_obs *p = realloc(o->epochs, c * sizeof *p);
        if (!p) return GC_ERR_NOMEM;
        o->epochs = p;
        o->cap_epochs = c;
    }
    o->epochs[o->n_epochs++] = *e;
    memset(e, 0, sizeof *e);
    return GC_OK;
}

/* Corps d'un fichier compressé Hatanaka 1.0. */
static int corps_compact(lecteur *r, lignes *l, const voies *v, ge_rinex_obs *o)
{
    char *epoque = calloc(R2_LIGNE, 1);
    etat_sat *avant = calloc(R2_MAX_SATS, sizeof *avant), *maintenant = calloc(R2_MAX_SATS, sizeof *maintenant);
    mesures_sat *m = calloc(1, sizeof *m);
    size_t n_epoque = 0, n_avant = 0;
    int rc = epoque && avant && maintenant && m ? GC_OK : GC_ERR_NOMEM;
    const char *s;
    size_t n;
    while (rc == GC_OK && ligne_suivante(l, &s, &n)) {
        r->ligne = l->numero;
        if (n == 0) continue;
        if (s[0] == '&') {
            n_epoque = n < R2_LIGNE - 1 ? n : R2_LIGNE - 1;
            memcpy(epoque, s, n_epoque);
            epoque[0] = ' ';
            epoque[n_epoque] = '\0';
        } else {
            if (n_epoque == 0) {
                rc = refuser(r, "époque sans initialisation");
                break;
            }
            texte_diff(epoque, &n_epoque, R2_LIGNE, s, n);
        }
        ge_epoch t = {0};
        int drapeau = 0;
        size_t nsat = 0;
        double fe, ne;
        if (nombre(epoque, n_epoque, 26, 3, &fe) && fe > 1.0 && fe < 10.0 && nombre(epoque, n_epoque, 29, 3, &ne) && ne >= 0.0 && ne < 1000.0) {
            /* Événement (avec ou sans date) : `ne` lignes d'en-tête suivent, copiées telles quelles. Tout repart à neuf. */
            for (size_t k = 0; k < (size_t)ne; k++)
                if (!ligne_suivante(l, &s, &n)) break;
            n_avant = 0;
            n_epoque = 0;
            continue;
        }
        if (!lire_epoque(epoque, n_epoque, &t, &drapeau, &nsat)) {
            rc = refuser(r, "ligne d'époque illisible");
            break;
        }
        if (nsat > R2_MAX_SATS || n_epoque < 32 + 3 * nsat) {
            rc = refuser(r, "liste de satellites trop courte");
            break;
        }
        /* Ligne du décalage d'horloge du récepteur : ignorée. */
        if (!ligne_suivante(l, &s, &n)) {
            rc = refuser(r, "fichier tronqué");
            break;
        }
        ge_epoch_obs e = {.t = t};
        for (size_t i = 0; i < nsat && rc == GC_OK; i++) {
            etat_sat *z = &maintenant[i];
            memset(z, 0, sizeof *z);
            memcpy(z->id, epoque + 32 + 3 * i, 3);
            bool connu = false;
            for (size_t q = 0; q < n_avant; q++)
                if (memcmp(avant[q].id, z->id, 3) == 0) {
                    *z = avant[q];
                    connu = true;
                }
            if (!connu) memset(z->drapeaux, ' ', sizeof z->drapeaux);
            if (!ligne_suivante(l, &s, &n)) {
                rc = refuser(r, "fichier tronqué");
                break;
            }
            r->ligne = l->numero;
            size_t p = 0;
            memset(m, 0, sizeof *m);
            for (size_t k = 0; k < r->n_types && rc == GC_OK; k++) {
                size_t d = p;
                while (p < n && s[p] != ' ') p++;
                size_t w = p - d;
                if (p < n) p++; /* le séparateur */
                champ_diff *c = &z->c[k];
                if (w == 0) {
                    c->has = false;
                    continue;
                }
                char mot[40];
                if (w >= sizeof mot) {
                    rc = refuser(r, "valeur trop longue");
                    break;
                }
                memcpy(mot, s + d, w);
                mot[w] = '\0';
                char *esp = strchr(mot, '&'), *fin;
                const char *val = mot;
                if (esp) {
                    *esp = '\0';
                    errno = 0;
                    long ordre = strtol(mot, &fin, 10);
                    if (errno != 0 || fin == mot || *fin != '\0' || ordre < 0 || ordre > R2_ORDRE_MAX) {
                        rc = refuser(r, "ordre de différence refusé");
                        break;
                    }
                    memset(c, 0, sizeof *c);
                    c->has = true;
                    c->ordre = (int)ordre;
                    val = esp + 1;
                } else if (!c->has) {
                    rc = refuser(r, "différence sans valeur de départ");
                    break;
                } else if (c->arc < c->ordre) {
                    c->arc++;
                }
                errno = 0;
                long long x = strtoll(val, &fin, 10);
                if (errno != 0 || fin == val || *fin != '\0') {
                    rc = refuser(r, "valeur illisible");
                    break;
                }
                /* Les sommes restent loin des bornes d'un entier de 64 bits pour des mesures réelles ; une
                 * entrée abîmée est arrêtée ici plutôt que de déborder. */
                if (x > INT64_C(4000000000000000) || x < -INT64_C(4000000000000000)) {
                    rc = refuser(r, "valeur hors bornes");
                    break;
                }
                c->u[c->arc] = x;
                for (int j = c->arc; j > 0 && rc == GC_OK; j--) {
                    if (ckd_add(&c->u[j - 1], c->u[j - 1], c->u[j])) rc = refuser(r, "valeur hors bornes");
                }
                if (rc != GC_OK) break;
                m->has[k] = true;
                m->milli[k] = c->u[0];
            }
            if (rc != GC_OK) break;
            /* Le reste de la ligne : différence de texte des drapeaux (deux par observable). */
            for (size_t q = 0; p + q < n && q < 2 * r->n_types; q++) {
                char ch = s[p + q];
                if (ch == '&') z->drapeaux[q] = ' ';
                else if (ch != ' ') z->drapeaux[q] = ch;
            }
            for (size_t k = 0; k < r->n_types; k++) m->lli[k] = z->drapeaux[2 * k];
            rc = ajouter_sat(&e, z->id, m, v);
        }
        if (rc == GC_OK && drapeau == 0) rc = pousser_epoque(o, &e);
        ge_epoch_obs_free(&e);
        etat_sat *tmp = avant;
        avant = maintenant;
        maintenant = tmp;
        n_avant = nsat;
    }
    free(epoque);
    free(avant);
    free(maintenant);
    free(m);
    return rc;
}

/* Corps d'un fichier RINEX 2 en clair. */
static int corps_clair(lecteur *r, lignes *l, const voies *v, ge_rinex_obs *o)
{
    mesures_sat *m = calloc(1, sizeof *m);
    char (*ids)[4] = calloc(R2_MAX_SATS, sizeof *ids);
    int rc = m && ids ? GC_OK : GC_ERR_NOMEM;
    const char *s;
    size_t n;
    while (rc == GC_OK && ligne_suivante(l, &s, &n)) {
        r->ligne = l->numero;
        if (n == 0) continue;
        ge_epoch t;
        int drapeau;
        size_t nsat;
        if (!lire_epoque(s, n, &t, &drapeau, &nsat)) {
            /* Événement sans date (drapeau > 1 en colonne 29) : on saute ses lignes. */
            double f, ns;
            if (nombre(s, n, 26, 3, &f) && f > 1.0 && nombre(s, n, 29, 3, &ns) && ns >= 0.0 && ns < 1000.0) {
                for (size_t k = 0; k < (size_t)ns; k++)
                    if (!ligne_suivante(l, &s, &n)) break;
                continue;
            }
            rc = refuser(r, "ligne d'époque illisible");
            break;
        }
        if (drapeau > 1) {
            for (size_t k = 0; k < nsat; k++)
                if (!ligne_suivante(l, &s, &n)) break;
            continue;
        }
        if (nsat > R2_MAX_SATS) {
            rc = refuser(r, "trop de satellites");
            break;
        }
        /* Douze satellites par ligne, les suivants sur des lignes de suite (mêmes colonnes). */
        for (size_t i = 0; i < nsat && rc == GC_OK; i++) {
            if (i > 0 && i % 12 == 0 && !ligne_suivante(l, &s, &n)) rc = refuser(r, "fichier tronqué");
            if (rc != GC_OK) break;
            size_t c = 32 + 3 * (i % 12);
            if (c + 3 > n) rc = refuser(r, "liste de satellites trop courte");
            else memcpy(ids[i], s + c, 3);
        }
        ge_epoch_obs e = {.t = t};
        for (size_t i = 0; i < nsat && rc == GC_OK; i++) {
            memset(m, 0, sizeof *m);
            for (size_t k = 0; k < r->n_types && rc == GC_OK; k++) {
                if (k % 5 == 0 && !ligne_suivante(l, &s, &n)) {
                    rc = refuser(r, "fichier tronqué");
                    break;
                }
                r->ligne = l->numero;
                size_t c = 16 * (k % 5);
                double x;
                if (nombre(s, n, c, 14, &x)) {
                    if (fabs(x) > 4.0e12) {
                        rc = refuser(r, "valeur hors bornes");
                        break;
                    }
                    m->has[k] = true;
                    m->milli[k] = (int64_t)llround(x * 1000.0);
                }
                m->lli[k] = c + 14 < n ? s[c + 14] : ' ';
            }
            if (rc == GC_OK) rc = ajouter_sat(&e, ids[i], m, v);
        }
        if (rc == GC_OK && drapeau == 0) rc = pousser_epoque(o, &e);
        ge_epoch_obs_free(&e);
    }
    free(m);
    free(ids);
    return rc;
}

bool vp_reel_est_rinex2(const char *texte, size_t n)
{
    if (!texte) return false;
    /* Dans les trois premières lignes : « COMPACT RINEX FORMAT » en version 1, ou une version 2.x. */
    lignes l = {.p = texte, .n = n};
    const char *s;
    size_t ns;
    for (int k = 0; k < 3 && ligne_suivante(&l, &s, &ns); k++) {
        double v;
        if (k == 0 && ns >= 40 && memcmp(s + 20, "COMPACT RINEX FORMAT", 20) == 0) return nombre(s, ns, 0, 9, &v) && v >= 1.0 && v < 2.0;
        if (etiquette(s, ns, "RINEX VERSION / TYPE")) return nombre(s, ns, 0, 9, &v) && v >= 2.0 && v < 3.0;
    }
    return false;
}

int vp_reel_lire_rinex2(const char *texte, size_t n, ge_rinex_obs *out, char *err, size_t cap)
{
    if (!texte || !out) return GC_ERR_NULL;
    memset(out, 0, sizeof *out);
    if (err && cap) err[0] = '\0';
    lecteur r = {.err = err, .cap_err = cap};
    lignes l = {.p = texte, .n = n};
    /* Les deux lignes de Hatanaka, s'il y en a. */
    if (n >= 40 && memcmp(texte + 20, "COMPACT RINEX FORMAT", 20) == 0) {
        const char *s;
        size_t ns;
        double v;
        if (!ligne_suivante(&l, &s, &ns) || !nombre(s, ns, 0, 9, &v) || v < 1.0 || v >= 2.0) return refuser(&r, "Hatanaka : version autre que 1.0");
        if (!ligne_suivante(&l, &s, &ns)) return refuser(&r, "fichier tronqué");
        r.compact = true;
    }
    int rc = entete(&r, &l, &out->header);
    voies v;
    if (rc == GC_OK) {
        preparer_voies(&r, &v);
        /* Mesuré entre stations proches (commande « phases ») et contre le RINEX 3 de la même station : seul le
         * Leica GR30 est dans ce cas parmi les récepteurs rencontrés. */
        v.l2c_quart = out->header.receiver_type.s && strncmp(out->header.receiver_type.s, "LEICA GR30", 10) == 0;
        rc = r.compact ? corps_compact(&r, &l, &v, out) : corps_clair(&r, &l, &v, out);
    }
    if (rc != GC_OK) {
        ge_rinex_obs_free(out);
        memset(out, 0, sizeof *out);
    }
    return rc;
}
