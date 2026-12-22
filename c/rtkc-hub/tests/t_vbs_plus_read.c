/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include "vbs_plus_read.h"
#include "mh_common.h"

#define GET(o, k) json_object_get((o), (k))
#define EQ(o, k, v) (json_is_string(GET((o), (k))) && !strcmp(json_string_value(GET((o), (k))), (v)))
#define STATE(o, v) EQ((o), "state", (v))

static const double now = 1700000001.;
static const char direct[] =
	"{\"schema\":\"rtkc.vbsplus.direct/2\",\"generated_at\":1700000000.5,"
	"\"epoch\":1700000000,\"bases\":7,\"usable\":6,\"quarantines\":0,\"tiles\":2,\"active\":1,"
	"\"physical\":1,\"triangle\":0,\"clients\":1,\"slow\":0,\"stale\":0,\"workers\":4,\"down\":1,"
	"\"restarts\":2,\"handovers\":0,\"blocked\":1,\"kriging\":0,\"ppp\":0}\n";
static const char workers[] =
	"{\"schema\":\"rtkc.vbsplus.workers/1\",\"epoch\":1700000000,\"late_epochs\":2,"
	"\"worker_deaths\":1,\"worker_timeouts\":0,\"restarts\":2,\"clock_resets\":1}\n";
static const char cells[] =
	"{\"type\":\"FeatureCollection\",\"epoch\":1700000000,\"failovers\":1,"
	"\"features\":[{\"type\":\"Feature\",\"geometry\":{\"type\":\"Point\",\"coordinates\":[2.5,"
	"47.5]},\"properties\":{\"tile\":0,\"status\":\"ok\",\"mode\":5,\"reason\":0,\"samples\":10,"
	"\"served\":9,\"nearest\":\"EX1\",\"edge_m\":1000,\"edge_without_nearest_m\":2000,"
	"\"second_within_28km\":true,\"second_within_50km\":true}},{\"type\":\"Feature\","
	"\"geometry\":{\"type\":\"Point\",\"coordinates\":[3.5,47.5]},\"properties\":{\"tile\":1,"
	"\"status\":\"witness\",\"mode\":0,\"reason\":0,\"samples\":10,\"served\":0,"
	"\"nearest\":\"EX2\",\"edge_m\":1000,\"edge_without_nearest_m\":30000,"
	"\"second_within_28km\":false,\"second_within_50km\":true}}]}\n";
static const char events[] =
	"{\"epoch\":1700000000,\"gap\":1,\"changes\":[{\"tile\":0,\"status\":\"ok\",\"mode\":5,"
	"\"reason\":0},{\"tile\":1,\"status\":\"witness\",\"mode\":0,\"reason\":7}]}\n";
static const char witness[] =
	"{\"schema\":\"rtkc.witness/1\","
	"\"config\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\","
	"\"epoch\":1700000000,\"allowed\":[0],\"quarantined\":[1]}\n";
static const char vigie[] =
	"{\"schema\":\"rtkc.vbsplus.vigie/1\",\"epoch\":1700000000,\"service\":\"recovering\","
	"\"cluster\":true,\"hybrid\":false,\"reserve\":\"mirror\",\"late_workers\":1,"
	"\"correction_age_s\":2.1,\"anchors\":[{\"tile\":0,\"base\":\"EX1\",\"bases\":[\"EX1\","
	"\"EX2\"]},{\"tile\":1,\"base\":null}],\"witnesses\":[{\"id\":\"CHECK\",\"status\":\"veto\","
	"\"tiles\":[{\"tile\":1,\"distance_m\":155}]}],\"incidents\":[{\"epoch\":1699999999,"
	"\"kind\":\"anchor\",\"tile\":0,\"base\":\"EX1\",\"reason\":null},{\"epoch\":1700000000,"
	"\"kind\":\"clock\",\"tile\":null,\"base\":null,\"reason\":null}],\"radius_m\":300,"
	"\"margin_m\":12,\"served_rovers\":1,\"revision\":\"jet6\"}\n";

