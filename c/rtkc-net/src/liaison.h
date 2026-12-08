/* Cœur réseau sur c_port : NetCore (ge_netrtk, port au bit près de
 * crates/gnss-engine/src/netrtk.rs) piloté comme
 * « gnss-vrs repetition fabrique --simule … --etat … ». */
#ifndef MNET_LIAISON_H
#define MNET_LIAISON_H

#include <stdio.h>

/* Toutes les bases de --bases (dans l'ordre de coordonnees.csv, comme fabrique), maillage de
 * Delaunay et fermeture de tous ses triangles, CSV rapporté à la maîtresse.
 * 0 si des lignes ont été écrites, 2 si le dossier est illisible, 3 si rien n'est fixé. */
[[nodiscard]] int mnet_reseau(const char *dossier, const char *maitre, const char *bases, double debut_h,
                              double heures, FILE *csv);

/* Une ligne déjà rapportée à une maîtresse, pour l'en-tête gnss_net.h. `base` et `maitre` sont
 * des rangs dans la liste --bases ; base < 0 : balise d'époque (pas une ligne). */
typedef struct MnetPoint {
    int y, mo, d, h, mi;
    double sec;
    long gps_sec;
    double frac;
    int base;
    int maitre;
    int hops;
    int sys, prn, ferme;
    long wl, n1;
    double iono, nondisp, tropo, sig_i, sig_n, el;
    char nom[32];
} MnetPoint;

typedef void (*MnetCrochet)(void *ud, const MnetPoint *p);

/* Comme mnet_reseau. Si crochet n'est pas nul, il reçoit aussi chaque ligne, pour chaque base
 * prise tour à tour comme maîtresse (le CSV, lui, reste celui de maitre). */
[[nodiscard]] int mnet_reseau_ex(const char *dossier, const char *maitre, const char *bases, double debut_h,
                                 double heures, FILE *csv, MnetCrochet crochet, void *ud);

/* Lecture d'une station depuis le texte d'un RINEX d'observations (pour le fuzzer) :
 * ge_parse_rinex_obs, bandes et codes de phase, suivi de L2. 1 si lu. */
[[nodiscard]] int mnet_station_texte(const char *texte, size_t n);

/* coordonnees.csv en mémoire (pour le fuzzer) : nombre de stations, -1 si refusé. */
[[nodiscard]] int mnet_coordonnees_texte(const char *texte, size_t n);

/* Types RINEX d'un système ('G' ou 'E'), lignes de suite comprises, séparés par une espace.
 * Retourne la longueur écrite, ou -1. */
[[nodiscard]] int mnet_lister_types(const char *chemin, char sys, char *buf, int cap);

/* phase = 1 pour la phase, 0 pour le code. 1 si la mesure est présente (première époque où
 * elle l'est). */
[[nodiscard]] int mnet_mesure_obs(const char *chemin, char sys, int prn, int band, char attr, int phase,
                                  double *val);

/* Paire de bandes que band_plan impose à une constellation ('G' ou 'E') pour ces stations
 * (en-têtes RINEX). 1 et *b1, *b2 remplis ; 0 si aucune paire commune ou fichier illisible. */
[[nodiscard]] int mnet_plan_bandes(const char *const *chemins, int n, char sys, int *b1, int *b2);

#endif
