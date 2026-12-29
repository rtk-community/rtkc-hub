/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Journal des erreurs et avertissements du hub en base (reports.rs) : voir journal.h.
 */
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "db.h"
#include "http.h"
#include "journal.h"
#include "json.h"
#include "log.h"
#include "reports.h"
#include "sql_rust.h"
#include "text.h"

#include "mh_common.h"

#define QMAX 1000
/* Au-delà, l'adresse qui accepte sans répondre est abandonnée : l'arrêt du journal n'attend pas plus. */
#define DELAI_CONNEXION_S 5

typedef struct {
	const char *level;
	char *code;
	char *msg;
} item;

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
/* créée par mh_journal_start (horloge qui ne recule pas), utilisée seulement quand `running` */
static pthread_cond_t cv;
static item q[QMAX];
static size_t qh, qn;
static uint64_t perdus;

uint64_t mh_journal_perdus(void)
{
	pthread_mutex_lock(&mu);
	uint64_t n = perdus;
	pthread_mutex_unlock(&mu);
	return n;
}
static bool running, stopping;
static pthread_t th;
static char *url;
/* vrai dans le fil d'écriture : ses propres erreurs ne se rebouclent pas */
static thread_local bool in_writer;

/* Émetteur des rapports (reports::spawn_writer(pool, service)) : « backoffice » par défaut. */
static const char *reporter = "backoffice";

void mh_journal_set_reporter(const char *name)
{
	reporter = name;
}

bool mh_journal_code(const char *file, char *out, size_t n)
{
	const char *b = strrchr(file, '/');
	b = b ? b + 1 : file;
	size_t l = strlen(b);
	if (l > 2 && !strcmp(b + l - 2, ".c"))
		l -= 2;
	/* fichiers C dont le module Rust porte un autre nom */
	static const struct {
		const char *c, *rust;
	} autres[] = {{"main", "backoffice"},
		      {"server", "backoffice"},
		      {"poller_relance", "backoffice"},
		      {"poller_main", "rtkc_hub::poller"},
		      {"resp", "rtkc_hub::error"},
		      {"routes_bases_w", "rtkc_hub::api::bases"},
		      {"fond", "rtkc_hub::api::bases"},
		      {"routes_station_w", "rtkc_hub::api::station"},
		      {"routes_station_advice", "rtkc_hub::api::station"},
		      {"routes_updates_st", "rtkc_hub::api::updates"},
		      {"routes_decipede_fw", "rtkc_hub::api::decipede"},
		      {"fleet_db", "rtkc_hub::fleet"},
		      {"watch_db", "rtkc_hub::watch"},
		      {"rover_fond", "rtkc_hub::api::rover_events"},
		      {"rover_bases", "rtkc_hub::api::rover"},
		      {"notify", "rtkc_hub::alerts"},
		      {"mail", "rtkc_hub::alerts"},
		      {"migrate", "rtkc_hub::db"},
		      {"bootstrap", "rtkc_hub::db"},
		      {"local_ctl", "rtkc_hub::local_control"},
		      {"frontal_fond", "rtkc_hub::frontal"},
		      {"transform_main", "gnss_transform"},
		      {"qc_main", "gnss_qc"},
		      {"archive_log", "rtkc_hub::archive"}};
	int w = -1;
	for (size_t i = 0; i < sizeof autres / sizeof autres[0] && w < 0; i++)
		if (strlen(autres[i].c) == l && !memcmp(b, autres[i].c, l))
			w = snprintf(out, n, "%s", autres[i].rust);
	if (w >= 0)
		;
	else if (l == 4 && !memcmp(b, "main", 4))
		w = snprintf(out, n, "backoffice");
	else if (l > 7 && !memcmp(b, "routes_", 7))
		w = snprintf(out, n, "rtkc_hub::api::%.*s", (int)(l - 7), b + 7);
	else
		w = snprintf(out, n, "rtkc_hub::%.*s", (int)l, b);
	if (w < 0 || (size_t)w >= n)
		return false;
	/* alertes d'exploitation (alerts.rs, watch.rs) : suivies dans la table des alertes ;
	 * relevé des points virtuels (virtuels.c, propre au C, sans module Rust) : son état et sa
	 * raison sont gardés dans `settings` (caster:virtual) et montrés par l'onglet Caster ; il
	 * n'écrit rien dans error_reports, table que le hub Rust remplit seul de ses propres modules
	 * (sinon : rapport « HTTP 401 » que le Rust n'a jamais, trouvé par la recherche). */
	return strncmp(out, "rtkc_hub::alerts", sizeof "rtkc_hub::alerts" - 1) != 0 &&
	       strncmp(out, "rtkc_hub::watch", sizeof "rtkc_hub::watch" - 1) != 0 &&
	       strncmp(out, "rtkc_hub::notify", sizeof "rtkc_hub::notify" - 1) != 0 &&
	       strcmp(out, "rtkc_hub::virtuels") != 0;
}

