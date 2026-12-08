/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Réglages du caster vus du hub (Réseau › Caster : « Ports et chiffrement », « Réglages du
 * caster », « Sourcetable régénérée à … »), PROPRE AU HUB C, en lecture seule.
 *
 * Le hub ne connaît du caster que ce qu'il en règle lui-même : l'adresse et les ports où il le
 * joint (CASTER_HOST, CASTER_PORT, CASTER_ADM_PORT), l'adresse publique annoncée
 * (HUB_PUBLIC_CASTER_HOST, HUB_PUBLIC_CASTER_PORT), la façon d'écrire les mots de passe des
 * sources (CASTER_AUTH_HASH) et les fichiers qu'il écrit dans CASTER_CONFIG_DIR (sourcetable.dat,
 * source.auth, blocklist). Tous ces réglages sont des variables d'environnement lues au
 * démarrage : rien ne se change par l'API (pas de PUT) ; la différence avec le choix recommandé
 * dit quelle variable changer. Les réglages propres au caster (ports d'écoute, chiffrement,
 * certificat) sont dans la configuration du caster, que le hub ne lit pas.
 *
 * Heure de la dernière régénération de la sourcetable : date de modification de sourcetable.dat,
 * que le hub ne réécrit que si son contenu change (castercfg.c, write_if_changed) ; rien de
 * gardé en base.
 */
#ifndef MH_CASTREG_H
#define MH_CASTREG_H

#include <jansson.h>
#include <stdint.h>
#include <time.h>

#include "compat.h"

#define MH_CASTREG_NFICHIERS 3

typedef struct {
	const char *nom;  /* sourcetable.dat, source.auth, blocklist */
	bool present;     /* fichier ordinaire lu par stat */
	time_t modifie;   /* date de modification (secondes UTC) */
	long modifie_ms;  /* millisecondes de la date de modification */
	int64_t octets;
} mh_castreg_fichier;

typedef struct {
	const char *caster_host;
	uint16_t caster_port;
	uint16_t adm_port;
	bool hashed_auth;
	const char *auth_env; /* valeur brute de CASTER_AUTH_HASH, ou nullptr (défaut du hub) */
	const char *public_host; /* ou nullptr */
	bool has_public_port;
	uint16_t public_port;
	mh_castreg_fichier fichiers[MH_CASTREG_NFICHIERS];
} mh_castreg_entree;

/* Remplit e->fichiers depuis le dossier dir (stat, sans lire les fichiers). Un nom absent, qui
 * n'est pas un fichier ordinaire, ou un dossier illisible : present = false. */
void mh_castreg_fichiers(const char *dir, mh_castreg_entree *e);

/* Date UTC « AAAA-MM-JJTHH:MM:SS.mmmZ » ; faux si la date ne s'écrit pas. */
NODISCARD bool mh_castreg_date(time_t t, long ms, char out[32]);

/* Vue rendue par GET /api/v1/caster/settings : objet neuf, ou nullptr (mémoire). */
json_t *mh_castreg_vue(const mh_castreg_entree *e);

#endif
