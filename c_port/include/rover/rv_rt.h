/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Exécution du rover (lot D) : état partagé (state.rs), journal (tracing), diffusion entre
 * tâches, et les services réseau de rover-core sur une boucle libevent 2.1 (un seul fil : les
 * tâches tokio deviennent des machines à états rappelées par la boucle ; les canaux deviennent
 * des appels directs aux abonnés). */
#ifndef RV_RT_H
#define RV_RT_H

#include <stddef.h>
#include <stdint.h>

#include <event2/event.h>

#include "rover/rv_config.h"
#include "rover/rv_demux.h"
#include "rover/rv_fix.h"
#include "rover/rv_json.h"
#include "rover/rv_services.h"

#define RV_RTCM_QUEUE 64
#define RV_NMEA_QUEUE 512
#define RV_SOURCE_QUEUE 256
#define RV_RELAY_QUEUE 64

/* ---- Journal (tracing_subscriber::fmt, filtre RUST_LOG simple) ---- */
typedef enum { RV_ERROR = 1, RV_WARN, RV_INFO, RV_DEBUG, RV_TRACE } rv_level;
void rv_log_init(void);
[[gnu::format(printf, 3, 4)]] void rv_log(rv_level lvl, const char *target, const char *fmt, ...);

int64_t rv_now_ms(void);
/* Instant monotone (ms). */
int64_t rv_mono_ms(void);

/* ---- Valeurs facultatives des états ---- */
typedef struct {
    bool has;
    int64_t v;
} rv_oi;

typedef struct {
    char *label;
    const char *state;
    rv_oi connected_since_ms, last_data_ms, last_sentence_ms;
    uint64_t sessions, bytes_in, rtcm_frames_written, rtcm_bytes_written;
    rv_demux_stats demux;
    rj sentences; /* objet : type → nombre */
    char *last_error;
    bool has_mavlink;
    uint64_t mav_frames, mav_unknown, mav_bad_crc, mav_dropped;
    bool has_autopilot;
    uint8_t autopilot_system;
} rv_link_status;

typedef struct {
    bool enabled;
    char *label, *mountpoint;
    const char *state;
    uint64_t sessions;
    rv_oi connected_since_ms, next_retry_ms, last_frame_ms, last_gga_ms;
    char *last_error;
    bool conflict_hint;
    uint64_t bytes_in, frames_in, crc_errors, discarded_bytes, frames_forwarded, frames_dropped, gga_sent;
    rj types; /* objet : type → nombre */
    bool has_base;
    uint16_t base_station_id;
    double base_ecef[3];
} rv_corr_status;

typedef struct {
    char *label, *address;
    const char *state;
    uint64_t clients, clients_total, clients_refused, clients_dropped_slow, sentences_sent, sentences_lost;
    char *last_error;
} rv_out_status;

typedef struct {
    bool enabled;
    char *label, *mountpoint;
    const char *state;
    uint64_t sessions, bytes_out, chunks_out, chunks_dropped;
    rv_oi connected_since_ms, next_retry_ms, last_send_ms;
    char *last_error;
} rv_source_status;

/* ---- Diffusion ---- */
typedef void (*rv_bytes_fn)(void *ctx, const uint8_t *p, size_t n);
typedef void (*rv_signal_fn)(void *ctx);

typedef struct rv_sub rv_sub;
struct rv_sub {
    rv_bytes_fn fn;
    rv_signal_fn sig;
    void *ctx;
    rv_sub *next;
    bool dead;
};

typedef struct {
    rv_sub *head;
    int depth;
} rv_bus;

rv_sub *rv_bus_add(rv_bus *b, rv_bytes_fn fn, rv_signal_fn sig, void *ctx);
void rv_bus_remove(rv_bus *b, rv_sub *s);
void rv_bus_send(rv_bus *b, const uint8_t *p, size_t n);
void rv_bus_signal(rv_bus *b);
bool rv_bus_empty(const rv_bus *b);

/* ---- État partagé ---- */
typedef struct rv_link rv_link;

typedef struct {
    struct event_base *base;
    int64_t started_ms;
    rv_fix_tracker fix;
    rv_link_status link;
    rv_osnma_report osnma;
    int64_t osnma_received_mono_ms;
    rv_corr_status corr;
    rv_out_status *outs;
    size_t n_outs;
    uint64_t epoch;
    rv_hub_status hub;
    rv_source_status source;
    rv_bus nmea;   /* phrases NMEA du récepteur (« $…*hh\r\n ») */
    rv_bus epochs; /* une notification par lot de positions */
    rv_bus tap;    /* sortie serveur NTRIP (trames ou flux brut) */
    rv_bus relay;  /* NTRIP local (trames reçues du caster) */
    rv_link *link_task;
    bool tap_raw, has_tap;
} rv_shared;

void rv_shared_init(rv_shared *s, struct event_base *base, const char *link_label, const char *corr_label,
                    const char *corr_mount, const rv_config *c);
void rv_shared_free(rv_shared *s);
/* Corps de /api/v1/position et /api/v1/status. */
rj rv_shared_position(rv_shared *s);
rj rv_shared_status(rv_shared *s);
bool rv_shared_caster_gga(rv_shared *s, ge_ds *out);
static inline bool rv_shared_has_position(const rv_shared *s) { return rv_fix_has_epoch(&s->fix); }
void rv_set_str(char **dst, const char *s);

