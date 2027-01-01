/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Port C23 de rover-core/src/demux.rs (lot D) : démultiplexage incrémental du flux du récepteur
 * (phrases NMEA vérifiées, trames UBX et RTCM3 reconnues, octets parasites comptés), borné en
 * mémoire, sans panique. */
#ifndef RV_DEMUX_H
#define RV_DEMUX_H

#include <stddef.h>
#include <stdint.h>

#include "c_port/compat.h"

#define RV_MAX_UBX_PAYLOAD 8192
#define RV_OSNMA_VERSION 3

typedef enum { RV_ITEM_NMEA, RV_ITEM_UBX, RV_ITEM_RTCM } rv_item_kind;

/* Rapport UBX-SEC-OSNMA issu du récepteur. Ces champs ne qualifient pas sa position. */
typedef struct {
    bool present, enabled, header_authenticated, no_data, inconsistent_data;
    uint8_t service_status, satellites_collecting, satellites_reported, satellites_authenticated;
} rv_osnma_report;

typedef struct {
    rv_item_kind k;
    /* NMEA : la phrase sans fin de ligne ; RTCM : la trame entière. Alloués. */
    uint8_t *data;
    size_t len;
    uint8_t ubx_class, ubx_id;
    uint16_t msg_type;
    rv_osnma_report osnma;
} rv_item;

typedef struct {
    uint64_t nmea_sentences, bad_checksums, malformed, ubx_frames, rtcm_frames, skipped_bytes;
} rv_demux_stats;

typedef struct {
    uint8_t *buf;
    size_t n, cap;
    rv_demux_stats stats;
} rv_demux;

typedef struct {
    rv_item *v;
    size_t n, cap;
} rv_items;

void rv_demux_init(rv_demux *d);
void rv_demux_free(rv_demux *d);
static inline size_t rv_demux_pending(const rv_demux *d) { return d->n; }
/* `push` : ajoute les éléments complets à `out` (à libérer par rv_items_free). */
void rv_demux_push(rv_demux *d, const uint8_t *data, size_t n, rv_items *out);
void rv_items_free(rv_items *it);

void rv_ubx_checksum(const uint8_t *data, size_t n, uint8_t *a, uint8_t *b);
/* `encode_ubx` : trame allouée, longueur dans *len. */
uint8_t *rv_encode_ubx(uint8_t cls, uint8_t id, const uint8_t *payload, size_t n, size_t *len);

#endif
