/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Outils RTCM3 de l'inspection d'un flux (ops::inspect), portés de gnss-codec : tramage
 * (frame::Framer : préambule 0xD3, longueur sur 10 bits, CRC-24Q, resynchronisation octet par
 * octet), famille d'un numéro de message (classify::family) et en-tête MSM
 * (msm::decode_msm_header, bands). Le décodage complet est celui de c_port (gc_rtcm_full.c).
 * Fonctions pures (fuzzées : fuzz_rtcm).
 */
#ifndef MH_RTCM_INSPECT_H
#define MH_RTCM_INSPECT_H

#include <jansson.h>
#include <stdint.h>

#include "buf.h"
#include "compat.h"

typedef struct {
	uint8_t *buf;
	size_t len, cap, pos;
	uint64_t discarded, crc_errors;
} mh_framer;

void mh_framer_init(mh_framer *f);
void mh_framer_free(mh_framer *f);
/* Framer::push : 0, ou -1 (mémoire). */
NODISCARD int mh_framer_push(mh_framer *f, const uint8_t *d, size_t n);
/* Framer::next_frame : vrai et la trame (pointe dans le tampon, valable jusqu'à l'appel suivant). */
NODISCARD bool mh_framer_next(mh_framer *f, const uint8_t **frame, size_t *n);

/* classify::family, sérialisée en snake_case (« msm », « legacy_obs »…). */
const char *mh_rtcm_family(uint16_t msg_type);
/* frame::msg_type de la charge utile (0 si moins de 2 octets). */
uint16_t mh_rtcm_msg_type(const uint8_t *payload, size_t n);
/* Objet « msm » de l'inspection ({constellation, level, satellites, bands, cells, epoch}) si la
 * charge utile est un en-tête MSM valide, sinon nullptr (et *nomem si la mémoire manque). */
NODISCARD json_t *mh_rtcm_msm_json(const uint8_t *payload, size_t n, bool *nomem);

#endif
