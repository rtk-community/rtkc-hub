/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include "vbs_runtime.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void check(const char *state, double t)
{
	json_t *v = mh_vbs_runtime(true, true, "./vbsd", ".", t);
	assert(v);
	assert(!strcmp(json_string_value(json_object_get(v, "state")), state));
	assert(!json_object_get(v, "lat") && !json_object_get(json_object_get(v, "usage"), "lat"));
	json_decref(v);
}

static void save(json_t *v)
{
	assert(!json_dump_file(v, "runtime.json", 0));
}

/* État écrit par le lanceur (moteur-etat.json) : `gabarit` avec la date, la consigne, l'état, les chutes, le
 * code et la cause. */
static void lanceur(int at, const char *order, const char *engine, int falls, const char *code, const char *cause)
{
	FILE *f = fopen("moteur-etat.json", "w");
	assert(f);
	fprintf(f, "{\"schema_version\":1,\"at\":%d,\"order\":\"%s\",\"engine\":\"%s\",\"started_at\":90,\"falls\":%d,"
		   "\"exit_code\":%s,\"cause\":\"%s\",\"version\":\"0810\",\"mrtklib\":\"<b>\",\"lat\":47.1,"
		   "\"address\":\"172.18.0.9 172.19.0.2\",\"launched_at\":80}\n", at, order, engine, falls, code, cause);
	assert(!fclose(f));
}

static void engine_is(const char *state, const char *cause, bool executable, double now)
{
	json_t *v = mh_vbs_engine(executable, "./vbsd", now);
	assert(v && !strcmp(json_string_value(json_object_get(v, "state")), state));
	const char *c = json_string_value(json_object_get(v, "cause"));
	assert(cause ? c && !strcmp(c, cause) : !c);
	assert(!json_object_get(v, "lat") && !json_object_get(v, "address"));
	json_decref(v);
}

static void engine_checks(void)
{
	char mark[256];
	engine_is("absent", nullptr, false, 100);
	engine_is("unknown", nullptr, true, 100);
	mh_vbs_engine_mark("./vbsd", mark);
	assert(!*mark);
	lanceur(100, "repos", "stopped", 0, "null", "");
	engine_is("off", nullptr, true, 160);
	engine_is("silent", nullptr, true, 161);
	engine_is("invalid", nullptr, true, 98);
	engine_is("absent", nullptr, false, 100);
	mh_vbs_engine_mark("./vbsd", mark);
	assert(!strncmp(mark, "# ", 2) && strstr(mark, "172.18.0.9 172.19.0.2, lancé à 80.") && !strchr(mark, '\n'));
	json_t *v = mh_vbs_engine(true, "./vbsd", 103);
	assert(json_real_value(json_object_get(v, "age_s")) == 3.0 && json_is_null(json_object_get(v, "exit_code")));
	assert(!strcmp(json_string_value(json_object_get(v, "version")), "0810"));
	assert(json_is_null(json_object_get(v, "mrtklib")));
	json_decref(v);
	lanceur(100, "attente", "stopped", 0, "null", "");
	engine_is("off", nullptr, true, 100);
	lanceur(100, "demande", "waiting", 0, "null", "");
	engine_is("waiting", nullptr, true, 100);
	lanceur(100, "demande", "starting", 0, "null", "");
	engine_is("starting", nullptr, true, 100);
	lanceur(100, "demande", "starting", 1, "1", "port_busy");
	engine_is("failed", "port_busy", true, 100);
	lanceur(100, "demande", "failed", 1, "137", "killed");
	engine_is("failed", "killed", true, 100);
	lanceur(100, "demande", "running", 1, "137", "frozen");
	engine_is("running", "frozen", true, 100);
	lanceur(100, "demande", "running", 1, "1", "47.1234 -1.5");
	engine_is("running", nullptr, true, 100);
	lanceur(100, "arret", "stopped", 0, "null", "");
	engine_is("silent", nullptr, true, 100);
	lanceur(100, "autre", "running", 0, "null", "");
	engine_is("invalid", nullptr, true, 100);
	lanceur(100, "demande", "running", -1, "null", "");
	engine_is("invalid", nullptr, true, 100);
	FILE *f = fopen("moteur-etat.json", "w");
	assert(f && fputs("{", f) >= 0 && !fclose(f));
	engine_is("invalid", nullptr, true, 100);
	mh_vbs_engine_mark("./vbsd", mark);
	assert(!*mark && !unlink("moteur-etat.json"));
}

