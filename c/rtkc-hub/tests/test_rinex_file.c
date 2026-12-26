/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <unistd.h>
#include "fond.h"
#include "log.h"
#include "db.h"

static _Atomic bool arret;
static pthread_mutex_t porte = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static unsigned entres, prets;
static bool relacher;
static _Thread_local bool passe;

static void signaler(void)
{
	if (!passe) {
		passe = true;
		entres++;
		pthread_cond_broadcast(&cv);
	}
}

static int prendre_place(pthread_mutex_t *mutex)
{
	pthread_mutex_lock(&porte);
	signaler();
	pthread_mutex_unlock(&porte);
	return pthread_mutex_lock(mutex);
}

static inline mh_db *emprunter(void)
{
	pthread_mutex_lock(&porte);
	signaler();
	prets++;
	pthread_cond_broadcast(&cv);
	while (!relacher)
		pthread_cond_wait(&cv, &porte);
	pthread_mutex_unlock(&porte);
	return nullptr;
}

#undef mh_warn
#define mh_warn(...) ((void)0)
#define pthread_mutex_lock prendre_place
#define mh_db_acquire(p, ms) ((void)(p), (void)(ms), emprunter())
#define mh_fond_arret_demande() atomic_load(&arret)
#include "../src/routes_rover_rinex.c"
#undef pthread_mutex_lock

static void *calcul(void *arg)
{
	run_job(arg, "exemple");
	return nullptr;
}

int main(void)
{
	(void)prendre_place;
	static mh_app app;
	alarm(15);
	pthread_t th[12];
	for (int i = 0; i < 12; i++)
		assert(!pthread_create(&th[i], nullptr, calcul, &app));
	pthread_mutex_lock(&porte);
	while (entres < 12 || !prets)
		pthread_cond_wait(&cv, &porte);
	assert(prets == 1);
	atomic_store(&arret, true);
	relacher = true;
	pthread_cond_broadcast(&cv);
	pthread_mutex_unlock(&porte);
	for (int i = 0; i < 12; i++)
		assert(!pthread_join(th[i], nullptr));
	assert(prets == 1);
	atomic_store(&arret, false);
	run_job(&app, "nouveau");
	assert(prets == 2);
	alarm(0);
	return 0;
}
