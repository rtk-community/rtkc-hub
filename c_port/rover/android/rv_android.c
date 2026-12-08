/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Pont Android du rover : `Bridge` de rover-android/src/lib.rs (voir rv_android.h). */
#define _POSIX_C_SOURCE 200809L
#include "rv_android.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <event2/event.h>
#include <event2/thread.h>

#include "rover/rl_releve.h"
#include "rover/rv_config.h"
#include "rover/rv_json.h"
#include "rover/rv_rt.h"

/* Tampon entre la plateforme et le cœur, dans chaque sens (octets) : `tokio::io::duplex(PIPE)`. */
#define PIPE (64 * 1024)
/* Morceaux de corrections en attente d'écriture par la plateforme ; au-delà, abandonnés. */
#define OUTBOX 256
/* Délai au-delà duquel le cœur est jugé bloqué (ms). */
#define CORE_TIMEOUT_MS 3000
/* Lecture des corrections par la plateforme (`vec![0u8; 4096]`). */
#define CHUNK 4096

/* ---- Utilitaires ------------------------------------------------------------------------- */
static int64_t mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* Échéance absolue (CLOCK_MONOTONIC) pour pthread_cond_timedwait. */
static struct timespec deadline_ts(int64_t ms_from_now)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    ts.tv_sec += (time_t)(ms_from_now / 1000);
    ts.tv_nsec += (long)(ms_from_now % 1000) * 1000000L;
    if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec++;
        ts.tv_nsec -= 1000000000L;
    }
    return ts;
}

static void cond_init_mono(pthread_cond_t *c)
{
    pthread_condattr_t a;
    if (pthread_condattr_init(&a) != 0) abort();
    if (pthread_condattr_setclock(&a, CLOCK_MONOTONIC) != 0) abort();
    if (pthread_cond_init(c, &a) != 0) abort();
    pthread_condattr_destroy(&a);
}

static void lock(pthread_mutex_t *m)
{
    if (pthread_mutex_lock(m) != 0) abort();
}

static void unlock(pthread_mutex_t *m)
{
    if (pthread_mutex_unlock(m) != 0) abort();
}

static void sleep_ms(int64_t ms)
{
    struct timespec ts = {(time_t)(ms / 1000), (long)(ms % 1000) * 1000000L};
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
    }
}

/* ---- Préparation commune (une fois) ------------------------------------------------------ */
static pthread_once_t g_once = PTHREAD_ONCE_INIT;
static bool g_ready;

static void init_once(void)
{
    /* Appels de la boucle depuis d'autres fils (event_base_once) ; aucun journal (le pont Rust
     * n'installe pas d'abonné tracing) ; grilles du relevé chargées une fois pour toutes, avant
     * tout partage entre le fil du cœur et ceux de l'application. */
    if (evthread_use_pthreads() != 0) return;
    rv_log_set_level(0);
    (void)rl_raf20();
    (void)rl_rac23();
    g_ready = true;
}

/* ---- Dernière erreur --------------------------------------------------------------------- */
static pthread_mutex_t g_err_mu = PTHREAD_MUTEX_INITIALIZER;
static char *g_err;
static size_t g_err_n;

void rva_set_error(const char *msg, size_t n)
{
    char *c = rv_xstrndup(msg, n);
    lock(&g_err_mu);
    free(g_err);
    g_err = c;
    g_err_n = n;
    unlock(&g_err_mu);
}

char *rva_last_error(size_t *len)
{
    lock(&g_err_mu);
    char *c = rv_xstrndup(g_err ? g_err : "", g_err ? g_err_n : 0);
    *len = g_err ? g_err_n : 0;
    unlock(&g_err_mu);
    return c;
}

/* ---- File des corrections (`sync_channel(OUTBOX)`) ----------------------------------------- */
typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    uint8_t *chunk[OUTBOX];
    size_t len[OUTBOX];
    size_t head, n;
    bool disconnected; /* plus d'écrivain (le fil de lecture est fini) */
    bool closed;       /* plus de lecteur (Receiver lâché) */
    int refs;
} outbox;

