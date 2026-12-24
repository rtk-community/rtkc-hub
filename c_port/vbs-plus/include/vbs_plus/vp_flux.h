/*
 * VBS+ : lecteur et contrôleur d'un flux RTCM 3 de corrections, vu du rover (étape 4).
 *
 * Il lit les octets comme un récepteur les lirait (trames, CRC, 1005/1006, 1033/1008, MSM4 à MSM7),
 * rend les époques de mesures avec la référence annoncée, et compte tout ce qui rendrait le flux
 * incohérent : mesures sans station, numéros de station mêlés, 1005 et 1006 en désaccord, antennes en
 * désaccord, époque hors grille, répétée ou en arrière, époque jamais fermée, trous, temps de
 * verrouillage qui ne repart pas quand la référence change.
 *
 * Il sert au banc (le rover d'évaluation reçoit ce que le flux contient vraiment, pas les structures
 * du service) et à contrôler un flux enregistré. Il n'a pas d'état caché : tout ce qu'il sait vient
 * des octets.
 */
#ifndef VP_FLUX_H
#define VP_FLUX_H

#include <stddef.h>
#include <stdint.h>

#include "gnss_engine/ge_obs.h"

typedef struct {
    uint64_t octets, trames, crc_faux, octets_ecartes;
    uint64_t messages_station; /* 1005 et 1006 */
    uint64_t messages_antenne; /* 1033 et 1008 */
    uint64_t messages_mesures; /* MSM */
    uint64_t autres;
    uint64_t epoques, references;
    uint64_t trous, epoques_manquantes;
    double plus_long_trou_s;
    double station_max_s; /* plus long intervalle (temps du flux) entre deux annonces de la station */
    /* Époques lues que l'appelant n'a pas prises à temps (pas un défaut du flux) : voir vp_flux_pousser. */
    uint64_t epoques_perdues;
    /* Défauts : un flux cohérent les laisse tous à zéro. */
    uint64_t mesures_sans_station;
    uint64_t numeros_meles;
    uint64_t positions_incoherentes;
    uint64_t antennes_incoherentes;
    uint64_t hors_grille, retours;
    uint64_t epoques_ouvertes;
    uint64_t illisibles;
    uint64_t verrous_non_remis;
} vp_flux_compteurs;
/* Somme des défauts. */
uint64_t vp_flux_defauts(const vp_flux_compteurs *c);

/* Une époque lue. `obs` est possédée par l'appelant (ge_epoch_obs_free). */
typedef struct {
    ge_epoch_obs obs;
    uint16_t station_id;
    bool has_position;
    double position[3];
    double hauteur_antenne_m;
    bool reference_changee; /* première époque d'une nouvelle référence (numéro ou position) */
    char antenne[32];       /* du 1033, à défaut du 1008 */
} vp_flux_epoque;

typedef struct vp_flux vp_flux;
/* `cadence_s` : cadence attendue (multiple de la milliseconde). GC_OK, GC_ERR_NULL, GC_ERR_DOMAIN, GC_ERR_NOMEM. */
[[nodiscard]] int vp_flux_creer(double cadence_s, vp_flux **out);
void vp_flux_liberer(vp_flux *f);
/* Des octets du flux. `pres` : l'heure approchée, pour lever l'ambiguïté des MSM. Elle sert à la première
 * époque : à une demi-semaine près, mais à 12 heures près si cette époque porte du GLONASS (qui ne date que dans
 * le jour). Ensuite, la dernière époque lue la remplace, sauf si `pres` la dépasse de plus de 12 heures ;
 * une époque déjà ouverte date toujours les messages qui la suivent, jusqu'à sa fermeture.
 * Limite : un flux dont les dates sautent deux fois de suite loin en avant (deux fois 3 jours, ou deux fois 10 heures
 * si GLONASS est seul) entraîne le lecteur, même avec une heure juste. Les époques justes qui suivent sont alors datées
 * une semaine (un jour pour GLONASS seul) trop tard, jusqu'à ce que `pres` dépasse la dernière de plus de 12 heures.
 * Au plus 256 époques attendent vp_flux_prendre : au-delà, la plus ancienne est perdue et comptée
 * (`epoques_perdues`) ; pousser un fichier par morceaux. GC_OK, GC_ERR_NULL, GC_ERR_NOMEM. */
[[nodiscard]] int vp_flux_pousser(vp_flux *f, const uint8_t *octets, size_t n, ge_epoch pres);
/* L'époque suivante, s'il y en a une de complète. */
bool vp_flux_prendre(vp_flux *f, vp_flux_epoque *out);
const vp_flux_compteurs *vp_flux_cumuls(const vp_flux *f);

#endif
