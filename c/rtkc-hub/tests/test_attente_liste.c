/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Schéma réel sur PostgreSQL jetable. Seuls la carte et le caster sont simulés. */
#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "castercfg.h"
#include "fond.h"
#include "log.h"
#include "migrate.h"
#include "routes_bases.h"
#include "routes_bases_regles.h"

static atomic_int synchronisations;
static mh_app app;

bool mh_point_en_mer(double lat, double lon)
{
	return lat == 0 && lon == 0;
}

bool mh_fond_arret_demande(void)
{
	return false;
}

int mh_caster_sync(mh_db *db, const mh_config *cfg, char *err, size_t el)
{
	(void)db;
	(void)cfg;
	(void)err;
	(void)el;
	synchronisations++;
	return 0;
}

static void executer(mh_db *db, const char *sql)
{
	PGresult *r = PQexec(mh_db_conn(db), sql);
	if (!mh_db_ok(r))
		fprintf(stderr, "%s\n", PQerrorMessage(mh_db_conn(db)));
	assert(mh_db_ok(r));
	PQclear(r);
}

/* La connexion normale de mh_q prépare ses requêtes. Le comptage lui-même passe par
 * le protocole simple et ne modifie donc pas le total, même si le plan est réutilisé. */
static int64_t lectures(mh_db *db)
{
	PGresult *r = PQexec(mh_db_conn(db), "SELECT coalesce(sum(generic_plans + custom_plans),0)"
					      " FROM pg_prepared_statements");
	assert(mh_db_ok(r) && PQntuples(r) == 1);
	int64_t n = mh_db_i64(r, 0, 0);
	PQclear(r);
	return n;
}

static json_t *lire(mh_db *db, size_t n)
{
	executer(db, "BEGIN READ ONLY");
	int64_t avant = lectures(db);
	struct timespec debut, fin;
	clock_gettime(CLOCK_MONOTONIC, &debut);
	json_t *liste = mh_attente_liste(db);
	clock_gettime(CLOCK_MONOTONIC, &fin);
	int64_t nombre = lectures(db) - avant;
	executer(db, "COMMIT");
	printf("%zu bases, %lld lecture(s), %.3f ms\n", n, (long long)nombre,
	       (double)(fin.tv_sec - debut.tv_sec) * 1000 + (double)(fin.tv_nsec - debut.tv_nsec) / 1e6);
	assert(nombre == 1 && json_is_array(liste) && json_array_size(liste) == n);
	return liste;
}

static void ajouter(mh_db *db, int debut, int fin)
{
	char sql[640];
	snprintf(sql, sizeof sql,
		 "WITH b AS (INSERT INTO bases(mountpoint,origin,state,lat,lon)"
		 " SELECT 'T'||lpad(i::text,3,'0'),'local','validation',0,0 FROM generate_series(%d,%d) i"
		 " RETURNING mountpoint)"
		 " INSERT INTO base_attente(mountpoint,since,recu_1005,x_1005,y_1005,z_1005)"
		 " SELECT mountpoint,now()-interval '10 minutes',now(),6378137,0,0 FROM b", debut, fin);
	executer(db, sql);
}

static json_t *champ(json_t *liste, size_t i, const char *cle)
{
	return json_object_get(json_array_get(liste, i), cle);
}

static void *suivre(void *arg)
{
	mh_attente_suivre(&app, arg);
	return nullptr;
}

/* La première mise en service tient la base et attend sa position. La liste reste
 * lisible. Une autre mise en service doit passer son tour (SKIP LOCKED). */