static void hook(mh_log_level l, const char *file, const char *msg)
{
	if (in_writer || !strncmp(msg, "[alerte", 7))
		return;
	char code[160];
	if (!mh_journal_code(file, code, sizeof code))
		return;
	pthread_mutex_lock(&mu);
	if (running && !stopping && qn == QMAX)
		perdus++;
	else if (running && !stopping) {
		item *it = &q[(qh + qn) % QMAX];
		it->level = l == MH_LOG_ERROR ? "error" : "warning";
		it->code = strdup(code);
		it->msg = strdup(msg);
		if (it->code && it->msg) {
			qn++;
			pthread_cond_signal(&cv);
		} else {
			free(it->code);
			free(it->msg);
		}
	}
	pthread_mutex_unlock(&mu);
}

#if defined(__x86_64__)
#define ARCH "x86_64"
#elif defined(__aarch64__)
#define ARCH "aarch64"
#else
#define ARCH "unknown"
#endif

/* reports::record pour un message du hub (sans tracing : une erreur ne se reboucle pas). Faux si la
 * connexion est perdue : le message est à réécrire sur une connexion neuve. Un message que la base
 * refuse, connexion ouverte, est abandonné (vrai). */
static bool record(mh_db *db, const item *it)
{
	mh_buf m, ctx;
	mh_buf_init(&m, 0);
	mh_buf_init(&ctx, 0);
	/* msg.chars().take(MAX_MESSAGE) puis scrub ; message en UTF-8 valide exigé (String) */
	const char *s = it->msg;
	size_t n = strlen(s);
	if (!mh_utf8_valid(s, n)) {
		mh_buf_free(&m);
		mh_buf_free(&ctx);
		return true;
	}
	size_t cut = 0, chars = 0;
	while (cut < n && chars < MH_REPORT_MAX_MESSAGE) {
		unsigned char c = (unsigned char)s[cut];
		cut += c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
		chars++;
	}
	if (cut > n)
		cut = n;
	mh_report_scrub(s, cut, &m);
	json_t *cj = json_pack("{s:s}", "module", it->code);
	if (!cj || mh_json_dump(cj, &ctx) != 0 || mh_buf_failed(&m) || mh_buf_failed(&ctx)) {
		json_decref(cj);
		mh_buf_free(&m);
		mh_buf_free(&ctx);
		return true;
	}
	json_decref(cj);
	char fp[25];
	mh_report_fingerprint("hub", "rtkc-hub", it->code, m.data ? m.data : "", fp);
	const char *v[11] = {"hub",	   reporter, "rtkc-hub", MH_VERSION, "linux-" ARCH, it->level,
			     it->code, m.data ? m.data : "", ctx.data, fp, nullptr};
	static const unsigned t[11] = {25u, 25u, 25u, 25u, 25u, 25u, 25u, 25u, 3802u, 25u, 2950u};
	PGresult *r = mh_qt(db, SQL_REP_RECORD, 11, v, nullptr, t);
	bool liaison = PQstatus(mh_db_conn(db)) == CONNECTION_OK;
	if (!mh_db_ok(r)) {
		const char *pourquoi = r ? PQresultErrorField(r, PG_DIAG_MESSAGE_PRIMARY) : nullptr;
		fprintf(stderr, "rapports d'erreur : écriture impossible (%s)%s\n", pourquoi ? pourquoi : "base injoignable",
			liaison ? "" : ", nouvel essai sur une connexion neuve");
	}
	bool refaire = !mh_db_ok(r) && !liaison;
	PQclear(r);
	mh_buf_free(&m);
	mh_buf_free(&ctx);
	return !refaire;
}

