/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Horloge à pas fixes pour comparer les commandes réseau de gnss-sim (LD_PRELOAD, des deux côtés :
 * oracle Rust et programme C ; tools/compare_gnss_sim_net.py). Outil d'essai seulement.
 *
 * Tant que MH_HORLOGE_DEPART_MS contient un nombre de millisecondes depuis 1970 :
 *   - l'heure (CLOCK_REALTIME…, timespec_get, gettimeofday, time) vaut DEPART + e, et les horloges monotones
 *     (CLOCK_MONOTONIC…, CLOCK_BOOTTIME) leur origine réelle + e ;
 *   - e est figé à 0 jusqu'au premier connect() ou listen() du programme (le temps de mise en
 *     route, construction du monde simulé comprise, ne compte pas), puis suit le temps écoulé,
 *     arrondi par défaut à MH_HORLOGE_PAS_MS (1 000 par défaut).
 * Les attentes (tokio, libevent, nanosleep) restent réelles : un programme qui attend une seconde
 * se réveille juste après un pas et lit une heure entière, la même des deux côtés.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

typedef int (*clock_fn)(clockid_t, struct timespec *);

static clock_fn vrai_clock(void)
{
	static clock_fn f;
	if (!f) {
		void *p = dlsym(RTLD_NEXT, "clock_gettime");
		memcpy(&f, &p, sizeof f); /* POSIX : un pointeur de dlsym vaut une fonction */
	}
	return f;
}

static long long reel_mono_ns(void)
{
	struct timespec t = {0, 0};
	clock_fn f = vrai_clock();
	if (f)
		f(CLOCK_MONOTONIC, &t);
	return (long long)t.tv_sec * 1000000000LL + t.tv_nsec;
}

static _Atomic long long depart_mono = -1; /* -1 : horloge figée */
static long long origine_mono;             /* origine des horloges monotones rendues */

static bool actif(long long *depart_ms, long long *pas_ns)
{
	const char *v = getenv("MH_HORLOGE_DEPART_MS");
	if (!v || !*v)
		return false;
	char *end;
	*depart_ms = strtoll(v, &end, 10);
	if (*end)
		return false;
	const char *p = getenv("MH_HORLOGE_PAS_MS");
	long long pas = p && *p ? strtoll(p, nullptr, 10) : 1000;
	*pas_ns = (pas > 0 ? pas : 1000) * 1000000LL;
	return true;
}

__attribute__((constructor)) static void init(void) { origine_mono = reel_mono_ns(); }

static void demarrer(void)
{
	long long attendu = -1;
	atomic_compare_exchange_strong(&depart_mono, &attendu, reel_mono_ns());
}

/* Temps écoulé rendu (ns, multiple du pas). */
static long long ecoule(long long pas_ns)
{
	long long d = atomic_load(&depart_mono);
	if (d < 0)
		return 0;
	long long e = reel_mono_ns() - d;
	return e < 0 ? 0 : e / pas_ns * pas_ns;
}

static void en_ts(long long ns, struct timespec *ts)
{
	ts->tv_sec = (time_t)(ns / 1000000000LL);
	ts->tv_nsec = (long)(ns % 1000000000LL);
}

int clock_gettime(clockid_t clk, struct timespec *ts)
{
	long long depart_ms, pas_ns;
	if (actif(&depart_ms, &pas_ns)) {
		if (clk == CLOCK_REALTIME || clk == CLOCK_REALTIME_COARSE) {
			en_ts(depart_ms * 1000000LL + ecoule(pas_ns), ts);
			return 0;
		}
		if (clk == CLOCK_MONOTONIC || clk == CLOCK_MONOTONIC_COARSE || clk == CLOCK_MONOTONIC_RAW ||
		    clk == CLOCK_BOOTTIME) {
			en_ts(origine_mono + ecoule(pas_ns), ts);
			return 0;
		}
	}
	clock_fn f = vrai_clock();
	return f ? f(clk, ts) : -1;
}

int gettimeofday(struct timeval *restrict tv, void *restrict tz)
{
	(void)tz;
	struct timespec t;
	if (clock_gettime(CLOCK_REALTIME, &t))
		return -1;
	tv->tv_sec = t.tv_sec;
	tv->tv_usec = t.tv_nsec / 1000;
	return 0;
}

int timespec_get(struct timespec *ts, int base)
{
	if (base != TIME_UTC || clock_gettime(CLOCK_REALTIME, ts))
		return 0;
	return base;
}

time_t time(time_t *out)
{
	struct timespec t;
	if (clock_gettime(CLOCK_REALTIME, &t))
		return (time_t)-1;
	if (out)
		*out = t.tv_sec;
	return t.tv_sec;
}

/* <sys/socket.h> n'est pas inclus : avec _GNU_SOURCE, glibc y déclare connect avec une union
 * transparente. socklen_t est un entier non signé de 32 bits. */
struct sockaddr;
int connect(int fd, const struct sockaddr *a, unsigned int al);
int listen(int fd, int backlog);

int connect(int fd, const struct sockaddr *a, unsigned int al)
{
	static int (*f)(int, const struct sockaddr *, unsigned int);
	if (!f) {
		void *p = dlsym(RTLD_NEXT, "connect");
		memcpy(&f, &p, sizeof f);
	}
	demarrer();
	return f ? f(fd, a, al) : -1;
}

int listen(int fd, int backlog)
{
	static int (*f)(int, int);
	if (!f) {
		void *p = dlsym(RTLD_NEXT, "listen");
		memcpy(&f, &p, sizeof f);
	}
	demarrer();
	return f ? f(fd, backlog) : -1;
}
