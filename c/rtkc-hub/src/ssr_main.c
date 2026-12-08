/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * mh-ssr : service de combinaison SSR du hub C, équivalent de crates/hub/src/bin/gnss_ssr.rs.
 *
 * Même déroulement que le Rust :
 *   - baux de stockage, configuration, base (5 connexions), journal en base (émetteur
 *     « gnss-ssr »), attente de la table ssr_state ;
 *   - fil de la configuration de Ginan (ginan_task) ;
 *   - chaque seconde (tokio::time::interval) : toutes les 10 s,
 *     configuration et sources (combinaison désactivée : sources arrêtées, état « disabled »,
 *     états des sources effacés ; publication recréée si son point de montage ou son mot de
 *     passe change ; source modifiée, arrêtée ou finie relancée ; états des sources retirées
 *     effacés) ; toutes les 10 s, statistiques des sources ; à la cadence configurée, un cycle de
 *     combinaison et de publication.
 *
 * Lecture des sources, combinaison et publication : ssr_service.c ; base : ssr_db.c.
 */
#include <locale.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "config.h"
#include "db.h"
#include "journal.h"
#include "log.h"
#include "ssr_service.h"
#include "storage_lease.h"

#include "mh_common.h"

static _Atomic bool stop_all;

static void on_signal(int s)
{
	(void)s;
	stop_all = true;
}

static int64_t mono_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* Attente interrompue par l'arrêt ; faux si arrêté. */
static bool pause_ms(int64_t ms)
{
	int64_t end = mono_ms() + ms;
	while (!stop_all) {
		int64_t left = end - mono_ms();
		if (left <= 0)
			return true;
		if (left > 200)
			left = 200;
		struct timespec ts = {(time_t)(left / 1000), (long)(left % 1000) * 1000000};
		nanosleep(&ts, nullptr);
	}
	return false;
}

int main(void)
{
	if (!setlocale(LC_CTYPE, "C.UTF-8"))
		setlocale(LC_CTYPE, "");
	signal(SIGPIPE, SIG_IGN);
	signal(SIGTERM, on_signal);
	signal(SIGINT, on_signal);
	char err[1024] = "";
	mh_leases leases;
	if (mh_leases_from_env(&leases, err, sizeof err) < 0) {
		fprintf(stderr, "Error: %s\n", err);
		return 1;
	}
	mh_log_init();
	mh_config cfg;
	if (mh_config_from_env(&cfg, err, sizeof err) != 0) {
		fprintf(stderr, "Error: %s\n", err);
		mh_leases_release(&leases);
		return 1;
	}
	char agent[96];
	snprintf(agent, sizeof agent, "NTRIP RtkcHub-internal/%s", MH_VERSION);
	mh_db_pool *pool = mh_db_pool_open(cfg.database_url, 5);
	if (!pool) {
		fprintf(stderr, "Error: base de données injoignable après 30 tentatives\n");
		mh_config_free(&cfg);
		mh_leases_release(&leases);
		return 1;
	}
	mh_journal_set_reporter("gnss-ssr");
	if (mh_journal_start(cfg.database_url) != 0)
		mh_warn("journal des avertissements en base non lancé");
	mh_ssr_ctx ctx = {.pool = pool, .cfg = &cfg, .agent = agent, .stop = &stop_all};
	for (;;) {
		mh_db *db = mh_db_acquire(pool, 30000);
		bool ok = false;
		if (db) {
			PGresult *r = mh_q(db, "SELECT 1 FROM ssr_state LIMIT 1", 0, nullptr, nullptr);
			ok = mh_db_ok(r);
			PQclear(r);
			mh_db_release(pool, db);
		}
		if (ok)
			break;
		mh_info("en attente du schéma (back-office)…");
		if (!pause_ms(5000))
			break;
	}
	pthread_t th_ginan;
	bool has_ginan = !stop_all && pthread_create(&th_ginan, nullptr, mh_ssr_ginan_main, &ctx) == 0;
	mh_ssr_loop lp = {0};
	mh_ssr_loop_init(&lp);
	/* tokio::time::interval(1 s) : premier tick immédiat, rattrapage en rafale */
	int64_t next_tick = mono_ms();
	while (!stop_all) {
		int64_t m = mono_ms();
		if (m < next_tick) {
			if (!pause_ms(next_tick - m))
				break;
			continue;
		}
		next_tick += 1000;
		mh_ssr_loop_step(&ctx, &lp, mh_ssr_now_ms());
	}
	mh_ssr_loop_free(&lp);
	mh_ssr_daily_reset();
	if (has_ginan)
		pthread_join(th_ginan, nullptr);
	mh_journal_stop();
	mh_db_pool_close(pool);
	mh_config_free(&cfg);
	mh_leases_release(&leases);
	return 0;
}
