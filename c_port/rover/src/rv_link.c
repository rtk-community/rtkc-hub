/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* rover-core : link.rs et transport.rs (voir rv_rt.h). Une session à la fois : ouverture (TCP
 * ou port série termios), lecture et démultiplexage, écriture des corrections (trames RTCM3
 * valides seulement, ou GPS_RTCM_DATA vers un pilote MAVLink), reprise de 1 à 10 s. */
#define _POSIX_C_SOURCE 200809L
#include "rover/rv_rt.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

#include <event2/buffer.h>
#include <event2/bufferevent.h>

#include "rover/rv_mavlink.h"
#include "rover/rv_nmea.h"

#define READ_TIMEOUT_S 30
#define WRITE_TIMEOUT_S 5
#define MAX_SENTENCE_KINDS 64

typedef struct {
    uint8_t *p;
    size_t n;
} frame_t;

struct rv_link {
    rv_shared *s;
    rv_receiver r;
    char *label;
    bool mavlink;
    uint32_t wanted;
    /* session */
    struct bufferevent *bev;
    rv_demux demux;
    rv_mav_parser parser;
    rv_mav_sender sender;
    struct event *heartbeat, *retry;
    int64_t started_ms;
    int wait_s;
    size_t pending; /* trames écrites non encore parties */
    /* file `rtcm_tx` pendant les coupures */
    frame_t queue[RV_RTCM_QUEUE];
    size_t nq;
    bool connecting;
    /* liaison fournie par la plateforme (OfferedLinks) : canal d'une place */
    bool offered, waiting;
    int slot_fd;
    rv_slot_fn taken;
    void *taken_ctx;
};

static void link_open(rv_link *l);

static void set_state(rv_link *l, const char *st) { l->s->link.state = st; }

static void session_end(rv_link *l, const char *msg)
{
    if (l->bev) {
        bufferevent_free(l->bev);
        l->bev = nullptr;
    }
    if (l->heartbeat) {
        event_free(l->heartbeat);
        l->heartbeat = nullptr;
    }
    rv_demux_free(&l->demux);
    l->s->osnma.present = false;
    rv_mav_parser_free(&l->parser);
    rv_log(RV_WARN, "rover_core::link", "récepteur (%s) : %s", l->label, msg);
    l->s->link.state = "error";
    l->s->link.connected_since_ms.has = false;
    rv_set_str(&l->s->link.last_error, msg);
    if (rv_mono_ms() - l->started_ms > 60000) l->wait_s = 1;
    struct timeval tv = {l->wait_s, 0};
    evtimer_add(l->retry, &tv);
    l->wait_s = l->wait_s * 2 < 10 ? l->wait_s * 2 : 10;
}

static void retry_cb(evutil_socket_t fd, short what, void *arg)
{
    (void)fd;
    (void)what;
    link_open(arg);
}

