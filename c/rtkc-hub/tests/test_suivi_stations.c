/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include "db.h"
#include "sql_rust.h"
#include "suivi_stations.h"

static unsigned erreurs;

static void verifier(mh_db *db, const char *sql, const char *attendu)
{
	PGresult *r = PQexec(mh_db_conn(db), sql);
	assert(mh_db_ok(r) && PQntuples(r) == 1);
	if (strcmp(PQgetvalue(r, 0, 0), attendu)) {
		fprintf(stderr, "%s au lieu de %s\n", PQgetvalue(r, 0, 0), attendu);
		erreurs++;
	}
	PQclear(r);
}

int main(void)
{
	const char *url = getenv("MH_PUB_DB_URL");
	assert(url);
	mh_db_pool *pool = mh_db_pool_open(url, 1);
	assert(pool);
	mh_db *db = mh_db_acquire(pool, 1000);
	assert(db);
	PGresult *r = PQexec(mh_db_conn(db),
		"CREATE TEMP TABLE update_rollouts(id bigint,release_id bigint,state text,updated_at timestamptz);"
		"CREATE TEMP TABLE station_updates(rollout_id bigint,state text,not_after timestamptz,"
		" reason text,updated_at timestamptz);"
		"INSERT INTO update_rollouts VALUES(1,1,'running'),(2,2,'running'),(3,3,'paused'),(4,4,'running'),(5,5,'planned');"
		"INSERT INTO station_updates VALUES (5,'planned',now()-interval '1 hour'),(1,'confirmed',now()),(1,'planned',now()-interval '1 hour'),"
		" (2,'planned',now()+interval '1 hour'),(3,'served',now()-interval '1 hour'),"
		" (4,'skipped',now()-interval '1 hour'),(4,'downloading',now()-interval '1 hour'),"
		" (4,'applied',now()-interval '1 hour'),(4,'downloading',now()-interval '25 hours');"
		"CREATE TEMP TABLE station_invitations(id text,state text,station_pub text,expires_at timestamptz,"
		" receipt_token text,receipt_until timestamptz,token_id text,mountpoint text);"
		"CREATE TEMP TABLE station_tokens(token_id text,mountpoint text,expires_at timestamptz,revoked_at timestamptz);"
		"INSERT INTO station_invitations VALUES ('a','claimed',NULL,NULL,'exemple',now()-interval '1 min','a','TEST'),"
		" ('b','issued',NULL,now()-interval '1 min',NULL,NULL,NULL,'TEST');"
		"INSERT INTO station_tokens VALUES ('a','TEST',NULL,NULL);");
	assert(mh_db_ok(r));
	PQclear(r);
	r = mh_q(db, SQL_INV_FIN_RECU, 0, nullptr, nullptr);
	assert(mh_db_ok(r));
	PQclear(r);
	verifier(db, "SELECT state FROM station_invitations WHERE id='a' AND receipt_token IS NULL", "claimed");
	verifier(db, "SELECT state FROM station_invitations WHERE id='b'", "expired");
	const char *v[] = {"a"};
	for (int k = 0; k < 2; k++) {
		r = mh_q(db, SQL_INV_CONFIRM_VIVANTE, 1, v, nullptr);
		assert(mh_db_ok(r) && PQntuples(r) == 1);
		if (mh_db_bool(r, 0, 2) != (k == 0))
			erreurs++;
		PQclear(r);
		r = mh_q(db, "UPDATE station_tokens SET revoked_at=now()", 0, nullptr, nullptr);
		assert(mh_db_ok(r));
		PQclear(r);
	}
	r = PQexec(mh_db_conn(db), "ALTER TABLE station_invitations ADD COLUMN station_id text DEFAULT 'X';"
		"INSERT INTO station_invitations(id,state,station_id,receipt_token,receipt_until) VALUES"
		" ('c','claimed','X','actif',now()+interval '1 hour'),"
		" ('d','claimed','Y',NULL,NULL), ('e','claimed','X','ancien',now()-interval '1 hour')");
	assert(mh_db_ok(r));
	PQclear(r);
	const char *station[] = {"X"};
	r = mh_q(db, SQL_INV_REMPLACER, 1, station, nullptr);
	assert(mh_db_ok(r));
	PQclear(r);
	verifier(db, "SELECT count(*) FROM station_invitations WHERE state='expired' AND id IN ('a','e')", "2");
	verifier(db, "SELECT count(*) FROM station_invitations WHERE state='claimed' AND id IN ('c','d')", "2");
	assert(mh_clore_fenetres(db));
	assert(mh_clore_fenetres(db));
	verifier(db, "SELECT state FROM update_rollouts WHERE id=1", "done");
	verifier(db, "SELECT count(*) FROM station_updates WHERE state='cancelled' AND reason='fenêtre manquée'", "4");
	verifier(db, "SELECT state FROM update_rollouts WHERE id=5", "done");
	verifier(db, "SELECT state FROM station_updates WHERE rollout_id=2", "planned");
	verifier(db, "SELECT state FROM station_updates WHERE rollout_id=3", "served");
	verifier(db, "SELECT state FROM update_rollouts WHERE id=4", "running");
	verifier(db, "SELECT count(*) FROM station_updates WHERE state IN ('applied','downloading')", "2");
	const char *version[] = {"1"};
	r = mh_q(db, SQL_VERSION_PLANS, 1, version, nullptr);
	assert(mh_db_ok(r) && PQntuples(r) == 1);
	if (PQnfields(r) != 2 || mh_db_bool(r, 0, 0) || !mh_db_bool(r, 0, 1))
		erreurs++;
	PQclear(r);
	r = PQexec(mh_db_conn(db),
		   "ALTER TABLE station_updates ADD COLUMN id bigint, ADD COLUMN mountpoint text,"
		   " ADD COLUMN served_at timestamptz, ADD COLUMN release_id bigint;"
		   "CREATE TEMP TABLE update_releases(id bigint,version text,edition text,arch text);"
		   "INSERT INTO update_releases VALUES (2,'demo','station','amd64');"
		   "UPDATE station_updates SET id=2, release_id=2, mountpoint='TEST' WHERE rollout_id=2");
	assert(mh_db_ok(r));
	PQclear(r);
	for (int k = 0; k < 2; k++) {
		const char *entree[] = {"2", k ? "TEST" : "AUTRE"};
		r = mh_q(db, SQL_UPD_REP_SELECT, 2, entree, nullptr);
		assert(mh_db_ok(r) && PQntuples(r) == k);
		PQclear(r);
	}
	mh_db_release(pool, db);
	mh_db_pool_close(pool);
	printf("Suivi des Stations : %u écart(s)\n", erreurs);
	return erreurs != 0;
}
