/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "moteurs.h"
#include "mh_common.h"

#define GET json_object_get
#define EQ(o,k,s) (json_is_string(GET(o,k)) && !strcmp(json_string_value(GET(o,k)),s))

NODISCARD static json_t *sample_virtuals(void)
{
	json_t *doc = json_loads(
		"{\"state\":\"ok\",\"truncated\":false,\"mountpoints_total\":2,\"bases_total\":1,"
		"\"mountpoints\":[{\"name\":\"NEAR4\",\"type\":\"near\",\"in_sourcetable\":true,\"rovers\":7},"
		"{\"name\":\"NEAR\",\"type\":\"near\",\"in_sourcetable\":true,\"rovers\":0}],"
		"\"bases\":[{\"mountpoint\":\"B001\",\"near_candidate\":true,\"exclusion\":null}]}",
		JSON_REJECT_DUPLICATES, nullptr);
	assert(doc);
	return doc;
}

static void check_near(const mh_engine_inputs *inputs, const char *state, const char *why)
{
	json_t *doc = mh_engines(inputs), *mounts = mh_engine_mounts(inputs);
	json_t *e = mh_engine_get(doc, "near");
	bool serving = !strcmp(state, "serving");
	assert(EQ(e,"state",state) && EQ(e,"validation","base_relay"));
	assert((why && EQ(e,"cause",why)) || (!why && json_is_null(GET(e,"cause"))));
	assert(json_is_true(GET(e,"default_enabled")) && json_is_null(GET(e,"enabled")));
	assert(EQ(GET(doc,"recommendations"),"rtk_near","near"));
	assert(GET(e,"recommended") == json_boolean(serving));
	assert(json_object_size(mounts) == 2);
	assert(json_array_size(GET(mounts,"mountpoints")) == (size_t)serving);
	assert(json_array_size(GET(mounts,"choices")) == (size_t)serving);
	if (serving) {
		json_t *choice = json_array_get(GET(mounts,"choices"),0);
		assert(EQ(choice,"mountpoint","NEAR") && json_is_true(GET(choice,"recommended")));
		assert(json_object_size(choice) == 5 && !GET(choice,"indicators") && !GET(choice,"bases"));
		assert(json_integer_value(GET(e,"epoch")) == inputs->virtuals_ms / 1000);
		json_t *count = GET(GET(e,"indicators"),"rovers");
		assert(json_is_integer(count) && json_integer_value(count) == 0);
	}
	json_decref(doc);
	json_decref(mounts);
}

