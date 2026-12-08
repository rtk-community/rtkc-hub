/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * libFuzzer : la doublure de vbsd de gnss-sim (src/gnss_sim_net.c), seule commande qui lit des
 * octets venus d'un client. Entrée : un octet de réglages (fenêtre en km), puis la requête du
 * client, puis, après le premier octet 0x1E, la sourcetable que sert un faux caster local
 * (127.0.0.1, dans un fil ; il refuse tout point de montage par un 404).
 */
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>

#include "gnss_sim_net.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static pthread_mutex_t verrou = PTHREAD_MUTEX_INITIALIZER;
static uint8_t *table;
static size_t table_len;
static uint16_t caster_port;

static void *caster_fil(void *arg)
{
	int l = *(int *)arg;
	for (;;) {
		int s = accept(l, nullptr, nullptr);
		if (s < 0)
			continue;
		char h[4096];
		size_t n = 0;
		while (n < sizeof h - 1) {
			ssize_t r = read(s, h + n, 1);
			if (r <= 0)
				break;
			n++;
			if (n >= 4 && !memcmp(h + n - 4, "\r\n\r\n", 4))
				break;
		}
		if (n >= 6 && !memcmp(h, "GET / ", 6)) {
			pthread_mutex_lock(&verrou);
			static const char E[] = "HTTP/1.1 200 OK\r\nContent-Type: gnss/sourcetable\r\n\r\n";
			(void)!write(s, E, sizeof E - 1);
			if (table_len)
				(void)!write(s, table, table_len);
			pthread_mutex_unlock(&verrou);
		} else {
			static const char R[] = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n";
			(void)!write(s, R, sizeof R - 1);
		}
		close(s);
	}
	return nullptr;
}

static void demarrer(void)
{
	static int l = -1;
	if (l >= 0)
		return;
	l = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
	struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
	socklen_t al = sizeof a;
	if (l < 0 || bind(l, (struct sockaddr *)&a, sizeof a) || listen(l, 64) ||
	    getsockname(l, (struct sockaddr *)&a, &al))
		abort();
	caster_port = ntohs(a.sin_port);
	pthread_t t;
	if (pthread_create(&t, nullptr, caster_fil, &l))
		abort();
	pthread_detach(t);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size < 1 || size > 65536)
		return 0;
	demarrer();
	static const double MINS[4] = {0.0, 13.0, 1e9, -1.0}, MAXS[4] = {60.0, 1e9, 0.5, 20000.0};
	double min_km = MINS[data[0] & 3], max_km = MAXS[(data[0] >> 2) & 3];
	data++;
	size--;
	const uint8_t *sep = memchr(data, 0x1E, size);
	size_t rl = sep ? (size_t)(sep - data) : size;
	pthread_mutex_lock(&verrou);
	free(table);
	table = nullptr;
	table_len = 0;
	if (sep && size - rl - 1 > 0) {
		table_len = size - rl - 1;
		table = malloc(table_len);
		if (!table)
			abort();
		memcpy(table, sep + 1, table_len);
	}
	pthread_mutex_unlock(&verrou);
	int sv[2];
	if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv) < 0)
		abort();
	if (rl)
		(void)!write(sv[0], data, rl);
	shutdown(sv[0], SHUT_WR);
	char err[1024];
	(void)mh_sim_vbsd_session(sv[1], "127.0.0.1", caster_port, min_km, max_km, 0, err, sizeof err);
	close(sv[1]);
	char tmp[4096];
	while (read(sv[0], tmp, sizeof tmp) > 0) {
	}
	close(sv[0]);
	return 0;
}