int main(void)
{
	char dir[] = "/tmp/vbs-runtime-XXXXXX", doc[512];
	assert(mkdtemp(dir) && !chdir(dir));
	engine_checks();
	check("unknown", 100);
	assert(mh_vbs_manifest("abc", 3, "abc", 3, doc) > 0);
	assert(strstr(doc, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
	json_t *m = json_loads(doc, 0, nullptr);
	assert(m);
	json_t *r = json_loads("{\"schema_version\":1,\"generated_at\":100,\"lat\":1,"
		"\"capabilities\":{\"zones\":false,\"live_gnss_age\":true,\"reference_reload\":true},"
		"\"limits\":{\"tiles\":64,\"clients\":256,\"feeds\":256},"
		"\"usage\":{\"tiles\":0,\"clients\":0,\"feeds\":0,\"lat\":42},"
		"\"max_observation_age_s\":3,\"rejected_stale_epochs\":0,\"inside_hull_required\":true,"
		"\"modes\":{\"synthesizing\":0,\"passthrough\":0,\"degraded\":0},"
		"\"clients_by_mode\":{\"synthesizing\":0,\"passthrough\":0,\"degraded\":0}}", 0, nullptr);
	assert(r && !json_object_set(r, "reference_generation", json_object_get(m, "generation")));
	save(r);
	check("configuration_pending", 100);
	assert(!json_dump_file(m, "reference-manifest.json", 0));
	check("ready", 100);
	/* Interrupteur éteint, programme absent : l'état le dit, sans lire le rapport. */
	json_t *v = mh_vbs_runtime(false, true, "./vbsd", ".", 100);
	assert(!strcmp(json_string_value(json_object_get(v, "state")), "disabled"));
	json_decref(v);
	v = mh_vbs_runtime(true, false, "./vbsd", ".", 100);
	assert(!strcmp(json_string_value(json_object_get(v, "state")), "missing_binary"));
	json_decref(v);
	/* Capacités annoncées : rendues telles quelles ; absentes, null (« non disponible avec ce moteur »). */
	v = mh_vbs_runtime(true, true, "./vbsd", ".", 100);
	json_t *cap = json_object_get(v, "capabilities");
	assert(json_is_false(json_object_get(cap, "zones")) && json_is_true(json_object_get(cap, "live_gnss_age")));
	json_decref(v);
	json_t *saved = json_deep_copy(json_object_get(r, "capabilities"));
	assert(saved && !json_object_del(r, "capabilities"));
	save(r);
	v = mh_vbs_runtime(true, true, "./vbsd", ".", 100);
	cap = json_object_get(v, "capabilities");
	assert(!strcmp(json_string_value(json_object_get(v, "state")), "ready"));
	assert(json_is_null(json_object_get(cap, "zones")) && json_is_null(json_object_get(cap, "reference_reload")));
	assert(!json_object_get(v, "metrics"));
	json_decref(v);
	/* Mesures : seules les clés connues, positives et finies passent ; un processus en panne dégrade. */
	assert(!json_object_set_new(r, "metrics", json_pack("{s:i,s:i,s:f,s:i,s:s}", "workers", 2, "healthy_workers", 1,
								 "max_loop_ms", 1.5, "lat", 45, "links", "x")));
	save(r);
	v = mh_vbs_runtime(true, true, "./vbsd", ".", 100);
	json_t *x = json_object_get(v, "metrics");
	assert(!strcmp(json_string_value(json_object_get(v, "state")), "degraded"));
	assert(json_integer_value(json_object_get(x, "workers")) == 2 && !json_object_get(x, "lat") &&
	       !json_object_get(x, "links"));
	json_decref(v);
	assert(!json_object_del(r, "metrics") && !json_object_set_new(r, "capabilities", saved));
	save(r);
	check("invalid", 98);
	check("stale", 109);
	json_t *usage = json_object_get(r, "usage"), *modes = json_object_get(r, "modes");
	assert(!json_object_set_new(usage, "tiles", json_integer(1)));
	save(r);
	check("invalid", 100);
	assert(!json_object_set_new(modes, "passthrough", json_integer(1)));
	save(r);
	check("passthrough", 100);
	assert(!json_object_set_new(modes, "synthesizing", json_integer(1)));
	assert(!json_object_set_new(usage, "tiles", json_integer(2)));
	save(r);
	check("mixed", 100);
	assert(!json_object_set_new(modes, "passthrough", json_integer(0)));
	assert(!json_object_set_new(usage, "tiles", json_integer(1)));
	save(r);
	check("synthesizing", 100);
	assert(!json_object_set_new(usage, "clients", json_integer(257)));
	save(r);
	check("invalid", 100);
	assert(!truncate("runtime.json", 20000));
	check("invalid", 100);
	json_decref(m);
	json_decref(r);
	assert(!unlink("runtime.json") && !unlink("reference-manifest.json"));
	assert(!chdir("/") && !rmdir(dir));
	puts("VBS runtime OK");
	return 0;
}
