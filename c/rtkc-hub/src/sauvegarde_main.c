/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
#include "sauvegarde_archive.h"

#include <inttypes.h>

/* Aucun chemin ni extrait de fichier dans les diagnostics. Version et date
 * sont strictement bornées et validées avant de former la réponse. */
int main(int argc, char **argv)
{
	if (argc != 3)
		return SAUVEGARDE_ERREUR;
	struct sauvegarde_info info;
	int r = sauvegarde_archive(stdin, argv[1], argv[2], &info);
	if (r != SAUVEGARDE_OK)
		return r;
	const char *detail = "";
	if (info.mesures == MESURES_PRESENTES)
		detail = ",\"measurements\":true";
	else if (info.mesures == MESURES_ABSENTES)
		detail = ",\"measurements\":false";
	if (printf("{\"format\":1,\"version\":\"%s\",\"migration\":%" PRIu64
		   ",\"date\":\"%s\",\"bases\":%" PRIu64 ",\"comptes\":%" PRIu64 ",\"sql_bytes\":%" PRIu64 "%s}\n",
		   info.version, info.migration, info.date, info.bases, info.comptes, info.octets_sql, detail) < 0 ||
	    fflush(stdout) == EOF)
		return SAUVEGARDE_ERREUR;
	return SAUVEGARDE_OK;
}