/* Attend `s` secondes, ou l'arrêt : vrai si l'arrêt est demandé. */
static bool patienter(unsigned s)
{
	struct timespec fin;
	clock_gettime(CLOCK_MONOTONIC, &fin);
	fin.tv_sec += s;
	pthread_mutex_lock(&mu);
	while (!stopping && pthread_cond_timedwait(&cv, &mu, &fin) != ETIMEDOUT)
		;
	bool arret = stopping;
	pthread_mutex_unlock(&mu);
	return arret;
}

/* Écrit un message, en rouvrant la connexion autant qu'il le faut (1 s, puis le double, jusqu'à 30 s) ;
 * les messages suivants attendent dans la file. Faux si l'arrêt est demandé avant. */
static bool ecrire(mh_db **db, const item *it)
{
	for (unsigned attente = 0;; attente = attente ? (attente < 15 ? attente * 2 : 30) : 1) {
		if (attente && patienter(attente))
			return false;
		if (!*db)
			*db = mh_db_connect_single_delai(url, DELAI_CONNEXION_S);
		if (!*db)
			continue;
		if (record(*db, it))
			return true;
		mh_db_close_single(*db);
		*db = nullptr;
	}
}

static void *writer(void *arg)
{
	(void)arg;
	in_writer = true;
	mh_db *db = nullptr;
	for (;;) {
		pthread_mutex_lock(&mu);
		while (!stopping && qn == 0)
			pthread_cond_wait(&cv, &mu);
		if (stopping) {
			pthread_mutex_unlock(&mu);
			break;
		}
		item it = q[qh];
		qh = (qh + 1) % QMAX;
		qn--;
		pthread_mutex_unlock(&mu);
		bool ecrit = ecrire(&db, &it);
		free(it.code);
		free(it.msg);
		if (!ecrit)
			break;
	}
	if (db)
		mh_db_close_single(db);
	return nullptr;
}

int mh_journal_start(const char *database_url)
{
	pthread_mutex_lock(&mu);
	if (running) {
		pthread_mutex_unlock(&mu);
		return 0;
	}
	pthread_condattr_t ca;
	if (pthread_condattr_init(&ca) != 0) {
		pthread_mutex_unlock(&mu);
		return -1;
	}
	bool cree = pthread_condattr_setclock(&ca, CLOCK_MONOTONIC) == 0 && pthread_cond_init(&cv, &ca) == 0;
	pthread_condattr_destroy(&ca);
	url = strdup(database_url);
	stopping = false;
	running = cree && url && pthread_create(&th, nullptr, writer, nullptr) == 0;
	if (cree && !running)
		pthread_cond_destroy(&cv);
	pthread_mutex_unlock(&mu);
	if (!running) {
		free(url);
		url = nullptr;
		return -1;
	}
	mh_log_set_hook(hook);
	return 0;
}

void mh_journal_stop(void)
{
	mh_log_set_hook(nullptr);
	pthread_mutex_lock(&mu);
	if (!running) {
		pthread_mutex_unlock(&mu);
		return;
	}
	stopping = true;
	pthread_cond_broadcast(&cv);
	pthread_mutex_unlock(&mu);
	pthread_join(th, nullptr);
	pthread_mutex_lock(&mu);
	while (qn) {
		free(q[qh].code);
		free(q[qh].msg);
		qh = (qh + 1) % QMAX;
		qn--;
	}
	running = false;
	pthread_cond_destroy(&cv);
	if (url)
		mh_wipe(url, strlen(url));
	free(url);
	url = nullptr;
	pthread_mutex_unlock(&mu);
}
