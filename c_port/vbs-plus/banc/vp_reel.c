/* Banc VBS+ : scène réelle (fichiers RINEX de stations permanentes publiques). Voir vp_reel.h. */
#define _POSIX_C_SOURCE 200809L
#include "vp_reel.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_common.h"
#include "gnss_engine/ge_crinex.h"
#include "vbs_plus/vp_gz.h"

/* ---- Fichiers ------------------------------------------------------------------------------ */

int vp_reel_lire_fichier(const char *chemin, uint8_t **out, size_t *n)
{
    if (!chemin || !out || !n) return GC_ERR_NULL;
    *out = nullptr;
    *n = 0;
    FILE *f = fopen(chemin, "rb");
    if (!f) return GC_NONE;
    size_t cap = 1 << 16, lu = 0;
    uint8_t *b = malloc(cap + 1);
    int rc = b ? GC_OK : GC_ERR_NOMEM;
    while (rc == GC_OK) {
        size_t k = fread(b + lu, 1, cap - lu, f);
        lu += k;
        if (k == 0) break;
        if (lu == cap) {
            if (cap >= VP_REEL_MAX_FICHIER) {
                rc = GC_ERR_BUF;
                break;
            }
            cap *= 2;
            uint8_t *p = realloc(b, cap + 1);
            if (!p) {
                rc = GC_ERR_NOMEM;
                break;
            }
            b = p;
        }
    }
    if (rc == GC_OK && ferror(f)) rc = GC_ERR_DOMAIN;
    fclose(f);
    if (rc == GC_OK && (vp_gz_est(b, lu) || vp_z_est(b, lu))) {
        uint8_t *d = nullptr;
        size_t nd = 0;
        rc = vp_gz_est(b, lu) ? vp_gz_lire(b, lu, VP_REEL_MAX_FICHIER, &d, &nd) : vp_z_lire(b, lu, VP_REEL_MAX_FICHIER, &d, &nd);
        free(b);
        b = d;
        lu = nd;
    }
    if (rc != GC_OK) {
        free(b);
        return rc;
    }
    b[lu] = 0;
    *out = b;
    *n = lu;
    return GC_OK;
}

static void copier_erreur(char *err, size_t cap, const char *s, size_t n)
{
    if (!err || cap == 0) return;
    if (n >= cap) n = cap - 1;
    if (s && n) memcpy(err, s, n);
    err[n] = '\0';
}

int vp_reel_lire_obs(const uint8_t *octets, size_t n, ge_rinex_obs *out, char *err, size_t cap)
{
    return vp_reel_lire_obs_borne(octets, n, VP_REEL_MAX_FICHIER, out, err, cap);
}

int vp_reel_lire_obs_borne(const uint8_t *octets, size_t n, size_t limite, ge_rinex_obs *out, char *err, size_t cap)
{
    if (!octets || !out) return GC_ERR_NULL;
    memset(out, 0, sizeof *out);
    copier_erreur(err, cap, "", 0);
    uint8_t *degz = nullptr;
    const char *texte = (const char *)octets;
    size_t nt = n;
    int rc = GC_OK;
    if (vp_gz_est(octets, n) || vp_z_est(octets, n)) {
        size_t nd = 0;
        rc = vp_gz_est(octets, n) ? vp_gz_lire(octets, n, limite, &degz, &nd) : vp_z_lire(octets, n, limite, &degz, &nd);
        if (rc != GC_OK) {
            copier_erreur(err, cap, "compression refusée", strlen("compression refusée"));
            return rc == GC_ERR_NOMEM ? rc : (rc == GC_ERR_BUF ? rc : GC_ERR_DOMAIN);
        }
        texte = (const char *)degz;
        nt = nd;
    }
    if (vp_reel_est_rinex2(texte, nt)) {
        rc = vp_reel_lire_rinex2(texte, nt, out, err, cap);
        free(degz);
        return rc;
    }
    /* Hatanaka : la première ligne porte « COMPACT RINEX FORMAT ». */
    ge_string clair = {0};
    size_t ligne = 0;
    while (ligne < nt && ligne < 100 && texte[ligne] != '\n') ligne++;
    bool compact = false;
    for (size_t i = 0; i + 13 <= ligne; i++)
        if (memcmp(texte + i, "COMPACT RINEX", 13) == 0) compact = true;
    if (compact) {
        ge_crx_error e = {0};
        rc = ge_crx_decompress_limited(texte, nt, limite, &clair, &e);
        if (rc != GC_OK) {
            char m[200];
            size_t w = ge_crx_error_format(&e, m, sizeof m);
            copier_erreur(err, cap, m, w < sizeof m ? w : sizeof m - 1);
            ge_crx_error_free(&e);
            free(degz);
            return rc == GC_ERR_NOMEM ? rc : GC_ERR_DOMAIN;
        }
        ge_crx_error_free(&e);
        texte = clair.s ? clair.s : "";
        nt = clair.len;
    }
    ge_string e2 = {0};
    rc = ge_parse_rinex_obs(texte, nt, out, &e2);
    if (rc != GC_OK) {
        copier_erreur(err, cap, e2.s, e2.len);
        memset(out, 0, sizeof *out);
        if (rc != GC_ERR_NOMEM) rc = GC_ERR_DOMAIN;
    }
    ge_string_free(&e2);
    ge_string_free(&clair);
    free(degz);
    return rc;
}

/* ---- Coordonnées publiées ----------------------------------------------------------------- */

void vp_reel_coords_liberer(vp_reel_coords *c)
{
    if (!c) return;
    free(c->c);
    memset(c, 0, sizeof *c);
}

/* Copie le mot qui suit `cle` dans la ligne (jusqu'à deux espaces de suite ou la fin). */
static void champ_apres(const char *l, size_t n, const char *cle, char *out, size_t cap)
{
    size_t nc = strlen(cle);
    for (size_t i = 0; i + nc <= n; i++) {
        if (memcmp(l + i, cle, nc) != 0) continue;
        size_t p = i + nc, w = 0;
        while (p < n && l[p] == ' ') p++;
        while (p < n && w + 1 < cap && !(l[p] == ' ' && (p + 1 >= n || l[p + 1] == ' ')) && l[p] != '\r') out[w++] = l[p++];
        out[w] = '\0';
        return;
    }
}

int vp_reel_lire_crd(const uint8_t *b, size_t n, vp_reel_coords *out)
{
    if (!b || !out) return GC_ERR_NULL;
    memset(out, 0, sizeof *out);
    size_t cap = 0, p = 0;
    while (p < n) {
        size_t fin = p;
        while (fin < n && b[fin] != '\n') fin++;
        const char *l = (const char *)b + p;
        size_t nl = fin - p;
        p = fin + 1;
        if (out->repere[0] == '\0') champ_apres(l, nl, "LOCAL GEODETIC DATUM:", out->repere, sizeof out->repere);
        if (out->epoque[0] == '\0') champ_apres(l, nl, "EPOCH:", out->epoque, sizeof out->epoque);
        /* Ligne de station : « NUM  NOM DOMES   X   Y   Z   [drapeau] » ; le DOMES peut manquer. */
        char ligne[160];
        if (nl == 0 || nl >= sizeof ligne) continue;
        memcpy(ligne, l, nl);
        ligne[nl] = '\0';
        char *mots[8];
        size_t nm = 0;
        for (char *q = ligne; *q && nm < 8;) {
            while (*q == ' ' || *q == '\t' || *q == '\r') q++;
            if (!*q) break;
            mots[nm++] = q;
            while (*q && *q != ' ' && *q != '\t' && *q != '\r') q++;
            if (*q) *q++ = '\0';
        }
        if (nm < 5) continue;
        bool num = true;
        for (const char *q = mots[0]; *q; q++)
            if (!isdigit((unsigned char)*q)) num = false;
        if (!num || strlen(mots[1]) != 4) continue;
        /* Avec DOMES : mots 3, 4, 5 ; sans : mots 2, 3, 4. Un DOMES contient une lettre. */
        size_t x0 = 2;
        const char *domes = "";
        bool lettre = false;
        for (const char *q = mots[2]; *q; q++)
            if (isalpha((unsigned char)*q)) lettre = true;
        if (lettre) {
            domes = mots[2];
            x0 = 3;
        }
        if (nm < x0 + 3) continue;
        double xyz[3];
        bool ok = true;
        for (int k = 0; k < 3; k++) {
            char *f2;
            errno = 0;
            xyz[k] = strtod(mots[x0 + (size_t)k], &f2);
            if (errno != 0 || f2 == mots[x0 + (size_t)k] || *f2 != '\0' || !isfinite(xyz[k])) ok = false;
        }
        if (!ok) continue;
        double r = sqrt(xyz[0] * xyz[0] + xyz[1] * xyz[1] + xyz[2] * xyz[2]);
        if (r < 6.0e6 || r > 6.5e6) continue; /* pas un point à la surface de la Terre */
        if (out->n == cap) {
            size_t c2 = cap ? cap * 2 : 256;
            vp_reel_coord *q = realloc(out->c, c2 * sizeof *q);
            if (!q) {
                vp_reel_coords_liberer(out);
                return GC_ERR_NOMEM;
            }
            out->c = q;
            cap = c2;
        }
        vp_reel_coord *c = &out->c[out->n++];
        memset(c, 0, sizeof *c);
        for (int k = 0; k < 4; k++) c->nom[k] = (char)toupper((unsigned char)mots[1][k]);
        snprintf(c->domes, sizeof c->domes, "%s", domes);
        memcpy(c->xyz, xyz, sizeof xyz);
    }
    if (out->n == 0) {
        vp_reel_coords_liberer(out);
        return GC_NONE;
    }
    return GC_OK;
}

const vp_reel_coord *vp_reel_coord_de(const vp_reel_coords *c, const char *nom)
{
    if (!c || !nom || strlen(nom) < 4) return nullptr;
    for (size_t i = 0; i < c->n; i++) {
        bool egal = true;
        for (int k = 0; k < 4; k++)
            if (c->c[i].nom[k] != (char)toupper((unsigned char)nom[k])) egal = false;
        if (egal) return &c->c[i];
    }
    return nullptr;
}

/* ---- Indice d'agitation de l'ionosphère ---------------------------------------------------- */

#define F_L1 1575.42e6
#define F_L2 1227.60e6
#define M_PAR_TECU (40.308e16 * (1.0 / (F_L2 * F_L2) - 1.0 / (F_L1 * F_L1)))
#define ROT_MAX 5.0 /* TECU/min : au-delà, c'est un saut de cycle, pas l'ionosphère */

static int comparer_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

/* Phase « sans géométrie » (m) d'un satellite GPS : L1 C/A moins L2 P(Y) ; faux si l'une manque ou
 * si un saut est annoncé. */
