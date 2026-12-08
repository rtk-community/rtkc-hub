/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Couplage RTK + PPP des bases : port de crates/hub/src/hybrid.rs. Les solutions RTK (liaison
 * principale) et PPP d'une même base sont appariées par époque et passées au coupleur du moteur
 * (ge_hybrid) ; l'état est écrit dans base_hybrid_state, l'historique dans base_hybrid, et un
 * désaccord durable ouvre l'alerte « hybrid:inconsistent:<base> ».
 *
 * Différence de forme avec le Rust : l'heure courante (Horodate::now() du Rust) est passée en
 * paramètre (`now_ms`), et le hub n'a pas de verrou (un seul fil l'emploie).
 */
#ifndef MH_HYBRID_H
#define MH_HYBRID_H

#include <stddef.h>
#include <stdint.h>

#include "buf.h"
#include "db.h"
#include "gnss_engine/ge_frames.h"
#include "gnss_engine/ge_hybrid.h"
#include "gnss_engine/ge_ppp.h"

#include "mh_common.h"

#define MH_HYBRID_INCONSISTENT_ALERT_MS 600000

typedef struct {
	uint64_t n_fused, n_single, n_inconsistent, n_refused;
} mh_hybrid_counters;

/* Step ; mountpoint et rtk_reference possédés (mh_hybrid_step_free). */
typedef struct {
	char *mountpoint;
	ge_epoch t;
	char *rtk_reference;
	bool ok;
	ge_hy_output out;     /* si ok */
	ge_hy_refusal refusal; /* sinon */
	mh_hybrid_counters counters;
	bool has_last_fused;
	int64_t last_fused_ms;
	bool has_inconsistent_since;
	int64_t inconsistent_since_ms;
	bool log;
} mh_hybrid_step;

void mh_hybrid_step_free(mh_hybrid_step *s);
const char *mh_hybrid_step_mode(const mh_hybrid_step *s);
/* Step::detail, ajouté à `out`. */
void mh_hybrid_step_detail(const mh_hybrid_step *s, mh_buf *out);

typedef struct mh_hybrid_slot mh_hybrid_slot;
typedef struct {
	mh_hybrid_slot *slots;
	size_t n, cap;
} mh_hybrid_hub;

void mh_hybrid_hub_free(mh_hybrid_hub *h);
/* HybridHub::branch */
ge_hy_branch mh_hybrid_branch(ge_hy_kind kind, const ge_ppp_solution *s, ge_ref_frame frame);
/* on_rtk (0, ou -1 si la mémoire manque). */
NODISCARD int mh_hybrid_on_rtk(mh_hybrid_hub *h, const char *mp, const char *reference, const ge_hy_branch *b,
			       int64_t now_ms);
void mh_hybrid_reset(mh_hybrid_hub *h, const char *mp);
/* on_ppp : 1 et *step, 0 (None), -1 (mémoire). */
NODISCARD int mh_hybrid_on_ppp(mh_hybrid_hub *h, const char *mp, const ge_hy_branch *b, int64_t now_ms,
			       mh_hybrid_step *step);
/* store : 0, ou -1 et l'erreur (Err du Rust). */
NODISCARD int mh_hybrid_store(mh_db *db, const mh_hybrid_step *s, const double *declared, int64_t now_ms,
			      mh_buf *err);

#endif
