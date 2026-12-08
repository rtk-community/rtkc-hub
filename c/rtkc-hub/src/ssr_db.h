/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Combinaison de flux SSR, accès à la base : port de crates/hub/src/ssr.rs (config, sources,
 * set_source_status, store_source_stats, store_daily, store_source_comparison, set_state,
 * fresh_station_atmo, set_active). Requêtes du Rust mot pour mot.
 *
 * L'heure (Horodate::now du Rust : relevé quotidien par minute) est donnée par l'appelant.
 */
#ifndef MH_SSR_DB_H
#define MH_SSR_DB_H

#include "buf.h"
#include "compat.h"
#include "db.h"
#include "ssr.h"
#include "gnss_engine/ge_atmo.h"
#include "gnss_engine/ge_combine.h"

/* Erreurs (Err du Rust) : -1 et le texte dans `err`. */
NODISCARD int mh_ssr_config_load(mh_db *db, mh_ssr_config *c, mh_buf *err);
/* sources(enabled_only) : tableau alloué (mh_ssr_sources_free). */
NODISCARD int mh_ssr_sources_load(mh_db *db, bool enabled_only, mh_ssr_source **out, size_t *n, mh_buf *err);
void mh_ssr_sources_free(mh_ssr_source *s, size_t n);

/* SourceStats ; textes possédés (mh_ssr_stats_free). */
typedef struct {
	uint16_t type;
	uint64_t n;
} mh_ssr_msg_count;
typedef struct {
	uint64_t bytes, frames, messages;
	mh_ssr_msg_count *msg_counts; /* triés par type (BTreeMap) */
	size_t n_msg_counts, cap_msg_counts;
	size_t n_sats, n_orbit, n_clock, n_code_bias, n_phase_bias, n_eph;
	bool has_age_orbit, has_age_clock;
	double age_orbit_s, age_clock_s;
	bool has_provider_id, has_solution_id;
	uint16_t provider_id;
	uint8_t solution_id;
	int64_t last_rx_ms;
	char *crs_announced;   /* nullptr : None */
	const char *crs_check; /* texte statique, nullptr : None */
	uint64_t stale_rejected, older_ignored;
} mh_ssr_stats;
void mh_ssr_stats_free(mh_ssr_stats *s);
/* Copie profonde ; -1 si la mémoire manque. */
NODISCARD int mh_ssr_stats_copy(const mh_ssr_stats *s, mh_ssr_stats *out);
/* `*msg_counts.entry(t).or_default() += 1` ; -1 si la mémoire manque. */
NODISCARD int mh_ssr_stats_count(mh_ssr_stats *s, uint16_t type);

void mh_ssr_set_source_status(mh_db *db, int64_t id, const char *status, const char *detail);
NODISCARD int mh_ssr_store_source_stats(mh_db *db, const mh_ssr_source *src, const char *status,
					const mh_ssr_stats *s, mh_buf *err);
/* store_source_comparison (et store_daily) ; `now_ms` : Horodate::now() en millisecondes. */
void mh_ssr_store_source_comparison(mh_db *db, int64_t id, const ge_sys_value *clock_offset, size_t n_off,
				    const double rms[4], size_t n_used, size_t n_rejected, size_t n_compared,
				    int64_t now_ms);
/* Oubli des relevés quotidiens notés (DAILY_LAST), pour les essais. */
void mh_ssr_daily_reset(void);

/* CombinedState ; `sats` et `atmo` : textes JSON (serde_json), `atmo` nullptr pour None. */
typedef struct {
	size_t n_sats, n_providers, n_eph;
	double spread_orbit_m, spread_clock_m;
	uint64_t messages_sent, bytes_sent;
	uint8_t iod_ssr;
	const char *sats;
	const char *atmo;
} mh_ssr_combined_state;
/* set_state ; `st` nullptr : None. */
void mh_ssr_set_state(mh_db *db, const char *status, const char *detail, const mh_ssr_combined_state *st);

/* fresh_station_atmo : tableau alloué (chaque élément par ge_station_atmo_free, puis free). */
NODISCARD int mh_ssr_fresh_station_atmo(mh_db *db, double max_age_s, ge_station_atmo **out, size_t *n,
					mh_buf *err);
/* serde_json::from_value::<Vec<SlantIono>>(v).unwrap_or_default() sur le texte JSON `s` (jsonb) :
 * 0 (tableau éventuellement vide), ou -1 si la mémoire manque. */
NODISCARD int mh_ssr_slants_parse(const char *s, size_t n, ge_slant_iono **out, size_t *count);
void mh_ssr_set_active(mh_db *db, const int64_t *ids, size_t n);

#endif
