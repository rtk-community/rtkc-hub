/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Retrait d'un message aux rovers, PROPRE AU HUB C (chantier 16 des données de la maquette Vigie,
 * page Rovers › Appareils ; ROUTES_C_SEUL de tools/routes_rust.py, le hub Rust répond 404).
 *
 * Réglage du back-office (table `settings`, clé « rovers:messages:retrait », {"enabled": bool}),
 * ÉTEINT PAR DÉFAUT. Allumé, chaque POST /api/v1/rover-messages est noté (texte, gravité, cible,
 * appareils touchés et numéro de leur événement : tables rover_messages et
 * rover_message_targets, migration 0140) ; la réponse du POST reste celle du hub Rust. Éteint :
 * rien n'est noté et tout ce qui l'a été est effacé. Purge au plafond de conservation (182 jours
 * au plus, mh_db_purge).
 *
 * Retirer un message, c'est envoyer à chaque appareil qui l'a reçu, et dont c'est encore le
 * dernier message de l'opérateur, un nouvel événement `operator_message` (gravité info,
 * data.withdrawn = true) qui le remplace : l'application rover garde le DERNIER message de
 * l'opérateur, aucune mise à jour du rover n'est nécessaire. Un appareil qui a reçu un message plus
 * récent n'est pas dérangé.
 *
 * Ce fichier : fonctions pures (fuzzées) ; les routes sont dans routes_rover_messages.c.
 */
#ifndef MH_ROVER_MESSAGES_H
#define MH_ROVER_MESSAGES_H

#include <stddef.h>
#include <stdint.h>

#include "buf.h"
#include "compat.h"

#define MH_RMSG_CLE "rovers:messages:retrait"
enum { MH_RMSG_REGLAGE_MAX = 256, MH_RMSG_EXTRAIT = 80, MH_RMSG_JOURS = 182 };

/* Valeur de la clé en base (texte JSON, MH_RMSG_REGLAGE_MAX octets au plus) : {"enabled": bool}.
 * Vrai et *actif ; faux sinon (*actif inchangé). */
NODISCARD bool mh_rmsg_reglage_lire(const char *txt, size_t n, bool *actif);

/* Texte de l'événement de retrait : « Message de l'opérateur retiré : « extrait » », l'extrait
 * étant les MH_RMSG_EXTRAIT premiers caractères du message (coupé à la frontière d'un caractère,
 * « … » ajouté s'il est coupé ; un octet qui n'est pas de l'UTF-8 valide est remplacé par « ? »).
 * Le texte rendu est toujours de l'UTF-8 valide, sans octet nul ni caractère de commande. */
void mh_rmsg_avis(const char *msg, size_t n, mh_buf *out);

/* Côté base (routes_rover_messages.c), appelé par POST /api/v1/rover-messages après l'envoi :
 * note le message et ses destinataires (`devs` : identifiants des appareils en colonne 0) si le
 * réglage est allumé ; sinon ne fait rien. `mountpoints` : tableau text[] de PostgreSQL (texte),
 * ou nul. Une erreur est journalisée, jamais rendue : la réponse du POST reste celle du Rust. */
typedef struct mh_db mh_db;
typedef struct pg_result PGresult;
void mh_rmsg_noter(mh_db *db, int64_t user_id, const char *msg, const char *sev, const char *scope,
		   const char *mountpoints, const PGresult *devs);

#endif
