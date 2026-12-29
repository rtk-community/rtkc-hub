/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include "corrections.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void check(const mh_corr_input *in, size_t i, const char *state, const char *cause)
{
	json_t *doc = mh_corr_report(in);
	assert(doc);
	json_t *v = json_array_get(json_object_get(doc,"lines"),i);
	assert(v && !strcmp(json_string_value(json_object_get(v,"state")),state));
	json_t *why = json_object_get(v,"cause");
	assert(cause ? json_is_string(why) && !strcmp(json_string_value(why),cause) : json_is_null(why));
	json_decref(doc);
}

static void cas(mh_corr_input *in, size_t i, const char *etat, const char *cause, const char *etape)
{
	check(in,i,etat,cause);
	json_t *doc = mh_corr_report(in);
	json_t *v = json_array_get(json_object_get(doc,"lines"),i);
	json_t *step = json_object_get(v,"step");
	assert(etape ? json_is_string(step) && !strcmp(json_string_value(step),etape) : json_is_null(step));
	json_decref(doc);
}

static void causes(mh_corr_input in)
{
	json_t *net = in.net = json_deep_copy(in.net);
	json_t *bases = json_object_get(net,"bases");
	json_object_set_new(bases,"received",json_integer(0));
	cas(&in,1,"broken","bases_none_received","from");
	json_object_set_new(bases,"received",json_integer(2));
	json_object_set_new(bases,"silent",json_integer(1));
	cas(&in,1,"warn","bases_some_silent","from");
	const struct {const char *why, *state, *step;} near_cases[] = {
		{"near_unknown","unknown",nullptr},{"near_stale","unknown",nullptr},
		{"near_no_base","broken","from"},{"near_disabled","broken","out"},
		{"near_not_listed","warn","out"}
	};
	for (size_t i = 0; i < sizeof near_cases / sizeof *near_cases; ++i) {
		in.near = json_pack("{s:s}", "cause",near_cases[i].why);
		cas(&in,0,near_cases[i].state,near_cases[i].why,near_cases[i].step);
		json_decref(in.near);
	}
	in.near = nullptr;
	const struct {const char *state, *why, *verdict;} engines[] = {
		{"missing_binary","vbs_missing_program","broken"},{"invalid","vbs_state_unreadable","broken"},
		{"stale","vbs_stale","broken"},{"degraded","vbs_degraded","warn"},
		{"unknown","vbs_pending","warn"},{"configuration_pending","vbs_pending","warn"}
	};
	for (size_t i = 0; i < sizeof engines / sizeof *engines; ++i) {
		in.runtime = json_pack("{s:s}","state",engines[i].state);
		cas(&in,2,engines[i].verdict,engines[i].why,"hub");
		json_decref(in.runtime);
	}
	in.runtime = nullptr;
	const struct {const char *state, *why, *verdict;} plus[] = {
		{"stopped","vbsp_stopped","broken"},{"absent","vbsp_absent","broken"},
		{"unavailable","vbsp_unavailable","broken"},{"recovering","vbsp_recovering","warn"},
		{"stale","vbsp_stale","warn"}
	};
	for (size_t i = 0; i < sizeof plus / sizeof *plus; ++i) {
		in.plus = json_pack("{s:b,s:s}","enabled",1,"state",plus[i].state);
		cas(&in,3,plus[i].verdict,plus[i].why,"hub");
		json_decref(in.plus);
	}
	in.plus = json_pack("{s:b,s:s}","enabled",1,"state","ready");
	const struct {const char *why, *state, *step;} rules[] = {
		{"tr_error","broken","hub"},{"tr_rules","broken","hub"},{"tr_no_output","broken","out"},
		{"tr_waiting","warn","from"},{"tr_stale","warn","hub"}
	};
	for (size_t i = 0; i < sizeof rules / sizeof *rules; ++i) {
		in.traffic = json_pack("{s:{s:i,s:i}}","tr","ok",3,rules[i].why,1);
		cas(&in,4,rules[i].state,rules[i].why,rules[i].step);
		json_t *doc = mh_corr_report(&in);
		json_t *out = json_object_get(json_array_get(json_object_get(doc,"lines"),4),"out");
		assert(json_integer_value(json_object_get(out,"count")) == 4);
		assert(json_integer_value(json_object_get(out,"ok")) == 3);
		json_decref(doc);
		json_decref(in.traffic);
	}
	in.traffic = json_pack("{s:{s:i}}","tr","ok",4);
	for (int age = 299; age <= 301; ++age) {
		json_object_set_new(net,"age",json_integer(age));
		cas(&in,5,age <= 300 ? "ok" : "broken",age <= 300 ? nullptr : "ssr_no_computation",
			age <= 300 ? nullptr : "hub");
	}
	json_object_set_new(net,"age",json_integer(0));
	json_object_set_new(net,"providers",json_pack("{s:i,s:i}","ok",1,"count",2));
	cas(&in,5,"warn","ssr_provider_missing","from");
	json_object_set_new(net,"computed",json_null());
	cas(&in,5,"warn","ssr_waiting","from");
	json_object_set_new(net,"ssr_status",json_string("error"));
	cas(&in,5,"broken","ssr_error","hub");
	json_object_set_new(net,"ssr",json_false());
	json_object_set_new(net,"ginan",json_true());
	cas(&in,5,"warn","ginan_not_run","hub");
	json_object_set_new(net,"ginan_status",json_string("error"));
	cas(&in,5,"broken","ginan_error","hub");
	json_object_set_new(net,"ginan_status",json_string("no_dir"));
	cas(&in,5,"warn","ginan_no_dir","hub");
	json_object_set_new(net,"ginan_status",json_string("written"));
	cas(&in,5,"warn","ginan_no_stream","out");
	json_decref(in.traffic);
	json_decref(in.plus);
	json_decref(net);
}