/* ---- Services ---- */
typedef struct {
    char *host;
    uint16_t port;
    bool has_user, has_password, tls;
    char *user, *password; /* secret effacé par OPENSSL_cleanse à la libération */
    char *agent;
} rv_endpoint;

void rv_endpoint_free(rv_endpoint *e);

/* Libellé du connecteur (transport.rs). */
void rv_connector_label(ge_ds *d, const rv_receiver *r);
/* Liaison avec le récepteur (link.rs) : démarre la tâche. */
void rv_link_start(rv_shared *s, const rv_receiver *r);
/* Corrections remises à la liaison (`rtcm_tx.try_send`) : faux si perdue. */
bool rv_link_offer_rtcm(rv_shared *s, const uint8_t *frame, size_t n);
void rv_link_stop(rv_shared *s);

/* Client NTRIP (corrections.rs) et sortie serveur NTRIP (source.rs). */
void rv_corrections_start(rv_shared *s, rv_endpoint ep, const char *mount, uint8_t version, bool send_gga,
                          uint64_t gga_interval_s, uint64_t wait_position_s, bool relay);
void rv_source_start(rv_shared *s, rv_endpoint ep, const char *mount, uint8_t version);

/* Sorties (outputs.rs, gpsd.rs, local_ntrip.rs) : écouteur déjà lié (fd). */
void rv_tcp_server_start(rv_shared *s, size_t idx, int fd, uint64_t max_clients);
void rv_gpsd_server_start(rv_shared *s, size_t idx, int fd, uint64_t max_clients);
void rv_tcp_client_start(rv_shared *s, size_t idx, const char *address);
void rv_udp_sender_start(rv_shared *s, size_t idx, int fd, const void *target, unsigned target_len);
void rv_local_ntrip_start(rv_shared *s, int fd, const char *mount, uint64_t max_clients, const char *password);

/* API locale (api.rs). */
void rv_api_start(rv_shared *s, int fd, char **origins, const size_t *origins_n, size_t n_origins);

/* Événements du hub (hub.rs). */
void rv_hub_start(rv_shared *s, const rv_hub_cfg *h, const char *base_dir);

/* ---- Registre des objets vivants (libérés à l'arrêt, pour valgrind et LeakSanitizer) ---- */
typedef void (*rv_dtor)(void *p);
void rv_reg(void *p, rv_dtor dtor);
void rv_unreg(void *p);
/* Libère tous les objets enregistrés (du plus récent au plus ancien). */
void rv_reg_free_all(void);

/* ---- Réseau commun ---- */
/* Liaison d'un écouteur TCP sur « ip:port » (SocketAddr) ; -1 et message d'erreur io sinon. */
int rv_listen_tcp(const char *addr, size_t n, ge_ds *err, ge_ds *bound);
/* Adresse locale d'une socket (Display de SocketAddr). */
void rv_local_addr(int fd, ge_ds *out);
/* Message d'une erreur io (`{io::Error}` : « texte (os error n) »). */
void rv_io_error(ge_ds *d, int err);

/* Connexion TCP asynchrone à « hôte:port » (résolution puis essais dans l'ordre), délai en ms.
 * Le rappel reçoit fd ≥ 0, ou -1 et le message d'erreur (déjà au format de tokio). */
typedef void (*rv_connect_fn)(void *ctx, int fd, const char *err);
void rv_connect(struct event_base *base, const char *hostport, int timeout_ms, const char *timeout_msg,
                rv_connect_fn cb, void *ctx);

/* `start` et `run` (lib.rs). */
int rv_run(const char *config_path);

/* `start_with_connector` (lib.rs) sur une boucle fournie (non libérée par rv_rover_free) :
 * `offered`, libellé d'une liaison fournie par la plateforme (OfferedLinks : la liaison est remise
 * par rv_link_offer_fd), ou nullptr pour celle de la configuration. nullptr et l'erreur (contextes
 * séparés par RV_SEP) en cas d'échec. À appeler, utiliser et libérer sur le fil de la boucle. */
typedef struct rv_rover rv_rover;
rv_rover *rv_rover_start(struct event_base *base, const rv_config *c, const char *dir, const char *offered,
                         ge_ds *err);
rv_shared *rv_rover_shared(rv_rover *r);
/* Arrêt : toutes les tâches abandonnées, tout libéré (comme la destruction de RoverHandle). */
void rv_rover_free(rv_rover *r);

/* Liaison fournie par la plateforme (transport.rs, OfferedLinks) : la tâche attend une liaison
 * remise par rv_link_offer_fd à chaque (re)connexion. */
void rv_link_start_offered(rv_shared *s, const rv_receiver *r, const char *label);
/* `LinkOffer::offer` (canal d'une place) : vrai si la liaison (fd, possédé dès lors) est prise ou
 * mise en attente ; faux si la place est occupée (l'appelant réessaie). `taken` : rappelé quand la
 * place se libère. */
typedef void (*rv_slot_fn)(void *ctx);
bool rv_link_offer_fd(rv_shared *s, int fd, rv_slot_fn taken, void *ctx);

/* Journal : niveau (0 : rien ; sans abonné tracing, comme le pont Android). */
void rv_log_set_level(int level);

#endif
