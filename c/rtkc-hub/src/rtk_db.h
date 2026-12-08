/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Lignes de base RTK des bases, accès à la base : port de crates/hub/src/rtk.rs (targets,
 * set_status, store_solution, set_antennas, prune_links, motion_detected, motion_cleared,
 * run_network). Requêtes du Rust mot pour mot.
 */
#ifndef MH_RTK_DB_H
#define MH_RTK_DB_H

#include "buf.h"
#include "db.h"
#include "ppp.h"
#include "rtk.h"
#include "gnss_engine/ge_ppp.h"

#include "mh_common.h"

/* Erreurs (Err du Rust) : -1 et le texte dans `err`. */
NODISCARD int mh_rtk_targets(mh_db *db, mh_rtk_target **out, size_t *n, mh_buf *err);
void mh_rtk_set_status(mh_db *db, const mh_rtk_target *t, const char *status, const char *detail);
NODISCARD int mh_rtk_store_solution(mh_db *db, const mh_rtk_target *t, const ge_ppp_solution *s,
				    const double reference_used[3], const mh_ppp_mean *mean, const mh_rtk_counters *c,
				    bool log, mh_buf *err);
void mh_rtk_set_antennas(mh_db *db, const mh_rtk_target *t, const char *note);
/* keep : paires (base, référence), 2·n textes. */
void mh_rtk_prune_links(mh_db *db, const char *const *keep, size_t n);
void mh_rtk_motion_detected(mh_db *db, mh_rtk_jumps *j, const char *base, const char *reference,
			    const double jump[3], int64_t now_ms);
void mh_rtk_motion_cleared(mh_db *db, const char *base, const char *reference);

/* NetworkSummary ; textes possédés (mh_rtk_network_summary_free). */
typedef struct {
	size_t stations, links;
	char **moved, **ambiguous;
	size_t n_moved, n_ambiguous;
} mh_rtk_network_summary;
void mh_rtk_network_summary_free(mh_rtk_network_summary *s);
/* serde_json::to_string(&NetworkSummary), ajouté à `out`. */
void mh_rtk_network_summary_json(const mh_rtk_network_summary *s, mh_buf *out);
/* run_network ; `now_s` : Horodate::now().timestamp() du Rust (époque des changements de repère). */
NODISCARD int mh_rtk_run_network(mh_db *db, double warn_m, int64_t now_s, mh_rtk_network_summary *out, mh_buf *err);

#endif
