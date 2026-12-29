/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Contrat commun : les souhaits d'exploitation ne constituent jamais une observation. */
#include "moteurs.h"
#include "moteurs_controle.h"
#include <stdio.h>
#include <string.h>
#include "mh_common.h"

typedef struct {
	const char *id, *name, *mount, *validation, *proof;
	const char *output, *role, *license, *planned_version;
	const char *usage;
	int memory_mib, cpu_milli;
	bool default_on;
	void (*observe)(json_t *, const mh_engine_inputs *);
} engine;

static void text(json_t *doc, const char *key, const char *value)
{
	json_object_set_new(doc, key, value ? json_string(value) : json_null());
}

NODISCARD static bool equals(const json_t *doc, const char *key, const char *value)
{
	const json_t *v = json_object_get(doc, key);
	return json_is_string(v) && json_string_length(v) == strlen(value) && !strcmp(json_string_value(v), value);
}

static void observed(json_t *e, const char *state, const json_t *src)
{
	text(e, "state", state);
	text(e, "cause", !strcmp(state, "serving") ? nullptr : state);
	json_t *ts = json_object_get(src, "epoch");
	if (json_is_integer(ts))
		json_object_set(e, "epoch", ts);
}

/* Sur un relevé tronqué, une présence reste probante. Une absence n'est
 * établie que si le total de la liste concernée est connu et complet. */
NODISCARD static bool complete(const json_t *list, const json_t *total)
{
	return json_is_integer(total) && json_integer_value(total) == (json_int_t)json_array_size(list);
}

NODISCARD static const char *near_cause(const json_t *doc, json_t *indicators)
{
	const json_t *mounts = json_object_get(doc, "mountpoints"), *bases = json_object_get(doc, "bases");
	const json_t *mount_total = json_object_get(doc, "mountpoints_total");
	const json_t *base_total = json_object_get(doc, "bases_total");
	if (!json_is_array(mounts) || !json_is_array(bases) || !json_is_boolean(json_object_get(doc, "truncated")) ||
	    !json_is_integer(mount_total) || json_integer_value(mount_total) < (json_int_t)json_array_size(mounts) ||
	    !json_is_integer(base_total) || json_integer_value(base_total) < (json_int_t)json_array_size(bases))
		return "near_unknown";
	const json_t *point = nullptr;
	size_t i;
	json_t *v;
	json_array_foreach(mounts, i, v) {
		if (!json_is_string(json_object_get(v, "name")) || !json_is_string(json_object_get(v, "type")))
			return "near_unknown";
		if (equals(v, "name", "NEAR")) {
			if (point)
				return "near_unknown";
			point = v;
		}
	}
	if (!point)
		return complete(mounts, mount_total) ? "near_disabled" : "near_unknown";
	if (!equals(point, "type", "near"))
		return "near_disabled";
	json_t *count = json_object_get(point, "rovers");
	if (json_is_integer(count) && json_integer_value(count) >= 0)
		json_object_set(indicators, "rovers", count);
	const json_t *listed = json_object_get(point, "in_sourcetable");
	if (!json_is_true(listed))
		return json_is_false(listed) ? "near_not_listed" : "near_unknown";
	bool active = false;
	json_array_foreach(bases, i, v) {
		const json_t *candidate = json_object_get(v, "near_candidate");
		if (!json_is_boolean(candidate) || !json_string_length(json_object_get(v, "mountpoint")))
			return "near_unknown";
		if (json_is_true(candidate)) {
			if (!json_is_null(json_object_get(v, "exclusion")))
				return "near_unknown";
			active = true;
		}
	}
	if (active)
		return nullptr;
	return complete(bases, base_total) ? "near_no_base" : "near_unknown";
}

static void near_status(json_t *e, const mh_engine_inputs *input)
{
	const json_t *doc = input->virtuals;
	const int64_t at = input->virtuals_ms;
	/* Le poller garde les anciennes listes en cas d'erreur. Un état autre
	 * que « ok », même récent, ne confirme ni l'activation ni les bases. */
	if (!equals(doc, "state", "ok") || at <= 0 || at > input->now_ms) {
		text(e, "cause", "near_unknown");
		return;
	}
	json_object_set_new(e, "epoch", json_integer(at / 1000));
	if (input->now_ms - at >= 30000) {
		observed(e, "stale", nullptr);
		text(e, "cause", "near_stale");
		return;
	}
	const char *cause = near_cause(doc, json_object_get(e, "indicators"));
	if (cause)
		text(e, "cause", cause);
	else
		observed(e, "serving", nullptr);
}

bool mh_vbs_plus_publishes(const json_t *observed)
{
	return equals(json_object_get(observed, "direct"), "state", "ok");
}

void mh_vbs_plus_effective(json_t *desired, const json_t *observed)
{
	if (json_is_true(json_object_get(desired, "enabled")) && !mh_vbs_plus_publishes(observed))
		json_object_set_new(desired, "enabled", json_false());
}

