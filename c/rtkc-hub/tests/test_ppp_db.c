/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2027 RTK Community */
/* Contrat PostgreSQL du PPP, avec les migrations du Hub et une base jetable.
 * Les résultats sont relus en SQL, sans oracle ni relevé figé. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "migrate.h"
#include "ppp_db.h"

static unsigned controles;

static void exiger(bool ok, const char *expression, int ligne)
{
	controles++;
	if (!ok) {
		fprintf(stderr, "Échec PPP PostgreSQL, ligne %d : %s\n", ligne, expression);
		exit(EXIT_FAILURE);
	}
}
#define VERIFIER(c) exiger((c), #c, __LINE__)

/* Chaque lecture doit rendre une seule ligne, une seule colonne et la valeur vraie. */
static void resultat(PGresult *r, bool lecture, int ligne)
{
	bool ok = mh_db_ok(r);
	if (!ok && r)
		fprintf(stderr, "%s\n", PQresultErrorMessage(r));
	if (ok && lecture)
		ok = PQntuples(r) == 1 && PQnfields(r) == 1 && !PQgetisnull(r, 0, 0) &&
		     !strcmp(PQgetvalue(r, 0, 0), "t");
	PQclear(r);
	exiger(ok, lecture ? "résultat SQL" : "préparation SQL", ligne);
}
#define ECRIRE(sql) resultat(mh_q(db, sql, 0, nullptr, nullptr), false, __LINE__)
#define RELIRE(sql) resultat(mh_q(db, "SELECT " sql, 0, nullptr, nullptr), true, __LINE__)

static void reglages(mh_db *db, mh_buf *err)
{
	mh_ppp_settings s;
	ECRIRE("DELETE FROM ssr_config");
	VERIFIER(mh_ppp_settings_load(db, &s, err) == -1 && err->len && !s.ssr_mountpoint);
	mh_buf_reset(err);
	ECRIRE("INSERT INTO ssr_config (id, output_password, output_mountpoint, ppp_mountpoint, ppp_interval_s, "
	       "ppp_log_interval_s, ppp_offset_warn_m) VALUES (1, '', 'COMB', '  PPP1  ', 2, 15, 0.125)");
	VERIFIER(mh_ppp_settings_load(db, &s, err) == 0);
	VERIFIER(!strcmp(s.ssr_mountpoint, "PPP1") && s.interval_s == 2 && s.log_interval_s == 15 &&
		 s.offset_warn_m == 0.125);
	mh_buf json;
	mh_buf_init(&json, 0);
	mh_ppp_settings_json(&s, &json);
	VERIFIER(!mh_buf_failed(&json) && strstr(json.data, "\"ssr_mountpoint\":\"PPP1\""));
	mh_buf_free(&json);
	mh_ppp_settings_free(&s);
	ECRIRE("UPDATE ssr_config SET ppp_mountpoint = NULL WHERE id = 1");
	VERIFIER(mh_ppp_settings_load(db, &s, err) == 0 && !strcmp(s.ssr_mountpoint, "COMB"));
	mh_ppp_settings_free(&s);
}

static void cibles(mh_db *db, double ref[3], mh_buf *err)
{
	ECRIRE("INSERT INTO bases (mountpoint, origin, state, ppp_enabled) VALUES "
	       "('PPP2','local','active',true), ('PPP1','local','active',true), "
	       "('PPP3','local','archived',true), ('PPP4','local','active',false)");
	ECRIRE("UPDATE bases SET ref_x=6378137, ref_y=0, ref_z=0, ref_frame='ITRF2020', ref_point='arp', "
	       "receiver='{\"antenna_serial\":\"ESSAI\"}' WHERE mountpoint='PPP1'");
	mh_ppp_target *t = nullptr;
	size_t n = 0;
	VERIFIER(mh_ppp_targets(db, &t, &n, err) == 0 && n == 2);
	VERIFIER(!strcmp(t[0].mountpoint, "PPP1") && !strcmp(t[1].mountpoint, "PPP2"));
	VERIFIER(t[0].antenna_serial && !strcmp(t[0].antenna_serial, "ESSAI") && !t[1].antenna_serial);
	VERIFIER(mh_ppp_target_ref_point(t) == MH_RP_ARP && mh_ppp_target_frame(t) == GE_FRAME_ITRF2020);
	VERIFIER(!mh_ppp_target_reference(&t[1], ref));
	VERIFIER(mh_ppp_target_reference(t, ref) && ref[0] == 6378137 && ref[1] == 0 && ref[2] == 0);
	mh_ppp_targets_free(t, n);
}

