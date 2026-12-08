/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Décodage complet d'une trame RTCM3 en JSON. Port de `classify::decode_full_json`
 * (crates/gnss-codec/src/classify.rs) : trame lue par `rtcm_rs::MessageFrame` puis
 * `serde_json::to_value(mf.get_message())` (crate rtcm-rs 0.11.0, tous les messages RTCM 3.4 :
 * 1001–1137, 1230, 1300–1304), et en-tête IGS SSR (4076) par `ssr::decode_igs_ssr_header`.
 *
 * Valeur rendue : un `json_t` de jansson (à libérer par json_decref), écrit comme serde_json
 * par l'écriture JSON du hub (c/rtkc-hub/src/json.c : clés triées, réels de zmij). Formes :
 *   {"Msg1005": {...}}, "Empty", "Corrupt", {"MsgNotSupported": {"message_number": n}},
 *   {"IgsSsr": {...}}, {"Unsupported": 4076}, {"error": "Incomplete" | "NotValid"}.
 * Réels f32 de rtcm-rs : calculés en f32 comme rustc, puis écrits en f64 (serde_json).
 *
 * Tables (champs, fragments, messages) produites depuis les sources de rtcm-rs par
 * c_port/tools/rtcm_rs_tables.py (src/gc_rtcm_tables.h).
 */
#ifndef GC_RTCM_FULL_H
#define GC_RTCM_FULL_H

#include <jansson.h>

#include "gc_common.h"

/* Le décodage Rust panique (le hub coupe alors la connexion sans réponse) ; le C rend
 * "Corrupt". Cas : biais de code 1059/1065 de plus de 390 entrées (`ArrayVec::push` de
 * tinyvec au-delà de sa capacité). */
#define GC_FULL_RUST_PANIC 1

/* `decode_full_json(frame)`. nullptr si la mémoire manque. `*notes` (si fourni) reçoit
 * GC_FULL_RUST_PANIC quand le Rust panique sur cette trame, 0 sinon. */
[[nodiscard]] json_t *gc_decode_full_json(const uint8_t *frame, size_t n, int *notes);

#endif
