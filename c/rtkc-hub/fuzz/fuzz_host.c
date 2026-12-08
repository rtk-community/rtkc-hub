/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fuzzing de l'agent serveur (src/host_agent.c, src/storage_inventory.c, src/hostfs.c) : tout ce
 * qui vient de l'extérieur de l'agent. Le premier octet choisit la cible : processeurs en ligne,
 * corps « chunked » de Docker, réponse JSON d'inspection d'un conteneur (data_mount), rapport SMART
 * de l'hôte (merge_smart), sortie de smartctl, lectures de nombres et de chemins ; puis les
 * fichiers de /proc (stat, meminfo, mounts, net/dev, mountinfo, os-release) écrits sous TMPDIR et
 * relus par les fonctions de l'agent.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "buf.h"
#include "host_agent.h"
#include "hostfs.h"
#include "json.h"
#include "storage_inventory.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static char dir[512];

static void cleanup(void)
{
	static const char *const fs[] = {"stat", "meminfo", "mounts", "net/dev", "1/mountinfo", "etc/os-release",
					 "loadavg", "uptime"};
	char p[700];
	for (size_t i = 0; i < sizeof fs / sizeof *fs; i++) {
		snprintf(p, sizeof p, "%s/%s", dir, fs[i]);
		unlink(p);
	}
	snprintf(p, sizeof p, "%s/net", dir);
	rmdir(p);
	snprintf(p, sizeof p, "%s/1", dir);
	rmdir(p);
	snprintf(p, sizeof p, "%s/etc", dir);
	rmdir(p);
	rmdir(dir);
}

static void put(const char *f, const void *d, size_t n)
{
	char p[700];
	snprintf(p, sizeof p, "%s/%s", dir, f);
	FILE *fp = fopen(p, "wb");
	if (!fp)
		abort();
	if (n && fwrite(d, 1, n, fp) != n)
		abort();
	fclose(fp);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (!dir[0]) {
		const char *t = getenv("TMPDIR");
		snprintf(dir, sizeof dir, "%s/fuzz-host-%ld", t && *t ? t : "/tmp", (long)getpid());
		char p[700];
		mkdir(dir, 0700);
		snprintf(p, sizeof p, "%s/net", dir);
		mkdir(p, 0700);
		snprintf(p, sizeof p, "%s/1", dir);
		mkdir(p, 0700);
		snprintf(p, sizeof p, "%s/etc", dir);
		mkdir(p, 0700);
		atexit(cleanup);
	}
	if (size == 0)
		return 0;
	const char *in = (const char *)data + 1;
	size_t n = size - 1;
	mh_ha_paths p = {dir, dir, dir, dir, "/nonexistent-docker.sock"};
	switch (data[0] % 10) {
	case 0: {
		json_t *v = mh_ha_online_cpus(in, n);
		json_decref(v);
		break;
	}
	case 1: {
		mh_buf b;
		mh_buf_init(&b, 0);
		mh_ha_dechunk(in, n, &b);
		if (b.len > n)
			abort();
		mh_buf_free(&b);
		break;
	}
	case 2: {
		json_t *v = mh_json_parse_serde(in, n);
		if (v) {
			char *m = mh_ha_data_mount(v, "PGDATA", "/var/lib/postgresql/data");
			free(m);
			json_decref(v);
		}
		break;
	}
	case 3: {
		/* rapport SMART de l'hôte contre un relevé fait sur le dossier */
		json_t *snap = mh_json_parse_serde(in, n);
		json_t *rep = mh_storage_collect(dir, "/nonexistent", dir, nullptr, 0);
		if (snap)
			mh_storage_merge_smart(rep, snap, 1000);
		json_decref(snap);
		json_decref(rep);
		break;
	}
	case 4:
		(void)mh_storage_smart_health(in, n, n ? (int)(unsigned char)in[0] : 0);
		break;
	case 5: {
		uint64_t u;
		double d;
		(void)mh_hf_u64((mh_sl){in, n}, &u);
		(void)mh_hf_f64((mh_sl){in, n}, &d);
		(void)mh_hf_hex((mh_sl){in, n}, &u);
		char *s = strndup(in, n);
		if (s && strlen(s) == n) {
			char *a = mh_hf_norm(s, nullptr);
			char *b = mh_hf_strip_prefix(s, "/a/b");
			char *u2 = mh_storage_unescape(s);
			(void)mh_hf_ordinary(s);
			free(a);
			free(b);
			free(u2);
		}
		free(s);
		break;
	}
	case 6: {
		mh_ha_prev prev = {0};
		json_t *pct, *load, *mem, *swap;
		put("stat", in, n);
		put("loadavg", in, n);
		put("meminfo", in, n);
		mh_ha_cpu(&p, &prev, &pct, &load);
		json_decref(pct);
		json_decref(load);
		mh_ha_cpu(&p, &prev, &pct, &load);
		json_decref(pct);
		json_decref(load);
		mh_ha_memory(&p, &mem, &swap);
		json_decref(mem);
		json_decref(swap);
		break;
	}
	case 7: {
		put("mounts", in, n);
		json_t *v = mh_ha_disks(&p);
		json_decref(v);
		break;
	}
	case 8: {
		mh_ha_prev prev = {0};
		json_t *rx, *tx, *ifs;
		put("net/dev", in, n);
		mh_ha_network(&p, &prev, 1.0, &rx, &tx, &ifs);
		json_decref(rx);
		json_decref(tx);
		json_decref(ifs);
		put("etc/os-release", in, n);
		put("uptime", in, n);
		json_t *inv = mh_ha_inventory(&p);
		json_t *up = mh_ha_uptime(&p);
		json_decref(inv);
		json_decref(up);
		break;
	}
	default: {
		put("1/mountinfo", in, n);
		char mi[700];
		snprintf(mi, sizeof mi, "%s/1/mountinfo", dir);
		char pp[] = "/";
		mh_storage_place imp[1] = {{"state", pp}};
		json_t *v = mh_storage_collect(dir, mi, dir, imp, 1);
		json_decref(v);
		break;
	}
	}
	return 0;
}
