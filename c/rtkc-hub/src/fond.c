/* Travaux détachés : voir fond.h. */
#include "fond.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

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

/* Seuls les calculs différables empruntent cette file. Une publication
 * de droits ou une sonde ne doit jamais attendre derrière un calcul. */
struct mh_calcul {
	mh_app *app;
	mh_fond_fn fn;
	char *id;
	struct mh_calcul *suivant;
	uint64_t entree;
};

static unsigned reserves, actifs;
static mh_calcul *premier, *dernier;

static unsigned paralleles(const mh_config *cfg)
{
	unsigned n = cfg->db_pool > cfg->workers ? cfg->db_pool - cfg->workers : 1;
	return n > cfg->workers && cfg->workers ? cfg->workers : n;
}

mh_calcul *mh_calcul_reserver(mh_app *app, mh_fond_fn fn, const char *id)
{
	mh_calcul *t = calloc(1, sizeof *t);
	if (!t)
		return nullptr;
	t->app = app;
	t->fn = fn;
	t->id = strdup(id);
	pthread_mutex_lock(&mu);
	/* Une génération de travaux en attente au plus, en plus des actifs. */
	bool ok = t->id && !atomic_load(&arret) && reserves < 2 * paralleles(&app->cfg);
	if (ok)
		reserves++;
	else
		atomic_fetch_add(&app->attentes.refus_calcul, 1);
	pthread_mutex_unlock(&mu);
	if (ok)
		return t;
	free(t->id);
	free(t);
	return nullptr;
}

void mh_calcul_annuler(mh_calcul *t)
{
	pthread_mutex_lock(&mu);
	reserves--;
	pthread_mutex_unlock(&mu);
	free(t->id);
	free(t);
}

static void *calculer(void *arg)
{
	mh_calcul *t = arg;
	for (;;) {
		mh_attentes_http *a = &t->app->attentes;
		uint64_t debut = mh_attentes_us();
		mh_sortie(&a->attente_calcul, t->entree, debut);
		mh_entree(&a->calcul);
		t->fn(t->app, t->id);
		mh_sortie(&a->calcul, debut, mh_attentes_us());
		free(t->id);
		free(t);
		pthread_mutex_lock(&mu);
		reserves--;
		t = premier;
		if (!t) {
			actifs--;
			running--;
			pthread_cond_broadcast(&cv);
			pthread_mutex_unlock(&mu);
			return nullptr;
		}
		premier = t->suivant;
		if (!premier)
			dernier = nullptr;
		pthread_mutex_unlock(&mu);
	}
}

int mh_calcul_lancer(mh_calcul *t)
{
	pthread_mutex_lock(&mu);
	t->entree = mh_attentes_us();
	mh_entree(&t->app->attentes.attente_calcul);
	if (actifs >= paralleles(&t->app->cfg)) {
		if (dernier)
			dernier->suivant = t;
		else
			premier = t;
		dernier = t;
		pthread_mutex_unlock(&mu);
		return 0;
	}
	pthread_attr_t attr;
	bool init = pthread_attr_init(&attr) == 0;
	pthread_t th;
	bool ok = init && !pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED) &&
		  !pthread_create(&th, &attr, calculer, t);
	if (init)
		pthread_attr_destroy(&attr);
	if (ok) {
		actifs++;
		running++;
	} else {
		mh_sortie(&t->app->attentes.attente_calcul, t->entree, mh_attentes_us());
		atomic_fetch_add(&t->app->attentes.refus_calcul, 1);
	}
	pthread_mutex_unlock(&mu);
	if (!ok)
		mh_calcul_annuler(t);
	return ok ? 0 : -1;
}
