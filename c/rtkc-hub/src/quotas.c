#include "quotas.h"

#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "mh_common.h"

#define BUCKETS 4096

typedef struct entry {
	char *key;
	/* Lockout */
	uint32_t failures;
	double last;
	double locked_until; /* < 0 : aucun */
	/* Limiter */
	double tokens;
	struct entry *next;
} entry;

struct mh_counter {
	pthread_mutex_t mu;
	entry *b[BUCKETS];
	size_t n;
	size_t max;
	double nettoye; /* dernier balayage complet (limiteur) */
};

static mh_counter *counters[5];
static pthread_once_t once = PTHREAD_ONCE_INIT;

static mh_counter *make(size_t max)
{
	mh_counter *c = calloc(1, sizeof *c);
	if (!c)
		abort(); /* au démarrage seulement : sans compteurs, pas de garde contre les essais */
	pthread_mutex_init(&c->mu, nullptr);
	c->max = max;
	return c;
}

static void init(void)
{
	counters[0] = make(20000);
	counters[1] = make(20000);
	counters[2] = make(100000);
	counters[3] = make(100000);
	counters[4] = make(100000);
}

mh_counter *mh_logins(void)
{
	pthread_once(&once, init);
	return counters[0];
}

mh_counter *mh_resets(void)
{
	pthread_once(&once, init);
	return counters[1];
}

mh_counter *mh_limiter(void)
{
	pthread_once(&once, init);
	return counters[2];
}

mh_counter *mh_station_limiter(void)
{
	pthread_once(&once, init);
	return counters[4];
}

mh_counter *mh_code_limiter(void)
{
	pthread_once(&once, init);
	return counters[3];
}

static void clear_where(mh_counter *c, double now, double older_than, bool all)
{
	for (size_t i = 0; i < BUCKETS; i++) {
		entry **pp = &c->b[i];
		while (*pp) {
			entry *e = *pp;
			if (all || now - e->last >= older_than) {
				*pp = e->next;
				free(e->key);
				free(e);
				c->n--;
			} else {
				pp = &e->next;
			}
		}
	}
}

/* Table des verrouillages pleine : on retire les clés qui ne sont pas verrouillées en ce moment.
 * Les verrouillages en cours restent : remplir la table ne doit pas les lever. */
static void clear_unlocked(mh_counter *c, double now)
{
	for (size_t i = 0; i < BUCKETS; i++) {
		entry **pp = &c->b[i];
		while (*pp) {
			entry *e = *pp;
			if (e->locked_until >= 0 && e->locked_until > now) {
				pp = &e->next;
			} else {
				*pp = e->next;
				free(e->key);
				free(e);
				c->n--;
			}
		}
	}
}

void mh_counters_free(void)
{
	for (size_t k = 0; k < 5; k++)
		if (counters[k]) {
			clear_where(counters[k], 0, 0, true);
			pthread_mutex_destroy(&counters[k]->mu);
			free(counters[k]);
			counters[k] = nullptr;
		}
}

