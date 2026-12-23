/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Suivi du ciel et des signaux d'une base (crates/hub/src/sky.rs) : azimut et élévation des
 * satellites (éphémérides du flux, sinon du magasin commun, et position de la station), C/N0
 * médian par signal, sauts, « suite » des messages RTCM (salves, cadence, gigue, intervalles par
 * type, datation des époques), qualité par signal (SigQcWindow), identifiants de station ; et
 * repérage de deux points de montage qui portent les mêmes observations (DuplicateWatch).
 *
 * Le calcul GNSS est celui de c_port (ge_feeder, ge_nav_store, ge_eph_state,
 * ge_azimuth_elevation, ge_signal_qc). Sorties JSON écrites comme json!(sats) et
 * to_value(&suite) (valeurs serde_json : clés triées). Fonctions pures : comparées à l'oracle
 * Rust (oracle-qc, commandes « ciel » et « doublons ») et fuzzées.
 *
 * Écart connu (non déterminisme du Rust) : à égalité de fréquence entre deux salves, le Rust
 * choisit son motif dans l'ordre d'un HashMap (au hasard) ; le C prend le plus petit dans l'ordre
 * des octets. De même pour deux flux également identiques dans DuplicateWatch (le C garde le
 * premier vu).
 */
#ifndef MH_SKY_H
#define MH_SKY_H

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

#include "buf.h"
#include "compat.h"

#include "gnss_engine/ge_eph.h"
#include "gnss_engine/ge_models.h"
#include "gnss_engine/ge_sigqc.h"
#include "gnss_engine/ge_stream.h"

/* SharedNav : éphémérides mises en commun entre les bases suivies. */
typedef struct {
	pthread_mutex_t mu;
	ge_nav_store nav;
} mh_shared_nav;

void mh_shared_nav_init(mh_shared_nav *s);
void mh_shared_nav_free(mh_shared_nav *s);

typedef struct {
	char sig[16];
	double *v;
	size_t n, cap;
} mh_sky_cnr;

typedef struct {
	gc_sat sat;
	mh_sky_cnr *cnr;
	size_t ncnr;
	uint32_t n, slips;
	bool has_az;
	double az, el;
} mh_sky_acc;

typedef struct {
	char *key; /* motif de la salve : types séparés par une espace, sans limite (String) */
	uint32_t n;
} mh_sky_count;

typedef struct {
	int64_t *t;
	size_t n, cap;
} mh_sky_times;

typedef struct {
	ge_feeder feeder;
	mh_shared_nav *shared;
	size_t shared_sync_n;
	gc_framer framer;
	ge_signal_qc sigqc;
	bool has_station;
	double station[3];
	ge_geodetic geo;
	mh_sky_acc *sats;
	size_t nsats, cap_sats;
	uint16_t *burst;
	size_t nburst, cap_burst;
	int64_t last_frame_ms;
	mh_sky_times burst_starts;
	mh_sky_count *bursts;
	size_t nbursts, cap_bursts;
	mh_sky_times *type_times; /* MH_SKY_TYPES cases */
	int64_t window_start_ms;
	double *fracs;
	size_t nfracs, cap_fracs;
	uint32_t phases, half_cycles;
	char (*signals)[24]; /* triés, sans doublon */
	size_t nsignals, cap_signals;
	uint16_t station_ids[64]; /* triés, sans doublon (64 au plus gardés) */
	size_t nstation_ids;
	bool has_primary;
	uint16_t primary_id;
	bool oom;
} mh_sky;

/* Instantané d'un satellite (SatSnap), pour DuplicateWatch. */
typedef struct {
	char sat[16];
	char (*cnr_key)[16];
	double *cnr_val;
	size_t ncnr;
} mh_sat_snap;

typedef struct {
	mh_sat_snap *s;
	size_t n;
	mh_buf sats_json;  /* json!(sats) */
	mh_buf suite_json; /* to_value(&suite) */
	uint32_t bursts;   /* suite.bursts */
} mh_sky_window;

/* SkyAnalyzer::new(station) ; `station` nullptr : None (ou position nulle : ignorée). */
NODISCARD int mh_sky_init(mh_sky *a, const double *station);
void mh_sky_free(mh_sky *a);
void mh_sky_set_station(mh_sky *a, const double *station);
/* with_shared_nav : magasin commun (emprunté, partagé entre fils). */
void mh_sky_set_shared(mh_sky *a, mh_shared_nav *shared);
/* En direct, l'UTC date les observations GNSS. Les salves et la fermeture de fenêtre
 * utilisent la même horloge monotone, indépendante des remises à l'heure. */
void mh_sky_push_at(mh_sky *a, const uint8_t *data, size_t n, int64_t utc_ms, int64_t arrival_ms);
/* En relecture, une seule chronologie simule les deux horloges. */
void mh_sky_push(mh_sky *a, const uint8_t *data, size_t n, int64_t now_ms);
/* now_ms doit provenir de la même horloge que arrival_ms de mh_sky_push_at.
 * close_window(now_ms) : 0, ou -1 (mémoire). `w` à libérer par mh_sky_window_free. */
NODISCARD int mh_sky_close_window(mh_sky *a, int64_t now_ms, mh_sky_window *w);
void mh_sky_window_free(mh_sky_window *w);

/* Fonctions pures de sky.rs (essais) : intervals, epoch_grid, cnr_overlap, looks_duplicated…. */
void mh_sky_intervals(const int64_t *t, size_t n, bool *has, double *mean, double *jitter);
void mh_sky_epoch_grid(const double *f, size_t n, bool has_cadence, double cadence, bool *has, double *grid,
		       double *median, double *worst);
void mh_sky_cnr_overlap(const mh_sat_snap *a, size_t na, const mh_sat_snap *b, size_t nb, size_t *common,
			size_t *equal);
NODISCARD bool mh_sky_coarse_cnr(const mh_sat_snap *a, size_t n);
NODISCARD bool mh_sky_looks_duplicated(size_t common, size_t equal, bool strict);

/* DuplicateWatch */
typedef enum { MH_DUP_DUPLICATE, MH_DUP_DISTINCT, MH_DUP_CLEARED, MH_DUP_PENDING } mh_dup_kind;
typedef struct {
	mh_dup_kind kind;
	const char *other; /* MH_DUP_DUPLICATE : mountpoint de l'autre flux, à la watch (jusqu'à mh_dup_free) */
	size_t common, equal;
} mh_dup_verdict;

typedef struct mh_dup_entry mh_dup_entry;
typedef struct {
	mh_dup_entry *e;
	size_t n, cap;
} mh_dup_watch;

void mh_dup_init(mh_dup_watch *w);
void mh_dup_free(mh_dup_watch *w);
/* observe : fenêtre de `mp` close à `at_ms` ; `group` : banc (ou nullptr). 0, ou -1 (mémoire). */
NODISCARD int mh_dup_observe(mh_dup_watch *w, const char *mp, int64_t at_ms, const mh_sat_snap *sats, size_t n,
			     int64_t max_age_ms, const char *group, mh_dup_verdict *out);

#endif
