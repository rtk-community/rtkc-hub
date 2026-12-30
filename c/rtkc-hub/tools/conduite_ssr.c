/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Conduit le vrai service SSR du hub (src/ssr_service.c) à une heure fixée, pour tools/essai_ssr_combine.py. Outil
 * d'essai, jamais livré. Réglages lus dans l'environnement, comme mh-ssr. Une commande par ligne sur l'entrée :
 *
 *   heure MS          heure du service, en millisecondes depuis 1970 → « ok »
 *   attendre ID N     la source ID a lu N octets en tout (10 s au plus) → « ok », ou « delai »
 *   pas               un tour de la boucle de mh-ssr → « ok OCTETS IOD ID,ID… » (octets publiés en tout, IOD SSR
 *                     annoncé, sources combinées ; « - » : aucune)
 */
#include <inttypes.h>
#include <locale.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "db.h"
#include "log.h"
#include "ssr_db.h"
#include "ssr_service.h"

#include "mh_common.h"

static bool a_lu(mh_ssr_loop *lp, int64_t id, uint64_t n)
{
	for (mh_ssr_task *t = lp->tasks; t; t = t->next) {
		mh_ssr_stats s;
		if (t->src.id != id || mh_ssr_task_stats(t, &s) != 0)
			continue;
		bool ok = s.bytes >= n;
		mh_ssr_stats_free(&s);
		return ok;
	}
	return false;
}

int main(void)
{
	if (!setlocale(LC_CTYPE, "C.UTF-8"))
		return 2;
	signal(SIGPIPE, SIG_IGN);
	mh_log_init();
	char err[1024] = "";
	mh_config cfg;
	if (mh_config_from_env(&cfg, err, sizeof err) != 0) {
		fprintf(stderr, "conduite-ssr : %s\n", err);
		return 2;
	}
	mh_db_pool *pool = mh_db_pool_open(cfg.database_url, 5);
	if (!pool) {
		mh_config_free(&cfg);
		return 2;
	}
	mh_ssr_ctx ctx = {.pool = pool, .cfg = &cfg, .agent = "NTRIP essai"};
	mh_ssr_loop lp;
	mh_ssr_loop_init(&lp);
	char l[128];
	while (fgets(l, sizeof l, stdin)) {
		int64_t ms, id;
		uint64_t n;
		if (sscanf(l, "heure %" SCNd64, &ms) == 1) {
			mh_ssr_clock_fix(ms);
			puts("ok");
		} else if (sscanf(l, "attendre %" SCNd64 " %" SCNu64, &id, &n) == 2) {
			bool ok = false;
			for (int i = 0; i < 2000 && !(ok = a_lu(&lp, id, n)); i++)
				nanosleep(&(struct timespec){0, 5000000}, nullptr);
			puts(ok ? "ok" : "delai");
		} else if (!strcmp(l, "pas\n")) {
			mh_ssr_loop_step(&ctx, &lp, mh_ssr_now_ms());
			printf("ok %" PRIu64 " %u ", lp.has_pub ? lp.pub.sent_bytes : 0, (unsigned)lp.iod.iod);
			for (size_t i = 0; i < lp.last_active.n; i++)
				printf("%s%" PRId64, i ? "," : "", lp.last_active.ids[i]);
			puts(lp.last_active.n ? "" : "-");
		} else {
			puts("commande inconnue");
		}
		fflush(stdout);
	}
	mh_ssr_loop_free(&lp);
	mh_ssr_daily_reset();
	mh_db_pool_close(pool);
	mh_config_free(&cfg);
	return 0;
}
