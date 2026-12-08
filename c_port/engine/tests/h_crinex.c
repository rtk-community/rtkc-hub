/* Parité de gnss_engine::crinex (lot 2d). */
#include <stdlib.h>
#include <string.h>

#include "ge_test/eng.h"
#include "gnss_engine/ge_crinex.h"

static void err_out(sb_t *o, const ge_crx_error *e)
{
    sb_tok(o, "E");
    sb_u(o, e->line);
    sb_x(o, e->msg.s, e->msg.len);
    char buf[4096];
    size_t n = ge_crx_error_format(e, buf, sizeof buf);
    sb_x(o, buf, n < sizeof buf ? n : sizeof buf - 1);
}

/* Écrit le résultat ; rend faux sur une erreur propre au C. */
static bool res_out(sb_t *o, int rc, ge_string *s, ge_crx_error *e)
{
    if (rc == GC_OK) {
        sb_x(o, s->s, s->len);
        ge_string_free(s);
        return true;
    }
    if (rc == GC_ERR_DOMAIN) {
        err_out(o, e);
        ge_crx_error_free(e);
        return true;
    }
    return false;
}

static bool h_roundtrip(tr_t *in, sb_t *out)
{
    size_t tn, pn, dn, bn;
    const char *text = (const char *)tr_x(in, &tn);
    const char *prog = (const char *)tr_x(in, &pn);
    const char *date = (const char *)tr_x(in, &dn);
    const char *bad = (const char *)tr_x(in, &bn);
    if (in->err) return false;
    ge_string crx = {0}, s = {0};
    ge_crx_error e = {0};
    int rc = ge_crx_compress(text, tn, prog, pn, date, dn, &crx, &e);
    if (rc == GC_OK) {
        sb_x(out, crx.s, crx.len);
        if (!res_out(out, ge_crx_decompress(crx.s, crx.len, &s, &e), &s, &e)) return false;
        size_t full = 0;
        if (ge_crx_decompress(crx.s, crx.len, &s, &e) == GC_OK) {
            full = s.len;
            ge_string_free(&s);
        }
        ge_crx_error_free(&e);
        size_t lims[3] = {full ? full - 1 : 0, full, 100};
        for (int k = 0; k < 3; k++) {
            sb_u(out, lims[k]);
            if (!res_out(out, ge_crx_decompress_limited(crx.s, crx.len, lims[k], &s, &e), &s, &e)) return false;
        }
        ge_string_free(&crx);
        return res_out(out, ge_crx_decompress(bad, bn, &s, &e), &s, &e);
    }
    if (rc != GC_ERR_DOMAIN) return false;
    err_out(out, &e);
    ge_crx_error_free(&e);
    return res_out(out, ge_crx_decompress(text, tn, &s, &e), &s, &e);
}

static bool h_stream(tr_t *in, sb_t *out)
{
    ge_crx_compressor *c;
    if (ge_crx_compressor_new("p", 1, "d", 1, &c) != GC_OK) return false;
    size_t n = (size_t)tr_u(in);
    bool ok = !in->err;
    ge_crx_error e = {0};
    for (size_t k = 0; ok && k < n; k++) {
        size_t ln;
        const char *l = (const char *)tr_x(in, &ln);
        bool take = tr_b(in);
        if (in->err) {
            ok = false;
            break;
        }
        int rc = ge_crx_compressor_push_line(c, l, ln, &e);
        if (rc == GC_OK)
            sb_u(out, 0);
        else if (rc == GC_ERR_DOMAIN) {
            err_out(out, &e);
            ge_crx_error_free(&e);
        } else
            ok = false;
        if (take) {
            ge_string s;
            if (ge_crx_compressor_take(c, &s) != GC_OK) {
                ok = false;
                break;
            }
            sb_x(out, s.s, s.len);
            ge_string_free(&s);
        }
    }
    if (ok) {
        ge_string s = {0};
        ok = res_out(out, ge_crx_compressor_finish(c, &s, &e), &s, &e);
    }
    ge_crx_compressor_free(c);
    return ok;
}

typedef struct {
    char *s;
    size_t n, cap;
} sink_buf;

static int sink(void *ctx, const char *p, size_t n)
{
    sink_buf *b = ctx;
    if (b->n + n > b->cap) {
        size_t nc = (b->cap ? b->cap : 256);
        while (nc < b->n + n) nc *= 2;
        char *q = realloc(b->s, nc);
        if (!q) return -1;
        b->s = q;
        b->cap = nc;
    }
    memcpy(b->s + b->n, p, n);
    b->n += n;
    return 0;
}

static bool h_writer(tr_t *in, sb_t *out)
{
    sink_buf b = {0};
    ge_crx_writer *w;
    if (ge_crx_writer_new(sink, &b, "w", 1, "d", 1, &w) != GC_OK) return false;
    size_t n = (size_t)tr_u(in);
    bool ok = !in->err, failed = false;
    ge_crx_error e = {0};
    char buf[4096];
    for (size_t k = 0; ok && k < n; k++) {
        size_t cn;
        const uint8_t *ch = tr_x(in, &cn);
        if (in->err) {
            ok = false;
            break;
        }
        if (failed) continue;
        int rc = ge_crx_writer_write(w, ch, cn, &e);
        if (rc == GC_OK)
            sb_u(out, cn);
        else if (rc == GC_ERR_DOMAIN) {
            sb_tok(out, "E");
            size_t m = ge_crx_error_format(&e, buf, sizeof buf);
            sb_x(out, buf, m);
            ge_crx_error_free(&e);
            failed = true;
        } else
            ok = false;
    }
    if (ok && !failed) {
        int rc = ge_crx_writer_finish(w, &e);
        if (rc == GC_OK)
            sb_x(out, b.s, b.n);
        else if (rc == GC_ERR_DOMAIN) {
            sb_tok(out, "E");
            size_t m = ge_crx_error_format(&e, buf, sizeof buf);
            sb_x(out, buf, m);
            ge_crx_error_free(&e);
        } else
            ok = false;
    }
    ge_crx_writer_free(w);
    free(b.s);
    return ok;
}

static bool h_decompress(tr_t *in, sb_t *out)
{
    size_t n;
    const char *s = (const char *)tr_x(in, &n);
    uint64_t lim = tr_u(in);
    if (in->err) return false;
    ge_string r = {0};
    ge_crx_error e = {0};
    return res_out(out, ge_crx_decompress_limited(s, n, (size_t)lim, &r, &e), &r, &e);
}

const handler_t CRINEX_HANDLERS[] = {{"crx_roundtrip", h_roundtrip},
                                     {"crx_stream", h_stream},
                                     {"crx_writer", h_writer},
                                     {"crx_decompress", h_decompress},
                                     {nullptr, nullptr}};
