/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Ciel fabriqué pour les essais du levé absolu : mêmes fichiers que « mh-gnss-sim files », mais l'heure de départ et un
 * déplacement de l'antenne se choisissent.
 *
 *   leve-ciel dossier durée_s pas_s graine jour déplacement_h est nord haut [bruit_code bruit_phase]
 *
 * `jour` : jours depuis le 1er janvier 1970, début à 0 h GPS. `déplacement_h` : heure à laquelle l'antenne se déplace de
 * (est, nord, haut) mètres ; négatif : elle ne bouge pas. Lié avec --wrap=ge_sim_world_new. Outil d'essai, jamais livré.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_sim.h"
#include "ppp_cli.h"

#include "gnss_engine/ge_time.h"

static struct {
	int64_t jour;
	double heure, enu[3], code, phase;
} ciel;

int __real_ge_sim_world_new(ge_sim_world *w, const ge_sim_config *cfg);
int __wrap_ge_sim_world_new(ge_sim_world *w, const ge_sim_config *cfg);
int __wrap_ge_sim_world_new(ge_sim_world *w, const ge_sim_config *cfg)
{
	ge_sim_config c = *cfg;
	c.start = ge_epoch_new(ciel.jour * 86400 - GE_GPS_EPOCH_UNIX, 0.0);
	if (ciel.heure >= 0.0) {
		c.motion.kind = GE_MOTION_STEP;
		c.motion.at_s = ciel.heure * 3600.0;
		memcpy(c.motion.enu, ciel.enu, sizeof ciel.enu);
	}
	if (ciel.code > 0.0) {
		c.noise_code = ciel.code;
		c.noise_phase = ciel.phase;
	}
	return __real_ge_sim_world_new(w, &c);
}

int main(int argc, char **argv)
{
	if (argc != 10 && argc != 12) {
		fputs("usage : leve-ciel dossier durée_s pas_s graine jour déplacement_h est nord haut [bruit_code bruit_phase]\n", stderr);
		return 2;
	}
	ciel.jour = strtoll(argv[5], nullptr, 10);
	ciel.heure = strtod(argv[6], nullptr);
	for (int k = 0; k < 3; k++)
		ciel.enu[k] = strtod(argv[7 + k], nullptr);
	if (argc == 12) {
		ciel.code = strtod(argv[10], nullptr);
		ciel.phase = strtod(argv[11], nullptr);
	}
	char err[MH_CLI_ERR] = "";
	if (mh_sim_files(argv[1], strtod(argv[2], nullptr), strtod(argv[3], nullptr), strtoull(argv[4], nullptr, 10), 0, nullptr, err,
			 sizeof err) != 0) {
		fprintf(stderr, "Error: %s\n", err);
		return 1;
	}
	return 0;
}
