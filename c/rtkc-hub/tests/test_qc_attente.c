/* SPDX-License-Identifier: AGPL-3.0-or-later
 * run, store, analyseur et lecture NTRIP réels. Le serveur local émet un
 * MSM7 complet (un satellite, un signal) par seconde virtuelle. Seuls le temps et SQL sont simulés. */
#include <assert.h>
#include <pthread.h>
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

static pthread_mutex_t porte = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static bool entre, liberer;
static _Thread_local bool lecteur;
static int64_t sql_ms;
static bool plusieurs, sonde_lancee, fin_sonde;
static _Thread_local bool sonde, lecture_ratee;
static void drainer(void);

static int simulated_clock(clockid_t id, struct timespec *v)
{
	int64_t t = (lecteur ? sim.now : sql_ms) + (id == CLOCK_REALTIME ? ORIGINE : 0);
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
		/* Mesures de la cellule active (36 bits du satellite, 80 du signal) : distance entière
		 * de 70 ms et valeurs fines nulles, toutes permises. Sans elles, ce n'est pas une observation. */
		gc_bw_u(&w, 70, 8);
		gc_bw_u(&w, 0, 28);
		gc_bw_u(&w, 0, 40);
		gc_bw_u(&w, 0, 40);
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
	if (sim.closed == 1) {
		pthread_mutex_lock(&porte);
		while (!entre)
			pthread_cond_wait(&cv, &porte);
		pthread_mutex_unlock(&porte);
	}
	if (sim.closed == 7 && !liberer)
		drainer();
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
	if (sim.mode == ARRET)
		*sim.stop = true;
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
	assert(!lecteur); /* aucune acquisition SQL par la lecture du flux */
	if (sonde || plusieurs)
		return (mh_db *)(void *)&sim;
	if (!lecteur) {
		pthread_mutex_lock(&porte);
		bool premier_appel = !entre;
		entre = true;
		pthread_cond_broadcast(&cv);
		while (!liberer)
			pthread_cond_wait(&cv, &porte);
		pthread_mutex_unlock(&porte);
		if (premier_appel && sim.mode == POOL) {
			sql_ms = 40000;
			return nullptr;
		}
	}
	return (mh_db *)(void *)&sim;
}

