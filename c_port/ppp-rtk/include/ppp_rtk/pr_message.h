/*
 * PPP-RTK régional : les messages du flux, encodés et relus.
 *
 * Un seul flux pour toute la région, au lieu d'un flux d'observations par rover. À chaque époque :
 *
 *   - horloges des satellites : message IGS SSR (RTCM 4076) « clock », un par constellation ;
 *   - biais de code et biais de phase par signal : messages IGS SSR « code bias » et « phase bias »,
 *     avec le compteur de discontinuité de chaque signal ;
 *   - atmosphère régionale et références du réseau : aucun message normalisé ouvert ne porte un modèle
 *     ionosphérique régional par satellite ; trois messages privés (numéro provisoire PR_MSG_REGIONAL,
 *     sous-types 1 à 3 : en-tête d'époque, ionosphère par satellite, troposphère et fin d'époque).
 *
 * Mise à l'échelle. L'état (`pr_etat`) porte des constantes arbitraires (entiers du niveau commun des
 * ambiguïtés, horloge du pivot) bien plus grandes que la portée des champs SSR. Le diffuseur les fige une
 * fois par satellite, à sa première époque ou quand sa série de phase change : un décalage du terme
 * d'horloge, une constante de l'ionosphère, un nombre entier de cycles par signal. Ce qui est transmis
 * est borné et continu ; ce qui est retiré est constant, donc sans effet pour l'utilisateur (un entier
 * de cycles, ou un terme commun à tous les satellites d'une constellation, transmis dans l'en-tête).
 */
#ifndef PR_MESSAGE_H
#define PR_MESSAGE_H

#include <stddef.h>
#include <stdint.h>

#include "ppp_rtk/pr_etat.h"

/* Numéro de message RTCM des messages privés : provisoire, à remplacer avant toute diffusion. */
#define PR_MSG_REGIONAL 4090u

typedef struct {
    size_t octets, trames;
    size_t octets_horloges, octets_code, octets_phase, octets_iono, octets_tropo, octets_entete;
    size_t n_sats;       /* satellites transmis */
    size_t n_hors_champ; /* satellites non transmis : une valeur dépasse la portée d'un champ */
    size_t n_refiges;    /* satellites dont les constantes ont été figées à cette époque (nouveaux, ou série changée) */
} pr_diffusion_bilan;

typedef struct pr_diffusion pr_diffusion;
[[nodiscard]] int pr_diffusion_creer(pr_diffusion **out);
void pr_diffusion_liberer(pr_diffusion *d);
/* Encode l'état d'une époque en trames RTCM 3 (tramage et CRC compris). `out` est alloué (free).
 * GC_OK, GC_ERR_NULL, GC_ERR_NOMEM. */
[[nodiscard]] int pr_diffusion_encoder(pr_diffusion *d, const pr_etat *etat, uint8_t **out, size_t *len, pr_diffusion_bilan *bilan);

typedef struct {
    uint64_t octets, trames, crc_faux, illisibles, epoques, epoques_incompletes;
} pr_reception_compteurs;

typedef struct pr_reception pr_reception;
[[nodiscard]] int pr_reception_creer(pr_reception **out);
void pr_reception_liberer(pr_reception *r);
/* Des octets du flux. GC_OK, GC_ERR_NULL, GC_ERR_NOMEM. */
[[nodiscard]] int pr_reception_pousser(pr_reception *r, const uint8_t *octets, size_t n);
/* L'état de la dernière époque complète, s'il y en a une de nouvelle depuis le dernier appel. L'état relu
 * vaut l'état diffusé à ceci près : les constantes figées en sont retirées (un entier de cycles par
 * signal, un terme commun par constellation), et les valeurs sont arrondies à la résolution des champs. */
bool pr_reception_etat(pr_reception *r, pr_etat *out);
const pr_reception_compteurs *pr_reception_cumuls(const pr_reception *r);

#endif
