/* Écoute du service au contrat du caster, sur libevent : port de `ecouter_avec_etat` et de
 * `traiter_inscrit` (crates/gnss-vrs/src/service.rs).
 *
 * Le Rust lit la socket par `read` de 1 024 octets au plus, avec un délai de 2 s par lecture
 * (puis 200 ms pour la GGA qui suit la réponse) ; il écrit par `write_all` puis ferme. Le port
 * fait exactement les mêmes lectures, une par événement EV_READ de libevent (`evbuffer_read`
 * borné à 1 024 octets), avec une minuterie libevent par lecture : les octets laissés dans la
 * socket à la fermeture sont donc les mêmes (même FIN ou même RST côté client). */
#define _POSIX_C_SOURCE 200809L
#include "gnss_vrs/gv_ecoute.h"

#include <arpa/inet.h>
#include <errno.h>
#include <event2/buffer.h>
#include <event2/dns.h>
#include <event2/event.h>
#include <event2/listener.h>
#include <event2/util.h>
#include <math.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "gnss_codec/gc_nmea.h"
#include "gnss_codec/gc_rs.h"
#include "gv_outils.h"

#define LECTURE 1024
#define ENTETE_MAX 8192

typedef enum { P_ENTETE = 0, P_ECRIRE, P_SUITE, P_ECRIRE_FIN } phase_t;

typedef struct connexion connexion;
struct connexion {
    gv_serveur *srv;
    evutil_socket_t fd;
    struct event *ev_lire, *ev_ecrire, *minuterie;
    struct evbuffer *entree, *sortie;
    phase_t phase;
    bool sert;
    gv_reponse rep;
    gv_position pos;
    ge_msm7_encoder enc;
    uint64_t session; /* 0 : aucune inscription */
    connexion *suiv, *prec;
};

struct gv_serveur {
    struct event_base *base;
    struct evconnlistener *ecoute;
    const gv_memoire *mem;
    connexion *conns;
    gv_serveur_rappels rappels;
};

static void dire_erreur(int errnum)
{
    ge_ds d = {0};
    ge_ds_cat(&d, "gnss-vrs : ");
    gv_ds_io(&d, errnum);
    ge_ds_ch(&d, '\n');
    gv_sortie_erreur(&d);
    ge_ds_free(&d);
}

static void fermer(connexion *c)
{
    if (c->session && c->srv->rappels.desinscrire) c->srv->rappels.desinscrire(c->srv->rappels.ctx, c->session);
    if (c->ev_lire) event_free(c->ev_lire);
    if (c->ev_ecrire) event_free(c->ev_ecrire);
    if (c->minuterie) event_free(c->minuterie);
    if (c->entree) evbuffer_free(c->entree);
    if (c->sortie) evbuffer_free(c->sortie);
    if (c->fd >= 0) evutil_closesocket(c->fd);
    gv_reponse_free(&c->rep);
    ge_msm7_encoder_free(&c->enc);
    if (c->prec) c->prec->suiv = c->suiv;
    else c->srv->conns = c->suiv;
    if (c->suiv) c->suiv->prec = c->prec;
    free(c);
}

static void attendre_lecture(connexion *c, long ms)
{
    struct timeval tv = {ms / 1000, (ms % 1000) * 1000};
    event_add(c->ev_lire, nullptr);
    evtimer_add(c->minuterie, &tv);
}

static void ecrire(connexion *c, const void *p, size_t n, phase_t ensuite)
{
    c->phase = ensuite;
    if (n && evbuffer_add(c->sortie, p, n) != 0) {
        fermer(c);
        return;
    }
    event_add(c->ev_ecrire, nullptr);
}

static bool contient_fin_entete(struct evbuffer *b)
{
    struct evbuffer_ptr p = evbuffer_search(b, "\r\n\r\n", 4, nullptr);
    return p.pos >= 0;
}

