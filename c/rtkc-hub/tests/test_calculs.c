/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include "fond.h"

static pthread_mutex_t verrou = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static bool entre, libere, rapide;
static int nb;

static void calcul(mh_app *app, void *arg)
{
	pthread_mutex_lock(&verrou);
	assert(*(char *)arg == 'A' + nb);
	assert(app->attentes.calcul.en_cours == 1);
	nb++;
	entre = true;
	pthread_cond_broadcast(&cv);
	while (!libere)
		pthread_cond_wait(&cv, &verrou);
	pthread_mutex_unlock(&verrou);
}

static void sonde(mh_app *app, void *arg)
{
	(void)app;
	(void)arg;
	pthread_mutex_lock(&verrou);
	rapide = true;
	pthread_cond_broadcast(&cv);
	pthread_mutex_unlock(&verrou);
}

int main(void)
{
	static mh_app app = {.cfg = {.db_pool = 3, .workers = 2}};
	mh_calcul *a = mh_calcul_reserver(&app, calcul, "A");
	assert(a && !mh_calcul_lancer(a));
	pthread_mutex_lock(&verrou);
	while (!entre)
		pthread_cond_wait(&cv, &verrou);
	mh_calcul *b = mh_calcul_reserver(&app, calcul, "B");
	assert(b && !mh_calcul_reserver(&app, calcul, "C"));
	mh_calcul_annuler(b);
	b = mh_calcul_reserver(&app, calcul, "B");
	assert(b && !mh_calcul_lancer(b));
	assert(!mh_calcul_reserver(&app, calcul, "C"));
	assert(!mh_fond_lancer(&app, sonde, nullptr, nullptr));
	while (!rapide)
		pthread_cond_wait(&cv, &verrou);
	assert(nb == 1 && app.attentes.attente_calcul.en_cours == 1);
	assert(app.attentes.refus_calcul == 2);
	mh_fond_demander_arret();
	libere = true;
	pthread_cond_broadcast(&cv);
	pthread_mutex_unlock(&verrou);
	mh_fond_attendre();
	assert(!mh_calcul_reserver(&app, calcul, "D"));
	assert(nb == 2 && app.attentes.calcul.termines == 2 && !app.attentes.calcul.en_cours);
	assert(!app.attentes.attente_calcul.en_cours);
	puts("Calculs différés : réservation, ordre, limite, sonde indépendante et arrêt vérifiés");
	return 0;
}