static void vbs_plus_status(json_t *e, const mh_engine_inputs *input)
{
	const json_t *s = input->observed;
	json_t *d = json_object_get(s, "direct"), *v = json_object_get(s, "vigie");
	json_t *wanted = json_object_get(input->desired, "enabled");
	if (json_is_boolean(wanted))
		json_object_set(e, "enabled", wanted);
	json_object_set_new(e, "settings_schema", mh_engine_schema());
	json_object_set_new(e, "capabilities", json_pack("[sssss]", "status", "map", "journal", "witnesses", "settings"));
	text(e, "status_url", "/api/v1/vbs-plus/status");
	text(e, "settings_url", "/api/v1/vbs-plus/settings");
	bool fresh = equals(d, "state", "ok"), extended = equals(v, "state", "ok");
	if (extended && equals(v, "service", "stopped")) {
		observed(e, "stopped", v);
		return;
	}
	if (!fresh) {
		if (extended && equals(v, "service", "recovering"))
			observed(e, "recovering", v);
		else if (equals(d, "state", "stale") || equals(v, "state", "stale"))
			observed(e, "stale", equals(d, "state", "stale") ? d : v);
		else if (equals(d, "state", "absent") && (!v || equals(v, "state", "absent")))
			observed(e, "absent", nullptr);
		return;
	}
	if (extended && equals(v, "service", "recovering"))
		observed(e, "recovering", v);
	else if (json_integer_value(json_object_get(d, "down")) > 0)
		observed(e, "recovering", d);
	else if ((extended && equals(v, "service", "serving")) || json_integer_value(json_object_get(d, "active")) > 0)
		observed(e, "serving", d);
	else
		observed(e, "unavailable", d);
	if (extended) {
		json_t *ind = json_object_get(e, "indicators");
		json_t *nr = json_object_get(v, "served_rovers"), *age = json_object_get(v, "correction_age_s");
		if (json_is_integer(nr))
			json_object_set(ind, "rovers", nr);
		if (json_is_number(age))
			json_object_set(ind, "correction_age_s", age);
	}
}

/* Les emplacements réservés n'annoncent aucun point de montage. */
static const engine catalog[] = {
	{.id="near", .usage="rtk_near", .memory_mib=16, .cpu_milli=20,
	 .name="NEAR", .mount="NEAR", .default_on=true, .output="corrections", .observe=near_status,
	 .validation="base_relay"},
	{.id="vbs", .usage="rtk_network", .memory_mib=512, .cpu_milli=1000,
	 .name="VBS", .output="corrections", .role="virtual_station"},
	{.id="vbs-plus", .usage="rtk_network", .memory_mib=1024, .cpu_milli=1500,
	 .name="VBS+", .mount="VBSP", .validation="unvalidated",
	 .output="corrections", .observe=vbs_plus_status},
	{.id="ppp", .usage="ppp_ssr", .memory_mib=2048, .cpu_milli=2000,
	 .name="PPP", .output="corrections", .role="precise_positioning"},
	{.id="ssr", .usage="ppp_ssr", .memory_mib=1024, .cpu_milli=1000,
	 .name="SSR", .output="corrections", .role="state_space"},
	{.id="mrtklib", .usage="ppp_ssr", .memory_mib=1024, .cpu_milli=1000,
	 .name="MRTKLIB", .output="corrections", .role="ppp_rtk",
	 .validation="unvalidated", .license="BSD-2-Clause", .planned_version="v0.7.20"},
	{.id="rtklib-ex", .usage="base_control", .memory_mib=512, .cpu_milli=500,
	 .name="RTKLIB-EX", .output="positions_and_checks", .role="position_control",
	 .validation="unvalidated", .license="BSD-2-Clause", .planned_version="v2.5.1"},
};

bool mh_engine_match(const char *usage, const char *id)
{
	for (size_t i = 0; i < sizeof catalog / sizeof *catalog; ++i)
		if (catalog[i].observe && !strcmp(usage, catalog[i].usage) && !strcmp(id, catalog[i].id))
			return true;
	return false;
}

/* Le conseil configuré reste mémorisé. Le badge et les montages proposés
 * au client doivent, eux, être fondés sur la même disponibilité. */
NODISCARD static bool available(const json_t *e, const mh_engine_inputs *inputs)
{
	if (!json_is_true(json_object_get(e, "connected")) || !equals(e, "state", "serving"))
		return false;
	if (equals(e, "id", "near"))
		return true;
	if (!json_is_true(json_object_get(e, "enabled")))
		return false;
	if (!equals(e, "id", "vbs-plus"))
		return true;
	/* Un réglage non appliqué ou une ancienne publication ne suffit pas. */
	const json_t *v = json_object_get(inputs->observed, "vigie");
	json_int_t rev = json_integer_value(json_object_get(inputs->desired, "revision"));
	char wanted[32];
	snprintf(wanted, sizeof wanted, "%" JSON_INTEGER_FORMAT, rev);
	return rev >= 1 && equals(v, "state", "ok") && equals(v, "service", "serving") &&
		equals(v, "revision", wanted) &&
		json_integer_value(json_object_get(json_object_get(inputs->observed, "direct"), "active")) > 0;
}

