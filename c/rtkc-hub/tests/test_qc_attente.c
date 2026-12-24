/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Boucle run et analyseur réels. Horloges, entrées RTCM et effets SQL fabriqués.
 * La première écriture seule attend. Le lecteur reçoit ensuite en bloc les
 * trames en attente. Aucun réseau, aucun sommeil et aucun accès à une base.
 */
#include <assert.h>
#include <time.h>
#include "collecte.h"
#include "comptes.h"
#include "db.h"
#include "ntrip.h"
#include "poller.h"
#include "qc.h"
#include "sql_rust.h"
#include "gnss_codec/gc_frame.h"

static struct {
	int64_t now, delay;
	int64_t captured[5], committed[5];
	unsigned frames[5], closed, written, delivered, warnings;
	bool cancel, cut;
	_Atomic bool *stop;
} sim;

static int simulated_clock(clockid_t id, struct timespec *v)
{
	(void)id;
	v->tv_sec = (time_t)(sim.now / 1000);
	v->tv_nsec = (long)(sim.now % 1000) * 1000000L;
	return 0;
}

static int simulated_read(mh_ntrip *client, uint8_t *buf, size_t cap, int64_t deadline, size_t *n,
			  char *err, size_t el)
{
	(void)client;
	(void)err;
	(void)el;
	if (sim.written == 5 || (sim.cut && sim.written))
		return 0;
	int64_t due = ((int64_t)sim.delivered + 1) * 1000;
	if (due > sim.now && deadline <= sim.now)
		return 2;
	if (due > sim.now)
		sim.now = due;
	*n = 0;
	while (due <= sim.now) {
		size_t len = 0;
		const uint8_t msg[] = {0x3f, 0xe0, 0};
		assert(gc_encode_frame(msg, sizeof msg, buf + *n, cap - *n, &len) == GC_OK);
		*n += len;
		sim.delivered++;
		due += 1000;
	}
	return 1;
}

static int capture(mh_qc_analyzer *a, uint32_t seconds, int64_t at, mh_qc_window *w)
{
	assert(sim.closed < 5 && at == sim.now);
	sim.captured[sim.closed++] = at;
	return mh_qc_close_window(a, seconds, at, w);
}

static PGresult *simulated_sql(mh_db *db, const char *sql, int count, const char *const *v,
			       const int *lens, const unsigned *types)
{
	(void)db;
	(void)lens;
	(void)types;
	if (!strcmp(sql, SQL_QC_STREAM_QC)) {
		unsigned i = sim.written;
		assert(i < 5 && count == 22 && !strcmp(v[1], "10"));
		assert(sim.closed == i + 1 && sim.captured[i] == sim.now);
		sim.frames[i] = (unsigned)strtoul(v[3], nullptr, 10);
		if (!i) {
			sim.now += sim.delay / 2;
			if (sim.cancel)
				*sim.stop = true;
			sim.now += sim.delay - sim.delay / 2;
		}
		sim.committed[i] = sim.now;
		sim.written++;
	}
	return PQmakeEmptyPGresult(nullptr, PGRES_COMMAND_OK);
}

static bool simulated_alert(mh_db *db, const char *key, const char *level, const char *source,
			    const char *mp, const char *message, const char *data)
{
	(void)db;
	(void)level;
	(void)source;
	(void)mp;
	(void)message;
	(void)data;
	/* Trame minimale sans MSM : même score faible que le témoin sans attente. */
	assert(!strcmp(key, "qc:score:QC"));
	sim.warnings++;
	return true;
}

/* Interception limitée à cette unité de test. L'opaque n'est jamais déréférencé. */
#define main qc_program
#define clock_gettime simulated_clock
#define mh_ntrip_read simulated_read
#define mh_qc_close_window capture
#define mh_db_exec_ simulated_sql
#define mh_db_acquire(...) ((mh_db *)(void *)&sim)
#define mh_db_release(p, d) ((void)(d))
#define mh_alert_raise_data simulated_alert
#define mh_alert_resolve(d, k) ((void)(d), (void)(k), true)
#define mh_notify_event(d, e) ((void)(d), json_decref(e))
#define mh_collecte_rtcm_relever(...) 0
#define mh_record_position(...) 0
#include "../src/qc_main.c"
#undef main
#undef clock_gettime

static void scenario(int64_t delay, bool cancel, bool cut)
{
	static mh_qc_analyzer a;
	static mh_sky sky;
	target t = {.mp = "QC"};
	memset(&sim, 0, sizeof sim);
	sim.delay = delay;
	sim.cancel = cancel;
	sim.cut = cut;
	sim.stop = &t.cancel;
	cfg.silent_after_s = 60;
	cfg.latency_warn_ms = 1000;
	cfg.position_warn_m = 1;
	mh_qc_init(&a, t.mp, nullptr);
	assert(!mh_sky_init(&sky, nullptr));
	mh_iono_flux *io = nullptr;
	double mask = 0;
	char err[128] = "";
	run(&t, &a, &sky, nullptr, nullptr, &io, &mask, err, sizeof err);
	assert(!io && !strcmp(err, cancel ? "annulé" : "fin de flux"));
	assert(sim.written == (cancel || cut ? 1u : 5u));
	unsigned delayed = 0, empty = 0, total = 0;
	mh_poller poll = {0};
	for (unsigned i = 0; i < sim.written; i++) {
		int64_t due = 10000 * ((int64_t)i + 1);
		int64_t expected = i && due < 10000 + delay ? 10000 + delay : due;
		assert(sim.captured[i] == expected);
		assert(sim.committed[i] == expected + (i ? 0 : delay));
		if (i)
			assert(sim.captured[i] >= sim.committed[i - 1]);
		delayed += sim.committed[i] > due;
		empty += sim.frames[i] == 0;
		total += sim.frames[i];
		assert(!mh_qc_stalled(&poll, 1, 1, true, (double)(sim.committed[i] - sim.captured[i]) / 1000.0,
				      sim.committed[i]));
	}
	assert(sim.closed == sim.written && sim.warnings == sim.written - empty);
	assert(total == sim.delivered && total == (cancel || cut ? 10u : 50u));
	assert(delayed == (delay == 0 ? 0u : delay == 30000 && !cancel && !cut ? 3u : 1u));
	assert(empty == (delay == 30000 && !cancel && !cut ? 2u : 0u));
	assert(mh_qc_stalled(&poll, 1, 1, true, 301, sim.now + 301000));
	printf("Attente %lld ms, arrêt %d, fin anticipée %d : %u écrites, %u tardives, "
	       "%u vides, %u fenêtres perdues, %u trames, %u perdues, %u alertes de score\n",
	       (long long)delay, cancel, cut, sim.written, delayed, empty, sim.closed - sim.written,
	       total, sim.delivered - total, sim.warnings);
	mh_sky_free(&sky);
	mh_qc_free(&a);
	for (size_t i = 0; i < SNAP_BUCKETS; i++) {
		snap_free(snaps[i]);
		snaps[i] = nullptr;
	}
}

int main(void)
{
	scenario(0, false, false);
	scenario(2000, false, false);
	scenario(10000, false, false);
	scenario(30000, false, false);
	scenario(30000, true, false);
	scenario(2000, false, true);
	return 0;
}
