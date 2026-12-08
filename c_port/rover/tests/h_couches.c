/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Gestionnaire `rl_couches` (lot D) : joue une suite d'opérations de couches dans un dossier
 * neuf, puis relit le contenu complet des fichiers produits, exactement comme
 * oracle-rover/src/couches.rs (même format, mêmes masques). Dossier : $RV_ESSAI_GPKG, sinon
 * /tmp/rover-gpkg-c-<pid sur 8 chiffres> (même longueur que le dossier de l'oracle : la position d'un octet nul dans le chemin en dépend). */
#define _XOPEN_SOURCE 700
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <sqlite3.h>

#include "gc_test/harness.h"
#include "gnss_codec/gc_rs.h"
#include "rover/rl_couches.h"

static int rm_one(const char *p, const struct stat *sb, int flag, struct FTW *ftw)
{
    (void)sb;
    (void)flag;
    (void)ftw;
    return remove(p) == 0 || errno == ENOENT ? 0 : -1;
}

static void rm_rf(const char *d) { (void)nftw(d, rm_one, 16, FTW_DEPTH | FTW_PHYS); }

static void mkdir_p(const char *p)
{
    char *q = strdup(p);
    for (char *s = q + 1; *s; s++)
        if (*s == '/') {
            *s = 0;
            (void)mkdir(q, 0777);
            *s = '/';
        }
    (void)mkdir(q, 0777);
    free(q);
}

static void hex(ge_ds *d, const uint8_t *b, size_t n)
{
    static const char H[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        ge_ds_ch(d, H[b[i] >> 4]);
        ge_ds_ch(d, H[b[i] & 15]);
    }
}

static int hv(char c) { return c <= '9' ? c - '0' : c - 'a' + 10; }

/* Remplace toutes les occurrences de a (an) par b dans s. */
static void replace(ge_ds *out, const char *s, size_t n, const char *a, size_t an, const char *b)
{
    for (size_t i = 0; i < n;) {
        if (an && i + an <= n && memcmp(s + i, a, an) == 0) {
            ge_ds_cat(out, b);
            i += an;
        } else
            ge_ds_ch(out, s[i++]);
    }
}

static void masquer(ge_ds *out, const char *s, size_t n)
{
    static const char M[] = "dddd-dd-ddTdd:dd:dd.dddZ";
    const size_t mn = sizeof M - 1;
    for (size_t i = 0; i < n;) {
        bool ok = i + mn <= n;
        for (size_t k = 0; ok && k < mn; k++)
            ok = M[k] == 'd' ? (s[i + k] >= '0' && s[i + k] <= '9') : s[i + k] == M[k];
        if (ok) {
            ge_ds_cat(out, "<horodatage>");
            i += mn;
        } else
            ge_ds_ch(out, s[i++]);
    }
}

static void valeur(ge_ds *d, sqlite3_stmt *st, int i)
{
    switch (sqlite3_column_type(st, i)) {
    case SQLITE_NULL: ge_ds_ch(d, 'n'); break;
    case SQLITE_INTEGER: {
        char b[32];
        snprintf(b, sizeof b, "i%lld", (long long)sqlite3_column_int64(st, i));
        ge_ds_cat(d, b);
        break;
    }
    case SQLITE_FLOAT: {
        double f = sqlite3_column_double(st, i);
        uint64_t u;
        memcpy(&u, &f, 8);
        char b[32];
        snprintf(b, sizeof b, "r%016" PRIx64, u);
        ge_ds_cat(d, b);
        break;
    }
    case SQLITE_TEXT: {
        const uint8_t *t = sqlite3_column_text(st, i);
        size_t tn = (size_t)sqlite3_column_bytes(st, i), ol;
        char *u = malloc(3 * tn + 1);
        if (gc_utf8_lossy(t, tn, u, 3 * tn + 1, &ol) != 0) ol = 0;
        rj_write_str(d, u, ol);
        free(u);
        break;
    }
    default: {
        const uint8_t *b = sqlite3_column_blob(st, i);
        ge_ds_ch(d, 'x');
        hex(d, b ? b : (const uint8_t *)"", (size_t)sqlite3_column_bytes(st, i));
        break;
    }
    }
}

static bool lignes(sqlite3 *db, const char *sql, ge_ds *out)
{
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) return false;
    int n = sqlite3_column_count(st), rc;
    while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
        for (int i = 0; i < n; i++) {
            if (i) ge_ds_ch(out, ' ');
            valeur(out, st, i);
        }
        ge_ds_ch(out, '\n');
    }
    sqlite3_finalize(st);
    return rc == SQLITE_DONE;
}

