/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Alertes que la base de données n'a pas pu inscrire (disque plein), PROPRE AU HUB C. Elles partent quand même
 * par webhook, Telegram et courriel aux administrateurs :
 *   - une fois par clé et par épisode, quel que soit le nombre de tours et de programmes. Un épisode va du
 *     premier refus à la résolution ;
 *   - la base accepte de nouveau : l'alerte y est inscrite comme déjà envoyée ;
 *   - résolue avant d'avoir pu être inscrite : la résolution part une fois, elle aussi ;
 *   - 5 alertes de bases par heure et 10 de la machine au plus, puis un seul message pour toutes les autres, et un
 *     seul quand la base enregistre de nouveau. Vigie les montre alors toutes.
 * Le registre est en mémoire partagée (/dev/shm : pas sur le disque plein), commun aux programmes d'un même
 * conteneur (hub et mh-poller) ou de la machine sans Docker, et gardé si l'un d'eux repart. mh-qc et mh-ppp, dans
 * leur conteneur, ont le leur : ils ne lèvent aucune des clés des autres. Relancer un conteneur l'efface.
 */
#ifndef MH_ALERTES_DIRECTES_H
#define MH_ALERTES_DIRECTES_H

#include "comptes.h"
#include "config.h"

enum { MH_DIRECTES_BASES_H = 5, MH_DIRECTES_MACHINE_H = 10, MH_DIRECTES_GROUPE_MS = 60000 };

/* Au démarrage d'un service : `cfg` (canaux) est recopiée, et les alertes de comptes.c passent par ici. */
void mh_alertes_directes_regler(const mh_config *cfg);
/* Adresses des administrateurs, relues tant que la base répond. */
void mh_alertes_directes_destinataires(mh_db *db);
/* Alerte à dire sans la base (elle ne répond plus), et sa fin. */
void mh_alerte_directe(const char *cle, const char *level, const char *source, const char *mp, const char *message);
void mh_alerte_directe_finie(const char *cle);
/* Secondes depuis le dernier refus de cette alerte, ou -1 si aucun épisode n'est ouvert. */
NODISCARD int64_t mh_alerte_directe_age(const char *cle);
/* Essais : attend les envois en cours ; délai du message groupé (0 : MH_DIRECTES_GROUPE_MS). */
void mh_alertes_directes_attendre(void);
void mh_alertes_directes_delai(int ms);
/* Fichier du registre de cette base de données (« » : aucun) ; sans identifiant ni mot de passe dans le nom. */
const char *mh_alertes_directes_registre(const char *url);

#endif
