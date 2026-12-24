/* Boucle de 10 s des rovers et des stations dans mh-poller (rover_fond.c). */
#ifndef MH_ROVER_FOND_H
#define MH_ROVER_FOND_H

#include <stdint.h>

#include "compat.h"
#include "config.h"
#include "db.h"

/* rover_events::watch_once : 0 et le nombre d'événements émis, ou -1 (err). */
NODISCARD int mh_rover_watch_once(mh_db *db, const mh_config *cfg, size_t *emitted, char *err, size_t el);
/* station::advice_watch : 0, ou -1 (err). */
NODISCARD int mh_advice_watch(mh_db *db, char *err, size_t el);
/* station::notify_expiring_tokens : 0 et le nombre d'avis, ou -1 (err). */
NODISCARD int mh_notify_expiring_tokens(mh_db *db, uint64_t *n, char *err, size_t el);
/* Tour de l'heure : travaux RINEX et PPK (purge, calculs oubliés, dossiers orphelins), avis
 * d'échéance, événements de plus de 7 jours. */
void mh_rover_hourly(mh_db *db, const mh_config *cfg);
/* Au démarrage : travaux RINEX interrompus marqués en échec (PPK : mh_ppk_demarrage,
 * dans le back-office qui les calcule). */
void mh_rover_start(mh_db *db);

#endif
