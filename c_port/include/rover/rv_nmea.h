/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Port C23 de rover-core/src/nmea.rs (lot D) : phrases NMEA 0183 du récepteur (GGA, GST, RMC,
 * GSA, GSV, VTG), somme de contrôle obligatoire, aucune panique. Les champs sont empruntés à la
 * ligne lue (comme `Sentence<'a>`). */
#ifndef RV_NMEA_H
#define RV_NMEA_H

#include <stddef.h>
#include <stdint.h>

#include "c_port/compat.h"
#include "../../engine/src/ge_text.h"

#define RV_MAX_SENTENCE 512

/* `Constellation` (même ordre que l'énumération Rust, donc même ordre de tri). */
typedef enum {
    RV_GPS,
    RV_GLONASS,
    RV_GALILEO,
    RV_BEIDOU,
    RV_QZSS,
    RV_NAVIC,
    RV_SBAS,
    RV_UNKNOWN,
    RV_NCONST
} rv_const;

#define RV_CONST_NONE ((rv_const) - 1)

/* Nom serde (`snake_case`). */
const char *rv_const_name(rv_const c);
/* `from_talker`, `from_system_id` : RV_CONST_NONE si inconnu. */
rv_const rv_const_from_talker(const char *t, size_t n);
rv_const rv_const_from_system_id(uint8_t id);
rv_const rv_const_from_prn(uint16_t prn);
rv_const rv_const_classify(uint16_t prn, rv_const hint);

uint8_t rv_nmea_checksum(const uint8_t *body, size_t n);
/* `with_checksum` : « $corps*HH\r\n » ajouté à d. */
void rv_with_checksum(ge_ds *d, const char *body, size_t n);

typedef enum {
    RV_NMEA_OK,
    RV_NMEA_NO_DOLLAR,
    RV_NMEA_NOT_PRINTABLE,
    RV_NMEA_TOO_LONG,
    RV_NMEA_NO_CHECKSUM,
    RV_NMEA_BAD_CHECKSUM,
    RV_NMEA_BAD_ADDRESS,
} rv_nmea_err;

typedef struct {
    ge_sv talker, kind;
    ge_sv *fields; /* alloués */
    size_t n_fields;
    /* BadChecksum */
    uint8_t expected, got;
} rv_sentence;

/* `parse_sentence` : RV_NMEA_OK et *s (à libérer par rv_sentence_free), ou l'erreur. */
rv_nmea_err rv_parse_sentence(const char *line, size_t n, rv_sentence *s);
void rv_sentence_free(rv_sentence *s);
/* `Display` de `NmeaError`. */
void rv_nmea_err_text(ge_ds *d, rv_nmea_err e, uint8_t expected, uint8_t got);

typedef struct {
    uint8_t hour, minute;
    double second;
} rv_utc;

typedef struct {
    uint16_t year;
    uint8_t month, day;
} rv_date;

[[nodiscard]] bool rv_utc_parse(const char *s, size_t n, rv_utc *out);
void rv_utc_display(ge_ds *d, rv_utc t);
[[nodiscard]] bool rv_date_parse(const char *s, size_t n, rv_date *out);
void rv_date_display(ge_ds *d, rv_date t);
/* `num` : nombre fini. */
[[nodiscard]] bool rv_num(const char *s, size_t n, double *out);
[[nodiscard]] bool rv_parse_lat(const char *v, size_t vn, const char *h, size_t hn, double *out);
[[nodiscard]] bool rv_parse_lon(const char *v, size_t vn, const char *h, size_t hn, double *out);

#define RV_OPT(T, name) \
    bool has_##name;    \
    T name

typedef struct {
    RV_OPT(rv_utc, time);
    bool has_pos;
    double lat, lon;
    uint8_t quality;
    RV_OPT(uint8_t, satellites);
    RV_OPT(double, hdop);
    RV_OPT(double, alt_msl_m);
    RV_OPT(double, geoid_sep_m);
    RV_OPT(double, diff_age_s);
    RV_OPT(uint16_t, diff_station);
} rv_gga;

typedef struct {
    RV_OPT(rv_utc, time);
    RV_OPT(double, rms);
    RV_OPT(double, semi_major_m);
    RV_OPT(double, semi_minor_m);
    RV_OPT(double, orientation_deg);
    RV_OPT(double, sigma_lat_m);
    RV_OPT(double, sigma_lon_m);
    RV_OPT(double, sigma_alt_m);
} rv_gst;

typedef struct {
    RV_OPT(rv_utc, time);
    bool valid;
    RV_OPT(double, lat);
    RV_OPT(double, lon);
    RV_OPT(double, speed_knots);
    RV_OPT(double, course_deg);
    RV_OPT(rv_date, date);
    RV_OPT(char, mode);
} rv_rmc;

typedef struct {
    RV_OPT(double, course_true_deg);
    RV_OPT(double, speed_knots);
    RV_OPT(double, speed_kmh);
    RV_OPT(char, mode);
} rv_vtg;

typedef struct {
    RV_OPT(uint8_t, fix_type);
    uint16_t *prns; /* alloués */
    size_t n_prns;
    RV_OPT(double, pdop);
    RV_OPT(double, hdop);
    RV_OPT(double, vdop);
    rv_const system; /* RV_CONST_NONE si absent */
} rv_gsa;

typedef struct {
    uint16_t prn;
    RV_OPT(int16_t, elevation_deg);
    RV_OPT(uint16_t, azimuth_deg);
    RV_OPT(uint8_t, snr_dbhz);
} rv_gsv_sat;

typedef struct {
    RV_OPT(uint8_t, total_messages);
    RV_OPT(uint8_t, message_number);
    RV_OPT(uint16_t, in_view);
    rv_gsv_sat *sats; /* alloués */
    size_t n_sats;
    RV_OPT(uint8_t, signal_id);
} rv_gsv;

[[nodiscard]] bool rv_gga_from(const rv_sentence *s, rv_gga *o);
[[nodiscard]] bool rv_gst_from(const rv_sentence *s, rv_gst *o);
[[nodiscard]] bool rv_rmc_from(const rv_sentence *s, rv_rmc *o);
[[nodiscard]] bool rv_vtg_from(const rv_sentence *s, rv_vtg *o);
[[nodiscard]] bool rv_gsa_from(const rv_sentence *s, rv_gsa *o);
[[nodiscard]] bool rv_gsv_from(const rv_sentence *s, rv_gsv *o);
void rv_gsa_free(rv_gsa *g);
void rv_gsv_free(rv_gsv *g);

/* `str::parse` des entiers (signe « + » admis ; « - » pour les signés). */
[[nodiscard]] bool rv_parse_u64(ge_sv s, uint64_t max, uint64_t *out);
[[nodiscard]] bool rv_parse_i64(ge_sv s, int64_t min, int64_t max, int64_t *out);
/* `u8::from_str_radix(s, 16)` (signe « + » admis). */
[[nodiscard]] bool rv_parse_hex_u8(ge_sv s, uint8_t *out);

#endif