static void expect(enum mh_vbs_plus_source source, const char *s, double when, const char *state)
{
	json_t *o = mh_vbs_plus_parse(source, s, strlen(s), when, -1, 0, 0);
	assert(STATE(o, state));
	if (strcmp(state, "ok"))
		assert(json_object_size(o) == (!strcmp(state, "stale") ? 2 : 1));
	json_decref(o);
}

static void parsing(void)
{
	const char *const source[] = {direct, workers, cells, events, witness, vigie};
	for (unsigned int i = 0; i < MH_VP_SOURCES; i++) {
		enum mh_vbs_plus_source kind = (enum mh_vbs_plus_source)i;
		expect(kind, source[i], now, "ok");
		expect(kind, source[i], now-2, "unavailable");
		if (kind != MH_VP_EVENTS)
			expect(kind, source[i], now+30, "stale");
		const char *s = source[i];
		size_t n = strlen(s);
		for (size_t len = 0; len < n - 1; len++) {
			json_t *v = mh_vbs_plus_parse(kind, s, len, now, -1, 0, 0);
			assert(STATE(v, "unavailable"));
			json_decref(v);
		}
		json_t *v = mh_vbs_plus_parse(kind, s, n+1, now, -1, 0, 0);
		assert(STATE(v, "unavailable"));
		json_decref(v);
	}
	assert(!mh_vbs_plus_read(nullptr, NAN, -1, 0, 0));
	assert(!mh_vbs_plus_read(nullptr, now, MH_VP_TILES, 0, 0));
	assert(!mh_vbs_plus_read(nullptr, now, 0, 10, 9));
	expect(MH_VP_VIGIE, "{\"schema\":\"rtkc.vbsplus.vigie/2\",\"epoch\":1700000000}", now, "unavailable");
	expect(MH_VP_VIGIE, "{\"schema\":\"rtkc.vbsplus.vigie/1\",\"epoch\":1700000000,\"epoch\":1700000000}", now, "unavailable");
	expect(MH_VP_VIGIE, "{\"schema\":\"rtkc.vbsplus.vigie/1\",\"epoch\":1700000000,\"rover\":[1,2]}", now, "unavailable");
	expect(MH_VP_VIGIE, "{\"schema\":\"rtkc.vbsplus.vigie/1\",\"epoch\":1700000000,\"served_rovers\":30000}", now, "unavailable");
	expect(MH_VP_VIGIE, "{\"schema\":\"rtkc.vbsplus.vigie/1\",\"epoch\":1700000000,\"served_rovers\":true}", now, "unavailable");
	expect(MH_VP_VIGIE, "{\"schema\":\"rtkc.vbsplus.vigie/1\",\"epoch\":1700000000,\"revision\":\"<script>\"}", now, "unavailable");
	expect(MH_VP_VIGIE, "{\"schema\":\"rtkc.vbsplus.vigie/1\",\"epoch\":1700000000,\"correction_age_s\":1e999}", now, "unavailable");
	expect(MH_VP_VIGIE, "{\"schema\":\"rtkc.vbsplus.vigie/1\",\"epoch\":1700000000,\"service\":\"stopped\"}", now, "ok");
	expect(MH_VP_EVENTS, "{\"epoch\":1700000000,\"gap\":0,\"changes\":[]}\n", now, "unavailable");
	expect(MH_VP_EVENTS, "{\"epoch\":1700000000,\"gap\":0,\"changes\":[{},{}]}\n", now, "unavailable");
	expect(MH_VP_DIRECT, "[[[[[[[[[[[[[[[[[[", now, "unavailable");
	json_t *r = json_loads(direct, 0, nullptr);
	assert(!json_object_set_new(r, "active", json_integer(2)));
	char *bad = json_dumps(r, JSON_COMPACT);
	expect(MH_VP_DIRECT, bad, now, "unavailable");
	free(bad);
	json_decref(r);
	r = json_loads(cells, 0, nullptr);
	json_t *f = json_array_get(GET(r, "features"), 0);
	assert(!json_array_set_new(GET(GET(f, "geometry"), "coordinates"), 0, json_real(181)));
	bad = json_dumps(r, JSON_COMPACT);
	expect(MH_VP_CELLS, bad, now, "unavailable");
	free(bad);
	json_decref(r);
}

