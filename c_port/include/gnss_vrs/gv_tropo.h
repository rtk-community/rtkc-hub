/* Retard troposphérique ramené à la hauteur du point virtuel : port de
 * crates/gnss-vrs/src/tropo.rs (module privé du crate, exposé ici pour le port). */
#ifndef GV_TROPO_H
#define GV_TROPO_H

#include <stddef.h>

#include "gnss_engine/ge_models.h"
#include "gnss_engine/ge_netrtk.h"
#include "gnss_engine/ge_time.h"

/* `incline` : retard incliné (m), hydrostatique et humide, à l'élévation el (rad). */
double gv_tropo_incline(const ge_geodetic *g, double el, double doy);
/* `ecart_altitude` : modèle au point moins modèle barycentrique des sommets (m). */
double gv_tropo_ecart_altitude(const ge_net_core *core, size_t triangle, const double poids[3], const double sat_ecef[3],
                               const double point[3], ge_epoch t);
/* `incertitude` : écart-type zénithal (m). */
double gv_tropo_incertitude(const double distances_m[3], const double poids[3], double denivele_m);
/* `geometrie` : distances aux sommets et dénivelé. GC_OK ou GC_NONE. */
[[nodiscard]] int gv_tropo_geometrie(const ge_net_core *core, size_t triangle, const double poids[3], const double point[3],
                                     double distances[3], double *denivele);

/* `LectureL2`. */
typedef enum { GV_L2_INCONNU = 0, GV_L2_ABSENT = 1, GV_L2_CODE = 2 } gv_l2_kind;
typedef struct {
    gv_l2_kind kind;
    uint32_t attribut; /* point de code Unicode, pour GV_L2_CODE */
} gv_lecture_l2;
/* `lire_l2` (texte UTF-8 du cœur, « G 1C+2W »). */
gv_lecture_l2 gv_lire_l2(const char *s, size_t n);
/* `raison_codes` : nom (UTF-8, pointeur + longueur) et lecture de chaque côté. Chaîne allouée
 * dans *out (vide possible). GC_OK ou GC_ERR_NOMEM. */
typedef struct {
    const char *nom;
    size_t nom_len;
    gv_lecture_l2 code;
} gv_cote_l2;
[[nodiscard]] int gv_raison_codes(const gv_cote_l2 *cotes, size_t n, ge_string *out);

#endif