/* Texte lu, `String::from_utf8_lossy`. */
static char *texte_de(struct evbuffer *b, size_t *n)
{
    size_t len = evbuffer_get_length(b);
    unsigned char *raw = evbuffer_pullup(b, -1);
    char *s = malloc(3 * len + 1);
    if (!s) return nullptr;
    if (gc_utf8_lossy(raw ? raw : (const uint8_t *)"", len, s, 3 * len + 1, n) != GC_OK) {
        free(s);
        return nullptr;
    }
    s[*n] = 0;
    return s;
}

static void traiter_entete(connexion *c)
{
    size_t n;
    char *t = texte_de(c->entree, &n);
    if (!t) {
        fermer(c);
        return;
    }
    gv_lecture l = gv_lire_requete(t, n);
    free(t);
    evbuffer_drain(c->entree, evbuffer_get_length(c->entree));
    if (l.kind == GV_LECTURE_TABLE) {
        ecrire(c, GV_SOURCETABLE, GV_SOURCETABLE_LEN, P_ECRIRE_FIN);
        return;
    }
    int rc;
    if (l.kind == GV_LECTURE_CHEMIN) {
        rc = gv_reponse_chemin(l.ntrip1, &c->rep);
    } else {
        c->pos = l.pos;
        rc = gv_repondre(c->srv->mem, &l.pos, &c->enc, &c->rep);
    }
    ge_string oc = {0};
    if (rc == GC_OK) rc = gv_reponse_octets(&c->rep, &oc);
    if (rc != GC_OK) {
        fermer(c);
        return;
    }
    c->sert = l.kind == GV_LECTURE_POINT && c->rep.statut == 200;
    ecrire(c, oc.s, oc.len, c->sert ? P_ECRIRE : P_ECRIRE_FIN);
    ge_string_free(&oc);
}

/* La GGA qui suit : nouvelle tuile, réécrite ; même tuile, fin. */
static void traiter_suite(connexion *c)
{
    size_t n;
    char *t = texte_de(c->entree, &n);
    if (!t) {
        fermer(c);
        return;
    }
    gc_gga g;
    bool trouve = false;
    ge_lines it;
    ge_lines_init(&it, t, n);
    ge_sv ligne;
    while (!trouve && ge_lines_next(&it, &ligne)) trouve = gc_parse_gga(ligne.p, ligne.n, &g) == GC_OK;
    free(t);
    if (!trouve) {
        fermer(c);
        return;
    }
    double tlat, tlon;
    gv_tuile_deg(g.lat, g.lon, &tlat, &tlon);
    if (fabs(tlat - c->rep.tuile_lat_deg) < 1e-9 && fabs(tlon - c->rep.tuile_lon_deg) < 1e-9) {
        fermer(c);
        return;
    }
    gv_position suiv = {g.lat, g.lon, g.has_alt ? g.alt_m : c->pos.alt_m, c->pos.ntrip1, true};
    gv_reponse rep2;
    if (gv_repondre(c->srv->mem, &suiv, &c->enc, &rep2) != GC_OK) {
        fermer(c);
        return;
    }
    if (rep2.statut == 200) {
        if (c->session && c->srv->rappels.modifier) c->srv->rappels.modifier(c->srv->rappels.ctx, c->session, &rep2);
        ecrire(c, rep2.rtcm, rep2.rtcm_len, P_ECRIRE_FIN);
    } else {
        shutdown(c->fd, SHUT_RDWR);
        fermer(c);
    }
    gv_reponse_free(&rep2);
}

static void sur_minuterie(evutil_socket_t fd, short what, void *arg)
{
    (void)fd;
    (void)what;
    connexion *c = arg;
    event_del(c->ev_lire);
    /* Délai de lecture : `WouldBlock`/`TimedOut`. */
    if (c->phase == P_ENTETE) traiter_entete(c);
    else fermer(c);
}