static void near_without_rover(void)
{
	mh_engine_inputs data = {.now_ms=120000};
	check_near(&data,"unavailable","near_unknown");
	json_t *doc = sample_virtuals(), *points = GET(doc,"mountpoints");
	json_t *point = json_array_get(points,1), *base = json_array_get(GET(doc,"bases"),0);
	data.virtuals = doc;
	data.virtuals_ms = 90001;
	check_near(&data,"serving",nullptr);
	data.virtuals_ms = 90000;
	check_near(&data,"stale","near_stale");
	data.virtuals_ms = 120001;
	check_near(&data,"unavailable","near_unknown");
	data.virtuals_ms = 120000;
	/* Le poller conserve les anciennes listes en cas d'erreur. */
	assert(!json_object_set_new(doc,"state",json_string("error")));
	check_near(&data,"unavailable","near_unknown");
	assert(!json_object_set_new(doc,"state",json_string("absent")));
	check_near(&data,"unavailable","near_unknown");
	assert(!json_object_set_new(doc,"state",json_string("ok")));
	assert(!json_object_set_new(point,"in_sourcetable",json_false()));
	check_near(&data,"unavailable","near_not_listed");
	assert(!json_object_set_new(point,"in_sourcetable",json_string("true")));
	check_near(&data,"unavailable","near_unknown");
	assert(!json_object_set_new(point,"in_sourcetable",json_true()));
	assert(!json_object_set_new(base,"exclusion",json_string("no_position")));
	check_near(&data,"unavailable","near_unknown");
	assert(!json_object_set_new(base,"near_candidate",json_false()));
	check_near(&data,"unavailable","near_no_base");
	assert(!json_object_set_new(doc,"truncated",json_true()));
	assert(!json_object_set_new(doc,"bases_total",json_integer(2)));
	check_near(&data,"unavailable","near_unknown");
	assert(!json_object_set_new(base,"exclusion",json_null()));
	assert(!json_object_set_new(base,"near_candidate",json_true()));
	check_near(&data,"serving",nullptr);
	assert(!json_object_set_new(doc,"bases_total",json_integer(1)));
	assert(!json_array_append(points,point));
	assert(!json_object_set_new(doc,"mountpoints_total",json_integer(3)));
	check_near(&data,"unavailable","near_unknown");
	assert(!json_array_remove(points,2));
	assert(!json_object_set_new(doc,"mountpoints_total",json_integer(2)));
	assert(!json_array_clear(GET(doc,"bases")));
	assert(!json_object_set_new(doc,"bases_total",json_integer(0)));
	check_near(&data,"unavailable","near_no_base");
	assert(!json_object_set_new(point,"type",json_string("vbs")));
	check_near(&data,"unavailable","near_disabled");
	assert(!json_array_remove(points,1));
	check_near(&data,"unavailable","near_unknown");
	assert(!json_object_set_new(doc,"truncated",json_false()));
	assert(!json_object_set_new(doc,"mountpoints_total",json_integer(1)));
	check_near(&data,"unavailable","near_disabled");
	json_decref(doc);
	puts("OK : NEAR sans rover, causes, données périmées, tronquées et erronées, conseil et montages.");
}

static void exposure(const mh_engine_inputs *inputs, const char *state, size_t count)
{
	json_t *doc = mh_engines(inputs), *mounts = mh_engine_mounts(inputs);
	json_t *e = mh_engine_get(doc, "vbs-plus");
	assert(EQ(e,"state",state));
	assert(json_array_size(GET(mounts,"mountpoints")) == count);
	assert(json_object_size(mounts) == 2 && json_array_size(GET(mounts,"choices")) == count);
	assert(GET(e,"recommended") == json_boolean(count == 2));
	json_decref(doc);
	json_decref(mounts);
}

