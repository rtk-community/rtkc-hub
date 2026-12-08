/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Vidage complet de l'interface gnss_net.h sur un rejeu : chaque époque,
 * chaque maîtresse, chaque enregistrement, champ par champ, les réels en
 * hexadécimal exact (%a). Sert à comparer deux constructions du cœur octet
 * pour octet (preuves/ancien-nouveau.sh) ; n'appelle que l'interface
 * publique. Se compile en C11 comme en C23 (l'ancien cœur s'y lie aussi).
 *
 *   mnet-vidage DOSSIER B001,B002,B003 > vidage.txt
 */
#include "gnss_net.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CAP 4096

static void info(GnssNetCtx ctx)
{
    GnssNetInfo i;
    memset(&i, 0, sizeof i);
    if (gnss_net_info(ctx, &i) != GNSS_NET_OK) {
        printf("info erreur\n");
        return;
    }
    printf("info %d %d %d %d %lld\n", i.stations, i.links, i.triangles, i.replay, (long long)i.epochs);
}

int main(int argc, char **argv)
{
    GnssNetCtx ctx = 0;
    GnssNetTime t;
    GnssNetRecord *rec;
    int32_t nsta = 0, code;
    long epoques = 0, lignes = 0;
    if (argc != 3) {
        fprintf(stderr, "usage : mnet-vidage DOSSIER BASES\n");
        return 2;
    }
    code = gnss_net_replay_open(GNSS_NET_API_VERSION, argv[1], strlen(argv[1]), argv[2], strlen(argv[2]), &ctx);
    printf("ouverture %d\n", code);
    if (code != GNSS_NET_OK) return 1;
    if (gnss_net_station_count(ctx, &nsta) != GNSS_NET_OK) return 1;
    printf("stations %d\n", nsta);
    info(ctx);
    rec = calloc(CAP, sizeof *rec);
    if (!rec) return 1;
    for (;;) {
        code = gnss_net_replay_next(ctx, &t);
        if (code == GNSS_NET_END) break;
        if (code != GNSS_NET_OK) {
            printf("suivant %d\n", code);
            break;
        }
        epoques++;
        printf("epoque %lld %a\n", (long long)t.gps_sec, t.frac);
        for (int32_t m = 0; m < nsta; m++) {
            size_t n = 0;
            code = gnss_net_state(ctx, m, rec, CAP, &n);
            printf("maitre %d code %d n %zu\n", m, code, n);
            if (code != GNSS_NET_OK) continue;
            for (size_t k = 0; k < n; k++) {
                const GnssNetRecord *r = &rec[k];
                lignes++;
                printf("%lld %a %d-%d-%d %d:%d %a|%d %.*s|%d|%d %d %.*s|%d|%lld %lld|%a %a %a %a %a %a\n",
                       (long long)r->time.gps_sec, r->time.frac, r->year, r->month, r->day, r->hour, r->minute,
                       r->second, r->base, GNSS_NET_NAME_MAX, r->base_name, r->hops, r->sys, r->prn,
                       GNSS_NET_SAT_ID_MAX, r->sat_id, r->closed, (long long)r->wl, (long long)r->n1, r->iono_m,
                       r->nondisp_m, r->tropo_model_m, r->sigma_iono_m, r->sigma_nondisp_m, r->el_deg);
            }
        }
    }
    info(ctx);
    printf("fin %ld epoques %ld enregistrements\n", epoques, lignes);
    free(rec);
    return gnss_net_free(ctx) == GNSS_NET_OK ? 0 : 1;
}
