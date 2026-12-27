/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Flux d'éphémérides du réseau (crates/hub/src/ephstream.rs, EphStore) : les éphémérides (1019,
 * 1020, 1041, 1042, 1044, 1045, 1046) reçues de toutes les bases suivies, dédoublonnées par
 * satellite, type de message et numéro de publication ; chaque nouvelle part aussitôt, le jeu
 * complet encore valide est rediffusé toutes les 30 s, les périmées sont oubliées. Identité et
 * validité des messages : c_port (gc_ephemeris_id, gc_validity_s).
 *
 * Arithmétique des instants : enveloppante, comme le Rust compilé en release.
 */
#ifndef MH_EPHSTREAM_H
#define MH_EPHSTREAM_H

#include <stddef.h>
#include <stdint.h>

#include "compat.h"
#include "gnss_codec/gc_eph.h"

/* REBROADCAST_S */
#define MH_EPH_REBROADCAST_S 30

typedef struct {
	gc_eph_id id;
	uint8_t *raw; /* trame entière */
	size_t len;
	int64_t first_ms, last_sent_ms;
	uint32_t precedente;
	bool a_precedente;
} mh_eph_entry;

typedef struct {
	mh_eph_entry *e;
	size_t n, cap;
	uint64_t received, published, duplicates;
} mh_eph_store;

/* Trames rendues par due (chacune allouée). */
typedef struct {
	uint8_t **raw;
	size_t *len;
	size_t n;
} mh_eph_frames;

void mh_eph_init(mh_eph_store *s);
void mh_eph_free(mh_eph_store *s);
/* push(f, now_ms) sur une trame entière (`raw`, `len`, telle que le Framer la rend) : 1 (éphéméride
 * nouvelle, identité dans *id), 0 (None), -1 (mémoire). */
NODISCARD int mh_eph_push(mh_eph_store *s, const uint8_t *raw, size_t len, int64_t now_ms, gc_eph_id *id);
/* due(now_ms) : 0 (trames dans *out, à libérer par mh_eph_frames_free), -1 (mémoire). */
NODISCARD int mh_eph_due(mh_eph_store *s, int64_t now_ms, mh_eph_frames *out);
void mh_eph_frames_free(mh_eph_frames *f);
/* summary() : nombre de satellites par système, systèmes dans l'ordre des caractères ; rend le
 * nombre de systèmes écrits (au plus `cap`). */
size_t mh_eph_summary(const mh_eph_store *s, char *sys, size_t *count, size_t cap);

#endif