static void sur_lecture(evutil_socket_t fd, short what, void *arg)
{
    (void)what;
    connexion *c = arg;
    evtimer_del(c->minuterie);
    event_del(c->ev_lire);
    int n = evbuffer_read(c->entree, fd, LECTURE);
    if (n < 0) {
        int e = EVUTIL_SOCKET_ERROR();
        if (e == EAGAIN || e == EWOULDBLOCK || e == EINTR) {
            attendre_lecture(c, c->phase == P_ENTETE ? 2000 : 200);
            return;
        }
        if (c->phase == P_ENTETE) dire_erreur(e);
        fermer(c);
        return;
    }
    if (c->phase == P_SUITE) {
        if (n == 0) fermer(c);
        else traiter_suite(c);
        return;
    }
    if (n == 0 || contient_fin_entete(c->entree) || evbuffer_get_length(c->entree) >= ENTETE_MAX) {
        traiter_entete(c);
        return;
    }
    attendre_lecture(c, 2000);
}

static void sur_ecriture(evutil_socket_t fd, short what, void *arg)
{
    (void)what;
    connexion *c = arg;
    while (evbuffer_get_length(c->sortie) > 0) {
        int n = evbuffer_write(c->sortie, fd);
        if (n < 0) {
            int e = EVUTIL_SOCKET_ERROR();
            if (e == EAGAIN || e == EWOULDBLOCK || e == EINTR) {
                event_add(c->ev_ecrire, nullptr);
                return;
            }
            dire_erreur(e);
            fermer(c);
            return;
        }
    }
    event_del(c->ev_ecrire);
    if (c->phase == P_ECRIRE) {
        if (c->srv->rappels.inscrire) c->session = c->srv->rappels.inscrire(c->srv->rappels.ctx, &c->rep);
        c->phase = P_SUITE;
        attendre_lecture(c, 200);
        return;
    }
    fermer(c);
}

static void sur_accept(struct evconnlistener *l, evutil_socket_t fd, struct sockaddr *a, int alen, void *arg)
{
    (void)l;
    (void)a;
    (void)alen;
    gv_serveur *s = arg;
    connexion *c = calloc(1, sizeof *c);
    if (!c) {
        evutil_closesocket(fd);
        return;
    }
    c->srv = s;
    c->fd = fd;
    ge_msm7_encoder_init(&c->enc);
    c->suiv = s->conns;
    if (s->conns) s->conns->prec = c;
    s->conns = c;
    c->ev_lire = event_new(s->base, fd, EV_READ, sur_lecture, c);
    c->ev_ecrire = event_new(s->base, fd, EV_WRITE, sur_ecriture, c);
    c->minuterie = evtimer_new(s->base, sur_minuterie, c);
    c->entree = evbuffer_new();
    c->sortie = evbuffer_new();
    if (!c->ev_lire || !c->ev_ecrire || !c->minuterie || !c->entree || !c->sortie) {
        fermer(c);
        return;
    }
    c->phase = P_ENTETE;
    attendre_lecture(c, 2000);
}

static void sur_erreur_accept(struct evconnlistener *l, void *arg)
{
    (void)l;
    (void)arg;
    dire_erreur(EVUTIL_SOCKET_ERROR());
}

/* ---- Adresse d'écoute (`TcpListener::bind(&str)`) ----------------------------------------------- */
typedef struct {
    struct sockaddr_storage a[16];
    socklen_t l[16];
    size_t n;
    int err;
    bool fini;
} resolution;

static void sur_resolu(int err, struct evutil_addrinfo *res, void *arg)
{
    resolution *r = arg;
    r->err = err;
    for (struct evutil_addrinfo *p = res; p && r->n < 16; p = p->ai_next) {
        memcpy(&r->a[r->n], p->ai_addr, p->ai_addrlen);
        r->l[r->n++] = (socklen_t)p->ai_addrlen;
    }
    if (res) evutil_freeaddrinfo(res);
    r->fini = true;
}

