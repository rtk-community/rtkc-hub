/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Cibles libFuzzer de rover-core (lot D), numérotées à partir de 3 (voir fz_rover.c) :
 *   3 rv_nmea      lignes NMEA (découpage, GGA…GSV, suivi de la solution, GGA au caster)
 *   4 rv_demux     flux du récepteur en morceaux (NMEA, UBX, RTCM, bruit)
 *   5 rv_mavlink   flux MAVLink en morceaux (trames, GPS_RAW_INT → NMEA)
 *   6 rv_config    rover.toml (TOML, désérialisation, validate, libellés)
 *   7 rv_addr      adresses IP et de socket
 *   8 rv_gpsd      commandes reçues par le serveur gpsd (découpage, WATCH) */
#ifndef FZ_ROVER_COEUR_H
#define FZ_ROVER_COEUR_H

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include "rover/rv_config.h"
#include "rover/rv_demux.h"
#include "rover/rv_net.h"
#include "rover/rv_fix.h"
#include "rover/rv_mavlink.h"
#include "rover/rv_nmea.h"
#include "rover/rv_services.h"

static inline void fz_coeur(int cible, const uint8_t *data, size_t size)
{
    switch (cible) {
    case 3: {
        rv_fix_tracker t;
        rv_fix_tracker_init(&t);
        size_t a = 0;
        int64_t now = 1790000000000;
        for (size_t i = 0; i <= size; i++) {
            if (i == size || data[i] == '\n') {
                (void)rv_fix_push_line(&t, (const char *)data + a, i - a, now);
                now += 137;
                a = i + 1;
            }
        }
        rv_fix f = rv_fix_snapshot(&t, now);
        rj j = rv_fix_json(&f);
        rj_free(&j);
        rv_fix_free(&f);
        ge_ds d = {0};
        (void)rv_fix_tracker_caster_gga(&t, now, &d);
        ge_ds_free(&d);
        rv_fix_tracker_free(&t);
        break;
    }
    case 4: {
        rv_demux d;
        rv_demux_init(&d);
        size_t step = size ? 1 + data[0] % 61 : 1;
        for (size_t i = 0; i < size; i += step) {
            rv_items it = {0};
            rv_demux_push(&d, data + i, size - i < step ? size - i : step, &it);
            rv_items_free(&it);
        }
        rv_demux_free(&d);
        break;
    }
    case 5: {
        rv_mav_parser p;
        rv_mav_parser_init(&p);
        size_t step = size ? 1 + data[0] % 97 : 1;
        for (size_t i = 0; i < size; i += step) {
            rv_mav_frames f = {0};
            rv_mav_parser_push(&p, data + i, size - i < step ? size - i : step, &f);
            for (size_t k = 0; k < f.n; k++) {
                rv_gps_raw g;
                rv_decode_gps_raw(f.v[k].payload, f.v[k].len, &g);
                ge_ds d = {0};
                (void)rv_to_nmea(&g, 1790000000000, &d);
                ge_ds_free(&d);
            }
            rv_mav_frames_free(&f);
        }
        rv_mav_parser_free(&p);
        rv_gps_raw g;
        rv_decode_gps_raw(data, size, &g);
        ge_ds d = {0};
        (void)rv_to_nmea(&g, -1, &d);
        ge_ds_free(&d);
        break;
    }
    case 6: {
        rv_config c;
        ge_ds e = {0};
        if (rv_config_parse((const char *)data, size, &c, &e)) {
            ge_ds d = {0};
            (void)rv_config_validate(&c, &d);
            (void)rv_config_open_to_network(&c, &d);
            rv_receiver_label(&d, &c.receiver);
            for (size_t i = 0; i < c.n_nmea; i++) rv_nmea_out_label(&d, &c.nmea[i]);
            if (c.has_hub) (void)rv_hub_validate(&c.hub, &d);
            ge_ds_free(&d);
            rv_config_free(&c);
        }
        ge_ds_free(&e);
        break;
    }
    case 7: {
        rv_sockaddr a;
        ge_ds d = {0};
        if (rv_sockaddr_parse((const char *)data, size, &a)) rv_sockaddr_display(&d, &a);
        if (rv_ip_parse((const char *)data, size, &a)) rv_ip_display(&d, &a);
        ge_ds_free(&d);
        break;
    }
    case 8: {
        ge_ds buf = {0};
        rv_watch w = {0};
        size_t step = size ? 1 + data[0] % 13 : 1;
        for (size_t i = 0; i < size; i += step) {
            ge_ds_catn(&buf, (const char *)data + i, size - i < step ? size - i : step);
            rv_cmd *c;
            size_t m = rv_take_commands(&buf, &c);
            for (size_t k = 0; k < m; k++)
                if (c[k].k == RV_CMD_WATCH) rv_watch_apply(&w, &c[k].args);
            rv_cmds_free(c, m);
        }
        rj j = rv_watch_json(w);
        rj_free(&j);
        ge_ds_free(&buf);
        break;
    }
    default:
        break;
    }
}

#endif
