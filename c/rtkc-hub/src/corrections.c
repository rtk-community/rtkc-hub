/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Le trajet ne manipule que des compteurs et des noms de flux. */
#include "corrections.h"
#include <string.h>

static json_t *field(const json_t *p, const char *k)
{
	json_t *v = json_object_get(p, k);
	return v ? v : json_null();
}

static bool eq(const json_t *p, const char *k, const char *s)
{
	json_t *v = field(p, k);
	return json_string_length(v) == strlen(s) && json_is_string(v) && !strcmp(json_string_value(v), s);
}

static json_int_t count(const json_t *p, const char *k)
{
	json_t *v = field(p, k);
	return json_is_integer(v) && json_integer_value(v) >= 0 ? json_integer_value(v) : 0;
}

json_t *mh_corr_mounts(const json_t *snapshot)
{
	json_t *a = json_array(), *m;
	size_t i;
	json_array_foreach(field(snapshot, "mountpoints"), i, m) {
		json_t *name = field(m, "name");
		if (json_string_length(name) && (eq(m, "type", "near") || eq(m, "type", "near4")))
			json_array_append_new(a, json_pack("{s:O,s:s}", "name", name, "type", "near"));
	}
	return a;
}

static json_t *candidates(json_t *s)
{
	json_t *a = field(s, "bases"), *b, *names = json_array();
	size_t i, n = 0;
	bool valid = json_is_false(field(s, "truncated")) && json_is_array(a) &&
		json_is_integer(field(s, "bases_total")) && count(s, "bases_total") == (json_int_t)json_array_size(a);
	json_array_foreach(a, i, b) {
		if (!json_is_boolean(field(b, "near_candidate")))
			valid = false;
		if (json_is_true(field(b, "near_candidate")) && ++n <= 3)
			json_array_append(names, field(b, "mountpoint"));
	}
	json_t *r = valid ? json_pack("{s:I,s:n,s:O}", "count", (json_int_t)n, "ok", "names",
		n && n <= 3 ? names : json_null()) : json_null();
	json_decref(names);
	return r;
}

typedef struct {
	const char *state, *step, *cause;
} verdict;

static const verdict good = {"ok", nullptr, nullptr}, unknown = {"unknown", nullptr, nullptr};

static verdict ssr(const json_t *p)
{
	if (eq(p, "ssr_status", "error"))
		return (verdict){"broken","hub","ssr_error"};
	if (!json_is_string(field(p, "computed")))
		return (verdict){"warn","from","ssr_waiting"};
	if (count(p, "age") > 300)
		return (verdict){"broken","hub","ssr_no_computation"};
	json_t *src = field(p, "providers");
	if (count(src, "ok") < count(src, "count"))
		return (verdict){"warn","from","ssr_provider_missing"};
	return good;
}

static verdict ginan(const json_t *p)
{
	if (eq(p, "ginan_status", "error"))
		return (verdict){"broken","hub","ginan_error"};
	if (eq(p, "ginan_status", "no_dir"))
		return (verdict){"warn","hub","ginan_no_dir"};
	if (!eq(p, "ginan_status", "written") && !eq(p, "ginan_status", "unchanged"))
		return (verdict){"warn","hub","ginan_not_run"};
	if (!json_is_true(field(p, "ginan_live")))
		return (verdict){"warn","out","ginan_no_stream"};
	return good;
}

static verdict combined(json_t *p)
{
	if (!json_is_true(field(p,"ssr")))
		return ginan(p);
	verdict a = ssr(p), b = ginan(p);
	if (!json_is_true(field(p,"ginan")))
		return a;
	bool ready = !a.cause || !strcmp(a.cause, "ssr_provider_missing");
	if (ready && !b.cause)
		return a;
	if (ready || !b.cause) {
		verdict partial = ready ? b : a;
		partial.state = "warn";
		return partial;
	}
	return !strcmp(b.state, "broken") ? b : a;
}

