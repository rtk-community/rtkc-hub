/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Cible libFuzzer « rv_reseau » (lot D) : le rover réel (start() de rv_start.c, compilé dans ce
 * fichier pour atteindre ses fonctions statiques) sur 127.0.0.1, boucle libevent pas à pas.
 * Premier octet de l'entrée : la porte d'entrée ; le reste est envoyé tel quel par TCP.
 *   0 requêtes HTTP de l'API locale (et WebSocket après une mise à niveau)
 *   1 réponse du caster au client NTRIP des corrections (v1 si l'octet suivant est pair, v2 sinon)
 *   2 requête d'un client du NTRIP local
 *   3 commandes d'un client gpsd
 *   4 flux du récepteur TCP (démultiplexeur, NMEA, RTCM vers le NTRIP local)
 *   5 réponse du caster à la source NTRIP (serveur ntrip v2)
 *   6 réponse du hub à la lecture longue des événements
 * Chaque entrée démarre puis libère tout (fuites vues par LeakSanitizer). */
#include "../src/rv_start.c"

#include <poll.h>
#include <sys/stat.h>

#define TOKDIR "/tmp/rover-fz"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static uint16_t port_of(int fd)
{
    struct sockaddr_in a;
    socklen_t l = sizeof a;
    if (getsockname(fd, (struct sockaddr *)&a, &l) != 0) abort();
    return ntohs(a.sin_port);
}

static int listen_any(void)
{
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) abort();
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    if (bind(fd, (struct sockaddr *)&a, sizeof a) != 0 || listen(fd, 8) != 0) abort();
    (void)fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    return fd;
}

/* Port libre pour une écoute du rover (fermé aussitôt ; seul ce processus s'en sert). */
static uint16_t free_port(void)
{
    int fd = listen_any();
    uint16_t p = port_of(fd);
    close(fd);
    return p;
}

static int connect_to(uint16_t port)
{
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) abort();
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(port), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    if (connect(fd, (struct sockaddr *)&a, sizeof a) != 0) {
        close(fd);
        return -1;
    }
    (void)fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    return fd;
}

/* Connexion en attente sur une écoute non bloquante, ou -1. */
static int take(int l)
{
    int fd = accept(l, nullptr, nullptr);
    if (fd >= 0) (void)fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    return fd;
}

/* Écrit ce qui peut l'être ; vrai quand tout est parti. */
static bool push(int fd, const uint8_t *p, size_t n, size_t *off)
{
    while (*off < n) {
        ssize_t k = send(fd, p + *off, n - *off, MSG_NOSIGNAL);
        if (k <= 0) return k < 0 && errno != EAGAIN && errno != EWOULDBLOCK;
        *off += (size_t)k;
    }
    return true;
}

/* Lit et jette ; vrai à la fin du flux. */
static bool drain(int fd)
{
    uint8_t b[4096];
    for (;;) {
        ssize_t k = recv(fd, b, sizeof b, 0);
        if (k == 0) return true;
        if (k < 0) return errno != EAGAIN && errno != EWOULDBLOCK;
    }
}

/* Descripteurs ouverts : autant avant qu'après un démarrage refusé, sinon une écoute reste. */
static int open_fds(void)
{
    int n = 0;
    for (int fd = 0; fd < 1024; fd++) n += fcntl(fd, F_GETFD) >= 0;
    return n;
}

/* Démarrage refusé à chaque écoute, le port étant déjà pris : tout ce qui était ouvert est rendu
 * (la mémoire est vérifiée par LeakSanitizer à la fin du processus). */