static bool sans_geometrie(const ge_sat_obs *s, double *gf, bool *saut)
{
    const ge_obs_signal *l1 = nullptr, *l2 = nullptr;
    for (size_t q = 0; q < s->n_signals; q++) {
        const ge_obs_signal *x = &s->signals[q];
        if (!x->has_phase) continue;
        if (x->sig.band == 1 && x->sig.attr == 'C') l1 = x;
        if (x->sig.band == 2 && x->sig.attr == 'W') l2 = x;
    }
    if (!l1 || !l2) return false;
    *gf = GC_C / F_L1 * l1->phase - GC_C / F_L2 * l2->phase;
    *saut = l1->slip || l2->slip;
    return true;
}

int vp_reel_indice_iono(const ge_rinex_obs *o, vp_reel_iono *out)
{
    if (!o || !out) return GC_ERR_NULL;
    memset(out, 0, sizeof *out);
    if (o->n_epochs < 20) return GC_NONE;
    out->epoques = o->n_epochs;
    /* Cadence : l'écart le plus fréquent entre époques, pris comme la médiane. */
    double *ecarts = malloc((o->n_epochs - 1) * sizeof *ecarts);
    double *roti = malloc((o->n_epochs / 4 + 1) * 40 * sizeof *roti);
    if (!ecarts || !roti) {
        free(ecarts);
        free(roti);
        return GC_ERR_NOMEM;
    }
    for (size_t k = 1; k < o->n_epochs; k++) ecarts[k - 1] = ge_epoch_diff(o->epochs[k].t, o->epochs[k - 1].t);
    qsort(ecarts, o->n_epochs - 1, sizeof *ecarts, comparer_double);
    double pas = ecarts[(o->n_epochs - 1) / 2];
    free(ecarts);
    out->pas_s = pas;
    if (!(pas > 0.0)) {
        free(roti);
        return GC_NONE;
    }
    size_t cap_roti = (o->n_epochs / 4 + 1) * 40, n_roti = 0;
    /* Par satellite GPS (numéros 1 à 40) : dernière phase, et sommes de la fenêtre de cinq minutes en cours. */
    struct {
        bool has;
        double gf, t;
        double s1, s2;
        size_t n;
        double debut;
    } sat[41];
    memset(sat, 0, sizeof sat);
    double somme_mediane = 0.0;
    size_t n_mediane = 0;
    for (size_t k = 0; k < o->n_epochs; k++) {
        const ge_epoch_obs *e = &o->epochs[k];
        double t = ge_epoch_diff(e->t, o->epochs[0].t);
        double rots[41];
        size_t nr = 0;
        for (size_t i = 0; i < e->n_sats; i++) {
            const ge_sat_obs *s = &e->sats[i];
            if (s->sat.sys != GC_GPS || s->sat.prn == 0 || s->sat.prn > 40) continue;
            double gf;
            bool saut;
            if (!sans_geometrie(s, &gf, &saut)) continue;
            typeof(sat[0]) *z = &sat[s->sat.prn];
            double dt = t - z->t;
            if (z->has && !saut && dt > 0.0 && dt < 2.5 * pas) {
                double rot = (gf - z->gf) / M_PAR_TECU / dt * 60.0;
                if (fabs(rot) < ROT_MAX) {
                    rots[nr++] = fabs(rot);
                    if (z->n == 0) z->debut = t;
                    z->s1 += rot;
                    z->s2 += rot * rot;
                    z->n++;
                } else {
                    z->n = 0;
                    z->s1 = z->s2 = 0.0;
                }
            } else {
                z->n = 0;
                z->s1 = z->s2 = 0.0;
            }
            if (z->n > 0 && t - z->debut >= 300.0 - 1.5 * pas) {
                if (z->n >= 6 && n_roti < cap_roti) {
                    double m = z->s1 / (double)z->n, v = z->s2 / (double)z->n - m * m;
                    roti[n_roti++] = sqrt(v > 0.0 ? v : 0.0);
                }
                z->n = 0;
                z->s1 = z->s2 = 0.0;
            }
            z->has = true;
            z->gf = gf;
            z->t = t;
        }
        if (nr >= 4) {
            qsort(rots, nr, sizeof *rots, comparer_double);
            somme_mediane += rots[nr / 2];
            n_mediane++;
        }
    }
    int rc = GC_NONE;
    if (n_roti >= 20 && n_mediane > 0) {
        qsort(roti, n_roti, sizeof *roti, comparer_double);
        out->fenetres = n_roti;
        out->roti_median = roti[n_roti / 2];
        out->roti_p95 = roti[(size_t)(0.95 * (double)(n_roti - 1))];
        out->roti_max = roti[n_roti - 1];
        out->rot_moyen = somme_mediane / (double)n_mediane;
        rc = GC_OK;
    }
    free(roti);
    return rc;
}

/* ---- Scène ---------------------------------------------------------------------------------- */

#include <dirent.h>

#include "gnss_engine/ge_eph.h"
#include "gnss_engine/ge_models.h"

#define MASQUE_RAD (5.0 * 3.14159265358979323846 / 180.0) /* comme le simulateur */

typedef struct {
    ge_epoch_obs *e; /* n époques sur la grille ; une époque sans mesure a n_sats == 0 */
    bool *has;       /* une mesure a été lue pour cette époque */
    char recepteur[24], antenne[24];
    ge_antenna_model modele;
    bool has_modele, sans_radome;
    double delta_hen[3], approche[3];
    bool has_approche, has_entete;
    bool ramener;         /* ramener les mesures à l'instant nominal (voir vp_reel_demande.horloges_ramenees) */
    FILE *horloges;       /* diagnostic : écart d'horloge de chaque époque */
    size_t k0;            /* rang de la première époque lue dans la scène (scène lue par tranches) */
    char nom[5];
    double horloge_max_s; /* plus grand écart d'horloge vu */
} station_lue;

static void station_liberer(station_lue *st, size_t n)
{
    if (st->e)
        for (size_t k = 0; k < n; k++) ge_epoch_obs_free(&st->e[k]);
    free(st->e);
    free(st->has);
    if (st->has_modele) ge_antenna_model_free(&st->modele);
    memset(st, 0, sizeof *st);
}

static int jour_de_l_annee(int64_t y, uint32_t m, uint32_t d)
{
    return (int)(ge_days_from_civil(y, m, d) - ge_days_from_civil(y, 1, 1)) + 1;
}

/* Cherche dans `dir` un fichier dont le nom commence par `debut` et contient `milieu`. */
static bool trouver(const char *dir, const char *debut, const char *milieu, char *out, size_t cap)
{
    DIR *d = opendir(dir);
    if (!d) return false;
    bool ok = false;
    size_t nd = strlen(debut);
    for (struct dirent *e; !ok && (e = readdir(d));)
        if (strncmp(e->d_name, debut, nd) == 0 && strstr(e->d_name, milieu) && !strstr(e->d_name, ".tmp")) {
            int w = snprintf(out, cap, "%s/%s", dir, e->d_name);
            ok = w > 0 && (size_t)w < cap;
        }
    closedir(d);
    return ok;
}

/* Range les époques d'un fichier lu sur la grille (t0, pas d'une seconde). Les époques prises sont
 * retirées du fichier. */
static void ranger(ge_rinex_obs *o, ge_epoch t0, size_t n, station_lue *st)
{
    for (size_t i = 0; i < o->n_epochs; i++) {
        double dt = ge_epoch_diff(o->epochs[i].t, t0);
        double kk = floor(dt + 0.5);
        if (kk < 0.0 || kk >= (double)n || fabs(dt - kk) > 1e-3) continue;
        size_t k = (size_t)kk;
        if (st->has[k]) continue;
        ge_epoch_obs_free(&st->e[k]);
        st->e[k] = o->epochs[i];
        memset(&o->epochs[i], 0, sizeof o->epochs[i]);
        st->has[k] = true;
    }
}

static void noter_entete(station_lue *st, const ge_rinex_obs *o, const ge_antex *atx)
{
    if (st->has_entete) return;
    st->has_entete = true;
    const ge_rinex_obs_header *h = &o->header;
    snprintf(st->recepteur, sizeof st->recepteur, "%.*s", (int)(h->receiver_type.len < 23 ? h->receiver_type.len : 23),
             h->receiver_type.s ? h->receiver_type.s : "");
    snprintf(st->antenne, sizeof st->antenne, "%.*s", (int)(h->antenna_type.len < 23 ? h->antenna_type.len : 23),
             h->antenna_type.s ? h->antenna_type.s : "");
    memcpy(st->delta_hen, h->antenna_delta_hen, sizeof st->delta_hen);
    st->has_approche = h->has_approx_xyz;
    memcpy(st->approche, h->approx_xyz, sizeof st->approche);
    if (atx && h->antenna_type.s) {
        ge_antenna_match comment = GE_ANTENNA_MATCH_EXACT;
        const ge_antenna_model *m = ge_antex_receiver_or_no_radome(atx, h->antenna_type.s, h->antenna_type.len, h->antenna_serial.s ? h->antenna_serial.s : "",
                                                                    h->antenna_serial.len, &comment);
        if (m && ge_antenna_model_clone(&st->modele, m) == GC_OK) {
            st->has_modele = true;
            st->sans_radome = comment == GE_ANTENNA_MATCH_NO_RADOME;
        }
    }
}

/* Lit les mesures d'une station sur la fenêtre. GC_OK même si des fichiers manquent (la station est
 * alors muette sur ces époques) ; GC_NONE si aucun fichier n'a été trouvé (nom dans err). */
