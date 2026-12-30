/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Post-traitement cinématique (crates/hub/src/ppk.rs) : décodage d'un journal de rover borné
 * (decode_bounded) et des observations archivées de la base (decode), appariement des époques à
 * 50 ms et ligne de base (port C de gnss-engine : ge_baseline), sortie CSV et bilan (Summary).
 * Le chemin RINEX du banc « lignes de base réelles » (read_rinex_pair, rinex_setup, window) est
 * dans ppk_rinex.c (commande `ppk` de mh-ppp).
 */
#ifndef MH_PPK_H
#define MH_PPK_H

#include <jansson.h>
#include <stddef.h>

#include "buf.h"
#include "compat.h"
#include "gnss_engine/ge_eph.h"
#include "gnss_engine/ge_obs.h"
#include "gnss_engine/ge_ppp.h"
#include "ppk_date.h"

#define MH_PPK_DEFAULT_Q 1500.0
#define MH_PPK_MAX_COMPUTE_S 600

/* ppk::Decoded (frames et position : non gardés, le service ne s'en sert pas). */
typedef struct {
	ge_epoch_obs *epochs;
	size_t n, cap;
	ge_nav_store nav;
} mh_ppk_decoded;

void mh_ppk_decoded_free(mh_ppk_decoded *d);
/* decode_bounded : 0, ou -1 et la raison du refus (texte du Rust) dans `err`. */
NODISCARD int mh_ppk_decode_bounded(const uint8_t *bytes, size_t n, double near_unix_s, mh_ppk_decoded *out, char *err,
				    size_t el);
/* decode : 0, ou -1 (mémoire). */
NODISCARD int mh_ppk_decode(const uint8_t *bytes, size_t n, double near_unix_s, mh_ppk_decoded *out);

/* ppk::PpkEpoch */
typedef struct {
	double t_unix, lat, lon, h, x, y, z;
	bool fixed;
	double sigma_e, sigma_n, sigma_u;
	size_t n_sat;
	double ratio;
} mh_ppk_epoch;

/* ppk::Summary */
typedef struct {
	size_t rover_epochs, base_epochs, paired, solved, fixed, errors;
	size_t withdrawn; /* époques calculées puis retirées : position démentie ou non vérifiée par les codes */
	size_t downgraded; /* époques rendues, précision non confirmée par les codes : jamais « fixed », sigma élargis */
	double fixed_pct;
	bool has_first, has_last, has_baseline, has_sigma, has_nsat, has_interval;
	double first_unix, last_unix, baseline_km, mean_sigma_h_fixed_mm, mean_sigma_u_fixed_mm, n_sat_mean, interval_s;
	char *last_error; /* nullptr : None */
	uint32_t min_arc_epochs;
} mh_ppk_summary;

/* ppk::Options (champs à zéro : valeurs par défaut du Rust). Antennes empruntées. */
typedef struct {
	double q;
	bool avoid_gps_l2w_base, avoid_gps_l2w_rover;
	double deadline_mono_s; /* 0 : sans échéance */
	const ge_antenna_model *base_antenna, *rover_antenna; /* nullptr : None */
	const gc_constellation *systems; /* nullptr : None */
	size_t n_systems;
	bool has_elevation_mask;
	double elevation_mask_deg;
	double rover_arp_offset_enu[3];
} mh_ppk_options;

/* ppk::run : 0, ou -1 (mémoire). Époques allouées (free) et bilan (mh_ppk_summary_free) ; si
 * `signals` n'est pas nul, Result_::signals (chaîne allouée). */
NODISCARD int mh_ppk_run(const mh_ppk_decoded *base, const mh_ppk_decoded *rover, const ge_nav_store *nav,
			 const double base_pos[3], const mh_ppk_options *o, mh_ppk_epoch **out, size_t *nout,
			 mh_ppk_summary *s, char **signals);
void mh_ppk_summary_free(mh_ppk_summary *s);
/* « done » : au moins 90 % des époques du rover ont une position rendue ; sinon « partial ». */
NODISCARD const char *mh_ppk_state(const mh_ppk_summary *s);
/* serde_json::to_value(&summary) */
NODISCARD json_t *mh_ppk_summary_json(const mh_ppk_summary *s);
/* ppk::csv */
void mh_ppk_csv(const mh_ppk_epoch *e, size_t n, mh_buf *out);
/* Bloc de calcul de rover_ppk::run_job_inner : date du journal (ppk_date.h, propre au hub C), journal du rover borné, heures de l'archive de la
 * base sur [⌊début − 1⌋, ⌈fin + 1⌉], décodage, éphémérides réunies, ligne de base, CSV. */
typedef struct {
	const char *archive_dir, *mountpoint;
	const uint8_t *rover;
	size_t rover_len;
	double base_pos[3];
	double q;
	const char *base_receiver;
	double now_s;
	double deadline_mono_s;
	bool a_near; /* date donnée avec la demande */
	double near_s;
} mh_ppk_job;

typedef struct {
	mh_ppk_summary summary;
	int64_t from_s, to_s;
	mh_buf csv;
	/* Date du journal ; `date_utile` (juste aussi après un échec) : mesures lues, date à annoncer. */
	mh_ppk_date date;
	bool date_utile;
} mh_ppk_result;

/* 0, ou -1 et le texte de l'erreur du Rust (anyhow) dans `err`. */
NODISCARD int mh_ppk_compute(const mh_ppk_job *j, mh_ppk_result *r, char *err, size_t el);
void mh_ppk_result_free(mh_ppk_result *r);

/* Horloge monotone (s), pour l'échéance. */
double mh_ppk_mono_s(void);

#endif
