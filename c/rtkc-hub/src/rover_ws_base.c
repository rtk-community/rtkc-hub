/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Lectures en base de la passerelle WebSocket des rovers (voir rover_ws_base.h). */
#include "rover_ws_base.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "db.h"
#include "log.h"
#include "outils_routes.h"
#include "rover.h"
#include "sql_rust.h"

#include "mh_common.h"

#define REPOS_S 60 /* sans demande : connexion fermée, fil arrêté */

struct mh_rwb_demande {
	/* Écrits par le fil réseau avant la mise en file, puis lus seulement. */
	char appareil[13];
	int64_t apres;
	/* Sous `mu`. `ev` nul : demande annulée. */
	struct event *ev;
	bool finie;
	struct mh_rwb_demande *suivante;
	/* Écrite par le fil avant `finie`, lue par le fil réseau après. */
	mh_rwb_reponse r;
	void (*rappel)(void *, const mh_rwb_reponse *);
	void *arg;
};

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t arrivee = PTHREAD_COND_INITIALIZER; /* demande ou arrêt */
static pthread_cond_t sortie = PTHREAD_COND_INITIALIZER;  /* fin du fil */
static mh_rwb_demande *tete, *queue;
static bool actif, arret;

static void liberer(mh_rwb_demande *d)
{
	json_decref(d->r.evenements);
	free(d);
}

static struct timespec dans(time_t s)
{
	struct timespec t;
	clock_gettime(CLOCK_REALTIME, &t);
	t.tv_sec += s;
	return t;
}

static void lire(mh_db *db, mh_rwb_demande *d)
{
	if (d->r.sorte == MH_RWB_CURSEUR) {
		const char *v[1] = {d->appareil};
		static const unsigned t[1] = {MH_OID_TEXT};
		PGresult *r = mh_qt(db, SQL_RWS_CURSOR, 1, v, nullptr, t);
		if (mh_db_ok(r) && PQntuples(r) == 1 && !PQgetisnull(r, 0, 0)) {
			d->r.curseur = mh_db_i64(r, 0, 0);
			d->r.ok = true;
		}
		PQclear(r);
		return;
	}
	PGresult *e = nullptr;
	d->r.evenements = mh_rover_load_events(db, d->appareil, d->apres, &e);
	d->r.ok = d->r.evenements != nullptr;
	PQclear(e);
}

/* Sous `mu` : réponse prête, ou demande annulée à libérer ici. */
static void rendre(mh_rwb_demande *d)
{
	if (d->ev) {
		d->finie = true;
		event_active(d->ev, 0, 0);
	} else {
		liberer(d);
	}
}

static mh_rwb_demande *defiler(void)
{
	mh_rwb_demande *d = tete;
	if (d) {
		tete = d->suivante;
		if (!tete)
			queue = nullptr;
		d->suivante = nullptr;
	}
	return d;
}

static void *fil(void *arg)
{
	char *url = arg; /* copie : le fil peut survivre une seconde à la configuration */
	mh_db *db = nullptr;
	pthread_mutex_lock(&mu);
	for (;;) {
		struct timespec fin = dans(REPOS_S);
		while (!tete && !arret)
			if (pthread_cond_timedwait(&arrivee, &mu, &fin) == ETIMEDOUT)
				break;
		if (arret || !tete)
			break;
		mh_rwb_demande *d = defiler();
		if (!d->ev) {
			liberer(d);
			continue;
		}
		pthread_mutex_unlock(&mu);
		if (!db)
			db = mh_db_connect_borne(url, MH_RWB_DELAI_S);
		if (db)
			lire(db, d);
		bool perdue = !db || mh_db_perdue(db);
		if (perdue && db) {
			mh_warn("passerelle WebSocket : base muette ou connexion perdue");
			mh_db_close_single(db);
			db = nullptr;
		}
		pthread_mutex_lock(&mu);
		rendre(d);
		/* Base injoignable : les demandes déjà en file échouent aussi, au lieu d'attendre
		 * chacune son délai. */
		if (perdue)
			while ((d = defiler()))
				rendre(d);
	}
	mh_rwb_demande *d;
	while ((d = defiler()))
		rendre(d);
	actif = false;
	pthread_cond_broadcast(&sortie);
	pthread_mutex_unlock(&mu);
	if (db)
		mh_db_close_single(db);
	mh_wipe(url, strlen(url));
	free(url);
	return nullptr;
}

/* Réponse, dans le fil réseau. */
static void rappel_cb(evutil_socket_t fd, short what, void *arg)
{
	(void)fd;
	(void)what;
	mh_rwb_demande *d = arg;
	/* Le verrou ordonne la lecture de la réponse après son écriture par le fil. */
	pthread_mutex_lock(&mu);
	struct event *ev = d->ev;
	pthread_mutex_unlock(&mu);
	event_free(ev);
	d->rappel(d->arg, &d->r);
	liberer(d);
}

/* Sous `mu`. */
static bool lancer(const char *url)
{
	char *copie = strdup(url);
	pthread_attr_t at;
	if (!copie || pthread_attr_init(&at) != 0) {
		free(copie);
		return false;
	}
	pthread_t th;
	bool ok = pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED) == 0 &&
		  pthread_create(&th, &at, fil, copie) == 0;
	pthread_attr_destroy(&at);
	if (!ok)
		free(copie);
	return ok;
}

mh_rwb_demande *mh_rwb_demander(const char *url, struct event_base *base, const char *appareil,
				mh_rwb_sorte sorte, int64_t apres,
				void (*rappel)(void *arg, const mh_rwb_reponse *r), void *arg)
{
	mh_rwb_demande *d = calloc(1, sizeof *d);
	if (!d)
		return nullptr;
	snprintf(d->appareil, sizeof d->appareil, "%s", appareil);
	d->apres = apres;
	d->r.sorte = sorte;
	d->rappel = rappel;
	d->arg = arg;
	d->ev = event_new(base, -1, 0, rappel_cb, d);
	if (!d->ev) {
		free(d);
		return nullptr;
	}
	pthread_mutex_lock(&mu);
	if (!arret && !actif)
		actif = lancer(url);
	bool ok = !arret && actif;
	if (ok) {
		if (queue)
			queue->suivante = d;
		else
			tete = d;
		queue = d;
		pthread_cond_signal(&arrivee);
	}
	pthread_mutex_unlock(&mu);
	if (!ok) {
		event_free(d->ev);
		free(d);
		return nullptr;
	}
	return d;
}

void mh_rwb_annuler(mh_rwb_demande *d)
{
	pthread_mutex_lock(&mu);
	struct event *ev = d->ev;
	bool finie = d->finie;
	d->ev = nullptr; /* le fil ne touchera plus l'événement, et libérera la demande */
	pthread_mutex_unlock(&mu);
	event_free(ev); /* retire aussi un rappel déjà prêt */
	if (finie)
		liberer(d);
}

void mh_rwb_arreter(void)
{
	pthread_mutex_lock(&mu);
	arret = true;
	pthread_cond_signal(&arrivee);
	struct timespec fin = dans(1);
	while (actif)
		if (pthread_cond_timedwait(&sortie, &mu, &fin) == ETIMEDOUT)
			break;
	pthread_mutex_unlock(&mu);
}
