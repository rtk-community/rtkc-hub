/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_nmea.h"
#include "rover/rv_rt.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); exit(1); } } while (0)

static void donner(rv_shared *s, const char *body, int64_t date)
{
    char line[256];
    int n = snprintf(line, sizeof line, "$%s*%02X\r\n", body, gc_nmea_checksum(body, strlen(body)));
    CHECK(n > 0 && (size_t)n < sizeof line);
    CHECK(rv_fix_push_line(&s->fix, line, (size_t)n, date));
}

static void verifier(rv_shared *s, const char *fin, rv_gga *g)
{
    ge_ds d = {0};
    CHECK(rv_shared_caster_gga(s, &d));
    CHECK(d.len >= 6 && d.len <= 122);
    CHECK(d.s[d.len - 2] == '\r' && d.s[d.len - 1] == '\n');
    const char *etoile = strchr(d.s, '*');
    CHECK(etoile && etoile == d.s + d.len - 5);
    char cs[3];
    CHECK(snprintf(cs, sizeof cs, "%02X", gc_nmea_checksum(d.s + 1, (size_t)(etoile - d.s - 1))) == 2);
    CHECK(memcmp(etoile + 1, cs, 2) == 0);
    size_t n = strlen(fin);
    CHECK((size_t)(etoile - d.s) >= n && !memcmp(etoile - n, fin, n));
    /* Le Hub utilise aussi ce décodeur pour valider la GGA avant de la relayer. */
    gc_gga hub;
    CHECK(gc_parse_gga(d.s, d.len, &hub) == GC_OK);
    rv_sentence phrase;
    CHECK(rv_parse_sentence(d.s, d.len, &phrase) == RV_NMEA_OK);
    CHECK(rv_gga_from(&phrase, g));
    rv_sentence_free(&phrase);
    ge_ds_free(&d);
}

int main(void)
{
    rv_shared s = {0};
    rv_fix_tracker_init(&s.fix);
    ge_ds d = {0};
    CHECK(!rv_shared_caster_gga(&s, &d));
    const int64_t maintenant = rv_now_ms();
    rv_gga g;

    donner(&s, "GNGGA,101112.34,4530.12000,S,00215.36000,W,4,19,0.84,123.456,M,-32.125,M,1.25,1234", maintenant);
    verifier(&s, ",123.456,M,-32.125,M,1.25,1234", &g);
    CHECK(g.has_pos && fabs(g.lat + 45.502) < 1e-8 && fabs(g.lon + 2.256) < 1e-8 && g.quality == 4);
    CHECK(g.has_time && g.time.hour == 10 && g.time.minute == 11 && fabs(g.time.second - 12.34) < 1e-8);
    CHECK(g.has_satellites && g.satellites == 19 && g.has_hdop && fabs(g.hdop - 0.84) < 1e-8);
    CHECK(g.has_alt_msl_m && g.has_geoid_sep_m && fabs(g.alt_msl_m + g.geoid_sep_m - 91.331) < 1e-8);
    CHECK(g.has_diff_age_s && fabs(g.diff_age_s - 1.25) < 1e-8 && g.has_diff_station && g.diff_station == 1234);

    /* L'interface historique reste comparable à l'oracle, y compris ses champs par défaut. */
    CHECK(rv_fix_tracker_caster_gga(&s.fix, maintenant, &d));
    const char *attendu = "$GPGGA,101112.34,4530.1200000,S,00215.3600000,W,4,19,0.8,91.331,M,0.0,M,,";
    CHECK(d.len == strlen(attendu) + 5 && !memcmp(d.s, attendu, strlen(attendu)));
    ge_ds_free(&d);

    donner(&s, "GPGGA,101113,4530.12,N,00215.36,E,1,,,123.5,M,,,,0042", maintenant);
    verifier(&s, ",1,,,123.500,M,,,,0042", &g);
    CHECK(!g.has_satellites && !g.has_hdop && g.has_alt_msl_m && !g.has_geoid_sep_m);
    CHECK(!g.has_diff_age_s && g.has_diff_station && g.diff_station == 42);

    donner(&s, "GPGGA,,4530.12,N,00215.36,E,1,,,,,,,,", maintenant);
    verifier(&s, ",1,,,,,,,,", &g);
    CHECK(!g.has_time && !g.has_satellites && !g.has_hdop && !g.has_alt_msl_m && !g.has_geoid_sep_m);
    CHECK(!g.has_diff_age_s && !g.has_diff_station);

    donner(&s, "GPGGA,101114,4530.12,N,00215.36,E,5,00,0.0,0,M,0,M,0,0000", maintenant);
    verifier(&s, ",5,00,0.00,0.000,M,0.000,M,0.00,0000", &g);
    CHECK(g.has_diff_age_s && g.has_diff_station && g.diff_station == 0);
    CHECK(g.has_alt_msl_m && g.has_geoid_sep_m && g.has_hdop && g.has_satellites);

    donner(&s, "GPGGA,101114,4530.12,N,00215.36,E,1,13,0.8,9999999,M,24.5,F,0.3,", maintenant);
    verifier(&s, ",0.80,,,,,0.30,", &g);
    CHECK(!g.has_alt_msl_m && !g.has_geoid_sep_m && g.has_diff_age_s && !g.has_diff_station);
    CHECK(!rv_fix_tracker_ntrip_gga(&s.fix, maintenant - 1, &d));

    donner(&s, "GPGGA,101114,4530.12,N,00215.36,E,1,13,0.8,123.5,M,32.0,M,0.3,", maintenant - RV_POSITION_FRESH_MS - 1);
    CHECK(!rv_shared_caster_gga(&s, &d));
    donner(&s, "GPGGA,101114,4530.12,N,00215.36,E,7,13,0.8,123.5,M,32.0,M,,", maintenant);
    CHECK(!rv_shared_caster_gga(&s, &d));
    donner(&s, "GPGGA,101114,4530.12,N,00215.36,E,6,13,0.8,123.5,M,32.0,M,,", maintenant);
    CHECK(!rv_shared_caster_gga(&s, &d));
    CHECK(d.len == 0);
    ge_ds_free(&d);
    rv_fix_tracker_free(&s.fix);
    puts("GGA NTRIP : champs observés, coordonnées, somme de contrôle et âge vérifiés");
    return 0;
}