/* handle_bytes */
static void handle_bytes(rv_link *l, const uint8_t *data, size_t n, bool with_tap)
{
    rv_shared *s = l->s;
    int64_t now = rv_now_ms();
    rv_items items = {0};
    rv_demux_push(&l->demux, data, n, &items);
    if (with_tap && s->has_tap) {
        if (s->tap_raw)
            rv_bus_send(&s->tap, data, n);
        else
            for (size_t i = 0; i < items.n; i++)
                if (items.v[i].k == RV_ITEM_RTCM) rv_bus_send(&s->tap, items.v[i].data, items.v[i].len);
    }
    uint64_t epochs = 0;
    char **kinds = rv_xmalloc((items.n + 1) * sizeof *kinds);
    size_t nk = 0;
    for (size_t i = 0; i < items.n; i++) {
        if (items.v[i].osnma.present) {
            s->osnma = items.v[i].osnma;
            s->osnma_received_mono_ms = rv_mono_ms();
        }
        if (items.v[i].k != RV_ITEM_NMEA) continue;
        rv_sentence st;
        if (rv_parse_sentence((const char *)items.v[i].data, items.v[i].len, &st) == RV_NMEA_OK) {
            kinds[nk++] = rv_xstrndup(st.kind.p, st.kind.n);
            if (rv_fix_push(&s->fix, &st, now)) epochs++;
            rv_sentence_free(&st);
        }
        uint8_t *out = rv_xmalloc(items.v[i].len + 2);
        memcpy(out, items.v[i].data, items.v[i].len);
        out[items.v[i].len] = '\r';
        out[items.v[i].len + 1] = '\n';
        rv_bus_send(&s->nmea, out, items.v[i].len + 2);
        free(out);
    }
    rv_items_free(&items);
    s->link.bytes_in += n;
    s->link.last_data_ms = (rv_oi){true, now};
    s->link.demux = l->demux.stats;
    if (nk) s->link.last_sentence_ms = (rv_oi){true, now};
    for (size_t k = 0; k < nk; k++) {
        const rj *cur = rj_get(&s->link.sentences, kinds[k]);
        uint64_t c = 0;
        bool present = rj_as_u64(cur, &c);
        if (s->link.sentences.o.n < MAX_SENTENCE_KINDS || present) rj_set(&s->link.sentences, kinds[k], rj_u64(c + 1));
        free(kinds[k]);
    }
    free(kinds);
    if (epochs) {
        s->epoch += epochs;
        rv_bus_signal(&s->epochs);
    }
}

static void read_cb(struct bufferevent *bev, void *arg)
{
    rv_link *l = arg;
    struct evbuffer *in = bufferevent_get_input(bev);
    uint8_t buf[4096];
    for (;;) {
        int n = evbuffer_remove(in, buf, sizeof buf);
        if (n <= 0) break;
        if (!l->mavlink) {
            handle_bytes(l, buf, (size_t)n, true);
            continue;
        }
        int64_t now = rv_now_ms();
        rv_mav_frames fr = {0};
        rv_mav_parser_push(&l->parser, buf, (size_t)n, &fr);
        ge_ds text = {0};
        for (size_t i = 0; i < fr.n; i++)
            if (fr.v[i].msg_id == l->wanted) {
                rv_gps_raw g;
                rv_decode_gps_raw(fr.v[i].payload, fr.v[i].len, &g);
                (void)rv_to_nmea(&g, now, &text);
            }
        if (text.len) handle_bytes(l, (const uint8_t *)text.s, text.len, false);
        ge_ds_free(&text);
        rv_link_status *ls = &l->s->link;
        ls->bytes_in += (uint64_t)n;
        ls->last_data_ms = (rv_oi){true, now};
        ls->has_mavlink = true;
        ls->mav_frames = l->parser.frames;
        ls->mav_unknown = l->parser.unknown;
        ls->mav_bad_crc = l->parser.bad_crc;
        ls->mav_dropped = l->parser.dropped_bytes;
        ls->has_autopilot = fr.n > 0;
        if (fr.n) ls->autopilot_system = fr.v[0].system_id;
        rv_mav_frames_free(&fr);
        if (!l->bev) return;
    }
}

static void write_cb(struct bufferevent *bev, void *arg)
{
    (void)bev;
    rv_link *l = arg;
    l->pending = 0;
}

static void event_cb(struct bufferevent *bev, short what, void *arg)
{
    (void)bev;
    rv_link *l = arg;
    if (what & BEV_EVENT_EOF) {
        session_end(l, "fin de flux");
        return;
    }
    if (what & BEV_EVENT_TIMEOUT) {
        if (what & BEV_EVENT_READING)
            session_end(l, "aucune donnée depuis 30 s");
        else
            session_end(l, l->mavlink ? "écriture mavlink : délai dépassé" : "écriture des corrections : délai dépassé");
        return;
    }
    if (what & BEV_EVENT_ERROR) {
        int e = EVUTIL_SOCKET_ERROR();
        ge_ds d = {0};
        ge_ds_cat(&d, (what & BEV_EVENT_WRITING) ? (l->mavlink ? "écriture mavlink : " : "écriture des corrections : ")
                                                   : "lecture : ");
        rv_io_error(&d, e);
        char *m = rv_ds_take(&d, nullptr);
        session_end(l, m);
        free(m);
    }
}

