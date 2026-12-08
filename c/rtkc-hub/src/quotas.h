/* (Nommé quotas.h et non limits.h : -Isrc masquerait le <limits.h> du système.) */
/*
 * Compteurs en mémoire du processus, protégés par un verrou :
 *  - mh_lockout : verrouillage progressif des connexions (securite.rs : Lockout) ;
 *  - mh_limiter : seau à jetons par clé (api/rover_devices.rs : Limiter).
 * Taille bornée comme le Rust (20 000 et 100 000 clés). L'heure est celle de CLOCK_MONOTONIC.
 */
#ifndef MH_QUOTAS_H
#define MH_QUOTAS_H

#include <stdint.h>

#include "compat.h"

typedef struct mh_counter mh_counter;

/* Compteurs partagés du processus (créés au premier appel, jamais libérés avant la sortie). */
mh_counter *mh_logins(void);  /* securite::logins */
mh_counter *mh_resets(void);  /* securite::resets */
mh_counter *mh_limiter(void); /* rover_devices::limiter */
mh_counter *mh_code_limiter(void); /* mfa : essais de code par compte */
mh_counter *mh_station_limiter(void); /* station::station_limiter */
void mh_counters_free(void);

double mh_now_s(void); /* horloge monotone, secondes */

/* Lockout::locked : attente restante (s), ou 0 si la clé n'est pas verrouillée. */
NODISCARD uint64_t mh_lockout_locked(mh_counter *l, const char *key, double now);
/* Lockout::fail : durée du verrou s'il en commence un, sinon 0. */
uint64_t mh_lockout_fail(mh_counter *l, const char *key, double now);
/* Verrou fixe (réglage « Mots de passe faux » du hub C, castreg_reglages.h) : au `seuil`-ième échec
 * (compté comme Lockout::fail : remis à zéro après une heure sans échec), verrou de `duree` s, puis
 * de nouveau `seuil` essais. Durée du verrou s'il en commence un, sinon 0. */
uint64_t mh_lockout_fail_fixe(mh_counter *l, const char *key, double now, uint32_t seuil, uint64_t duree);
void mh_lockout_success(mh_counter *l, const char *key);

/* Limiter::check : 0 si permis, sinon le délai d'attente (s). */
NODISCARD uint64_t mh_limiter_check(mh_counter *l, const char *key, double per_min, double now);
/* Limiter::check_per_hour : `per_hour` par heure, rafale jusqu'à `per_hour`. */
NODISCARD uint64_t mh_limiter_check_per_hour(mh_counter *l, const char *key, double per_hour, double now);
/* Limiter::check_rate : capacité `cap`, `rate` jetons par seconde. */
NODISCARD uint64_t mh_limiter_check_rate(mh_counter *l, const char *key, double cap, double rate, double now);

#endif
