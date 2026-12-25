/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include "corrections.h"
#include <assert.h>
#include <stdio.h>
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

int main(void)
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
	in.privileged = false;
	json_t *doc = mh_corr_report(&in);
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
