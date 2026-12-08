/*
 * fabriquer-recepteurs : flux RTCM d'essai (simulateur du moteur), un fichier par récepteur, pour
 * essayer controle-recepteurs sans aucune donnée réelle.
 *
 *   fabriquer-recepteurs --sortie DOSSIER [--n 2..4] [--duree S] [--glonass]
 *                        [--decaler R:E,N,U] [--affaiblir R:BANDE:DB] [--saut R:SAT:T:CYCLES]
 *
 * R : numéro du récepteur (1 à n). Les fichiers sont DOSSIER/recepteurR.rtcm ; date : 2026-10-31.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "controle_recepteurs/cr_controle.h"

static void usage(void)
{
    fprintf(stderr, "usage : fabriquer-recepteurs --sortie DOSSIER [--n 2..4] [--duree S] [--glonass]\n"
                    "        [--decaler R:E,N,U] [--affaiblir R:BANDE:DB] [--saut R:SAT:T:CYCLES]\n");
}

int main(int argc, char **argv)
{
    cr_fab_config c;
    size_t n = 3;
    const char *sortie = nullptr;
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--n") && i + 1 < argc) n = strtoul(argv[i + 1], nullptr, 10);
    if (n < CR_MIN_RECEPTEURS || n > CR_MAX_RECEPTEURS) {
        usage();
        return 2;
    }
    cr_fab_config_defaut(&c, n);
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : nullptr;
        unsigned r = 0;
        if (!strcmp(a, "--glonass")) {
            c.glonass = true;
            continue;
        }
        if (!v) {
            usage();
            return 2;
        }
        i++;
        if (!strcmp(a, "--n")) continue;
        if (!strcmp(a, "--sortie")) {
            sortie = v;
        } else if (!strcmp(a, "--duree")) {
            c.duree_s = strtod(v, nullptr);
        } else if (!strcmp(a, "--decaler")) {
            double e[3];
            if (sscanf(v, "%u:%lf,%lf,%lf", &r, &e[0], &e[1], &e[2]) != 4 || r < 1 || r > n) {
                usage();
                return 2;
            }
            memcpy(c.r[r - 1].decalage_enu, e, sizeof e);
        } else if (!strcmp(a, "--affaiblir")) {
            unsigned b = 0;
            double db = 0.0;
            if (sscanf(v, "%u:%u:%lf", &r, &b, &db) != 3 || r < 1 || r > n || b < 1 || b > 9) {
                usage();
                return 2;
            }
            c.r[r - 1].bande_affaiblie = (uint8_t)b;
            c.r[r - 1].affaiblissement_db = db;
        } else if (!strcmp(a, "--saut")) {
            char sat[8] = {0};
            double t = 0.0;
            long long cyc = 0;
            gc_sat s;
            if (c.n_sauts >= 8 || sscanf(v, "%u:%3[A-Z0-9]:%lf:%lld", &r, sat, &t, &cyc) != 4 || r < 1 || r > n ||
                gc_sat_parse(sat, strlen(sat), &s) != GC_OK) {
                usage();
                return 2;
            }
            c.sauts[c.n_sauts++] = (cr_fab_saut){r - 1, s, t, cyc};
        } else {
            usage();
            return 2;
        }
    }
    if (!sortie || !(c.duree_s > 0.0) || c.duree_s > 86400.0) {
        usage();
        return 2;
    }
    cr_octets o[CR_MAX_RECEPTEURS];
    if (cr_fabriquer(&c, o) != GC_OK) {
        fprintf(stderr, "fabriquer-recepteurs : échec de la simulation\n");
        return 1;
    }
    int code = 0;
    for (size_t i = 0; i < n; i++) {
        char chemin[4096];
        snprintf(chemin, sizeof chemin, "%s/recepteur%zu.rtcm", sortie, i + 1);
        FILE *f = fopen(chemin, "wb");
        if (!f || fwrite(o[i].b, 1, o[i].n, f) != o[i].n) code = 1;
        if (f && fclose(f) != 0) code = 1;
        if (code) fprintf(stderr, "fabriquer-recepteurs : écriture impossible : %s\n", chemin);
    }
    for (size_t i = 0; i < CR_MAX_RECEPTEURS; i++) cr_octets_liberer(&o[i]);
    return code;
}
