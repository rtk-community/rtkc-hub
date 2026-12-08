/* Outils internes des commandes de gnss-vrs (lot 3b). */
#define _POSIX_C_SOURCE 200809L
#include "gv_outils.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <math.h>
#include <stdckdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "gnss_codec/gc_rs.h"

void gv_ds_f(ge_ds *d, double v, int prec)
{
    char b[512];
    size_t n = gc_fmt_fixed(b, sizeof b, v, prec, 0, false);
    if (n < sizeof b) {
        ge_ds_catn(d, b, n);
        return;
    }
    char *g = malloc(n + 1);
    if (!g) {
        d->oom = true;
        return;
    }
    (void)gc_fmt_fixed(g, n + 1, v, prec, 0, false);
    ge_ds_catn(d, g, n);
    free(g);
}

void gv_ds_plus(ge_ds *d, double v, int prec)
{
    /* -0.0 s'écrit « -0.00 » (gc_fmt_fixed), NaN sans signe, +inf « +inf ». */
    if (!isnan(v) && !signbit(v)) ge_ds_ch(d, '+');
    gv_ds_f(d, v, prec);
}

void gv_ds_dbg(ge_ds *d, double v)
{
    if (isnan(v)) {
        ge_ds_cat(d, "NaN");
        return;
    }
    if (isinf(v)) {
        ge_ds_cat(d, v < 0 ? "-inf" : "inf");
        return;
    }
    double a = fabs(v);
    if (a == 0.0 || (a >= 1e-4 && a < 1e16)) {
        size_t debut = d->len;
        ge_ds_disp(d, v);
        if (d->oom) return;
        if (!memchr(d->s + debut, '.', d->len - debut)) ge_ds_cat(d, ".0");
        return;
    }
    /* Exponentielle : les chiffres les plus courts de `{}`, relus. */
    ge_ds t = {0};
    ge_ds_disp(&t, a);
    if (t.oom) {
        d->oom = true;
        ge_ds_free(&t);
        return;
    }
    size_t ent = t.len, premier = SIZE_MAX, dernier = 0, k = 0;
    char ch[64];
    size_t nch = 0;
    for (size_t i = 0; i < t.len; i++) {
        if (t.s[i] == '.') {
            ent = k;
            continue;
        }
        if (t.s[i] != '0') {
            if (premier == SIZE_MAX) premier = k;
            dernier = k;
        }
        if (premier != SIZE_MAX && nch < sizeof ch) ch[nch++] = t.s[i];
        k++;
    }
    if (ent > k) ent = k;
    ge_ds_free(&t);
    if (signbit(v)) ge_ds_ch(d, '-');
    size_t nd = dernier - premier + 1;
    ge_ds_ch(d, ch[0]);
    if (nd > 1) {
        ge_ds_ch(d, '.');
        ge_ds_catn(d, ch + 1, nd - 1);
    }
    ge_ds_ch(d, 'e');
    ge_ds_int(d, (int64_t)ent - 1 - (int64_t)premier, 0, false);
}

void gv_ds_u(ge_ds *d, uint64_t v) { ge_ds_uint(d, v, 0, false); }
void gv_ds_i(ge_ds *d, int64_t v) { ge_ds_int(d, v, 0, false); }

int gv_ds_give(ge_ds *d, ge_string *out)
{
    if (d->oom) {
        ge_ds_free(d);
        *out = (ge_string){0};
        return GC_ERR_NOMEM;
    }
    out->s = d->s;
    out->len = d->len;
    *d = (ge_ds){0};
    return GC_OK;
}

void gv_ds_move(ge_ds *d, ge_ds *src)
{
    ge_ds_free(d);
    *d = *src;
    *src = (ge_ds){0};
}

void gv_chemin_joindre(ge_ds *out, ge_sv base, ge_sv comp)
{
    out->len = 0;
    if (out->s) out->s[0] = 0;
    if (comp.n > 0 && comp.p[0] == '/') {
        ge_ds_sv(out, comp);
        return;
    }
    ge_ds_sv(out, base);
    if (base.n > 0 && base.p[base.n - 1] != '/') ge_ds_ch(out, '/');
    ge_ds_sv(out, comp);
}

bool gv_est_fichier(const char *chemin)
{
    struct stat st;
    if (!chemin || stat(chemin, &st) != 0) return false;
    return S_ISREG(st.st_mode);
}

void gv_ds_io(ge_ds *d, int errnum)
{
    ge_ds_cat(d, strerror(errnum));
    ge_ds_cat(d, " (os error ");
    ge_ds_int(d, errnum, 0, false);
    ge_ds_ch(d, ')');
}

static void err_chemin(ge_ds *err, const char *chemin, int errnum)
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
    gv_ds_io(err, errnum);
}