static void contract(void)
{
	mh_engine_inputs data = {.desired=mh_engine_defaults()};
	json_t *doc = mh_engines(&data);
	assert(EQ(doc,"schema","rtkc.engines/1"));
	assert(!mh_engine_get(doc,"absent"));
	json_t *v = mh_engine_get(doc,"vbs-plus");
	assert(EQ(v,"validation","unvalidated") && json_is_false(GET(v,"default_enabled")));
	assert(json_array_size(GET(v,"settings_schema")) == 8);
	assert(json_is_true(GET(mh_engine_get(doc,"near"),"default_enabled")));
	const char *planned[] = {"vbs","ppp","ssr","mrtklib","rtklib-ex"};
	for (size_t i = 0; i < sizeof planned / sizeof *planned; ++i) {
		json_t *e = mh_engine_get(doc, planned[i]);
		assert(json_is_false(GET(e,"connected")) && !json_array_size(GET(e,"mountpoints")));
		assert(json_string_length(GET(e,"role")) > 0 && json_string_length(GET(e,"output")) > 0);
	}
	assert(EQ(mh_engine_get(doc,"vbs"),"role","virtual_station"));
	assert(EQ(mh_engine_get(doc,"ppp"),"role","precise_positioning"));
	assert(EQ(mh_engine_get(doc,"ssr"),"role","state_space"));
	assert(EQ(mh_engine_get(doc,"mrtklib"),"planned_version","v0.7.21"));
	assert(EQ(mh_engine_get(doc,"rtklib-ex"),"output","positions_and_checks"));
	json_decref(doc);
	data.preferences = mh_engine_preferences(nullptr);
	assert(!json_object_set_new(GET(data.preferences,"recommendations"),"rtk_network",json_string("vbs-plus")));
	data.observed = json_pack("{s:{s:s}}","direct","state","absent");
	exposure(&data,"absent",0);
	json_t *direct = GET(data.observed,"direct");
	json_object_set_new(direct,"state",json_string("ok"));
	exposure(&data,"unavailable",0);
	json_object_set_new(direct,"active",json_integer(1));
	json_object_set_new(direct,"epoch",json_integer(100));
	json_t *extra = json_pack("{s:s,s:s,s:s,s:i,s:i,s:f}", "state","ok","service","serving",
		"revision","1","epoch",100,"served_rovers",14,"correction_age_s",1.3);
	json_object_set_new(data.observed,"vigie",extra);
	exposure(&data,"serving",0); /* réglage éteint */
	json_object_set_new(data.desired,"enabled",json_true());
	exposure(&data,"serving",0); /* révision non appliquée */
	json_object_set_new(data.desired,"revision",json_integer(1));
	json_t *points = sample_virtuals();
	data.virtuals = points;
	data.virtuals_ms = 99000;
	data.now_ms = 100000;
	exposure(&data,"serving",2);
	doc = mh_engines(&data);
	v = mh_engine_get(doc,"vbs-plus");
	assert(json_integer_value(GET(GET(v,"indicators"),"rovers")) == 14);
	assert(json_is_null(GET(GET(v,"indicators"),"availability")));
	/* Deux flux du même usage, l'un conseillé. Aucun doublon avec NEAR. */
	json_t *other = json_pack("{s:s,s:s,s:s,s:s,s:s,s:[s],s:b,s:b,s:b}", "id","another","name","Other",
		"state","serving","output","corrections","usage","rtk_network","mountpoints","ALT",
		"connected",1,"enabled",1,"recommended",0);
	assert(!json_object_set_new(v,"recommended",json_true()));
	assert(!json_array_append_new(GET(doc,"engines"),other));
	json_t *reply = mh_engine_choices(doc,&data), *choices = GET(reply,"choices");
	assert(json_array_size(choices) == 3 && EQ(json_array_get(choices,1),"mountpoint","VBSP"));
	assert(json_is_true(GET(json_array_get(choices,1),"recommended")));
	assert(EQ(json_array_get(choices,2),"usage","rtk_network") &&
	       json_is_false(GET(json_array_get(choices,2),"recommended")));
	json_decref(reply);
	json_decref(doc);
	json_object_set_new(extra,"service",json_string("recovering"));
	exposure(&data,"recovering",1);
	json_object_set_new(extra,"service",json_string("stopped"));
	exposure(&data,"stopped",1);
	json_object_set_new(extra,"service",json_string("serving"));
	json_object_set_new(direct,"state",json_string("stale"));
	exposure(&data,"stale",1);
	json_decref(points);
	json_decref(data.preferences);
	json_decref(data.observed);
	json_decref(data.desired);
}

/* VBS+ est à l'étude : sans publication récente, une ancienne demande « allumé » se lit « éteint ». */
static void without_engine(void)
{
	const char *states[] = {"absent","stale","invalid","ok"};
	assert(!mh_vbs_plus_publishes(nullptr));
	for (size_t i = 0; i < sizeof states / sizeof *states; ++i) {
		const bool live = i == 3;
		json_t *seen = json_pack("{s:{s:s}}","direct","state",states[i]), *wanted = mh_engine_defaults();
		json_object_set_new(wanted,"enabled",json_true());
		assert(mh_vbs_plus_publishes(seen) == live);
		mh_vbs_plus_effective(wanted,seen);
		assert(json_is_true(GET(wanted,"enabled")) == live);
		mh_engine_inputs data = {.desired=wanted,.observed=seen};
		json_t *doc = mh_engines(&data);
		assert(json_is_true(GET(mh_engine_get(doc,"vbs-plus"),"enabled")) == live);
		/* 16 Mio : NEAR seul. L'ancienne demande ne réserve plus rien. */
		assert((json_integer_value(GET(GET(GET(doc,"control"),"budget"),"memory_mib")) == 16) == !live);
		json_decref(doc);
		json_decref(wanted);
		json_decref(seen);
	}
	mh_vbs_plus_effective(nullptr,nullptr);
	puts("OK : VBS+ sans moteur, ancienne demande sans effet.");
}