static int lire_station(const vp_reel_demande *d, const char *nom, ge_epoch t0, size_t n, const ge_antex *atx, station_lue *st, char *err,
                        size_t cap)
{
    memset(st, 0, sizeof *st);
    st->e = calloc(n, sizeof *st->e);
    st->has = calloc(n, sizeof *st->has);
    if (!st->e || !st->has) return GC_ERR_NOMEM;
    char maj[5], min[5];
    for (int k = 0; k < 4; k++) {
        maj[k] = (char)toupper((unsigned char)nom[k]);
        min[k] = (char)tolower((unsigned char)nom[k]);
    }
    maj[4] = min[4] = '\0';
    int format = 0; /* 0 : pas encore décidé ; 3 : RINEX 3 par quarts d'heure ; 2 : RINEX 2 horaire. Jamais les deux. */
    int64_t heure_lue = -1;
    size_t lus = 0;
    int rc = GC_OK;
    /* Quarts d'heure qui couvrent la fenêtre. */
    ge_civil c0 = ge_epoch_to_gps_civil(t0);
    double dans_quart = (double)(c0.min % 15) * 60.0 + c0.s;
    for (double dq = -dans_quart; dq < (double)n && rc == GC_OK; dq += 900.0) {
        ge_epoch tq = ge_epoch_add_secs(t0, dq + 0.5);
        ge_civil c = ge_epoch_to_gps_civil(tq);
        int doy = jour_de_l_annee(c.y, c.m, c.d);
        char dir[512], chemin[800], milieu[64];
        snprintf(dir, sizeof dir, "%s/obs/%04d/%03d", d->dossier, (int)c.y, doy);
        bool trouve = false;
        if (format != 2) {
            snprintf(milieu, sizeof milieu, "_%04d%03d%02u%02u_15M_01S_MO", (int)c.y, doy, c.h, c.min - c.min % 15);
            trouve = trouver(dir, maj, milieu, chemin, sizeof chemin);
            if (trouve) format = 3;
        }
        if (!trouve && format != 3) {
            int64_t heure = ge_days_from_civil(c.y, c.m, c.d) * 24 + c.h;
            if (heure == heure_lue) continue;
            heure_lue = heure;
            snprintf(milieu, sizeof milieu, "%03d%c.%02dd", doy, (char)('a' + (int)c.h), (int)(c.y % 100));
            trouve = trouver(dir, min, milieu, chemin, sizeof chemin);
            if (trouve) format = 2;
        }
        if (!trouve) continue;
        uint8_t *b = nullptr;
        size_t nb = 0;
        ge_rinex_obs o;
        char e2[200] = "";
        int r2 = vp_reel_lire_fichier(chemin, &b, &nb);
        if (r2 == GC_OK) r2 = vp_reel_lire_obs(b, nb, &o, e2, sizeof e2);
        free(b);
        if (r2 == GC_ERR_NOMEM) rc = r2;
        if (r2 != GC_OK) {
            /* Un fichier abîmé est un trou de données, pas un échec : il est noté. */
            if (err && cap && !err[0]) snprintf(err, cap, "%.300s : %.150s", chemin, e2[0] ? e2 : "illisible");
            continue;
        }
        noter_entete(st, &o, atx);
        ranger(&o, t0, n, st);
        ge_rinex_obs_free(&o);
        lus++;
    }
    if (rc == GC_OK && lus == 0) {
        if (err && cap && !err[0]) snprintf(err, cap, "aucune mesure pour %s dans %.300s/obs", maj, d->dossier);
        rc = GC_NONE;
    }
    return rc;
}

/* Signal gardé (même nom que dans la scène simulée) : faux s'il n'est pas dans la liste. `rang` : préférence
 * quand un satellite porte deux variantes du même signal (la plus petite gagne). */
static bool signal_garde(gc_constellation sys, gc_signal sig, gc_signal *nom, int *rang)
{
    uint32_t a = sig.attr;
    if (sys == GC_GPS) {
        if (sig.band == 1 && a == 'C') return *nom = gc_signal_new(1, 'C'), *rang = 0, true;
        if (sig.band == 2 && a == 'W') return *nom = gc_signal_new(2, 'W'), *rang = 0, true;
        if (sig.band == 5 && (a == 'Q' || a == 'X')) return *nom = gc_signal_new(5, 'Q'), *rang = a == 'Q' ? 0 : 1, true;
    } else if (sys == GC_GALILEO) {
        if (sig.band == 1 && (a == 'C' || a == 'X')) return *nom = gc_signal_new(1, 'C'), *rang = a == 'C' ? 0 : 1, true;
        if ((sig.band == 5 || sig.band == 7) && (a == 'Q' || a == 'X')) return *nom = gc_signal_new(sig.band, 'Q'), *rang = a == 'Q' ? 0 : 1, true;
    } else if (sys == GC_BEIDOU) {
        /* B1I (bande 2), B3I (bande 6), B2I (bande 7) : voie I, ou I+Q des récepteurs qui l'écrivent « X ». Les
         * signaux B2b (7D, 7P, 7Z) sont un autre signal : pas gardés. */
        if ((sig.band == 2 || sig.band == 6 || sig.band == 7) && (a == 'I' || a == 'X')) return *nom = gc_signal_new(sig.band, 'I'), *rang = a == 'I' ? 0 : 1, true;
    } else if (sys == GC_GLONASS) {
        /* L1 et L2, code C/A seulement : le même signal dans toutes les stations (le code P n'est pas mêlé). */
        if ((sig.band == 1 || sig.band == 2) && a == 'C') return *nom = gc_signal_new(sig.band, 'C'), *rang = 0, true;
    }
    return false;
}

/* Rang d'une constellation dans les tableaux par constellation ; −1 : pas gardée. */
static int rang_systeme(gc_constellation sys)
{
    return sys == GC_GPS ? 0 : sys == GC_GALILEO ? 1 : sys == GC_BEIDOU ? 2 : sys == GC_GLONASS ? 3 : -1;
}

/* Rang d'une bande gardée dans les tableaux par bande (trois au plus par constellation). */
static size_t rang_bande_gardee(gc_constellation sys, uint8_t bande)
{
    if (sys == GC_BEIDOU) return bande == 2 ? 0 : (bande == 6 ? 1 : 2);
    return bande == 1 ? 0 : (bande == 2 || bande == 7 ? 1 : 2);
}

/* Troisième fréquence, que le rover à deux fréquences n'a pas : L5, E5a, B2I. */
static bool troisieme_frequence(gc_constellation sys, uint8_t bande)
{
    return sys == GC_BEIDOU ? bande == 7 : bande == 5;
}

/* ---- Horloges libres ------------------------------------------------------------------------- */

/* Distance géométrique du récepteur au satellite pour une réception à `t_rx`, et horloge du satellite à l'émission. */
static bool portee(const ge_ephemeris *eph, const double rcv[3], ge_epoch t_rx, double *rho, double *clk)
{
    double tau = 0.072;
    for (int k = 0; k < 4; k++) {
        ge_sat_state s = ge_eph_state(eph, ge_epoch_add_secs(t_rx, -tau));
        double e[3], sr[3];
        double r = ge_geometric_range(rcv, s.pos, e, sr);
        if (!isfinite(r) || r < 1.0e6) return false;
        tau = r / GC_C;
        *rho = r;
        *clk = s.clk;
    }
    return true;
}

static const ge_ephemeris *ephemeride_saine(const ge_nav_store *nav, const ge_sat_obs *so, ge_epoch t)
{
    const ge_ephemeris *eph = ge_nav_store_select(nav, so->sat, t);
    return eph && ge_eph_healthy(eph) ? eph : nullptr;
}

/* Écart d'horloge au-delà duquel on ne ramène rien : ce n'est plus une horloge libre, c'est une mesure fausse. */
#define HORLOGE_MAX_S 0.01

/* Écart d'horloge d'une époque, et, si `ramener`, mesures ramenées à l'instant nominal. Un récepteur dont l'horloge
 * avance de d secondes prend sa mesure d secondes avant l'instant qu'il annonce : la pseudo-distance et la phase
 * portent c × d de trop, et la distance au satellite est celle d'il y a d secondes. L'écart est la médiane, sur les
 * satellites GPS et Galileo, de « code − distance calculée ». Rend d (0 : moins de quatre satellites avec code et
 * éphéméride, ou écart déraisonnable). */
static double ramener_epoque(ge_epoch_obs *e, ge_epoch t, const double repere[3], const ge_nav_store *nav, bool ramener)
{
    double res[128];
    size_t n = 0;
    for (size_t i = 0; i < e->n_sats && n < 128; i++) {
        const ge_sat_obs *so = &e->sats[i];
        if (so->sat.sys != GC_GPS && so->sat.sys != GC_GALILEO) continue;
        const ge_ephemeris *eph = ephemeride_saine(nav, so, t);
        if (!eph) continue;
        const ge_obs_signal *code = nullptr;
        for (size_t q = 0; q < so->n_signals; q++)
            if (so->signals[q].has_code && isfinite(so->signals[q].code) && (!code || (so->signals[q].sig.band == 1 && code->sig.band != 1))) code = &so->signals[q];
        double rho, clk;
        if (!code || !portee(eph, repere, t, &rho, &clk)) continue;
        res[n++] = code->code - (rho - GC_C * clk);
    }
    if (n < 4) return 0.0;
    qsort(res, n, sizeof res[0], comparer_double);
    double d = (n % 2 ? res[n / 2] : 0.5 * (res[n / 2 - 1] + res[n / 2])) / GC_C;
    if (!isfinite(d) || fabs(d) > HORLOGE_MAX_S) return 0.0;
    if (!ramener) return d;
    for (size_t i = 0; i < e->n_sats; i++) {
        ge_sat_obs *so = &e->sats[i];
        const ge_ephemeris *eph = ephemeride_saine(nav, so, t);
        double avant, apres, c1, c2;
        if (!eph || !portee(eph, repere, ge_epoch_add_secs(t, -0.5), &avant, &c1) || !portee(eph, repere, ge_epoch_add_secs(t, 0.5), &apres, &c2)) continue;
        /* Vitesse radiale (m/s), dérive de l'horloge du satellite comprise. */
        double vitesse = (apres - GC_C * c2) - (avant - GC_C * c1);
        double corr = (vitesse - GC_C) * d;
        for (size_t q = 0; q < so->n_signals; q++) {
            ge_obs_signal *x = &so->signals[q];
            double lambda;
            /* Code et phase vont ensemble : sans longueur d'onde, ni l'un ni l'autre. */
            if (gc_wavelength(so->sat.sys, x->sig.band, so->has_glo_channel, so->glo_channel, &lambda) != GC_OK || !(lambda > 0.0)) continue;
            if (x->has_code) x->code += corr;
            if (x->has_phase) x->phase += corr / lambda;
        }
    }
    return d;
}

typedef struct {
    bool vu;
    int64_t k;   /* rang de la dernière époque avec phase ; négatif : dans une tranche précédente */
    uint64_t ms; /* temps de verrouillage à cette époque */
} verrou;
#define N_SYS_LUS 4
typedef verrou verrous_station[N_SYS_LUS][64][3];

/* Prépare les mesures d'une station pour le banc : signaux gardés et renommés, satellites sans éphéméride ou
 * sous le masque retirés, antenne ramenée à une antenne nulle au repère, temps de verrouillage reconstruit
 * (un RINEX n'en porte pas : il repart de zéro à chaque saut annoncé et à chaque absence du signal), et
 * azimut et élévation de chaque satellite rangés dans la « vérité » de l'époque. */
