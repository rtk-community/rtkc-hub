/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Surveillance du frontal public, partie qui écrit (crates/hub/src/frontal.rs : check_once,
 * spawn) : un passage lève ou résout les alertes, le fil de fond fait les passages. La lecture
 * du certificat est dans frontal.c. Voir frontal.h.
 */
#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <jansson.h>

#include "comptes.h"
#include "db.h"
#include "frontal.h"
#include "log.h"

#define DOWN_ALERT "frontal:down"

static int64_t mono_ms(void)
{
	struct timespec t;
	if (clock_gettime(CLOCK_MONOTONIC, &t) != 0)
		return 0;
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* ------------------------------------------------------------------ passage */

static mh_db *acquire(struct mh_db_pool *pool)
{
	return mh_db_acquire(pool, 30000);
}

static void raise_alert(struct mh_db_pool *pool, const char *key, const char *level, const char *message,
			const char *data)
{
	mh_db *db = acquire(pool);
	if (!db) {
		mh_error("enregistrement d'alerte impossible : base injoignable");
		return;
	}
	(void)mh_alert_raise_data(db, key, level, "frontal", nullptr, message, data);
	mh_db_release(pool, db);
}

static void resolve_alert(struct mh_db_pool *pool, const char *key)
{
	mh_db *db = acquire(pool);
	if (!db)
		return;
	(void)mh_alert_resolve(db, key);
	mh_db_release(pool, db);
}

bool mh_frontal_check_once(struct mh_db_pool *pool, const char *addr, char *const *names, size_t n, bool late,
			   const atomic_bool *stop)
{
	int64_t now = (int64_t)time(nullptr);
	bool reached = false;
	for (size_t i = 0; i < n; i++) {
		const char *name = names[i];
		mh_frontal_cert c;
		mh_buf err;
		mh_buf_init(&err, 8192);
		int r = mh_frontal_peer_cert(addr, name, stop, &c, &err);
		if (r == -2) {
			mh_buf_free(&err);
			return true;
		}
		mh_buf key;
		mh_buf_init(&key, 0);
		mh_buf_putf(&key, "frontal:cert:%s", name);
		if (r == 0) {
			reached = true;
			mh_buf msg;
			mh_buf_init(&msg, 0);
			const char *level = mh_frontal_verdict(&c, now, late, &msg);
			if (level) {
				mh_buf full;
				mh_buf_init(&full, 0);
				mh_buf_putf(&full, "%s : %s", name, msg.data ? msg.data : "");
				json_t *d = json_pack("{s:s, s:I, s:s#}", "name", name, "not_after_unix",
						      (json_int_t)c.not_after_unix, "issuer", c.issuer, c.issuer_len);
				char *ds = d ? json_dumps(d, JSON_COMPACT) : nullptr;
				json_decref(d);
				if (!ds || mh_buf_failed(&key) || mh_buf_failed(&full) || mh_buf_failed(&msg))
					mh_error("frontal public : mémoire épuisée");
				else
					raise_alert(pool, key.data, level, full.data, ds);
				free(ds);
				mh_buf_free(&full);
			} else if (!mh_buf_failed(&key)) {
				resolve_alert(pool, key.data);
			}
			mh_buf_free(&msg);
			mh_frontal_cert_free(&c);
		} else {
			mh_warn("frontal public (%s, %s) : %s", addr, name,
				mh_buf_failed(&err) || !err.data ? "erreur" : err.data);
		}
		mh_buf_free(&key);
		mh_buf_free(&err);
	}
	if (reached) {
		resolve_alert(pool, DOWN_ALERT);
	} else {
		mh_buf m;
		mh_buf_init(&m, 0);
		mh_buf_putf(&m, "frontal public injoignable (%s) : NTRIP en TLS et API des rovers hors service", addr);
		if (!mh_buf_failed(&m))
			raise_alert(pool, DOWN_ALERT, "warning", m.data, nullptr);
		mh_buf_free(&m);
	}
	return false;
}

/* ------------------------------------------------------------------ fil de fond */

static struct {
	pthread_t th;
	bool running;
	atomic_bool stop;
	pthread_mutex_t mu;
	pthread_cond_t cv;
	struct mh_db_pool *pool;
	char *addr;
	char *names[2];
	size_t n;
	int64_t started_ms;
} fr = {.mu = PTHREAD_MUTEX_INITIALIZER};

/* Attend `s` secondes (vrai) ou l'arrêt (faux). Horloge monotone. */
static bool sleep_s(int64_t s)
{
	int64_t end = mono_ms() + s * 1000;
	bool ok = true;
	if (pthread_mutex_lock(&fr.mu) != 0)
		return false;
	while (!atomic_load(&fr.stop)) {
		int64_t left = end - mono_ms();
		if (left <= 0)
			break;
		struct timespec ts;
		if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
			ok = false;
			break;
		}
		int64_t step = left > 1000 ? 1000 : left;
		ts.tv_sec += (time_t)(step / 1000);
		ts.tv_nsec += (long)(step % 1000) * 1000000L;
		if (ts.tv_nsec >= 1000000000L) {
			ts.tv_sec++;
			ts.tv_nsec -= 1000000000L;
		}
		int r = pthread_cond_timedwait(&fr.cv, &fr.mu, &ts);
		if (r != 0 && r != ETIMEDOUT && r != EINTR) {
			ok = false;
			break;
		}
	}
	if (atomic_load(&fr.stop))
		ok = false;
	if (pthread_mutex_unlock(&fr.mu) != 0)
		ok = false;
	return ok;
}