static PGresult *simulated_sql(mh_db *db, const char *sql, int count, const char *const *v,
			       const int *lens, const unsigned *types)
{
	(void)db;
	(void)lens;
	(void)types;
	if (lecture_ratee) {
		assert(strstr(sql, "meteo:iono"));
		return nullptr;
	}
	if (sonde) {
		assert(strstr(sql, "meteo:iono"));
		pthread_mutex_lock(&porte);
		sonde_lancee = true;
		pthread_cond_broadcast(&cv);
		while (!fin_sonde)
			pthread_cond_wait(&cv, &porte);
		pthread_mutex_unlock(&porte);
	} else if (plusieurs) {
		if (strstr(sql, "INSERT INTO stream_qc ")) {
			assert(count == 24);
			assert((v[23] == nullptr) == !strcmp(v[0], "DEMO1"));
		}
		if (strstr(sql, "INSERT INTO stream_qc ") && !strcmp(v[0], "DEMO0")) {
			pthread_mutex_lock(&porte);
			entre = true;
			pthread_cond_broadcast(&cv);
			while (!liberer)
				pthread_cond_wait(&cv, &porte);
			pthread_mutex_unlock(&porte);
		}
	} else if (strstr(sql, "INSERT INTO stream_sky ")) {
		assert(count == 5 && atoll(v[4]) == ORIGINE + 60000);
	} else if (strstr(sql, "INSERT INTO stream_qc ")) {
		unsigned i = sim.written;
		assert(i < 12 && count == 24 && !strcmp(v[1], "10") && !strcmp(v[0], "QC"));
		assert(strstr(sql, "to_timestamp($23::bigint / 1000.0)"));
		assert(v[23] && strstr(v[23], "\"etat\""));
		int64_t date = atoll(v[22]) - ORIGINE;
		if (sql_ms < date)
			sql_ms = date;
		if (sim.mode == ERREUR && date == 10000)
			return PQmakeEmptyPGresult(nullptr, PGRES_FATAL_ERROR);
		assert(date == sim.capture[i + (sim.mode == ERREUR || sim.mode == POOL ? 1u : 0u)]);
		sim.frames[i] = (unsigned)strtoul(v[3], nullptr, 10);
		sim.lat[i] = v[6] ? strtod(v[6], nullptr) : -1;
		sim.score[i] = (unsigned)strtoul(v[19], nullptr, 10);
		if (!i)
			sql_ms += sim.delay;
		sim.commit[i] = sql_ms;
		sim.written++;
	} else if (strstr(sql, "UPDATE bases SET health_score")) {
		assert(count == 6 && strstr(sql, "GREATEST(last_seen_at") && strstr(sql, "GREATEST(last_qc_at"));
		assert(atoll(v[5]) == ORIGINE + sim.capture[sim.written - 1 + (sim.mode == POOL || sim.mode == ERREUR)]);
		if (sim.mode == MULTIPLE && sim.written == 1)
			sql_ms += sim.delay;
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

static target *suivi;

static void drainer(void)
{
	pthread_mutex_lock(&porte);
	while (!entre)
		pthread_cond_wait(&cv, &porte);
	assert(!sim.written);
	liberer = true;
	pthread_cond_broadcast(&cv);
	pthread_mutex_unlock(&porte);
	attendre_ecritures(suivi);
}

static void *reglage(void *arg)
{
	(void)arg;
	sonde = true;
	iono_actualiser();
	return nullptr;
}

static void scenario(int64_t delay, enum mode mode)
{
	static mh_qc_analyzer a;
	static mh_sky sky;
	target t = {.mp = "QC", .origin = "local"};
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
	entre = liberer = false;
	suivi = &t;
	sql_ms = 0;
	pthread_t th;
	sonde_lancee = fin_sonde = false;
	assert(!pthread_create(&th, nullptr, reglage, nullptr));
	pthread_mutex_lock(&porte);
	while (!sonde_lancee)
		pthread_cond_wait(&cv, &porte);
	pthread_mutex_unlock(&porte);
	uint64_t avant = file.ecrites[0], pertes = file.perdues[0], tardives = file.tardives[0];
	assert(ouvrir_ecritures());
	run(&t, &a, &sky, c, nullptr, &io, &mask, err, sizeof err);
	mh_ntrip_close(c);
	close(sim.fd);
	assert(!io);
	/* La relecture du réglage est restée bloquée pendant toute la lecture. */
	assert(sim.closed == sim.expected);
	pthread_mutex_lock(&porte);
	fin_sonde = true;
	pthread_cond_broadcast(&cv);
	pthread_mutex_unlock(&porte);
	pthread_join(th, nullptr);
	if (!liberer)
		drainer();
	attendre_ecritures(&t);
	finir_ecritures(QC_FILS);
	assert(!strcmp(err, mode == ARRET ? "annulé" : "fin de flux"));
	unsigned perdu = mode == POOL || mode == ERREUR ? 1u : 0u;
	assert(sim.written == sim.expected - perdu && file.ecrites[0] - avant == sim.written);
	assert(file.perdues[0] - pertes == perdu && !file.n && !file.octets);
	assert(sim.sky == (delay >= 60000 ? 1u : 0u));
	int64_t fin = mode == POOL ? 40000 : 10000 + delay;
	unsigned tardes = 0;
	for (unsigned i = 0; i < sim.closed; i++) {
		int64_t due = 10000 * ((int64_t)i + 1);
		assert(sim.capture[i] == due);
		if (i < perdu)
			continue;
		unsigned k = i - perdu;
		assert(sim.commit[k] == (due > fin ? due : fin));
		if (mode == MULTIPLE && !i)
			fin += delay;
		tardes += fin >= due + 10000;
		assert(sim.frames[k] == 10 && sim.lat[k] == 0 && sim.score[k] == 55);
		assert(!sim.lat_alert[k] && !sim.score_alert[k]);
	}
	assert(sim.sent == sim.closed * 10 && file.tardives[0] - tardives == tardes);
	printf("Attente %lld ms, cas %d : %u écrites, %u tardives, 0 vide, %u perdue(s), %u trames, 0 alerte\n",
	       (long long)delay, (int)mode, sim.written, tardes, perdu, sim.sent);
	mh_sky_free(&sky);
	mh_qc_free(&a);
	for (size_t i = 0; i < SNAP_BUCKETS; i++) {
		snap_free(snaps[i]);
		snaps[i] = nullptr;
	}
}

/* File seule, sans réseau ni calcul GNSS. Une fenêtre par base, au même instant. */
static void fermeture_commune(void)
{
	static target ensemble[2000];
	plusieurs = true;
	entre = liberer = false;
	alarm(30);
	static char noms[2000][16];
	for (size_t i = 0; i < 2000; i++) {
		snprintf(noms[i], sizeof noms[i], "DEMO%zu", i);
		ensemble[i].mp = noms[i];
		ensemble[i].origin = i == 1 ? "remote" : "local";
		enfiler((ecriture){.t = &ensemble[i], .capture = 10000});
	}
	for (size_t i = 0; i < 2000; i++)
		assert(ensemble[i].en_attente == 1);
	printf("2000 fermetures simultanées : %zu octets hors données, aucune perte\n", file.octets);
	enfiler((ecriture){.t = &ensemble[0], .capture = 20000});
	assert(ouvrir_ecritures());
	pthread_mutex_lock(&porte);
	while (!entre)
		pthread_cond_wait(&cv, &porte);
	pthread_mutex_unlock(&porte);
	for (size_t i = 1; i < 2000; i++)
		attendre_ecritures(&ensemble[i]);
	pthread_mutex_lock(&file.mu);
	assert(file.n == 2 && file.ecrites[0] == 1999 && !file.perdues[0]);
	pthread_mutex_unlock(&file.mu);
	pthread_mutex_lock(&porte);
	liberer = true;
	pthread_cond_broadcast(&cv);
	pthread_mutex_unlock(&porte);
	finir_ecritures(QC_FILS);
	assert(file.ecrites[0] == 2001 && !file.n && !file.octets);
	for (size_t i = 0; i < SNAP_BUCKETS; i++) {
		snap_free(snaps[i]);
		snaps[i] = nullptr;
	}
	plusieurs = false;
	alarm(0);
}

int main(void)
{
	sonde = lecture_ratee = true;
	iono_actif = true;
	iono_angle = 19;
	iono_actualiser();
	assert(iono_actif && iono_angle == 19);
	iono_actif = sonde = lecture_ratee = false;
	fermeture_commune();
	alarm(30);
	lecteur = true;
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
	/* Saturation déterministe, sans démarrer de consommateur. */
	target t = {.mp = "QC", .origin = "local"};
	file_qc *f = &file;
	f->fin = false;
	uint64_t pertes = f->perdues[0];
	for (size_t i = 0; i <= QC_PAR_BASE; i++)
		enfiler((ecriture){.t = &t, .capture = (int64_t)i});
	assert(f->n == QC_PAR_BASE && f->perdues[0] == pertes + 1 && t.en_attente == QC_PAR_BASE);
	for (size_t i = 0; i < QC_PAR_BASE; i++) {
		ecriture *e = suivante();
		assert(e);
		assert(e->capture == (int64_t)i);
		liberer_ecriture(e);
		terminer(e, true, false);
	}
	assert(!f->n && !t.en_attente);
	enfiler((ecriture){.t = &t, .qc = {.json = {.cap = QC_OCTETS + 1}}});
	assert(!f->n && !t.en_attente && f->perdues[0] == pertes + 2);
	alarm(0);
	return 0;
}
