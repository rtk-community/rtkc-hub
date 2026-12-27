/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "noms_montages.h"

int main(void)
{
	const char *url = getenv("MH_PUB_DB_URL");
	assert(url);
	mh_db_pool *pool = mh_db_pool_open(url, 1);
	assert(pool);
	mh_db *db = mh_db_acquire(pool, 1000);
	assert(db);
	PGresult *r = PQexec(mh_db_conn(db),
		"CREATE TEMP TABLE bases (mountpoint text,state text);"
		"CREATE TEMP TABLE ssr_config (id int,output_mountpoint text,eph_mountpoint text,ginan_mountpoint text);"
		"CREATE TEMP TABLE transform_rules (id bigint,target_mount text);"
		"INSERT INTO bases VALUES ('BASE1','active'),('RANGEE','archived'),('SUIVI','quarantine');"
		"INSERT INTO ssr_config VALUES (1,'SSR','EPH','GINAN');"
		"INSERT INTO transform_rules VALUES (15,'BASE1C');");
	assert(mh_db_ok(r));
	PQclear(r);
	mh_config cfg = {.mapi_user = "REGIE", .vbs_mountpoint = "VIRTUEL"};
	const char *prises[] = {"regie", "Regie", "virtuel", "Near", "near4", "base1", "Base1c", "ssr", "BASE1C", "SSR", "EPH", "GINAN", "BASE1", "SUIVI"};
	unsigned erreurs = 0;
	assert(mh_nom_montage(db, &cfg, "RANGEE", false, false, true) == MH_NOM_BASE);
	assert(mh_nom_montage(db, &cfg, "RANGEE", false, false, false) == MH_NOM_LIBRE);
	assert(mh_nom_montage(db, &cfg, "SSR", false, false, false) == MH_NOM_FLUX);
	assert(mh_nom_montage(db, &cfg, "Near", false, false, false) == MH_NOM_RESERVE);
	r = PQexec(mh_db_conn(db), "CREATE TEMP TABLE station_tokens(mountpoint text, revoked_at timestamptz,"
		" expires_at timestamptz); INSERT INTO bases VALUES ('LIEE','validation'),('SEULE','validation');"
		"INSERT INTO station_tokens VALUES ('LIEE',now(),NULL),('LIEE',NULL,NULL),('SEULE',now(),NULL);"
		"UPDATE bases SET state='archived' WHERE state='validation'" SQL_BASE_SANS_STATION " RETURNING mountpoint");
	assert(mh_db_ok(r) && PQntuples(r) == 1 && !strcmp(PQgetvalue(r, 0, 0), "SEULE"));
	PQclear(r);
	for (size_t i = 0; i < sizeof prises / sizeof *prises; i++)
		if (mh_nom_montage(db, &cfg, prises[i], false, false, false) <= MH_NOM_LIBRE)
			erreurs++;
	assert(mh_nom_montage(db, &cfg, "LIBRE", false, false, false) == MH_NOM_LIBRE);
	assert(mh_nom_montage(db, &cfg, "BASE1", true, false, false) == MH_NOM_LIBRE);
	assert(mh_nom_montage(db, &cfg, "EPH", false, true, false) == MH_NOM_LIBRE);
	assert(mh_nom_montage(db, &cfg, "BASE1C", true, false, false) == MH_NOM_RELAIS);
	assert(mh_nom_montage(db, &cfg, "BASE1C", false, true, false) == MH_NOM_RELAIS);
	r = PQexec(mh_db_conn(db), "UPDATE transform_rules SET target_mount='X' WHERE id=12345");
	assert(mh_db_ok(r));
	assert(!mh_relais_modifie(r));
	PQclear(r);
	r = PQexec(mh_db_conn(db), "UPDATE transform_rules SET target_mount='X' WHERE id=15");
	assert(mh_db_ok(r));
	assert(mh_relais_modifie(r));
	PQclear(r);
	mh_db_release(pool, db);
	mh_db_pool_close(pool);
	printf("Noms de montage : %u écart(s)\n", erreurs);
	return erreurs != 0;
}