static void refused_starts(void)
{
    int busy = listen_any();
    uint16_t taken = port_of(busy);
    for (int k = 0; k < 3; k++) {
        char cfg[1024];
        int n = snprintf(cfg, sizeof cfg,
                         "[receiver]\nkind = \"tcp\"\naddress = \"127.0.0.1:9\"\n"
                         "[ntrip]\nhost = \"127.0.0.1\"\nport = 9\nmountpoint = \"FZ\"\n"
                         "user = \"u\"\npassword_env = \"FZ_ROVER_PW\"\nsend_gga = false\n"
                         "[[nmea]]\nkind = \"gpsd\"\nlisten = \"127.0.0.1:0\"\n"
                         "[[nmea]]\nkind = \"gpsd\"\nlisten = \"127.0.0.1:%u\"\n"
                         "[api]\nlisten = \"127.0.0.1:%u\"\n"
                         "[ntrip_local]\nlisten = \"127.0.0.1:%u\"\npassword_env = \"FZ_ROVER_PW\"\n"
                         "[ntrip_server]\nhost = \"127.0.0.1\"\nport = 9\nmountpoint = \"SRC\"\nuser = \"b\"\n"
                         "password_env = \"FZ_ROVER_PW\"\n",
                         k == 0 ? taken : 0U, k == 1 ? taken : 0U, k == 2 ? taken : 0U);
        rv_config c;
        ge_ds err = {0};
        if (n <= 0 || !rv_config_parse(cfg, (size_t)n, &c, &err)) {
            fprintf(stderr, "%.*s\n", (int)err.len, err.s);
            abort();
        }
        int before = open_fds();
        rover_t *r = rv_xmalloc(sizeof *r);
        memset(r, 0, sizeof *r);
        r->base = event_base_new();
        if (start(r, &c, ".", &err)) abort();
        if (!err.s || !strstr(err.s, "os error 98")) {
            fprintf(stderr, "démarrage refusé %d : %.*s\n", k, (int)err.len, err.s ? err.s : "");
            abort();
        }
        rover_free(r);
        if (open_fds() != before) {
            fprintf(stderr, "démarrage refusé %d : une écoute reste ouverte\n", k);
            abort();
        }
        rv_config_free(&c);
        ge_ds_free(&err);
    }
    close(busy);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    static bool init;
    if (!init) {
        init = true;
        signal(SIGPIPE, SIG_IGN);
        setenv("FZ_ROVER_PW", "pw", 1);
        setenv("RUST_LOG", "off", 1);
        rv_log_init();
        /* Jeton du hub : fichier propre à ce banc (préfixe /tmp/rover-*). */
        (void)mkdir(TOKDIR, 0700);
        FILE *f = fopen(TOKDIR "/jeton", "w");
        if (!f) abort();
        fputs("rv1.fz.jeton\n", f);
        fclose(f);
        (void)chmod(TOKDIR "/jeton", 0600);
        refused_starts();
    }
    if (size < 1) return 0;
    unsigned door = data[0] % 7;
    const uint8_t *p = data + 1;
    size_t n = size - 1;
    unsigned version = (n > 0 && (p[0] & 1)) ? 2 : 1;
    int l_rx = listen_any(), l_cas = listen_any(), l_src = listen_any(), l_hub = listen_any();
    uint16_t p_api = free_port(), p_loc = free_port(), p_gpsd = free_port();
    char cfg[2048];
    int cl = snprintf(cfg, sizeof cfg,
                      "[receiver]\nkind = \"tcp\"\naddress = \"127.0.0.1:%u\"\n"
                      "[ntrip]\nhost = \"127.0.0.1\"\nport = %u\nmountpoint = \"FZ\"\nversion = %u\n"
                      "user = \"u\"\npassword_env = \"FZ_ROVER_PW\"\nsend_gga = false\n"
                      "[[nmea]]\nkind = \"gpsd\"\nlisten = \"127.0.0.1:%u\"\n"
                      "[api]\nlisten = \"127.0.0.1:%u\"\n"
                      "[ntrip_local]\nlisten = \"127.0.0.1:%u\"\npassword_env = \"FZ_ROVER_PW\"\n"
                      "[ntrip_server]\nhost = \"127.0.0.1\"\nport = %u\nmountpoint = \"SRC\"\nversion = 2\nuser = \"b\"\n"
                      "password_env = \"FZ_ROVER_PW\"\n"
                      "[hub]\nurl = \"http://127.0.0.1:%u/\"\ntoken_file = \"" TOKDIR "/jeton\"\n",
                      port_of(l_rx), port_of(l_cas), version, p_gpsd, p_api, p_loc, port_of(l_src), port_of(l_hub));
    rv_config c;
    ge_ds err = {0};
    if (cl <= 0 || !rv_config_parse(cfg, (size_t)cl, &c, &err)) {
        fprintf(stderr, "%.*s\n", (int)err.len, err.s);
        abort();
    }
    rover_t *r = rv_xmalloc(sizeof *r);
    memset(r, 0, sizeof *r);
    r->base = event_base_new();
    if (!start(r, &c, ".", &err)) {
        /* Port pris entre-temps par un autre processus : entrée sans objet. */
        if (getenv("FZ_ROVER_DEBUG")) fprintf(stderr, "démarrage : %.*s\n", (int)err.len, err.s);
        ge_ds_free(&err);
        rover_free(r);
        rv_config_free(&c);
        close(l_rx);
        close(l_cas);
        close(l_src);
        close(l_hub);
        return 0;
    }
    int peer = -1, rx = -1, cas = -1, src = -1, hub = -1;
    size_t off = 0;
    bool sent = false, eof = false;
    int after = 0;
    for (int it = 0; it < 400 && !eof && after < 40; it++) {
        if (sent) after++;
        (void)event_base_loop(r->base, EVLOOP_NONBLOCK);
        /* Connexions sortantes du rover : récepteur, caster, source. */
        if (rx < 0) rx = take(l_rx);
        if (cas < 0) cas = take(l_cas);
        if (src < 0) src = take(l_src);
        if (hub < 0) hub = take(l_hub);
        if (hub >= 0 && door != 6) (void)drain(hub);
        if (rx >= 0) (void)drain(rx);
        if (src >= 0 && door != 5) (void)drain(src);
        if (cas >= 0 && door != 1) (void)drain(cas);
        switch (door) {
        case 0:
        case 2:
        case 3:
            if (peer < 0 && it > 2) peer = connect_to(door == 0 ? p_api : door == 2 ? p_loc : p_gpsd);
            break;
        case 1: peer = cas; break;
        case 4: peer = rx; break;
        case 5: peer = src; break;
        default: peer = hub; break;
        }
        if (peer >= 0 && !sent && push(peer, p, n, &off)) {
            sent = true;
            (void)shutdown(peer, SHUT_WR);
        }
        if (peer >= 0 && sent && drain(peer)) eof = true;
        struct pollfd w = {.fd = peer, .events = POLLIN};
        (void)poll(&w, peer >= 0 ? 1 : 0, 1);
    }
    if (getenv("FZ_ROVER_DEBUG")) fprintf(stderr, "porte %u : peer %d, envoyé %d, fin %d, après %d\n", door, peer, sent, eof, after);
    (void)event_base_loop(r->base, EVLOOP_NONBLOCK);
    if (door == 0 || door == 2 || door == 3) {
        if (peer >= 0) close(peer);
    }
    const int fds[] = {rx, cas, src, hub, l_rx, l_cas, l_src, l_hub};
    for (size_t k = 0; k < sizeof fds / sizeof fds[0]; k++)
        if (fds[k] >= 0) close(fds[k]);
    rover_free(r);
    rv_config_free(&c);
    ge_ds_free(&err);
    return 0;
}
