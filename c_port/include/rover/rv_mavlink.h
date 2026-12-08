/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Port C23 de rover-core/src/mavlink.rs (lot D) : tramage MAVLink v2 (lecture v1 et v2), somme
 * X.25 avec CRC_EXTRA, HEARTBEAT, COMMAND_LONG (SET_MESSAGE_INTERVAL), GPS_RTCM_DATA, lecture de
 * GPS_RAW_INT / GPS2_RAW et conversion en phrases NMEA. */
#ifndef RV_MAVLINK_H
#define RV_MAVLINK_H

#include <stddef.h>
#include <stdint.h>

#include "c_port/compat.h"
#include "../../engine/src/ge_text.h"

#define RV_MSG_HEARTBEAT 0u
#define RV_MSG_GPS_RAW_INT 24u
#define RV_MSG_GLOBAL_POSITION_INT 33u
#define RV_MSG_COMMAND_LONG 76u
#define RV_MSG_GPS2_RAW 124u
#define RV_MSG_GPS_RTCM_DATA 233u
#define RV_RTCM_CHUNK 180
#define RV_MAV_DEFAULT_SYSTEM_ID 255
#define RV_MAV_DEFAULT_COMPONENT_ID 191

/* `crc_extra` : faux si le message est inconnu. */
[[nodiscard]] bool rv_crc_extra(uint32_t msg_id, uint8_t *out);
uint16_t rv_x25_accumulate(uint16_t crc, uint8_t b);
uint16_t rv_x25(const uint8_t *data, size_t n);

typedef struct {
    uint8_t seq, system_id, component_id;
    uint32_t msg_id;
    uint8_t *payload; /* alloué */
    size_t len;
} rv_mav_frame;

/* `encode` : trame v2 ajoutée à d (message connu exigé : faux sinon, le Rust panique). */
[[nodiscard]] bool rv_mav_encode(ge_ds *d, uint8_t seq, uint8_t sys, uint8_t comp, uint32_t msg_id, const uint8_t *p,
                                 size_t n);

typedef struct {
    uint8_t *buf;
    size_t n, cap;
    uint64_t frames, bad_crc, unknown, dropped_bytes;
} rv_mav_parser;

typedef struct {
    rv_mav_frame *v;
    size_t n, cap;
} rv_mav_frames;

void rv_mav_parser_init(rv_mav_parser *p);
void rv_mav_parser_free(rv_mav_parser *p);
void rv_mav_parser_push(rv_mav_parser *p, const uint8_t *data, size_t n, rv_mav_frames *out);
void rv_mav_frames_free(rv_mav_frames *f);

typedef struct {
    uint8_t seq, rtcm_seq, system_id, component_id;
} rv_mav_sender;

void rv_mav_sender_init(rv_mav_sender *s, uint8_t sys, uint8_t comp);
void rv_mav_heartbeat(rv_mav_sender *s, ge_ds *d);
void rv_mav_set_message_interval(rv_mav_sender *s, uint8_t target_system, uint8_t target_component, uint32_t msg_id,
                                 uint32_t interval_us, ge_ds *d);
/* `rtcm` : trames (chacune dans out[i], longueur lens[i]) ; rend leur nombre (0 : trame trop
 * longue). out : au moins 5 chaînes vides. */
size_t rv_mav_rtcm(rv_mav_sender *s, const uint8_t *rtcm, size_t n, ge_ds out[5]);

typedef struct {
    uint64_t time_usec;
    double lat, lon, alt_msl;
    bool has_alt_ellipsoid, has_hdop, has_vdop, has_speed_ms, has_course_deg, has_h_acc, has_v_acc;
    double alt_ellipsoid, hdop, vdop, speed_ms, course_deg, h_acc, v_acc;
    uint8_t fix_type, satellites;
} rv_gps_raw;

void rv_decode_gps_raw(const uint8_t *payload, size_t n, rv_gps_raw *g);
uint8_t rv_gga_quality(uint8_t fix_type);
/* `to_nmea` : phrases (sans fin de ligne) séparées par « \r\n » et terminées par « \r\n »,
 * comme les assemble link.rs ; rend leur nombre. */
size_t rv_to_nmea(const rv_gps_raw *g, int64_t now_unix_ms, ge_ds *d);

#endif