static void *run(void *arg)
{
	(void)arg;
	if (!sleep_s(300))
		return nullptr;
	for (;;) {
		bool late = (mono_ms() - fr.started_ms) / 1000 >= MH_FRONTAL_GRACE_S;
		if (mh_frontal_check_once(fr.pool, fr.addr, fr.names, fr.n, late, &fr.stop))
			return nullptr;
		if (!sleep_s(late ? 6 * 3600 : 900))
			return nullptr;
	}
}

int mh_frontal_start(struct mh_db_pool *pool)
{
	if (fr.running)
		return 0;
	if (!mh_frontal_targets(&fr.addr, fr.names, &fr.n))
		return 0;
	mh_info("frontal public surveillé : %s (%s%s%s)", fr.addr, fr.names[0], fr.n > 1 ? ", " : "",
		fr.n > 1 ? fr.names[1] : "");
	fr.pool = pool;
	fr.started_ms = mono_ms();
	atomic_store(&fr.stop, false);
	pthread_condattr_t ca;
	if (pthread_condattr_init(&ca) != 0)
		goto fail;
	int r = pthread_condattr_setclock(&ca, CLOCK_MONOTONIC);
	if (r == 0)
		r = pthread_cond_init(&fr.cv, &ca);
	if (pthread_condattr_destroy(&ca) != 0 && r == 0) {
		(void)pthread_cond_destroy(&fr.cv);
		r = -1;
	}
	if (r != 0)
		goto fail;
	if (pthread_create(&fr.th, nullptr, run, nullptr) != 0) {
		(void)pthread_cond_destroy(&fr.cv);
		goto fail;
	}
	fr.running = true;
	return 0;
fail:
	mh_error("surveillance du frontal public non lancée");
	free(fr.addr);
	for (size_t i = 0; i < fr.n; i++)
		free(fr.names[i]);
	fr.addr = nullptr;
	fr.n = 0;
	return -1;
}

void mh_frontal_stop(void)
{
	if (!fr.running)
		return;
	atomic_store(&fr.stop, true);
	if (pthread_mutex_lock(&fr.mu) == 0) {
		(void)pthread_cond_broadcast(&fr.cv);
		(void)pthread_mutex_unlock(&fr.mu);
	}
	if (pthread_join(fr.th, nullptr) != 0)
		mh_error("surveillance du frontal public : arrêt du fil impossible");
	(void)pthread_cond_destroy(&fr.cv);
	fr.running = false;
	free(fr.addr);
	for (size_t i = 0; i < fr.n; i++)
		free(fr.names[i]);
	fr.addr = nullptr;
	fr.n = 0;
}