static int preparer(station_lue *st, size_t n, ge_epoch t0, const double repere[3], const ge_nav_store *nav, bool deux_frequences, bool sans_antennes,
                    unsigned masque, ge_epoch_truth *verite, verrous_station *suite)
{
    ge_geodetic geo = ge_geodetic_from_ecef(repere);
    /* Temps de verrouillage : repris de la tranche précédente si la scène est lue par tranches. */
    verrou (*v)[64][3] = suite ? *suite : calloc(N_SYS_LUS, sizeof *v);
    if (!v) return GC_ERR_NOMEM;
    int rc = GC_OK;
    for (size_t k = 0; k < n && rc == GC_OK; k++) {
        ge_epoch t = ge_epoch_add_secs(t0, (double)k);
        ge_epoch_obs *e = &st->e[k];
        e->t = t;
        verite[k].t = t;
        memcpy(verite[k].pos, repere, 3 * sizeof(double));
        if (e->n_sats == 0) continue;
        /* GLONASS : sans canal de fréquence (en-tête muet), celui des éphémérides, avant tout calcul sur la phase. */
        for (size_t i = 0; i < e->n_sats; i++) {
            ge_sat_obs *so = &e->sats[i];
            int8_t canal;
            if (so->sat.sys == GC_GLONASS && !so->has_glo_channel && ge_nav_store_glo_channel(nav, so->sat, &canal) == GC_OK) {
                so->has_glo_channel = true;
                so->glo_channel = canal;
            }
        }
        {
            double dh = ramener_epoque(e, t, repere, nav, st->ramener), h = fabs(dh);
            if (st->horloges) fprintf(st->horloges, "%s,%.0f,%.9f\n", st->nom, (double)st->k0 + ge_epoch_diff(t, t0), dh);
            if (h > st->horloge_max_s) st->horloge_max_s = h;
        }
        verite[k].sats = calloc(e->n_sats, sizeof *verite[k].sats);
        if (!verite[k].sats) {
            rc = GC_ERR_NOMEM;
            break;
        }
        size_t gardes = 0;
        for (size_t i = 0; i < e->n_sats; i++) {
            ge_sat_obs *so = &e->sats[i];
            gc_constellation sys = so->sat.sys;
            int rs = rang_systeme(sys);
            const ge_ephemeris *eph = rs >= 0 && (vp_sys_bit(sys) & masque) && so->sat.prn < 64 ? ge_nav_store_select(nav, so->sat, t) : nullptr;
            /* GLONASS sans canal de fréquence, ni en-tête ni éphémérides : pas gardé. */
            if (sys == GC_GLONASS && !so->has_glo_channel) eph = nullptr;
            double az = 0.0, el = -1.0;
            if (eph && ge_eph_healthy(eph)) {
                ge_sat_state x = ge_eph_state(eph, t);
                ge_azimuth_elevation(&geo, repere, x.pos, &az, &el);
            }
            if (!(el >= MASQUE_RAD)) {
                ge_sat_obs_free(so);
                continue;
            }
            /* Signaux gardés : au plus trois, un par bande. */
            ge_obs_signal garde[3];
            int rang_garde[3];
            size_t ng = 0;
            for (size_t q = 0; q < so->n_signals; q++) {
                gc_signal nom;
                int rang;
                if (!signal_garde(sys, so->signals[q].sig, &nom, &rang)) continue;
                if (deux_frequences && troisieme_frequence(sys, nom.band)) continue; /* comme le rover de la scène simulée : L1 + L2, E1 + E5b, B1I + B3I */
                size_t z = 0;
                while (z < ng && garde[z].sig.band != nom.band) z++;
                if (z < ng && rang_garde[z] <= rang) continue;
                if (z == ng) {
                    if (ng == 3) continue;
                    ng++;
                }
                garde[z] = so->signals[q];
                garde[z].sig = nom;
                rang_garde[z] = rang;
            }
            if (ng == 0) {
                ge_sat_obs_free(so);
                continue;
            }
            double ce = cos(el), ligne[3] = {sin(az) * ce, cos(az) * ce, sin(el)};
            /* Le repère vu depuis le point de référence de l'antenne : hauteur, est, nord. */
            double leve = ligne[2] * st->delta_hen[0] + ligne[0] * st->delta_hen[1] + ligne[1] * st->delta_hen[2];
            for (size_t z = 0; z < ng; z++) {
                ge_obs_signal *x = &garde[z];
                double corr = leve;
                if (!sans_antennes && st->has_modele) corr -= ge_antenna_receiver_correction(&st->modele, sys, x->sig.band, az, el);
                double lambda;
                if (gc_wavelength(sys, x->sig.band, so->has_glo_channel, so->glo_channel, &lambda) != GC_OK) {
                    x->has_phase = false;
                    lambda = 1.0;
                }
                if (x->has_code) x->code += corr;
                if (x->has_phase) x->phase += corr / lambda;
                size_t ib = rang_bande_gardee(sys, x->sig.band);
                verrou *w = &v[rs][so->sat.prn][ib];
                if (x->has_phase) {
                    int64_t kk = (int64_t)k;
                    if (!w->vu || kk - w->k > 1 || x->slip) w->ms = 0;
                    else w->ms += (uint64_t)(kk - w->k) * 1000u;
                    w->vu = true;
                    w->k = kk;
                    x->has_lock = true;
                    x->lock_ms = w->ms;
                } else {
                    x->has_lock = false;
                }
            }
            memcpy(so->signals, garde, ng * sizeof *garde); /* ng ≤ nombre de signaux d'origine */
            so->n_signals = ng;
            verite[k].sats[gardes] = (ge_sat_truth){.sat = so->sat, .az = az, .el = el};
            if (gardes != i) {
                e->sats[gardes] = *so;
                memset(so, 0, sizeof *so);
            }
            gardes++;
        }
        e->n_sats = gardes;
        verite[k].n_sats = gardes;
    }
    if (suite) {
        /* Pour la tranche suivante, les rangs se comptent depuis sa première époque. */
        for (size_t a = 0; a < N_SYS_LUS; a++)
            for (size_t p = 0; p < 64; p++)
                for (size_t f = 0; f < 3; f++) v[a][p][f].k -= (int64_t)n;
    } else {
        free(v);
    }
    return rc;
}

static int lire_nav(const vp_reel_demande *d, ge_epoch t0, double duree, ge_nav_store *nav, size_t *n_eph, char *err, size_t cap)
{
    ge_nav_store_unbounded(nav);
    *n_eph = 0;
    int dernier = -1;
    /* Les jours de la première à la dernière époque (une fenêtre qui s'arrête à minuit ne demande pas le jour suivant). */
    double fin = duree >= 1.0 ? duree - 1.0 : 0.0;
    for (double dt = 0.0; dt <= fin + 3600.0; dt += 3600.0) {
        ge_civil c = ge_epoch_to_gps_civil(ge_epoch_add_secs(t0, dt < fin ? dt : fin));
        int doy = jour_de_l_annee(c.y, c.m, c.d);
        if (doy == dernier) continue;
        dernier = doy;
        char dir[512], chemin[800], milieu[48];
        snprintf(dir, sizeof dir, "%s/nav", d->dossier);
        snprintf(milieu, sizeof milieu, "_%04d%03d0000_01D_MN", (int)c.y, doy);
        if (!trouver(dir, "BRD", milieu, chemin, sizeof chemin)) {
            if (err && cap) snprintf(err, cap, "éphémérides absentes : %.300s/BRD…%s", dir, milieu);
            return GC_NONE;
        }
        uint8_t *b = nullptr;
        size_t nb = 0, ajoutees = 0;
        int rc = vp_reel_lire_fichier(chemin, &b, &nb);
        ge_string e2 = {0};
        if (rc == GC_OK) rc = ge_parse_rinex_nav((const char *)b, nb, nav, &ajoutees, &e2);
        free(b);
        if (rc != GC_OK) {
            if (err && cap) snprintf(err, cap, "%.300s : %.150s", chemin, e2.s ? e2.s : "illisible");
            ge_string_free(&e2);
            return rc == GC_ERR_NOMEM ? rc : GC_ERR_DOMAIN;
        }
        ge_string_free(&e2);
        *n_eph += ajoutees;
    }
    return GC_OK;
}

/* La scène, entière (k0 = 0, len = tout, `suite` et `nav` nuls) ou une tranche [k0, k0 + len) d'une scène lue au fil
 * de l'eau : `suite` porte les temps de verrouillage de chaque station d'une tranche à l'autre, `nav` les éphémérides
 * déjà lues (la tranche n'en charge pas). */
/* Constellations de la scène : celles de la demande (GPS et Galileo par défaut), moins ce que les options
 * « GPS seul » et « Galileo seul » retirent. */
static unsigned masque_scene(const vp_reel_demande *d)
{
    unsigned m = d->systemes ? d->systemes : VP_SYS_DEFAUT;
    if (d->gps_seul) m &= ~VP_SYS_E;
    if (d->galileo_seul) m &= ~VP_SYS_G;
    return m;
}