static void heartbeat_cb(evutil_socket_t fd, short what, void *arg)
{
    (void)fd;
    (void)what;
    rv_link *l = arg;
    if (!l->bev) return;
    ge_ds d = {0};
    rv_mav_heartbeat(&l->sender, &d);
    bufferevent_write(l->bev, d.s, d.len);
    ge_ds_free(&d);
}

static void session_start(rv_link *l, int fd)
{
    rv_shared *s = l->s;
    rv_log(RV_INFO, "rover_core::link", "récepteur : liaison %s ouverte", l->label);
    uint64_t stale = l->nq;
    for (size_t i = 0; i < l->nq; i++) free(l->queue[i].p);
    l->nq = 0;
    s->link.state = "connected";
    s->osnma.present = false;
    s->link.connected_since_ms = (rv_oi){true, rv_now_ms()};
    s->link.sessions++;
    if (stale) s->corr.frames_dropped += stale;
    rv_demux_init(&l->demux);
    rv_mav_parser_init(&l->parser);
    l->pending = 0;
    l->bev = bufferevent_socket_new(s->base, fd, BEV_OPT_CLOSE_ON_FREE);
    bufferevent_setcb(l->bev, read_cb, write_cb, event_cb, l);
    struct timeval rt = {READ_TIMEOUT_S, 0}, wt = {WRITE_TIMEOUT_S, 0};
    bufferevent_set_timeouts(l->bev, &rt, &wt);
    bufferevent_enable(l->bev, EV_READ | EV_WRITE);
    if (l->mavlink) {
        rv_mav_sender_init(&l->sender, l->r.system_id, l->r.component_id);
        ge_ds d = {0};
        rv_mav_heartbeat(&l->sender, &d);
        rv_mav_set_message_interval(&l->sender, l->r.target_system, 1, l->wanted, 1000000, &d);
        bufferevent_write(l->bev, d.s, d.len);
        ge_ds_free(&d);
        l->heartbeat = event_new(s->base, -1, EV_PERSIST, heartbeat_cb, l);
        struct timeval one = {1, 0};
        event_add(l->heartbeat, &one);
    }
}

static void tcp_connected(void *arg, int fd, const char *err)
{
    rv_link *l = arg;
    l->connecting = false;
    if (fd < 0) {
        ge_ds d = {0};
        ge_ds_cat(&d, "ouverture impossible : ");
        ge_ds_cat(&d, err);
        char *m = rv_ds_take(&d, nullptr);
        session_end(l, m);
        free(m);
        return;
    }
    session_start(l, fd);
}

static speed_t speed_of(uint32_t baud, bool *ok)
{
    *ok = true;
    switch (baud) {
    case 1200: return B1200;
    case 2400: return B2400;
    case 4800: return B4800;
    case 9600: return B9600;
    case 19200: return B19200;
    case 38400: return B38400;
    case 57600: return B57600;
    case 115200: return B115200;
    case 230400: return B230400;
#ifdef B460800
    case 460800: return B460800;
#endif
#ifdef B921600
    case 921600: return B921600;
#endif
    default: *ok = false; return B0;
    }
}

static int open_serial(const char *dev, uint32_t baud, ge_ds *err)
{
    int fd = open(dev, O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        ge_ds_cat(err, strerror(errno));
        return -1;
    }
    struct termios t;
    bool ok;
    speed_t sp = speed_of(baud, &ok);
    if (tcgetattr(fd, &t) < 0 || !ok) {
        ge_ds_cat(err, ok ? strerror(errno) : "débit non pris en charge");
        close(fd);
        return -1;
    }
    t.c_iflag &= ~(tcflag_t)(IGNBRK | BRKINT | PARMRK | ISTRIP | INLCR | IGNCR | ICRNL | IXON | IXOFF | IXANY);
    t.c_oflag &= ~(tcflag_t)OPOST;
    t.c_lflag &= ~(tcflag_t)(ECHO | ECHONL | ICANON | ISIG | IEXTEN);
    t.c_cflag &= ~(tcflag_t)(CSIZE | PARENB | CSTOPB);
    t.c_cflag |= CS8 | CLOCAL | CREAD;
    t.c_cc[VMIN] = 0;
    t.c_cc[VTIME] = 0;
    if (cfsetispeed(&t, sp) < 0 || cfsetospeed(&t, sp) < 0 || tcsetattr(fd, TCSANOW, &t) < 0) {
        ge_ds_cat(err, strerror(errno));
        close(fd);
        return -1;
    }
    return fd;
}

