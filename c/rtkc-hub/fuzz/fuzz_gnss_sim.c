/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * libFuzzer : options de `gnss-sim files` et `gnss-sim network` (src/gnss_sim.c), lues sans
 * simuler. Entrée : un octet de durée et d'intervalle, huit de graine, puis les options séparées
 * par des fins de ligne (textes quelconques, octets nuls compris : ils coupent l'option).
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_sim.h"
#include "ppp_cli.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size < 9)
		return 0;
	static const double DUREES[4] = {600.0, 0.0, -1.0, 1e300};
	static const double INTERVALLES[4] = {30.0, 1.0, 0.0, 1e-300};
	double duree = DUREES[data[0] & 3], intervalle = INTERVALLES[(data[0] >> 2) & 3];
	uint64_t graine = 0;
	memcpy(&graine, data + 1, 8);
	data += 9;
	size -= 9;
	char *texte = malloc(size + 1);
	char **opt = malloc((size + 1) * sizeof *opt);
	if (!texte || !opt) {
		free(texte);
		free(opt);
		return 0;
	}
	memcpy(texte, data, size);
	texte[size] = 0;
	int n = 0;
	char *p = texte;
	for (;;) {
		opt[n++] = p;
		char *nl = memchr(p, '\n', (size_t)(texte + size - p));
		if (!nl)
			break;
		*nl = 0;
		p = nl + 1;
	}
	char err[MH_CLI_ERR];
	ge_sim_config cfg;
	const char *marker;
	(void)mh_sim_files_config(duree, intervalle, graine, n, opt, &cfg, &marker, err, sizeof err);
	ge_simnet_config net;
	ge_net_receiver *rs;
	if (mh_sim_network_config(duree, intervalle, graine, n, opt, &net, &rs, err, sizeof err) == 0)
		mh_sim_network_config_free(rs, net.n_receivers);
	free(opt);
	free(texte);
	return 0;
}