static outbox *outbox_new(void)
{
    outbox *o = rv_xmalloc(sizeof *o);
    memset(o, 0, sizeof *o);
    if (pthread_mutex_init(&o->mu, nullptr) != 0) abort();
    cond_init_mono(&o->cv);
    o->refs = 2; /* fil de lecture et pont */
    return o;
}

static void outbox_unref(outbox *o)
{
    lock(&o->mu);
    int r = --o->refs;
    unlock(&o->mu);
    if (r) return;
    for (size_t i = 0; i < o->n; i++) free(o->chunk[(o->head + i) % OUTBOX]);
    pthread_mutex_destroy(&o->mu);
    pthread_cond_destroy(&o->cv);
    free(o);
}

/* ---- Pont --------------------------------------------------------------------------------- */
struct rva_bridge {
    struct event_base *base;
    pthread_t loop;
    rv_rover *rover;
    /* appels portés sur la boucle, liaison reprise par le cœur */
    pthread_mutex_t mu;
    pthread_cond_t cv;
    uint64_t slot_seq;
    /* `writer` : côté plateforme écrit par feed (-1 : aucune liaison) */
    pthread_mutex_t wmu;
    int wfd;
    /* `outbox` (tenu pendant toute l'attente de drain, comme le Mutex du Rust) */
    pthread_mutex_t omu;
    outbox *ob;
    /* `reader` */
    pthread_mutex_t rmu;
    bool has_reader;
    pthread_t reader;
    int rfd;
    _Atomic uint64_t dropped;
};

typedef struct {
    rva_bridge *b;
    void (*fn)(void *arg);
    void *arg;
    bool done;
} job;

static void run_job(evutil_socket_t fd, short what, void *arg)
{
    (void)fd;
    (void)what;
    job *j = arg;
    j->fn(j->arg);
    lock(&j->b->mu);
    j->done = true;
    pthread_cond_broadcast(&j->b->cv);
    unlock(&j->b->mu);
}

/* Exécute fn(arg) sur le fil de la boucle et l'attend. */
static void on_loop(rva_bridge *b, void (*fn)(void *), void *arg)
{
    job j = {b, fn, arg, false};
    struct timeval zero = {0, 0};
    if (event_base_once(b->base, -1, EV_TIMEOUT, run_job, &j, &zero) != 0) abort();
    lock(&b->mu);
    while (!j.done)
        if (pthread_cond_wait(&b->cv, &b->mu) != 0) abort();
    unlock(&b->mu);
}

static void *loop_main(void *arg)
{
    rva_bridge *b = arg;
    (void)event_base_loop(b->base, EVLOOP_NO_EXIT_ON_EMPTY);
    return nullptr;
}

typedef struct {
    rva_bridge *b;
    const rv_config *c;
    const char *dir;
    ge_ds *err;
} start_args;

static void start_job(void *arg)
{
    start_args *a = arg;
    a->b->rover = rv_rover_start(a->b->base, a->c, a->dir, "liaison de l'application", a->err);
}

static void free_job(void *arg)
{
    rva_bridge *b = arg;
    rv_rover_free(b->rover);
    b->rover = nullptr;
}

static void break_job(void *arg)
{
    rva_bridge *b = arg;
    if (event_base_loopbreak(b->base) != 0) abort();
}

static void bridge_free(rva_bridge *b)
{
    pthread_mutex_destroy(&b->mu);
    pthread_cond_destroy(&b->cv);
    pthread_mutex_destroy(&b->wmu);
    pthread_mutex_destroy(&b->omu);
    pthread_mutex_destroy(&b->rmu);
    free(b);
}

/* Fin du fil du cœur : boucle arrêtée et rejointe, base libérée. */
static void loop_end(rva_bridge *b)
{
    on_loop(b, break_job, b);
    if (pthread_join(b->loop, nullptr) != 0) abort();
    event_base_free(b->base);
}