double mh_now_s(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

static size_t hash(const char *s)
{
	uint64_t h = 1469598103934665603ULL;
	for (; *s; s++)
		h = (h ^ (unsigned char)*s) * 1099511628211ULL;
	return (size_t)(h % BUCKETS);
}

static entry *find(mh_counter *c, const char *key)
{
	for (entry *e = c->b[hash(key)]; e; e = e->next)
		if (!strcmp(e->key, key))
			return e;
	return nullptr;
}

static entry *insert(mh_counter *c, const char *key, double now, double tokens)
{
	entry *e = calloc(1, sizeof *e);
	if (!e)
		return nullptr;
	e->key = strdup(key);
	if (!e->key) {
		free(e);
		return nullptr;
	}
	e->last = now;
	e->locked_until = -1;
	e->tokens = tokens;
	size_t h = hash(key);
	e->next = c->b[h];
	c->b[h] = e;
	c->n++;
	return e;
}

uint64_t mh_lockout_locked(mh_counter *l, const char *key, double now)
{
	pthread_mutex_lock(&l->mu);
	entry *e = find(l, key);
	uint64_t r = 0;
	if (e && e->locked_until >= 0 && e->locked_until > now) {
		r = (uint64_t)(e->locked_until - now); /* as_secs : tronqué */
		if (r < 1)
			r = 1;
	}
	pthread_mutex_unlock(&l->mu);
	return r;
}

uint64_t mh_lockout_fail(mh_counter *l, const char *key, double now)
{
	uint64_t r = 0;
	pthread_mutex_lock(&l->mu);
	if (l->n >= l->max) {
		clear_where(l, now, 3600, false);
		if (l->n >= l->max)
			clear_unlocked(l, now);
	}
	entry *e = find(l, key);
	if (!e)
		e = insert(l, key, now, 0);
	if (!e) {
		/* Mémoire épuisée : on refuse comme si la clé était verrouillée au plus long. */
		pthread_mutex_unlock(&l->mu);
		return 900;
	}
	if (now - e->last >= 3600)
		e->failures = 0;
	e->failures++;
	e->last = now;
	if (e->failures > 5) {
		uint32_t n = e->failures - 5 - 1;
		if (n > 10)
			n = 10;
		uint64_t secs = (uint64_t)30 << n;
		if (secs > 900)
			secs = 900;
		e->locked_until = now + (double)secs;
		r = secs;
	}
	pthread_mutex_unlock(&l->mu);
	return r;
}

uint64_t mh_lockout_fail_fixe(mh_counter *l, const char *key, double now, uint32_t seuil, uint64_t duree)
{
	uint64_t r = 0;
	pthread_mutex_lock(&l->mu);
	if (l->n >= l->max) {
		clear_where(l, now, 3600, false);
		if (l->n >= l->max)
			clear_unlocked(l, now);
	}
	entry *e = find(l, key);
	if (!e)
		e = insert(l, key, now, 0);
	if (!e) {
		pthread_mutex_unlock(&l->mu);
		return duree;
	}
	if (now - e->last >= 3600)
		e->failures = 0;
	e->failures++;
	e->last = now;
	if (e->failures >= seuil) {
		e->locked_until = now + (double)duree;
		e->failures = 0; /* après le verrou, de nouveau `seuil` essais */
		r = duree;
	}
	pthread_mutex_unlock(&l->mu);
	return r;
}

void mh_lockout_success(mh_counter *l, const char *key)
{
	pthread_mutex_lock(&l->mu);
	entry **pp = &l->b[hash(key)];
	while (*pp) {
		if (!strcmp((*pp)->key, key)) {
			entry *e = *pp;
			*pp = e->next;
			free(e->key);
			free(e);
			l->n--;
			break;
		}
		pp = &(*pp)->next;
	}
	pthread_mutex_unlock(&l->mu);
}

uint64_t mh_limiter_check(mh_counter *l, const char *key, double per_min, double now)
{
	return mh_limiter_check_rate(l, key, per_min, per_min / 60.0, now);
}

uint64_t mh_limiter_check_per_hour(mh_counter *l, const char *key, double per_hour, double now)
{
	return mh_limiter_check_rate(l, key, per_hour, per_hour / 3600.0, now);
}

uint64_t mh_limiter_check_rate(mh_counter *l, const char *key, double per_min, double rate, double now)
{
	uint64_t r = 0;
	pthread_mutex_lock(&l->mu);
	/* Table pleine : un balayage complet toutes les 10 s au plus (il se fait sous le verrou
	 * commun à tous les fils), et une clé nouvelle est refusée au-delà de quatre fois le plafond :
	 * la table ne grandit plus sans borne sous un afflux de clés distinctes. */
	if (l->n > l->max && now - l->nettoye >= 10.0) {
		clear_where(l, now, 7200, false);
		l->nettoye = now;
	}
	entry *e = find(l, key);
	if (!e && l->n <= 4 * l->max)
		e = insert(l, key, now, per_min);
	if (!e) {
		pthread_mutex_unlock(&l->mu);
		return 60;
	}
	double elapsed = now - e->last;
	e->tokens = fmin(e->tokens + elapsed * rate, per_min);
	e->last = now;
	if (e->tokens >= 1.0) {
		e->tokens -= 1.0;
	} else {
		double w = ceil((1.0 - e->tokens) / rate);
		r = w < 1.0 ? 1 : (uint64_t)w;
	}
	pthread_mutex_unlock(&l->mu);
	return r;
}
