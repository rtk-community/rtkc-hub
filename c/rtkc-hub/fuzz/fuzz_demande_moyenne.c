/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : corps envoyé par une Station avec une demande de nouvelle moyenne
 * (POST /api/v1/station/survey-request, src/demande_moyenne.c, propre au hub C, contrat 23), et
 * motif de refus écrit par l'opérateur. Entrée : le corps tel quel, lu pour la base « QVNT » ; puis
 * relu comme motif de refus. Propriétés : jamais de plantage ni de lecture hors de l'entrée ; un
 * corps accepté a un motif de la liste fermée et un commentaire (s'il y en a un) d'au plus 280
 * octets, sans octet nul ni caractère de commande ; tout refus a un code et un statut du contrat ;
 * un texte gardé tient dans sa limite.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "demande_moyenne.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	mh_dm_demande d;
	char champ[65];
	mh_dm_err e = mh_dm_lire((const char *)data, size, "QVNT", &d, champ);
	if (e == MH_DM_OK) {
		if ((int)d.motif < 0 || (int)d.motif > 3)
			abort();
		if (d.commentaire) {
			if (d.commentaire_len == 0 || d.commentaire_len > MH_DM_COMMENTAIRE_MAX ||
			    strlen(d.commentaire) != d.commentaire_len)
				abort();
			for (size_t i = 0; i < d.commentaire_len; i++) {
				unsigned char c = (unsigned char)d.commentaire[i];
				if (c < 0x20 || c == 0x7F)
					abort();
			}
		}
	} else {
		if (d.commentaire || !strcmp(mh_dm_code(e), "ok"))
			abort();
		int st = mh_dm_statut(e);
		if (st != 400 && st != 403 && st != 413 && st != 422 && st != 500)
			abort();
		if (e == MH_DM_E_CHAMP && strlen(champ) > 64)
			abort();
	}
	mh_dm_free(&d);
	int t = mh_dm_texte((const char *)data, size, MH_DM_REFUS_MAX, true);
	if (t < -1 || t > 1 || (t == 1 && (size > MH_DM_REFUS_MAX || memchr(data, 0, size) || memchr(data, '\r', size))))
		abort();
	return 0;
}