rva_bridge *rva_start(const char *config_json, size_t n, const char *dir, ge_ds *err)
{
    if (pthread_once(&g_once, init_once) != 0 || !g_ready) {
        ge_ds_cat(err, "moteur asynchrone");
        return nullptr;
    }
    rj v;
    ge_ds perr = {0};
    if (!rj_parse(config_json, n, &v, &perr)) {
        ge_ds_cat(err, "configuration JSON illisible: ");
        ge_ds_catn(err, perr.s ? perr.s : "", perr.len);
        ge_ds_free(&perr);
        return nullptr;
    }
    if (v.k != RJ_OBJ) {
        rj_free(&v);
        ge_ds_cat(err, "configuration : objet JSON attendu");
        return nullptr;
    }
    /* La section est obligatoire dans `rover.toml` ; ici elle ne sert qu'à la validation. */
    bool has_receiver = false;
    for (size_t i = 0; i < v.o.n; i++)
        if (v.o.kv[i].kn == 8 && !memcmp(v.o.kv[i].k, "receiver", 8)) has_receiver = true;
    if (!has_receiver) {
        rj r = rj_obj();
        rj_set(&r, "kind", rj_str("tcp"));
        rj_set(&r, "address", rj_str("plateforme:0"));
        rj_set(&v, "receiver", r);
    }
    rv_config c;
    ge_ds cerr = {0};
    bool ok = rv_config_from_json(&v, &c, &cerr);
    rj_free(&v);
    if (!ok) {
        ge_ds_cat(err, "configuration du rover: ");
        ge_ds_catn(err, cerr.s ? cerr.s : "", cerr.len);
        ge_ds_free(&cerr);
        return nullptr;
    }
    rva_bridge *b = rv_xmalloc(sizeof *b);
    memset(b, 0, sizeof *b);
    b->wfd = -1;
    b->rfd = -1;
    if (pthread_mutex_init(&b->mu, nullptr) != 0 || pthread_mutex_init(&b->wmu, nullptr) != 0 ||
        pthread_mutex_init(&b->omu, nullptr) != 0 || pthread_mutex_init(&b->rmu, nullptr) != 0)
        abort();
    if (pthread_cond_init(&b->cv, nullptr) != 0) abort();
    b->base = event_base_new();
    if (!b->base || evthread_make_base_notifiable(b->base) != 0) {
        if (b->base) event_base_free(b->base);
        bridge_free(b);
        rv_config_free(&c);
        ge_ds_cat(err, "moteur asynchrone");
        return nullptr;
    }
    if (pthread_create(&b->loop, nullptr, loop_main, b) != 0) {
        event_base_free(b->base);
        bridge_free(b);
        rv_config_free(&c);
        ge_ds_cat(err, "moteur asynchrone");
        return nullptr;
    }
    ge_ds serr = {0};
    start_args a = {b, &c, dir, &serr};
    on_loop(b, start_job, &a);
    rv_config_free(&c);
    if (!b->rover) {
        rv_err_alt(&serr);
        ge_ds_catn(err, serr.s ? serr.s : "", serr.len);
        ge_ds_free(&serr);
        on_loop(b, free_job, b);
        loop_end(b);
        bridge_free(b);
        return nullptr;
    }
    ge_ds_free(&serr);
    return b;
}

/* ---- Liaison ------------------------------------------------------------------------------ */
typedef struct {
    rva_bridge *b;
    int fd;
    outbox *ob;
} reader_args;

static void *reader_main(void *arg)
{
    reader_args *a = arg;
    uint8_t buf[CHUNK];
    for (;;) {
        struct pollfd pf = {a->fd, POLLIN, 0};
        if (poll(&pf, 1, -1) < 0) {
            if (errno == EINTR) continue;
            break;
        }
        ssize_t k = read(a->fd, buf, sizeof buf);
        if (k < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) continue;
        if (k <= 0) break;
        outbox *o = a->ob;
        lock(&o->mu);
        if (o->closed) {
            unlock(&o->mu);
            break;
        }
        if (o->n >= OUTBOX) {
            unlock(&o->mu);
            atomic_fetch_add_explicit(&a->b->dropped, (uint64_t)k, memory_order_relaxed);
            continue;
        }
        uint8_t *c = rv_xmalloc((size_t)k);
        memcpy(c, buf, (size_t)k);
        size_t at = (o->head + o->n) % OUTBOX;
        o->chunk[at] = c;
        o->len[at] = (size_t)k;
        o->n++;
        pthread_cond_broadcast(&o->cv);
        unlock(&o->mu);
    }
    lock(&a->ob->mu);
    a->ob->disconnected = true;
    pthread_cond_broadcast(&a->ob->cv);
    unlock(&a->ob->mu);
    outbox_unref(a->ob);
    free(a);
    return nullptr;
}

