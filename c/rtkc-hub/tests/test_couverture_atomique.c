/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "vbs.h"
#include "sondes_etat.h"
#include "accord_base.h"

static PGconn *connexion;
static int appels, arret;
static int decision(const mh_config *cfg, double lat, double lon, mh_vbs_decision *d, char *err, size_t el)
{
	assert(PQtransactionStatus(connexion) == PQTRANS_IDLE);
	(void)cfg;
	(void)lat;
	(void)lon;
	if (++appels == arret) {
		snprintf(err, el, "indisponible");
		return -1;
	}
	char nom[32];
	snprintf(nom, sizeof nom, "T%d", appels);
	*d = (mh_vbs_decision){.tile = strdup(nom), .bases = json_array(), .served = true};
	return 0;
}

static PGresult *sql(mh_db *db, const char *texte)
{
	PGresult *r = PQexec(mh_db_conn(db), texte);
	if (!mh_db_ok(r))
		fprintf(stderr, "%s\n", PQresultErrorMessage(r));
	assert(mh_db_ok(r));
	return r;
}

int main(void)
{
	mh_db_pool *pool = mh_db_pool_open(getenv("MH_PUB_DB_URL"), 1);
	assert(pool);
	mh_db *db = mh_db_acquire(pool, 1000);
	assert(db);
	connexion = mh_db_conn(db);
	PQclear(sql(db, "CREATE TEMP TABLE vbs_coverage (tile text primary key, clat float, clon float, h float, "
			"staid int, served bool, rule text, reason text, nearest_km float, family text, master text,"
			"naux int, longest_km float, inside_hull bool, cluster jsonb, computed_at timestamptz)"));
	mh_vbs_view vue = {.included = true, .trusted = true, .has_xyz = true, .xyz = {6378137, 0, 0}};
	mh_vbs_views bases = {.v = &vue, .n = 1};
	mh_config cfg = {.vbs_coverage_step_km = 10, .vbs_coverage_margin_km = 20};
	int erreurs = 0;
	for (int cas = 0; cas < 4; cas++) {
		PQclear(sql(db, "TRUNCATE vbs_coverage; INSERT INTO vbs_coverage(tile,computed_at) "
				"VALUES ('T1','2000-01-01'),('ancienne','2000-01-01')"));
		appels = 0;
		size_t nt, ns;
		char err[128] = "";
		arret = cas == 3 ? 0 : cas;
		if (cas == 3)
			PQclear(sql(db, "ALTER TABLE vbs_coverage ADD CHECK (tile <> 'T2')"));
		bool complet = cas == 0;
		int rc = mh_vbs_calculer(db, &cfg, &bases, decision, &nt, &ns, err, sizeof err);
		assert(PQtransactionStatus(connexion) == PQTRANS_IDLE);
		PGresult *r = sql(db, "SELECT count(*), count(*) FILTER (WHERE computed_at='2000-01-01') FROM vbs_coverage");
		if (complet) {
			assert(!rc && nt > 2 && ns == nt && mh_db_i64(r, 0, 0) == (int64_t)nt && !mh_db_i64(r, 0, 1));
		} else if (!rc || mh_db_i64(r, 0, 0) != 2 || mh_db_i64(r, 0, 1) != 2)
			erreurs++;
		PQclear(r);
	}
	PQclear(sql(db, "CREATE TEMP TABLE vbs_probes(vbs_active bool, served_kind text);"
			"INSERT INTO vbs_probes VALUES (true, 'synthesised');"
			"CREATE TEMP TABLE moderation_log(actor bigint, action text, target text, details jsonb);"
			"CREATE TEMP TABLE bases (mountpoint text, owner_id bigint, origin text, state text);"
			"INSERT INTO bases VALUES ('A',7,'local','archived'), ('B',8,'local','active');"
			"CREATE TEMP TABLE settings (key text, value jsonb);"
			"INSERT INTO settings VALUES ('meteo:accord:A','{\"enabled\":true}'),"
			"('meteo:accord:B','{\"enabled\":true}')"));
	assert(mh_altitude_sonde(-500) && mh_altitude_sonde(9000));
	if (mh_altitude_sonde(1e300) || mh_altitude_sonde(-501))
		erreurs++;
	assert(mh_eteindre_sondes(db));
	assert(mh_eteindre_sondes(db));
	PGresult *r = sql(db, "SELECT count(*) FROM vbs_probes WHERE vbs_active IS NOT NULL OR served_kind IS NOT NULL");
	if (mh_db_i64(r, 0, 0))
		erreurs++;
	PQclear(r);
	const char *actions[] = {"vbs_probe_create", "vbs_probe_enable", "vbs_probe_disable", "vbs_probe_delete"};
	for (size_t i = 0; i < 4; i++)
		assert(mh_journal_sonde(db, 7, actions[i], 4));
	r = sql(db, "SELECT count(*), count(DISTINCT action) FROM moderation_log WHERE actor=7 AND target='4'");
	if (mh_db_i64(r, 0, 0) != 4 || mh_db_i64(r, 0, 1) != 4)
		erreurs++;
	PQclear(r);
	assert(mh_accord_base(db, "B", false));
	assert(mh_accord_base(db, "A", true));
	if (mh_accord_base(db, "A", false))
		erreurs++;
	r = mh_proprietaire_accord(db, "A", false);
	if (PQntuples(r) != 1 || mh_db_i64(r, 0, 0) != 7)
		erreurs++;
	PQclear(r);
	r = mh_proprietaire_accord(db, "A", true);
	assert(mh_db_ok(r) && !PQntuples(r));
	PQclear(r);
	mh_db_release(pool, db);
	mh_db_pool_close(pool);
	printf("Couverture : %d écart(s)\n", erreurs);
	return erreurs != 0;
}