static void fixture(const char *file, const char *data, mode_t mode)
{
	FILE *f = fopen(file, "w");
	assert(f && fputs(data, f) >= 0);
	assert(fclose(f) == 0 && chmod(file, mode) == 0);
}

static void status(const char *path, const char *section, const char *expected)
{
	json_t *r = mh_vbs_plus_read(path, now, -1, 0, 0);
	assert(STATE(GET(r, section), expected));
	json_decref(r);
}

static void filesystem(void)
{
	char dir[] = "/tmp/vigie-vp.XXXXXX";
	assert(mkdtemp(dir) && !chdir(dir));
	const char *path = "state.json";
	status(path, "direct", "absent");
	status(nullptr, "direct", "absent");
	status("../state.json", "direct", "unavailable");
	fixture(path, direct, 0644);
	fixture("state.json.workers.json", workers, 0640);
	fixture("state.json.events.jsonl", events, 0640);
	fixture("state.json.cells.geojson", cells, 0640);
	fixture("witness.json", witness, 0644);
	fixture("state.json.vigie.json", vigie, 0640);
	json_t *r = mh_vbs_plus_read(path, now, 1, 1700000000, 1700000000);
	assert(STATE(r, "ok") && EQ(r, "version", "rtkc.vbsplus.direct/2"));
	assert(!GET(GET(r, "witness"), "config"));
	assert(json_array_size(GET(GET(r, "cells"), "items")) == 1);
	json_t *p = json_array_get(GET(GET(r, "cells"), "items"), 0);
	assert(json_number_value(GET(p, "lon")) == 3.5 && EQ(p, "status", "witness"));
	assert(json_array_size(GET(GET(r, "events"), "items")) == 1);
	assert(json_array_size(GET(GET(r, "vigie"), "incidents")) == 0);
	assert(json_array_size(GET(GET(r, "vigie"), "anchors")) == 1);
	assert(json_array_size(GET(GET(r, "vigie"), "witnesses")) == 1);
	json_decref(r);
	r = mh_vbs_plus_read(path, now, -1, 1699999990, 1699999999);
	assert(!json_array_size(GET(GET(r, "events"), "items")));
	assert(json_array_size(GET(GET(r, "vigie"), "incidents")) == 1);
	json_decref(r);
	assert(chmod("state.json.workers.json", 0644) == 0);
	status(path, "workers", "unavailable");
	assert(!link(path, "hard"));
	status(path, "direct", "unavailable");
	assert(!unlink("hard") && !symlink(path, "sym"));
	status("sym", "direct", "unavailable");
	assert(!symlink(dir, "linkdir"));
	status("linkdir/state.json", "direct", "unavailable");
	assert(!mkfifo("pipe", 0600));
	status("pipe", "direct", "unavailable");
	FILE *f = fopen("state.json.events.jsonl", "w");
	assert(f);
	for (int i = 0; i < 5000; i++)
		assert(fputs(events, f) >= 0);
	assert(fclose(f) == 0);
	r = mh_vbs_plus_read(path, now, -1, 0, 0);
	assert(json_is_true(GET(GET(r, "events"), "truncated")));
	assert(json_array_size(GET(GET(r, "events"), "items")) == MH_VP_EVENTS_MAX);
	json_decref(r);
	assert(!truncate(path, 5000));
	status(path, "direct", "unavailable");
	const char *files[] = {path, "state.json.events.jsonl", "state.json.cells.geojson", "state.json.workers.json",
			       "state.json.vigie.json", "witness.json", "sym", "linkdir", "pipe"};
	for (size_t i = 0; i < sizeof files / sizeof files[0]; i++)
		assert(!unlink(files[i]));
	assert(!chdir("/") && !rmdir(dir));
}

int main(void)
{
	parsing();
	filesystem();
	puts("VBS+ : lecture stricte, états, filtres, permissions et bornes OK");
	return 0;
}