static void solutions(mh_db *db, const double ref[3], mh_buf *err)
{
	const char *mp = "PPP1";
	mh_ppp_set_status(db, mp, "waiting", "essai");
	RELIRE("status='waiting' AND detail='essai' FROM base_ppp_state WHERE mountpoint='PPP1'");
	ge_ppp_solution s = {.t = ge_epoch_from_gps(2300, 42), .pos = {6378137, 1, 0},
			     .sigma_enu = {0.005, 0.005, 0.01}, .fixed = true, .n_sat = 17};
	mh_ppp_feed flux = {.frames = 42};
	mh_ppp_mean moyenne = {0};
	mh_ppp_mean_push(&moyenne, s.pos);
	mh_ppp_mean_push(&moyenne, ref);
	VERIFIER(mh_ppp_store_solution(db, mp, &s, ref, &moyenne, "{\"essai\":1}", "PPP1", nullptr,
				       &flux, true, err) == 0);
	RELIRE("status='fixed' AND detail IS NULL AND n_sat=17 AND fixed AND de=1 AND mean_n=2 "
	       "AND mean_y=0.5 AND feed->>'frames'='42' FROM base_ppp_state WHERE mountpoint='PPP1'");
	RELIRE("fixed AND n_sat=17 AND y=1 FROM base_ppp WHERE mountpoint='PPP1'");
	RELIRE("settings='{\"essai\":1}'::jsonb FROM base_ppp_mean_settings WHERE mountpoint='PPP1'");
	mh_ppp_check_offset(db, mp, &s, ref, 0.1, nullptr);
	RELIRE("resolved_at IS NULL FROM alerts WHERE key='ppp:offset:PPP1'");
	mh_ppp_check_offset(db, mp, &s, s.pos, 0.1, nullptr);
	RELIRE("resolved_at IS NOT NULL FROM alerts WHERE key='ppp:offset:PPP1'");

	double position[3];
	int64_t n = 0;
	VERIFIER(mh_ppp_adopt_reference(db, mp, 3, position, &n, err) == 0);
	RELIRE("ref_y=0 FROM bases WHERE mountpoint='PPP1'");
	RELIRE("count(*)=0 FROM base_positions WHERE mountpoint='PPP1' AND source='ppp'");
	VERIFIER(mh_ppp_adopt_reference(db, mp, 2, position, &n, err) == 1 && n == 2 && position[1] == 0.5);
	RELIRE("ref_source='ppp' AND ref_y=0.5 FROM bases WHERE mountpoint='PPP1'");
	RELIRE("x=6378137 AND y=0.5 AND z=0 FROM base_positions WHERE mountpoint='PPP1' AND source='ppp'");

	/* Le refus d'un réglage illisible ne doit pas publier la nouvelle solution. */
	s.n_sat = 19;
	VERIFIER(mh_ppp_store_solution(db, mp, &s, nullptr, &moyenne, "{", "PPP1", nullptr, &flux, false,
				       err) == -1 && err->len);
	mh_buf_reset(err);
	RELIRE("n_sat=17 AND de=1 FROM base_ppp_state WHERE mountpoint='PPP1'");
	RELIRE("settings='{\"essai\":1}'::jsonb FROM base_ppp_mean_settings WHERE mountpoint='PPP1'");
	VERIFIER(mh_ppp_store_solution(db, mp, &s, nullptr, &moyenne, nullptr, "PPP1", nullptr, &flux,
				       false, err) == 0);
	RELIRE("n_sat=19 AND de IS NULL FROM base_ppp_state WHERE mountpoint='PPP1'");
	RELIRE("count(*)=0 FROM base_ppp_mean_settings WHERE mountpoint='PPP1'");
	RELIRE("count(*)=1 FROM base_ppp WHERE mountpoint='PPP1'");

	ge_station_atmo a = {.station = {.s = "PPP1", .len = 4}, .t = s.t, .zhd = 2.25, .zwd = 0.125};
	VERIFIER(mh_ppp_store_atmo(db, &a, err) == 0);
	RELIRE("zhd=2.25 AND zwd=0.125 AND slants='[]'::jsonb FROM base_atmo WHERE mountpoint='PPP1'");
	a.zwd = 0.25;
	VERIFIER(mh_ppp_store_atmo(db, &a, err) == 0);
	RELIRE("zwd=0.25 FROM base_atmo WHERE mountpoint='PPP1'");
}

int main(void)
{
	const char *url = getenv("MH_PUB_DB_URL"), *mig = getenv("HUB_MIGRATIONS");
	char message[512] = "";
	const char *dossier = getenv("MH_PUB_DB_DOSSIER");
	VERIFIER(url && mig && dossier && *dossier);
	mh_db *db = mh_db_connect_single(url);
	VERIFIER(db != nullptr);
	/* Vérifier la grappe de base_jetable.sh avant toute écriture. */
	resultat(mh_q(db, "SELECT current_setting('data_directory') = $1 || '/donnees'",
		      1, &dossier, nullptr), true, __LINE__);
	if (mh_migrate(url, mig, true, message, sizeof message)) {
		fprintf(stderr, "Migrations requises. %s\n", message);
		mh_db_close_single(db);
		return EXIT_FAILURE;
	}
	mh_buf err;
	mh_buf_init(&err, 0);
	double ref[3];
	reglages(db, &err);
	cibles(db, ref, &err);
	solutions(db, ref, &err);
	VERIFIER(!err.len);
	mh_buf_free(&err);
	mh_db_close_single(db);
	printf("PPP PostgreSQL, %u contrôles réussis\n", controles);
	return EXIT_SUCCESS;
}