void rva_detach(rva_bridge *b)
{
    /* writer, puis outbox (attend un drain en cours), puis le fil de lecture (abort) : le côté
     * plateforme est alors fermé et le cœur voit la fin du flux. */
    lock(&b->wmu);
    b->wfd = -1;
    unlock(&b->wmu);
    lock(&b->omu);
    outbox *o = b->ob;
    b->ob = nullptr;
    unlock(&b->omu);
    if (o) {
        lock(&o->mu);
        o->closed = true;
        unlock(&o->mu);
        outbox_unref(o);
    }
    lock(&b->rmu);
    if (b->has_reader) {
        (void)shutdown(b->rfd, SHUT_RDWR); /* réveille la lecture ; le cœur lit la fin du flux */
        if (pthread_join(b->reader, nullptr) != 0) abort();
        (void)close(b->rfd); /* sans suite possible */
        b->has_reader = false;
        b->rfd = -1;
    }
    unlock(&b->rmu);
}

typedef struct {
    rva_bridge *b;
    int fd;
    bool accepted;
    uint64_t seq;
} offer_args;

static void slot_taken(void *ctx)
{
    rva_bridge *b = ctx;
    lock(&b->mu);
    b->slot_seq++;
    pthread_cond_broadcast(&b->cv);
    unlock(&b->mu);
}

static void offer_job(void *arg)
{
    offer_args *a = arg;
    lock(&a->b->mu);
    a->seq = a->b->slot_seq;
    unlock(&a->b->mu);
    a->accepted = rv_link_offer_fd(rv_rover_shared(a->b->rover), a->fd, slot_taken, a->b);
}

bool rva_attach(rva_bridge *b, ge_ds *err)
{
    rva_detach(b);
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) {
        rv_io_error(err, errno);
        return false;
    }
    int core = sv[0], plat = sv[1];
    /* Capacité voisine du duplex de tokio (le noyau double la valeur demandée). */
    int half = PIPE / 2;
    if (setsockopt(plat, SOL_SOCKET, SO_SNDBUF, &half, sizeof half) != 0 ||
        setsockopt(core, SOL_SOCKET, SO_SNDBUF, &half, sizeof half) != 0) {
        rv_io_error(err, errno);
        (void)close(core);
        (void)close(plat);
        return false;
    }
    for (int k = 0; k < 2; k++) {
        int fl = fcntl(sv[k], F_GETFL);
        if (fl < 0 || fcntl(sv[k], F_SETFL, fl | O_NONBLOCK) != 0 || fcntl(sv[k], F_SETFD, FD_CLOEXEC) != 0) {
            rv_io_error(err, errno);
            (void)close(core);
            (void)close(plat);
            return false;
        }
    }
    outbox *o = outbox_new();
    reader_args *ra = rv_xmalloc(sizeof *ra);
    *ra = (reader_args){b, plat, o};
    pthread_t th;
    if (pthread_create(&th, nullptr, reader_main, ra) != 0) {
        free(ra);
        outbox_unref(o);
        outbox_unref(o);
        (void)close(core);
        (void)close(plat);
        ge_ds_cat(err, "le cœur n'a pas repris la liaison");
        return false;
    }
    /* `offer` (canal d'une place), 3 s au plus */
    int64_t end = mono_ms() + CORE_TIMEOUT_MS;
    offer_args a = {b, core, false, 0};
    for (;;) {
        on_loop(b, offer_job, &a);
        if (a.accepted) break;
        int64_t left = end - mono_ms();
        if (left <= 0) break;
        struct timespec ts = deadline_ts(left);
        lock(&b->mu);
        while (b->slot_seq == a.seq) {
            int r = pthread_cond_timedwait(&b->cv, &b->mu, &ts);
            if (r == ETIMEDOUT) break;
            if (r != 0) abort();
        }
        unlock(&b->mu);
    }
    if (!a.accepted) {
        /* l'offre est abandonnée : le côté cœur se ferme, le fil de lecture voit la fin */
        (void)close(core);
        if (pthread_join(th, nullptr) != 0) abort();
        lock(&o->mu);
        o->closed = true;
        unlock(&o->mu);
        outbox_unref(o);
        (void)close(plat);
        ge_ds_cat(err, "le cœur n'a pas repris la liaison");
        return false;
    }
    lock(&b->wmu);
    b->wfd = plat;
    unlock(&b->wmu);
    lock(&b->omu);
    b->ob = o;
    unlock(&b->omu);
    lock(&b->rmu);
    b->reader = th;
    b->rfd = plat;
    b->has_reader = true;
    unlock(&b->rmu);
    return true;
}