static bool lire_port(const char *s, size_t n, uint16_t *port)
{
    uint64_t v = 0;
    size_t i = 0;
    if (i < n && s[i] == '+') i++;
    if (i == n) return false;
    for (; i < n; i++) {
        if (s[i] < '0' || s[i] > '9') return false;
        v = v * 10 + (uint64_t)(s[i] - '0');
        if (v > 65535) return false;
    }
    *port = (uint16_t)v;
    return true;
}

/* Adresses candidates : numérique (`SocketAddr::from_str`), sinon hôte:port résolu par evdns
 * (`/etc/hosts` puis les serveurs de `/etc/resolv.conf`). Message d'erreur du Rust. */
static int adresses(struct event_base *base, const char *adresse, resolution *r, ge_ds *err)
{
    memset(r, 0, sizeof *r);
    size_t n = strlen(adresse);
    const char *dp = nullptr;
    for (size_t i = n; i > 0; i--)
        if (adresse[i - 1] == ':') {
            dp = adresse + i - 1;
            break;
        }
    uint16_t port;
    /* Forme numérique. */
    if (dp && lire_port(dp + 1, n - (size_t)(dp + 1 - adresse), &port)) {
        size_t hl = (size_t)(dp - adresse);
        char hote[64];
        if (hl < sizeof hote) {
            memcpy(hote, adresse, hl);
            hote[hl] = 0;
            struct sockaddr_in v4 = {.sin_family = AF_INET, .sin_port = htons(port)};
            struct sockaddr_in6 v6 = {.sin6_family = AF_INET6, .sin6_port = htons(port)};
            if (inet_pton(AF_INET, hote, &v4.sin_addr) == 1 && hote[0] >= '0' && hote[0] <= '9') {
                memcpy(&r->a[0], &v4, sizeof v4);
                r->l[0] = sizeof v4;
                r->n = 1;
                return GC_OK;
            }
            if (hl >= 2 && hote[0] == '[' && hote[hl - 1] == ']') {
                hote[hl - 1] = 0;
                if (inet_pton(AF_INET6, hote + 1, &v6.sin6_addr) == 1) {
                    memcpy(&r->a[0], &v6, sizeof v6);
                    r->l[0] = sizeof v6;
                    r->n = 1;
                    return GC_OK;
                }
            }
        }
    }
    if (!dp) {
        ge_ds_cat(err, "invalid socket address");
        return GC_ERR_DOMAIN;
    }
    if (!lire_port(dp + 1, n - (size_t)(dp + 1 - adresse), &port)) {
        ge_ds_cat(err, "invalid port value");
        return GC_ERR_DOMAIN;
    }
    char *hote = malloc((size_t)(dp - adresse) + 1);
    char ps[8];
    if (!hote) return GC_ERR_NOMEM;
    memcpy(hote, adresse, (size_t)(dp - adresse));
    hote[dp - adresse] = 0;
    snprintf(ps, sizeof ps, "%u", (unsigned)port);
    struct evdns_base *dns = evdns_base_new(base, EVDNS_BASE_INITIALIZE_NAMESERVERS);
    if (!dns) dns = evdns_base_new(base, 0);
    if (!dns) {
        free(hote);
        return GC_ERR_NOMEM;
    }
    struct evutil_addrinfo hints = {.ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM};
    (void)evdns_getaddrinfo(dns, hote, ps, &hints, sur_resolu, r);
    while (!r->fini && event_base_loop(base, EVLOOP_ONCE) == 0) {}
    evdns_base_free(dns, 0);
    free(hote);
    if (r->err) {
        ge_ds_cat(err, "failed to lookup address information: ");
        ge_ds_cat(err, evutil_gai_strerror(r->err));
        return GC_ERR_DOMAIN;
    }
    if (r->n == 0) {
        ge_ds_cat(err, "could not resolve to any addresses");
        return GC_ERR_DOMAIN;
    }
    return GC_OK;
}

