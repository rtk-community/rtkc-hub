/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * libFuzzer : le caster factice de gnss-sim (src/gnss_sim_net.c, faux_caster.rs), qui lit les
 * octets d'un client : en-tête (chemin, Authorization, Ntrip-GGA…) puis lignes GGA. Entrée : ce
 * que le client envoie avant de fermer son côté ; la connexion est servie sur une paire de prises
 * jusqu'à la fin (période d'envoi 10 ms).
 */
#include <stdint.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <unistd.h>

#include "gnss_sim_net.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size > 65536)
		return 0;
	int sv[2];
	if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv) < 0)
		abort();
	if (size && write(sv[0], data, size) != (ssize_t)size)
		abort();
	shutdown(sv[0], SHUT_WR);
	(void)mh_sim_factice_session(sv[1], 10);
	close(sv[1]);
	char tmp[4096];
	while (read(sv[0], tmp, sizeof tmp) > 0) {
	}
	close(sv[0]);
	return 0;
}