bool rva_feed(rva_bridge *b, const uint8_t *p, size_t n, ge_ds *err)
{
    lock(&b->wmu);
    if (b->wfd < 0) {
        unlock(&b->wmu);
        ge_ds_cat(err, "aucune liaison");
        return false;
    }
    int64_t end = mono_ms() + CORE_TIMEOUT_MS;
    size_t done = 0;
    while (done < n) {
        ssize_t k = send(b->wfd, p + done, n - done, MSG_NOSIGNAL);
        if (k > 0) {
            done += (size_t)k;
            continue;
        }
        if (k < 0 && errno == EINTR) continue;
        if (k < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            int64_t left = end - mono_ms();
            if (left <= 0) {
                unlock(&b->wmu);
                ge_ds_cat(err, "cœur saturé");
                return false;
            }
            struct pollfd pf = {b->wfd, POLLOUT, 0};
            if (poll(&pf, 1, (int)left) < 0 && errno != EINTR) {
                int e = errno;
                unlock(&b->wmu);
                rv_io_error(err, e);
                return false;
            }
            continue;
        }
        int e = errno;
        unlock(&b->wmu);
        /* DuplexStream : l'autre bout fermé rend `io::ErrorKind::BrokenPipe` (« broken pipe ») */
        if (e == EPIPE || e == ECONNRESET)
            ge_ds_cat(err, "broken pipe");
        else
            rv_io_error(err, e);
        return false;
    }
    unlock(&b->wmu);
    return true;
}

bool rva_drain(rva_bridge *b, int64_t timeout_ms, uint8_t **out, size_t *n)
{
    *out = nullptr;
    *n = 0;
    lock(&b->omu);
    outbox *o = b->ob;
    if (!o) {
        unlock(&b->omu);
        sleep_ms(timeout_ms);
        return false;
    }
    struct timespec ts = deadline_ts(timeout_ms);
    lock(&o->mu);
    while (o->n == 0 && !o->disconnected) {
        int r = pthread_cond_timedwait(&o->cv, &o->mu, &ts);
        if (r == ETIMEDOUT) break;
        if (r != 0) abort();
    }
    if (o->n == 0) {
        unlock(&o->mu);
        unlock(&b->omu);
        return false;
    }
    ge_ds v = {0};
    do {
        size_t at = o->head;
        ge_ds_catn(&v, (const char *)o->chunk[at], o->len[at]);
        free(o->chunk[at]);
        o->head = (o->head + 1) % OUTBOX;
        o->n--;
    } while (v.len < 16 * 1024 && o->n > 0);
    unlock(&o->mu);
    unlock(&b->omu);
    *out = (uint8_t *)rv_ds_take(&v, n);
    return true;
}

typedef struct {
    rva_bridge *b;
    bool status;
    rj v;
} json_args;

/* L'état du cœur est lu sur sa boucle ; la partie « platform » sur le fil de l'appelant (le
 * verrou de `writer` peut être tenu par un feed qui attend le cœur). */
static void json_job(void *arg)
{
    json_args *a = arg;
    rv_shared *s = rv_rover_shared(a->b->rover);
    a->v = a->status ? rv_shared_status(s) : rv_shared_position(s);
}