static void adresse_texte(ge_ds *d, const struct sockaddr_storage *a)
{
    char b[INET6_ADDRSTRLEN];
    if (a->ss_family == AF_INET) {
        const struct sockaddr_in *v4 = (const struct sockaddr_in *)a;
        inet_ntop(AF_INET, &v4->sin_addr, b, sizeof b);
        ge_ds_cat(d, b);
        ge_ds_ch(d, ':');
        gv_ds_u(d, ntohs(v4->sin_port));
    } else {
        const struct sockaddr_in6 *v6 = (const struct sockaddr_in6 *)a;
        inet_ntop(AF_INET6, &v6->sin6_addr, b, sizeof b);
        ge_ds_ch(d, '[');
        ge_ds_cat(d, b);
        if (v6->sin6_scope_id) {
            ge_ds_ch(d, '%');
            gv_ds_u(d, v6->sin6_scope_id);
        }
        ge_ds_cat(d, "]:");
        gv_ds_u(d, ntohs(v6->sin6_port));
    }
}

int gv_serveur_nouveau(const char *adresse, const gv_memoire *mem, const gv_serveur_rappels *rappels, gv_serveur **out,
                       ge_string *err_out)
{
    if (!adresse || !out) return GC_ERR_NULL;
    *out = nullptr;
    gv_serveur *s = calloc(1, sizeof *s);
    if (!s) return GC_ERR_NOMEM;
    s->mem = mem;
    if (rappels) s->rappels = *rappels;
    s->base = event_base_new();
    ge_ds err = {0};
    int rc = s->base ? GC_OK : GC_ERR_NOMEM;
    resolution r;
    if (rc == GC_OK) rc = adresses(s->base, adresse, &r, &err);
    int derniere = 0;
    for (size_t i = 0; rc == GC_OK && i < r.n && !s->ecoute; i++) {
        evutil_socket_t fd = socket(r.a[i].ss_family, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (fd < 0) {
            derniere = errno;
            continue;
        }
        int un = 1;
        (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &un, sizeof un);
        if (bind(fd, (struct sockaddr *)&r.a[i], r.l[i]) != 0) {
            derniere = errno;
            evutil_closesocket(fd);
            continue;
        }
        s->ecoute = evconnlistener_new(s->base, sur_accept, s, LEV_OPT_CLOSE_ON_FREE | LEV_OPT_CLOSE_ON_EXEC, 128, fd);
        if (!s->ecoute) {
            derniere = errno ? errno : ENOMEM;
            evutil_closesocket(fd);
        }
    }
    if (rc == GC_OK && !s->ecoute) {
        gv_ds_io(&err, derniere);
        rc = GC_ERR_DOMAIN;
    }
    if (rc != GC_OK) {
        if (err_out && rc == GC_ERR_DOMAIN && gv_ds_give(&err, err_out) != GC_OK) rc = GC_ERR_NOMEM;
        ge_ds_free(&err);
        gv_serveur_free(s);
        return rc;
    }
    ge_ds_free(&err);
    evconnlistener_set_error_cb(s->ecoute, sur_erreur_accept);
    *out = s;
    return GC_OK;
}

int gv_serveur_adresse(const gv_serveur *s, ge_string *out)
{
    if (!s || !out || !s->ecoute) return GC_ERR_NULL;
    struct sockaddr_storage a;
    socklen_t l = sizeof a;
    if (getsockname(evconnlistener_get_fd(s->ecoute), (struct sockaddr *)&a, &l) != 0) return GC_ERR_ARG;
    ge_ds d = {0};
    adresse_texte(&d, &a);
    return gv_ds_give(&d, out);
}

struct event_base *gv_serveur_base(gv_serveur *s) { return s ? s->base : nullptr; }

int gv_serveur_tourner(gv_serveur *s)
{
    if (!s) return GC_ERR_NULL;
    return event_base_dispatch(s->base) < 0 ? GC_ERR_ARG : GC_OK;
}

void gv_serveur_free(gv_serveur *s)
{
    if (!s) return;
    while (s->conns) fermer(s->conns);
    if (s->ecoute) evconnlistener_free(s->ecoute);
    if (s->base) event_base_free(s->base);
    free(s);
}
