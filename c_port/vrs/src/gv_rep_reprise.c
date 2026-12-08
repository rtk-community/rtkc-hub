/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Reprise d'une répétition après une coupure de la machine : port de
 * crates/gnss-vrs/src/repetition/reprise.rs (générations, journaux gardés, points de reprise,
 * comptes rendus `rejoue.csv` et `reprises.csv`).
 *
 * Écart d'API : la veille de la génération suivante est un fil en Rust (vérification toutes
 * les secondes) ; ici le programme appelle gv_reprise_veiller depuis ses attentes, qui vérifie
 * au plus une fois par seconde. */
#define _POSIX_C_SOURCE 200809L
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "gnss_codec/gc_rs.h"
#include "gv_repetition.h"

#define CODE_RELANCE 75
#define PAS_DU_POINT_S 5.0

static double monotone(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static void err_vider(ge_ds *err)
{
    err->len = 0;
    if (err->s) err->s[0] = 0;
}

static void err_chemin(ge_ds *err, const char *chemin, int e)
{
    err_vider(err);
    ge_ds_cat(err, chemin);
    ge_ds_cat(err, " : ");
    gv_ds_io(err, e);
}

static char *joindre(const char *dossier, const char *nom)
{
    ge_ds d = {0};
    gv_chemin_joindre(&d, ge_sv_cstr(dossier), ge_sv_cstr(nom));
    if (d.oom) {
        ge_ds_free(&d);
        return nullptr;
    }
    return d.s;
}

void gv_rep_iso(ge_ds *d, double unix_s)
{
    ge_civil c = ge_epoch_to_utc(ge_epoch_from_unix_utc(unix_s, ge_leap_global()), ge_leap_global());
    ge_ds_int(d, c.y, 4, true);
    ge_ds_ch(d, '-');
    ge_ds_uint(d, c.m, 2, true);
    ge_ds_ch(d, '-');
    ge_ds_uint(d, c.d, 2, true);
    ge_ds_ch(d, 'T');
    ge_ds_uint(d, c.h, 2, true);
    ge_ds_ch(d, ':');
    ge_ds_uint(d, c.min, 2, true);
    ge_ds_ch(d, ':');
    ge_ds_uint(d, (uint32_t)gc_f64_as_u64(floor(c.s)) & 0xFFFFFFFFu, 2, true);
    ge_ds_ch(d, 'Z');
}

/* Fichier de lignes `cle=valeur` (dernière valeur gardée). */
typedef struct {
    ge_sv cle, val;
} cle_val;
typedef struct {
    char *texte;
    cle_val *v;
    size_t n;
} cles;

static void cles_free(cles *c)
{
    free(c->texte);
    free(c->v);
    *c = (cles){0};
}

static int lire_cles(const char *chemin, cles *out, ge_ds *err)
{
    *out = (cles){0};
    int fd = open(chemin, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        if (err) err_chemin(err, chemin, errno);
        return GC_ERR_DOMAIN;
    }
    ge_ds t = {0};
    char b[4096];
    for (;;) {
        ssize_t k = read(fd, b, sizeof b);
        if (k < 0 && errno == EINTR) continue;
        if (k < 0) {
            int e = errno;
            close(fd);
            ge_ds_free(&t);
            if (err) err_chemin(err, chemin, e);
            return GC_ERR_DOMAIN;
        }
        if (k == 0) break;
        ge_ds_catn(&t, b, (size_t)k);
    }
    close(fd);
    ge_ds_cat(&t, "");
    if (t.oom) {
        ge_ds_free(&t);
        return GC_ERR_NOMEM;
    }
    if (!ge_utf8_valid(t.s, t.len)) {
        ge_ds_free(&t);
        if (err) {
            err_vider(err);
            ge_ds_cat(err, chemin);
            ge_ds_cat(err, " : stream did not contain valid UTF-8");
        }
        return GC_ERR_DOMAIN;
    }
    out->texte = t.s;
    size_t cap = 1;
    for (size_t i = 0; i < t.len; i++) cap += t.s[i] == '\n';
    out->v = malloc(cap * sizeof *out->v);
    if (!out->v) {
        cles_free(out);
        return GC_ERR_NOMEM;
    }
    ge_lines it;
    ge_lines_init(&it, t.s, t.len);
    ge_sv l;
    while (ge_lines_next(&it, &l)) {
        const char *eq = memchr(l.p, '=', l.n);
        if (!eq) continue;
        ge_sv c = ge_sv_trim(ge_sv_of(l.p, (size_t)(eq - l.p)));
        ge_sv v = ge_sv_trim(ge_sv_of(eq + 1, l.n - (size_t)(eq - l.p) - 1));
        size_t k = 0;
        while (k < out->n && !ge_sv_eq_sv(out->v[k].cle, c)) k++;
        out->v[k] = (cle_val){c, v};
        if (k == out->n) out->n++;
    }
    return GC_OK;
}

static bool cles_nombre(const cles *c, const char *cle, double *out)
{
    for (size_t k = 0; k < c->n; k++)
        if (ge_sv_eq(c->v[k].cle, cle)) return ge_parse_f64(c->v[k].val, out);
    return false;
}

/* `ajouter(chemin, entete, ligne)`. */
static void ajouter(const char *chemin, const char *entete, const ge_ds *ligne)
{
    bool neuf = !gv_est_fichier(chemin);
    int fd = open(chemin, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0666);
    if (fd < 0) {
        ge_ds m = {0};
        ge_ds_cat(&m, chemin);
        ge_ds_cat(&m, " : écriture impossible\n");
        gv_sortie_erreur(&m);
        ge_ds_free(&m);
        return;
    }
    ge_ds t = {0};
    if (neuf) {
        ge_ds_cat(&t, entete);
        ge_ds_ch(&t, '\n');
    }
    ge_ds_catn(&t, ligne->s ? ligne->s : "", ligne->len);
    ge_ds_ch(&t, '\n');
    for (size_t i = 0; !t.oom && i < t.len;) {
        ssize_t k = write(fd, t.s + i, t.len - i);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) break;
        i += (size_t)k;
    }
    (void)fdatasync(fd);
    close(fd);
    ge_ds_free(&t);
}