char *rva_status(rva_bridge *b)
{
    json_args a = {b, true, rj_null()};
    on_loop(b, json_job, &a);
    lock(&b->wmu);
    bool attached = b->wfd >= 0;
    unlock(&b->wmu);
    rj p = rj_obj();
    rj_set(&p, "attached", rj_bool(attached));
    rj_set(&p, "corrections_dropped_bytes", rj_u64(atomic_load_explicit(&b->dropped, memory_order_relaxed)));
    rj_set(&a.v, "platform", p);
    char *out = rj_to_string(&a.v, nullptr);
    rj_free(&a.v);
    return out;
}

char *rva_position(rva_bridge *b)
{
    json_args a = {b, false, rj_null()};
    on_loop(b, json_job, &a);
    char *out = rj_to_string(&a.v, nullptr);
    rj_free(&a.v);
    return out;
}

void rva_stop(rva_bridge *b)
{
    rva_detach(b);
    on_loop(b, free_job, b);
    loop_end(b);
    bridge_free(b);
}

/* ---- Relevé ------------------------------------------------------------------------------- */
static pthread_mutex_t g_rel_mu = PTHREAD_MUTEX_INITIALIZER;
static rl_session *g_rel;

char *rva_releve(const char *req, size_t n, size_t *len)
{
    (void)pthread_once(&g_once, init_once);
    lock(&g_rel_mu);
    if (!g_rel) g_rel = rl_session_new();
    char *r = rl_session_call(g_rel, req, n, len);
    unlock(&g_rel_mu);
    return r;
}

void rva_shutdown(void)
{
    lock(&g_rel_mu);
    if (g_rel) rl_session_free(g_rel);
    g_rel = nullptr;
    unlock(&g_rel_mu);
    lock(&g_err_mu);
    free(g_err);
    g_err = nullptr;
    g_err_n = 0;
    unlock(&g_err_mu);
    rl_grids_release();
    libevent_global_shutdown();
}

/* ---- UTF-8 modifié de Java ------------------------------------------------------------------ */
static size_t utf8_width(uint8_t b)
{
    if (b < 0x80) return 1;
    if (b >= 0xC2 && b <= 0xDF) return 2;
    if (b >= 0xE0 && b <= 0xEF) return 3;
    if (b >= 0xF0 && b <= 0xF4) return 4;
    return 0;
}

/* Longueur d'une séquence UTF-8 valide en p (0 si invalide), et longueur de la plus longue
 * sous-partie valide (`String::from_utf8_lossy` : une U+FFFD par sous-partie). */
static size_t utf8_seq(const uint8_t *p, size_t n, size_t *bad)
{
    uint8_t c = p[0];
    size_t w = utf8_width(c);
    *bad = 1;
    if (w == 1) return 1;
    if (w == 0) return 0;
    uint8_t lo = 0x80, hi = 0xBF;
    if (c == 0xE0) lo = 0xA0;
    else if (c == 0xED) hi = 0x9F;
    else if (c == 0xF0) lo = 0x90;
    else if (c == 0xF4) hi = 0x8F;
    size_t i = 1;
    for (; i < w; i++) {
        if (i >= n) return 0;
        uint8_t x = p[i];
        if (i == 1 ? (x < lo || x > hi) : (x < 0x80 || x > 0xBF)) return 0;
        *bad = i + 1;
    }
    return w;
}

static bool utf8_valid(const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n;) {
        size_t bad, w = utf8_seq(p + i, n - i, &bad);
        if (!w) return false;
        i += w;
    }
    return true;
}

static void utf8_lossy(const uint8_t *p, size_t n, ge_ds *out)
{
    for (size_t i = 0; i < n;) {
        size_t bad, w = utf8_seq(p + i, n - i, &bad);
        if (w) {
            ge_ds_catn(out, (const char *)p + i, w);
            i += w;
        } else {
            ge_ds_cat(out, "\xEF\xBF\xBD");
            i += bad;
        }
    }
}

