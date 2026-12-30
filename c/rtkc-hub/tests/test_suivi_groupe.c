/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Un relevé de caster fabriqué par ligne. Aucune connexion au caster. */
#include "mapi.h"
#include "poller.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static const char *releve;

int __wrap_mh_mapi_net(const mh_config *cfg, mh_cnet *out, char *err, size_t el);
int __wrap_mh_mapi_net(const mh_config *cfg, mh_cnet *out, char *err, size_t el)
{
	(void)cfg;
	snprintf(err, el, "relevé fabriqué invalide");
	return mh_cnet_parse(releve, strlen(releve), out);
}

int main(void)
{
	const char *url = getenv("MH_PUB_DB_URL");
	if (!url)
		return 2;
	mh_db_pool *pool = mh_db_pool_open(url, 1);
	if (!pool)
		return 1;
	mh_config cfg = {.database_url = (char *)url, .silent_after_s = 60,
			 .rover_max_sessions_per_ip = 100000, .caster_host = "127.0.0.1"};
	mh_poller p;
	mh_poller_init(&p, &cfg, pool);
	char *ligne = nullptr;
	size_t cap = 0;
	int resultat = 0;
	while (getline(&ligne, &cap, stdin) > 0) {
		releve = ligne;
		char err[512] = {0};
		struct timespec a = {0}, b = {0};
		clock_gettime(CLOCK_MONOTONIC, &a);
		int rc = mh_poll_sessions(&p, err, sizeof err);
		clock_gettime(CLOCK_MONOTONIC, &b);
		printf("Tour complet en %.3f s\n", (double)(b.tv_sec - a.tv_sec) +
		       (double)(b.tv_nsec - a.tv_nsec) / 1e9);
		if (rc) {
			fprintf(stderr, "%s\n", err);
			resultat = 1;
		}
	}
	free(ligne);
	mh_poller_free(&p);
	mh_db_pool_close(pool);
	return resultat;
}
