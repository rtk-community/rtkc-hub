/* SPDX-License-Identifier: AGPL-3.0-or-later
 * run, store, analyseur et lecture NTRIP réels. Le serveur local émet un
 * en-tête MSM7 par seconde virtuelle. Seuls le temps et SQL sont simulés. */
#include <assert.h>
#include <time.h>
#include <unistd.h>
#include <netinet/tcp.h>
#include "collecte.h"
#include "comptes.h"
#include "db.h"
#include "ntrip.h"
#include "qc.h"
#include "sky.h"
#include "poller.h"
#include "sql_rust.h"
#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_bits.h"
#include "gnss_codec/gc_time.h"

#define ORIGINE 1793437200000LL
enum mode { NORMAL, ARRET, FIN, POOL, ERREUR, MULTIPLE };
static struct {
	int64_t now, delay;
	int fd;
	size_t pending;
	enum mode mode;
	unsigned sent, closed, written, sky, expected;
	int64_t capture[12], commit[12];
	unsigned frames[12], score[12], lat_alert[12], score_alert[12];
	double lat[12];
	_Atomic bool *stop;
} sim;

static int simulated_clock(clockid_t id, struct timespec *v)
{
	int64_t t = sim.now + (id == CLOCK_REALTIME ? ORIGINE : 0);
	v->tv_sec = (time_t)(t / 1000);
	v->tv_nsec = (long)(t % 1000) * 1000000L;
	return 0;
}

#define clock_gettime simulated_clock
#define mono_ms ntrip_mono_ms
#include "../src/ntrip.c"
#undef mono_ms

/* La paire TCP représente un flux après ses en-têtes HTTP. */
static mh_ntrip *client_local(void)
{
	int srv = socket(AF_INET, SOCK_STREAM, 0), fd = socket(AF_INET, SOCK_STREAM, 0);
	struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
	socklen_t len = sizeof a;
	assert(srv >= 0 && fd >= 0 && !bind(srv, (struct sockaddr *)&a, len) && !listen(srv, 1));
	assert(!getsockname(srv, (struct sockaddr *)&a, &len) && !connect(fd, (struct sockaddr *)&a, len));
	sim.fd = accept(srv, nullptr, nullptr);
	int un = 1;
	assert(sim.fd >= 0 && !setsockopt(sim.fd, IPPROTO_TCP, TCP_NODELAY, &un, sizeof un));
	close(srv);
	assert(!evutil_make_socket_nonblocking(fd));
	mh_ntrip *c = calloc(1, sizeof *c);
	assert(c);
	c->base = event_base_new();
	assert(c->base);
	c->timer = evtimer_new(c->base, on_timer, c);
	c->bev = bufferevent_socket_new(c->base, fd, BEV_OPT_CLOSE_ON_FREE);
	assert(c->timer && c->bev);
	bufferevent_setcb(c->bev, on_read, nullptr, on_event, c);
	assert(!bufferevent_enable(c->bev, EV_READ));
	return c;
}

static void emettre(int64_t jusqua)
{
	uint8_t bloc[8192];
	size_t n = 0;
	while (((int64_t)sim.sent + 1) * 1000 <= jusqua) {
		uint8_t b[64] = {0};
		gc_bitwriter w;
		gc_bw_init(&w, b, sizeof b);
		gc_bw_u(&w, 1077, 12);
		gc_bw_u(&w, 1, 12);
		gc_bw_u(&w, (uint32_t)gc_gps_tow_ms(ORIGINE + 1000LL * ++sim.sent), 30);
		gc_bw_u(&w, 0, 19);
		gc_bw_u(&w, 1ULL << 63, 64);
		gc_bw_u(&w, 1ULL << 30, 32);
		gc_bw_u(&w, 1, 1);
		size_t len;
		assert(!w.overflow && gc_encode_frame(b, gc_bw_len_bytes(&w), bloc + n, sizeof bloc - n, &len) == GC_OK);
		n += len;
	}
	sim.pending += n;
	if (n)
		assert(send(sim.fd, bloc, n, 0) == (ssize_t)n);
}

