/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include "moteurs_controle.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "mh_common.h"

#define GET(o, k) json_object_get((o), (k))
#define NUM(o, k) json_integer_value(GET((o), (k)))
#define EQ(o, k, v) (json_is_string(GET((o), (k))) && !strcmp(json_string_value(GET((o), (k))), (v)))
#define SET(o, k, v) assert(json_object_set_new((o), (k), (v)) == 0)
#define ADD(o, k, v) assert(json_array_append_new(GET((o), (k)), (v)) == 0)

static const mh_engine_limits standard = {.memory_mib = 1000, .cpu_milli = 1000};

static json_t *fixture(void)
{
	json_t *doc = json_loads(
		"{\"engines\":["
		"{\"id\":\"near\",\"enabled\":null,\"default_enabled\":true,\"connected\":true,"
		"\"mountpoints\":[\"NEAR\"],\"ports\":[22000],\"writes\":[\"near.json\"],\"requires\":[],"
		"\"resources\":{\"cpu_milli\":100,\"memory_mib\":100,\"estimated\":false}},"
		"{\"id\":\"network\",\"enabled\":false,\"connected\":true,\"usage\":\"rtk_network\","
		"\"mountpoints\":[\"VBSP\"],\"ports\":[22102],\"writes\":[\"state.json\"],\"requires\":[\"near\"],"
		"\"resources\":{\"cpu_milli\":600,\"memory_mib\":600,\"estimated\":true}},"
		"{\"id\":\"second\",\"enabled\":false,\"connected\":true,\"usage\":\"rtk_network\","
		"\"mountpoints\":[\"SECOND\"],\"ports\":[],\"writes\":[],\"requires\":[],"
		"\"resources\":{\"cpu_milli\":10,\"memory_mib\":10,\"estimated\":true}},"
		"{\"id\":\"reserved\",\"enabled\":true,\"connected\":false,\"state\":\"serving\"}]}",
		JSON_REJECT_DUPLICATES, nullptr);
	assert(doc);
	return doc;
}

static json_t *evaluate(json_t *doc, const char *target, bool override, mh_engine_limits limits,
			const char *status, bool allowed, bool overridden)
{
	json_t *result = mh_engine_assess(doc, target, override, limits);
	assert(result && json_array_size(GET(result, "conflicts")) == 0);
	assert(GET(result, "allowed") == json_boolean(allowed));
	json_t *budget = GET(result, "budget");
	assert(EQ(budget, "capacity_source", "backoffice") && EQ(budget, "cost_source", "catalog"));
	assert(json_is_null(GET(budget, "engine_capacity")));
	assert(EQ(budget, "status", status) && GET(budget, "overridden") == json_boolean(overridden));
	json_incref(budget);
	json_decref(result);
	return budget;
}

static void thresholds(void)
{
	json_t *doc = fixture();
	json_t *b = evaluate(doc, nullptr, false, standard, "ok", true, false);
	assert(NUM(b, "memory_mib") == 100 && NUM(b, "cpu_milli") == 100);
	assert(json_is_false(GET(b, "estimated")));
	json_decref(b);
	b = evaluate(doc, "network", true, standard, "ok", true, false);
	assert(json_number_value(GET(b, "memory_percent")) == 70.0);
	assert(json_number_value(GET(b, "cpu_percent")) == 70.0);
	assert(json_is_true(GET(b, "estimated")));
	json_decref(b);
	json_t *net = json_array_get(GET(doc, "engines"), 1), *r = GET(net, "resources");
	assert(json_is_false(GET(net, "enabled"))); /* la simulation n'écrit pas le catalogue */
	const char *fields[] = {"cpu_milli", "memory_mib"};
	for (size_t i = 0; i < 2; ++i) {
		SET(r, fields[i], json_integer(601));
		json_decref(evaluate(doc, "network", true, standard, "warning", true, false));
		SET(r, fields[i], json_integer(800));
		json_decref(evaluate(doc, "network", false, standard, "warning", true, false));
		SET(r, fields[i], json_integer(801));
		json_decref(evaluate(doc, "network", false, standard, "refused", false, false));
		json_decref(evaluate(doc, "network", true, standard, "refused", true, true));
		SET(r, fields[i], json_integer(600));
	}
	/* Deux moteurs d'un même usage ne sont pas un conflit en soi. */
	json_t *second = json_array_get(GET(doc, "engines"), 2);
	SET(second, "enabled", json_true());
	SET(net, "recommended", json_true());
	SET(net, "enabled", json_true());
	b = evaluate(doc, "network", false, standard, "warning", true, false);
	assert(NUM(b, "memory_mib") == 710 && NUM(b, "cpu_milli") == 710);
	json_decref(b);
	SET(net, "enabled", json_false());
	SET(net, "state", json_string("recovering"));
	json_decref(evaluate(doc, nullptr, false, standard, "warning", true, false));
	SET(net, "state", json_string("serving"));
	json_decref(evaluate(doc, nullptr, false, standard, "warning", true, false));
	json_decref(doc);
}