json_t *mh_engines(const mh_engine_inputs *inputs)
{
	json_t *doc = json_pack("{s:s,s:[]}", "schema", "rtkc.engines/1", "engines");
	json_t *preferences = inputs->preferences ? json_incref(inputs->preferences) : mh_engine_preferences(nullptr);
	if (!doc || !preferences || json_object_update(doc, preferences)) {
		json_decref(doc);
		json_decref(preferences);
		return nullptr;
	}
	json_decref(preferences);
	for (size_t i = 0; i < sizeof catalog / sizeof *catalog; ++i) {
		const engine *src = &catalog[i];
		json_t *e = json_pack("{s:s,s:s,s:b,s:b,s:n,s:n,s:[],s:[],s:[],s:n,s:n,s:{s:n,s:n,s:n}}",
			"id", src->id, "name", src->name, "connected", src->observe != nullptr,
			"default_enabled", src->default_on, "enabled", "epoch", "mountpoints", "capabilities",
			"settings_schema", "status_url", "settings_url", "indicators", "rovers",
			"correction_age_s", "availability");
		if (!e) {
			json_decref(doc);
			return nullptr;
		}
		text(e, "usage", src->usage);
		json_object_set_new(e, "resources", json_pack("{s:i,s:i,s:b}",
			"memory_mib", src->memory_mib, "cpu_milli", src->cpu_milli, "estimated", 1));
		json_object_set_new(e, "ports", json_array());
		json_object_set_new(e, "writes", json_array());
		json_object_set_new(e, "requires", json_array());
		if (!strcmp(src->id, "vbs-plus")) {
			json_object_set_new(e, "ports", json_pack("[i]", 22102));
			json_object_set_new(e, "writes", json_pack("[ssssss]", "state.json", "state.json.workers.json",
				"state.json.vigie.json", "state.json.cells.geojson", "state.json.events.jsonl", "witness.json"));
		}
		text(e, "validation", src->validation);
		text(e, "output", src->output);
		text(e, "role", src->role);
		text(e, "license", src->license);
		text(e, "planned_version", src->planned_version);
		text(e, "proof", src->proof);
		observed(e, "unavailable", nullptr);
		if (src->mount)
			json_array_append_new(json_object_get(e, "mountpoints"), json_string(src->mount));
		if (src->observe) {
			json_array_append_new(json_object_get(e, "capabilities"), json_string("status"));
			src->observe(e, inputs);
		}
		bool selected = equals(json_object_get(doc, "recommendations"), src->usage, src->id);
		json_object_set_new(e, "recommended", json_boolean(selected && available(e, inputs)));
		if (json_array_append_new(json_object_get(doc, "engines"), e)) {
			json_decref(doc);
			return nullptr;
		}
	}
	json_t *vbs = mh_engine_get(doc, "vbs-plus");
	if (json_object_set_new(doc, "control", mh_engine_control(doc, nullptr, false)) ||
	    json_object_set_new(vbs, "preflight", mh_engine_control(doc, "vbs-plus", false))) {
		json_decref(doc);
		return nullptr;
	}
	return doc;
}

json_t *mh_engine_get(const json_t *contract, const char *id)
{
	size_t i;
	json_t *e;
	if (!id)
		return nullptr;
	json_array_foreach(json_object_get(contract, "engines"), i, e)
		if (equals(e, "id", id))
			return e;
	return nullptr;
}

json_t *mh_engine_mounts(const mh_engine_inputs *inputs)
{
	json_t *doc = mh_engines(inputs);
	if (!doc)
		return nullptr;
	json_t *reply = mh_engine_choices(doc, inputs);
	json_decref(doc);
	return reply;
}

json_t *mh_engine_choices(const json_t *doc, const mh_engine_inputs *inputs)
{
	json_t *reply = json_pack("{s:[],s:[]}", "mountpoints", "choices");
	size_t i;
	json_t *e;
	json_array_foreach(json_object_get(doc, "engines"), i, e) {
		if (!equals(e, "output", "corrections") || !available(e, inputs))
			continue;
		size_t j;
		json_t *mount;
		json_array_foreach(json_object_get(e, "mountpoints"), j, mount) {
			json_t *item = json_pack("{s:O,s:O,s:O,s:O,s:O}", "mountpoint", mount,
				"id", json_object_get(e, "id"), "name", json_object_get(e, "name"),
				"usage", json_object_get(e, "usage"), "recommended", json_object_get(e, "recommended"));
			if (json_array_append_new(json_object_get(reply, "choices"), item) ||
			    json_array_append(json_object_get(reply, "mountpoints"), mount)) {
				json_decref(reply);
				return nullptr;
			}
		}
	}
	return reply;
}
