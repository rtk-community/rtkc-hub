/* Travaux détachés : voir fond.h. */
#include "fond.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>

#include "log.h"

#include "mh_common.h"

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static unsigned running;
static atomic_bool arret;

struct travail {
	mh_app *app;
	mh_fond_fn fn;
	void *arg;
	void (*liberer)(void *);
};

static void *main_travail(void *p)
{
	struct travail *t = p;
	t->fn(t->app, t->arg);
	if (t->liberer)
		t->liberer(t->arg);
	free(t);
	pthread_mutex_lock(&mu);
	running--;
	pthread_cond_broadcast(&cv);
	pthread_mutex_unlock(&mu);
	return nullptr;
}

int mh_fond_lancer(mh_app *app, mh_fond_fn fn, void *arg, void (*liberer)(void *))
{
	struct travail *t = malloc(sizeof *t);
	pthread_attr_t at;
	bool attr = false;
	if (!t)
		goto fail;
	*t = (struct travail){app, fn, arg, liberer};
	if (pthread_attr_init(&at) != 0)
		goto fail;
	attr = true;
	if (pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED) != 0)
		goto fail;
	pthread_mutex_lock(&mu);
	running++;
	pthread_mutex_unlock(&mu);
	pthread_t th;
	if (pthread_create(&th, &at, main_travail, t) != 0) {
		pthread_mutex_lock(&mu);
		running--;
		pthread_mutex_unlock(&mu);
		goto fail;
	}
	pthread_attr_destroy(&at);
	return 0;
fail:
	if (attr)
		pthread_attr_destroy(&at);
	free(t);
	if (liberer)
		liberer(arg);
	mh_error("travail de fond non lancé");
	return -1;
}

void mh_fond_demander_arret(void)
{
	atomic_store(&arret, true);
}

bool mh_fond_arret_demande(void)
{
	return atomic_load(&arret);
}

void mh_fond_attendre(void)
{
	mh_fond_demander_arret();
	pthread_mutex_lock(&mu);
	while (running)
		pthread_cond_wait(&cv, &mu);
	pthread_mutex_unlock(&mu);
}