static void link_open(rv_link *l)
{
    rv_shared *s = l->s;
    set_state(l, "connecting");
    s->link.connected_since_ms.has = false;
    l->started_ms = rv_mono_ms();
    if (l->offered) {
        /* `OfferedLinks::connect` : la liaison en attente, ou la prochaine remise */
        if (l->slot_fd >= 0) {
            int fd = l->slot_fd;
            l->slot_fd = -1;
            rv_slot_fn cb = l->taken;
            void *ctx = l->taken_ctx;
            l->taken = nullptr;
            session_start(l, fd);
            if (cb) cb(ctx);
        } else
            l->waiting = true;
        return;
    }
    const char *dev = nullptr;
    const char *addr = nullptr;
    switch (l->r.kind) {
    case RV_RX_SERIAL: dev = l->r.device; break;
    case RV_RX_TCP: addr = l->r.address; break;
    case RV_RX_MAVLINK:
        if (l->r.mdevice.has)
            dev = l->r.mdevice.s;
        else
            addr = l->r.maddress.has ? l->r.maddress.s : "";
        break;
    }
    if (dev) {
        ge_ds err = {0};
        int fd = open_serial(dev, l->r.baud, &err);
        if (fd < 0) {
            ge_ds m = {0};
            ge_ds_cat(&m, "ouverture impossible : ");
            ge_ds_catn(&m, err.s ? err.s : "", err.len);
            ge_ds_free(&err);
            char *ms = rv_ds_take(&m, nullptr);
            session_end(l, ms);
            free(ms);
            return;
        }
        session_start(l, fd);
        return;
    }
    l->connecting = true;
    rv_connect(s->base, addr, 10000, "délai de connexion dépassé", tcp_connected, l);
}

static void link_dtor(void *p) { rv_link_stop(p); }

void rv_link_start(rv_shared *s, const rv_receiver *r)
{
    rv_link *l = rv_xmalloc(sizeof *l);
    memset(l, 0, sizeof *l);
    l->s = s;
    l->r = *r;
    l->r.device = r->device ? rv_xstrndup(r->device, r->device_n) : nullptr;
    l->r.address = r->address ? rv_xstrndup(r->address, r->address_n) : nullptr;
    l->r.mdevice.s = r->mdevice.has ? rv_xstrndup(r->mdevice.s, r->mdevice.n) : nullptr;
    l->r.maddress.s = r->maddress.has ? rv_xstrndup(r->maddress.s, r->maddress.n) : nullptr;
    ge_ds d = {0};
    rv_connector_label(&d, r);
    l->label = rv_ds_take(&d, nullptr);
    l->mavlink = r->kind == RV_RX_MAVLINK;
    l->wanted = r->second_gps ? RV_MSG_GPS2_RAW : RV_MSG_GPS_RAW_INT;
    l->wait_s = 1;
    l->retry = evtimer_new(s->base, retry_cb, l);
    s->link_task = l;
    rv_reg(s, link_dtor);
    link_open(l);
}

