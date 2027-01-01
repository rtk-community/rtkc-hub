/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Port C23 de rover-core/src/fix.rs (lot D) : solution du rover construite phrase après phrase
 * (GGA fait foi ; séries GSA et GSV publiées d'un bloc), instantané sans données périmées, GGA
 * envoyée au caster (gc_build_gga_full de gnss-codec). */
#ifndef RV_FIX_H
#define RV_FIX_H

#include <stddef.h>
#include <stdint.h>

#include "rover/rv_json.h"
#include "rover/rv_nmea.h"

#define RV_GST_STALE_MS 5000
#define RV_GSA_STALE_MS 5000
#define RV_GSV_STALE_MS 15000
#define RV_POSITION_FRESH_MS 5000

typedef enum {
    RV_Q_NONE,
    RV_Q_AUTONOMOUS,
    RV_Q_DGNSS,
    RV_Q_PPS,
    RV_Q_FIXED,
    RV_Q_FLOAT,
    RV_Q_DEAD_RECKONING,
    RV_Q_MANUAL,
    RV_Q_SIMULATION,
    RV_Q_UNKNOWN,
} rv_quality;

rv_quality rv_quality_from_gga(uint8_t code);
bool rv_quality_is_position(rv_quality q);
const char *rv_quality_name(rv_quality q);

typedef struct {
    rv_const constellation;
    uint16_t prn;
    RV_OPT(int16_t, elevation_deg);
    RV_OPT(uint16_t, azimuth_deg);
    RV_OPT(uint8_t, snr_dbhz);
    bool used;
} rv_sat_in_view;

typedef struct {
    bool valid;
    rv_quality quality;
    RV_OPT(uint8_t, quality_code);
    RV_OPT(double, lat);
    RV_OPT(double, lon);
    RV_OPT(double, height_msl_m);
    RV_OPT(double, height_ellipsoidal_m);
    RV_OPT(double, geoid_separation_m);
    RV_OPT(double, sigma_lat_m);
    RV_OPT(double, sigma_lon_m);
    RV_OPT(double, sigma_height_m);
    RV_OPT(double, hdop);
    RV_OPT(double, pdop);
    RV_OPT(double, vdop);
    RV_OPT(double, correction_age_s);
    RV_OPT(uint16_t, reference_station_id);
    RV_OPT(double, speed_mps);
    RV_OPT(double, course_deg);
    bool has_utc_time, has_utc_date;
    char utc_time[32], utc_date[16];
    RV_OPT(uint32_t, satellites_used);
    uint32_t used_by[RV_NCONST]; /* BTreeMap : présent si used_mask */
    uint32_t used_mask;
    RV_OPT(uint32_t, satellites_in_view);
    uint32_t view_by[RV_NCONST];
    uint32_t view_mask;
    rv_sat_in_view *satellites; /* alloués */
    size_t n_satellites;
    RV_OPT(int64_t, updated_ms);
    RV_OPT(rv_utc, utc);
} rv_fix;

void rv_fix_free(rv_fix *f);
rv_fix rv_fix_clone(const rv_fix *f);
/* `serde_json::to_value(&fix)`. */
rj rv_fix_json(const rv_fix *f);
/* `Fix::caster_gga` : faux sans position ; sinon la phrase (avec « \r\n ») ajoutée à d. */
[[nodiscard]] bool rv_fix_caster_gga(const rv_fix *f, int64_t now_ms, ge_ds *d);

/* Ensemble de PRN par constellation (BTreeSet<u16>). */
typedef struct {
    uint16_t *v;
    size_t n, cap;
} rv_prnset;

typedef struct {
    rv_fix fix;
    rv_gga gga; /* Dernière mesure GGA avant agrégation avec GSA/GSV. */
    RV_OPT(int64_t, gst_ms);
    bool gsa_building_on;
    rv_prnset gsa_building[RV_NCONST];
    uint32_t gsa_building_mask; /* constellations présentes (clés de la BTreeMap) */
    rv_prnset gsa_used[RV_NCONST];
    uint32_t gsa_used_mask;
    RV_OPT(int64_t, gsa_ms);
    bool gsv_building_on;
    rv_sat_in_view *gsv_building; /* rangés par (constellation, prn) */
    size_t n_gsv_building, cap_gsv_building;
    rv_sat_in_view *gsv_sats;
    size_t n_gsv_sats;
    uint32_t gsv_in_view[RV_NCONST];
    uint32_t gsv_in_view_mask;
    RV_OPT(int64_t, gsv_ms);
    uint64_t epochs;
} rv_fix_tracker;

void rv_fix_tracker_init(rv_fix_tracker *t);
void rv_fix_tracker_free(rv_fix_tracker *t);
/* `push_line`, `push` : vrai si c'était une GGA (nouvelle époque). */
bool rv_fix_push_line(rv_fix_tracker *t, const char *line, size_t n, int64_t now_ms);
bool rv_fix_push(rv_fix_tracker *t, const rv_sentence *s, int64_t now_ms);
/* `snapshot` (à libérer par rv_fix_free). */
rv_fix rv_fix_snapshot(const rv_fix_tracker *t, int64_t now_ms);
/* `fresh_position` : faux si aucune position récente. */
[[nodiscard]] bool rv_fix_fresh_position(const rv_fix_tracker *t, int64_t now_ms, rv_fix *out);
[[nodiscard]] bool rv_fix_tracker_caster_gga(const rv_fix_tracker *t, int64_t now_ms, ge_ds *d);
/* Émission réseau : dernière position GGA récente et champs effectivement observés. */
[[nodiscard]] bool rv_fix_tracker_ntrip_gga(const rv_fix_tracker *t, int64_t now_ms, ge_ds *d);
static inline bool rv_fix_has_epoch(const rv_fix_tracker *t) { return t->epochs > 0; }

#endif