static void effectifs(mh_corr_input in)
{
	in.net = json_deep_copy(in.net);
	json_t *snap = json_object_get(in.net,"snapshot");
	json_t *bases = json_array();
	json_object_set_new(snap,"bases",bases);
	const int nombres[] = {0,1,3,4,5000};
	for (size_t i = 0; i < sizeof nombres / sizeof *nombres; ++i) {
		const int n = nombres[i];
		while (json_array_size(bases) < (size_t)n) {
			char nom[32];
			snprintf(nom,sizeof nom,"BASE%zu",json_array_size(bases));
			assert(!json_array_append_new(bases,json_pack("{s:b,s:s}","near_candidate",1,"mountpoint",nom)));
		}
		json_object_set_new(snap,"truncated",json_false());
		json_object_set_new(snap,"bases_total",json_integer(n));
		json_t *doc = mh_corr_report(&in);
		json_t *from = json_object_get(json_array_get(json_object_get(doc,"lines"),0),"from");
		json_t *count = json_object_get(from,"count"), *names = json_object_get(from,"names");
		assert(json_is_integer(count) && json_integer_value(count) == n);
		assert(n && n <= 3 ? json_array_size(names) == (size_t)n : json_is_null(names));
		json_decref(doc);
	}
	for (int i = 0; i < 3; ++i) {
		json_object_set_new(snap,"truncated",json_boolean(i == 0));
		json_object_set_new(snap,"bases_total",i == 1 ? json_null() : json_integer(i ? -1 : 5000));
		json_t *doc = mh_corr_report(&in);
		assert(json_is_null(json_object_get(json_array_get(json_object_get(doc,"lines"),0),"from")));
		json_decref(doc);
	}
	json_decref(in.net);
}

/* Les essais de la page comparent leurs doublures aux objets émis par le rapport. */
static void exemples(const mh_corr_input *base)
{
	mh_corr_input in = *base;
	in.privileged = false;
	json_t *liste = json_array();
	assert(liste);
	json_object_set_new(in.net,"at",json_string("2026-01-01T10:00:29Z"));
	json_object_set_new(in.net,"bases",json_pack("{s:i,s:i,s:i,s:n}","total",42,"received",42,"silent",0,"names"));
	json_object_set_new(in.net,"providers",json_pack("{s:i,s:i,s:n}","count",3,"ok",3,"names"));
	json_object_set_new(in.net,"tr_sources",json_pack("{s:i,s:i,s:n}","count",4,"ok",4,"names"));
	json_object_set_new(in.net,"content",json_pack("{s:i,s:i,s:i,s:i,s:i}",
		"measured",42,"msm7",40,"msm4",1,"neither",1,"no_position",0));
	json_object_set_new(in.runtime,"state",json_string("serving"));
	json_object_set_new(in.traffic,"tr",json_pack("{s:i}","ok",4));
	json_object_set_new(in.traffic,"cuts",json_pack("{s:{s:i,s:i,s:i}}","ssr","covered_s",86400,"count",1,"seconds",60));
	json_object_set_new(in.clients,"requested",json_integer(2));
	assert(json_array_append_new(liste,mh_corr_report(&in)) == 0);
	json_object_set_new(in.net,"age",json_integer(720));
	json_object_set_new(in.net,"bases",json_pack("{s:i,s:i,s:i,s:n}","total",42,"received",41,"silent",1,"names"));
	json_object_set_new(in.traffic,"tr",json_pack("{s:i,s:i}","ok",3,"tr_no_output",1));
	json_object_set_new(in.runtime,"state",json_string("missing_binary"));
	assert(json_array_append_new(liste,mh_corr_report(&in)) == 0);
	json_object_set_new(in.traffic,"tr",json_pack("{s:i}","tr_error",4));
	assert(json_array_append_new(liste,mh_corr_report(&in)) == 0);
	json_object_set_new(in.near,"state",json_string("absent"));
	json_object_set_new(in.near,"cause",json_string("near_no_base"));
	assert(json_array_append_new(liste,mh_corr_report(&in)) == 0);
	in.snapshot_ms = 0;
	json_object_set_new(in.net,"age",json_integer(24));
	assert(json_array_append_new(liste,mh_corr_report(&in)) == 0);
	assert(json_dumpf(liste, stdout, JSON_COMPACT) == 0);
	json_decref(liste);
}

