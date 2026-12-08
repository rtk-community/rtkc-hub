/* Ligne de suite de « SYS / # / OBS TYPES » : L2X et L5X ne sont pas sur
 * la première ligne. Le lecteur doit les voir, et ne pas coller la suite
 * Beidou au GPS. */
#include "liaison.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int proche(double a, double b)
{
    return fabs(a - b) < 1e-3;
}

static int phase(const char *chemin, char sys, int prn, int bande, char attr, double attendu)
{
    double v = 0.0;
    if (!mnet_mesure_obs(chemin, sys, prn, bande, attr, 1, &v) || !proche(v, attendu)) {
        fprintf(stderr, "suite : %c%02d L%d%c = %.3f, attendu %.3f\n", sys, prn, bande, attr, v,
                attendu);
        return 0;
    }
    return 1;
}

int main(int argc, char **argv)
{
    const char *chemin = argc > 1 ? argv[1] : "tests/suite-obs.obs";
    char gps[512], gal[512];
    double code = 0.0;
    int n;

    n = mnet_lister_types(chemin, 'G', gps, (int)sizeof gps);
    if (n < 0) {
        fprintf(stderr, "suite : en-tête GPS illisible\n");
        return 1;
    }
    if (!strstr(gps, "L2W L2X L5X")) {
        fprintf(stderr, "suite : L2X ou L5X absent de la suite GPS : %s\n", gps);
        return 1;
    }
    if (strstr(gps, "L1I")) {
        fprintf(stderr, "suite : la suite Beidou a été collée au GPS : %s\n", gps);
        return 1;
    }
    if (mnet_lister_types(chemin, 'E', gal, (int)sizeof gal) < 0 || !strstr(gal, "L7X")) {
        fprintf(stderr, "suite : L7X absent de la suite Galileo : %s\n", gal);
        return 1;
    }
    if (!phase(chemin, 'G', 1, 2, 'W', 87228408.026)) return 1;
    if (!phase(chemin, 'G', 1, 2, 'X', 87228393.028)) return 1;
    if (!phase(chemin, 'G', 1, 5, 'X', 83593905.418)) return 1;
    if (!phase(chemin, 'E', 1, 7, 'X', 42000000.500)) return 1;
    if (!mnet_mesure_obs(chemin, 'G', 1, 1, 'C', 0, &code) || !proche(code, 21000000.0)) {
        fprintf(stderr, "suite : C1C = %.3f, le Doppler a écrasé le code\n", code);
        return 1;
    }
    printf("suite obs : GPS %s\n", gps);
    printf("suite obs : GAL %s\n", gal);
    /* Une paire de fréquences pour tout le réseau. Le 13 octobre, AGDE–MTP2 n'avait que deux
     * satellites en E5a au départ : la liaison prenait seule E5b, AGDE–SET1 gardait E5a, et le
     * triangle ne fermait plus. Toutes les bases déclarent E5a : E1 + E5a pour toutes. Une base
     * sans E5a : E1 + E5b pour toutes. */
    {
        const char *avec[2] = {chemin, "tests/plan-e5a.obs"};
        const char *sans[2] = {chemin, "tests/plan-sans-e5a.obs"};
        int b1 = 0, b2 = 0;
        if (!mnet_plan_bandes(avec, 2, 'E', &b1, &b2) || b1 != 1 || b2 != 5) {
            fprintf(stderr, "plan : Galileo %d + %d au lieu de E1 + E5a\n", b1, b2);
            return 1;
        }
        if (!mnet_plan_bandes(sans, 2, 'E', &b1, &b2) || b1 != 1 || b2 != 7) {
            fprintf(stderr, "plan : Galileo %d + %d au lieu de E1 + E5b\n", b1, b2);
            return 1;
        }
        if (!mnet_plan_bandes(sans, 2, 'G', &b1, &b2) || b1 != 1 || b2 != 2) {
            fprintf(stderr, "plan : GPS %d + %d au lieu de L1 + L2\n", b1, b2);
            return 1;
        }
    }
    printf("plan : E1 + E5a si toutes les bases l'ont, sinon E1 + E5b ; GPS L1 + L2\n");
    /* coordonnees.csv, lu comme gnss-vrs (lire_coordonnees) : une ligne d'en-tête, quatre
     * champs, réels finis, noms uniques. */
    {
        static const char bon[] = "station,x,y,z\nB001, 1.5,2,-3e2\r\n\n B002 ,4,5,6\n";
        static const char *const mauvais[] = {
            "station,x,y,z\nB001,1,2\n",          "station,x,y,z\nB001,1,2,3,4\n",
            "station,x,y,z\nB001,inf,2,3\n",      "station,x,y,z\nB001,0x10,2,3\n",
            "station,x,y,z\nB001,1,2,3\nB001,1,2,3\n", "station,x,y,z\n,1,2,3\n",
            "station,x,y,z\n",
        };
        if (mnet_coordonnees_texte(bon, sizeof bon - 1) != 2) {
            fprintf(stderr, "coordonnées : deux stations attendues\n");
            return 1;
        }
        for (size_t k = 0; k < sizeof mauvais / sizeof mauvais[0]; k++) {
            if (mnet_coordonnees_texte(mauvais[k], strlen(mauvais[k])) != -1) {
                fprintf(stderr, "coordonnées : cas %zu accepté\n", k);
                return 1;
            }
        }
    }
    printf("coordonnées : lecture de gnss-vrs (champs, réels finis, doublons refusés)\n");
    return 0;
}