static verdict assess(const char *k, const mh_corr_input *in)
{
	if (!strcmp(k,"ssr"))
		return combined(in->net);
	if (!strcmp(k,"dir")) {
		json_t *b = field(in->net,"bases");
		if (!count(b,"total"))
			return unknown;
		if (!count(b,"received"))
			return (verdict){"broken","from","bases_none_received"};
		return count(b,"silent") ? (verdict){"warn","from","bases_some_silent"} : good;
	}
	if (!strcmp(k,"near")) {
		json_t *e = in->near;
		if (eq(e,"state","serving"))
			return good;
		if (eq(e,"cause","near_unknown") || eq(e,"cause","near_stale") || !json_is_string(field(e,"cause")))
			return (verdict){"unknown",nullptr,eq(e,"cause","near_stale") ? "near_stale" : "near_unknown"};
		if (eq(e,"cause","near_no_base"))
			return (verdict){"broken","from","near_no_base"};
		if (eq(e,"cause","near_disabled"))
			return (verdict){"broken","out","near_disabled"};
		if (eq(e,"cause","near_not_listed"))
			return (verdict){"warn","out","near_not_listed"};
		return unknown;
	}
	if (!strcmp(k,"tr")) {
		const verdict cases[] = {{"broken","hub","tr_error"},{"broken","hub","tr_rules"},
			{"broken","out","tr_no_output"},{"warn","from","tr_waiting"},{"warn","hub","tr_stale"}};
		for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i)
			if (count(field(in->traffic,"tr"), cases[i].cause))
				return cases[i];
		return good;
	}
	bool plus = !strcmp(k,"vbsp");
	const struct { bool plus; const char *value, *cause; bool warn; } map[] = {
		{true,"stopped","vbsp_stopped",false},{true,"absent","vbsp_absent",false},
		{true,"unavailable","vbsp_unavailable",false},{true,"recovering","vbsp_recovering",true},
		{true,"stale","vbsp_stale",true},{false,"missing_binary","vbs_missing_program",false},
		{false,"invalid","vbs_state_unreadable",false},{false,"stale","vbs_stale",false},
		{false,"degraded","vbs_degraded",true},{false,"configuration_pending","vbs_pending",true},
		{false,"unknown","vbs_pending",true}};
	json_t *e = plus ? in->plus : in->runtime;
	for (size_t i = 0; i < sizeof map / sizeof *map; ++i)
		if (map[i].plus == plus && eq(e,"state",map[i].value))
			return (verdict){map[i].warn ? "warn" : "broken","hub",map[i].cause};
	return eq(e,"state","serving") || eq(e,"state","ready") || eq(e,"state","mixed") ||
		eq(e,"state","passthrough") || eq(e,"state","synthesizing") ? good : unknown;
}

static json_t *observation(const mh_corr_input *in)
{
	json_t *s = field(in->net,"snapshot");
	bool dated = in->snapshot_ms > 0;
	int64_t age = dated && in->now_ms > in->snapshot_ms ? (in->now_ms - in->snapshot_ms) / 1000 : 0;
	const char *state = eq(s,"state","error") ? "error" : !dated ? "unknown" :
		age >= 30 ? "stale" : eq(s,"state","ok") ? "ok" : eq(s,"state","absent") ? "absent" : "unknown";
	return json_pack("{s:s,s:O,s:o}", "state",state, "at", dated ? field(s,"at") : json_null(),
		"age_s",dated ? json_integer(age) : json_null());
}

static void add_mount(json_t *points, json_t *name)
{
	if (json_string_length(name) && json_string_length(name) <= 256)
		json_array_append(points,name);
}

