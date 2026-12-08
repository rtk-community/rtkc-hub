/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Cibles libFuzzer des couches de releve (lot D, GeoPackage sur SQLite). FZ_CIBLE :
 *   0 rl_couches  une requête JSON par ligne, jouée sur un projet neuf (créé par le harnais dans
 *                 /tmp/rover-fz-gpkg-<pid>) ; `projet_ouvrir` est écarté pour que rien ne
 *                 s'écrive hors de ce dossier.
 *   1 rl_gpkg     l'entrée est le fichier p.gpkg (et, après une ligne « WAL », son -wal), rangé dans
 *                 <dossier>/a/b/projet ; projet ouvert, puis couches, objets et les quatre exports
 *                 de chaque couche, puis un objet avec photo sur chaque couche listée et sur des
 *                 noms piégés (../, guillemet, point-virgule…). Propriété de sécurité : rien ne
 *                 doit apparaître hors de projet/ (a/ ne contient que b/, b/ que projet/).
 * Chaque réponse doit être un JSON lisible ; tout est libéré à chaque entrée. */
#define _XOPEN_SOURCE 700
#include <errno.h>
#include <dirent.h>
#include <fcntl.h>
#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "rover/rl_couches.h"

#ifndef FZ_CIBLE
#define FZ_CIBLE 0
#endif

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static int rm_one(const char *p, const struct stat *sb, int flag, struct FTW *ftw)
{
    (void)sb;
    (void)flag;
    (void)ftw;
    return remove(p) == 0 || errno == ENOENT ? 0 : -1;
}

static char g_dir[128], g_path[200];

static void neuf(void)
{
    if (!g_dir[0]) {
        snprintf(g_dir, sizeof g_dir, "/tmp/rover-fz-gpkg-%08ld", (long)getpid());
        snprintf(g_path, sizeof g_path, FZ_CIBLE == 1 ? "%s/a/b/projet/p.gpkg" : "%s/p.gpkg", g_dir);
    }
    (void)nftw(g_dir, rm_one, 16, FTW_DEPTH | FTW_PHYS);
    if (mkdir(g_dir, 0700) != 0) abort();
    if (FZ_CIBLE == 1) {
        char d[200];
        snprintf(d, sizeof d, "%s/a", g_dir);
        if (mkdir(d, 0700) != 0) abort();
        snprintf(d, sizeof d, "%s/a/b", g_dir);
        if (mkdir(d, 0700) != 0) abort();
        snprintf(d, sizeof d, "%s/a/b/projet", g_dir);
        if (mkdir(d, 0700) != 0) abort();
    }
}

/* Le dossier ne contient que l'entrée `seul`. */
static void seul(const char *dir, const char *nom)
{
    DIR *d = opendir(dir);
    if (!d) abort();
    struct dirent *e;
    while ((e = readdir(d)))
        if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..") && strcmp(e->d_name, nom)) abort();
    closedir(d);
}

/* Objet d'un point avec une photo sur la couche `nom` (accepté même refusé). */
static void appel(rl_session *s, const char *req, size_t n);
static void photo(rl_session *s, const char *nom, size_t nn)
{
    ge_ds o = {0};
    ge_ds_cat(&o, "{\"op\":\"objet_ajouter\",\"accepter_refus\":true,\"couche\":");
    rj_write_str(&o, nom, nn);
    ge_ds_cat(&o, ",\"sommets\":[[{\"lat\":45.0,\"lon\":5.0,\"h\":300.0,\"qualite\":\"fixed\"}]],"
                  "\"attributs\":{\"vue\":{\"nom\":\"x.txt\",\"contenu_base64\":\"YQ==\"},"
                  "\"photo\":{\"nom\":\"y.txt\",\"contenu_base64\":\"Yg==\"}}}");
    appel(s, o.s, o.len);
    ge_ds_free(&o);
}

static void ecrire(const char *path, const uint8_t *p, size_t n)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) abort();
    while (n) {
        ssize_t k = write(fd, p, n);
        if (k <= 0) abort();
        p += k;
        n -= (size_t)k;
    }
    close(fd);
}

/* Appelle la session ; la réponse doit se relire. */
static void appel(rl_session *s, const char *req, size_t n)
{
    size_t rn;
    char *r = rl_session_call(s, req, n, &rn);
    rl_couches_securite = false;
    rj v;
    if (!rj_parse(r, rn, &v, nullptr)) abort();
    rj_free(&v);
    free(r);
}