static void interrupted_save(void)
{
	char dir[] = "/tmp/moteurs-reprise.XXXXXX", path[256], audit[288], stale[320], lost[320];
	assert(mkdtemp(dir));
	snprintf(path,sizeof path,"%s/desired.json",dir);
	snprintf(audit,sizeof audit,"%s.audit.1",path);
	snprintf(stale,sizeof stale,"%s/.desired.json.%ld.0.tmp",dir,(long)getpid());
	snprintf(lost,sizeof lost,"%s/.desired.json.audit.1.%ld.0.tmp",dir,(long)getpid());
	json_t *v = mh_engine_defaults(), *r = nullptr;
	json_object_set_new(v,"gga_timeout_s",json_integer(62));
	assert(mh_engine_save(path,v,1,7,&r) == 200);
	json_decref(v);
	v = r;
	json_object_set_new(v,"gga_timeout_s",json_integer(63));
	/* Fichiers abandonnés avant publication et archive concurrente différente. */
	int fd = open(stale,O_CREAT | O_WRONLY | O_EXCL,0600);
	assert(fd >= 0 && !close(fd));
	fd = open(lost,O_CREAT | O_WRONLY | O_EXCL,0600);
	assert(fd >= 0 && write(fd,"{",1) == 1 && !close(fd));
	fd = open(audit,O_CREAT | O_WRONLY | O_EXCL,0600);
	assert(fd >= 0 && write(fd,"X",1) == 1 && !close(fd));
	assert(mh_engine_save(path,v,1,8,&r) == 503 && !r);
	struct stat st;
	assert(!stat(audit,&st) && st.st_size == 1);
	/* Une nouvelle tentative après publication de l'archive, avant bascule. */
	assert(!unlink(audit));
	json_t *old = json_load_file(path,0,nullptr);
	assert(old && json_integer_value(GET(GET(old,"after"),"gga_timeout_s")) == 62);
	assert(!json_dump_file(old,audit,JSON_COMPACT | JSON_SORT_KEYS) && !chmod(audit,0600));
	assert(mh_engine_save(path,v,1,9,&r) == 200);
	assert(json_integer_value(GET(r,"revision")) == 2);
	json_t *kept = json_load_file(audit,0,nullptr);
	assert(json_equal(kept,old));
	assert(!stat(stale,&st) && !st.st_size && !stat(lost,&st) && st.st_size == 1);
	json_decref(old);
	json_decref(kept);
	json_decref(r);
	json_decref(v);
	assert(!unlink(stale) && !unlink(lost) && !unlink(audit) && !unlink(path) && !rmdir(dir));
	puts("OK : reprise avec temporaires abandonnés et archive intacte, aucun écrasement.");
}

