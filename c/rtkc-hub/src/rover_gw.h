/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Passerelle WebSocket des rovers : état en mémoire partagé entre les routes (fils de travail) et
 * les sessions (fil réseau), sous verrou, comme les statiques du Rust :
 *   - tickets d'ouverture (api/rover_ws.rs : issue_ticket, consume_ticket ; usage unique, 30 s) ;
 *   - places de session (SESSIONS, MAX_SESSIONS) ;
 *   - noms NTRIP à usage unique des sessions d'appareil (rover_devices.rs : gateway_user_for,
 *     gateway_forget, gateway_device_of, gateway_hashes) et appareils révoqués depuis le démarrage
 *     (forget_device, device_revoked).
 *
 * mh-poller (rover_events::watch_once) a besoin de gateway_device_of : le back-office recopie la
 * table « empreinte → appareil » dans un fichier privé (0600, écrit à côté puis renommé) à chaque
 * changement, que le poller relit : `passerelle-ws` du dossier privé du hub (prive.h :
 * `$MH_RUN_DIR`, ou à défaut `<HUB_ARCHIVE_DIR>/_jobs/.prive`), relu seulement s'il est
 * ordinaire, au compte du hub et de taille bornée.
 */
#ifndef MH_ROVER_GW_H
#define MH_ROVER_GW_H

#include <stddef.h>

#include "compat.h"
#include "config.h"

#define MH_GW_TICKET_TTL_S 30
#define MH_GW_MAX_TICKETS 10000
#define MH_GW_MAX_SESSIONS 200

/* Fichier de la table des noms (back-office et poller) : chemin dans `out`. */
void mh_gw_file(const mh_config *cfg, char *out, size_t n);
/* Back-office : dossier du fichier retenu (à appeler au démarrage, avant tout ticket). */
void mh_gw_init(const mh_config *cfg);

/* issue_ticket : ticket de 32 caractères dans out[33] ; `device` (12 caractères) ou nullptr.
 * Faux si 10 000 tickets sont en attente (ou erreur du tirage). */
NODISCARD bool mh_gw_issue_ticket(const char *device, char out[33]);
/* consume_ticket : vrai si le ticket existait et n'était pas expiré ; `dev` reçoit l'appareil
 * (chaîne vide pour un ticket public). */
NODISCARD bool mh_gw_consume_ticket(const char *id, size_t n, char dev[13]);

/* reserve_session / place rendue. */
NODISCARD bool mh_gw_reserve_session(void);
void mh_gw_release_session(void);

/* gateway_user_for : nom « ws-<24> » dans user[28], rattaché à l'appareil. */
NODISCARD bool mh_gw_user_for(const char *device, char user[28]);
void mh_gw_forget(const char *user);
/* gateway_hashes : empreintes (64 caractères) des noms de l'appareil ; tableau alloué (free),
 * *n éléments. */
NODISCARD int mh_gw_hashes(const char *device, char (**out)[65], size_t *n);
/* forget_device (révocation, effacement) et device_revoked. */
void mh_gw_forget_device(const char *device);
NODISCARD bool mh_gw_device_revoked(const char *device);
/* Fin du programme : tickets, utilisateurs et appareils révoqués gardés en mémoire libérés. */
void mh_gw_free_all(void);

/* Poller : table relue depuis le fichier (gateway_device_of). */
typedef struct {
	char (*hash)[65];
	char (*dev)[13];
	size_t n;
} mh_gw_table;
/* 0 (table vide si le fichier est absent), -1 en cas d'erreur de lecture. */
NODISCARD int mh_gw_table_load(const mh_config *cfg, mh_gw_table *t);
/* Appareil de l'empreinte, ou nullptr. */
const char *mh_gw_table_device_of(const mh_gw_table *t, const char *hash);
void mh_gw_table_free(mh_gw_table *t);

#endif