/* cesu8::decode_from_iter (variante Java) : faux si invalide. */
static bool java_decode(const uint8_t *p, size_t n, ge_ds *out)
{
    size_t i = 0;
#define NEXT(v)                    \
    do {                           \
        if (i >= n) return false;  \
        (v) = p[i++];              \
    } while (0)
#define CONT(v)                               \
    do {                                      \
        NEXT(v);                              \
        if (((v) & 0xC0) != 0x80) return false; \
    } while (0)
    while (i < n) {
        uint8_t first = p[i++];
        if (first == 0) return false;
        if (first < 128) {
            ge_ds_ch(out, (char)first);
            continue;
        }
        if (first == 0xC0) {
            uint8_t x;
            NEXT(x);
            if (x != 0x80) return false;
            ge_ds_ch(out, 0);
            continue;
        }
        size_t w = utf8_width(first);
        uint8_t second, third;
        CONT(second);
        if (w == 2) {
            ge_ds_ch(out, (char)first);
            ge_ds_ch(out, (char)second);
            continue;
        }
        if (w != 3) return false;
        CONT(third);
        if ((first == 0xE0 && second >= 0xA0) || (first >= 0xE1 && first <= 0xEC) ||
            (first == 0xED && second <= 0x9F) || first >= 0xEE) {
            ge_ds_ch(out, (char)first);
            ge_ds_ch(out, (char)second);
            ge_ds_ch(out, (char)third);
        } else if (first == 0xED && second >= 0xA0 && second <= 0xAF) {
            uint8_t fourth, fifth, sixth;
            NEXT(fourth);
            if (fourth != 0xED) return false;
            CONT(fifth);
            if (fifth < 0xB0 || fifth > 0xBF) return false;
            CONT(sixth);
            uint32_t s1 = 0xD000u | (uint32_t)(second & 0x3F) << 6 | (third & 0x3F);
            uint32_t s2 = 0xD000u | (uint32_t)(fifth & 0x3F) << 6 | (sixth & 0x3F);
            uint32_t c = 0x10000 + (((s1 - 0xD800) << 10) | (s2 - 0xDC00));
            ge_ds_ch(out, (char)(0xF0 | (c >> 18)));
            ge_ds_ch(out, (char)(0x80 | ((c >> 12) & 0x3F)));
            ge_ds_ch(out, (char)(0x80 | ((c >> 6) & 0x3F)));
            ge_ds_ch(out, (char)(0x80 | (c & 0x3F)));
        } else
            return false;
    }
#undef NEXT
#undef CONT
    return true;
}

void rva_from_mutf8(const char *p, size_t n, ge_ds *out)
{
    const uint8_t *u = (const uint8_t *)p;
    if (utf8_valid(u, n)) {
        ge_ds_catn(out, p, n);
        return;
    }
    ge_ds d = {0};
    if (java_decode(u, n, &d))
        ge_ds_catn(out, d.s ? d.s : "", d.len);
    else
        utf8_lossy(u, n, out);
    ge_ds_free(&d);
}

void rva_to_mutf8(const char *p, size_t n, ge_ds *out)
{
    const uint8_t *u = (const uint8_t *)p;
    for (size_t i = 0; i < n;) {
        uint8_t b = u[i];
        if (b == 0) {
            ge_ds_cat(out, "\xC0\x80");
            i++;
        } else if (b < 0x80) {
            ge_ds_ch(out, (char)b);
            i++;
        } else {
            size_t w = utf8_width(b);
            if (w == 0 || i + w > n) w = 1; /* jamais : la chaîne vient d'un String valide */
            if (w != 4) {
                ge_ds_catn(out, p + i, w);
            } else {
                uint32_t c = (uint32_t)(b & 0x07) << 18 | (uint32_t)(u[i + 1] & 0x3F) << 12 |
                             (uint32_t)(u[i + 2] & 0x3F) << 6 | (u[i + 3] & 0x3F);
                c -= 0x10000;
                uint32_t s[2] = {0xD800 | (c >> 10), 0xDC00 | (c & 0x3FF)};
                for (int k = 0; k < 2; k++) {
                    ge_ds_ch(out, (char)(0xE0 | (s[k] >> 12)));
                    ge_ds_ch(out, (char)(0x80 | ((s[k] >> 6) & 0x3F)));
                    ge_ds_ch(out, (char)(0x80 | (s[k] & 0x3F)));
                }
            }
            i += w;
        }
    }
}