static void concurrence(mh_db *db, const char *url)
{
	/* Borner l'attente même si la seconde transaction perd son SKIP LOCKED. */
	mh_db *premiere = mh_db_acquire(app.db, 1000), *seconde = mh_db_acquire(app.db, 1000);
	assert(premiere && seconde);
	executer(premiere, "SET lock_timeout='10s'");
	executer(seconde, "SET lock_timeout='10s'");
	mh_db_release(app.db, premiere);
	mh_db_release(app.db, seconde);
	mh_db *position = mh_db_connect_single(url);
	assert(position);
	executer(db, "UPDATE base_attente SET apres_position=true WHERE mountpoint='T001'");
	executer(position, "BEGIN; UPDATE base_attente SET x_1005=6378140 WHERE mountpoint='T001'");
	pthread_t fil;
	assert(pthread_create(&fil, nullptr, suivre, nullptr) == 0);
	bool bloquee = false;
	for (int i = 0; i < 500 && !bloquee; i++) {
		PGresult *r = PQexec(mh_db_conn(position), "SELECT pg_stat_clear_snapshot(); SELECT 1 FROM pg_stat_activity"
			" WHERE pg_backend_pid()=ANY(pg_blocking_pids(pid)) AND query LIKE '%FOR UPDATE OF a%'");
		assert(mh_db_ok(r));
		bloquee = PQntuples(r) == 1;
		PQclear(r);
		if (!bloquee)
			nanosleep(&(struct timespec){.tv_nsec = 10000000}, nullptr);
	}
	assert(bloquee);
	json_t *liste = lire(db, 99);
	assert(json_is_true(champ(liste, 0, "automatic_service")));
	json_decref(liste);
	mh_attente_suivre(&app, nullptr);
	assert(synchronisations == 0);
	executer(position, "COMMIT");
	assert(pthread_join(fil, nullptr) == 0 && synchronisations == 1);
	mh_db_close_single(position);
	PGresult *r = PQexec(mh_db_conn(db), "SELECT 1 FROM bases WHERE mountpoint='T001' AND state='active'"
		" AND ref_x=6378140 AND (SELECT count(*) FROM moderation_log WHERE target='T001' AND action='base_service')=1");
	assert(mh_db_ok(r) && PQntuples(r) == 1);
	PQclear(r);
}

int main(void)
{
	mh_log_off();
	const char *url = getenv("MH_PUB_DB_URL"), *dir = getenv("HUB_MIGRATIONS");
	char err[512];
	assert(url && dir && mh_migrate(url, dir, true, err, sizeof err) == 0);
	mh_db *db = mh_db_connect_single(url);
	assert(db);
	executer(db, "SET statement_timeout='5s'");
	json_decref(lire(db, 0));
	ajouter(db, 1, 10);
	json_t *liste = lire(db, 10);
	assert(!champ(liste, 0, "reason") && json_is_false(champ(liste, 0, "automatic_service")));
	json_decref(liste);
	ajouter(db, 11, 100);
	executer(db, "INSERT INTO base_rules(code,enabled) VALUES ('mer',true)");
	liste = lire(db, 100);
	assert(strstr(json_string_value(champ(liste, 99, "reason")), "mer non déclarée"));
	json_decref(liste);
	executer(db, "UPDATE bases SET state='quarantine' WHERE mountpoint='T100';"
		 "UPDATE base_attente SET recu_1005=now()-interval '3 minutes' WHERE mountpoint='T002';"
		 "UPDATE base_attente SET x_1005=NULL WHERE mountpoint='T003';"
		 "UPDATE base_attente SET x_1005=7000000 WHERE mountpoint='T004';"
		 "UPDATE bases SET lon=0.1 WHERE mountpoint='T005';"
		 "UPDATE bases SET lon=NULL WHERE mountpoint='T006';"
		 "INSERT INTO base_situation(mountpoint,situation) VALUES ('T001','offshore'),('T007','mobile');"
		 "INSERT INTO base_ppp_state(mountpoint,status,at,de,dn,du) VALUES('T001','fixed',now(),3,4,0);"
		 "INSERT INTO base_network(mountpoint,verdict,de,dn,du,x,y,z,prior_weight,n_links,n_obs,component_size,"
		 " identifiable) VALUES ('T001','stable',0,5,12,0,0,0,1,1,1,1,true)");
	liste = lire(db, 99);
	assert(!strcmp(json_string_value(champ(liste, 0, "mountpoint")), "T001"));
	assert(!champ(liste, 0, "reason") && !champ(liste, 6, "reason"));
	assert(json_is_real(champ(liste, 0, "lat")) && json_is_real(champ(liste, 0, "lon")));
	assert(json_real_value(champ(liste, 0, "ppp_m")) == 5 && json_real_value(champ(liste, 0, "neighbours_m")) == 13);
	assert(strstr(json_string_value(champ(liste, 1, "reason")), "récente"));
	assert(strstr(json_string_value(champ(liste, 2, "reason")), "récente"));
	assert(strstr(json_string_value(champ(liste, 3, "reason")), "incohérente"));
	assert(strstr(json_string_value(champ(liste, 4, "reason")), "plus de 5 km"));
	assert(json_real_value(champ(liste, 4, "distance_km")) > 11 && !champ(liste, 5, "distance_km"));
	json_decref(liste);
	app.db = mh_db_pool_open(url, 2);
	assert(app.db);
	concurrence(db, url);
	json_decref(lire(db, 98));
	mh_db_pool_close(app.db);
	mh_db_close_single(db);
	return 0;
}