static int lire(mh_ntrip *c, uint8_t *buf, size_t cap, int64_t deadline, size_t *n, char *err, size_t el)
{
	if (sim.closed == sim.expected) {
		assert(!shutdown(sim.fd, SHUT_WR));
		return mh_ntrip_read(c, buf, cap, deadline, n, err, el);
	}
	int64_t prochain = ((int64_t)sim.sent + 1) * 1000;
	bool retard = sim.now >= deadline;
	bool en_attente = sim.pending || sim.now >= prochain;
	emettre(en_attente || retard ? sim.now : prochain);
	int r = mh_ntrip_read(c, buf, cap, deadline, n, err, el);
	if (retard)
		assert(r == 2);
	if (r == 1) {
		assert(*n <= sim.pending);
		sim.pending -= *n;
	}
	if (r == 1 && !en_attente)
		sim.now = prochain;
	return r;
}

static int capture(mh_qc_analyzer *a, uint32_t seconds, int64_t at, mh_qc_window *w)
{
	assert(sim.closed < 12 && at == ORIGINE + sim.now);
	sim.capture[sim.closed++] = sim.now;
	return mh_qc_close_window(a, seconds, at, w);
}

static int ciel(mh_sky *a, int64_t at, mh_sky_window *w)
{
	assert(at >= 60000);
	sim.sky++;
	return mh_sky_close_window(a, at, w);
}

static mh_db *prendre(void)
{
	if (sim.mode == POOL && sim.closed == 1 && !sim.written) {
		sim.now += 30000;
		return nullptr;
	}
	return (mh_db *)(void *)&sim;
}

static PGresult *simulated_sql(mh_db *db, const char *sql, int count, const char *const *v,
			       const int *lens, const unsigned *types)
{
	(void)db;
	(void)lens;
	(void)types;
	if (!strcmp(sql, SQL_QC_STREAM_QC)) {
		unsigned i = sim.written;
		assert(i < 12 && count == 22 && !strcmp(v[1], "10") && !strcmp(v[0], "QC"));
		assert(sim.closed == i + 1 && sim.capture[i] == sim.now);
		if (sim.mode == ERREUR)
			return PQmakeEmptyPGresult(nullptr, PGRES_FATAL_ERROR);
		sim.frames[i] = (unsigned)strtoul(v[3], nullptr, 10);
		sim.lat[i] = v[6] ? strtod(v[6], nullptr) : -1;
		sim.score[i] = (unsigned)strtoul(v[19], nullptr, 10);
		if (!i) {
			sim.now += sim.delay / 2;
			if (sim.mode == ARRET)
				*sim.stop = true;
			sim.now += sim.delay - sim.delay / 2;
		}
		sim.commit[i] = sim.now;
		sim.written++;
	} else if (!strcmp(sql, SQL_QC_BASE_HEALTH) && sim.mode == MULTIPLE && sim.written == 1)
		sim.now += sim.delay;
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
	assert(sim.written);
	if (!strcmp(key, "qc:latency:QC"))
		sim.lat_alert[sim.written - 1]++;
	else {
		assert(!strcmp(key, "qc:score:QC"));
		sim.score_alert[sim.written - 1]++;
	}
	return true;
}

#define main qc_program
#define mh_ntrip_read lire
#define mh_qc_close_window capture
#define mh_sky_close_window ciel
#define mh_db_exec_ simulated_sql
#define mh_db_acquire(...) prendre()
#define mh_db_release(p, d) ((void)(d))
#define mh_alert_raise_data simulated_alert
#define mh_alert_resolve(d, k) ((void)(d), (void)(k), true)
#define mh_notify_event(d, e) ((void)(d), json_decref(e))
#define mh_collecte_rtcm_relever(...) 0
#define mh_record_position(...) 0
#include "../src/qc_main.c"
#undef main
#undef clock_gettime