static int creer(const vp_reel_demande *d, size_t k0, size_t len, verrous_station *suite, const ge_nav_store *nav, vp_scene *s, vp_reel_bilan *bilan,
                 char *err, size_t cap)
{
    if (!d || !s || !d->dossier) return GC_ERR_NULL;
    memset(s, 0, sizeof *s);
    if (bilan) memset(bilan, 0, sizeof *bilan);
    if (err && cap) err[0] = '\0';
    if (d->temoin && d->n_rovers < 2) return GC_ERR_ARG;
    if (d->n_rovers == 0 || d->n_rovers > VP_MAX_ROVERS || !(d->duree_s > 0.0) || !(d->chauffe_s >= 0.0) || d->scenario >= VP_N_SCENARIOS ||
        d->chauffe_s + d->duree_s > 86400.0 || d->mois < 1 || d->mois > 12 || d->jour < 1 || d->jour > 31 || d->heure < 0 || d->heure > 23 ||
        d->minute < 0 || d->minute > 59)
        return GC_ERR_ARG;
    size_t nr = VP_N_BASES + d->n_rovers;
    const char *noms[VP_N_BASES + VP_MAX_ROVERS];
    for (size_t k = 0; k < nr; k++) {
        noms[k] = k < VP_N_BASES ? d->bases[k] : d->rovers[k - VP_N_BASES];
        if (!noms[k] || strlen(noms[k]) != 4) return GC_ERR_ARG;
        /* Une station ne peut pas être deux fois dans la scène, sauf comme rover sous deux profils différents. */
        for (size_t q = 0; q < k; q++)
            if (strcmp(noms[q], noms[k]) == 0 && (q < VP_N_BASES || d->profils[q - VP_N_BASES] == d->profils[k - VP_N_BASES])) return GC_ERR_ARG;
    }
    if ((d->systemes & ~VP_SYS_TOUT) || masque_scene(d) == 0) return GC_ERR_ARG;
    for (size_t k = 0; k < d->n_rovers; k++)
        if ((d->profils[k] & ~VP_SYS_TOUT) || (d->profils[k] && !(d->profils[k] & masque_scene(d)))) return GC_ERR_ARG;
    unsigned profils[VP_N_BASES + VP_MAX_ROVERS] = {0};
    ge_epoch debut = ge_epoch_from_gps_civil(d->annee, (uint32_t)d->mois, (uint32_t)d->jour, (uint32_t)d->heure, (uint32_t)d->minute, 0.0);
    size_t total = (size_t)(d->chauffe_s + d->duree_s);
    if (len == 0) len = total;
    if (k0 >= total || len > total - k0) return GC_ERR_ARG;
    size_t n = len; /* époques en mémoire */
    ge_epoch t0 = ge_epoch_add_secs(debut, (double)k0);
    ge_civil c0 = ge_epoch_to_gps_civil(debut);
    int doy = jour_de_l_annee(c0.y, c0.m, c0.d);

    /* Coordonnées publiées : la combinaison de la semaine du jour. */
    vp_reel_coords coords = {0};
    ge_antex atx = {0};
    bool has_atx = false;
    station_lue *st = calloc(nr, sizeof *st);
    int rc = st ? GC_OK : GC_ERR_NOMEM;
    char chemin[800];
    uint8_t *b = nullptr;
    size_t nb = 0;
    if (rc == GC_OK) {
        snprintf(chemin, sizeof chemin, "%s/coord/IGS14_%04d-%03d.CRD", d->dossier, (int)c0.y, doy);
        rc = vp_reel_lire_fichier(chemin, &b, &nb);
        if (rc == GC_OK) rc = vp_reel_lire_crd(b, nb, &coords);
        free(b);
        b = nullptr;
        if (rc != GC_OK && rc != GC_ERR_NOMEM) {
            if (err && cap) snprintf(err, cap, "coordonnées absentes ou illisibles : %.400s", chemin);
            rc = GC_NONE;
        }
    }
    if (rc == GC_OK && !d->sans_antennes) {
        snprintf(chemin, sizeof chemin, "%s/antennes/igs20.atx", d->dossier);
        rc = vp_reel_lire_fichier(chemin, &b, &nb);
        if (rc == GC_OK) rc = ge_parse_antex((const char *)b, nb, &atx);
        free(b);
        b = nullptr;
        if (rc == GC_OK) has_atx = true;
        else if (rc != GC_ERR_NOMEM) {
            if (err && cap) snprintf(err, cap, "antennes absentes ou illisibles : %.400s", chemin);
            rc = GC_NONE;
        }
    }
    size_t n_eph = 0;
    if (rc == GC_OK && !nav) rc = lire_nav(d, debut, (double)total, &s->run.nav, &n_eph, err, cap);
    if (!nav) nav = &s->run.nav;
    /* Repères, puis ordre des bases : la plus proche du premier rover d'abord (c'est elle que les pannes visent). */
    double reperes[VP_N_BASES + VP_MAX_ROVERS][3];
    size_t ordre[VP_N_BASES + VP_MAX_ROVERS];
    /* Une station absente de la combinaison de la semaine peut avoir une coordonnée dans le fichier de complément
     * (coord/complement.CRD, même format) : celle d'une autre semaine, posée là à la main et dite au journal. */
    vp_reel_coords complement = {0};
    bool complement_lu = false, du_complement[VP_N_BASES + VP_MAX_ROVERS] = {false};
    for (size_t k = 0; k < nr && rc == GC_OK; k++) {
        const vp_reel_coord *c = vp_reel_coord_de(&coords, noms[k]);
        if (!c) {
            if (!complement_lu) {
                complement_lu = true;
                snprintf(chemin, sizeof chemin, "%s/coord/complement.CRD", d->dossier);
                if (vp_reel_lire_fichier(chemin, &b, &nb) == GC_OK && vp_reel_lire_crd(b, nb, &complement) != GC_OK) complement = (vp_reel_coords){0};
                free(b);
                b = nullptr;
            }
            c = vp_reel_coord_de(&complement, noms[k]);
            du_complement[k] = c != nullptr;
        }
        if (!c) {
            if (err && cap) snprintf(err, cap, "station %s sans coordonnée publiée", noms[k]);
            rc = GC_NONE;
            break;
        }
        memcpy(reperes[k], c->xyz, sizeof reperes[k]);
        ordre[k] = k;
    }
    vp_reel_coords_liberer(&complement);
    if (rc == GC_OK) {
        const double *rv = reperes[VP_N_BASES];
        for (size_t a = 0; a < VP_N_BASES; a++)
            for (size_t q = a + 1; q < VP_N_BASES; q++) {
                double da = 0.0, dq = 0.0;
                for (int z = 0; z < 3; z++) {
                    da += (reperes[ordre[a]][z] - rv[z]) * (reperes[ordre[a]][z] - rv[z]);
                    dq += (reperes[ordre[q]][z] - rv[z]) * (reperes[ordre[q]][z] - rv[z]);
                }
                if (dq < da) {
                    size_t tmp = ordre[a];
                    ordre[a] = ordre[q];
                    ordre[q] = tmp;
                }
            }
    }
    if (rc == GC_OK) {
        s->run.receivers = calloc(nr, sizeof *s->run.receivers);
        s->muet = calloc(VP_N_BASES * n, sizeof *s->muet);
        if (!s->run.receivers || !s->muet) rc = GC_ERR_NOMEM;
    }
    ge_geodetic origine = {0};
    for (size_t k = 0; k < nr && rc == GC_OK; k++) {
        size_t src = ordre[k];
        bool rover = k >= VP_N_BASES;
        rc = lire_station(d, noms[src], t0, n, has_atx ? &atx : nullptr, &st[k], err, cap);
        /* Une base sans aucun fichier sur la fenêtre est une base muette (cela arrive) ; un rover sans mesure
         * n'a pas de sens, sauf sur une tranche d'une journée lue au fil de l'eau (un quart d'heure manquant). */
        if (rc == GC_NONE && (!rover || suite)) {
            rc = GC_OK;
            if (err && cap) err[0] = '\0';
        }
        if (rc != GC_OK) break;
        for (size_t q = 0; q < sizeof d->sans_hauteur / sizeof d->sans_hauteur[0] && d->sans_hauteur[q]; q++)
            if (strcmp(d->sans_hauteur[q], noms[src]) == 0) memset(st[k].delta_hen, 0, sizeof st[k].delta_hen);
        ge_receiver_run *rr = &s->run.receivers[k];
        s->run.n_receivers = k + 1;
        ge_epoch_truth *verite = calloc(n, sizeof *verite);
        if (!verite) {
            rc = GC_ERR_NOMEM;
            break;
        }
        bool temoin = d->temoin && k + 1 == nr;
        unsigned masque = masque_scene(d);
        if (rover && d->profils[k - VP_N_BASES]) masque &= d->profils[k - VP_N_BASES];
        profils[k] = masque;
        st[k].ramener = d->horloges_ramenees;
        st[k].horloges = d->horloges;
        st[k].k0 = k0;
        snprintf(st[k].nom, sizeof st[k].nom, "%s", noms[src]);
        rc = preparer(&st[k], n, t0, reperes[src], nav, rover && !d->rover_complet && !temoin, d->sans_antennes, masque, verite, suite ? &suite[k] : nullptr);
        if (rc != GC_OK) {
            for (size_t q = 0; q < n; q++) ge_epoch_truth_free(&verite[q]);
            free(verite);
            break;
        }
        /* Les deux tableaux passent ensemble au récepteur : la libération de la scène les suppose complets. */
        rr->truth = verite;
        rr->obs = st[k].e;
        st[k].e = nullptr;
        rr->n = n;
        ge_geodetic geo = ge_geodetic_from_ecef(reperes[src]);
        if (k == 0) origine = geo;
        char maj[5];
        for (int z = 0; z < 4; z++) maj[z] = (char)toupper((unsigned char)noms[src][z]);
        maj[4] = '\0';
        rc = rover ? ge_net_receiver_rover(maj, 4, geo, (ge_motion){.kind = GE_MOTION_STATIC}, &s->recepteurs[k]) : ge_net_receiver_base(maj, 4, geo, &s->recepteurs[k]);
        if (rc != GC_OK) break;
        s->n_recepteurs = k + 1;
        rc = rover ? ge_net_receiver_rover(maj, 4, geo, (ge_motion){.kind = GE_MOTION_STATIC}, &rr->receiver) : ge_net_receiver_base(maj, 4, geo, &rr->receiver);
        if (rc != GC_OK) break;
        double dxyz[3], enu[3];
        for (int z = 0; z < 3; z++) dxyz[z] = reperes[src][z] - reperes[ordre[0]][z];
        ge_geodetic_to_enu(&origine, dxyz, enu);
        s->plan_km[k][0] = enu[0] / 1000.0;
        s->plan_km[k][1] = enu[1] / 1000.0;
        size_t manquantes = 0;
        for (size_t q = 0; q < n; q++)
            if (rr->obs[q].n_sats == 0) {
                manquantes++;
                if (!rover) s->muet[k * n + q] = true;
            }
        if (bilan) {
            typeof(bilan->st[0]) *bs = &bilan->st[k];
            memcpy(bs->nom, maj, 5);
            memcpy(bs->recepteur, st[k].recepteur, sizeof bs->recepteur);
            memcpy(bs->antenne, st[k].antenne, sizeof bs->antenne);
            bs->coordonnee_de_complement = du_complement[src];
            bs->antenne_trouvee = st[k].has_modele;
            bs->sans_radome = st[k].sans_radome;
            bs->hauteur_antenne_m = st[k].delta_hen[0];
            bs->epoques = n - manquantes;
            bs->manquantes = manquantes;
            if (st[k].has_approche) {
                double e2 = 0.0;
                for (int z = 0; z < 3; z++) e2 += (st[k].approche[z] - reperes[src][z]) * (st[k].approche[z] - reperes[src][z]);
                bs->ecart_entete_m = sqrt(e2);
            }
            bs->horloge_max_s = st[k].horloge_max_s;
            bilan->n_st = k + 1;
        }
    }
    if (rc == GC_OK) {
        if (d->pannes) s->reglages = *d->pannes;
        s->reglages.scenario = d->scenario;
        s->reglages.chauffe_s = d->chauffe_s;
        s->reglages.duree_s = d->duree_s;
        s->reglages.n_rovers = d->n_rovers;
        s->reglages.temoin = d->temoin;
        s->reglages.sondes = false;
        s->reglages.verite_reseau = false;
        s->reglages.systemes = masque_scene(d);
        s->reglages.n_profils = 0;
        for (size_t k = 0; k < VP_MAX_ROVERS; k++) s->reglages.profils[k] = k < d->n_rovers ? profils[VP_N_BASES + k] : masque_scene(d);
        if (s->reglages.graine == 0) s->reglages.graine = 1;
        s->n = total;
        s->k0 = k0;
        s->n_stock = n;
        s->chauffe = (size_t)d->chauffe_s;
        if (s->chauffe >= s->n) rc = GC_ERR_ARG;
        /* Pannes libres : la base est donnée par son nom (l'ordre des bases dépend du premier rover). */
        for (size_t q = 0; q < s->reglages.n_pannes && q < VP_MAX_PANNES && rc == GC_OK; q++) {
            if (!d->pannes_noms[q]) continue;
            size_t rang = VP_N_BASES;
            for (size_t k = 0; k < VP_N_BASES; k++)
                if (strcmp(noms[ordre[k]], d->pannes_noms[q]) == 0) rang = k;
            if (rang == VP_N_BASES) {
                if (err && cap) snprintf(err, cap, "panne sur %.8s, qui n'est pas une base de la scène", d->pannes_noms[q]);
                rc = GC_ERR_ARG;
            }
            s->reglages.pannes[q].base = rang;
        }
    }
    if (rc == GC_OK) vp_scene_deranger(s);
    if (bilan && rc == GC_OK) {
        snprintf(bilan->repere, sizeof bilan->repere, "%s", coords.repere);
        snprintf(bilan->epoque, sizeof bilan->epoque, "%s", coords.epoque);
        bilan->ephemerides = n_eph;
    }
    if (st)
        for (size_t k = 0; k < nr; k++) station_liberer(&st[k], n);
    free(st);
    vp_reel_coords_liberer(&coords);
    if (has_atx) ge_antex_free(&atx);
    if (rc != GC_OK) vp_scene_liberer(s);
    return rc;
}

