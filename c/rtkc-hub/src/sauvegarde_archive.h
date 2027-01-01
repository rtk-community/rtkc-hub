/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
#ifndef MH_SAUVEGARDE_ARCHIVE_H
#define MH_SAUVEGARDE_ARCHIVE_H

#include <stdint.h>
#include <stdio.h>

#include "compat.h"
#include "versions_etiquette.h"

/* Codes de sortie de mh-sauvegarde, également utilisés par l'agent hôte. */
enum {
	SAUVEGARDE_OK = 0,
	SAUVEGARDE_INVALIDE = 2,
	SAUVEGARDE_INCOMPLETE = 3,
	SAUVEGARDE_RECENTE = 4,
	SAUVEGARDE_LIMITE = 5,
	SAUVEGARDE_ERREUR = 6
};

struct sauvegarde_info {
	char version[MH_VH_ETIQUETTE_MAX];
	char date[21];
	uint64_t migration, bases, comptes, octets_sql;
	/* Le cache des latences existe à partir de la migration 0203. */
	bool cache;
	/* Zéro pour un ancien manifeste. Les séries et leur cache vont ensemble. */
	enum { MESURES_INCONNUES, MESURES_ABSENTES, MESURES_PRESENTES } mesures;
};

/* Flux USTAR déjà décompressé, lu sans extraction ni retour en arrière. Les hachages
 * vérifient la cohérence du fichier, pas sa provenance. La restauration reste
 * responsable du contrôle du SQL et des réglages avant toute mise en service.
 * Ne remplit info qu'après validation, fin de flux comprise. */
NODISCARD int sauvegarde_archive(FILE *entree, const char *version, const char *migration,
				struct sauvegarde_info *info);

#endif