/* Numéro de la dernière génération (0 s'il n'y en a pas). */
static int derniere_generation(const char *dossier, uint32_t *g, ge_ds *err)
{
    DIR *d = opendir(dossier);
    if (!d) {
        err_chemin(err, dossier, errno);
        return GC_ERR_DOMAIN;
    }
    uint32_t m = 0;
    struct dirent *de;
    while ((de = readdir(d))) {
        const char *n = de->d_name;
        if (strncmp(n, "generation-", 11) != 0) continue;
        uint64_t v;
        if (ge_parse_uint(ge_sv_cstr(n + 11), UINT32_MAX, &v) && v > m) m = (uint32_t)v;
    }
    closedir(d);
    *g = m;
    return GC_OK;
}

static int creer_generation(const char *dossier, uint32_t g, const char *role, const char *points,
                            const gv_horloge *base, double rattrapage, double marge_s, ge_ds *err)
{
    double maintenant = gv_heure_du_pc();
    bool has_fin = false, has_signe = false;
    double fin = 0, dernier_signe = 0;
    if (points) {
        DIR *d = opendir(points);
        struct dirent *de;
        while (d && (de = readdir(d))) {
            size_t ln = strlen(de->d_name);
            if (strncmp(de->d_name, "point-", 6) != 0 || ln < 4 || strcmp(de->d_name + ln - 4, ".txt") != 0) continue;
            char *c = joindre(points, de->d_name);
            if (!c) continue;
            cles k;
            int r = lire_cles(c, &k, nullptr);
            free(c);
            if (r != GC_OK) continue;
            double simule, mur;
            if (cles_nombre(&k, "simule", &simule) && cles_nombre(&k, "mur", &mur)) {
                fin = has_fin ? fmin(fin, simule) : simule;
                dernier_signe = has_signe ? fmax(dernier_signe, mur) : mur;
                has_fin = has_signe = true;
            }
            cles_free(&k);
        }
        if (d) closedir(d);
    }
    double depart = maintenant + marge_s;
    ge_ds texte = {0};
    ge_ds_cat(&texte, "depart_mur=");
    gv_ds_f(&texte, depart, 3);
    ge_ds_cat(&texte, "\nrattrapage=");
    ge_ds_disp(&texte, rattrapage);
    ge_ds_cat(&texte, "\ncreee_mur=");
    gv_ds_f(&texte, maintenant, 3);
    ge_ds_cat(&texte, "\npar=");
    ge_ds_cat(&texte, role);
    ge_ds_ch(&texte, '\n');
    if (has_fin) {
        ge_ds_cat(&texte, "fin_rattrapage=");
        gv_ds_f(&texte, fin, 3);
        ge_ds_ch(&texte, '\n');
    }
    char nom[64];
    snprintf(nom, sizeof nom, "generation-%u", g);
    ge_ds prov_nom = {0};
    ge_ds_cat(&prov_nom, nom);
    ge_ds_cat(&prov_nom, ".tmp-");
    ge_ds_cat(&prov_nom, role);
    char *chemin = joindre(dossier, nom);
    char *prov = prov_nom.oom ? nullptr : joindre(dossier, prov_nom.s);
    ge_ds_free(&prov_nom);
    int rc = GC_OK;
    if (!chemin || !prov || texte.oom) rc = GC_ERR_NOMEM;
    if (rc == GC_OK) rc = gv_ecrire_fichier(prov, texte.s, texte.len, err);
    ge_ds_free(&texte);
    if (rc == GC_OK) {
        int r = link(prov, chemin);
        int e = errno;
        (void)unlink(prov);
        if (r != 0 && e == EEXIST) {
            free(chemin);
            free(prov);
            return GC_OK;
        }
        if (r != 0) {
            err_chemin(err, chemin, e);
            rc = GC_ERR_DOMAIN;
        }
    }
    free(chemin);
    free(prov);
    if (rc != GC_OK) return rc;
    ge_ds m = {0};
    ge_ds_cat(&m, role);
    ge_ds_cat(&m, " : coupure constatée, génération ");
    gv_ds_u(&m, g);
    ge_ds_cat(&m, " créée\n");
    gv_sortie_erreur(&m);
    ge_ds_free(&m);
    if (points) {
        ge_ds l = {0};
        gv_ds_u(&l, g);
        ge_ds_ch(&l, ',');
        gv_rep_iso(&l, maintenant);
        ge_ds_ch(&l, ',');
        if (has_signe) gv_rep_iso(&l, dernier_signe);
        ge_ds_ch(&l, ',');
        if (has_signe) gv_ds_f(&l, maintenant - dernier_signe, 0);
        ge_ds_ch(&l, ',');
        if (has_fin) gv_ds_i(&l, gv_rep_sod(ge_epoch_from_unix_utc(fin, ge_leap_global())));
        ge_ds_ch(&l, ',');
        if (has_fin) gv_ds_f(&l, fmax(fin - gv_horloge_debut_simule(base), 0.0), 0);
        ge_ds_ch(&l, ',');
        gv_rep_iso(&l, depart);
        ge_ds_ch(&l, ',');
        ge_ds_cat(&l, role);
        char *rp = joindre(points, "reprises.csv");
        if (rp && !l.oom)
            ajouter(rp, "generation,constatee_utc,dernier_point_utc,arret_s,reprise_sod,rejoue_s,depart_utc,constatee_par",
                    &l);
        free(rp);
        ge_ds_free(&l);
    }
    return GC_OK;
}

