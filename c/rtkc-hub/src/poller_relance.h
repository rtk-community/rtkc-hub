/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * mh-poller gardé en marche par mh-backoffice (propre au hub C ; le Rust fait tourner ses tâches de
 * fond dans le back-office). Un fil le lance, puis le regarde chaque seconde :
 *
 *   - arrêté, ou sans signe de vie depuis MH_POLLER_MUET_S (poller_vie.h) alors que la base répond :
 *     une ligne d'erreur, l'alerte critique « hub:poller », et la relance. Base muette : mh-poller
 *     attend la base, le tuer ne servirait à rien, il est laissé en marche. De même si le signe de vie
 *     ne peut pas s'écrire : alerte « hub:archives » à part, tant que dure le refus ;
 *   - attente avant la relance : 1 s, puis le double à chaque nouvel arrêt, 5 min au plus. Le compte
 *     repart de zéro, et l'alerte se referme, après MH_POLLER_STABLE_S de marche. Le hub ne s'arrête
 *     jamais lui-même pour cela : le conteneur n'est pas relancé en boucle ;
 *   - l'alerte part même sans mh-poller, qui envoie d'habitude les alertes : courriel aux
 *     administrateurs par le back-office dès le premier arrêt ; à partir du deuxième, le back-office
 *     sert aussi les autres canaux (webhook, Telegram) entre deux relances, quand aucun mh-poller ne
 *     tourne ;
 *   - jamais deux à la fois : la relance attend que l'ancien soit fini (waitpid), mh-poller meurt avec
 *     le back-office qui l'a lancé, même tué, et il tient le verrou de son signe de vie.
 */
#ifndef MH_POLLER_RELANCE_H
#define MH_POLLER_RELANCE_H

#include <signal.h>
#include <stdint.h>
#include <sys/types.h>

#include "compat.h"
#include "config.h"

/* mh-poller, tant qu'il n'a pas été attendu (0 : aucun) : tué avec le hub si l'arrêt est forcé (arret.h). */
extern _Atomic pid_t mh_poller_vif;

/* Lance mh-poller (chemin MH_POLLER) et le garde en marche. `cfg` doit rester valable jusqu'à
 * mh_poller_arreter. Sans MH_POLLER : un avertissement, aucune tâche de fond. */
void mh_poller_garder(const mh_config *cfg);
/* Arrête mh-poller (SIGTERM, puis SIGKILL après MH_ARRET_ATTENTE_POLLER_S) et le fil. 0, ou -1 s'il
 * s'est arrêté anormalement. */
NODISCARD int mh_poller_arreter(void);

typedef struct {
	bool voulu;	  /* MH_POLLER réglé : sans lui, le reste ne dit rien */
	bool ok;	  /* en marche, sans retard dans ses signes de vie */
	int64_t vie_s;	  /* dernier signe de vie, secondes Unix ; 0 : aucun depuis le démarrage du hub */
	unsigned arrets;  /* arrêts et blocages depuis le démarrage du hub */
} mh_poller_etat;
mh_poller_etat mh_poller_etat_lire(void);

#endif