size_t vp_reel_rang(const vp_scene *s, const char *nom)
{
    if (!s || !nom || strlen(nom) != 4) return SIZE_MAX;
    for (size_t k = 0; k < s->n_recepteurs; k++) {
        if (s->recepteurs[k].name.len != 4) continue;
        bool meme = true;
        for (int z = 0; z < 4; z++)
            if (toupper((unsigned char)s->recepteurs[k].name.s[z]) != toupper((unsigned char)nom[z])) meme = false;
        if (meme) return k;
    }
    return SIZE_MAX;
}

int vp_reel_creer(const vp_reel_demande *d, vp_scene *s, vp_reel_bilan *bilan, char *err, size_t cap)
{
    return creer(d, 0, 0, nullptr, nullptr, s, bilan, err, cap);
}

/* ---- Scène lue au fil de l'eau ------------------------------------------------------------- */

struct vp_reel_flux {
    vp_reel_demande d;
    size_t tranche, total;
    verrous_station *suite; /* une par station de la scène */
};

/* Ce qu'une scène lue par tranches ne sait pas poser (il y faut la scène entière en mémoire) : nom du dérangement
 * demandé, ou nullptr si la demande ne contient rien de tel. */
static const char *impossible_par_tranches(const vp_reel_demande *d)
{
    if (d->scenario > VP_SC_GRADIENT && d->scenario < VP_N_SCENARIOS) return VP_SCENARIOS[d->scenario];
    if (!d->pannes) return nullptr;
    if (d->pannes->sauts_cycles_s > 0.0) return "sauts de cycle semés";
    if (d->pannes->has_silence) return "silence d'une base (--silence)";
    if (d->pannes->sans_centre) return "réseau sans sa base centrale";
    if (d->pannes->voisine_faible >= 1) return "voisine faible";
    return nullptr;
}

int vp_reel_flux_ouvrir(const vp_reel_demande *d, size_t tranche_s, vp_scene *s, vp_reel_bilan *bilan, vp_reel_flux **out, char *err, size_t cap)
{
    if (!d || !s || !out) return GC_ERR_NULL;
    *out = nullptr;
    if (tranche_s == 0 || d->n_rovers > VP_MAX_ROVERS || !(d->chauffe_s >= 0.0) || !(d->duree_s > 0.0)) return GC_ERR_ARG;
    /* Un dérangement qui ne serait pas posé donnerait un jeu « sans panne » rangé sous le nom d'une panne : refus.
     * Si la tranche couvre toute la scène, elle est lue d'un bloc et tout se pose comme d'habitude. */
    const char *impossible = (double)tranche_s < d->chauffe_s + d->duree_s ? impossible_par_tranches(d) : nullptr;
    if (impossible) {
        if (err && cap)
            snprintf(err, cap,
                     "« %s » ne peut pas être posé sur une scène lue par tranches (--tranches) : poser la panne par "
                     "--panne genre:BASE:début:durée:e:n:u, ou lire la scène d'un bloc",
                     impossible);
        return GC_ERR_ARG;
    }
    vp_reel_flux *f = calloc(1, sizeof *f);
    if (!f) return GC_ERR_NOMEM;
    f->d = *d;
    f->tranche = tranche_s;
    f->total = (size_t)(d->chauffe_s + d->duree_s);
    f->suite = calloc(VP_N_BASES + VP_MAX_ROVERS, sizeof *f->suite);
    int rc = f->suite ? creer(d, 0, f->tranche < f->total ? f->tranche : f->total, f->suite, nullptr, s, bilan, err, cap) : GC_ERR_NOMEM;
    if (rc != GC_OK) {
        vp_reel_flux_fermer(f);
        return rc;
    }
    *out = f;
    return GC_OK;
}

int vp_reel_flux_avancer(vp_reel_flux *f, vp_scene *s, size_t k, char *err, size_t cap)
{
    if (!f || !s) return GC_ERR_NULL;
    if (k >= f->total) return GC_ERR_ARG;
    if (k >= s->k0 && k - s->k0 < s->n_stock) return GC_OK;
    /* Les temps de verrouillage se suivent d'une tranche à la suivante : on n'avance que d'une tranche. */
    if (k != s->k0 + s->n_stock) return GC_ERR_ARG;
    size_t len = f->total - k < f->tranche ? f->total - k : f->tranche;
    vp_scene t;
    int rc = creer(&f->d, k, len, f->suite, &s->run.nav, &t, nullptr, err, cap);
    if (rc != GC_OK) return rc;
    /* Les mesures de la nouvelle tranche prennent la place des anciennes ; le reste de la scène (éphémérides,
     * récepteurs, réglages) ne change pas. */
    for (size_t q = 0; q < s->run.n_receivers && q < t.run.n_receivers; q++) {
        ge_receiver_run *a = &s->run.receivers[q], *b = &t.run.receivers[q];
        ge_epoch_obs *obs = a->obs;
        ge_epoch_truth *verite = a->truth;
        size_t n = a->n;
        a->obs = b->obs;
        a->truth = b->truth;
        a->n = b->n;
        b->obs = obs;
        b->truth = verite;
        b->n = n;
    }
    bool *muet = s->muet;
    s->muet = t.muet;
    t.muet = muet;
    s->k0 = t.k0;
    s->n_stock = t.n_stock;
    vp_scene_liberer(&t);
    return GC_OK;
}

void vp_reel_flux_fermer(vp_reel_flux *f)
{
    if (!f) return;
    free(f->suite);
    free(f);
}

/* ---- Contrôle des phases entre deux stations ------------------------------------------------ */

bool vp_reel_reste_phase(const ge_nav_store *nav, const double pos[3], ge_epoch t, const ge_sat_obs *so, const ge_obs_signal *x, double *reste_m, double *el)
{
    if (!nav || !pos || !so || !x || !reste_m) return false;
    const ge_obs_signal *code = nullptr;
    for (size_t q = 0; q < so->n_signals && !code; q++)
        if (so->signals[q].has_code) code = &so->signals[q];
    const ge_ephemeris *eph = ge_nav_store_select(nav, so->sat, t);
    double lambda;
    if (!code || !eph || !x->has_phase || gc_wavelength(so->sat.sys, x->sig.band, false, 0, &lambda) != GC_OK) return false;
    /* Instant d'émission : la pseudo-distance porte l'horloge du récepteur, celle du satellite s'en retire. */
    double tau = code->code / GC_C;
    if (!isfinite(tau) || fabs(tau) > 10.0) return false; /* mesure abîmée : pas d'orbite à des années de l'éphéméride */
    ge_epoch te = ge_epoch_add_secs(t, -tau);
    double dts = ge_eph_clock(eph, te);
    if (!isfinite(dts) || fabs(dts) > 10.0) return false;
    te = ge_epoch_add_secs(te, -dts);
    ge_sat_state st = ge_eph_state(eph, te);
    double tourne[3], rho = ge_geometric_range(pos, st.pos, nullptr, tourne);
    ge_geodetic geo = ge_geodetic_from_ecef(pos);
    double az, e, zhd, zwd, mh, mw;
    ge_azimuth_elevation(&geo, pos, tourne, &az, &e);
    if (!(e > 0.0)) return false;
    ge_saastamoinen_zenith(&geo, 0.5, &zhd, &zwd);
    ge_niell_mapping(&geo, e, ge_day_of_year(t), &mh, &mw);
    *reste_m = lambda * x->phase - rho - (zhd * mh + zwd * mw);
    if (el) *el = e;
    return true;
}

void vp_reel_station_liberer(vp_reel_station_seule *s)
{
    if (!s) return;
    for (size_t k = 0; k < s->n; k++) {
        if (s->obs) ge_epoch_obs_free(&s->obs[k]);
        if (s->verite) ge_epoch_truth_free(&s->verite[k]);
    }
    free(s->obs);
    free(s->verite);
    ge_nav_store_free(&s->nav);
    memset(s, 0, sizeof *s);
}

int vp_reel_station(const vp_reel_demande *d, void **suite, vp_reel_station_seule *out, char *err, size_t cap)
{
    if (!d || !out || !d->dossier) return GC_ERR_NULL;
    if (suite && !*suite) {
        *suite = calloc(1, sizeof(verrous_station));
        if (!*suite) return GC_ERR_NOMEM;
    }
    if (err && cap) err[0] = '\0';
    memset(out, 0, sizeof *out);
    ge_nav_store_unbounded(&out->nav);
    if (d->n_rovers < 1 || !d->rovers[0] || strlen(d->rovers[0]) != 4 || !(d->duree_s >= 1.0) || d->duree_s > 86400.0) return GC_ERR_ARG;
    ge_epoch t0 = ge_epoch_from_gps_civil(d->annee, (uint32_t)d->mois, (uint32_t)d->jour, (uint32_t)d->heure, (uint32_t)d->minute, 0.0);
    size_t n = (size_t)d->duree_s, n_eph = 0;
    ge_civil c0 = ge_epoch_to_gps_civil(t0);
    int doy = jour_de_l_annee(c0.y, c0.m, c0.d);
    vp_reel_coords coords = {0};
    ge_antex atx = {0};
    bool has_atx = false;
    station_lue st = {0};
    char chemin[800];
    uint8_t *b = nullptr;
    size_t nb = 0;
    snprintf(chemin, sizeof chemin, "%s/coord/IGS14_%04d-%03d.CRD", d->dossier, (int)c0.y, doy);
    int rc = vp_reel_lire_fichier(chemin, &b, &nb);
    if (rc == GC_OK) rc = vp_reel_lire_crd(b, nb, &coords);
    free(b);
    b = nullptr;
    if (rc != GC_OK && rc != GC_ERR_NOMEM) {
        if (err && cap) snprintf(err, cap, "coordonnées absentes ou illisibles : %.400s", chemin);
        rc = GC_NONE;
    }
    const vp_reel_coord *c = rc == GC_OK ? vp_reel_coord_de(&coords, d->rovers[0]) : nullptr;
    if (rc == GC_OK && !c) {
        if (err && cap) snprintf(err, cap, "station %.8s sans coordonnée publiée", d->rovers[0]);
        rc = GC_NONE;
    }
    if (rc == GC_OK) memcpy(out->pos, c->xyz, sizeof out->pos);
    if (rc == GC_OK && !d->sans_antennes) {
        snprintf(chemin, sizeof chemin, "%s/antennes/igs20.atx", d->dossier);
        rc = vp_reel_lire_fichier(chemin, &b, &nb);
        if (rc == GC_OK) rc = ge_parse_antex((const char *)b, nb, &atx);
        free(b);
        has_atx = rc == GC_OK;
        if (rc != GC_OK && rc != GC_ERR_NOMEM) {
            if (err && cap) snprintf(err, cap, "antennes absentes ou illisibles : %.400s", chemin);
            rc = GC_NONE;
        }
    }
    if (rc == GC_OK) {
        ge_nav_store_free(&out->nav);
        rc = lire_nav(d, t0, (double)n, &out->nav, &n_eph, err, cap);
    }
    if (rc == GC_OK) rc = lire_station(d, d->rovers[0], t0, n, has_atx ? &atx : nullptr, &st, err, cap);
    if (rc == GC_OK) {
        out->verite = calloc(n, sizeof *out->verite);
        if (!out->verite) rc = GC_ERR_NOMEM;
        else {
            out->n = n;
            st.ramener = d->horloges_ramenees;
            rc = preparer(&st, n, t0, out->pos, &out->nav, false, d->sans_antennes, masque_scene(d), out->verite, suite ? (verrous_station *)*suite : nullptr);
        }
    }
    if (rc == GC_OK) {
        out->obs = st.e;
        st.e = nullptr;
        snprintf(out->recepteur, sizeof out->recepteur, "%s", st.recepteur);
        snprintf(out->antenne, sizeof out->antenne, "%s", st.antenne);
        for (size_t k = 0; k < n; k++)
            if (out->obs[k].n_sats) out->epoques++;
    }
    station_liberer(&st, n);
    vp_reel_coords_liberer(&coords);
    if (has_atx) ge_antex_free(&atx);
    if (rc != GC_OK) {
        out->n = out->verite ? n : 0;
        vp_reel_station_liberer(out);
    }
    return rc;
}

