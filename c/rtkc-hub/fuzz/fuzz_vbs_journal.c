/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : durée du journal de vbsd (src/vbs_journal.c, propre au hub C).
 * Entrées extérieures : la valeur du réglage lue en base (clé « vbs:journal ») ; le fichier
 * journal.conf (dossier partagé avec le conteneur de vbsd) ; les noms des fichiers du dossier du
 * journal.
 * Propriétés : jamais de plantage, de lecture hors de l'entrée ni de fuite ; lecture déterministe ;
 * une valeur acceptée a 1 à 182 jours, tient en MH_VBSJ_REGLAGE_MAX octets sans octet nul ; une
 * valeur refusée laisse le réglage inchangé ; journal.conf donne toujours 0 à 182 jours, et le
 * texte que le hub écrit se relit à l'identique ; un nom accepté a la forme vbsd-AAAA-MM-JJ.log.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "vbs_journal.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	const char *s = (const char *)data;
	mh_vbsj_reglage a = {.enabled = true, .days = 42}, b = {.enabled = false, .days = 43};
	bool ok1 = mh_vbsj_reglage_lire(s, size, &a);
	bool ok2 = mh_vbsj_reglage_lire(s, size, &b);
	if (ok1 != ok2)
		abort();
	if (ok1 && (a.enabled != b.enabled || a.days != b.days || a.days < 1 || a.days > MH_VBSJ_MAX_JOURS ||
		    size > MH_VBSJ_REGLAGE_MAX || memchr(s, '\0', size)))
		abort();
	if (!ok1 && (!a.enabled || a.days != 42 || b.enabled || b.days != 43))
		abort();
	if (ok1) {
		int j = mh_vbsj_jours(&a);
		char t[16];
		mh_vbsj_conf_texte(j, t);
		if (mh_vbsj_conf_lire(t, strlen(t)) != j)
			abort();
	}

	int c = mh_vbsj_conf_lire(s, size);
	if (c < 0 || c > MH_VBSJ_MAX_JOURS || c != mh_vbsj_conf_lire(s, size))
		abort();

	char nom[64];
	size_t n = size < sizeof nom - 1 ? size : sizeof nom - 1;
	memcpy(nom, s, n);
	nom[n] = '\0';
	int d = -1;
	if (mh_vbsj_nom_date(nom, &d)) {
		if (strlen(nom) != 19 || memcmp(nom, "vbsd-", 5) || memcmp(nom + 15, ".log", 4) || d < 0 || d > 99999999)
			abort();
	}
	return 0;
}
