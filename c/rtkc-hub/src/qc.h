/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Contrôle qualité d'un flux RTCM par fenêtres (crates/hub/src/qc.rs) : Analyzer (push,
 * close_window : compteurs, satellites et bandes des MSM, latence par époque et par
 * constellation, dernières 1005/1033/1230/éphémérides, score santé sur 100) et compare_bench
 * (écart de chaque ARP d'un banc à la moyenne). Le décodage est celui de c_port (gc_framer,
 * gc_family_of, gc_decode_msm_header, gc_msm_bands, gc_latency_ms, gc_decode_1005/1033).
 *
 * Sorties JSON écrites comme serde_json (QcWindow, et chacun de ses champs tel que gnss_qc les
 * écrit en base). Fonctions pures : comparées à l'oracle Rust (oracle-qc) et fuzzées.
 */
#ifndef MH_QC_H
#define MH_QC_H

#include <stddef.h>
#include <stdint.h>

#include "buf.h"
#include "compat.h"

#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_geo.h"
#include "gnss_codec/gc_station.h"

#include "temoin_qc.h"

enum { MH_QC_TYPES = 4096, MH_QC_CONST = 7 };

typedef struct {
	gc_constellation c;
	int64_t key;
} mh_qc_epoch;

typedef struct {
	char mountpoint[256];
	gc_framer framer;
	mh_temoin temoin;
	bool has_ref;
	gc_ecef reference;
	/* fenêtre courante */
	uint64_t bytes;
	uint32_t frames;
	uint64_t crc_base;
	uint32_t msg_counts[MH_QC_TYPES];
	uint64_t msg_bytes[MH_QC_TYPES]; /* octets des trames par type (propre au hub C, collecte « rtcm ») */
	bool has_last[MH_QC_TYPES];
	int64_t last_by_type[MH_QC_TYPES];
	uint64_t sats[MH_QC_CONST]; /* bit s-1 : satellite s (1..64) */
	bool sats_seen[MH_QC_CONST];
	const char *bands[MH_QC_CONST][32];
	size_t nbands[MH_QC_CONST];
	bool bands_seen[MH_QC_CONST];
	mh_qc_epoch *epochs;
	size_t nepochs, cap_epochs;
	double *latencies;
	size_t nlat, cap_lat;
	/* d'une fenêtre à l'autre */
	bool has_1005, has_1033, has_1230, has_eph;
	int64_t last_1005, last_1033, last_1230, last_eph;
	bool glonass_seen;
	/* Dernière référence 1005 ou 1006 de cette fenêtre, sans la hauteur ajoutée. */
	int64_t recu_position_ms;
	bool has_position;
	gc_station_position last_position;
	bool has_receiver;
	gc_receiver_info last_receiver;
	bool has_data;
	int64_t last_data_ms;
	bool oom; /* mémoire refusée : la fenêtre est incomplète */
} mh_qc_analyzer;

/* Bilan d'une fenêtre (QcWindow) : texte JSON de chaque champ écrit comme serde_json. */
typedef struct {
	uint32_t window_s;
	char temoin[MH_T_JSON];
	uint64_t bytes;
	uint32_t frames, crc_errors, epochs;
	bool has_latency;
	double latency_ms_avg, latency_ms_max;
	bool has_1005, has_1033, has_1230, has_eph;
	/* Dernière référence 1005 ou 1006 de cette fenêtre, sans la hauteur ajoutée. */
	int64_t recu_position_ms;
	bool has_position;
	gc_station_position position;
	bool has_pos_dev;
	double pos_dev_m;
	bool has_receiver;
	gc_receiver_info receiver;
	uint32_t score;
	uint32_t total_sats;
	mh_buf msg_counts, last_by_type, sats, bands, score_detail; /* JSON */
	mh_buf msg_bytes; /* {"type": octets} : propre au hub C, hors du JSON de la fenêtre (collecte « rtcm ») */
	mh_buf json; /* serde_json::to_string(&QcWindow) */
} mh_qc_window;

/* Analyzer::new (mountpoint copié, tronqué à 255 octets ; `reference` nullptr : None). */
void mh_qc_init(mh_qc_analyzer *a, const char *mountpoint, const gc_ecef *reference);
void mh_qc_free(mh_qc_analyzer *a);
void mh_qc_set_reference(mh_qc_analyzer *a, const gc_ecef *reference);
/* push : octets reçus à `now_ms`, trames extraites et comptées ; rend leur nombre. */
size_t mh_qc_push(mh_qc_analyzer *a, const uint8_t *data, size_t n, int64_t now_ms);
/* Même chose, `fn` appelée pour chaque trame rendue (le Vec<Frame> que rend push en Rust). */
typedef void (*mh_qc_frame_fn)(void *ctx, const gc_frame *f);
size_t mh_qc_push_frames(mh_qc_analyzer *a, const uint8_t *data, size_t n, int64_t now_ms, mh_qc_frame_fn fn,
			 void *ctx);
/* close_window : 0, ou -1 (mémoire). `w` à libérer par mh_qc_window_free. */
NODISCARD int mh_qc_close_window(mh_qc_analyzer *a, uint32_t window_s, int64_t now_ms, mh_qc_window *w);
void mh_qc_window_free(mh_qc_window *w);
/* Part des candidats rejetés au contrôle CRC, ou NAN si aucun candidat. */
double mh_qc_part_crc(uint32_t frames, uint32_t crc_errors);
/* receiver (ReceiverInfo) en JSON, comme json!(r) ; `position` (StationPosition) de même. */
void mh_qc_receiver_json(const gc_receiver_info *r, mh_buf *out);
void mh_qc_position_json(const gc_station_position *p, mh_buf *out);

/* compare_bench : membres (mountpoint, score ou -1, satellites, position ou nullptr, récepteur ou
 * nullptr), écrits comme serde_json::to_string(&Vec<BenchMember>). */
typedef struct {
	const char *mountpoint;
	int64_t score; /* -1 : None */
	uint32_t sats;
	const gc_station_position *position;
	const char *receiver;
	size_t receiver_len;
} mh_bench_input;
void mh_qc_compare_bench(const mh_bench_input *m, size_t n, mh_buf *out, double *east, double *north, double *up,
			 bool *has_enu);

#endif