int vp_reel_phases(const vp_reel_demande *d, FILE *out, char *err, size_t cap)
{
    if (!d || !out || !d->dossier) return GC_ERR_NULL;
    if (err && cap) err[0] = '\0';
    if (d->n_rovers != 2 || !d->rovers[0] || !d->rovers[1] || strlen(d->rovers[0]) != 4 || strlen(d->rovers[1]) != 4 || !(d->duree_s > 0.0) ||
        d->duree_s > 86400.0)
        return GC_ERR_ARG;
    ge_epoch t0 = ge_epoch_from_gps_civil(d->annee, (uint32_t)d->mois, (uint32_t)d->jour, (uint32_t)d->heure, (uint32_t)d->minute, 0.0);
    size_t n = (size_t)d->duree_s;
    ge_civil c0 = ge_epoch_to_gps_civil(t0);
    int doy = jour_de_l_annee(c0.y, c0.m, c0.d);
    vp_reel_coords coords = {0};
    ge_antex atx = {0};
    bool has_atx = false;
    ge_nav_store nav;
    ge_nav_store_unbounded(&nav);
    station_lue st[2] = {0};
    ge_epoch_truth *verite[2] = {nullptr, nullptr};
    double reperes[2][3];
    char chemin[800];
    uint8_t *b = nullptr;
    size_t nb = 0, n_eph = 0;
    snprintf(chemin, sizeof chemin, "%s/coord/IGS14_%04d-%03d.CRD", d->dossier, (int)c0.y, doy);
    int rc = vp_reel_lire_fichier(chemin, &b, &nb);
    if (rc == GC_OK) rc = vp_reel_lire_crd(b, nb, &coords);
    free(b);
    b = nullptr;
    if (rc == GC_OK && !d->sans_antennes) {
        snprintf(chemin, sizeof chemin, "%s/antennes/igs20.atx", d->dossier);
        rc = vp_reel_lire_fichier(chemin, &b, &nb);
        if (rc == GC_OK) rc = ge_parse_antex((const char *)b, nb, &atx);
        free(b);
        has_atx = rc == GC_OK;
    }
    if (rc == GC_OK) {
        ge_nav_store_free(&nav);
        rc = lire_nav(d, t0, (double)n, &nav, &n_eph, err, cap);
    }
    for (int k = 0; k < 2 && rc == GC_OK; k++) {
        const vp_reel_coord *c = vp_reel_coord_de(&coords, d->rovers[k]);
        if (!c) {
            rc = GC_NONE;
            break;
        }
        memcpy(reperes[k], c->xyz, sizeof reperes[k]);
        rc = lire_station(d, d->rovers[k], t0, n, has_atx ? &atx : nullptr, &st[k], err, cap);
        if (rc != GC_OK) break;
        verite[k] = calloc(n, sizeof *verite[k]);
        if (!verite[k]) rc = GC_ERR_NOMEM;
        else rc = preparer(&st[k], n, t0, reperes[k], &nav, false, d->sans_antennes, masque_scene(d) | VP_SYS_C, verite[k], nullptr); /* BeiDou toujours contrôlé ; GLONASS n'est pas entier */
    }
    if (rc == GC_OK) {
        double dx = 0.0;
        for (int z = 0; z < 3; z++) dx += (reperes[0][z] - reperes[1][z]) * (reperes[0][z] - reperes[1][z]);
        fprintf(out, "%s (%s) et %s (%s), à %.1f km, %zu s\n", d->rovers[0], st[0].recepteur, d->rovers[1], st[1].recepteur, sqrt(dx) / 1000.0, n);
        static const struct {
            gc_constellation sys;
            uint8_t bande;
        } voies[9] = {{GC_GPS, 1}, {GC_GPS, 2}, {GC_GPS, 5}, {GC_GALILEO, 1}, {GC_GALILEO, 5}, {GC_GALILEO, 7}, {GC_BEIDOU, 2}, {GC_BEIDOU, 6}, {GC_BEIDOU, 7}};
        double (*sd)[64] = calloc(n, sizeof *sd); /* différence entre stations, en cycles ; NaN : absente */
        if (!sd) rc = GC_ERR_NOMEM;
        for (size_t v = 0; v < 9 && rc == GC_OK; v++) {
            size_t compte[64] = {0};
            for (size_t k = 0; k < n; k++) {
                for (int p = 0; p < 64; p++) sd[k][p] = NAN;
                const ge_epoch_obs *ea = &st[0].e[k], *eb = &st[1].e[k];
                ge_epoch t = ge_epoch_add_secs(t0, (double)k);
                for (size_t i = 0; i < ea->n_sats; i++) {
                    const ge_sat_obs *sa = &ea->sats[i];
                    if (sa->sat.sys != voies[v].sys || sa->sat.prn >= 64) continue;
                    const ge_sat_obs *sb = ge_epoch_obs_sat(eb, sa->sat);
                    if (!sb) continue;
                    const ge_obs_signal *xa = nullptr, *xb = nullptr;
                    for (size_t q = 0; q < sa->n_signals; q++)
                        if (sa->signals[q].sig.band == voies[v].bande) xa = &sa->signals[q];
                    for (size_t q = 0; q < sb->n_signals; q++)
                        if (sb->signals[q].sig.band == voies[v].bande) xb = &sb->signals[q];
                    double ela = verite[0][k].sats[i].el, elb = -1.0, ra, rb, lambda;
                    for (size_t q = 0; q < verite[1][k].n_sats; q++)
                        if (gc_sat_cmp(verite[1][k].sats[q].sat, sa->sat) == 0) elb = verite[1][k].sats[q].el;
                    if (!xa || !xb || ela < 20.0 * 3.14159265358979323846 / 180.0 || elb < 0.0) continue;
                    if (gc_wavelength(sa->sat.sys, voies[v].bande, false, 0, &lambda) != GC_OK) continue;
                    if (!vp_reel_reste_phase(&nav, reperes[0], t, sa, xa, &ra, nullptr) || !vp_reel_reste_phase(&nav, reperes[1], t, sb, xb, &rb, nullptr)) continue;
                    sd[k][sa->sat.prn] = (ra - rb) / lambda;
                    compte[sa->sat.prn]++;
                }
            }
            int ref = -1;
            for (int p = 0; p < 64; p++)
                if (compte[p] > 0 && (ref < 0 || compte[p] > compte[ref])) ref = p;
            if (ref < 0) continue;
            fprintf(out, "%c bande %u, référence %c%02d :", gc_sys_letter(voies[v].sys), (unsigned)voies[v].bande, gc_sys_letter(voies[v].sys), ref);
            for (int p = 0; p < 64; p++) {
                if (p == ref || compte[p] == 0) continue;
                double sc = 0.0, ss = 0.0;
                size_t m = 0;
                for (size_t k = 0; k < n; k++) {
                    if (isnan(sd[k][p]) || isnan(sd[k][ref])) continue;
                    double a = 2.0 * 3.14159265358979323846 * (sd[k][p] - sd[k][ref]);
                    sc += cos(a);
                    ss += sin(a);
                    m++;
                }
                if (m < 60) continue;
                fprintf(out, "  %02d %+.2f (%.2f, %zu)", p, atan2(ss, sc) / (2.0 * 3.14159265358979323846), sqrt(sc * sc + ss * ss) / (double)m, m);
            }
            fprintf(out, "\n");
        }
        free(sd);
    }
    for (int k = 0; k < 2; k++) {
        if (verite[k]) {
            for (size_t q = 0; q < n; q++) ge_epoch_truth_free(&verite[k][q]);
            free(verite[k]);
        }
        station_liberer(&st[k], n);
    }
    ge_nav_store_free(&nav);
    vp_reel_coords_liberer(&coords);
    if (has_atx) ge_antex_free(&atx);
    return rc;
}

/* ---- Export d'une scène en fichiers --------------------------------------------------------- */

#include <sys/stat.h>

/* Crée le dossier et ses parents. */
static bool creer_dossier(const char *chemin)
{
    char c[800];
    size_t n = strlen(chemin);
    if (n == 0 || n >= sizeof c) return false;
    memcpy(c, chemin, n + 1);
    for (size_t i = 1; i <= n; i++)
        if (c[i] == '/' || c[i] == '\0') {
            char garde = c[i];
            c[i] = '\0';
            if (mkdir(c, 0755) != 0 && errno != EEXIST) return false;
            c[i] = garde;
        }
    return true;
}

static bool ecrire_fichier(const char *chemin, const char *p, size_t n)
{
    FILE *f = fopen(chemin, "wb");
    if (!f) return false;
    bool ok = fwrite(p, 1, n, f) == n;
    return fclose(f) == 0 && ok;
}

#define ANTENNE_NULLE "SIMNULL         NONE"