static void settings(void)
{
	char dir[] = "/tmp/moteurs-test.XXXXXX", path[256], audit[288];
	assert(mkdtemp(dir));
	snprintf(path,sizeof path,"%s/desired.json",dir);
	snprintf(audit,sizeof audit,"%s.audit.1",path);
	json_t *body = mh_engine_load(path), *result = nullptr;
	assert(mh_engine_valid(body) && json_is_false(GET(body,"enabled")));
	assert(mh_engine_save(nullptr,body,3,111,&result) == 503);
	json_object_set_new(body,"enabled",json_true());
	assert(mh_engine_save(path,body,3,111,&result) == 422);
	assert(!result && access(path,F_OK) != 0);
	json_object_set_new(body,"confirm_unvalidated",json_true());
	assert(!setenv("MH_ENGINE_MEMORY_MIB", "512", 1));
	assert(mh_engine_save(path,body,3,111,&result) == 409);
	assert(EQ(result,"code","budget_refused"));
	json_decref(result);
	json_object_set_new(body,"override_budget",json_true());
	assert(mh_engine_save(path,body,3,111,&result) == 200);
	assert(!unsetenv("MH_ENGINE_MEMORY_MIB"));
	assert(json_integer_value(GET(result,"revision")) == 1 && !GET(result,"confirm_unvalidated"));
	json_t *stored = mh_engine_load(path);
	assert(json_equal(result,stored));
	json_decref(result);
	assert(mh_engine_save(path,body,3,112,&result) == 409);
	json_object_set_new(stored,"gga_timeout_s",json_integer(0));
	assert(mh_engine_save(path,stored,4,112,&result) == 400);
	json_object_set_new(stored,"gga_timeout_s",json_integer(61));
	json_object_set_new(stored,"margin_m",json_integer(299));
	assert(!mh_engine_valid(stored));
	json_object_set_new(stored,"margin_m",json_integer(300));
	json_object_set_new(stored,"witnesses",json_pack("[ss]","A","A"));
	assert(!mh_engine_valid(stored));
	json_object_set_new(stored,"witnesses",json_pack("[s]","../file"));
	assert(!mh_engine_valid(stored));
	json_object_set_new(stored,"witnesses",json_pack("[s]","AB"));
	assert(mh_engine_save(path,stored,4,113,&result) == 200);
	struct stat st;
	assert(!stat(path,&st) && (st.st_mode & 0777) == 0640);
	json_t *copy = json_load_file(audit,0,nullptr), *cur = json_load_file(path,0,nullptr);
	assert(json_is_true(GET(copy,"budget_override")) && json_is_false(GET(cur,"budget_override")));
	assert(json_integer_value(GET(copy,"actor_id")) == 3 && json_integer_value(GET(cur,"actor_id")) == 4);
	assert(json_integer_value(GET(cur,"epoch")) == 113 && json_equal(GET(copy,"after"),GET(cur,"before")));
	assert(json_equal(result,GET(cur,"after")));
	json_decref(copy);
	json_decref(cur);
	json_decref(stored);
	json_decref(result);
	json_t *choice = json_pack("{s:s,s:s,s:i}","usage","ppp_ssr","id","vbs-plus","revision",0);
	assert(mh_engine_recommend(path,choice,4,114,&result) == 400);
	json_object_set_new(choice,"usage",json_string("rtk_network"));
	assert(mh_engine_recommend(path,choice,4,115,&result) == 200);
	json_t *preferences = mh_engine_preferences(path);
	assert(json_equal(result,preferences));
	assert(EQ(GET(result,"recommendations"),"rtk_network","vbs-plus"));
	json_decref(result);
	assert(mh_engine_recommend(path,choice,4,116,&result) == 409);
	json_decref(choice);
	json_decref(preferences);
	char recommendations[300];
	snprintf(recommendations, sizeof recommendations, "%s.recommendations", path);
	assert(!unlink(recommendations));
	assert(!unlink(path) && !symlink(audit,path));
	assert(!mh_engine_load(path) && mh_engine_save(path,body,1,1,&result) == 503);
	assert(!unlink(path) && !unlink(audit) && !rmdir(dir));
	json_decref(body);
}

int main(void)
{
	near_without_rover();
	contract();
	without_engine();
	settings();
	interrupted_save();
	puts("OK : moteurs complets, incomplets et absents, points masqués, confirmation, révisions et journal.");
	return 0;
}
