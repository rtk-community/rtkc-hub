// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Cible libFuzzer : chargement complet de caster.yaml (lecteur YAML + conversions + résumé).

#define _POSIX_C_SOURCE 200809L

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "config/config.h"

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille);

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille) // nodiscard: non, appelée par libFuzzer
{
	struct caster_config cfg;
	struct erreur err;
	if (!config_lire_texte((const char *)donnees, taille, &cfg, &err)) {
		if (!erreur_presente(&err) || cfg.listen != nullptr) {
			abort();
		}
		return 0;
	}
	if (cfg.nb_listen == 0 || cfg.nb_avertissements > CONFIG_AVERTISSEMENTS_MAX) {
		abort();
	}
	FILE *nul = fopen("/dev/null", "w");
	if (nul != nullptr) {
		config_resumer(&cfg, nul);
		fclose(nul);
	}
	config_liberer(&cfg);
	return 0;
}