json_t *mh_corr_report(const mh_corr_input *in)
{
	json_t *net = in->net, *obs = observation(in), *bases = field(net,"bases");
	bool live = eq(obs,"state","ok") || eq(obs,"state","absent");
	json_t *doc = json_pack("{s:s,s:O,s:b,s:o,s:O,s:[],s:[]}", "schema","rtkc.corrections/1",
		"at",field(net,"at"), "demo",0, "observed",obs, "bases",live ? bases : json_null(), "lines","off");
	if (!doc)
		return nullptr;
	json_t *groups = field(in->clients,"groups"), *tr = field(in->traffic,"tr");
	json_int_t total = 0, fixed = 0, shown = 0, ntr = 0;
	const char *key;
	json_t *v;
	json_object_foreach(groups,key,v) {
		total += count(v,"total");
		fixed += count(v,"fixed");
	}
	json_object_foreach(tr,key,v)
		ntr += count(tr,key);
	bool mixed = json_is_true(field(net,"ssr")), regional = json_is_true(field(net,"ginan"));
	enum { NEAR, DIR, VBS, PLUS, TR, SSR };
	const char *kinds[] = {"near","dir","vbs","vbsp","tr","ssr"};
	bool on[] = {true,true,in->vbs,json_is_true(field(in->plus,"enabled")),ntr > 0,mixed || regional};
	for (int i = NEAR; i <= SSR; ++i) {
		const char *k = kinds[i];
		if (i == PLUS && (!in->privileged || !on[i])) /* VBS+ éteint : non disponible, donc jamais annoncé */
			continue;
		if (!on[i]) {
			json_array_append_new(field(doc,"off"),json_string(k));
			continue;
		}
		verdict a = assess(k,in);
		if (!live && !(i == SSR && mixed && count(net,"age") > 300 && json_is_string(field(net,"computed"))))
			a = unknown;
		json_t *from = json_null(), *points = json_null(), *detail = json_object();
		if (i == NEAR) {
			if (eq(obs,"state","ok"))
				from = candidates(field(net,"snapshot"));
			points = json_pack("[s]","NEAR");
		} else if (i == DIR && live) {
			from = json_pack("{s:O,s:O,s:O}", "count",field(bases,"total"),"ok",field(bases,"received"),
				"names",field(bases,"names"));
		} else if (i == VBS || i == PLUS) {
			if (i == VBS && live && in->included >= 0)
				from = json_pack("{s:I,s:n,s:n}","count",(json_int_t)in->included,"ok","names");
			points = json_pack("[s]",i == VBS ? in->vbs_mount : "VBSP");
		} else if (i == TR && live) {
			from = json_incref(field(net,"tr_sources"));
		} else if (i == SSR) {
			points = json_array();
			if (mixed) {
				add_mount(points, field(net,"output"));
				from = json_incref(field(net,"providers"));
				json_object_set(detail,"last_computed_at",field(net,"computed"));
			}
			if (regional)
				add_mount(points,field(net,"regional"));
			json_object_set(detail,"ppp_bases",field(net,"ppp"));
		}
		json_object_set(detail,"content",live && i == DIR ? field(net,"content") :
			i == NEAR && eq(obs,"state","ok") ? field(net,"near_content") : json_null());
		json_object_set(detail,"cuts",field(field(in->traffic,"cuts"),k));
		json_t *n = i == TR ? json_integer(ntr) : i == DIR ?
			json_incref(live ? field(in->clients,"requested") : json_null()) :
			json_integer((json_int_t)json_array_size(points));
		json_t *out = json_pack("{s:o,s:o,s:o}","mountpoints",points,"count",n,
			"ok",i == TR && live ? json_integer(count(tr,"ok")) : json_null());
		json_t *res = field(groups,k);
		shown += count(res,"total");
		json_t *rovers = !live ? json_null() : json_is_object(res) ? json_incref(res) :
			json_pack("{s:i,s:i,s:i,s:i,s:i,s:o,s:n}","total",0,"fixed",0,"float",0,"other",0,
				"unknown",0,"fallback",i == VBS ? json_integer(0) : json_null(),"age_median_s");
		json_t *line = json_pack("{s:s,s:s,s:s?,s:s?,s:O,s:o,s:o,s:o,s:o}",
			"kind",k,"state",a.state,"step",a.step,"cause",a.cause,"since_s",
			a.cause && !strcmp(a.cause,"ssr_no_computation") ? field(net,"age") : json_null(),
			"from",from,"out",out,"rovers",rovers,"detail",detail);
		if (json_array_append_new(field(doc,"lines"),line)) {
			json_decref(doc);
			return nullptr;
		}
	}
	json_object_set_new(doc,"rovers",live ? json_pack("{s:I,s:I,s:I}",
		"total",total,"fixed",fixed,"other",total-shown) : json_null());
	return doc;
}
