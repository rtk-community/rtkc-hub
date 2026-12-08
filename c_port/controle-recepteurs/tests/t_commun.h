/* Petit banc d'essai commun aux essais du contrôle croisé. */
#ifndef T_COMMUN_H
#define T_COMMUN_H

#include <stdio.h>
#include <stdlib.h>

static int t_echecs = 0, t_essais = 0;
#define VERIFIE(c)                                                                                                     \
    do {                                                                                                               \
        t_essais++;                                                                                                    \
        if (!(c)) {                                                                                                    \
            t_echecs++;                                                                                                \
            fprintf(stderr, "%s:%d : échec : %s\n", __FILE__, __LINE__, #c);                                         \
        }                                                                                                              \
    } while (0)
#define BILAN(nom)                                                                                                     \
    do {                                                                                                               \
        printf("%s : %d vérifications, %d échecs\n", nom, t_essais, t_echecs);                                       \
        return t_echecs ? 1 : 0;                                                                                       \
    } while (0)

#endif
