/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Instrumentation limitée à cet exécutable. Le programme livré ne change pas. */
#include <assert.h>
#include <errno.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include "attentes.h"

static mh_attente mesure;
static pthread_mutex_t porte = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static bool bloque;

static int observer(pthread_mutex_t *mu)
{
	mh_entree(&mesure);
	uint64_t debut = mh_attentes_us();
	int r = pthread_mutex_trylock(mu);
	if (r == EBUSY) {
		pthread_mutex_lock(&porte);
		bloque = true;
		pthread_cond_signal(&cv);
		pthread_mutex_unlock(&porte);
		r = pthread_mutex_lock(mu);
	}
	mh_sortie(&mesure, debut, mh_attentes_us());
	return r;
}

#define pthread_mutex_lock observer
#ifdef ESSAI_SSR
#include "../src/ssr_service.c"
static mh_ssr_task essai;
#define MUTEX_TEST essai.mu_status
#define NOM_TEST "SSR mu_status"
static void appel(void)
{
	char texte[16];
	mh_ssr_task_status(&essai, texte);
	assert(!strcmp(texte, "ok"));
}
#else
#include "../src/ppp_live.c"
static mh_live essai;
#define MUTEX_TEST essai.mu_run
#define NOM_TEST "PPP mu_run"
static void appel(void)
{
	thread_end(&essai);
}
#endif
#undef pthread_mutex_lock

static void *lire_verrou(void *arg)
{
	(void)arg;
	appel();
	return nullptr;
}

int main(void)
{
	assert(!pthread_mutex_init(&MUTEX_TEST, nullptr));
#ifdef ESSAI_SSR
	memcpy(essai.status, "ok", 3);
#else
	assert(!pthread_cond_init(&essai.cv_run, nullptr));
	essai.running = 2;
#endif
	appel();
	assert(!bloque && mesure.termines == 1);
	uint64_t libre = mesure.total_us;
	assert(!pthread_mutex_lock(&MUTEX_TEST));
	pthread_t th;
	assert(!pthread_create(&th, nullptr, lire_verrou, nullptr));
	pthread_mutex_lock(&porte);
	while (!bloque)
		pthread_cond_wait(&cv, &porte);
	pthread_mutex_unlock(&porte);
	assert(mesure.en_cours == 1 && mesure.termines == 1);
	assert(!pthread_mutex_unlock(&MUTEX_TEST));
	assert(!pthread_join(th, nullptr));
	assert(!mesure.en_cours && mesure.termines == 2 && !mesure.sans_duree);
#ifndef ESSAI_SSR
	assert(!essai.running);
	pthread_cond_destroy(&essai.cv_run);
#endif
	pthread_mutex_destroy(&MUTEX_TEST);
	printf("%s, essai exploratoire, libre=%" PRIu64 " us, attente imposée=%" PRIu64 " us\n",
	       NOM_TEST, libre, atomic_load(&mesure.total_us) - libre);
	return 0;
}
