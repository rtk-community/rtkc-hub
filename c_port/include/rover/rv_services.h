/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Parties sans entrée-sortie des services de rover-core (lot D) : gpsd.rs (objets VERSION,
 * DEVICES, TPV, SKY, WATCH, POLL, découpage des commandes), hub.rs (`HubStatus`), api.rs
 * (`host_allowed`, `origin_allowed`), backoff de station-core (document 7), user-agent. */
#ifndef RV_SERVICES_H
#define RV_SERVICES_H

#include <stddef.h>
#include <stdint.h>

#include "rover/rv_fix.h"
#include "rover/rv_json.h"

#define RV_VERSION "0.1.0"
#define RV_GPSD_DEVICE "rtkc-rover"

/* ---- gpsd ---- */
rj rv_gpsd_version(void);
rj rv_gpsd_devices(bool driver_active, int64_t now_ms);
void rv_iso_from_ms(ge_ds *d, int64_t ms);
static inline void rv_gpsd_actualiser_validite(rv_fix *f, int64_t now)
{
    f->valid = f->valid && f->has_updated_ms && f->updated_ms <= now &&
               (uint64_t)now - (uint64_t)f->updated_ms <= 3000;
}
rj rv_gpsd_tpv(const rv_fix *f);
/* `sky` : faux sans aucune donnée de ciel. */
[[nodiscard]] bool rv_gpsd_sky(const rv_fix *f, rj *out);

typedef struct {
    bool enable, json, nmea;
} rv_watch;

void rv_watch_apply(rv_watch *w, const rj *args);
rj rv_watch_json(rv_watch w);

typedef enum { RV_CMD_WATCH, RV_CMD_POLL, RV_CMD_VERSION, RV_CMD_DEVICES, RV_CMD_UNKNOWN } rv_cmd_kind;

typedef struct {
    rv_cmd_kind k;
    rj args;  /* WATCH */
    char *name; /* UNKNOWN (32 caractères au plus) */
} rv_cmd;

/* `take_commands` : commandes complètes de *buf (le reste incomplet y demeure). */
size_t rv_take_commands(ge_ds *buf, rv_cmd **out);
void rv_cmds_free(rv_cmd *c, size_t n);

/* ---- hub ---- */
typedef struct {
    const char *state;
    bool has_label, has_last_error, has_last_seq, has_hub_instance_id;
    char *label, *last_error, *hub_instance_id;
    uint64_t last_seq;
    rj alerts;           /* tableau */
    rj operator_message; /* null si absent */
    rj recent;           /* tableau, 20 au plus */
    uint64_t events_total;
    rj active;           /* objet : clé → événement */
} rv_hub_status;

void rv_hub_status_init(rv_hub_status *h, const char *state);
void rv_hub_status_free(rv_hub_status *h);
void rv_hub_nouvelle_session(rv_hub_status *h);
void rv_hub_status_apply(rv_hub_status *h, const rj *ev);
rj rv_hub_status_json(const rv_hub_status *h);
void rv_hub_set_str(char **dst, bool *has, const char *s, size_t n);

/* ---- api ---- */
bool rv_host_allowed(const char *host, size_t n);
bool rv_origin_allowed(const char *origin, size_t on, const char *host, size_t hn, bool has_host, char *const *allowed,
                       const size_t *allowed_n, size_t n_allowed);

/* ---- backoff (station-core) ---- */
typedef enum { RV_CAUSE_DISCONNECT, RV_CAUSE_CONFLICT, RV_CAUSE_UNAUTHORIZED, RV_CAUSE_NOT_FOUND } rv_cause;

typedef struct {
    uint32_t attempts;
    uint64_t conflict_s;  /* Duration : secondes */
    uint32_t conflict_ns; /* nanosecondes */
} rv_backoff;

typedef struct {
    uint64_t wait_s;
    uint32_t wait_ns;
    bool conflict_hint;
} rv_decision;

void rv_backoff_session_ended(rv_backoff *b, uint64_t connected_s, uint32_t connected_ns);
rv_decision rv_backoff_next(rv_backoff *b, rv_cause cause, double jitter);
/* Gigue uniforme dans [0,5 ; 1,0] (générateur du système). */
double rv_jitter(void);
/* `Duration::from_secs_f64`. */
void rv_duration_from_secs_f64(double x, uint64_t *s, uint32_t *ns);

/* `corrections::agent()`. */
#define RV_AGENT "NTRIP RtkcRover/" RV_VERSION

#endif
