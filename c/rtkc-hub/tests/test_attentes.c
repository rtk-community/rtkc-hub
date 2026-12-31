/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include <assert.h>
#include <stdio.h>
#include "db.h"

static ConnStatusType etat(const PGconn *p)
{
	assert(p);
	return CONNECTION_OK;
}

static PGTransactionStatusType transaction(const PGconn *p)
{
	assert(p);
	return PQTRANS_IDLE;
}

#define PQstatus etat
#define PQtransactionStatus transaction
#include "../src/db.c"

int main(void)
{
	mh_attentes_http h = {0};
	mh_entree(&h.file);
	mh_entree(&h.file);
	mh_sortie(&h.file, 10, 15);
	assert(h.file.en_cours == 1 && h.file.max_us == 5);
	mh_entree(&h.traitement);
	mh_sortie(&h.traitement, 15, 25);
	mh_entree(&h.rappel);
	mh_sortie(&h.rappel, 25, 1000025);
	mh_sortie(&h.file, 11, 18);
	assert(h.file.total_us == 12 && h.file.max_us == 7 && !h.file.en_cours);
	assert(h.rappel.total_us == 1000000 && h.traitement.total_us == 10);
	mh_entree(&h.file);
	mh_sortie(&h.file, 18, 18);
	mh_entree(&h.file);
	mh_sortie(&h.file, 20, 19);
	assert(h.file.termines == 3 && h.file.sans_duree == 1 && h.file.max_us == 7);

	/* Un seul emplacement et un deuxième emprunt sans délai. Aucun serveur requis. */
	static mh_db db;
	db.conn = (PGconn *)(void *)&db;
	mh_db *cases[] = {&db};
	mh_db_pool p = {.size = 1, .mu = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER, .conns = cases};
	const mh_attentes_sql *a = mh_db_attentes(&p);
	assert(mh_db_acquire(&p, 0) == &db);
	assert(a->possession.en_cours == 1 && a->acquisition.termines == 1);
	assert(mh_db_acquire(&p, 0) == nullptr);
	assert(a->refus == 1 && a->acquisition.termines == 2 && !a->acquisition.en_cours);
	mh_db_release(&p, &db);
	assert(!a->possession.en_cours && a->possession.termines == 1);
	assert(mh_db_acquire(&p, 0) == &db);
	mh_db_release(&p, &db);
	assert(a->possession.termines == 2 && a->acquisition.termines == 3);
	p.closing = true;
	assert(!mh_db_acquire(&p, 0) && a->refus == 2 && a->possession.termines == 2);
	pthread_cond_destroy(&p.cv);
	pthread_mutex_destroy(&p.mu);
	puts("Attentes : file, traitement, rappel, horloge et prêts SQL vérifiés");
	return 0;
}