int vp_reel_exporter(const vp_scene *s, const char *dossier, char *err, size_t cap)
{
    if (!s || !dossier) return GC_ERR_NULL;
    if (err && cap) err[0] = '\0';
    if (s->n == 0 || s->run.n_receivers == 0 || strlen(dossier) > 300) return GC_ERR_ARG;
    if (s->k0 != 0 || s->n_stock != s->n) {
        /* Les tableaux ne tiennent qu'une tranche : les lire jusqu'à s->n sortirait de la mémoire. */
        if (err && cap) snprintf(err, cap, "scène lue par tranches : elle ne s'écrit en fichiers qu'entière");
        return GC_ERR_ARG;
    }
    for (size_t r = 0; r < s->run.n_receivers; r++)
        if (r >= s->n_recepteurs || s->recepteurs[r].name.len != 4) return GC_ERR_ARG;
    char chemin[800], dir[600];
    int rc = GC_OK;
#define REFUS()                                                           \
    do {                                                                  \
        if (err && cap) snprintf(err, cap, "écriture impossible : %.500s", chemin); \
        rc = GC_ERR_DOMAIN;                                               \
    } while (0)
    /* Antenne nulle : décalage et variation du centre de phase à zéro, pour les six fréquences de la scène. */
    {
        static const char *const freq[6] = {"G01", "G02", "G05", "E01", "E05", "E07"};
        char texte[4096];
        size_t w = 0;
        w += (size_t)snprintf(texte + w, sizeof texte - w, "%-60s%s\n%-60s%s\n%-60s%s\n%-60s%s\n%-60s%s\n%-60s%s\n%-60s%s\n%-60s%s\n%-60s%s\n",
                              "     1.4            M", "ANTEX VERSION / SYST", "A", "PCV TYPE / REFANT", "", "END OF HEADER", "", "START OF ANTENNA", ANTENNE_NULLE,
                              "TYPE / SERIAL NO", "ESSAI               VBS+                     0    22-NOV-26", "METH / BY / # / DATE", "     0.0", "DAZI",
                              "     0.0  90.0   5.0", "ZEN1 / ZEN2 / DZEN", "     6", "# OF FREQUENCIES");
        for (int q = 0; q < 6 && w < sizeof texte; q++) {
            char debut[16];
            snprintf(debut, sizeof debut, "   %s", freq[q]);
            w += (size_t)snprintf(texte + w, sizeof texte - w, "%-60s%s\n%-60s%s\n   NOAZI", debut, "START OF FREQUENCY", "      0.00      0.00      0.00",
                                  "NORTH / EAST / UP");
            for (int z = 0; z < 19 && w < sizeof texte; z++) w += (size_t)snprintf(texte + w, sizeof texte - w, "%8.2f", 0.0);
            if (w < sizeof texte) w += (size_t)snprintf(texte + w, sizeof texte - w, "\n%-60s%s\n", debut, "END OF FREQUENCY");
        }
        if (w < sizeof texte) w += (size_t)snprintf(texte + w, sizeof texte - w, "%-60s%s\n", "", "END OF ANTENNA");
        snprintf(dir, sizeof dir, "%s/antennes", dossier);
        snprintf(chemin, sizeof chemin, "%s/igs20.atx", dir);
        if (w >= sizeof texte || !creer_dossier(dir) || !ecrire_fichier(chemin, texte, w)) REFUS();
    }
    /* Jours touchés par la scène : coordonnées et éphémérides de chacun. */
    ge_epoch t0 = s->run.receivers[0].truth[0].t, t1 = s->run.receivers[0].truth[s->n - 1].t;
    ge_string nav = {0};
    if (rc == GC_OK && ge_write_rinex_nav_dated(&s->run.nav, GE_RINEX_V304, 0.0, &nav) != GC_OK) rc = GC_ERR_NOMEM;
    int dernier = -1;
    for (double dt = 0.0; rc == GC_OK; dt += 3600.0) {
        ge_epoch t = ge_epoch_add_secs(t0, dt);
        if (ge_epoch_diff(t, t1) > 0.0) t = t1;
        ge_civil c = ge_epoch_to_gps_civil(t);
        int doy = jour_de_l_annee(c.y, c.m, c.d);
        if (doy != dernier) {
            dernier = doy;
            snprintf(dir, sizeof dir, "%s/nav", dossier);
            snprintf(chemin, sizeof chemin, "%s/BRDC00SIM_R_%04d%03d0000_01D_MN.rnx", dir, (int)c.y, doy);
            if (!creer_dossier(dir) || !ecrire_fichier(chemin, nav.s ? nav.s : "", nav.len)) REFUS();
            snprintf(dir, sizeof dir, "%s/coord", dossier);
            snprintf(chemin, sizeof chemin, "%s/IGS14_%04d-%03d.CRD", dir, (int)c.y, doy);
            FILE *f = rc == GC_OK && creer_dossier(dir) ? fopen(chemin, "w") : nullptr;
            if (!f) {
                if (rc == GC_OK) REFUS();
            } else {
                fprintf(f, "Scène du banc VBS+ écrite en fichiers\n--------------------------------------------------------------------------------\n"
                           "LOCAL GEODETIC DATUM: SCENE             EPOCH: %04d-%02u-%02u 12:00:00\n\nNUM  STATION NAME           X (M)          Y (M)          Z (M)     FLAG\n\n",
                        (int)c.y, c.m, c.d);
                for (size_t r = 0; r < s->run.n_receivers; r++) {
                    double xyz[3];
                    ge_geodetic_to_ecef(s->recepteurs[r].marker, xyz);
                    fprintf(f, "%3zu  %.4s 00000S%03zu  %15.5f %14.5f %14.5f    A\n", r + 1, s->recepteurs[r].name.s, r, xyz[0], xyz[1], xyz[2]);
                }
                if (fclose(f) != 0) REFUS();
            }
        }
        if (ge_epoch_diff(t, t1) >= 0.0) break;
    }
    ge_string_free(&nav);
    /* Mesures : un fichier par récepteur et par quart d'heure. Une base muette à une époque n'y écrit rien. */
    for (size_t r = 0; r < s->run.n_receivers && rc == GC_OK; r++) {
        ge_rinex_obs_header h = {0};
        h.version = 3.04;
        double xyz[3];
        ge_geodetic_to_ecef(s->recepteurs[r].marker, xyz);
        h.has_approx_xyz = true;
        memcpy(h.approx_xyz, xyz, sizeof xyz);
        h.has_interval = true;
        h.interval = 1.0;
        static const char *const tg[9] = {"C1C", "L1C", "S1C", "C2W", "L2W", "S2W", "C5Q", "L5Q", "S5Q"};
        static const char *const te[9] = {"C1C", "L1C", "S1C", "C5Q", "L5Q", "S5Q", "C7Q", "L7Q", "S7Q"};
        int r2 = ge_rinex_obs_header_add_sys(&h, GC_GPS);
        if (r2 == GC_OK) r2 = ge_rinex_obs_header_add_sys(&h, GC_GALILEO);
        for (int q = 0; q < 9 && r2 == GC_OK; q++) {
            r2 = ge_rinex_obs_header_add_type(&h, GC_GPS, tg[q], 3);
            if (r2 == GC_OK) r2 = ge_rinex_obs_header_add_type(&h, GC_GALILEO, te[q], 3);
        }
        /* BeiDou et GLONASS : seulement si la scène en porte (les fichiers d'une scène GPS + Galileo ne changent pas). */
        if (s->reglages.systemes & VP_SYS_C) {
            static const char *const tc[9] = {"C2I", "L2I", "S2I", "C6I", "L6I", "S6I", "C7I", "L7I", "S7I"};
            if (r2 == GC_OK) r2 = ge_rinex_obs_header_add_sys(&h, GC_BEIDOU);
            for (int q = 0; q < 9 && r2 == GC_OK; q++) r2 = ge_rinex_obs_header_add_type(&h, GC_BEIDOU, tc[q], 3);
        }
        if (s->reglages.systemes & VP_SYS_R) {
            static const char *const tr[6] = {"C1C", "L1C", "S1C", "C2C", "L2C", "S2C"};
            if (r2 == GC_OK) r2 = ge_rinex_obs_header_add_sys(&h, GC_GLONASS);
            for (int q = 0; q < 6 && r2 == GC_OK; q++) r2 = ge_rinex_obs_header_add_type(&h, GC_GLONASS, tr[q], 3);
            /* Canaux de fréquence : dans l'en-tête, d'après les mesures du récepteur. */
            if (r2 == GC_OK) r2 = ge_add_glo_channels(&h, s->run.receivers[r].obs, s->run.receivers[r].n);
        }
        h.marker.s = malloc(5);
        h.antenna_type.s = malloc(sizeof ANTENNE_NULLE);
        if (r2 != GC_OK || !h.marker.s || !h.antenna_type.s) {
            ge_rinex_obs_header_free(&h);
            rc = GC_ERR_NOMEM;
            break;
        }
        memcpy(h.marker.s, s->recepteurs[r].name.s, 4);
        h.marker.s[4] = '\0';
        h.marker.len = 4;
        memcpy(h.antenna_type.s, ANTENNE_NULLE, sizeof ANTENNE_NULLE);
        h.antenna_type.len = sizeof ANTENNE_NULLE - 1;
        const ge_receiver_run *rr = &s->run.receivers[r];
        size_t debut = 0;
        while (debut < s->n && rc == GC_OK) {
            /* Les époques du même quart d'heure, sans celles où la base se tait. */
            ge_civil c = ge_epoch_to_gps_civil(rr->truth[debut].t);
            int64_t quart = (ge_days_from_civil(c.y, c.m, c.d) * 24 + c.h) * 4 + c.min / 15;
            size_t fin = debut;
            ge_epoch_obs *e = malloc((s->n - debut) * sizeof *e);
            if (!e) {
                rc = GC_ERR_NOMEM;
                break;
            }
            size_t ne = 0;
            for (; fin < s->n; fin++) {
                ge_civil c2 = ge_epoch_to_gps_civil(rr->truth[fin].t);
                if ((ge_days_from_civil(c2.y, c2.m, c2.d) * 24 + c2.h) * 4 + c2.min / 15 != quart) break;
                if (r < VP_N_BASES && s->muet && s->muet[r * s->n + fin]) continue;
                if (rr->obs[fin].n_sats == 0) continue;
                e[ne] = rr->obs[fin]; /* emprunt : les tableaux restent à la scène */
                e[ne].t = rr->truth[fin].t;
                ne++;
            }
            if (ne > 0) {
                ge_string texte = {0};
                int doy = jour_de_l_annee(c.y, c.m, c.d);
                snprintf(dir, sizeof dir, "%s/obs/%04d/%03d", dossier, (int)c.y, doy);
                snprintf(chemin, sizeof chemin, "%s/%.4s00SIM_R_%04d%03d%02u%02u_15M_01S_MO.rnx", dir, s->recepteurs[r].name.s, (int)c.y, doy, c.h, c.min - c.min % 15);
                if (ge_write_rinex_obs_dated(&h, e, ne, 0.0, &texte) != GC_OK) rc = GC_ERR_NOMEM;
                else if (!creer_dossier(dir) || !ecrire_fichier(chemin, texte.s ? texte.s : "", texte.len)) REFUS();
                ge_string_free(&texte);
            }
            free(e);
            debut = fin;
        }
        ge_rinex_obs_header_free(&h);
    }
#undef REFUS
    return rc;
}