static void scenario(int64_t delay, enum mode mode)
{
	static mh_qc_analyzer a;
	static mh_sky sky;
	target t = {.mp = "QC"};
	memset(&sim, 0, sizeof sim);
	sim.delay = delay;
	sim.mode = mode;
	sim.stop = &t.cancel;
	sim.expected = mode == ARRET || mode == FIN ? 1u : delay >= 60000 ? 10u : 5u;
	cfg.silent_after_s = 60;
	cfg.latency_warn_ms = 1000;
	cfg.position_warn_m = 1;
	mh_qc_init(&a, t.mp, nullptr);
	assert(!mh_sky_init(&sky, nullptr));
	mh_iono_flux *io = nullptr;
	double mask = 0;
	char err[128] = "";
	mh_ntrip *c = client_local();
	run(&t, &a, &sky, c, nullptr, &io, &mask, err, sizeof err);
	mh_ntrip_close(c);
	close(sim.fd);
	assert(!io);
	unsigned empty = 0, delayed = 0, total = 0, alertes = 0;
	if (mode == POOL || mode == ERREUR) {
		assert(!sim.written && sim.closed == 1 && sim.expected == 5);
		assert(strstr(err, mode == POOL ? "pool timed out" : "error returned"));
	} else {
		bool coupe = delay == 80000;
		assert(!strcmp(err, mode == ARRET ? "annulé" : coupe ? "aucune donnée depuis 70 s" : "fin de flux"));
		assert(sim.written == (coupe ? 8u : sim.expected) && sim.closed == sim.written);
	}
	assert(sim.sky == (delay >= 60000 ? 1u : 0u));
	int64_t attente = mode == MULTIPLE ? delay * 2 : delay;
	unsigned retard = (unsigned)(attente / 10000);
	for (unsigned i = 0; i < sim.written; i++) {
		int64_t due = 10000 * ((int64_t)i + 1);
		int64_t attendu = i && due < 10000 + attente ? 10000 + attente : due;
		assert(sim.capture[i] == attendu && sim.commit[i] == attendu + (i ? 0 : delay));
		if (i)
			assert(sim.capture[i] >= sim.commit[i - 1]);
		unsigned frames = i && i <= retard ? 0u : (i == retard + 1 ? 10 * (retard + 1) : 10u);
		assert(sim.frames[i] == frames);
		unsigned secondes = (unsigned)(attente / 1000);
		double lat = !frames ? -1.0 : i == retard + 1 && secondes
						 ? 500.0 * secondes * (secondes - 1) / frames : 0.0;
		assert(sim.lat[i] == lat);
		unsigned score = !frames ? 9u : lat < 1000 ? 55u : lat < 2000 ? 50u : lat < 5000 ? 45u : 40u;
		assert(sim.score[i] == score);
		assert(sim.lat_alert[i] == (lat > 1000) && sim.score_alert[i] == (frames && score < 50));
		delayed += sim.commit[i] > due;
		empty += frames == 0;
		total += frames;
		alertes += sim.lat_alert[i];
	}
	assert(sim.written <= sim.expected && total <= sim.sent);
	assert(empty == (delay == 80000 ? 7u : mode == ARRET || mode == FIN ? 0u : retard));
	assert(total == (sim.written - empty) * 10 + (sim.written > retard + 1 ? retard * 10 : 0));
	printf("Attente %lld ms, cas %d : %u écrites, %u tardives, %u vides, %u perdues, %u trames, %u alertes de latence\n",
	       (long long)delay, (int)mode, sim.written, delayed, empty, sim.expected - sim.written, total, alertes);
	mh_sky_free(&sky);
	mh_qc_free(&a);
	for (size_t i = 0; i < SNAP_BUCKETS; i++) {
		snap_free(snaps[i]);
		snaps[i] = nullptr;
	}
}

int main(void)
{
	scenario(0, NORMAL);
	scenario(2000, NORMAL);
	scenario(10000, NORMAL);
	scenario(30000, NORMAL);
	scenario(30000, ARRET);
	scenario(2000, FIN);
	scenario(0, POOL);
	scenario(0, ERREUR);
	scenario(80000, NORMAL);
	scenario(5000, MULTIPLE);
	scenario(60000, NORMAL);
	return 0;
}
