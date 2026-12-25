/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include <assert.h>
#include <string.h>
#include <jansson.h>
#include "sql_point_reference.h"

static void verifier(PGconn *db, const char *sql, int col, bool changement)
{
	const char *v[] = {"TEST"};
	PGresult *r = PQexecParams(db, sql, 1, nullptr, v, nullptr, nullptr, 0);
	assert(PQresultStatus(r) == PGRES_TUPLES_OK && PQntuples(r) == 1);
	assert(PQfnumber(r, "derniere_reference") == col);
	json_t *ref = json_pack("{s:s}", "note", "Position");
	assert(ref);
	assert(mh_reference_periode(r, col, 1735689600, 0, ref));
	const char *note = json_string_value(json_object_get(ref, "note"));
	if (changement) {
		assert(json_is_true(json_object_get(ref, "changed_since")));
		assert(!strcmp(json_string_value(json_object_get(ref, "changed_at")), "2025-01-02T00:00:00Z"));
		assert(strstr(note, "Position") && strstr(note, "2025-01-02"));
		assert(!strstr(note, "coordonnées"));
		json_decref(ref);
		ref = json_pack("{s:s,s:i}", "note", "Position", "x_m", 0);
		assert(ref && mh_reference_periode(r, col, 1735689600, 0, ref));
		assert(strstr(json_string_value(json_object_get(ref, "note")), "coordonnées"));
	} else
		assert(json_object_size(ref) == 1 && !strcmp(note, "Position"));
	json_decref(ref);
	PQclear(r);
}

static void commande(PGconn *db, const char *sql)
{
	PGresult *r = PQexec(db, sql);
	assert(PQresultStatus(r) == PGRES_COMMAND_OK);
	PQclear(r);
}

int main(void)
{
	const char *url = getenv("MH_PUB_DB_URL");
	assert(url);
	PGconn *db = PQconnectdb(url);
	assert(PQstatus(db) == CONNECTION_OK);
	commande(db, "SET TIME ZONE 'UTC'; CREATE TEMP TABLE bases (mountpoint text, ref_x float8, ref_y float8,"
		     " ref_z float8, ref_source text, ref_frame text, receiver jsonb, ref_point text, arp_height_m float8);"
		     " CREATE TEMP TABLE station_state (mountpoint text, reference_generation bigint);"
		     " CREATE TEMP TABLE station_metadata (mountpoint text, doc jsonb);"
		     " CREATE TEMP TABLE station_generations (mountpoint text, kind text, started_at timestamptz);"
		     " CREATE FUNCTION base_antenna(text,jsonb) RETURNS text LANGUAGE SQL AS $$ SELECT '' $$;"
		     " INSERT INTO bases (mountpoint) VALUES ('TEST');"
		     " INSERT INTO station_generations VALUES ('TEST','source','2025-01-03'),"
		     " ('AUTRE','reference','2025-01-03'), ('TEST','reference','2025-01-01')");
	verifier(db, SQL_RJ_PRODUCE_POINT, 11, false);
	verifier(db, SQL_PPK_BASE_REF_POINT, 12, false);
	commande(db, "INSERT INTO station_generations VALUES ('TEST','reference','2025-01-02')");
	verifier(db, SQL_RJ_PRODUCE_POINT, 11, true);
	verifier(db, SQL_PPK_BASE_REF_POINT, 12, true);
	PQfinish(db);
	return 0;
}