static void ouvrir(rl_session *s)
{
    ge_ds q = {0};
    ge_ds_cat(&q, "{\"op\":\"projet_ouvrir\",\"chemin\":");
    rj_write_str(&q, g_path, strlen(g_path));
    ge_ds_ch(&q, '}');
    appel(s, q.s, q.len);
    ge_ds_free(&q);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    neuf();
    rl_session *s = rl_session_new();
    if (FZ_CIBLE == 0) {
        ouvrir(s);
        for (size_t i = 0; i < size;) {
            size_t j = i;
            while (j < size && data[j] != '\n') j++;
            rj v;
            if (rj_parse((const char *)data + i, j - i, &v, nullptr)) {
                const char *op;
                size_t on;
                bool skip = rj_as_str(rj_get(&v, "op"), &op, &on) && on == 13 && memcmp(op, "projet_ouvrir", 13) == 0;
                rj_free(&v);
                if (!skip) appel(s, (const char *)data + i, j - i);
            } else
                appel(s, (const char *)data + i, j - i);
            i = j + 1;
        }
        /* Graines de rl_gpkg : FZ_GRAINES_GPKG=dossier recopie le projet obtenu. */
        const char *gd = getenv("FZ_GRAINES_GPKG");
        if (gd) {
            rl_session_free(s);
            s = rl_session_new();
            static unsigned k;
            char dst[512];
            snprintf(dst, sizeof dst, "%s/projet-%u.gpkg", gd, k++);
            int fd = open(g_path, O_RDONLY);
            if (fd >= 0) {
                ge_ds b = {0};
                char buf[65536];
                ssize_t r;
                while ((r = read(fd, buf, sizeof buf)) > 0) ge_ds_catn(&b, buf, (size_t)r);
                close(fd);
                ecrire(dst, (const uint8_t *)(b.s ? b.s : ""), b.len);
                ge_ds_free(&b);
            }
        }
    } else {
        const uint8_t *wal = nullptr;
        size_t dn = size, wn = 0;
        for (size_t i = 0; i + 5 <= size; i++)
            if (memcmp(data + i, "\nWAL\n", 5) == 0) {
                dn = i;
                wal = data + i + 5;
                wn = size - i - 5;
                break;
            }
        ecrire(g_path, data, dn);
        if (wal) {
            char w[200];
            snprintf(w, sizeof w, "%s-wal", g_path);
            ecrire(w, wal, wn);
        }
        size_t rn;
        ge_ds q = {0};
        ge_ds_cat(&q, "{\"op\":\"projet_ouvrir\",\"chemin\":");
        rj_write_str(&q, g_path, strlen(g_path));
        ge_ds_ch(&q, '}');
        char *r = rl_session_call(s, q.s, q.len, &rn);
        ge_ds_free(&q);
        rj v;
        if (!rj_parse(r, rn, &v, nullptr)) abort();
        free(r);
        const rj *cs = rj_get(&v, "couches");
        if (cs->k == RJ_ARR)
            for (size_t i = 0; i < cs->a.n; i++) {
                const rj *nom = rj_get(&cs->a.v[i], "nom");
                if (nom->k != RJ_STR) continue;
                static const char *const OPS[] = {"\"objets\"", "\"exporter\",\"format\":\"geojson\"",
                                                  "\"exporter\",\"format\":\"csv\"", "\"exporter\",\"format\":\"kml\"",
                                                  "\"exporter\",\"format\":\"dxf\""};
                for (size_t k = 0; k < sizeof OPS / sizeof OPS[0]; k++) {
                    ge_ds o = {0};
                    ge_ds_cat(&o, "{\"op\":");
                    ge_ds_cat(&o, OPS[k]);
                    ge_ds_cat(&o, ",\"couche\":");
                    rj_write_str(&o, nom->s.p, nom->s.n);
                    ge_ds_ch(&o, '}');
                    appel(s, o.s, o.len);
                    ge_ds_free(&o);
                }
                photo(s, nom->s.p, nom->s.n);
            }
        rj_free(&v);
        appel(s, "{\"op\":\"couches\"}", 16);
        static const char *const PIEGES[] = {"../evade", "../../evade", "a\"b", "x;DROP TABLE releve_couches", "..\\x",
                                             "x\x01", "photos/../../z", "releve_couches", "gpkg_contents"};
        for (size_t k = 0; k < sizeof PIEGES / sizeof PIEGES[0]; k++) photo(s, PIEGES[k], strlen(PIEGES[k]));
        char d[200];
        snprintf(d, sizeof d, "%s", g_dir);
        seul(d, "a");
        snprintf(d, sizeof d, "%s/a", g_dir);
        seul(d, "b");
        snprintf(d, sizeof d, "%s/a/b", g_dir);
        seul(d, "projet");
    }
    rl_session_free(s);
    return 0;
}