static void unknown(void)
{
	json_t *doc = fixture();
	json_t *b = evaluate(doc, "network", true, (mh_engine_limits){0}, "unknown", true, false);
	assert(NUM(b, "memory_mib") == 700 && NUM(b, "cpu_milli") == 700);
	assert(json_is_null(GET(b, "memory_limit_mib")) && json_is_null(GET(b, "cpu_limit_milli")));
	assert(json_is_null(GET(b, "memory_percent")) && json_is_null(GET(b, "cpu_percent")));
	json_decref(b);
	json_t *n = json_array_get(GET(doc, "engines"), 1);
	SET(GET(n, "resources"), "cpu_milli", json_null());
	b = evaluate(doc, "network", false, standard, "unknown", true, false);
	assert(json_is_null(GET(b, "cpu_milli")) && json_is_null(GET(b, "cpu_percent")));
	assert(NUM(b, "memory_mib") == 700 && json_number_value(GET(b, "memory_percent")) == 70);
	json_decref(b);
	assert(json_object_del(n, "resources") == 0);
	b = evaluate(doc, "network", false, standard, "unknown", true, false);
	assert(json_is_null(GET(b, "memory_mib")) && json_is_null(GET(b, "cpu_milli")));
	json_decref(b);
	/* Le minimum connu suffit déjà à dépasser 90 %. */
	mh_engine_limits small = {.memory_mib = 110};
	json_decref(evaluate(doc, "network", false, small, "refused", false, false));
	json_decref(evaluate(doc, "network", true, small, "refused", true, true));
	json_decref(doc);
}

static void conflicts(void)
{
	json_t *doc = fixture(), *net = json_array_get(GET(doc, "engines"), 1);
	ADD(net, "mountpoints", json_string("NEAR"));
	ADD(net, "ports", json_integer(22000));
	ADD(net, "writes", json_string("near.json"));
	ADD(net, "requires", json_string("missing"));
	ADD(net, "requires", json_string("reserved"));
	ADD(net, "requires", json_string("second"));
	/* Un arrêt demandé ne satisfait pas une dépendance. */
	SET(json_array_get(GET(doc, "engines"), 2), "state", json_string("serving"));
	json_decref(evaluate(doc, nullptr, false, standard, "ok", true, false));
	mh_engine_limits tiny = {.memory_mib = 200, .cpu_milli = 200};
	json_t *answer = mh_engine_assess(doc, "network", true, tiny);
	assert(json_is_false(GET(answer, "allowed")) && EQ(GET(answer, "budget"), "status", "refused"));
	assert(json_is_false(GET(GET(answer, "budget"), "overridden")));
	json_t *items = GET(answer, "conflicts");
	assert(json_array_size(items) == 6);
	size_t i;
	json_t *item;
	int ports = 0, files = 0, mounts = 0, dependencies = 0;
	json_array_foreach(items, i, item) {
		assert(EQ(item, "engine", "network"));
		if (EQ(item, "kind", "dependency")) {
			assert(json_equal(GET(item, "resource"), GET(item, "other")));
			dependencies++;
		} else {
			assert(EQ(item, "other", "near"));
			if (EQ(item, "kind", "port") && NUM(item, "resource") == 22000)
				ports++;
			if (EQ(item, "kind", "file") && EQ(item, "resource", "near.json"))
				files++;
			if (EQ(item, "kind", "mountpoint") && EQ(item, "resource", "NEAR"))
				mounts++;
		}
	}
	assert(ports == 1 && files == 1 && mounts == 1 && dependencies == 3);
	json_decref(answer);
	answer = mh_engine_assess(doc, "network", true, standard);
	assert(json_is_false(GET(answer, "allowed")) && EQ(GET(answer, "budget"), "status", "warning"));
	json_decref(answer);
	json_decref(doc);
}