void rv_link_start_offered(rv_shared *s, const rv_receiver *r, const char *label)
{
    rv_link *l = rv_xmalloc(sizeof *l);
    memset(l, 0, sizeof *l);
    l->s = s;
    l->r = *r;
    l->r.device = r->device ? rv_xstrndup(r->device, r->device_n) : nullptr;
    l->r.address = r->address ? rv_xstrndup(r->address, r->address_n) : nullptr;
    l->r.mdevice.s = r->mdevice.has ? rv_xstrndup(r->mdevice.s, r->mdevice.n) : nullptr;
    l->r.maddress.s = r->maddress.has ? rv_xstrndup(r->maddress.s, r->maddress.n) : nullptr;
    l->label = rv_xstrndup(label, strlen(label));
    l->mavlink = r->kind == RV_RX_MAVLINK;
    l->wanted = r->second_gps ? RV_MSG_GPS2_RAW : RV_MSG_GPS_RAW_INT;
    l->wait_s = 1;
    l->offered = true;
    l->slot_fd = -1;
    l->retry = evtimer_new(s->base, retry_cb, l);
    s->link_task = l;
    rv_reg(s, link_dtor);
    link_open(l);
}

bool rv_link_offer_fd(rv_shared *s, int fd, rv_slot_fn taken, void *ctx)
{
    rv_link *l = s->link_task;
    if (!l || !l->offered) return false;
    if (l->waiting) {
        l->waiting = false;
        session_start(l, fd);
        return true;
    }
    if (l->slot_fd >= 0) return false;
    l->slot_fd = fd;
    l->taken = taken;
    l->taken_ctx = ctx;
    return true;
}

void rv_connector_label(ge_ds *d, const rv_receiver *r)
{
    /* Libellé du connecteur (transport.rs) : série ou tcp, y compris pour MAVLink. */
    if (r->kind == RV_RX_SERIAL || (r->kind == RV_RX_MAVLINK && r->mdevice.has)) {
        ge_ds_cat(d, "série ");
        if (r->kind == RV_RX_SERIAL)
            ge_ds_catn(d, r->device, r->device_n);
        else
            ge_ds_catn(d, r->mdevice.s, r->mdevice.n);
        ge_ds_cat(d, " à ");
        ge_ds_uint(d, r->baud, 0, false);
        ge_ds_cat(d, " bauds");
    } else {
        ge_ds_cat(d, "tcp ");
        if (r->kind == RV_RX_TCP)
            ge_ds_catn(d, r->address, r->address_n);
        else if (r->maddress.has)
            ge_ds_catn(d, r->maddress.s, r->maddress.n);
    }
}

static void write_frame(rv_link *l, const uint8_t *p, size_t n)
{
    if (l->mavlink) {
        ge_ds out[5] = {0};
        size_t m = rv_mav_rtcm(&l->sender, p, n, out);
        if (m == 0) {
            l->s->corr.frames_dropped++;
            return;
        }
        for (size_t i = 0; i < m; i++) {
            bufferevent_write(l->bev, out[i].s, out[i].len);
            ge_ds_free(&out[i]);
        }
    } else
        bufferevent_write(l->bev, p, n);
    l->pending++;
    l->s->link.rtcm_frames_written++;
    l->s->link.rtcm_bytes_written += n;
}

bool rv_link_offer_rtcm(rv_shared *s, const uint8_t *frame, size_t n)
{
    rv_link *l = s->link_task;
    if (!l) return false;
    if (l->bev && l->s->link.connected_since_ms.has) {
        if (l->pending >= RV_RTCM_QUEUE) return false;
        write_frame(l, frame, n);
        return true;
    }
    if (l->nq >= RV_RTCM_QUEUE) return false;
    l->queue[l->nq].p = rv_xmalloc(n);
    memcpy(l->queue[l->nq].p, frame, n);
    l->queue[l->nq].n = n;
    l->nq++;
    return true;
}

void rv_link_stop(rv_shared *s)
{
    rv_link *l = s->link_task;
    if (!l) return;
    if (l->bev) bufferevent_free(l->bev);
    if (l->heartbeat) event_free(l->heartbeat);
    event_free(l->retry);
    rv_demux_free(&l->demux);
    rv_mav_parser_free(&l->parser);
    for (size_t i = 0; i < l->nq; i++) free(l->queue[i].p);
    if (l->offered && l->slot_fd >= 0) close(l->slot_fd);
    free(l->r.device);
    free(l->r.address);
    free(l->r.mdevice.s);
    free(l->r.maddress.s);
    free(l->label);
    free(l);
    s->link_task = nullptr;
    s->osnma.present = false;
}
