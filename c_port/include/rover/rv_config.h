/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Port C23 de rover-core/src/config.rs (lot D) : `rover.toml` lu comme `toml::from_str::<Config>`
 * (désérialisation serde : champs inconnus refusés, valeurs par défaut, énumérations étiquetées
 * par `kind`, mêmes messages d'erreur et mêmes étendues), `validate`, libellés,
 * `open_to_network`, et le `Secret` de station-core (fichier ou variable d'environnement). */
#ifndef RV_CONFIG_H
#define RV_CONFIG_H

#include <stddef.h>
#include <stdint.h>

#include "c_port/compat.h"
#include "../../engine/src/ge_text.h"
#include "rover/rv_json.h"

#define RV_CONFIG_VERSION 1u
#define RV_NMEA_PORT 10110

/* Chaîne facultative (Option<String> / Option<PathBuf>). */
typedef struct {
    bool has;
    char *s;
    size_t n;
} rv_ostr;

typedef enum { RV_RX_SERIAL, RV_RX_TCP, RV_RX_MAVLINK } rv_rx_kind;

typedef struct {
    rv_rx_kind kind;
    char *device; /* Serial */
    size_t device_n;
    uint32_t baud;
    char *address; /* Tcp */
    size_t address_n;
    rv_ostr mdevice, maddress; /* Mavlink */
    uint8_t system_id, component_id, target_system;
    bool second_gps;
} rv_receiver;

typedef struct {
    char *host, *mountpoint;
    size_t host_n, mountpoint_n;
    uint16_t port;
    uint8_t version;
    rv_ostr user, password_file, password_env;
    bool send_gga;
    uint64_t gga_interval_s, wait_position_s;
    bool tls;
} rv_ntrip_cfg;

typedef struct {
    char *listen, *mountpoint;
    size_t listen_n, mountpoint_n;
    uint64_t max_clients;
    rv_ostr password_file, password_env;
} rv_ntrip_local_cfg;

typedef struct {
    char *host, *mountpoint;
    size_t host_n, mountpoint_n;
    uint16_t port;
    uint8_t version;
    rv_ostr user, password_file, password_env;
    bool tls, raw;
} rv_ntrip_server_cfg;

typedef enum { RV_OUT_TCP_SERVER, RV_OUT_GPSD, RV_OUT_TCP_CLIENT, RV_OUT_UDP } rv_out_kind;

typedef struct {
    rv_out_kind kind;
    char *listen; /* TcpServer, Gpsd ; TcpClient : address ; Udp : target */
    size_t listen_n;
    uint64_t max_clients;
    rv_ostr bind; /* Udp */
} rv_nmea_out;

typedef struct {
    bool enabled;
    char *listen;
    size_t listen_n;
    char **origins;
    size_t *origins_n;
    size_t n_origins;
} rv_api_cfg;

typedef struct {
    char *url, *token_file;
    size_t url_n, token_file_n;
    rv_ostr ca_file;
    bool events;
} rv_hub_cfg;

typedef struct {
    uint32_t version;
    rv_receiver receiver;
    bool has_ntrip, has_hub, has_ntrip_server, has_ntrip_local;
    rv_ntrip_cfg ntrip;
    rv_nmea_out *nmea;
    size_t n_nmea;
    rv_api_cfg api;
    rv_hub_cfg hub;
    rv_ntrip_server_cfg ntrip_server;
    rv_ntrip_local_cfg ntrip_local;
} rv_config;

/* `Config::parse` : vrai et *c, ou faux et l'erreur au format `{:#}` d'anyhow
 * (« rover.toml invalide: TOML parse error at line… »). */
[[nodiscard]] bool rv_config_parse(const char *text, size_t n, rv_config *c, ge_ds *err);
/* `serde_json::from_value::<Config>` : vrai et *c, ou faux et le message de serde (sans
 * position). */
[[nodiscard]] bool rv_config_from_json(const rj *v, rv_config *c, ge_ds *err);
/* `Config::load` : lecture du fichier (« lecture de <chemin>: <erreur> »), puis parse. */
[[nodiscard]] bool rv_config_load(const char *path, rv_config *c, ge_ds *err);
void rv_config_free(rv_config *c);
/* `validate` : vrai, ou faux et le message (`{:#}`). */
[[nodiscard]] bool rv_config_validate(const rv_config *c, ge_ds *err);
/* `open_to_network` : libellés ajoutés à out (un par ligne, « \n » final). Rend leur nombre. */
size_t rv_config_open_to_network(const rv_config *c, ge_ds *out);

void rv_receiver_label(ge_ds *d, const rv_receiver *r);
void rv_ntrip_label(ge_ds *d, const rv_ntrip_cfg *n);
void rv_ntrip_server_label(ge_ds *d, const rv_ntrip_server_cfg *n);
void rv_nmea_out_label(ge_ds *d, const rv_nmea_out *o);
void rv_hub_label(ge_ds *d, const rv_hub_cfg *h);
/* `HubConfig::validate`, `check_url` (tls, base sans « / » final). */
[[nodiscard]] bool rv_hub_validate(const rv_hub_cfg *h, ge_ds *err);
[[nodiscard]] bool rv_hub_check_url(const char *url, size_t n, bool *tls, ge_ds *base, ge_ds *err);

/* `Secret` de station-core. `is_set` ; `load` : *has faux si rien n'est configuré. Le message
 * d'erreur ne contient jamais la valeur. base : dossier du fichier de configuration. */
bool rv_secret_is_set(const rv_ostr *file, const rv_ostr *env);
[[nodiscard]] bool rv_secret_load(const rv_ostr *file, const rv_ostr *env, const char *base, bool *has, ge_ds *value,
                                  ge_ds *err);

/* Séparateur interne entre un contexte d'anyhow et sa cause. */
#define RV_SEP "\x1f"
/* `{:#}` : contextes et causes joints par « : ». */
void rv_err_alt(ge_ds *e);
/* `{:?}` d'anyhow (« Error: » non compris) : « contexte\n\nCaused by:\n    cause ». */
void rv_err_debug(ge_ds *out, const char *e, size_t n);

/* `{:?}` d'une chaîne Rust (guillemets, échappements de `escape_debug`). */
void rv_debug_str(ge_ds *d, const char *p, size_t n);

#endif