static void bad_inputs(void)
{
	json_t *doc = fixture(), *net = json_array_get(GET(doc, "engines"), 1);
	assert(!mh_engine_assess(doc, "reserved", true, standard));
	assert(!mh_engine_assess(doc, "missing", true, standard));
	assert(!mh_engine_assess(nullptr, nullptr, true, standard));
	json_t *r = GET(net, "resources");
	SET(r, "memory_mib", json_integer(-10));
	assert(!mh_engine_assess(doc, "network", true, standard));
	SET(r, "memory_mib", json_real(1.5));
	assert(!mh_engine_assess(doc, "network", true, standard));
	SET(r, "memory_mib", json_integer(INT64_MAX));
	assert(!mh_engine_assess(doc, "network", true, standard));
	SET(r, "memory_mib", json_integer(1));
	ADD(net, "ports", json_integer(65536));
	assert(!mh_engine_assess(doc, "network", true, standard));
	assert(json_array_clear(GET(net, "ports")) == 0);
	ADD(net, "writes", json_string("../state.json"));
	assert(!mh_engine_assess(doc, "network", true, standard));
	assert(json_array_clear(GET(net, "writes")) == 0);
	SET(net, "id", json_string("near"));
	assert(!mh_engine_assess(doc, nullptr, true, standard));
	json_decref(doc);
}

static void cgroup(void)
{
	/* La limite de la feuille ne peut pas relever celle du parent. */
	mh_engine_limits parent = mh_engine_cap(standard, "419430400", "30000 100000");
	mh_engine_limits child = mh_engine_cap(parent, "max", "80000 100000");
	assert(child.memory_mib == 400 && child.cpu_milli == 300);
	child = mh_engine_cap(parent, "illisible", "max 100000");
	assert(!child.memory_mib && child.cpu_milli == 300);
	mh_engine_limits v = mh_engine_cap(standard, "max", "max 100000");
	assert(v.memory_mib == 1000 && v.cpu_milli == 1000);
	v = mh_engine_cap(v, "536870912", "25000 100000");
	assert(v.memory_mib == 512 && v.cpu_milli == 250);
	v = mh_engine_cap(v, "1073741824", "300000 100000");
	assert(v.memory_mib == 512 && v.cpu_milli == 250);
	v = mh_engine_cap(v, nullptr, "1000 1000000");
	assert(v.memory_mib == 512 && v.cpu_milli == 1);
	v = mh_engine_cap(v, "-1", "100 0");
	assert(!v.memory_mib && !v.cpu_milli);
	v = mh_engine_cap(v, "536870912", "25000 100000");
	assert(!v.memory_mib && !v.cpu_milli);
	v = mh_engine_cap(standard, "92233720368547758080", "18446744073709551615 1000");
	assert(!v.memory_mib && !v.cpu_milli);
	v = mh_engine_cap(standard, "1234x", "max 100000 trailing");
	assert(!v.memory_mib && !v.cpu_milli);
}

static void local(void)
{
	assert(unsetenv("MH_ENGINE_MEMORY_MIB") == 0 && unsetenv("MH_ENGINE_CPU_MILLI") == 0);
	json_t *doc = fixture();
	json_t *initial = mh_engine_control(doc, "network", false);
	assert(initial);
	json_t *before = GET(initial, "budget");
	assert(setenv("MH_ENGINE_MEMORY_MIB", "18446744073709551615", 1) == 0);
	assert(setenv("MH_ENGINE_CPU_MILLI", "-150", 1) == 0);
	json_t *high = mh_engine_control(doc, "network", false);
	assert(json_equal(initial, high));
	json_decref(high);
	assert(setenv("MH_ENGINE_MEMORY_MIB", "1", 1) == 0);
	assert(setenv("MH_ENGINE_CPU_MILLI", "1", 1) == 0);
	json_t *low = mh_engine_control(doc, "network", false);
	json_t *after = GET(low, "budget");
	const char *keys[] = {"memory_limit_mib", "cpu_limit_milli"};
	for (size_t i = 0; i < 2; i++) {
		if (json_is_null(GET(before, keys[i])))
			assert(json_is_null(GET(after, keys[i])));
		else
			assert(NUM(before, keys[i]) >= 1 && NUM(after, keys[i]) == 1);
	}
	if (NUM(before, keys[0]) || NUM(before, keys[1]))
		assert(EQ(after, "status", "refused"));
	else
		assert(EQ(after, "status", "unknown"));
	printf("Capacité visible (0 si inconnue) : %" JSON_INTEGER_FORMAT " Mio, %" JSON_INTEGER_FORMAT
	       " millicœurs\n", NUM(before, keys[0]), NUM(before, keys[1]));
	json_decref(low);
	json_decref(initial);
	json_decref(doc);
}

int main(void)
{
	thresholds();
	unknown();
	conflicts();
	bad_inputs();
	cgroup();
	local();
	puts("Moteurs : conflits, dépendances, budgets, plafonds et confirmation OK");
	return 0;
}
