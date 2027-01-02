/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Contrôle des bases par lignes de base RTK depuis leurs voisines : port de
 * crates/hub/src/rtk.rs. Calculs ici (rtk.c : liaison, message d'un mouvement brusque, appariement
 * des époques, mouvements vus par les liaisons) ; accès à la base dans rtk_db.c.
 */
#ifndef MH_RTK_H
#define MH_RTK_H

#include <stddef.h>
#include <stdint.h>

#include "buf.h"
#include "ppp.h"
#include "gnss_engine/ge_frames.h"
#include "gnss_engine/ge_motion.h"
#include "gnss_engine/ge_time.h"

#include "mh_common.h"

#define MH_RTK_NETWORK_WINDOW_MIN 30
#define MH_RTK_PAIR_TOLERANCE_S 0.02
#define MH_RTK_MOTION_TOL_MS 120000

/* Plus près, une base suit le même mât ou le même bâtiment : elle ne contrôle rien. */
#define MH_RTK_MIN_M 50.0
#define MH_RTK_SAME_SITE "les autres bases proches sont sur la même antenne, ou à moins de 50 m"

/* RtkTarget ; textes nullptr : None. Tous possédés (mh_rtk_targets_free). */
typedef struct {
	char *mountpoint, *origin;
	bool has_ref[3];
	double ref[3];
	char *reference;
	bool has_reference_xyz[3];
	double reference_xyz[3];
	bool has_baseline_km;
	double baseline_km;
	bool has_rank;
	int64_t rank;
	char *antenna, *antenna_serial, *reference_antenna, *reference_antenna_serial;
	char *receiver_model, *reference_receiver_model;
	char *ref_frame, *reference_ref_frame;
	char *announced_antenna, *reference_announced_antenna;
	char *ref_point, *reference_ref_point;
	bool has_arp_height, has_reference_arp_height;
	double arp_height_m, reference_arp_height_m;
	bool same_site; /* une base en direct est à moins de MH_RTK_MIN_M */
} mh_rtk_target;

void mh_rtk_targets_free(mh_rtk_target *t, size_t n);
ge_ref_frame mh_rtk_target_frame(const mh_rtk_target *t);
ge_ref_frame mh_rtk_target_reference_frame(const mh_rtk_target *t);
mh_ref_point mh_rtk_target_point(const mh_rtk_target *t);
mh_ref_point mh_rtk_target_reference_point(const mh_rtk_target *t);
NODISCARD bool mh_rtk_target_declared(const mh_rtk_target *t, double out[3]);
NODISCARD bool mh_rtk_target_reference_pos(const mh_rtk_target *t, double out[3]);
NODISCARD bool mh_rtk_target_is_primary(const mh_rtk_target *t);

/* RtkCounters ; signals possédé par l'appelant. */
typedef struct {
	int64_t n_epochs, n_fixed;
	const char *signals;
} mh_rtk_counters;

/* motion_message : clé (base ou référence désignée) et message, ajoutés à `who` et `msg`. */
void mh_rtk_motion_message(ge_culprit_kind c, const char *base, const char *reference, const double jump[3],
			   mh_buf *who, mh_buf *msg);

/* pair_key : vrai et la seconde ronde, ou faux (None). */
NODISCARD bool mh_rtk_pair_key(ge_epoch t, int64_t *out);

/* Mouvements brusques vus par les liaisons de ce processus (JUMPS du Rust). */
typedef struct {
	ge_jump *v; /* base et reference possédées */
	size_t n, cap;
} mh_rtk_jumps;
void mh_rtk_jumps_free(mh_rtk_jumps *j);

/* Partie sans base de motion_detected : garde les mouvements des 15 dernières minutes, ajoute
 * celui-ci, désigne le coupable et liste (dans `others`, textes possédés par `j`) les bases dont la
 * liaison avec la référence coupable a vu le même mouvement. -1 si la mémoire manque. */
NODISCARD int mh_rtk_jumps_record(mh_rtk_jumps *j, const char *base, const char *reference, const double jump[3],
				  int64_t now_ms, ge_culprit_kind *c, const char ***others, size_t *n_others);

#endif