static bool un_entier(sqlite3 *db, const char *sql, long long *v)
{
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) return false;
    bool ok = sqlite3_step(st) == SQLITE_ROW && sqlite3_column_type(st, 0) == SQLITE_INTEGER;
    if (ok) *v = sqlite3_column_int64(st, 0);
    sqlite3_finalize(st);
    return ok;
}

/* Contenu d'un GeoPackage ; faux s'il ne se relit pas. */
static bool base(const char *path, ge_ds *out)
{
    sqlite3 *db = nullptr;
    if (sqlite3_open_v2(path, &db, SQLITE_OPEN_READONLY | SQLITE_OPEN_NOMUTEX | SQLITE_OPEN_EXRESCODE, nullptr) !=
        SQLITE_OK) {
        sqlite3_close(db);
        return false;
    }
    long long id, uv;
    bool ok = un_entier(db, "PRAGMA application_id", &id) && un_entier(db, "PRAGMA user_version", &uv);
    if (ok) {
        char b[96];
        snprintf(b, sizeof b, "application_id %lld user_version %lld\n", id, uv);
        ge_ds_cat(out, b);
        ge_ds_cat(out, "sqlite_master\n");
        ok = lignes(db, "SELECT type, name, tbl_name, rootpage, sql FROM sqlite_master ORDER BY rowid", out);
    }
    sqlite3_stmt *st = nullptr;
    if (ok) ok = sqlite3_prepare_v2(db, "SELECT name FROM sqlite_master WHERE type = 'table' ORDER BY name", -1, &st, nullptr) == SQLITE_OK;
    if (ok) {
        char **noms = nullptr;
        size_t nn = 0;
        int rc;
        while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
            if (sqlite3_column_type(st, 0) != SQLITE_TEXT) ok = false;
            const char *n = (const char *)sqlite3_column_text(st, 0);
            noms = realloc(noms, (nn + 1) * sizeof *noms);
            noms[nn++] = strdup(n ? n : "");
        }
        if (rc != SQLITE_DONE) ok = false;
        sqlite3_finalize(st);
        for (size_t i = 0; i < nn; i++) {
            if (ok) {
                ge_ds_cat(out, "table ");
                ge_ds_cat(out, noms[i]);
                ge_ds_ch(out, '\n');
                ge_ds q = {0};
                ge_ds_cat(&q, "SELECT * FROM \"");
                ge_ds_cat(&q, noms[i]);
                ge_ds_cat(&q, "\" ORDER BY rowid");
                ok = lignes(db, q.s, out);
                ge_ds_free(&q);
            }
            free(noms[i]);
        }
        free(noms);
    }
    sqlite3_close(db);
    return ok;
}

static int cmp(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static void contenu(const char *dir, const char *rel, ge_ds *out)
{
    ge_ds p = {0};
    ge_ds_cat(&p, dir);
    if (*rel) {
        ge_ds_ch(&p, '/');
        ge_ds_cat(&p, rel);
    }
    DIR *d = opendir(p.s);
    ge_ds_free(&p);
    if (!d) return;
    char **noms = nullptr;
    size_t nn = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        noms = realloc(noms, (nn + 1) * sizeof *noms);
        noms[nn++] = strdup(e->d_name);
    }
    closedir(d);
    if (nn) qsort(noms, nn, sizeof *noms, cmp);
    for (size_t i = 0; i < nn; i++) {
        ge_ds r = {0}, full = {0};
        if (*rel) {
            ge_ds_cat(&r, rel);
            ge_ds_ch(&r, '/');
        }
        ge_ds_cat(&r, noms[i]);
        ge_ds_cat(&full, dir);
        ge_ds_ch(&full, '/');
        ge_ds_cat(&full, r.s);
        struct stat sb;
        bool isdir = stat(full.s, &sb) == 0 && S_ISDIR(sb.st_mode);
        ge_ds b = {0};
        if (isdir) {
            ge_ds_cat(out, "D ");
            ge_ds_cat(out, r.s);
            ge_ds_ch(out, '\n');
            contenu(dir, r.s, out);
        } else if (r.len >= 5 && !strcmp(r.s + r.len - 5, ".gpkg") && base(full.s, &b)) {
            ge_ds_cat(out, "B ");
            ge_ds_cat(out, r.s);
            ge_ds_ch(out, '\n');
            ge_ds_catn(out, b.s ? b.s : "", b.len);
        } else {
            ge_ds_cat(out, "F ");
            ge_ds_cat(out, r.s);
            ge_ds_ch(out, ' ');
            int fd = open(full.s, O_RDONLY);
            if (fd >= 0) {
                uint8_t buf[65536];
                ssize_t k;
                while ((k = read(fd, buf, sizeof buf)) > 0) hex(out, buf, (size_t)k);
                close(fd);
            }
            ge_ds_ch(out, '\n');
        }
        ge_ds_free(&b);
        ge_ds_free(&r);
        ge_ds_free(&full);
        free(noms[i]);
    }
    free(noms);
}

