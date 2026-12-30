/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* L'agent et le caster sont simulés. Le cycle de la minute et les alertes
 * emploient le schéma du hub dans la base jetable créée pour cet essai. */
#include "poller.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int __wrap_mh_caster_sync(mh_db *db, const mh_config *cfg, char *err, size_t taille);
const char *__wrap_mh_caster_refuses(void);

static int synchro;
static const char *refuses = "";

int __wrap_mh_caster_sync(mh_db *db, const mh_config *cfg, char *err, size_t taille)
{
	(void)db;
	(void)cfg;
	snprintf(err, taille, "essai");
	return synchro;
}

const char *__wrap_mh_caster_refuses(void)
{
	return refuses;
}

/* Fichier refusé par le caster : une seule alerte tant qu'il ne l'a pas relu ; un caster injoignable
 * ne l'ouvre ni ne la ferme. */
static void refus(mh_poller *p, int rc, const char *nom, const char *attendu)
{
	synchro = rc;
	refuses = nom;
	mh_poll_minute(p);
	mh_db *db = mh_db_acquire(p->pool, 1000);
	assert(db);
	PGresult *r = mh_q(db, "SELECT count(*) FILTER (WHERE resolved_at IS NULL) || '/' || count(*) || ' ' ||"
			   " coalesce(max(level || ' ' || (message LIKE '%sourcetable.dat%')), '')"
			   " FROM alerts WHERE key='caster:fichier_refuse'", 0, nullptr, nullptr);
	assert(mh_db_ok(r) && PQntuples(r) == 1);
	fprintf(stderr, "Fichier du caster (%d, « %s ») : %s\n", rc, nom, PQgetvalue(r, 0, 0));
	assert(!strcmp(PQgetvalue(r, 0, 0), attendu));
	PQclear(r);
	mh_db_release(p->pool, db);
}

static void passage(mh_poller *p, const char *nom, int ouvertes, int total)
{
	mh_poll_minute(p);
	mh_db *db = mh_db_acquire(p->pool, 1000);
	assert(db);
	PGresult *r = mh_q(db, "SELECT count(*) FILTER (WHERE resolved_at IS NULL),count(*) "
			   "FROM alerts WHERE key='host:agent'", 0, nullptr, nullptr);
	assert(mh_db_ok(r) && PQntuples(r) == 1);
	fprintf(stderr, "%s : %s ouverte(s), %s au total\n", nom, PQgetvalue(r, 0, 0), PQgetvalue(r, 0, 1));
	assert(mh_db_i64(r, 0, 0) == ouvertes && mh_db_i64(r, 0, 1) == total);
	PQclear(r);
	mh_db_release(p->pool, db);
}

static void releve(mh_poller *p, bool inventaire, bool ancien)
{
	mh_db *db = mh_db_acquire(p->pool, 1000);
	assert(db);
	const char *v[] = {inventaire ? "{\"cpus\":4}" : "{}", ancien ? "601" : "0"};
	PGresult *r = mh_q(db, "UPDATE host_state SET inventory=$1::jsonb,"
			   "updated_at=now()-make_interval(secs=>$2::float8) WHERE id=1 RETURNING id",
			   2, v, nullptr);
	assert(mh_db_ok(r) && PQntuples(r) == 1);
	PQclear(r);
	mh_db_release(p->pool, db);
}

int main(void)
{
	const char *url = getenv("MH_ESSAI_MINUTE_URL");
	assert(url && *url);
	mh_db_pool *pool = mh_db_pool_open(url, 1);
	assert(pool);
	mh_config cfg = {.silent_after_s = 60};
	mh_poller p;
	mh_poller_init(&p, &cfg, pool);
	releve(&p, true, true);
	p.horloge_hote = true;
	p.debut_hote_ms = -601000;
	passage(&p, "Agent absent", 0, 0);
	cfg.host_agent_token = "essai";
	p.horloge_hote = false;
	releve(&p, false, true);
	passage(&p, "Inventaire vide au démarrage", 0, 0);
	p.horloge_hote = false;
	releve(&p, true, true);
	passage(&p, "Démarrage", 0, 0);
	p.debut_hote_ms -= 601000;
	for (int i = 0; i < 3; ++i)
		passage(&p, "Silence", 1, 1);
	releve(&p, true, false);
	passage(&p, "Retour", 0, 1);
	releve(&p, true, true);
	passage(&p, "Nouveau silence", 1, 2);
	releve(&p, true, false);
	passage(&p, "Nouveau retour", 0, 2);
	releve(&p, false, true);
	passage(&p, "Rien reçu depuis plus de 10 min", 1, 3);
	refus(&p, -1, "", "0/0 ");
	refus(&p, -1, "table des bases (sourcetable.dat)", "1/1 critical true");
	refus(&p, -1, "table des bases (sourcetable.dat)", "1/1 critical true");
	refus(&p, -1, "", "1/1 critical true");
	refus(&p, 1, "", "0/1 critical true");
	refus(&p, 0, "", "0/1 critical true");
	mh_poller_free(&p);
	mh_db_pool_close(pool);
	return 0;
}