int gv_lire_texte(const char *chemin, ge_string *texte, ge_ds *err)
{
    if (!chemin || !texte) return GC_ERR_NULL;
    *texte = (ge_string){0};
    int fd = open(chemin, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        err_chemin(err, chemin, errno);
        return GC_ERR_DOMAIN;
    }
    uint8_t *buf = nullptr;
    size_t n = 0, cap = 0;
    for (;;) {
        if (n == cap) {
            size_t nc;
            if (ckd_mul(&nc, cap ? cap : 4096, (size_t)2)) {
                free(buf);
                close(fd);
                return GC_ERR_NOMEM;
            }
            uint8_t *g = realloc(buf, nc);
            if (!g) {
                free(buf);
                close(fd);
                return GC_ERR_NOMEM;
            }
            buf = g;
            cap = nc;
        }
        ssize_t k = read(fd, buf + n, cap - n);
        if (k < 0) {
            if (errno == EINTR) continue;
            int e = errno;
            free(buf);
            close(fd);
            err_chemin(err, chemin, e);
            return GC_ERR_DOMAIN;
        }
        if (k == 0) break;
        n += (size_t)k;
    }
    close(fd);
    size_t lcap;
    if (ckd_mul(&lcap, n, (size_t)3) || ckd_add(&lcap, lcap, (size_t)1)) {
        free(buf);
        return GC_ERR_NOMEM;
    }
    char *s = malloc(lcap);
    size_t ln = 0;
    if (!s || gc_utf8_lossy(buf, n, s, lcap, &ln) != GC_OK) {
        free(s);
        free(buf);
        return GC_ERR_NOMEM;
    }
    free(buf);
    s[ln] = 0;
    texte->s = s;
    texte->len = ln;
    return GC_OK;
}

int gv_fichier_creer(gv_fichier *f, const char *chemin, ge_ds *err)
{
    if (!f || !chemin) return GC_ERR_NULL;
    f->fd = open(chemin, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666);
    if (f->fd < 0) {
        err_chemin(err, chemin, errno);
        return GC_ERR_DOMAIN;
    }
    return GC_OK;
}

static int ecrire_tout(int fd, const char *data, size_t n)
{
    while (n > 0) {
        ssize_t k = write(fd, data, n);
        if (k < 0) {
            if (errno == EINTR) continue;
            return errno;
        }
        data += k;
        n -= (size_t)k;
    }
    return 0;
}

void gv_fichier_ecrire(gv_fichier *f, const char *data, size_t n)
{
    if (f && f->fd >= 0 && data) (void)ecrire_tout(f->fd, data, n);
}

void gv_fichier_fermer(gv_fichier *f)
{
    if (f && f->fd >= 0) {
        close(f->fd);
        f->fd = -1;
    }
}

int gv_ecrire_fichier(const char *chemin, const char *data, size_t n, ge_ds *err)
{
    gv_fichier f;
    int rc = gv_fichier_creer(&f, chemin, err);
    if (rc != GC_OK) return rc;
    int e = ecrire_tout(f.fd, data ? data : "", data ? n : 0);
    gv_fichier_fermer(&f);
    if (e) {
        err_chemin(err, chemin, e);
        return GC_ERR_DOMAIN;
    }
    return GC_OK;
}

void gv_options_free(gv_options *o)
{
    if (!o) return;
    free(o->v);
    *o = (gv_options){0};
}

int gv_options_mettre(gv_options *o, ge_sv cle, ge_sv valeur)
{
    size_t lo = 0, hi = o->n;
    while (lo < hi) {
        size_t m = lo + (hi - lo) / 2;
        int c = ge_sv_cmp(o->v[m].cle, cle);
        if (c == 0) {
            o->v[m].valeur = valeur;
            return GC_OK;
        }
        if (c < 0) lo = m + 1;
        else hi = m;
    }
    if (o->n == o->cap) {
        size_t nc = o->cap ? 2 * o->cap : 8;
        gv_option *g = realloc(o->v, nc * sizeof *g);
        if (!g) return GC_ERR_NOMEM;
        o->v = g;
        o->cap = nc;
    }
    memmove(o->v + lo + 1, o->v + lo, (o->n - lo) * sizeof *o->v);
    o->v[lo] = (gv_option){cle, valeur};
    o->n++;
    return GC_OK;
}

const ge_sv *gv_options_lire(const gv_options *o, const char *cle)
{
    ge_sv k = ge_sv_cstr(cle);
    for (size_t i = 0; o && i < o->n; i++)
        if (ge_sv_eq_sv(o->v[i].cle, k)) return &o->v[i].valeur;
    return nullptr;
}

void gv_sortie(const ge_ds *d)
{
    if (d && d->len) (void)!fwrite(d->s, 1, d->len, stdout);
}

void gv_sortie_erreur(const ge_ds *d)
{
    if (d && d->len) {
        fflush(stdout);
        (void)!fwrite(d->s, 1, d->len, stderr);
    }
}