static const char *dossier(void)
{
    static char d[256];
    if (!d[0]) {
        const char *e = getenv("RV_ESSAI_GPKG");
        if (e && *e)
            snprintf(d, sizeof d, "%s", e);
        else
            snprintf(d, sizeof d, "/tmp/rover-gpkg-c-%08ld", (long)getpid());
    }
    return d;
}

/* Joue une suite ; sortie masquée dans out. */
static void jouer(const char *s, size_t n, ge_ds *res)
{
    const char *d = dossier();
    size_t dn = strlen(d);
    rm_rf(d);
    mkdir_p(d);
    rl_session *se = rl_session_new();
    ge_ds out = {0};
    for (size_t i = 0; i <= n;) {
        size_t j = i;
        while (j < n && s[j] != '\n') j++;
        const char *l = s + i;
        size_t ln = j - i;
        const char *t1 = memchr(l, '\t', ln);
        if (t1 && t1 - l == 1 && l[0] == 'R') {
            ge_ds req = {0};
            replace(&req, t1 + 1, ln - 2, "@D", 2, d);
            size_t rn;
            char *r = rl_session_call(se, req.s ? req.s : "", req.len, &rn);
            if (rl_couches_securite) {
                rl_couches_securite = false;
                ge_ds_ch(&out, 'S');
            } else
                replace(&out, r, rn, d, dn, "@D");
            ge_ds_ch(&out, '\n');
            free(r);
            ge_ds_free(&req);
        } else if (t1 && t1 - l == 1 && l[0] == 'F') {
            const char *t2 = memchr(t1 + 1, '\t', ln - 2);
            ge_ds path = {0};
            ge_ds_cat(&path, d);
            ge_ds_ch(&path, '/');
            ge_ds_catn(&path, t1 + 1, (size_t)(t2 - t1 - 1));
            size_t hn = (size_t)(l + ln - t2 - 1);
            uint8_t *b = malloc(hn / 2 + 1);
            for (size_t k = 0; k < hn / 2; k++) b[k] = (uint8_t)(hv(t2[1 + 2 * k]) << 4 | hv(t2[2 + 2 * k]));
            int fd = open(path.s, O_WRONLY | O_CREAT | O_TRUNC, 0666);
            if (fd >= 0) {
                size_t off = 0;
                while (off < hn / 2) {
                    ssize_t k = write(fd, b + off, hn / 2 - off);
                    if (k <= 0) break;
                    off += (size_t)k;
                }
                close(fd);
            }
            free(b);
            ge_ds_free(&path);
        } else if (t1 && t1 - l == 1 && l[0] == 'M') {
            ge_ds path = {0};
            ge_ds_cat(&path, d);
            ge_ds_ch(&path, '/');
            ge_ds_catn(&path, t1 + 1, ln - 2);
            mkdir_p(path.s);
            ge_ds_free(&path);
        }
        i = j + 1;
    }
    rl_session_free(se);
    ge_ds_cat(&out, "--\n");
    contenu(d, "", &out);
    masquer(res, out.s ? out.s : "", out.len);
    ge_ds_free(&out);
    rm_rf(d);
}

static bool h_couches(tr_t *in, sb_t *out)
{
    size_t n;
    uint8_t *s = tr_x(in, &n);
    ge_ds r = {0};
    jouer((const char *)s, n, &r);
    sb_x(out, r.s ? r.s : "", r.len);
    ge_ds_free(&r);
    return true;
}

/* `rl_date` : le champ « date » des couches, texte -> 1 si la date se lit. */
static bool h_date(tr_t *in, sb_t *out)
{
    size_t n;
    uint8_t *s = tr_x(in, &n);
    sb_b(out, rl_date_valide((const char *)s, n));
    return true;
}

const handler_t COUCHES_HANDLERS[] = {{"rl_couches", h_couches}, {"rl_date", h_date}, {nullptr, nullptr}};