int main(int argc, char **argv)
{
	json_t *snap = json_pack("{s:s,s:s,s:[{s:s,s:s}]}","state","ok","at","2026-01-01T10:00:00Z",
		"mountpoints","type","near4","name","NEAR4");
	json_t *mp = mh_corr_mounts(snap);
	assert(json_array_size(mp) == 1);
	json_decref(mp);
	mh_corr_input in = {.now_ms=100000,.snapshot_ms=71000,.privileged=true,.vbs=true,.vbs_mount="VBS",
		.net=json_pack("{s:o,s:{s:i,s:i},s:b,s:s,s:s,s:i}","snapshot",snap,"bases","total",3,
			"received",3,"ssr",1,"output","SSR","computed","2026-01-01T09:55:00Z","age",300),
		.clients=json_pack("{s:{s:{s:i,s:i}}}","groups","vbsp","total",2,"fixed",1),
		.near=json_pack("{s:s}","state","serving"),
		.plus=json_pack("{s:b,s:s}","enabled",1,"state","recovering"),
		.traffic=json_pack("{s:{s:i,s:i}}","tr","ok",3,"tr_waiting",1),
		.runtime=json_pack("{s:s}","state","missing_binary")};
	if (argc == 2 && !strcmp(argv[1], "--exemples")) {
		exemples(&in);
		json_decref(in.net);
		json_decref(in.clients);
		json_decref(in.near);
		json_decref(in.plus);
		json_decref(in.runtime);
		json_decref(in.traffic);
		return 0;
	}
	assert(argc == 1);
	causes(in);
	effectifs(in);
	check(&in,0,"ok",nullptr);
	check(&in,1,"ok",nullptr);
	check(&in,2,"broken","vbs_missing_program");
	check(&in,3,"warn","vbsp_recovering");
	check(&in,4,"warn","tr_waiting");
	check(&in,5,"ok",nullptr);
	json_object_set_new(in.net,"age",json_integer(301));
	check(&in,5,"broken","ssr_no_computation");
	for (int i = 30; i <= 31; ++i) {
		in.snapshot_ms = in.now_ms - i * 1000;
		json_t *doc = mh_corr_report(&in);
		assert(json_is_null(json_object_get(doc,"bases")) && json_is_null(json_object_get(doc,"rovers")));
		json_decref(doc);
		check(&in,1,"unknown",nullptr);
		check(&in,5,"broken","ssr_no_computation");
	}
	in.snapshot_ms = in.now_ms + 1000;
	json_object_set_new(in.net,"ginan",json_true());
	json_object_set_new(in.net,"ginan_live",json_true());
	json_object_set_new(in.net,"ginan_status",json_string("written"));
	check(&in,5,"warn","ssr_no_computation");
	json_object_set_new(in.net,"computed",json_null());
	check(&in,5,"warn","ssr_waiting");
	/* VBS+ éteint : absent des lignes et de la liste « off », même pour l'exploitation. */
	json_object_set_new(in.plus,"enabled",json_false());
	json_t *doc = mh_corr_report(&in);
	char *lu = json_dumps(doc,JSON_COMPACT);
	assert(lu && !strstr(lu,"vbsp"));
	free(lu);
	json_decref(doc);
	json_object_set_new(in.plus,"enabled",json_true());
	in.privileged = false;
	doc = mh_corr_report(&in);
	assert(json_array_size(json_object_get(doc,"lines")) == 5);
	assert(json_integer_value(json_object_get(json_object_get(doc,"rovers"),"other")) == 2);
	json_decref(doc);
	json_decref(in.net);
	json_decref(in.clients);
	json_decref(in.near);
	json_decref(in.plus);
	json_decref(in.runtime);
	json_decref(in.traffic);
	puts("Trajet des corrections : contrôles réussis");
}
