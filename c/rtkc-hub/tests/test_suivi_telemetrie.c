/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include <assert.h>
#include <string.h>
#include "../src/routes_decipede_fw.c"

static unsigned tilt, pps;

bool mh_alert_raise_mp(mh_db *db, const char *key, const char *level, const char *source,
		       const char *mp, const char *message)
{
	(void)db;
	assert(!strcmp(level, "warning") && !strcmp(source, "decipede") && !strcmp(mp, "TEST") && *message);
	if (!strcmp(key, "decipede:tilt:TEST"))
		tilt++;
	else {
		assert(!strcmp(key, "decipede:pps:TEST"));
		pps++;
	}
	return true;
}

bool mh_alert_resolve(mh_db *db, const char *key)
{
	(void)db;
	assert(!strcmp(key, "decipede:pps:TEST"));
	pps = 0;
	return true;
}

int main(void)
{
	struct timespec now = {.tv_sec = 1700000000, .tv_nsec = 500000000};
	const int64_t dates[] = {0, 1700000040, 1699996400, 1700000001};
	for (size_t i = 0; i < sizeof dates / sizeof *dates; i++) {
		json_t *t = json_pack("{s:I}", "ts", (json_int_t)dates[i]);
		int64_t sec;
		int32_t ns;
		heure_decipede(t, now, &sec, &ns);
		assert(sec == (i < 3 ? (int64_t)now.tv_sec : dates[i]));
		assert(ns == (i < 3 ? (int32_t)now.tv_nsec : 0));
		json_decref(t);
	}
	double age;
	assert(mh_age_telemetrie(10000, 0, 6400, 0, &age) && age == 3600);
	assert(mh_age_telemetrie(10000, 0, 10002, 0, &age) && age == -2);
	assert(!mh_age_telemetrie(10000, 0, 10002, 1000000, &age));
	assert(!mh_age_telemetrie(10000, 0, 20228000000LL, 0, &age));
	json_t *doc = json_pack("{s:{s:{s:f}},s:{s:b}}", "antenna", "imu", "pitch_delta_deg", 0.2, "receiver", "pps", 1);
	json_t *f = constats_decipede(nullptr, "TEST", doc, 0.5, false);
	assert(!json_array_size(f) && !tilt && !pps);
	json_decref(f);
	json_object_set_new(json_object_get(json_object_get(doc, "antenna"), "imu"), "pitch_delta_deg", json_real(0.8));
	json_object_set_new(json_object_get(doc, "receiver"), "pps", json_false());
	for (int i = 0; i < 2; i++) {
		f = constats_decipede(nullptr, "TEST", doc, 0.5, i != 0);
		assert(json_array_size(f) == 2 && tilt == 1 && pps == 1);
		json_decref(f);
	}
	json_object_del(json_object_get(doc, "receiver"), "pps");
	json_object_del(doc, "antenna");
	json_decref(constats_decipede(nullptr, "TEST", doc, 0.5, false));
	assert(tilt == 1 && pps == 1);
	json_object_set_new(json_object_get(doc, "receiver"), "pps", json_true());
	json_decref(constats_decipede(nullptr, "TEST", doc, 0.5, false));
	assert(tilt == 1 && !pps);
	json_decref(doc);
	return 0;
}
