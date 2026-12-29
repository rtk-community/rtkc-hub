/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Même ordre et même arrondi que la chaîne de fma de référence, y compris
 * aux limites du bloc. Le compteur distingue l'appel logiciel de l'instruction. */
#include "c_port/linalg.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#if defined(__arm__) && defined(__linux__)
#include <sys/auxv.h>
#endif

static size_t appels;
double __real_fma(double, double, double);
double __wrap_fma(double a, double b, double c)
{
    appels++;
    return __real_fma(a, b, c);
}

static bool materiel(void)
{
#if defined(__x86_64__)
    return __builtin_cpu_supports("fma") != 0;
#elif defined(__arm__) && defined(__linux__)
    return (getauxval(AT_HWCAP) & (1UL << 16)) != 0;
#elif defined(__aarch64__)
    return true;
#else
    return false;
#endif
}

int main(void)
{
    double x[7 * 513], y[8 * 513];
    for (size_t i = 0; i < 7 * 513; ++i) x[i] = ((double)(i % 43) - 21.0) / 17.0;
    for (size_t i = 0; i < 8 * 513; ++i) y[i] = ((double)(i % 41) - 20.0) / 7.0;
    const size_t tailles[] = {6, 9, 255, 256, 257, 513};
    size_t controles = 0;
    for (size_t h = 0; h < sizeof tailles / sizeof *tailles; ++h) {
        size_t k = tailles[h];
        cp_mat a = {7, k, x}, b = {k, 8, y}, c = {0};
        if (cp_mat_mul(&c, &a, &b)) return 1;
        for (size_t i = 0; i < a.nrows; ++i)
            for (size_t j = 0; j < b.ncols; ++j) {
                double somme = 0.0;
                for (size_t debut = 0; debut < k; debut += 256) {
                    double bloc = 0.0;
                    for (size_t l = debut; l < k && l < debut + 256; ++l)
                        bloc = __real_fma(CP_AT(&a, i, l), CP_AT(&b, l, j), bloc);
                    somme = debut ? somme + bloc : bloc;
                }
                if (memcmp(&somme, &CP_AT(&c, i, j), sizeof somme)) return 2;
                controles++;
            }
        cp_mat_free(&c);
    }
    printf("%zu valeurs identiques au bit près, FMA matérielle %d, %zu appels logiciels\n", controles, materiel(), appels);
    return materiel() && appels ? 3 : 0;
}
