/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Commandes réseau de gnss-sim : port de `source`, `rover`, `vbsd` (doublure de vbsd, telle que
 * crates/hub la décrit : rien du code de vbsd lui-même), `raw_receiver` (doublures f9p et mosaic)
 * et `world` de crates/hub/src/bin/gnss_sim.rs. Fils POSIX à la place de tokio : même cadence
 * (`tokio::time::interval` d'une seconde, premier tour immédiat, retard rattrapé d'un coup), mêmes
 * octets, mêmes messages. Les horloges sont lues par clock_gettime (CLOCK_REALTIME pour l'heure,
 * CLOCK_MONOTONIC pour les durées), comme SystemTime et Instant du Rust.
 */
#include "gnss_sim_net.h"

#include <arpa/inet.h>
#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <netdb.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "buf.h"
#include "engine.h"
#include "gnss_codec/gc_bits.h"
#include "gnss_codec/gc_crs.h"
#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_geo.h"
#include "gnss_codec/gc_nmea.h"
#include "gnss_codec/gc_ssr.h"
#include "gnss_codec/gc_station.h"
#include "gnss_codec/gc_time.h"
#include "gnss_engine/ge_combine.h"
#include "gnss_engine/ge_eph.h"
#include "gnss_engine/ge_models.h"
#include "gnss_engine/ge_obs.h"
#include "gnss_engine/ge_rxhealth.h"
#include "gnss_engine/ge_sbf.h"
#include "gnss_engine/ge_sim.h"
#include "gnss_engine/ge_ubx.h"
#include "gnss_sim.h"
#include "http.h"
#include "json.h"
#include "ntrip.h"
#include "ppp_cli.h"
#include "query.h"
#include "text.h"

/* ntrip::USER_AGENT (Endpoint::new sans agent) */
#define AGENT "NTRIP RtkcHub/" MH_VERSION
#define RAD (3.14159265358979323846264338327950288 / 180.0)

/* ---- outils ---------------------------------------------------------------------------------- */

