/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Journal des erreurs en base (src/journal.c) quand PostgreSQL redémarre : la connexion se rouvre,
 * les messages émis pendant la coupure sont écrits au retour, et l'arrêt n'attend pas la base,
 * même si son adresse accepte la connexion sans répondre.
 * Lancé par tools/essai_journal_reprise.sh sur une base jetable de 127.0.0.1 ; ce script donne les
 * commandes d'arrêt et de démarrage (PG_ARRET, PG_DEPART).
 */
#define _GNU_SOURCE 1
#include <arpa/inet.h>
#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "db.h"
#include "journal.h"
#include "log.h"

static int echecs;
static const char *url;

static void verifier(bool ok, const char *quoi)
{
	if (!ok)
		echecs++;
	printf("%s %s\n", ok ? "ok    " : "ÉCHEC ", quoi);
	fflush(stdout);
}

static void lancer(const char *variable)
{
	const char *c = getenv(variable);
	assert(c && system(c) == 0);
}

/* Rapports en base, attendus au plus `delai` secondes. */
static int rapports(int attendu, int delai)
{
	int n = -1;
	for (int i = 0; i <= delai && n != attendu; i++) {
		if (i)
			sleep(1);
		mh_db *d = mh_db_connect_single(url);
		if (!d)
			continue;
		PGresult *r = mh_q(d, "SELECT count(*) FROM error_reports", 0, nullptr, nullptr);
		n = mh_db_ok(r) ? (int)mh_db_i64(r, 0, 0) : -1;
		PQclear(r);
		mh_db_close_single(d);
	}
	return n;
}

static atomic_bool arrete;

static void *arreter(void *arg)
{
	(void)arg;
	mh_journal_stop();
	arrete = true;
	return nullptr;
}

/* PostgreSQL remplacé, sur le même port, par une prise qui accepte les connexions sans rien répondre. */
static void adresse_muette(void)
{
	lancer("PG_DEPART");
	assert(mh_journal_start(url) == 0);
	mh_warn("avant l'adresse muette");
	verifier(rapports(7, 20) == 7, "journal relancé après son arrêt");
	lancer("PG_ARRET");
	const char *hote = strchr(url, '@'), *port = hote ? strchr(hote, ':') : nullptr;
	assert(port);
	struct sockaddr_in sa = {.sin_family = AF_INET,
				 .sin_port = htons((uint16_t)strtoul(port + 1, nullptr, 10)),
				 .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
	int un = 1, fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
	assert(fd >= 0 && setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &un, sizeof un) == 0 &&
	       bind(fd, (struct sockaddr *)&sa, sizeof sa) == 0 && listen(fd, 16) == 0);
	mh_warn("jamais écrit : adresse muette");
	int c = accept4(fd, nullptr, nullptr, SOCK_CLOEXEC);
	assert(c >= 0); /* le journal attend maintenant une réponse */
	pthread_t f;
	assert(pthread_create(&f, nullptr, arreter, nullptr) == 0);
	for (int i = 0; i < 100 && !arrete; i++)
		usleep(100000);
	verifier(arrete, "adresse qui accepte sans répondre : l'arrêt du journal n'est pas bloqué (10 s au plus)");
	close(c);
	close(fd); /* débloque l'arrêt s'il attendait encore */
	pthread_join(f, nullptr);
}

int main(void)
{
	url = getenv("MH_PUB_DB_URL");
	assert(url);
	mh_db *d = mh_db_connect_single(url);
	assert(d);
	PGresult *r = mh_q(d,
			   "CREATE TABLE error_reports (id bigserial PRIMARY KEY, origin text, reporter text, software text,"
			   " version text, platform text, level text, code text, message text, context jsonb,"
			   " fingerprint text, hour timestamptz, count int NOT NULL DEFAULT 1,"
			   " first_at timestamptz DEFAULT now(), last_at timestamptz DEFAULT now(), last_report_id uuid,"
			   " UNIQUE (origin, reporter, fingerprint, hour))",
			   0, nullptr, nullptr);
	assert(mh_db_ok(r));
	PQclear(r);
	mh_db_close_single(d);

	assert(mh_journal_start(url) == 0);
	mh_warn("avant la coupure");
	verifier(rapports(1, 10) == 1, "premier avertissement écrit");

	lancer("PG_ARRET");
	mh_warn("pendant la coupure : premier");
	mh_warn("pendant la coupure : deuxième");
	mh_error("pendant la coupure : troisième");
	sleep(2);
	lancer("PG_DEPART");
	verifier(rapports(4, 40) == 4, "les trois messages de la coupure sont écrits au retour de la base");
	mh_warn("après la coupure");
	verifier(rapports(5, 10) == 5, "les suivants aussi");

	lancer("PG_ARRET");
	lancer("PG_DEPART");
	mh_warn("après un redémarrage sans message perdu");
	verifier(rapports(6, 20) == 6, "deuxième redémarrage : la connexion se rouvre encore");

	lancer("PG_ARRET");
	mh_warn("jamais écrit : arrêt demandé base éteinte");
	sleep(4);
	struct timespec a, b;
	clock_gettime(CLOCK_MONOTONIC, &a);
	mh_journal_stop();
	clock_gettime(CLOCK_MONOTONIC, &b);
	verifier(b.tv_sec - a.tv_sec < 5, "base éteinte : l'arrêt du journal n'attend pas son retour");
	adresse_muette();
	printf("test_journal_reprise : %d échec(s)\n", echecs);
	return echecs ? 1 : 0;
}
