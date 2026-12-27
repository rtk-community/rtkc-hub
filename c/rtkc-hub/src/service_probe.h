/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Rovers de contrôle (crates/hub/src/service_probe.rs) : le hub se connecte comme un rover client
 * et mesure ce qui est réellement servi sur un point de montage. Réglages SERVICE_PROBE_*
 * (Settings::from_lookup), chemin (route, public_host : adresse publique du caster, TLS compris,
 * sinon caster interne), GGA d'un rover immobile, cycle de mesure (Collector, measure),
 * classement (classify : ok, dégradé, en panne), hystérésis de l'alerte, textes des alertes.
 *
 * Et la part pure des sondes VBS de gnss_qc (store_probe) : ce que sert le point de montage VBS
 * (pass-through d'une base connue, à moins de 50 m par vbs::nearest_known_base, ou position
 * synthétique), le détail et l'événement écrits en base, les textes de l'alerte « silencieuse ».
 *
 * Textes et JSON identiques au Rust (comparés à l'oracle Rust, oracle-qc).
 */
#ifndef MH_SERVICE_PROBE_H
#define MH_SERVICE_PROBE_H

#include <stddef.h>
#include <stdint.h>

#include "buf.h"
#include "compat.h"
#include "config.h"
#include "qc.h"

/* ------------------------------------------------------------------ réglages */

typedef enum { MH_PROBE_TLS_AUTO, MH_PROBE_TLS_ON, MH_PROBE_TLS_OFF } mh_probe_tls;

typedef struct {
	int64_t connect_timeout_ms; /* Duration (secondes entières depuis l'environnement) */
	int64_t measure_ms;
	uint32_t enough_epochs;
	uint32_t first_frame_warn_ms;
	double latency_warn_ms;
	uint32_t min_sats;
	double crc_ratio_warn;
	uint32_t raise_after, resolve_after;
	mh_probe_tls tls;
	char *user, *password; /* nullptr : None */
} mh_probe_settings;

/* Settings::default */
void mh_probe_settings_default(mh_probe_settings *s);
/* Settings::from_lookup(get) : 0, ou -1 et le message de l'erreur (anyhow) dans err. `get` rend
 * la valeur d'une variable ou nullptr. À libérer par mh_probe_settings_free. */
typedef const char *(*mh_probe_lookup)(void *ctx, const char *key);
NODISCARD int mh_probe_settings_from_lookup(mh_probe_settings *s, mh_probe_lookup get, void *ctx, char *err, size_t el);
void mh_probe_settings_free(mh_probe_settings *s);

/* ------------------------------------------------------------------ chemin */

typedef struct {
	char *host;
	uint16_t port;
	bool tls;
	char *user, *password; /* with_auth : user Some (vide si absent), password ; nullptr : sans */
	bool public_;          /* adresse publique (celle des rovers) */
} mh_probe_route;

/* public_host(cfg) : texte alloué, ou nullptr (pas d'adresse publique connue). */
NODISCARD char *mh_probe_public_host(const mh_config *cfg);
/* route(cfg, via_public, s) : 0, ou -1 (mémoire). À libérer par mh_probe_route_free. */
NODISCARD int mh_probe_route_make(const mh_config *cfg, bool via_public, const mh_probe_settings *s, mh_probe_route *r);
void mh_probe_route_free(mh_probe_route *r);
/* Route::label : « hôte:port », suivi de « (TLS) » le cas échéant. */
void mh_probe_route_label(const mh_probe_route *r, mh_buf *out);
/* gga(lat, lon, alt, now) : phrase GGA d'un rover immobile, à l'heure (secondes Unix) donnée. */
NODISCARD int mh_probe_gga(double lat, double lon, double alt, int64_t now_s, char *out, size_t cap);

/* ------------------------------------------------------------------ mesure */

typedef struct {
	char code[4];
	uint32_t n;
} mh_probe_sat;

typedef struct {
	bool has_connect;
	uint32_t connect_ms;
	bool has_first_frame;
	uint32_t first_frame_ms;
	uint32_t frames;
	uint64_t bytes;
	uint32_t crc_errors;
	uint32_t epochs;
	bool station_mismatch, stalled;
	bool has_latency;
	double latency_ms_avg, latency_ms_max;
	mh_probe_sat sats[MH_QC_CONST]; /* triés par code (BTreeMap) */
	size_t nsats;
	bool has_1005;
	bool has_station_id;
	int32_t station_id;
	bool has_position;
	double position[3];
	uint32_t duration_ms;
	char *error; /* nullptr : None */
} mh_probe_measurement;

/* Measurement::failed(error) (error copié). */
void mh_probe_measurement_failed(mh_probe_measurement *m, const char *error);
void mh_probe_measurement_free(mh_probe_measurement *m);
uint32_t mh_probe_total_sats(const mh_probe_measurement *m);
/* serde_json::to_string(&Measurement) */
void mh_probe_measurement_json(const mh_probe_measurement *m, mh_buf *out);

typedef struct {
	int64_t *t;
	size_t n, cap;
	uint32_t last_ms, interval_ms;
} mh_probe_epochs;

/* Collector : sans entrée-sortie ; l'appelant donne les octets et les deux horloges. */
typedef struct {
	mh_qc_analyzer an;
	bool seen_id, station_mismatch, bascule;
	uint16_t observed_id, quitte_id; /* identifiant des MSM, et celui d'avant une bascule */
	uint32_t elapsed_ms;
	bool has_first_frame;
	uint32_t first_frame_ms;
	mh_probe_epochs epochs[8]; /* par constellation : époques distinctes, triées */
	bool oom;
} mh_probe_collector;

void mh_probe_collector_init(mh_probe_collector *c, const char *mountpoint);
void mh_probe_collector_free(mh_probe_collector *c);
void mh_probe_collector_push(mh_probe_collector *c, const uint8_t *data, size_t n, uint32_t elapsed_ms,
			     int64_t now_unix_ms);
uint32_t mh_probe_collector_epochs(const mh_probe_collector *c);
NODISCARD bool mh_probe_collector_enough(const mh_probe_collector *c, const mh_probe_settings *s);
/* finish(connect_ms, duration_ms, now, error) : 0, ou -1 (mémoire). Le collecteur est vidé. */
NODISCARD int mh_probe_collector_finish(mh_probe_collector *c, uint32_t connect_ms, uint32_t duration_ms,
					int64_t now_unix_ms, const char *error, mh_probe_measurement *m);

/* measure(route, mountpoint, gga, s) : un cycle (connexion bornée, GGA éventuelle, lecture
 * bornée). `ca_file` : autorité ajoutée (essais seulement ; nullptr en service, comme le Rust). */
void mh_probe_measure(const mh_probe_route *r, const char *mountpoint, const char *gga, const mh_probe_settings *s,
		      const char *ca_file, mh_probe_measurement *m);
/* Même chose, interrompu (dans les 200 ms) quand *cancel devient vrai (JoinHandle::abort du
 * Rust : le cycle est abandonné, le résultat est sans objet). */
void mh_probe_measure_cancel(const mh_probe_route *r, const char *mountpoint, const char *gga,
			     const mh_probe_settings *s, const char *ca_file, const _Atomic bool *cancel,
			     mh_probe_measurement *m);

/* ------------------------------------------------------------------ classement, alertes */

typedef enum { MH_PROBE_OK, MH_PROBE_DEGRADED, MH_PROBE_DOWN } mh_probe_state;

typedef struct {
	mh_probe_state state;
	char **reasons;
	size_t nreasons;
} mh_probe_verdict;

/* State::as_str (« ok », « degraded », « down ») et State::label. */
const char *mh_probe_state_str(mh_probe_state s);
const char *mh_probe_state_label(mh_probe_state s);
/* classify : 0, ou -1 (mémoire). À libérer par mh_probe_verdict_free. */
NODISCARD int mh_probe_classify(const mh_probe_measurement *m, const mh_probe_settings *s, mh_probe_verdict *v);
void mh_probe_verdict_free(mh_probe_verdict *v);
/* serde_json::to_string(&Verdict) */
void mh_probe_verdict_json(const mh_probe_verdict *v, mh_buf *out);

typedef enum { MH_PROBE_NONE, MH_PROBE_RAISE, MH_PROBE_ESCALATE, MH_PROBE_RESOLVE } mh_probe_action_kind;
typedef struct {
	mh_probe_action_kind kind;
	mh_probe_state level; /* MH_PROBE_RAISE : Degraded ou Down */
} mh_probe_action;

typedef struct {
	uint32_t failures, downs, successes;
	bool open, open_critical;
} mh_probe_hysteresis;

/* Hysteresis::resumed(open) (default : resumed(false)). */
void mh_probe_hysteresis_resumed(mh_probe_hysteresis *h, bool open);
mh_probe_action mh_probe_hysteresis_observe(mh_probe_hysteresis *h, mh_probe_state state, const mh_probe_settings *s);

/* alert_key(name) et alert_message(state, mountpoint, v, route, via_public). */
void mh_probe_alert_key(const char *name, mh_buf *out);
void mh_probe_alert_message(mh_probe_state state, const char *mountpoint, const mh_probe_verdict *v,
			    const mh_probe_route *r, bool via_public, mh_buf *out);

/* ------------------------------------------------------------------ sondes VBS (gnss_qc) */

typedef struct {
	const char *mountpoint;
	double x, y, z;
} mh_vbs_known_base;

/* vbs::nearest_known_base(pos, bases) : indice de la plus proche (première à égalité,
 * total_cmp) et distance (km), ou -1 si aucune. */
NODISCARD ptrdiff_t mh_vbs_nearest_known_base(const double pos[3], const mh_vbs_known_base *b, size_t n, double *km);

typedef struct {
	const char *kind; /* « down », « passthrough », « synthesised », ou nullptr (inchangé) */
	const char *served_by; /* mountpoint d'une base (dans `bases`), ou nullptr */
	bool has_station_id;
	int32_t station_id;
	bool has_pos;
	double pos_lat, pos_lon, pos_dist_km;
} mh_vbs_probe_assessment;

/* store_probe : ce que sert le point de montage VBS d'après la fenêtre `w` d'une sonde placée en
 * (lat, lon) ; `bases` : bases ayant une position de référence (non archivées). */
void mh_vbs_probe_assess(const mh_qc_window *w, double lat, double lon, const mh_vbs_known_base *bases, size_t nb,
			 mh_vbs_probe_assessment *out);
/* detail : json!({"sats", "bands", "latency_ms", "msg", "score"}) ; événement : json!({"type":
 * "vbs_probe", "probe", "score", "kind", "served_by", "station_id", "frames"}). 0, ou -1. */
NODISCARD int mh_vbs_probe_detail_json(const mh_qc_window *w, mh_buf *out);
NODISCARD int mh_vbs_probe_event_json(const char *probe, const mh_qc_window *w, const mh_vbs_probe_assessment *a,
				      mh_buf *out);
/* Alerte « vbs:probe:silent:<nom> » et son message. */
void mh_vbs_probe_silent_key(const char *probe, mh_buf *out);
void mh_vbs_probe_silent_message(const char *probe, const char *vbs_mountpoint, mh_buf *out);

#endif
