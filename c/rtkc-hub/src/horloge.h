/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * État de synchronisation de l'horloge du serveur, propre au hub C (décision du propriétaire
 * du 16/12). L'agent serveur lit l'état que le noyau tient pour la discipline NTP
 * (adjtimex en lecture seule, modes = 0 : rien n'est réglé). L'horloge du noyau est commune
 * au conteneur et à la machine : c'est donc bien l'état de la machine.
 */
#ifndef MH_HORLOGE_H
#define MH_HORLOGE_H

#include <jansson.h>

/* Décode le retour d'adjtimex : `ret` (TIME_OK…TIME_ERROR, ou -1 avec `err` = errno),
 * `status` (bits STA_*), `maxerror_us`, `esterror_us` et `offset` (µs, ou ns si STA_NANO).
 * Rend {synchronized: bool|null, state, maxerror_ms, esterror_ms, offset_ms, reason}. */
json_t *mh_horloge_decoder(int ret, int err, int status, long maxerror_us, long esterror_us, long offset);
/* Lit l'état du noyau (adjtimex, modes = 0) et le décode. */
json_t *mh_horloge_lire(void);
typedef struct {
	double debut;
	double precedent;
	bool en_cours;
} mh_suivi_horloge;

/* Durée continue observée par cet agent. Horloge monotone en secondes, état initial à zéro.
 * Un état inconnu rompt la série, sans prouver que le serveur est revenu à l'heure. */
void mh_horloge_suivre(json_t *releve, double maintenant, mh_suivi_horloge *suivi);

#endif