void gv_reprise_free(gv_reprise *r)
{
    if (!r) return;
    free(r->role);
    free(r->points);
    free(r->suivante);
    *r = (gv_reprise){0};
}

int gv_reprise_rejoindre(const gv_rep_options *o, gv_horloge *h, gv_reprise *out, ge_ds *err)
{
    *out = (gv_reprise){0};
    gv_horloge base;
    int rc = gv_horloge_nouvelle(o, &base, err);
    if (rc != GC_OK) return rc;
    const ge_sv *rv = gv_rep_texte(o, "role");
    out->role = gv_rep_cstr(rv ? *rv : ge_sv_cstr("programme"));
    const ge_sv *pv = gv_rep_texte(o, "points");
    if (pv) out->points = gv_rep_cstr(*pv);
    if (!out->role || (pv && !out->points)) {
        gv_reprise_free(out);
        return GC_ERR_NOMEM;
    }
    const ge_sv *dv = gv_rep_texte(o, "reprise");
    if (!dv) {
        out->depart_mur = gv_heure_du_pc();
        *h = base;
        return GC_OK;
    }
    char *dossier = gv_rep_cstr(*dv);
    if (!dossier) {
        gv_reprise_free(out);
        return GC_ERR_NOMEM;
    }
    double rattrapage = 20.0, marge = 60.0;
    rc = gv_rep_nombre(o, "rattrapage", 20.0, &rattrapage, err);
    if (rc == GC_OK) rc = gv_rep_nombre(o, "marge-reprise-s", 60.0, &marge, err);
    rattrapage = fmax(rattrapage, 1.0);
    marge = fmax(marge, 0.0);
    uint32_t g = 0;
    while (rc == GC_OK) {
        if ((rc = derniere_generation(dossier, &g, err)) != GC_OK) break;
        char nom[512];
        snprintf(nom, sizeof nom, "generation-%u.%s", g, out->role);
        char *marque = joindre(dossier, nom);
        if (!marque) {
            rc = GC_ERR_NOMEM;
            break;
        }
        int fd = open(marque, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
        int e = errno;
        if (fd >= 0) {
            close(fd);
            free(marque);
            break;
        }
        if (e == EEXIST) {
            free(marque);
            rc = creer_generation(dossier, g + 1, out->role, out->points, &base, rattrapage, marge, err);
            continue;
        }
        err_chemin(err, marque, e);
        free(marque);
        rc = GC_ERR_DOMAIN;
    }
    if (rc == GC_OK && g == 0) {
        *h = base;
        out->depart_mur = gv_heure_du_pc();
    } else if (rc == GC_OK) {
        char nom[64];
        snprintf(nom, sizeof nom, "generation-%u", g);
        char *chemin = joindre(dossier, nom);
        cles k = {0};
        if (!chemin) rc = GC_ERR_NOMEM;
        if (rc == GC_OK) rc = lire_cles(chemin, &k, err);
        double depart = 0, fin = -INFINITY, vitesse = rattrapage;
        if (rc == GC_OK && !cles_nombre(&k, "depart_mur", &depart)) {
            err_vider(err);
            ge_ds_cat(err, chemin);
            ge_ds_cat(err, " : depart_mur illisible");
            rc = GC_ERR_DOMAIN;
        }
        if (rc == GC_OK) {
            double x;
            if (cles_nombre(&k, "fin_rattrapage", &x)) fin = x;
            if (cles_nombre(&k, "rattrapage", &x)) vitesse = x;
            ge_ds m = {0};
            ge_ds_cat(&m, out->role);
            ge_ds_cat(&m, " : reprise n° ");
            gv_ds_u(&m, g);
            ge_ds_cat(&m, " après une coupure, rattrapage ");
            gv_ds_f(&m, vitesse, 0);
            ge_ds_cat(&m, " fois plus vite jusqu'à ");
            if (isfinite(fin)) gv_ds_i(&m, gv_rep_sod(ge_epoch_from_unix_utc(fin, ge_leap_global())));
            else ge_ds_cat(&m, "—");
            ge_ds_cat(&m, " s du jour\n");
            gv_sortie_erreur(&m);
            ge_ds_free(&m);
            *h = gv_horloge_relancee(&base, depart, vitesse, fin);
            out->depart_mur = depart;
        }
        cles_free(&k);
        free(chemin);
    }
    if (rc == GC_OK) {
        char nom[64];
        snprintf(nom, sizeof nom, "generation-%u", g + 1);
        out->suivante = joindre(dossier, nom);
        out->generation = g;
        if (!out->suivante) rc = GC_ERR_NOMEM;
    }
    free(dossier);
    if (rc != GC_OK) gv_reprise_free(out);
    return rc;
}

void gv_reprise_veiller(gv_reprise *r)
{
    if (!r || !r->suivante) return;
    double m = monotone();
    if (r->derniere_veille != 0 && m - r->derniere_veille < 1.0) return;
    r->derniere_veille = m;
    struct stat st;
    if (stat(r->suivante, &st) == 0) {
        ge_ds d = {0};
        ge_ds_cat(&d, r->role);
        ge_ds_cat(&d, " : nouvelle génération après une coupure, relance\n");
        gv_sortie_erreur(&d);
        ge_ds_free(&d);
        fflush(stdout);
        _exit(CODE_RELANCE);
    }
}

int gv_reprise_journal(const gv_reprise *r, const char *chemin, const char *entete, FILE **f, ge_string **anciennes,
                       size_t *n, ge_ds *err)
{
    *f = nullptr;
    *anciennes = nullptr;
    *n = 0;
    if (r->generation > 0) {
        ge_string t = {0};
        int fd = open(chemin, O_RDONLY | O_CLOEXEC);
        bool lu = false;
        ge_ds brut = {0};
        if (fd >= 0) {
            char b[65536];
            ssize_t k;
            lu = true;
            while ((k = read(fd, b, sizeof b)) != 0) {
                if (k < 0 && errno == EINTR) continue;
                if (k < 0) {
                    lu = false;
                    break;
                }
                ge_ds_catn(&brut, b, (size_t)k);
            }
            close(fd);
        }
        if (brut.oom) {
            ge_ds_free(&brut);
            return GC_ERR_NOMEM;
        }
        if (lu) {
            size_t garde = 0;
            for (size_t i = brut.len; i > 0; i--)
                if (brut.s[i - 1] == '\n') {
                    garde = i;
                    break;
                }
            size_t cap = 3 * garde + 1;
            t.s = malloc(cap);
            if (!t.s || gc_utf8_lossy((const uint8_t *)(brut.s ? brut.s : ""), garde, t.s, cap, &t.len) != GC_OK) {
                free(t.s);
                ge_ds_free(&brut);
                return GC_ERR_NOMEM;
            }
            ge_ds_free(&brut);
            ge_lines it;
            ge_lines_init(&it, t.s, t.len);
            ge_sv l;
            if (ge_lines_next(&it, &l) && ge_sv_eq(l, entete)) {
                size_t cap_a = 0;
                int rc = GC_OK;
                while (rc == GC_OK && ge_lines_next(&it, &l)) {
                    if (*n == cap_a) {
                        size_t nc = cap_a ? 2 * cap_a : 64;
                        ge_string *g = realloc(*anciennes, nc * sizeof *g);
                        if (!g) {
                            rc = GC_ERR_NOMEM;
                            break;
                        }
                        *anciennes = g;
                        cap_a = nc;
                    }
                    ge_ds d = {0};
                    ge_ds_sv(&d, l);
                    ge_ds_cat(&d, "");
                    rc = gv_ds_give(&d, &(*anciennes)[*n]);
                    if (rc == GC_OK) (*n)++;
                }
                ge_string_free(&t);
                if (rc == GC_OK && truncate(chemin, (off_t)garde) != 0) {
                    err_chemin(err, chemin, errno);
                    rc = GC_ERR_DOMAIN;
                }
                if (rc == GC_OK) {
                    *f = fopen(chemin, "ae");
                    if (!*f) {
                        err_chemin(err, chemin, errno);
                        rc = GC_ERR_DOMAIN;
                    }
                }
                if (rc != GC_OK) {
                    for (size_t i = 0; i < *n; i++) ge_string_free(&(*anciennes)[i]);
                    free(*anciennes);
                    *anciennes = nullptr;
                    *n = 0;
                }
                return rc;
            }
            ge_string_free(&t);
        }
        ge_ds_free(&brut);
    }
    *f = fopen(chemin, "we");
    if (!*f) {
        err_chemin(err, chemin, errno);
        return GC_ERR_DOMAIN;
    }
    if (fprintf(*f, "%s\n", entete) < 0 || fflush(*f) != 0) {
        int e = errno;
        fclose(*f);
        *f = nullptr;
        err_chemin(err, chemin, e);
        return GC_ERR_DOMAIN;
    }
    return GC_OK;
}

void gv_reprise_point(gv_reprise *r, ge_epoch t, FILE *journal)
{
    if (!r->points) return;
    double m = monotone();
    if (r->has_dernier_point && m - r->dernier_point < PAS_DU_POINT_S) return;
    r->has_dernier_point = true;
    r->dernier_point = m;
    if (journal) {
        fflush(journal);
        (void)fdatasync(fileno(journal));
    }
    ge_ds d = {0};
    ge_ds_cat(&d, "sod=");
    gv_ds_i(&d, gv_rep_sod(t));
    ge_ds_cat(&d, "\nsimule=");
    gv_ds_f(&d, ge_epoch_to_unix_utc(t, ge_leap_global()), 3);
    ge_ds_cat(&d, "\nmur=");
    gv_ds_f(&d, gv_heure_du_pc(), 3);
    ge_ds_cat(&d, "\ngeneration=");
    gv_ds_u(&d, r->generation);
    ge_ds_ch(&d, '\n');
    ge_ds a = {0}, b = {0};
    ge_ds_cat(&a, "point-");
    ge_ds_cat(&a, r->role);
    ge_ds_cat(&b, a.s ? a.s : "");
    ge_ds_cat(&a, ".tmp");
    ge_ds_cat(&b, ".txt");
    char *prov = a.oom ? nullptr : joindre(r->points, a.s);
    char *fin = b.oom ? nullptr : joindre(r->points, b.s);
    ge_ds e = {0};
    if (prov && fin && !d.oom && gv_ecrire_fichier(prov, d.s, d.len, &e) == GC_OK) (void)rename(prov, fin);
    ge_ds_free(&e);
    free(prov);
    free(fin);
    ge_ds_free(&a);
    ge_ds_free(&b);
    ge_ds_free(&d);
}

void gv_reprise_rattrape(const gv_reprise *r, uint64_t rejouees, uint64_t identiques, uint64_t differentes)
{
    ge_ds m = {0};
    ge_ds_cat(&m, r->role);
    ge_ds_cat(&m, " : rattrapage fini, ");
    gv_ds_u(&m, rejouees);
    ge_ds_cat(&m, " lignes rejouées, ");
    gv_ds_u(&m, identiques);
    ge_ds_cat(&m, " identiques, ");
    gv_ds_u(&m, differentes);
    ge_ds_cat(&m, " différentes\n");
    gv_sortie_erreur(&m);
    ge_ds_free(&m);
    if (!r->points) return;
    double maintenant = gv_heure_du_pc();
    ge_ds l = {0};
    gv_ds_u(&l, r->generation);
    ge_ds_ch(&l, ',');
    ge_ds_cat(&l, r->role);
    ge_ds_ch(&l, ',');
    gv_rep_iso(&l, maintenant);
    ge_ds_ch(&l, ',');
    gv_ds_f(&l, maintenant - r->depart_mur, 0);
    ge_ds_ch(&l, ',');
    gv_ds_u(&l, rejouees);
    ge_ds_ch(&l, ',');
    gv_ds_u(&l, identiques);
    ge_ds_ch(&l, ',');
    gv_ds_u(&l, differentes);
    char *c = joindre(r->points, "rejoue.csv");
    if (c && !l.oom) ajouter(c, "generation,role,fin_utc,duree_s,lignes_rejouees,identiques,differentes", &l);
    free(c);
    ge_ds_free(&l);
}

bool gv_memes_colonnes(ge_sv a, ge_sv b, const size_t *ignorees, size_t n)
{
    size_t ia = 0, ib = 0, i = 0;
    bool fa = false, fb = false; /* itérateurs épuisés */
    for (;;) {
        bool ha = !fa, hb = !fb;
        ge_sv x = {0}, y = {0};
        if (ha) {
            const char *p = memchr(a.p + ia, ',', a.n - ia);
            size_t k = p ? (size_t)(p - a.p) : a.n;
            x = ge_sv_of(a.p + ia, k - ia);
            if (p) ia = k + 1;
            else fa = true;
        }
        if (hb) {
            const char *p = memchr(b.p + ib, ',', b.n - ib);
            size_t k = p ? (size_t)(p - b.p) : b.n;
            y = ge_sv_of(b.p + ib, k - ib);
            if (p) ib = k + 1;
            else fb = true;
        }
        if (!ha && !hb) return true;
        if (ha != hb) return false;
        if (!ge_sv_eq_sv(x, y)) {
            bool ign = false;
            for (size_t k = 0; k < n; k++) ign = ign || ignorees[k] == i;
            if (!ign) return false;
        }
        i++;
    }
}