static int64_t mono_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static double mono_s(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

static void sleep_ms(int64_t ms)
{
	if (ms <= 0)
		return;
	struct timespec d = {(time_t)(ms / 1000), (long)(ms % 1000) * 1000000};
	while (nanosleep(&d, &d) && errno == EINTR) {
	}
}

/* Premier tour immédiat, puis une époque par seconde depuis le départ. Le Rust relit
 * l'heure système à chaque tour, même pendant un rattrapage. Pour source, world,
 * f9p et mosaic, le C ne suit plus ses changements une fois le flux démarré.
 * Un réveil tardif restitue ainsi les époques attendues dans leur ordre. */
typedef struct {
	int64_t next;
	int64_t utc_ms;
} tick_t;

/* L'UTC fixe l'origine du flux. L'horloge monotone règle les attentes. */
static void tick_init(tick_t *t)
{
	t->next = mono_ms();
	t->utc_ms = gc_now_unix_ms() - 1000;
}

static void tick_advance(tick_t *t)
{
	t->next += 1000;
	t->utc_ms += 1000;
}

static void tick_wait(tick_t *t)
{
	for (;;) {
		int64_t now = mono_ms();
		if (now >= t->next)
			break;
		sleep_ms(t->next - now);
	}
	tick_advance(t);
}

static int attendre(int fd, int ms);

/* tick_wait interrompu par l'arrêt : 0, ou -1 si l'arrêt est demandé. */
static int tick_wait_arret(tick_t *t)
{
	for (;;) {
		int64_t now = mono_ms();
		if (now >= t->next)
			break;
		int64_t d = t->next - now;
		if (attendre(-1, d > 1000 ? 1000 : (int)d) < 0)
			return -1;
	}
	tick_advance(t);
	return 0;
}

/* Arrêt par SIGTERM des programmes à plusieurs fils (f9p, mosaic, vbsd). Le Rust meurt du signal
 * sans rien écrire de plus ; le C pose un drapeau et réveille ses attentes (tube), ferme ses
 * connexions, attend chacun de ses fils et libère tout, puis meurt du même signal. */
static atomic_bool arret;
static int arret_tube[2] = {-1, -1};

static void sur_sigterm(int sig)
{
	(void)sig;
	int e = errno;
	arret = true;
	if (arret_tube[1] >= 0) {
		char c = 0;
		ssize_t r = write(arret_tube[1], &c, 1);
		(void)r;
	}
	errno = e;
}

static int arret_installer(char *err, size_t el)
{
	if (pipe(arret_tube) < 0) {
		mh_cli_ioerr(errno, err, el);
		return -1;
	}
	for (int i = 0; i < 2; i++) {
		(void)fcntl(arret_tube[i], F_SETFD, FD_CLOEXEC);
		(void)fcntl(arret_tube[i], F_SETFL, O_NONBLOCK);
	}
	struct sigaction sa = {0};
	sa.sa_handler = sur_sigterm;
	sigemptyset(&sa.sa_mask);
	if (sigaction(SIGTERM, &sa, nullptr) < 0) {
		mh_cli_ioerr(errno, err, el);
		return -1;
	}
	return 0;
}

/* Tout est libéré : mourir du signal reçu, comme le Rust. */
[[noreturn]] static void arret_final(void)
{
	signal(SIGTERM, SIG_DFL);
	close(arret_tube[0]);
	close(arret_tube[1]);
	arret_tube[0] = arret_tube[1] = -1;
	sigset_t m;
	sigemptyset(&m);
	sigaddset(&m, SIGTERM);
	pthread_sigmask(SIG_UNBLOCK, &m, nullptr);
#ifdef __GLIBC__
	/* Fils attendus : glibc garde leurs piles en cache (avec leur DTV) et ne les rend qu'à une
	 * sortie normale ; on les rend ici, la mort par signal ne le ferait pas. */
	extern void __libc_freeres(void);
	__libc_freeres();
#endif
	raise(SIGTERM);
	_exit(143);
}

/* Attente de `fd` lisible (fd < 0 : rien) jusqu'à `ms` (-1 : sans fin) ; 1 lisible, 0 délai,
 * -1 arrêt demandé. */
static int attendre(int fd, int ms)
{
	for (;;) {
		if (arret)
			return -1;
		struct pollfd p[2] = {{.fd = arret_tube[0], .events = POLLIN}, {.fd = fd, .events = POLLIN}};
		int r = poll(p, fd >= 0 ? 2 : 1, ms);
		if (arret || (r > 0 && p[0].revents))
			return -1;
		if (r < 0 && errno == EINTR)
			continue;
		return r > 0 ? 1 : 0;
	}
}

static pthread_mutex_t err_lock = PTHREAD_MUTEX_INITIALIZER;

/* eprintln! : une ligne entière d'un coup. */
static void eline(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void eline(const char *fmt, ...)
{
	mh_buf b;
	mh_buf_init(&b, 1 << 24);
	va_list ap;
	va_start(ap, fmt);
	mh_buf_vputf(&b, fmt, ap);
	va_end(ap);
	mh_buf_putc(&b, '\n');
	pthread_mutex_lock(&err_lock);
	if (b.data && !arret)
		fwrite(b.data, 1, b.len, stderr);
	fflush(stderr);
	pthread_mutex_unlock(&err_lock);
	mh_buf_free(&b);
}

static bool put_frame(mh_buf *b, const uint8_t *p, size_t n)
{
	uint8_t fr[GE_RTCM_MAX_PAYLOAD + 6];
	size_t fl = 0;
	if (gc_encode_frame(p, n, fr, sizeof fr, &fl) != GC_OK)
		return false;
	mh_buf_put(b, fr, fl);
	return !mh_buf_failed(b);
}

/* `f64` en Debug de Rust (« 0.0 », « 1.5 », « 1e-7 », « 1.5e16 »). */
static void f64_debug(double v, mh_buf *o)
{
	if (isnan(v)) {
		mh_buf_puts(o, "NaN");
		return;
	}
	if (isinf(v)) {
		mh_buf_puts(o, v < 0 ? "-inf" : "inf");
		return;
	}
	double a = fabs(v);
	if (a >= 1e16 || (a != 0.0 && a < 1e-4)) {
		char t[40];
		for (int p = 0; p < 17; p++) {
			snprintf(t, sizeof t, "%.*e", p, v);
			if (strtod(t, nullptr) == v)
				break;
		}
		/* « d.ddde±XX » → « d.ddde±X » sans zéros de tête dans l'exposant */
		char *e = strchr(t, 'e');
		if (!e)
			return;
		*e = '\0';
		int x = atoi(e + 1);
		mh_buf_putf(o, "%se%d", t, x);
		return;
	}
	mh_buf b;
	mh_buf_init(&b, 1 << 12);
	mh_f64_display(v, &b);
	mh_buf_put(o, b.data, b.len);
	if (b.data && !memchr(b.data, '.', b.len))
		mh_buf_puts(o, ".0");
	mh_buf_free(&b);
}

static json_t *jreal(double x) { return isfinite(x) ? json_real(x) : json_null(); }

static json_t *jv3(const double v[3])
{
	json_t *a = json_array();
	for (int i = 0; i < 3; i++)
		json_array_append_new(a, jreal(v[i]));
	return a;
}

/* Options `clé=valeur` (HashMap : la dernière l'emporte). */
typedef struct {
	const char *k, *v;
	size_t kl;
} kv_t;

static int kv_parse(int n, char *const *items, kv_t *out, size_t *nout, bool world_ssr, char *err, size_t el)
{
	*nout = 0;
	for (int i = 0; i < n; i++) {
		const char *eq = strchr(items[i], '=');
		if (!eq) {
			snprintf(err, el, "option attendue sous la forme clé=valeur : %s", items[i]);
			return -1;
		}
		size_t kl = (size_t)(eq - items[i]);
		if (world_ssr && kl == 3 && !memcmp(items[i], "ssr", 3))
			continue;
		out[(*nout)++] = (kv_t){items[i], eq + 1, kl};
	}
	return 0;
}

static const char *kv_get(const kv_t *o, size_t n, const char *k)
{
	size_t kl = strlen(k);
	for (size_t i = n; i-- > 0;)
		if (o[i].kl == kl && !memcmp(o[i].k, k, kl))
			return o[i].v;
	return nullptr;
}

/* `opt.get(k).and_then(|v| v.parse::<f64>().ok()).unwrap_or(d)` */
static double kv_num(const kv_t *o, size_t n, const char *k, double d)
{
	const char *v = kv_get(o, n, k);
	double x;
	if (v && !mh_parse_f64(v, strlen(v), &x))
		return x;
	return d;
}

static bool parse_f64(const char *s, size_t n, double *x) { return !mh_parse_f64(s, n, x); }

/* `x.max(1.0) as u64` */
static uint64_t max1_u64(double x) { return mh_sim_f64_as_u64(isnan(x) || x < 1.0 ? 1.0 : x); }

/* `n.is_multiple_of(m)` */
static bool multiple(uint64_t n, uint64_t m) { return m == 0 ? n == 0 : n % m == 0; }

/* ---- source ---------------------------------------------------------------------------------- */

size_t mh_sim_msm4(uint16_t msg_type, uint16_t station, uint32_t epoch, const uint8_t *sats, size_t ns,
		   const uint8_t *sigs, size_t ng, uint8_t *out, size_t cap)
{
	gc_bitwriter w;
	gc_bw_init(&w, out, cap);
	gc_bw_u(&w, msg_type, 12);
	gc_bw_u(&w, station, 12);
	gc_bw_u(&w, epoch, 30);
	gc_bw_u(&w, 0, 1 + 3 + 7 + 2 + 2 + 1 + 3);
	uint64_t sm = 0, gm = 0;
	for (size_t i = 0; i < ns; i++)
		sm |= 1ULL << (64 - sats[i]);
	for (size_t i = 0; i < ng; i++)
		gm |= 1ULL << (32 - sigs[i]);
	gc_bw_u(&w, sm, 64);
	gc_bw_u(&w, gm, 32);
	size_t ncell = ns * ng;
	gc_bw_u(&w, ncell == 64 ? UINT64_MAX : (1ULL << ncell) - 1, ncell);
	for (size_t i = 0; i < ns; i++)
		gc_bw_u(&w, 75, 8);
	for (size_t i = 0; i < ns; i++)
		gc_bw_u(&w, 512, 10);
	for (size_t i = 0; i < ncell; i++) {
		gc_bw_u(&w, 0, 15);
		gc_bw_u(&w, 0, 22);
		gc_bw_u(&w, 15, 4);
		gc_bw_u(&w, 0, 1);
		gc_bw_u(&w, 45, 6);
	}
	return gc_bw_len_bytes(&w);
}

static int64_t div_euclid(int64_t a, int64_t b)
{
	int64_t q = a / b;
	if (a % b < 0)
		q = b > 0 ? q - 1 : q + 1;
	return q;
}

static int64_t rem_euclid(int64_t a, int64_t b)
{
	int64_t r = a % b;
	return r < 0 ? r + (b < 0 ? -b : b) : r;
}

uint32_t mh_sim_glonass_epoch(int64_t now_ms)
{
	int64_t glo = now_ms + 3 * 3'600'000;
	uint32_t day = (uint32_t)rem_euclid(div_euclid(glo, 86'400'000) + 4, 7);
	return (day << 27) | (uint32_t)rem_euclid(glo, 86'400'000);
}

static void fill_str(gc_rtcm_str *s, const char *v) { gc_rtcm_str_set(s, v, strlen(v)); }

int mh_sim_source(const char *host, uint16_t port, const char *mount, const char *pw, double lat, double lon,
		  double h, char *err, size_t el)
{
	mh_ntrip_ep ep = {.host = host, .port = port, .user = mount, .password = pw, .agent = AGENT};
	mh_ntrip *s = mh_ntrip_source_connect(&ep, mount, err, el);
	if (!s)
		return -1;
	gc_ecef p = gc_llh_to_ecef((gc_llh){lat, lon, h});
	gc_station_position pos = {.msg_type = 1006,
				   .station_id = 42,
				   .itrf_year = 0,
				   .gps = true,
				   .glonass = true,
				   .galileo = true,
				   .x = p.x,
				   .y = p.y,
				   .z = p.z,
				   .has_antenna_height = true,
				   .antenna_height = 0.0};
	gc_receiver_info rx = {.station_id = 42};
	fill_str(&rx.antenna, "SIMANT");
	fill_str(&rx.receiver, "RTKC GNSS-SIM");
	fill_str(&rx.firmware, MH_VERSION);
	const char *nv = getenv("SIM_NO_1230");
	bool no_1230 = nv && !strcmp(nv, "1");
	eline("source %s : émission à 1 Hz vers %s:%u%s", mount, host, (unsigned)port, no_1230 ? " (sans 1230)" : "");
	static const uint8_t GPS[] = {2, 5, 7, 11, 13, 15, 18, 20, 24, 29, 30}, GPS_S[] = {2, 16};
	static const uint8_t GAL[] = {1, 3, 4, 7, 9, 13, 21, 26}, GAL_S[] = {2, 14, 22};
	static const uint8_t GLO[] = {1, 2, 8, 9, 17, 18}, GLO_S[] = {2, 8};
	static const uint8_t B1230[] = {0x4C, 0xE0, 0x00, 0x00, 0x00}, B1046[] = {0x41, 0x60, 0x00, 0x00};
	tick_t tk;
	tick_init(&tk);
	mh_buf out;
	mh_buf_init(&out, 1 << 24);
	int rc = -1;
	for (uint64_t n = 0;; n++) {
		tick_wait(&tk);
		int64_t now = tk.utc_ms;
		uint32_t tow = (uint32_t)(gc_gps_tow_ms(now) / 1000 * 1000);
		mh_buf_reset(&out);
		uint8_t pl[1024];
		size_t pn = 0;
		if (n % 10 == 0) {
			if (gc_encode_1005(&pos, pl, sizeof pl, &pn) != GC_OK || !put_frame(&out, pl, pn))
				break;
			if (!no_1230 && !put_frame(&out, B1230, sizeof B1230))
				break;
		}
		if (n % 30 == 0) {
			if (gc_encode_1033(&rx, pl, sizeof pl, &pn) != GC_OK || !put_frame(&out, pl, pn) ||
			    !put_frame(&out, B1046, sizeof B1046))
				break;
		}
		pn = mh_sim_msm4(1074, 42, tow, GPS, sizeof GPS, GPS_S, sizeof GPS_S, pl, sizeof pl);
		if (!put_frame(&out, pl, pn))
			break;
		pn = mh_sim_msm4(1094, 42, tow, GAL, sizeof GAL, GAL_S, sizeof GAL_S, pl, sizeof pl);
		if (!put_frame(&out, pl, pn))
			break;
		pn = mh_sim_msm4(1084, 42, mh_sim_glonass_epoch(now - (now % 1000)), GLO, sizeof GLO, GLO_S,
				 sizeof GLO_S, pl, sizeof pl);
		if (!put_frame(&out, pl, pn))
			break;
		if (mh_ntrip_source_send(s, (const uint8_t *)out.data, out.len, err, el) < 0)
			goto fin;
	}
	snprintf(err, el, "memory allocation failed");
fin:
	mh_buf_free(&out);
	mh_ntrip_close(s);
	return rc;
}

/* ---- rover ------------------------------------------------------------------------------------ */

int mh_sim_profil_parse(const char *s)
{
	static const char *const N[] = {"statique", "pieton", "agricole", "vehicule", "drone", "fige", "saut"};
	for (int i = 0; i < 7; i++)
		if (!strcmp(s, N[i]))
			return i;
	return -1;
}

void mh_sim_profil_at(mh_sim_profil p, double t, double *e, double *n, double *alt)
{
	*e = 0.0;
	*n = 0.0;
	*alt = 100.0;
	switch (p) {
	case MH_PROFIL_STATIQUE:
	case MH_PROFIL_FIGE:
		break;
	case MH_PROFIL_PIETON:
		*e = 1.2 * t;
		break;
	case MH_PROFIL_AGRICOLE: {
		/* Passes de 70 m à 2,5 m/s (28 s), 3 m entre passes : classées « agricole » par le hub
		 * quel que soit le décalage entre les GGA et ses relevés toutes les 5 s
		 * (tests/test_profil_agricole.c). */
		double pass = floor(t / 28.0);
		double x = fmod(t, 28.0) * 2.5;
		/* `pass as i64 % 2 == 0` */
		int64_t pi = isnan(pass) ? 0 : pass >= 9.2e18 ? INT64_MAX : pass <= -9.2e18 ? INT64_MIN : (int64_t)pass;
		*e = pi % 2 == 0 ? x : 70.0 - x;
		*n = 3.0 * pass;
		break;
	}
	case MH_PROFIL_VEHICULE:
		*e = 15.0 * t;
		break;
	case MH_PROFIL_DRONE:
		*e = 1.0 * t;
		*alt = 100.0 + fmin(2.0 * t, 60.0);
		break;
	case MH_PROFIL_SAUT:
		*e = t >= 20.0 ? 50'000.0 : 0.0;
		break;
	}
}

uint8_t mh_sim_profil_quality(mh_sim_profil p, double t)
{
	if (p == MH_PROFIL_FIGE)
		return 1;
	if (t < 10.0)
		return 1;
	if (t < 20.0)
		return 5;
	return 4;
}

static void utc_now(int64_t *s, int32_t *ns)
{
	struct timespec t;
	clock_gettime(CLOCK_REALTIME, &t);
	*s = (int64_t)t.tv_sec;
	*ns = (int32_t)t.tv_nsec;
}

static void rover_gga(mh_sim_profil profile, double lat, double lon, double t, int64_t s, int32_t ns, char *out,
		      size_t cap)
{
	double e, n, alt;
	mh_sim_profil_at(profile, t, &e, &n, &alt);
	uint8_t q = mh_sim_profil_quality(profile, t);
	int64_t d = rem_euclid(s, 86400);
	gc_gga_fields g = {.lat = lat + n / 111'195.0,
			   .lon = lon + e / (111'195.0 * cos(lat * RAD)),
			   .alt_m = alt,
			   .utc_h = (uint32_t)(d / 3600),
			   .utc_m = (uint32_t)(d % 3600 / 60),
			   .utc_s = (double)(d % 60) + (double)ns / 1e9,
			   .quality = q,
			   .nsats = 14,
			   .hdop = 0.8,
			   .has_diff_age = q >= 4,
			   .diff_age_s = 1.0};
	size_t len = 0;
	if (gc_build_gga_full(&g, out, cap, &len) != GC_OK)
		out[0] = '\0';
}

int mh_sim_rover(const char *host, uint16_t port, const char *mount, double lat, double lon, uint64_t secs,
		 mh_sim_profil profile, char *err, size_t el)
{
	const char *ua = getenv("GNSS_SIM_UA");
	mh_ntrip_ep ep = {.host = host, .port = port, .user = "centipede", .password = "centipede", .agent = AGENT};
	if (ua && mh_utf8_valid(ua, strlen(ua)))
		ep.agent = ua;
	double start = mono_s();
	int64_t fs;
	int32_t fns;
	utc_now(&fs, &fns);
	char gga[256];
	int64_t s;
	int32_t ns;
	utc_now(&s, &ns);
	double t0 = mono_s() - start;
	rover_gga(profile, lat, lon, t0, profile == MH_PROFIL_FIGE ? fs : s, profile == MH_PROFIL_FIGE ? fns : ns,
		  gga, sizeof gga);
	mh_ntrip *c = mh_ntrip_connect_gga(&ep, mount, gga, nullptr, err, el);
	if (!c)
		return -1;
	uint8_t *buf = malloc(8192);
	if (!buf) {
		mh_ntrip_close(c);
		snprintf(err, el, "memory allocation failed");
		return -1;
	}
	size_t total = 0;
	double last_gga = start;
	int rc = 0;
	while ((uint64_t)(mono_s() - start) < secs) {
		if (mono_s() - last_gga >= 2.0) {
			double t = mono_s() - start;
			utc_now(&s, &ns);
			rover_gga(profile, lat, lon, t, profile == MH_PROFIL_FIGE ? fs : s,
				  profile == MH_PROFIL_FIGE ? fns : ns, gga, sizeof gga);
			if (mh_ntrip_send_gga(c, gga, err, el) < 0) {
				rc = -1;
				break;
			}
			last_gga = mono_s();
		}
		size_t n = 0;
		int r = mh_ntrip_read(c, buf, 8192, mono_ms() + 500, &n, err, el);
		if (r == 0)
			break;
		if (r == 1)
			total += n;
		else if (r < 0) {
			rc = -1;
			break;
		}
	}
	free(buf);
	mh_ntrip_close(c);
	if (rc == 0) {
		printf("rover %s : %zu octets reçus en %" PRIu64 " s\n", mount, total, (uint64_t)(mono_s() - start));
		fflush(stdout);
	}
	return rc;
}

/* ---- vbsd (doublure) -------------------------------------------------------------------------- */

typedef struct {
	int fd;
	char rbuf[4096];
	size_t rpos, rlen;
	bool eof;
} lreader;

/* String::from_utf8 : vrai si valide ; sinon le message de l'Utf8Error du Rust (valid_up_to et
 * error_len de core::str::run_utf8_validation). */
static bool utf8_error(const uint8_t *v, size_t n, char *err, size_t el)
{
	size_t i = 0;
	while (i < n) {
		uint8_t first = v[i];
		if (first < 0x80) {
			i++;
			continue;
		}
		int w = first >= 0xC2 && first <= 0xDF	 ? 2
			: first >= 0xE0 && first <= 0xEF ? 3
			: first >= 0xF0 && first <= 0xF4 ? 4
							 : 0;
		size_t bad; /* error_len ; 0 : séquence incomplète en fin de texte */
		if (w == 0) {
			bad = 1;
			goto faute;
		}
		/* deuxième octet : plages permises selon le premier */
		if (i + 1 >= n) {
			bad = 0;
			goto faute;
		}
		uint8_t b = v[i + 1];
		bool ok = w == 2   ? (int8_t)b < -64
			  : w == 3 ? (first == 0xE0 && b >= 0xA0 && b <= 0xBF) ||
					 (first >= 0xE1 && first <= 0xEC && b >= 0x80 && b <= 0xBF) ||
					 (first == 0xED && b >= 0x80 && b <= 0x9F) || (first >= 0xEE && b >= 0x80 && b <= 0xBF)
				   : (first == 0xF0 && b >= 0x90 && b <= 0xBF) ||
					 (first >= 0xF1 && first <= 0xF3 && b >= 0x80 && b <= 0xBF) ||
					 (first == 0xF4 && b >= 0x80 && b <= 0x8F);
		if (!ok) {
			bad = 1;
			goto faute;
		}
		/* octets suivants : 10xxxxxx */
		for (int k = 2; k < w; k++) {
			if (i + (size_t)k >= n) {
				bad = 0;
				goto faute;
			}
			if ((int8_t)v[i + (size_t)k] >= -64) {
				bad = (size_t)k;
				goto faute;
			}
		}
		i += (size_t)w;
		continue;
	faute:
		if (bad)
			snprintf(err, el, "invalid utf-8 sequence of %zu bytes from index %zu", bad, i);
		else
			snprintf(err, el, "incomplete utf-8 byte sequence from index %zu", i);
		return false;
	}
	return true;
}

/* BufReader::read_line : 0 (fin), n octets de la ligne (dans *line), -1 (erreur : `err`). */
static ssize_t read_line(lreader *r, mh_buf *line, char *err, size_t el)
{
	size_t start = line->len, got = 0;
	for (;;) {
		if (r->rpos == r->rlen) {
			if (r->eof)
				break;
			ssize_t k;
			do
				k = read(r->fd, r->rbuf, sizeof r->rbuf);
			while (k < 0 && errno == EINTR);
			if (k < 0) {
				mh_cli_ioerr(errno, err, el);
				return -1;
			}
			if (k == 0) {
				r->eof = true;
				break;
			}
			r->rpos = 0;
			r->rlen = (size_t)k;
		}
		const char *nl = memchr(r->rbuf + r->rpos, '\n', r->rlen - r->rpos);
		size_t take = nl ? (size_t)(nl - (r->rbuf + r->rpos)) + 1 : r->rlen - r->rpos;
		mh_buf_put(line, r->rbuf + r->rpos, take);
		r->rpos += take;
		got += take;
		if (nl)
			break;
	}
	if (mh_buf_failed(line)) {
		snprintf(err, el, "memory allocation failed");
		return -1;
	}
	/* tokio : io::Error::new(InvalidData, utf8_error) sur toute la chaîne, ligne comprise */
	if (!utf8_error((const uint8_t *)(line->data ? line->data : ""), line->len, err, el)) {
		line->len = start;
		return -1;
	}
	return (ssize_t)got;
}

static int write_all(int fd, const void *p, size_t n, char *err, size_t el)
{
	const uint8_t *b = p;
	while (n) {
		ssize_t k = send(fd, b, n, MSG_NOSIGNAL);
		if (k < 0) {
			if (errno == EINTR)
				continue;
			mh_cli_ioerr(errno, err, el);
			return -1;
		}
		b += k;
		n -= (size_t)k;
	}
	return 0;
}

typedef struct vbsd_job_s {
	int fd;
	char peer[80];
	char *caster_host;
	uint16_t caster_port;
	double min_km, max_km;
	uint64_t passthrough_s;
	pthread_t th;
	atomic_bool fini; /* le fil a fini : à attendre (pthread_join) et libérer */
	struct vbsd_job_s *next;
} vbsd_job;

static void respond(mh_buf *o, bool ntrip1, const char *status, const char *extra, const char *body)
{
	bool ok = !strncmp(status, "200", 3);
	if (ntrip1 && ok) {
		mh_buf_puts(o, "ICY 200 OK\r\n\r\n");
		return;
	}
	mh_buf_putf(o, "HTTP/1.1 %s\r\nNtrip-Version: Ntrip/2.0\r\nServer: NTRIP vbsd-sim/0.1\r\n", status);
	if (ok)
		mh_buf_puts(o, "Content-Type: gnss/data\r\n");
	else
		mh_buf_putf(o, "Content-Length: %zu\r\n", strlen(body));
	mh_buf_putf(o, "%sConnection: close\r\n\r\n%s", extra, body);
}

/* Lecture des lignes du client pendant le relais (GGA transmise par le caster, ignorée). */
typedef struct {
	lreader *r;
	_Atomic int etat; /* 0 en cours, 1 fin, 2 erreur */
	char err[256];
} gga_reader;

static void *gga_loop(void *arg)
{
	gga_reader *g = arg;
	mh_buf line;
	mh_buf_init(&line, 1 << 20);
	for (;;) {
		mh_buf_reset(&line);
		ssize_t k = read_line(g->r, &line, g->err, sizeof g->err);
		if (k == 0) {
			g->etat = 1;
			break;
		}
		if (k < 0) {
			g->etat = 2;
			break;
		}
	}
	mh_buf_free(&line);
	return nullptr;
}

static int vbsd_client(vbsd_job *j, char *err, size_t el)
{
	lreader rd = {.fd = j->fd};
	mh_buf line, o;
	mh_buf_init(&line, 1 << 20);
	mh_buf_init(&o, 1 << 24);
	int rc = -1;
	mh_ntrip *feed = nullptr;
	mh_buf body;
	mh_buf_init(&body, 1 << 26);
	mh_buf berr;
	mh_buf_init(&berr, 1 << 16);
	if (read_line(&rd, &line, err, el) < 0)
		goto out;
	/* line.split_whitespace().nth(1).unwrap_or("/") */
	/* Chemin gardé avec sa longueur : il peut contenir des octets nuls, comme la String du Rust. */
	char *path = nullptr;
	size_t path_len = 1;
	{
		size_t pos = 0, ws, wl, k = 0;
		const char *ls = line.data ? line.data : "";
		while (mh_next_word(ls, line.len, &pos, &ws, &wl)) {
			if (k++ == 1) {
				path = malloc(wl + 1);
				if (!path) {
					snprintf(err, el, "memory allocation failed");
					goto out;
				}
				memcpy(path, ls + ws, wl);
				path[wl] = 0;
				path_len = wl;
				break;
			}
		}
	}
	if (!path && !(path = strdup("/"))) {
		snprintf(err, el, "memory allocation failed");
		goto out;
	}
	bool ntrip1 = true;
	for (;;) {
		mh_buf_reset(&line);
		ssize_t k = read_line(&rd, &line, err, el);
		if (k < 0) {
			free(path);
			goto out;
		}
		size_t a, l;
		mh_trim_unicode(line.data ? line.data : "", line.len, &a, &l);
		if (k == 0 || l == 0)
			break;
		static const char NV[] = "ntrip-version:";
		if (line.len >= sizeof NV - 1 && !strncasecmp(line.data, NV, sizeof NV - 1))
			ntrip1 = false;
	}
	/* GET / : sourcetable. */
	const char *p = path, *path_end = path + path_len;
	while (p < path_end && *p == '/')
		p++;
	const char *q = memchr(p, '?', (size_t)(path_end - p));
	size_t pl = (size_t)((q ? q : path_end) - p);
	const char *parts[3] = {nullptr};
	size_t partl[3] = {0}, np = 0;
	{
		size_t a = 0;
		for (size_t i = 0; i <= pl; i++)
			if (i == pl || p[i] == '/') {
				if (np < 3) {
					parts[np] = p + a;
					partl[np] = i - a;
				}
				np++;
				a = i + 1;
			}
	}
	if (np < 2 || partl[0] == 0) {
		static const char ST[] =
		    "SOURCETABLE 200 OK\r\nServer: NTRIP vbsd-sim/0.1\r\nContent-Type: text/plain\r\n\r\nSTR;<LAT>/<LON>/<ALT>;VBS by "
		    "position (doublure);RTCM 3.3;1005(10),1077(1),1087(1),1097(1);2;GPS+GLO+GAL;VBS;XX;0.00;0.00;1;1;vbsd-sim;"
		    "none;B;N;3000;\r\nENDSOURCETABLE\r\n";
		free(path);
		rc = write_all(j->fd, ST, sizeof ST - 1, err, el);
		goto out;
	}
	double lat, lon;
	bool ok = parse_f64(parts[0], partl[0], &lat) && parse_f64(parts[1], partl[1], &lon) && lat >= -90.0 &&
		  lat <= 90.0 && lon >= -180.0 && lon <= 180.0;
	double alt = 100.0;
	if (np >= 3 && !parse_f64(parts[2], partl[2], &alt))
		alt = 100.0;
	free(path);
	if (!ok) {
		respond(&o, ntrip1, "404 Not Found", "X-VBS-Reason: mountpoint must be /LAT/LON/ALT\r\n", "");
		rc = write_all(j->fd, o.data, o.len, err, el);
		goto out;
	}
	/* La base la plus proche d'après la sourcetable du caster. */
	int fr = mh_srctab_fetch_sourcetable_agent(j->caster_host, strlen(j->caster_host), j->caster_port, false, 1e12,
						   AGENT, &body, &berr);
	if (fr != 0) {
		snprintf(err, el, "%.*s", (int)berr.len, berr.data ? berr.data : "");
		goto out;
	}
	char *best = nullptr;
	double best_d = 0.0, best_lat = 0.0, best_lon = 0.0;
	{
		const char *b = body.data ? body.data : "";
		size_t n = body.len, i = 0;
		while (i < n) {
			const char *nl = memchr(b + i, '\n', n - i);
			size_t e = nl ? (size_t)(nl - b) : n;
			size_t ll = e - i;
			if (ll > 0 && b[i + ll - 1] == '\r')
				ll--;
			mh_strline s;
			if (mh_srctab_parse_str_line(b + i, ll, &s)) {
				double la = 0.0, lo = 0.0;
				if (!parse_f64(s.f[9], s.fl[9], &la))
					la = 0.0;
				if (!parse_f64(s.f[10], s.fl[10], &lo))
					lo = 0.0;
				bool nmea = s.fl[11] == 1 && s.f[11][0] == '1';
				if (!nmea && (la != 0.0 || lo != 0.0)) {
					double d = gc_haversine_km(lat, lon, la, lo);
					/* min_by(total_cmp) : le premier des plus petits */
					bool better = !best;
					if (best) {
						int64_t x, y;
						memcpy(&x, &d, 8);
						memcpy(&y, &best_d, 8);
						x ^= (int64_t)((uint64_t)(x >> 63) >> 1);
						y ^= (int64_t)((uint64_t)(y >> 63) >> 1);
						better = x < y;
					}
					if (better) {
						char *m = strndup(s.f[1], s.fl[1]);
						if (!m) {
							free(best);
							snprintf(err, el, "memory allocation failed");
							goto out;
						}
						free(best);
						best = m;
						best_d = d;
						best_lat = la;
						best_lon = lo;
					}
				}
			}
			i = nl ? e + 1 : n;
		}
	}
	(void)best_lat;
	(void)best_lon;
	if (!best) {
		respond(&o, ntrip1, "404 Not Found", "X-VBS-Rule: R0\r\nX-VBS-Reason: no live base at all\r\n", "");
		rc = write_all(j->fd, o.data, o.len, err, el);
		goto out;
	}
	double d = best_d;
	if (d < j->min_km || d > j->max_km) {
		mh_buf x;
		mh_buf_init(&x, 1 << 12);
		if (d < j->min_km) {
			mh_buf_putf(&x, "X-VBS-Rule: R1\r\nX-VBS-Reason: covered, nearest base %.1f km under ", d);
			mh_f64_display(j->min_km, &x);
		} else {
			mh_buf_putf(&x, "X-VBS-Rule: R5\r\nX-VBS-Reason: out of range, nearest base %.1f km over ", d);
			mh_f64_display(j->max_km, &x);
		}
		mh_buf_puts(&x, " km\r\n");
		respond(&o, ntrip1, "404 Not Found", x.data ? x.data : "", "");
		mh_buf_free(&x);
		free(best);
		rc = write_all(j->fd, o.data, o.len, err, el);
		goto out;
	}
	/* Servi : la base la plus proche, tirée du caster comme vbs-engine le fait. */
	mh_ntrip_ep bep = {.host = j->caster_host,
			   .port = j->caster_port,
			   .agent = "NTRIP vbs-engine/0.1 (doublure gnss-sim)"};
	feed = mh_ntrip_connect(&bep, best, err, el);
	if (!feed) {
		free(best);
		goto out;
	}
	respond(&o, ntrip1, "200 OK", "", "");
	if (write_all(j->fd, o.data, o.len, err, el) < 0) {
		free(best);
		goto out;
	}
	eline("vbsd : sert %.5f %.5f depuis %s (%.1f km)", lat, lon, best, d);
	double tlat = round(lat / 0.05) * 0.05, tlon = round(lon / 0.05) * 0.05;
	gc_ecef tile = gc_llh_to_ecef((gc_llh){tlat, tlon, alt});
	double start = mono_s();
	gc_framer framer;
	gc_framer_init(&framer);
	uint8_t *buf = malloc(8192);
	gga_reader gr = {.r = &rd};
	pthread_t th;
	bool th_ok = buf && !pthread_create(&th, nullptr, gga_loop, &gr);
	if (!th_ok) {
		snprintf(err, el, "memory allocation failed");
		free(best);
		free(buf);
		gc_framer_free(&framer);
		goto out;
	}
	for (;;) {
		if (arret)
			break;
		if (gr.etat == 1) {
			rc = 0;
			break;
		}
		if (gr.etat == 2) {
			snprintf(err, el, "%s", gr.err);
			break;
		}
		size_t n = 0;
		int r = mh_ntrip_read(feed, buf, 8192, mono_ms() + 100, &n, err, el);
		if (r == 2)
			continue;
		if (r < 0)
			break;
		if (r == 0) {
			snprintf(err, el, "fin du flux de %s", best);
			break;
		}
		if (gc_framer_push(&framer, buf, n) != GC_OK) {
			snprintf(err, el, "memory allocation failed");
			break;
		}
		mh_buf_reset(&o);
		gc_frame f;
		bool pass = (uint64_t)(mono_s() - start) >= j->passthrough_s;
		while (gc_framer_next_frame(&framer, &f) == GC_OK) {
			uint16_t mt = gc_frame_msg_type(f.raw, f.len);
			if (pass && (mt == 1005 || mt == 1006)) {
				size_t off = 0, plen = 0;
				gc_frame_payload(f.raw, f.len, &off, &plen);
				uint8_t np2[GC_1005_MAX_LEN];
				size_t nl2 = 0;
				if (gc_rewrite_1005(f.raw + off, plen, tile.x, tile.y, tile.z, np2, sizeof np2, &nl2) ==
				    GC_OK) {
					(void)put_frame(&o, np2, nl2);
					continue;
				}
			}
			mh_buf_put(&o, f.raw, f.len);
		}
		if (mh_buf_failed(&o)) {
			snprintf(err, el, "memory allocation failed");
			break;
		}
		if (o.len && write_all(j->fd, o.data, o.len, err, el) < 0)
			break;
	}
	shutdown(j->fd, SHUT_RDWR);
	pthread_join(th, nullptr);
	free(buf);
	free(best);
	gc_framer_free(&framer);
out:
	if (feed)
		mh_ntrip_close(feed);
	mh_buf_free(&line);
	mh_buf_free(&o);
	mh_buf_free(&body);
	mh_buf_free(&berr);
	return rc;
}

int mh_sim_vbsd_session(int fd, const char *caster_host, uint16_t caster_port, double min_km, double max_km,
			uint64_t passthrough_s, char *err, size_t el)
{
	vbsd_job j = {.fd = fd,
		      .caster_host = (char *)caster_host,
		      .caster_port = caster_port,
		      .min_km = min_km,
		      .max_km = max_km,
		      .passthrough_s = passthrough_s};
	return vbsd_client(&j, err, el);
}

static void *vbsd_thread(void *arg)
{
	vbsd_job *j = arg;
	char err[1024] = "";
	if (vbsd_client(j, err, sizeof err) < 0)
		eline("vbsd : %s : %s", j->peer, err);
	shutdown(j->fd, SHUT_RDWR);
	j->fini = true;
	return nullptr;
}

/* Fils de vbsd finis : attendus, connexion fermée, libérés. tous : attendre aussi les autres. */
static void vbsd_ramasser(vbsd_job **liste, bool tous)
{
	for (vbsd_job **pp = liste; *pp;) {
		vbsd_job *j = *pp;
		if (!j->fini && !tous) {
			pp = &j->next;
			continue;
		}
		pthread_join(j->th, nullptr);
		close(j->fd);
		free(j->caster_host);
		*pp = j->next;
		free(j);
	}
}

static int accept_cloexec(int l, struct sockaddr *a, socklen_t *al)
{
	int c = accept(l, a, al);
	if (c >= 0)
		(void)fcntl(c, F_SETFD, FD_CLOEXEC);
	return c;
}

static void peer_name(const struct sockaddr_storage *a, char *out, size_t cap)
{
	char h[INET6_ADDRSTRLEN] = "";
	if (a->ss_family == AF_INET6) {
		const struct sockaddr_in6 *s = (const struct sockaddr_in6 *)a;
		inet_ntop(AF_INET6, &s->sin6_addr, h, sizeof h);
		snprintf(out, cap, "[%s]:%u", h, (unsigned)ntohs(s->sin6_port));
	} else {
		const struct sockaddr_in *s = (const struct sockaddr_in *)a;
		inet_ntop(AF_INET, &s->sin_addr, h, sizeof h);
		snprintf(out, cap, "%s:%u", h, (unsigned)ntohs(s->sin_port));
	}
}

static int listen_on(const struct sockaddr *a, socklen_t al, int *fd, char *err, size_t el)
{
	int s = socket(a->sa_family, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (s < 0) {
		mh_cli_ioerr(errno, err, el);
		return -1;
	}
	int one = 1;
	(void)setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
	if (bind(s, a, al) < 0 || listen(s, 1024) < 0) {
		mh_cli_ioerr(errno, err, el);
		close(s);
		return -1;
	}
	*fd = s;
	return 0;
}

int mh_sim_vbsd(uint16_t port, const char *caster_host, uint16_t caster_port, double min_km, double max_km,
		uint64_t passthrough_s, char *err, size_t el)
{
	struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(port)};
	int l;
	if (listen_on((struct sockaddr *)&a, sizeof a, &l, err, el) < 0)
		return -1;
	if (arret_installer(err, el) < 0) {
		close(l);
		return -1;
	}
	(void)fcntl(l, F_SETFL, O_NONBLOCK);
	mh_buf m;
	mh_buf_init(&m, 1 << 12);
	mh_f64_display(min_km, &m);
	mh_buf_putc(&m, '-');
	mh_f64_display(max_km, &m);
	eline("vbsd (doublure) à l'écoute sur %u, bases sur %s:%u, fenêtre %s km, pass-through %" PRIu64 " s",
	      (unsigned)port, caster_host, (unsigned)caster_port, m.data ? m.data : "", passthrough_s);
	mh_buf_free(&m);
	vbsd_job *jobs = nullptr;
	for (;;) {
		vbsd_ramasser(&jobs, false);
		int w = attendre(l, 1000);
		if (w < 0)
			break;
		if (w == 0)
			continue;
		struct sockaddr_storage pa;
		socklen_t pl = sizeof pa;
		int c = accept_cloexec(l, (struct sockaddr *)&pa, &pl);
		if (c < 0) {
			if (errno == EINTR || errno == ECONNABORTED || errno == EAGAIN)
				continue;
			mh_cli_ioerr(errno, err, el);
			for (vbsd_job *j = jobs; j; j = j->next)
				shutdown(j->fd, SHUT_RDWR);
			vbsd_ramasser(&jobs, true);
			close(l);
			return -1;
		}
		vbsd_job *j = calloc(1, sizeof *j);
		char *h = strdup(caster_host);
		if (!j || !h) {
			free(j);
			free(h);
			close(c);
			continue;
		}
		*j = (vbsd_job){.fd = c,
				.caster_host = h,
				.caster_port = caster_port,
				.min_km = min_km,
				.max_km = max_km,
				.passthrough_s = passthrough_s};
		peer_name(&pa, j->peer, sizeof j->peer);
		if (pthread_create(&j->th, nullptr, vbsd_thread, j)) {
			close(c);
			free(h);
			free(j);
			continue;
		}
		j->next = jobs;
		jobs = j;
	}
	/* SIGTERM : connexions des clients coupées, chaque fil attendu, tout libéré. Un fil encore
	 * bloqué sur le caster après 10 s (caster muet) est laissé : le processus meurt quand même. */
	for (vbsd_job *j = jobs; j; j = j->next)
		shutdown(j->fd, SHUT_RDWR);
	for (int t = 0; t < 1000; t++) {
		bool tous = true;
		for (vbsd_job *j = jobs; j; j = j->next)
			tous = tous && j->fini;
		if (tous)
			break;
		sleep_ms(10);
	}
	vbsd_ramasser(&jobs, false);
	close(l);
	arret_final();
}

/* ---- doublures de récepteur ------------------------------------------------------------------ */

typedef enum { D_BASE, D_F9P, D_MOSAIC } doublure;

static bool tracked(doublure kind, gc_constellation sys, gc_signal sig)
{
	char code[24];
	snprintf(code, sizeof code, "%u%c", (unsigned)sig.band, (char)sig.attr);
	static const char *const BASE_G[] = {"1C", "2W", "5Q", nullptr}, *const BASE_C[] = {"2I", "6I", nullptr},
				 *const F9P_G[] = {"1C", "2L", nullptr}, *const F9P_E[] = {"1C", "7Q", nullptr},
				 *const ANY_C[] = {"2I", "7I", nullptr},
				 *const MOS_G[] = {"1C", "2W", "2L", "5Q", nullptr},
				 *const ANY_E[] = {"1C", "5Q", "7Q", nullptr}, *const ANY_R[] = {"1C", "2C", nullptr};
	const char *const *list = nullptr;
	if (kind == D_BASE && sys == GC_GPS)
		list = BASE_G;
	else if (kind == D_BASE && sys == GC_BEIDOU)
		list = BASE_C;
	else if (kind == D_F9P && sys == GC_GPS)
		list = F9P_G;
	else if (kind == D_F9P && sys == GC_GALILEO)
		list = F9P_E;
	else if (sys == GC_BEIDOU)
		list = ANY_C;
	else if (kind == D_MOSAIC && sys == GC_GPS)
		list = MOS_G;
	else if (sys == GC_GALILEO)
		list = ANY_E;
	else if (sys == GC_GLONASS)
		list = ANY_R;
	if (!list)
		return false;
	for (size_t i = 0; list[i]; i++)
		if (!strcmp(list[i], code))
			return true;
	return false;
}

static void keep_tracked(ge_epoch_obs *obs, doublure kind)
{
	size_t k = 0;
	for (size_t i = 0; i < obs->n_sats; i++) {
		ge_sat_obs *s = &obs->sats[i];
		size_t m = 0;
		for (size_t j = 0; j < s->n_signals; j++)
			if (tracked(kind, s->sat.sys, s->signals[j].sig))
				s->signals[m++] = s->signals[j];
		s->n_signals = m;
		if (m == 0) {
			ge_sat_obs_free(s);
			continue;
		}
		if (k != i)
			obs->sats[k] = *s;
		k++;
	}
	obs->n_sats = k;
}

/* Diffusion (tokio broadcast de capacité 64) : file par client ; un client en retard de plus de
 * 64 messages est déconnecté (RecvError::Lagged met fin à sa boucle). */
typedef struct msg_s {
	_Atomic int refs;
	size_t n;
	uint8_t d[];
} msg_t;

static void msg_drop(msg_t *m)
{
	if (m && atomic_fetch_sub(&m->refs, 1) == 1)
		free(m);
}

typedef struct client_s {
	int fd;
	msg_t *q[64];
	size_t head, n;
	bool lagged, closed;
	bool fini; /* le fil a fini (sous mu) : à attendre et libérer (hub_ramasser) */
	pthread_t th;
	pthread_cond_t cv;
	struct client_s *next;
} client_t;

typedef struct {
	pthread_mutex_t mu;
	client_t *clients;
	int listen_fd;
} hub_t;

/* Clients finis : retirés de la liste, attendus (pthread_join), fermés et libérés. */
static void hub_ramasser(hub_t *h)
{
	client_t *finis = nullptr;
	pthread_mutex_lock(&h->mu);
	for (client_t **pp = &h->clients; *pp;) {
		client_t *c = *pp;
		if (c->fini) {
			*pp = c->next;
			c->next = finis;
			finis = c;
		} else {
			pp = &c->next;
		}
	}
	pthread_mutex_unlock(&h->mu);
	while (finis) {
		client_t *c = finis;
		finis = c->next;
		pthread_join(c->th, nullptr);
		close(c->fd);
		pthread_cond_destroy(&c->cv);
		free(c);
	}
}

typedef struct {
	hub_t *h;
	client_t *c;
} cl_arg;

static void *client_loop(void *arg)
{
	cl_arg *a = arg;
	hub_t *h = a->h;
	client_t *c = a->c;
	free(a);
	for (;;) {
		pthread_mutex_lock(&h->mu);
		while (c->n == 0 && !c->lagged)
			pthread_cond_wait(&c->cv, &h->mu);
		if (c->lagged) {
			pthread_mutex_unlock(&h->mu);
			break;
		}
		msg_t *m = c->q[c->head];
		c->head = (c->head + 1) % 64;
		c->n--;
		pthread_mutex_unlock(&h->mu);
		char e[128];
		int r = write_all(c->fd, m->d, m->n, e, sizeof e);
		msg_drop(m);
		if (r < 0)
			break;
	}
	pthread_mutex_lock(&h->mu);
	while (c->n) {
		msg_drop(c->q[c->head]);
		c->head = (c->head + 1) % 64;
		c->n--;
	}
	c->lagged = true; /* plus rien à lui envoyer */
	shutdown(c->fd, SHUT_RDWR);
	c->fini = true;
	pthread_mutex_unlock(&h->mu);
	return nullptr;
}

static void *accept_loop(void *arg)
{
	hub_t *h = arg;
	for (;;) {
		int w = attendre(h->listen_fd, -1);
		if (w < 0)
			break;
		if (w == 0)
			continue;
		int fd = accept_cloexec(h->listen_fd, nullptr, nullptr);
		if (fd < 0) {
			if (errno == EINTR || errno == ECONNABORTED || errno == EAGAIN)
				continue;
			break;
		}
		client_t *c = calloc(1, sizeof *c);
		cl_arg *a = malloc(sizeof *a);
		if (!c || !a) {
			free(c);
			free(a);
			close(fd);
			continue;
		}
		c->fd = fd;
		pthread_cond_init(&c->cv, nullptr);
		*a = (cl_arg){h, c};
		/* le client entre dans la liste sous mu, fil créé : hub_send ne le voit qu'ensuite */
		pthread_mutex_lock(&h->mu);
		if (pthread_create(&c->th, nullptr, client_loop, a)) {
			pthread_mutex_unlock(&h->mu);
			close(fd);
			pthread_cond_destroy(&c->cv);
			free(c);
			free(a);
			continue;
		}
		c->next = h->clients;
		h->clients = c;
		pthread_mutex_unlock(&h->mu);
	}
	return nullptr;
}

/* SIGTERM : fil d'acceptation attendu, chaque client coupé et attendu, puis tout libéré. */
static void hub_arreter(hub_t *h, pthread_t ath)
{
	pthread_join(ath, nullptr);
	pthread_mutex_lock(&h->mu);
	for (client_t *c = h->clients; c; c = c->next) {
		c->lagged = true;
		shutdown(c->fd, SHUT_RDWR);
		pthread_cond_signal(&c->cv);
	}
	pthread_mutex_unlock(&h->mu);
	for (;;) {
		bool tous = true;
		pthread_mutex_lock(&h->mu);
		for (client_t *c = h->clients; c; c = c->next)
			tous = tous && c->fini;
		pthread_mutex_unlock(&h->mu);
		hub_ramasser(h);
		if (tous)
			break;
		sleep_ms(5);
	}
	close(h->listen_fd);
	h->listen_fd = -1;
}

static void hub_send(hub_t *h, const uint8_t *d, size_t n)
{
	msg_t *m = malloc(sizeof *m + n);
	if (!m)
		return;
	m->refs = 1;
	m->n = n;
	memcpy(m->d, d, n);
	pthread_mutex_lock(&h->mu);
	for (client_t *c = h->clients; c; c = c->next) {
		if (c->lagged)
			continue;
		if (c->n == 64) {
			c->lagged = true;
		} else {
			atomic_fetch_add(&m->refs, 1);
			c->q[(c->head + c->n) % 64] = m;
			c->n++;
		}
		pthread_cond_signal(&c->cv);
	}
	pthread_mutex_unlock(&h->mu);
	msg_drop(m);
}

/* TcpListener::bind(&str) : SocketAddr, sinon « hôte:port » résolu (to_socket_addrs). */
static int bind_str(const char *listen, int *fd, char *err, size_t el)
{
	const char *c = strrchr(listen, ':');
	struct addrinfo hints = {.ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM}, *res = nullptr;
	/* SocketAddr littéral : « a.b.c.d:port » ou « [v6]:port » */
	if (!c) {
		snprintf(err, el, "invalid socket address");
		return -1;
	}
	size_t hl = (size_t)(c - listen);
	const char *ps = c + 1;
	uint64_t port = 0;
	size_t pn = strlen(ps), i = (pn > 1 && ps[0] == '+') ? 1 : 0;
	bool pok = pn > 0;
	for (; i < pn && pok; i++) {
		if (ps[i] < '0' || ps[i] > '9')
			pok = false;
		else if ((port = port * 10 + (uint64_t)(ps[i] - '0')) > 65535)
			pok = false;
	}
	if (!pok) {
		snprintf(err, el, "invalid port value");
		return -1;
	}
	char *host = strndup(listen, hl);
	if (!host) {
		snprintf(err, el, "memory allocation failed");
		return -1;
	}
	/* « [::1] » : crochets d'une adresse IPv6 littérale */
	char *h = host;
	size_t L = strlen(h);
	if (L >= 2 && h[0] == '[' && h[L - 1] == ']') {
		h[L - 1] = '\0';
		h++;
		hints.ai_flags = AI_NUMERICHOST;
	}
	char pstr[8];
	snprintf(pstr, sizeof pstr, "%u", (unsigned)port);
	int g = getaddrinfo(h, pstr, &hints, &res);
	free(host);
	if (g) {
		snprintf(err, el, "failed to lookup address information: %s", gai_strerror(g));
		return -1;
	}
	int rc = -1;
	bool any = false;
	for (struct addrinfo *r = res; r; r = r->ai_next) {
		any = true;
		if (listen_on(r->ai_addr, r->ai_addrlen, fd, err, el) == 0) {
			rc = 0;
			break;
		}
	}
	freeaddrinfo(res);
	if (!any)
		snprintf(err, el, "could not resolve to any address");
	return rc;
}

static int write_truth(const char *path, json_t *j, char *err, size_t el)
{
	mh_buf b;
	mh_buf_init(&b, SIZE_MAX / 2);
	int rc;
	if (!j || mh_json_dump_pretty(j, &b)) {
		snprintf(err, el, "memory allocation failed");
		rc = -1;
	} else {
		rc = mh_cli_write(path, b.data ? b.data : "", b.len, err, el);
	}
	mh_buf_free(&b);
	return rc;
}

static ge_epoch epoch_now(void)
{
	return ge_epoch_from_unix_utc((double)gc_now_unix_ms() / 1000.0, nullptr);
}

/* Origine du monde : t0=<s Unix>, sinon le début de l'heure en cours. */
static ge_epoch world_start(const kv_t *o, size_t n)
{
	ge_epoch now = epoch_now();
	const char *v = kv_get(o, n, "t0");
	double t0;
	if (!v || mh_parse_f64(v, strlen(v), &t0))
		t0 = floor(ge_epoch_to_unix_utc(now, nullptr) / 3600.0) * 3600.0;
	return ge_epoch_new(ge_epoch_from_unix_utc(t0, nullptr).sec, 0.0);
}

static void put_le(uint8_t *p, const void *v, size_t n) { memcpy(p, v, n); }

int mh_sim_raw_receiver(const char *listen, int n_kv, char *const *kv, bool mosaic, char *err, size_t el)
{
	kv_t *o = calloc((size_t)n_kv + 1, sizeof *o);
	size_t no = 0;
	if (!o) {
		snprintf(err, el, "memory allocation failed");
		return -1;
	}
	int rc = -1;
	ge_sim_world w;
	bool w_ok = false;
	hub_t h = {.mu = PTHREAD_MUTEX_INITIALIZER, .listen_fd = -1};
	mh_buf out;
	mh_buf_init(&out, SIZE_MAX / 2);
	if (kv_parse(n_kv, kv, o, &no, false, err, el) < 0)
		goto fin;
	ge_geodetic marker = {kv_num(o, no, "lat", 47.5) * RAD, kv_num(o, no, "lon", 1.5) * RAD,
			      kv_num(o, no, "h", 110.0)};
	const char *letters = kv_get(o, no, "systems");
	if (!letters)
		letters = "GERC";
	ge_sim_config cfg;
	ge_sim_config_default(&cfg);
	if (mh_sim_signals(letters, strlen(letters), &cfg, err, el) < 0)
		goto fin;
	doublure kind = mosaic ? D_MOSAIC : D_F9P;
	ge_epoch start = world_start(o, no);
	cfg.start = start;
	cfg.duration_s = 86'400.0;
	cfg.interval_s = 1.0;
	cfg.marker = marker;
	cfg.seed = mh_sim_f64_as_u64(kv_num(o, no, "seed", 1.0));
	cfg.receiver_seed = mh_sim_f64_as_u64(kv_num(o, no, "rcv_seed", 7.0));
	if (ge_sim_world_new(&w, &cfg) != GC_OK) {
		snprintf(err, el, "memory allocation failed");
		goto fin;
	}
	w_ok = true;
	double truth[3];
	ge_sim_truth_position(&w, start, truth);
	const char *tp = kv_get(o, no, "truth");
	if (tp) {
		json_t *j = json_object();
		if (j)
			json_object_set_new(j, "ecef", jv3(truth));
		int wr = write_truth(tp, j, err, el);
		json_decref(j);
		if (wr < 0)
			goto fin;
	}
	uint64_t eph_every = max1_u64(kv_num(o, no, "eph_every", 30.0));
	const char *antenna = kv_get(o, no, "antenna");
	if (!antenna)
		antenna = "ok";
	if (strcmp(antenna, "ok") && strcmp(antenna, "short") && strcmp(antenna, "open") && strcmp(antenna, "none")) {
		snprintf(err, el, "antenna=ok, short, open ou none");
		goto fin;
	}
	double temp_c = kv_num(o, no, "temp", 42.0);
	if (bind_str(listen, &h.listen_fd, err, el) < 0)
		goto fin;
	if (arret_installer(err, el) < 0)
		goto fin;
	(void)fcntl(h.listen_fd, F_SETFL, O_NONBLOCK);
	if (mosaic)
		eline("mosaic : SBF MeasEpoch à 1 Hz et navigation brute toutes les %" PRIu64 " s sur %s", eph_every,
		      listen);
	else
		eline("f9p : UBX RAWX à 1 Hz et SFRBX toutes les %" PRIu64 " s sur %s", eph_every, listen);
	ge_geodetic llh = ge_geodetic_from_ecef(truth);
	pthread_t ath;
	if (pthread_create(&ath, nullptr, accept_loop, &h)) {
		snprintf(err, el, "memory allocation failed");
		goto fin;
	}
	tick_t tk;
	tick_init(&tk);
	for (uint64_t n = 0;; n++) {
		if (tick_wait_arret(&tk) < 0) {
			/* SIGTERM : fils attendus, tout libéré, puis mort du signal. */
			hub_arreter(&h, ath);
			mh_buf_free(&out);
			ge_sim_world_free(&w);
			free(o);
			arret_final();
		}
		hub_ramasser(&h);
		ge_epoch now = ge_epoch_from_unix_utc((double)tk.utc_ms / 1000.0, nullptr);
		ge_epoch t = ge_epoch_new(now.sec, 0.0);
		ge_epoch_obs obs = {0};
		if (ge_sim_next_epoch(&w, t, &obs, nullptr) != GC_OK) {
			snprintf(err, el, "memory allocation failed");
			goto fin;
		}
		keep_tracked(&obs, kind);
		mh_buf_reset(&out);
		bool ok = true;
		if (mosaic) {
			ge_bytes b = {0};
			ok = ge_sbf_encode_meas_epoch(&obs, &b) == GC_OK;
			if (ok)
				mh_buf_put(&out, b.b, b.n);
			ge_bytes_free(&b);
			int64_t wn;
			double tow;
			ge_epoch_to_gps(t, &wn, &tow);
			uint8_t pvt[88] = {0};
			double r = round(tow * 1000.0);
			uint32_t tw = isnan(r) || r <= 0 ? 0 : r >= 4294967295.0 ? UINT32_MAX : (uint32_t)r;
			uint16_t w16 = (uint16_t)wn;
			put_le(pvt, &tw, 4);
			put_le(pvt + 4, &w16, 2);
			pvt[6] = 4;
			put_le(pvt + 8, &llh.lat, 8);
			put_le(pvt + 16, &llh.lon, 8);
			put_le(pvt + 24, &llh.h, 8);
			ge_bytes pb = {0};
			if (ok && (ok = ge_sbf_block(GE_SBF_PVT_GEODETIC, 2, pvt, sizeof pvt, &pb) == GC_OK))
				mh_buf_put(&out, pb.b, pb.n);
			ge_bytes_free(&pb);
		} else {
			uint8_t *b = nullptr;
			size_t bn = 0;
			ok = ge_ubx_encode_rawx(&obs, &b, &bn) == GC_OK;
			if (ok)
				mh_buf_put(&out, b, bn);
			free(b);
		}
		if (ok && n % 10 == 0) {
			uint8_t *hb = nullptr;
			size_t hn = 0;
			if (mosaic) {
				uint32_t state = 0, error = 0;
				if (!strcmp(antenna, "ok"))
					state = 1u << 1;
				else if (!strcmp(antenna, "short")) {
					state = 1u << 1;
					error = 1u << 5;
				}
				ok = ge_encode_sbf_receiver_status(25, state, error, true, temp_c, &hb, &hn) == GC_OK;
				if (ok)
					mh_buf_put(&out, hb, hn);
				free(hb);
			} else {
				uint8_t st = 1, pw = 0;
				if (!strcmp(antenna, "ok"))
					st = 2, pw = 1;
				else if (!strcmp(antenna, "short"))
					st = 3, pw = 1;
				else if (!strcmp(antenna, "open"))
					st = 4, pw = 1;
				const uint8_t blocks[2][3] = {{st, pw, 1}, {st, pw, 1}};
				ok = ge_encode_ubx_mon_rf(blocks, 2, &hb, &hn) == GC_OK;
				uint8_t *fb = nullptr;
				size_t fn = 0;
				if (ok && (ok = ge_ubx_frame(GE_UBX_MON, GE_UBX_MON_RF, hb, hn, &fb, &fn) == GC_OK))
					mh_buf_put(&out, fb, fn);
				free(fb);
				free(hb);
			}
		}
		if (ok && n % eph_every == 0) {
			for (size_t i = 0; ok && i < obs.n_sats; i++) {
				const ge_ephemeris *e = ge_nav_store_select(&w.nav, obs.sats[i].sat, t);
				if (!e)
					continue;
				ge_bytes *fr = nullptr;
				size_t nf = 0;
				ok = (mosaic ? ge_sbf_encode_raw_nav(e, t, &fr, &nf) : ge_ubx_encode_sfrbx(e, t, &fr, &nf)) ==
				     GC_OK;
				for (size_t k = 0; ok && k < nf; k++)
					mh_buf_put(&out, fr[k].b, fr[k].n);
				ge_bytes_list_free(fr, nf);
			}
		}
		ge_epoch_obs_free(&obs);
		if (!ok || mh_buf_failed(&out)) {
			snprintf(err, el, "memory allocation failed");
			goto fin;
		}
		hub_send(&h, (const uint8_t *)(out.data ? out.data : ""), out.len);
	}
fin:
	mh_buf_free(&out);
	if (w_ok)
		ge_sim_world_free(&w);
	free(o);
	return rc;
}

/* ---- world ------------------------------------------------------------------------------------- */

typedef struct {
	char *mount, *password;
	double sigma_orbit_m, sigma_clock_m, clock_offset_m;
	mh_ntrip *conn;
} ssr_out;

/* `v.split(sep).filter_map(|x| x.parse().ok())` : au plus `cap` valeurs. */
static size_t parse_list(const char *v, size_t vn, char sep, double *out, size_t cap)
{
	size_t k = 0, a = 0;
	for (size_t i = 0; i <= vn; i++)
		if (i == vn || v[i] == sep) {
			double x;
			if (parse_f64(v + a, i - a, &x) && k < cap)
				out[k++] = x;
			a = i + 1;
		}
	return k;
}

int mh_sim_world(const char *host, uint16_t port, const char *mount, const char *pw, int n_kv, char *const *kv,
		 char *err, size_t el)
{
	kv_t *o = calloc((size_t)n_kv + 1, sizeof *o);
	ssr_out *outs = calloc((size_t)n_kv + 1, sizeof *outs);
	size_t no = 0, nso = 0;
	int rc = -1;
	ge_sim_world w;
	bool w_ok = false;
	mh_ntrip *base = nullptr;
	mh_buf out, bytes, line;
	mh_buf_init(&out, SIZE_MAX / 2);
	mh_buf_init(&bytes, SIZE_MAX / 2);
	mh_buf_init(&line, 1 << 16);
	if (!o || !outs) {
		snprintf(err, el, "memory allocation failed");
		goto fin;
	}
	for (int i = 0; i < n_kv; i++) {
		const char *eq = strchr(kv[i], '=');
		if (!eq) {
			snprintf(err, el, "option attendue sous la forme clé=valeur : %s", kv[i]);
			goto fin;
		}
		size_t kl = (size_t)(eq - kv[i]);
		const char *v = eq + 1;
		if (kl == 3 && !memcmp(kv[i], "ssr", 3)) {
			const char *f[5] = {nullptr};
			size_t fl[5] = {0}, nf = 0, a = 0, vn = strlen(v);
			for (size_t q = 0; q <= vn; q++)
				if (q == vn || v[q] == ':') {
					if (nf < 5) {
						f[nf] = v + a;
						fl[nf] = q - a;
					}
					nf++;
					a = q + 1;
				}
			if (nf < 2) {
				snprintf(err, el, "ssr=<mount>:<mdp>[:σ_orbite:σ_horloge:décalage]");
				goto fin;
			}
			double num[3] = {0.0, 0.0, 0.0};
			for (size_t q = 2; q < 5 && q < nf; q++)
				if (!parse_f64(f[q], fl[q], &num[q - 2]))
					num[q - 2] = 0.0;
			ssr_out *s = &outs[nso++];
			s->mount = strndup(f[0], fl[0]);
			s->password = strndup(f[1], fl[1]);
			s->sigma_orbit_m = num[0];
			s->sigma_clock_m = num[1];
			s->clock_offset_m = num[2];
			if (!s->mount || !s->password) {
				snprintf(err, el, "memory allocation failed");
				goto fin;
			}
		} else {
			o[no++] = (kv_t){kv[i], v, kl};
		}
	}
	ge_geodetic marker = {kv_num(o, no, "lat", 43.949'317) * RAD, kv_num(o, no, "lon", 4.805'528) * RAD,
			      kv_num(o, no, "h", 87.3)};
	ge_motion motion = {.kind = GE_MOTION_STATIC};
	const char *mo = kv_get(o, no, "motion");
	if (mo && !strncmp(mo, "circle:", 7)) {
		double f[2];
		size_t k = parse_list(mo + 7, strlen(mo + 7), ':', f, 2);
		motion = (ge_motion){.kind = GE_MOTION_CIRCLE,
				     .radius_m = k > 0 ? f[0] : 50.0,
				     .period_s = k > 1 ? f[1] : 600.0};
	} else if (mo && !strncmp(mo, "step:", 5)) {
		const char *r = mo + 5, *c = strchr(r, ':');
		const char *d = c ? c + 1 : "0.05,0,0";
		size_t al = c ? (size_t)(c - r) : strlen(r);
		double at;
		if (!parse_f64(r, al, &at))
			at = 600.0;
		double f[3];
		size_t k = parse_list(d, strlen(d), ',', f, 3);
		motion = (ge_motion){.kind = GE_MOTION_STEP,
				     .at_s = at,
				     .enu = {k > 0 ? f[0] : 0.0, k > 1 ? f[1] : 0.0, k > 2 ? f[2] : 0.0}};
	}
	double offset_enu[3] = {0.0, 0.0, 0.0};
	const char *oe = kv_get(o, no, "offset_enu");
	if (oe) {
		double f[3];
		size_t k = parse_list(oe, strlen(oe), ',', f, 3);
		for (size_t q = 0; q < k; q++)
			offset_enu[q] = f[q];
	}
	uint64_t ssr_interval = max1_u64(kv_num(o, no, "ssr_interval", 5.0));
	uint64_t eph_every = max1_u64(kv_num(o, no, "eph_every", 30.0));
	ge_epoch start = world_start(o, no);
	const char *letters = kv_get(o, no, "systems");
	if (!letters)
		letters = "GE";
	ge_sim_config cfg;
	ge_sim_config_default(&cfg);
	if (mh_sim_signals(letters, strlen(letters), &cfg, err, el) < 0)
		goto fin;
	cfg.start = start;
	cfg.duration_s = 86'400.0;
	cfg.interval_s = 1.0;
	cfg.marker = marker;
	cfg.motion = motion;
	cfg.seed = mh_sim_f64_as_u64(kv_num(o, no, "seed", 1.0));
	cfg.receiver_seed = mh_sim_f64_as_u64(kv_num(o, no, "rcv_seed", 0.0));
	cfg.clk_rcv_s = kv_num(o, no, "clk_us", 50.0) * 1e-6;
	if (ge_sim_world_new(&w, &cfg) != GC_OK) {
		snprintf(err, el, "memory allocation failed");
		goto fin;
	}
	w_ok = true;
	double truth[3], denu[3], declared[3];
	ge_sim_truth_position(&w, start, truth);
	ge_geodetic_from_enu(&marker, offset_enu, denu);
	ge_add(truth, denu, declared);
	ge_geodetic tg = ge_geodetic_from_ecef(truth);
	int64_t wk;
	double tow;
	ge_epoch_to_gps(start, &wk, &tow);
	json_t *tj = json_object();
	if (tj) {
		json_t *sg = json_array();
		json_array_append_new(sg, json_integer((json_int_t)wk));
		json_array_append_new(sg, jreal(tow));
		json_object_set_new(tj, "ecef", jv3(truth));
		json_object_set_new(tj, "lat", jreal(gc_to_degrees(tg.lat)));
		json_object_set_new(tj, "lon", jreal(gc_to_degrees(tg.lon)));
		json_object_set_new(tj, "h", jreal(tg.h));
		json_object_set_new(tj, "declared_ecef", jv3(declared));
		json_object_set_new(tj, "offset_enu", jv3(offset_enu));
		json_object_set_new(tj, "start_gps", sg);
	}
	{
		mh_buf b;
		mh_buf_init(&b, SIZE_MAX / 2);
		if (!tj || mh_json_dump(tj, &b)) {
			mh_buf_free(&b);
			json_decref(tj);
			snprintf(err, el, "memory allocation failed");
			goto fin;
		}
		eline("world %s : vérité %s", mount, b.data);
		mh_buf_free(&b);
	}
	const char *tp = kv_get(o, no, "truth");
	if (tp && write_truth(tp, tj, err, el) < 0) {
		json_decref(tj);
		goto fin;
	}
	json_decref(tj);
	mh_ntrip_ep ep = {.host = host, .port = port, .user = mount, .password = pw, .agent = AGENT};
	base = mh_ntrip_source_connect(&ep, mount, err, el);
	if (!base)
		goto fin;
	for (size_t i = 0; i < nso; i++) {
		mh_ntrip_ep se = {
		    .host = host, .port = port, .user = outs[i].mount, .password = outs[i].password, .agent = AGENT};
		outs[i].conn = mh_ntrip_source_connect(&se, outs[i].mount, err, el);
		if (!outs[i].conn)
			goto fin;
	}
	bool has_g = false, has_r = false, has_e = false;
	for (size_t i = 0; i < w.cfg.n_systems; i++) {
		has_g |= w.cfg.systems[i] == GC_GPS;
		has_r |= w.cfg.systems[i] == GC_GLONASS;
		has_e |= w.cfg.systems[i] == GC_GALILEO;
	}
	gc_station_position pos = {.msg_type = 1005,
				   .station_id = 7,
				   .itrf_year = 0,
				   .gps = has_g,
				   .glonass = has_r,
				   .galileo = has_e,
				   .x = declared[0],
				   .y = declared[1],
				   .z = declared[2]};
	gc_receiver_info rx = {.station_id = 7};
	fill_str(&rx.antenna, "SIMANT");
	fill_str(&rx.receiver, "RTKC GNSS-SIM WORLD");
	fill_str(&rx.firmware, MH_VERSION);
	ge_combine_config ccfg;
	ge_combine_config_default(&ccfg);
	ccfg.update_interval_s = (double)ssr_interval;
	cp_stdrng rng;
	cp_stdrng_seed_from_u64(&rng, mh_sim_f64_as_u64(kv_num(o, no, "seed", 1.0)) + 1000u +
					  mh_sim_f64_as_u64(kv_num(o, no, "rcv_seed", 0.0)));
	mh_buf_reset(&line);
	mh_buf_putf(&line, "world %s : MSM7 à 1 Hz vers %s:%u, %zu flux SSR, 1005 décalée de [", mount, host,
		    (unsigned)port, nso);
	for (int q = 0; q < 3; q++) {
		if (q)
			mh_buf_puts(&line, ", ");
		f64_debug(offset_enu[q], &line);
	}
	mh_buf_puts(&line, "] m");
	eline("%s", line.data ? line.data : "");
	uint8_t crs_fr[GC_SERVICE_CRS_MAX_LEN + 6];
	size_t crs_len = 0;
	{
		uint8_t cp[GC_SERVICE_CRS_MAX_LEN];
		size_t cl = 0;
		if (gc_encode_service_crs("IGS20", 5, 0, cp, sizeof cp, &cl) != GC_OK ||
		    gc_encode_frame(cp, cl, crs_fr, sizeof crs_fr, &crs_len) != GC_OK) {
			snprintf(err, el, "memory allocation failed");
			goto fin;
		}
	}
	tick_t tk;
	tick_init(&tk);
	for (uint64_t n = 0;;) {
		tick_wait(&tk);
		ge_epoch now = ge_epoch_from_unix_utc((double)tk.utc_ms / 1000.0, nullptr);
		ge_epoch t = ge_epoch_new(now.sec, 0.0);
		mh_buf_reset(&out);
		bool ok = true;
		if (n % 60 == 0) {
			size_t added = 0;
			if (ge_sim_extend_nav(&w, t, &added) != GC_OK)
				ok = false;
		}
		uint8_t pl[GE_RTCM_MAX_PAYLOAD];
		size_t pn = 0;
		if (ok && n % 10 == 0)
			ok = gc_encode_1005(&pos, pl, sizeof pl, &pn) == GC_OK && put_frame(&out, pl, pn);
		if (ok && n % eph_every == 0) {
			ok = gc_encode_1033(&rx, pl, sizeof pl, &pn) == GC_OK && put_frame(&out, pl, pn);
			size_t total = 0;
			(void)ge_nav_store_sats(&w.nav, nullptr, 0, &total);
			gc_sat *sats = calloc(total + 1, sizeof *sats);
			if (!sats)
				ok = false;
			else
				(void)ge_nav_store_sats(&w.nav, sats, total, &total);
			for (size_t i = 0; ok && i < total; i++) {
				const ge_ephemeris *e;
				for (size_t k = 0; ok && (e = ge_nav_store_all(&w.nav, sats[i], k)) != nullptr; k++) {
					uint8_t ep2[GE_EPH_RTCM_MAX_LEN];
					size_t el2 = 0;
					int r = GC_NONE;
					if (!e->glonass && fabs(ge_epoch_diff(t, e->k.toe)) <= 4.0 * 3600.0)
						r = ge_eph_to_rtcm(&e->k, ep2, sizeof ep2, &el2);
					else if (e->glonass && fabs(ge_epoch_diff(t, e->g.toe)) <= 2700.0)
						r = ge_eph_to_rtcm_glonass(&e->g, ep2, sizeof ep2, &el2);
					if (r == GC_OK)
						ok = put_frame(&out, ep2, el2);
				}
			}
			free(sats);
		}
		ge_epoch_obs obs = {0};
		if (ok)
			ok = ge_sim_next_epoch(&w, t, &obs, nullptr) == GC_OK;
		size_t nsat = 0;
		if (ok) {
			keep_tracked(&obs, D_BASE);
			nsat = obs.n_sats;
			ge_payloads ps = {0};
			ok = ge_encode_msm7(&obs, 7, &ps) == GC_OK;
			for (size_t i = 0; ok && i < ps.n; i++)
				ok = put_frame(&out, ps.items[i].data, ps.items[i].len);
			ge_payloads_free(&ps);
		}
		ge_epoch_obs_free(&obs);
		if (!ok || mh_buf_failed(&out)) {
			snprintf(err, el, "memory allocation failed");
			goto fin;
		}
		if (mh_ntrip_source_send(base, (const uint8_t *)(out.data ? out.data : ""), out.len, err, el) < 0)
			goto fin;
		if (n % ssr_interval == 0) {
			uint8_t iod = (uint8_t)((n / 300) % 15 + 1);
			ge_ssr_messages msgs = {0};
			if (ge_sim_truth_ssr_messages(&w, t, &ccfg, iod, &msgs) != GC_OK) {
				snprintf(err, el, "memory allocation failed");
				goto fin;
			}
			bool crs = multiple(n, ssr_interval * 6);
			for (size_t q = 0; ok && q < nso; q++) {
				ssr_out *so = &outs[q];
				mh_buf_reset(&bytes);
				if (crs)
					mh_buf_put(&bytes, crs_fr, crs_len);
				for (size_t m = 0; ok && m < msgs.n; m++) {
					gc_ssr_message mm = msgs.v[m];
					gc_orbit_clock *copy = nullptr;
					if ((so->sigma_orbit_m > 0.0 || so->sigma_clock_m > 0.0 || so->clock_offset_m != 0.0) &&
					    mm.body.kind == GC_SSR_ORBIT_CLOCK && mm.body.n) {
						copy = malloc(mm.body.n * sizeof *copy);
						if (!copy) {
							ok = false;
							break;
						}
						memcpy(copy, mm.body.v.orbit_clock, mm.body.n * sizeof *copy);
						for (size_t i = 0; i < mm.body.n; i++) {
							double so_o = so->sigma_orbit_m, so_c = so->sigma_clock_m;
							gc_orbit_corr *orb = &copy[i].orbit;
							orb->radial += so_o > 0.0 ? cp_rng_standard_normal(&rng) * so_o : 0.0;
							orb->along += so_o > 0.0 ? cp_rng_standard_normal(&rng) * so_o : 0.0;
							orb->cross += so_o > 0.0 ? cp_rng_standard_normal(&rng) * so_o : 0.0;
							copy[i].clock.c0 +=
							    (so_c > 0.0 ? cp_rng_standard_normal(&rng) * so_c : 0.0) +
							    so->clock_offset_m;
						}
						mm.body.v.orbit_clock = copy;
					}
					gc_ssr_encoded enc = {0};
					if (gc_encode_ssr_igs_split(&mm, &enc) != GC_OK) {
						free(copy);
						ok = false;
						break;
					}
					free(copy);
					size_t np = gc_ssr_encoded_n_problems(&enc);
					for (size_t k = 0; k < np; k++) {
						char tx[512];
						gc_ssr_encode_error_format(gc_ssr_encoded_problem(&enc, k), tx, sizeof tx);
						eline("world %s : SSR écarté : %s", mount, tx);
					}
					size_t need = 0;
					for (size_t k = 0; k < enc.n_payloads; k++)
						need += enc.payload_lens[k] + 6;
					uint8_t *fr = malloc(need ? need : 1);
					size_t fl = 0;
					ok = fr && gc_ssr_encoded_frames(&enc, fr, need, &fl) == GC_OK;
					if (ok)
						mh_buf_put(&bytes, fr, fl);
					free(fr);
					gc_ssr_encoded_free(&enc);
				}
				if (!ok || mh_buf_failed(&bytes)) {
					ge_ssr_messages_free(&msgs);
					snprintf(err, el, "memory allocation failed");
					goto fin;
				}
				if (mh_ntrip_source_send(so->conn, (const uint8_t *)(bytes.data ? bytes.data : ""),
							 bytes.len, err, el) < 0) {
					ge_ssr_messages_free(&msgs);
					goto fin;
				}
			}
			ge_ssr_messages_free(&msgs);
		}
		n++;
		if (n % 60 == 0)
			eline("world %s : %" PRIu64 " époques, %zu satellites", mount, n, nsat);
	}
fin:
	if (base)
		mh_ntrip_close(base);
	for (size_t i = 0; outs && i < nso; i++) {
		if (outs[i].conn)
			mh_ntrip_close(outs[i].conn);
		free(outs[i].mount);
		free(outs[i].password);
	}
	free(outs);
	free(o);
	if (w_ok)
		ge_sim_world_free(&w);
	mh_buf_free(&out);
	mh_buf_free(&bytes);
	mh_buf_free(&line);
	return rc;
}

/* ---- caster factice (sim_flotte/faux_caster.rs) ---------------------------------------------- */

/* Neuf bases sur une grille de 0,25° autour d'Avignon (bases_demo). */
static void factice_base(size_t k, char montage[8], uint16_t *station, double *lat, double *lon)
{
	static const double LAT[3] = {43.70, 43.95, 44.20}, LON[3] = {4.45, 4.80, 5.15};
	size_t i = k / 3 % 3, j = k % 3;
	memcpy(montage, "BASE", 4);
	montage[4] = (char)('1' + i);
	montage[5] = (char)('1' + j);
	montage[6] = 0;
	*station = (uint16_t)(100 + 10 * (i + 1) + j + 1);
	*lat = LAT[i];
	*lon = LON[j];
}

/* Choix : 0..8 base fixe, 9 NEAR, 10 VBS. Station servie (identifiant, lat, lon) ; faux si NEAR
 * ou VBS sans position. */
static bool factice_servie(int choix, bool has_pos, double plat, double plon, uint16_t *st, double *lat,
			   double *lon)
{
	char m[8];
	if (choix < 9) {
		factice_base((size_t)choix, m, st, lat, lon);
		return true;
	}
	if (!has_pos)
		return false;
	if (choix == 9) {
		/* min_by(total_cmp) : le premier des plus petits */
		double best = 0.0;
		for (size_t k = 0; k < 9; k++) {
			uint16_t s;
			double la, lo;
			factice_base(k, m, &s, &la, &lo);
			double d = gc_haversine_km(plat, plon, la, lo);
			int64_t x, y;
			memcpy(&x, &d, 8);
			memcpy(&y, &best, 8);
			x ^= (int64_t)((uint64_t)(x >> 63) >> 1);
			y ^= (int64_t)((uint64_t)(y >> 63) >> 1);
			if (k == 0 || x < y) {
				best = d;
				*st = s;
				*lat = la;
				*lon = lo;
			}
		}
		return true;
	}
	double ri = round(plat / 0.05), rj = round(plon / 0.05);
	int64_t ti = isnan(ri) ? 0 : ri >= 9.2233720368547758e18 ? INT64_MAX : ri < -9.2233720368547758e18 ? INT64_MIN
														: (int64_t)ri;
	int64_t tj = isnan(rj) ? 0 : rj >= 9.2233720368547758e18 ? INT64_MAX : rj < -9.2233720368547758e18 ? INT64_MIN
														: (int64_t)rj;
	/* (ti * 31 + tj).rem_euclid(3000), en arithmétique enveloppée comme le Rust compilé en release */
	int64_t v = (int64_t)((uint64_t)ti * 31u + (uint64_t)tj);
	int64_t r = v % 3000;
	if (r < 0)
		r += 3000;
	*st = (uint16_t)(1000 + r);
	*lat = (double)ti * 0.05;
	*lon = (double)tj * 0.05;
	return true;
}

/* trames(station, lat, lon) : 1005 et MSM4 GPS vide datée de la dernière seconde entière. */
static bool factice_trames(uint16_t station, double lat, double lon, mh_buf *out)
{
	gc_ecef p = gc_llh_to_ecef((gc_llh){lat, lon, 100.0});
	gc_station_position pos = {.msg_type = 1005, .station_id = station, .gps = true, .x = p.x, .y = p.y, .z = p.z};
	uint8_t pl[GC_1005_MAX_LEN];
	size_t pn = 0;
	if (gc_encode_1005(&pos, pl, sizeof pl, &pn) != GC_OK || !put_frame(out, pl, pn))
		return false;
	uint64_t tow = (uint64_t)(gc_gps_tow_ms(gc_now_unix_ms()) / 1000 * 1000);
	uint8_t m[32];
	gc_bitwriter w;
	gc_bw_init(&w, m, sizeof m);
	gc_bw_u(&w, 1074, 12);
	gc_bw_u(&w, station, 12);
	gc_bw_u(&w, tow, 30);
	gc_bw_u(&w, 0, 1 + 3 + 7 + 2 + 2 + 1 + 3);
	gc_bw_u(&w, 0, 64);
	gc_bw_u(&w, 0, 32);
	return put_frame(out, m, gc_bw_len_bytes(&w));
}

typedef struct {
	atomic_uint_least64_t connexions, refus, actives, gga, octets;
} factice_stats;

static int64_t factice_periode_ms = 1000;

static void factice_gga(const char *p, size_t n, bool *has_pos, double *lat, double *lon, bool compte,
			factice_stats *st)
{
	mh_buf l;
	mh_buf_init(&l, 1 << 20);
	mh_utf8_lossy(p, n, &l);
	size_t a, len;
	const char *s = l.data ? l.data : "";
	mh_trim_unicode(s, l.len, &a, &len);
	gc_gga g;
	if (gc_parse_gga(s + a, len, &g) == GC_OK) {
		if (compte)
			atomic_fetch_add(&st->gga, 1);
		*has_pos = true;
		*lat = g.lat;
		*lon = g.lon;
	} else if (!compte) {
		*has_pos = false; /* en-tête Ntrip-GGA illisible : plus de position */
	}
	mh_buf_free(&l);
}

/* servir(sock) : une connexion jusqu'à sa fin (ou l'arrêt). */
static void factice_servir(int fd, factice_stats *st)
{
	mh_buf acc, ent, o;
	mh_buf_init(&acc, 1 << 20);
	mh_buf_init(&ent, 1 << 20);
	mh_buf_init(&o, 1 << 20);
	uint8_t tmp[512];
	size_t fin = 0;
	for (;;) {
		if (attendre(fd, -1) < 0)
			goto out;
		ssize_t k = recv(fd, tmp, sizeof tmp, 0);
		if (k < 0 && errno == EINTR)
			continue;
		if (k <= 0)
			goto out;
		mh_buf_put(&acc, tmp, (size_t)k);
		if (mh_buf_failed(&acc))
			goto out;
		/* acc.windows(4).position(|w| w == b"\r\n\r\n") */
		bool vu = false;
		for (size_t q = 0; q + 4 <= acc.len; q++)
			if (!memcmp(acc.data + q, "\r\n\r\n", 4)) {
				fin = q;
				vu = true;
				break;
			}
		if (vu)
			break;
		if (acc.len > 8192)
			goto out;
	}
	mh_utf8_lossy(acc.data, fin, &ent);
	const char *h = ent.data ? ent.data : "";
	size_t hn = ent.len;
	/* reste : après l'en-tête */
	mh_buf reste;
	mh_buf_init(&reste, 1 << 20);
	mh_buf_put(&reste, acc.data + fin + 4, acc.len - fin - 4);
	/* entete.lines() */
	size_t i = 0;
	char *chemin = nullptr;
	size_t chemin_n = 0;
	bool v2 = false, has_auth = false, has_pos = false;
	char *auth = nullptr;
	size_t auth_n = 0;
	double plat = 0.0, plon = 0.0;
	bool premiere = true;
	while (i < hn) {
		const char *nl = memchr(h + i, '\n', hn - i);
		size_t e = nl ? (size_t)(nl - h) : hn, ll = e - i;
		if (ll > 0 && h[i + ll - 1] == '\r')
			ll--;
		const char *L = h + i;
		if (premiere) {
			premiere = false;
			size_t pos = 0, ws, wl, k = 0;
			while (mh_next_word(L, ll, &pos, &ws, &wl))
				if (k++ == 1) {
					/* gardé avec sa longueur : il peut contenir des octets nuls */
					chemin = malloc(wl + 1);
					if (chemin) {
						memcpy(chemin, L + ws, wl);
						chemin[wl] = 0;
						chemin_n = wl;
					}
					break;
				}
		} else {
			const char *c = memchr(L, ':', ll);
			if (c) {
				size_t ka, kl, va, vl;
				mh_trim_unicode(L, (size_t)(c - L), &ka, &kl);
				const char *v = c + 1;
				size_t vn = ll - (size_t)(c - L) - 1;
				mh_trim_unicode(v, vn, &va, &vl);
				char key[16];
				if (kl < sizeof key) {
					for (size_t q = 0; q < kl; q++) {
						char ch = L[ka + q];
						key[q] = ch >= 'A' && ch <= 'Z' ? (char)(ch - 'A' + 'a') : ch;
					}
					key[kl] = 0;
					if (!strcmp(key, "ntrip-version"))
						v2 = true;
					else if (!strcmp(key, "authorization")) {
						free(auth);
						auth = malloc(vl + 1);
						has_auth = auth != nullptr;
						if (auth) {
							memcpy(auth, v + va, vl);
							auth[vl] = 0;
							auth_n = vl;
						}
					} else if (!strcmp(key, "ntrip-gga"))
						factice_gga(v + va, vl, &has_pos, &plat, &plon, false, st);
				}
			}
		}
		i = nl ? e + 1 : hn;
	}
	if (!chemin) {
		chemin = strdup("/");
		chemin_n = 1;
	}
	const char *m = chemin ? chemin : "";
	size_t mn = chemin ? chemin_n : 0;
	while (mn && *m == '/') {
		m++;
		mn--;
	}
	char err[128];
	int choix = -1;
	if (mn == 0) {
		mh_buf_puts(&o, "SOURCETABLE 200 OK\r\n\r\n");
		for (size_t k = 0; k < 9; k++) {
			char bm[8];
			uint16_t s;
			double la, lo;
			factice_base(k, bm, &s, &la, &lo);
			mh_buf_putf(&o, "STR;%s;%s;RTCM 3.3;1005(1),1074(1);2;GPS;FAUX;FRA;%.2f;%.2f;0;0;faux;none;B;N;500;\r\n",
				    bm, bm, la, lo);
		}
		mh_buf_puts(&o, "ENDSOURCETABLE\r\n");
		(void)write_all(fd, o.data, o.len, err, sizeof err);
		goto fin_entete;
	}
	/* « Basic » + base64("centipede:centipede") */
	static const char ATTENDU[] = "Basic Y2VudGlwZWRlOmNlbnRpcGVkZQ==";
	if (!has_auth || auth_n != sizeof ATTENDU - 1 || memcmp(auth, ATTENDU, auth_n)) {
		atomic_fetch_add(&st->refus, 1);
		static const char R[] = "HTTP/1.1 401 Unauthorized\r\nContent-Length: 0\r\n\r\n";
		(void)write_all(fd, R, sizeof R - 1, err, sizeof err);
		goto fin_entete;
	}
	if (mn == 4 && !memcmp(m, "NEAR", 4))
		choix = 9;
	else if (mn == 3 && !memcmp(m, "VBS", 3))
		choix = 10;
	else
		for (size_t k = 0; k < 9; k++) {
			char bm[8];
			uint16_t s;
			double la, lo;
			factice_base(k, bm, &s, &la, &lo);
			if (mn == strlen(bm) && !memcmp(m, bm, mn)) {
				choix = (int)k;
				break;
			}
		}
	if (choix < 0) {
		atomic_fetch_add(&st->refus, 1);
		static const char R[] = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n";
		(void)write_all(fd, R, sizeof R - 1, err, sizeof err);
		goto fin_entete;
	}
	static const char OK2[] =
	    "HTTP/1.1 200 OK\r\nNtrip-Version: Ntrip/2.0\r\nContent-Type: gnss/data\r\nTransfer-Encoding: chunked\r\n\r\n";
	static const char OK1[] = "ICY 200 OK\r\n\r\n";
	if (write_all(fd, v2 ? OK2 : OK1, v2 ? sizeof OK2 - 1 : sizeof OK1 - 1, err, sizeof err) < 0)
		goto fin_entete;
	atomic_fetch_add(&st->actives, 1);
	int64_t periode = factice_periode_ms < 10 ? 10 : factice_periode_ms;
	int64_t prochain = mono_ms(); /* interval : premier tour immédiat */
	for (;;) {
		/* lignes GGA reçues (la dernière position lisible) */
		for (;;) {
			const char *nl = reste.len ? memchr(reste.data, '\n', reste.len) : nullptr;
			if (!nl)
				break;
			size_t k = (size_t)(nl - reste.data);
			factice_gga(reste.data, k, &has_pos, &plat, &plon, true, st);
			memmove(reste.data, reste.data + k + 1, reste.len - k - 1);
			reste.len -= k + 1;
		}
		if (reste.len > 1024)
			mh_buf_reset(&reste);
		int64_t now = mono_ms();
		if (now >= prochain) {
			/* MissedTickBehavior::Delay : en retard, la suivante une période après maintenant */
			prochain = (now > prochain ? now : prochain) + periode;
			uint16_t s = 0;
			double la = 0.0, lo = 0.0;
			if (!factice_servie(choix, has_pos, plat, plon, &s, &la, &lo))
				continue;
			mh_buf_reset(&o);
			if (!factice_trames(s, la, lo, &o))
				break;
			atomic_fetch_add(&st->octets, o.len);
			int r;
			if (v2) {
				char hx[24];
				int hl = snprintf(hx, sizeof hx, "%zX\r\n", o.len);
				mh_buf c;
				mh_buf_init(&c, 1 << 20);
				mh_buf_put(&c, hx, (size_t)hl);
				mh_buf_put(&c, o.data, o.len);
				mh_buf_puts(&c, "\r\n");
				r = mh_buf_failed(&c) ? -1 : write_all(fd, c.data, c.len, err, sizeof err);
				mh_buf_free(&c);
			} else {
				r = write_all(fd, o.data, o.len, err, sizeof err);
			}
			if (r < 0)
				break;
			continue;
		}
		int64_t d = prochain - now;
		int w = attendre(fd, d > 1000 ? 1000 : (int)d);
		if (w < 0)
			break;
		if (w == 0)
			continue;
		ssize_t k = recv(fd, tmp, sizeof tmp, 0);
		if (k < 0 && errno == EINTR)
			continue;
		if (k <= 0)
			break;
		mh_buf_put(&reste, tmp, (size_t)k);
		if (mh_buf_failed(&reste))
			break;
	}
	atomic_fetch_sub(&st->actives, 1);
fin_entete:
	free(chemin);
	free(auth);
	mh_buf_free(&reste);
out:
	mh_buf_free(&acc);
	mh_buf_free(&ent);
	mh_buf_free(&o);
}

int mh_sim_factice_session(int fd, int64_t periode_ms)
{
	factice_stats st = {0};
	factice_periode_ms = periode_ms;
	factice_servir(fd, &st);
	return (int)st.refus;
}

typedef struct factice_cnx_s {
	int fd;
	factice_stats *st;
	pthread_t th;
	atomic_bool fini;
	struct factice_cnx_s *next;
} factice_cnx;

static void *factice_fil(void *arg)
{
	factice_cnx *c = arg;
	factice_servir(c->fd, c->st);
	shutdown(c->fd, SHUT_RDWR);
	c->fini = true;
	return nullptr;
}

typedef struct {
	int l;
	factice_stats *st;
	pthread_mutex_t mu;
	factice_cnx *cnx;
} factice_ecoute;

static void factice_ramasser(factice_ecoute *e, bool tous)
{
	pthread_mutex_lock(&e->mu);
	factice_cnx *finis = nullptr;
	for (factice_cnx **pp = &e->cnx; *pp;) {
		factice_cnx *c = *pp;
		if (c->fini || tous) {
			*pp = c->next;
			c->next = finis;
			finis = c;
		} else {
			pp = &c->next;
		}
	}
	pthread_mutex_unlock(&e->mu);
	while (finis) {
		factice_cnx *c = finis;
		finis = c->next;
		pthread_join(c->th, nullptr);
		close(c->fd);
		free(c);
	}
}

static void *factice_accepter(void *arg)
{
	factice_ecoute *e = arg;
	for (;;) {
		factice_ramasser(e, false);
		int w = attendre(e->l, 1000);
		if (w < 0)
			break;
		if (w == 0)
			continue;
		int fd = accept_cloexec(e->l, nullptr, nullptr);
		if (fd < 0) {
			if (errno == EAGAIN || errno == EINTR)
				continue;
			/* accept en erreur : 50 ms puis on recommence */
			if (attendre(-1, 50) < 0)
				break;
			continue;
		}
		atomic_fetch_add(&e->st->connexions, 1);
		factice_cnx *c = calloc(1, sizeof *c);
		if (!c) {
			close(fd);
			continue;
		}
		c->fd = fd;
		c->st = e->st;
		pthread_mutex_lock(&e->mu);
		if (pthread_create(&c->th, nullptr, factice_fil, c)) {
			pthread_mutex_unlock(&e->mu);
			close(fd);
			free(c);
			continue;
		}
		c->next = e->cnx;
		e->cnx = c;
		pthread_mutex_unlock(&e->mu);
	}
	return nullptr;
}

int mh_sim_caster_factice(const char *adresse, char *err, size_t el)
{
	factice_stats st = {0};
	factice_ecoute e = {.l = -1, .st = &st, .mu = PTHREAD_MUTEX_INITIALIZER};
	if (bind_str(adresse, &e.l, err, el) < 0)
		return -1;
	struct sockaddr_storage sa;
	socklen_t sl = sizeof sa;
	if (getsockname(e.l, (struct sockaddr *)&sa, &sl) < 0) {
		mh_cli_ioerr(errno, err, el);
		close(e.l);
		return -1;
	}
	if (arret_installer(err, el) < 0) {
		close(e.l);
		return -1;
	}
	(void)fcntl(e.l, F_SETFL, O_NONBLOCK);
	char nom[80];
	peer_name(&sa, nom, sizeof nom);
	eline("caster factice sur %s (centipede/centipede ; NEAR, VBS, BASE11…BASE33)", nom);
	pthread_t ath;
	if (pthread_create(&ath, nullptr, factice_accepter, &e)) {
		snprintf(err, el, "memory allocation failed");
		close(e.l);
		return -1;
	}
	for (;;) {
		/* tokio::time::sleep(10 s), puis les compteurs */
		int64_t fin = mono_ms() + 10'000;
		bool stop = false;
		for (;;) {
			int64_t d = fin - mono_ms();
			if (d <= 0)
				break;
			if (attendre(-1, d > 1000 ? 1000 : (int)d) < 0) {
				stop = true;
				break;
			}
		}
		if (stop)
			break;
		eline("caster factice : %" PRIu64 " actives, %" PRIu64 " connexions, %" PRIu64 " refus, %" PRIu64
		      " GGA, %" PRIu64 " octets",
		      (uint64_t)st.actives, (uint64_t)st.connexions, (uint64_t)st.refus, (uint64_t)st.gga,
		      (uint64_t)st.octets);
	}
	/* SIGTERM : fil d'acceptation attendu, connexions coupées, fils attendus, tout libéré. */
	pthread_join(ath, nullptr);
	pthread_mutex_lock(&e.mu);
	for (factice_cnx *c = e.cnx; c; c = c->next)
		shutdown(c->fd, SHUT_RDWR);
	pthread_mutex_unlock(&e.mu);
	factice_ramasser(&e, true);
	close(e.l);
	arret_final();
}
