/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * PPP temps réel sur les bases, accès à la base : port de crates/hub/src/ppp.rs (settings,
 * targets, set_status, store_solution, check_offset, adopt_reference, store_atmo). Requêtes du
 * Rust mot pour mot.
 */
#ifndef MH_PPP_DB_H
#define MH_PPP_DB_H

#include "buf.h"
#include "compat.h"
#include "db.h"
#include "ppp.h"

/* PppSettings ; ssr_mountpoint possédé (mh_ppp_settings_free). */
typedef struct {
	char *ssr_mountpoint;
	double interval_s, log_interval_s, offset_warn_m;
	bool ar, atmo, iono_constraint, combined_enabled;
	double rtk_max_km;
	int32_t rtk_neighbours;
} mh_ppp_settings;
void mh_ppp_settings_free(mh_ppp_settings *s);
/* serde_json::to_string(&PppSettings), ajouté à `out`. */
void mh_ppp_settings_json(const mh_ppp_settings *s, mh_buf *out);

/* Target ; textes nullptr : None. Tous possédés (mh_ppp_targets_free). */
typedef struct {
	char *mountpoint, *origin;
	bool has_ref[3];
	double ref[3];
	char *antenna, *antenna_serial, *ref_frame, *announced_antenna, *ref_point;
	bool has_arp_height;
	double arp_height_m;
	/* Propre au hub C : ppp_mean_settings (migration 0191), noté avec la moyenne. */
	char *mean_settings;
	/* Propre au hub C : date et vitesse de la position de référence. */
	mh_ref_date ref_date;
} mh_ppp_target;
void mh_ppp_targets_free(mh_ppp_target *t, size_t n);
/* Target::ref_point, reference, frame. */
mh_ref_point mh_ppp_target_ref_point(const mh_ppp_target *t);
NODISCARD bool mh_ppp_target_reference(const mh_ppp_target *t, double out[3]);
ge_ref_frame mh_ppp_target_frame(const mh_ppp_target *t);

/* Erreurs (Err du Rust) : -1 et le texte dans `err`. */
NODISCARD int mh_ppp_settings_load(mh_db *db, mh_ppp_settings *s, mh_buf *err);
NODISCARD int mh_ppp_targets(mh_db *db, mh_ppp_target **out, size_t *n, mh_buf *err);
void mh_ppp_set_status(mh_db *db, const char *mp, const char *status, const char *detail);
/* `reference`, `ssr_age_s` : nullptr pour None. `mean_settings` (propre au hub C) : réglages avec lesquels
 * `mean` a été calculée, écrits dans la même requête ; nullptr : inconnus, la moyenne n'est pas adoptable. */
NODISCARD int mh_ppp_store_solution(mh_db *db, const char *mp, const ge_ppp_solution *s, const double *reference,
				    const mh_ppp_mean *mean, const char *mean_settings, const char *ssr_mountpoint, const double *ssr_age_s,
				    const mh_ppp_feed *feed, bool log, mh_buf *err);
void mh_ppp_check_offset(mh_db *db, const char *mp, const ge_ppp_solution *s, const double *reference, double warn_m,
			 const char *frame_hint);
/* 1 et la position adoptée, 0 (None), ou -1 (Err). Port du Rust, employé par la comparaison seulement
 * (tools/compare_ppp.py) : le hub adopte par src/routes_adoption.c, qui contrôle point et réglages. */
NODISCARD int mh_ppp_adopt_reference(mh_db *db, const char *mp, int64_t min_n, double pos[3], int64_t *n,
				     mh_buf *err);
NODISCARD int mh_ppp_store_atmo(mh_db *db, const ge_station_atmo *a, mh_buf *err);

#endif
