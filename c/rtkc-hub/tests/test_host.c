/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Essais de l'agent serveur (src/host_agent.c) et de l'inventaire du stockage
 * (src/storage_inventory.c) : les essais de crates/hub/src/bin/hub_host.rs
 * (online_cpu_ranges_are_bounded_and_not_assumed_contiguous,
 * data_mount_matches_configured_path_without_exposing_environment,
 * stopped_database_volume_is_inspected_without_exporting_secrets) et de
 * crates/storage_inventory.rs (les six) repris un à un, plus dechunk et les outils de chemins.
 * La comparaison en service avec le binaire Rust est faite par tools/compare_host.py.
 */
#include <errno.h>
#include <jansson.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/timex.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "buf.h"
#include "horloge.h"
#include "host_agent.h"
#include "hostfs.h"
#include "json.h"
#include "storage_inventory.h"

static int checks, failures;

#define CHECK(c)                                                                         \
	do {                                                                             \
		checks++;                                                                \
		if (!(c)) {                                                              \
			failures++;                                                      \
			fprintf(stderr, "ÉCHEC %s:%d : %s\n", __FILE__, __LINE__, #c); \
		}                                                                        \
	} while (0)

static char root[512];

static void put(const char *path, const char *s)
{
	char tmp[1024];
	snprintf(tmp, sizeof tmp, "%s", path);
	for (char *p = tmp + 1; *p; p++)
		if (*p == '/') {
			*p = 0;
			mkdir(tmp, 0755);
			*p = '/';
		}
	FILE *f = fopen(path, "wb");
	if (f) {
		fputs(s, f);
		fclose(f);
	}
}

static void rmtree(const char *dir)
{
	char cmd[1100];
	/* nettoyage d'un dossier d'essai à nous (sous TMPDIR) */
	snprintf(cmd, sizeof cmd, "rm -rf '%s'", dir);
	if (system(cmd) != 0)
		fprintf(stderr, "nettoyage de %s impossible\n", dir);
}

static char *dump(const json_t *v)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	if (mh_json_dump(v, &b) != 0) {
		mh_buf_free(&b);
		return strdup("?");
	}
	size_t l;
	return mh_buf_steal(&b, &l);
}

static bool json_is(const json_t *v, const char *want)
{
	char *s = dump(v);
	bool ok = !strcmp(s, want);
	if (!ok)
		fprintf(stderr, "  obtenu %s\n  attendu %s\n", s, want);
	free(s);
	return ok;
}

static void online_cpu_ranges_are_bounded_and_not_assumed_contiguous(void)
{
	json_t *v = mh_ha_online_cpus("0-2,8,10-11\n", 12);
	CHECK(json_is(v, "[0,1,2,8,10,11]"));
	json_decref(v);
	static const char *const bad[] = {"", "3-1", "0-65535", "0,0", "0-1,1", "x", "-1"};
	for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
		v = mh_ha_online_cpus(bad[i], strlen(bad[i]));
		CHECK(json_is_null(v));
		json_decref(v);
	}
}

static void data_mount_matches_configured_path_without_exposing_environment(void)
{
	json_t *info = json_loads("{\"Config\":{\"Env\":[\"SECRET=do-not-export\",\"PGDATA=/pg/current\"]},\"Mounts\":["
				  "{\"Type\":\"volume\",\"Source\":\"/host/volume\",\"Destination\":\"/pg\"},"
				  "{\"Type\":\"bind\",\"Source\":\"/host/override\",\"Destination\":\"/pg/current\"}]}",
				  0, nullptr);
	char *m = mh_ha_data_mount(info, "PGDATA", "/default");
	CHECK(m && !strcmp(m, "/host/override"));
	free(m);
	json_t *mounts = json_object_get(info, "Mounts");
	json_array_remove(mounts, 1);
	m = mh_ha_data_mount(info, "PGDATA", "/default");
	CHECK(m && !strcmp(m, "/host/volume/current"));
	free(m);
	json_t *env = json_object_get(json_object_get(info, "Config"), "Env");
	json_array_set_new(env, 1, json_string("PGDATA=/pg/../other"));
	CHECK(!(m = mh_ha_data_mount(info, "PGDATA", "/default")));
	free(m);
	json_array_set_new(env, 1, json_string("PGDATA=/pg2/current"));
	CHECK(!(m = mh_ha_data_mount(info, "PGDATA", "/default")));
	free(m);
	json_array_set_new(env, 1, json_string("PGDATA=/pg/current"));
	json_array_append(mounts, json_array_get(mounts, 0));
	CHECK(!(m = mh_ha_data_mount(info, "PGDATA", "/default")));
	free(m);
	json_decref(info);
}

/* Faux Docker : deux connexions, liste puis inspection. */
typedef struct {
	int lfd;
	bool ok;
} fake;

static void *fake_docker(void *arg)
{
	fake *f = arg;
	static const char *const bodies[2] = {
		"[{\"Id\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\",\"Names\":[\"/fixture-db\"],"
		"\"State\":\"exited\",\"Labels\":{\"com.docker.compose.service\":\"db\","
		"\"org.opencontainers.image.version\":\"16.4\"}}]",
		"{\"Config\":{\"Env\":[\"PGDATA=/pg/main\",\"PASSWORD=never-export\"]},\"Mounts\":[{\"Type\":\"volume\","
		"\"Source\":\"/synthetic/database\",\"Destination\":\"/pg\"}]}"};
	static const char *const want[2] = {"/containers/json?all=true",
					    "/containers/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa/json"};
	f->ok = true;
	for (int n = 0; n < 2; n++) {
		int c = accept(f->lfd, nullptr, nullptr);
		if (c < 0) {
			f->ok = false;
			return nullptr;
		}
		char req[8192];
		size_t got = 0;
		while (got < sizeof req - 1) {
			ssize_t k = read(c, req + got, sizeof req - 1 - got);
			if (k <= 0)
				break;
			got += (size_t)k;
			req[got] = 0;
			if (strstr(req, "\r\n\r\n"))
				break;
		}
		req[got] = 0;
		if (!strstr(req, want[n]))
			f->ok = false;
		char head[128];
		int hl = snprintf(head, sizeof head, "HTTP/1.1 200 OK\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
				  strlen(bodies[n]));
		if (write(c, head, (size_t)hl) != hl || write(c, bodies[n], strlen(bodies[n])) != (ssize_t)strlen(bodies[n]))
			f->ok = false;
		close(c);
	}
	return nullptr;
}

static void stopped_database_volume_is_inspected_without_exporting_secrets(void)
{
	char sock[600];
	snprintf(sock, sizeof sock, "%s/docker.sock", root);
	unlink(sock);
	struct sockaddr_un sa = {0};
	sa.sun_family = AF_UNIX;
	if (strlen(sock) >= sizeof sa.sun_path) {
		fprintf(stderr, "TMPDIR trop long pour une socket\n");
		failures++;
		return;
	}
	memcpy(sa.sun_path, sock, strlen(sock) + 1);
	fake f = {socket(AF_UNIX, SOCK_STREAM, 0), false};
	CHECK(f.lfd >= 0 && bind(f.lfd, (struct sockaddr *)&sa, sizeof sa) == 0 && listen(f.lfd, 4) == 0);
	pthread_t th;
	CHECK(pthread_create(&th, nullptr, fake_docker, &f) == 0);
	mh_ha_paths p = {root, root, root, root, sock};
	json_t *containers = nullptr;
	mh_storage_place *pl = nullptr;
	size_t npl = 0;
	CHECK(mh_ha_docker_stats(&p, &containers, &pl, &npl) == 0);
	CHECK(pthread_join(th, nullptr) == 0);
	CHECK(f.ok);
	CHECK(npl == 1 && !strcmp(pl[0].label, "local_database_volume") && !strcmp(pl[0].path, "/synthetic/database/main"));
	CHECK(json_is(json_object_get(json_array_get(containers, 0), "state"), "\"exited\""));
	CHECK(json_is(json_object_get(json_array_get(containers, 0), "image_version"), "\"16.4\""));
	char *s = dump(containers);
	CHECK(!strstr(s, "never-export"));
	free(s);
	json_decref(containers);
	mh_ha_places_free(pl, npl);
	close(f.lfd);
	unlink(sock);
}

static void smart_host_report_requires_fresh_exact_disk_generation(void)
{
	const char *disk = "{\"device\":\"/dev/test\",\"diskseq\":\"12\",\"dev_major_minor\":\"8:0\",\"size_bytes\":100,\"smart\":\"unknown\"}";
	char boot[65];
	memset(boot, 'a', 64);
	boot[64] = 0;
	char buf[2048];
	snprintf(buf, sizeof buf,
		 "{\"schema\":1,\"boot_generation\":\"%s\",\"captured_unix_s\":1000,\"disks\":[{\"device\":\"/dev/test\","
		 "\"diskseq\":\"12\",\"dev_major_minor\":\"8:0\",\"size_bytes\":100,\"smart\":\"passed\"}]}",
		 boot);
	json_t *snap = json_loads(buf, 0, nullptr);
	char rb[1024];
	snprintf(rb, sizeof rb, "{\"boot_generation\":\"%s\",\"disks\":[%s]}", boot, disk);
	json_t *r = json_loads(rb, 0, nullptr);
	mh_storage_merge_smart(r, snap, 1001);
	CHECK(json_is(json_object_get(json_array_get(json_object_get(r, "disks"), 0), "smart"), "\"passed\""));
	json_decref(r);
	for (uint64_t now = 999; now <= 1361; now += 362) {
		r = json_loads(rb, 0, nullptr);
		mh_storage_merge_smart(r, snap, now);
		CHECK(json_is(json_object_get(json_array_get(json_object_get(r, "disks"), 0), "smart"), "\"unknown\""));
		json_decref(r);
	}
	static const char *const keys[] = {"diskseq", "dev_major_minor", "size_bytes"};
	for (size_t k = 0; k < 3; k++) {
		json_t *s = json_deep_copy(snap);
		json_object_set_new(json_array_get(json_object_get(s, "disks"), 0), keys[k], json_string("changed"));
		r = json_loads(rb, 0, nullptr);
		mh_storage_merge_smart(r, s, 1001);
		CHECK(json_is(json_object_get(json_array_get(json_object_get(r, "disks"), 0), "smart"), "\"unknown\""));
		json_decref(r);
		json_decref(s);
	}
	json_t *s = json_deep_copy(snap);
	json_array_append(json_object_get(s, "disks"), json_array_get(json_object_get(snap, "disks"), 0));
	r = json_loads(rb, 0, nullptr);
	mh_storage_merge_smart(r, s, 1001);
	CHECK(json_is(json_object_get(json_array_get(json_object_get(r, "disks"), 0), "smart"), "\"unknown\""));
	memset(boot, 'b', 64);
	json_object_set_new(r, "boot_generation", json_string(boot));
	mh_storage_merge_smart(r, snap, 1001);
	CHECK(json_is(json_object_get(json_array_get(json_object_get(r, "disks"), 0), "smart"), "\"unknown\""));
	json_decref(r);
	json_decref(s);
	json_decref(snap);
}

static void smart_host_report_file_refuses_links_and_writable_reports(void)
{
	char d[600], p[700], hard[700], lnk[700];
	snprintf(d, sizeof d, "%s/smart", root);
	mkdir(d, 0700);
	snprintf(p, sizeof p, "%s/report.json", d);
	snprintf(hard, sizeof hard, "%s/hard", d);
	snprintf(lnk, sizeof lnk, "%s/link", d);
	char boot[65];
	memset(boot, 'a', 64);
	boot[64] = 0;
	char body[1024];
	snprintf(body, sizeof body,
		 "{\"schema\":1,\"captured_unix_s\":%lld,\"boot_generation\":\"%s\",\"disks\":[{\"device\":\"/dev/test\","
		 "\"diskseq\":\"1\",\"dev_major_minor\":\"8:0\",\"size_bytes\":100,\"smart\":\"passed\"}]}",
		 (long long)time(nullptr), boot);
	put(p, body);
	CHECK(chmod(p, 0600) == 0);
	char base[512];
	snprintf(base, sizeof base,
		 "{\"boot_generation\":\"%s\",\"disks\":[{\"device\":\"/dev/test\",\"diskseq\":\"1\",\"dev_major_minor\":\"8:0\","
		 "\"size_bytes\":100,\"smart\":\"unknown\"}]}",
		 boot);
#define SMART_OF(R) json_object_get(json_array_get(json_object_get((R), "disks"), 0), "smart")
	json_t *r = json_loads(base, 0, nullptr);
	mh_storage_load_host_smart(r, p);
	CHECK(json_is(SMART_OF(r), "\"passed\""));
	json_decref(r);
	CHECK(chmod(p, 0666) == 0);
	r = json_loads(base, 0, nullptr);
	mh_storage_load_host_smart(r, p);
	CHECK(json_is(SMART_OF(r), "\"unknown\""));
	json_decref(r);
	CHECK(chmod(p, 0600) == 0);
	CHECK(link(p, hard) == 0);
	r = json_loads(base, 0, nullptr);
	mh_storage_load_host_smart(r, p);
	CHECK(json_is(SMART_OF(r), "\"unknown\""));
	json_decref(r);
	CHECK(unlink(hard) == 0);
	CHECK(symlink(p, lnk) == 0);
	r = json_loads(base, 0, nullptr);
	mh_storage_load_host_smart(r, lnk);
	CHECK(json_is(SMART_OF(r), "\"unknown\""));
	json_decref(r);
	rmtree(d);
}

/* Propre au hub C : état NTP de l'horloge (décodage d'adjtimex). */
static void clock_state_is_decoded_without_inventing_precision(void)
{
	json_t *o = mh_horloge_decoder(TIME_OK, 0, 0, 12000, 250, 1500);
	CHECK(json_is(json_object_get(o, "synchronized"), "true"));
	CHECK(json_is(json_object_get(o, "state"), "\"ok\""));
	CHECK(json_is(json_object_get(o, "maxerror_ms"), "12.0"));
	CHECK(json_is(json_object_get(o, "esterror_ms"), "0.25"));
	CHECK(json_is(json_object_get(o, "offset_ms"), "1.5"));
	json_decref(o);
	/* STA_NANO : décalage en ns */
	o = mh_horloge_decoder(TIME_OK, 0, STA_NANO, 0, 0, 2000000);
	CHECK(json_is(json_object_get(o, "offset_ms"), "2.0"));
	json_decref(o);
	/* STA_UNSYNC : non synchronisée, aucune erreur montrée */
	o = mh_horloge_decoder(TIME_OK, 0, STA_UNSYNC, 16000000, 16000000, 0);
	CHECK(json_is(json_object_get(o, "synchronized"), "false"));
	CHECK(json_is(json_object_get(o, "maxerror_ms"), "null"));
	json_decref(o);
	o = mh_horloge_decoder(TIME_ERROR, 0, 0, 0, 0, 0);
	CHECK(json_is(json_object_get(o, "state"), "\"unsynchronized\""));
	CHECK(json_is(json_object_get(o, "synchronized"), "false"));
	json_decref(o);
	o = mh_horloge_decoder(-1, EPERM, 0, 0, 0, 0);
	CHECK(json_is(json_object_get(o, "synchronized"), "null"));
	CHECK(json_is(json_object_get(o, "reason"), "\"adjtimex_denied\""));
	json_decref(o);
	/* Quinze minutes continues, sans utiliser l’heure civile que l’on surveille. */
	mh_suivi_horloge suivi = {0};
	o = mh_horloge_decoder(TIME_ERROR, 0, 0, 0, 0, 0);
	mh_horloge_suivre(o, 0.0, &suivi);
	CHECK(json_is(json_object_get(o, "unsynced_s"), "0"));
	mh_horloge_suivre(o, 899.999, &suivi);
	CHECK(json_is(json_object_get(o, "unsynced_s"), "899"));
	mh_horloge_suivre(o, 900.0, &suivi);
	CHECK(json_is(json_object_get(o, "unsynced_s"), "900"));
	mh_horloge_suivre(o, 1.0, &suivi);
	CHECK(json_is(json_object_get(o, "unsynced_s"), "0"));
	json_decref(o);
	o = mh_horloge_decoder(-1, EPERM, 0, 0, 0, 0);
	mh_horloge_suivre(o, 2.0, &suivi);
	CHECK(!suivi.en_cours && !json_object_get(o, "unsynced_s"));
	json_decref(o);
	suivi = (mh_suivi_horloge){.debut = 2.0, .precedent = 2.0, .en_cours = true};
	o = mh_horloge_decoder(TIME_OK, 0, 0, 0, 0, 0);
	mh_horloge_suivre(o, 910.0, &suivi);
	CHECK(!suivi.en_cours && !json_object_get(o, "unsynced_s"));
	json_decref(o);
	o = mh_horloge_lire();
	CHECK(o && json_object_get(o, "state"));
	json_decref(o);
}

/* Propre au hub C : disque USB reconnu au chemin réel de /sys/block/<nom>. */
static void storage_transport_follows_the_real_sysfs_path(void)
{
	char d[600], f[700], l[700];
	snprintf(d, sizeof d, "%s/tr", root);
	snprintf(f, sizeof f, "%s/devices/pci0000:00/usb2/2-1/2-1:1.0/host0/block/sdb/size", d);
	put(f, "8");
	snprintf(f, sizeof f, "%s/devices/pci0000:00/ata1/host1/block/sda/size", d);
	put(f, "8");
	snprintf(f, sizeof f, "%s/devices/pci0000:00/nvme/nvme0/nvme0n1/size", d);
	put(f, "8");
	snprintf(f, sizeof f, "%s/devices/usbfake/block/sdc/size", d);
	put(f, "8");
	snprintf(f, sizeof f, "%s/block", d);
	CHECK(mkdir(f, 0700) == 0);
	snprintf(l, sizeof l, "%s/block/sdb", d);
	CHECK(symlink("../devices/pci0000:00/usb2/2-1/2-1:1.0/host0/block/sdb", l) == 0);
	CHECK(!strcmp(mh_storage_transport(l), "usb"));
	snprintf(l, sizeof l, "%s/block/sda", d);
	CHECK(symlink("../devices/pci0000:00/ata1/host1/block/sda", l) == 0);
	CHECK(!strcmp(mh_storage_transport(l), "unknown"));
	snprintf(l, sizeof l, "%s/block/nvme0n1", d);
	CHECK(symlink("../devices/pci0000:00/nvme/nvme0/nvme0n1", l) == 0);
	CHECK(!strcmp(mh_storage_transport(l), "nvme"));
	/* « usbfake » n'est pas un nœud de bus USB (usbN) */
	snprintf(l, sizeof l, "%s/block/sdc", d);
	CHECK(symlink("../devices/usbfake/block/sdc", l) == 0);
	CHECK(!strcmp(mh_storage_transport(l), "unknown"));
	snprintf(l, sizeof l, "%s/block/absent", d);
	CHECK(!strcmp(mh_storage_transport(l), "unknown"));
	rmtree(d);
}

static void storage_types_do_not_label_all_flash_as_ssd(void)
{
	char d[600], f[700];
	snprintf(d, sizeof d, "%s/kind", root);
	snprintf(f, sizeof f, "%s/queue/rotational", d);
	put(f, "0");
	snprintf(f, sizeof f, "%s/device/x", d);
	put(f, "");
	CHECK(!strcmp(mh_storage_kind(d), "unknown"));
	snprintf(f, sizeof f, "%s/device/type", d);
	put(f, "SD");
	CHECK(!strcmp(mh_storage_kind(d), "SD"));
	put(f, "MMC");
	CHECK(!strcmp(mh_storage_kind(d), "eMMC"));
	put(f, "");
	snprintf(f, sizeof f, "%s/device/model", d);
	put(f, "Test SSD");
	CHECK(!strcmp(mh_storage_kind(d), "SSD"));
	char *u = mh_storage_unescape("/media/a\\040b");
	CHECK(u && !strcmp(u, "/media/a b"));
	free(u);
	rmtree(d);
}

static void storage_missing_is_not_healthy(void)
{
	json_t *v = mh_storage_collect("/nonexistent-storage-fixture", "/none", "/", nullptr, 0);
	CHECK(json_is_false(json_object_get(v, "available")));
	json_decref(v);
}

static void storage_smart_permission_and_error_bits_are_not_green(void)
{
	const char *good = "{\"smart_status\":{\"passed\":true}}";
	CHECK(!strcmp(mh_storage_smart_health(good, strlen(good), 0), "passed"));
	CHECK(!strcmp(mh_storage_smart_health(good, strlen(good), 2), "unknown"));
	CHECK(!strcmp(mh_storage_smart_health(good, strlen(good), 64), "warning"));
	const char *bad = "{\"smart_status\":{\"passed\":false}}";
	CHECK(!strcmp(mh_storage_smart_health(bad, strlen(bad), 8), "failed"));
	CHECK(!strcmp(mh_storage_smart_health("{}", 2, 0), "unknown"));
}

static void storage_partition_placement_and_ssd_warning(void)
{
	char d[600], sys[700], rt[700], f[900];
	snprintf(d, sizeof d, "%s/place", root);
	snprintf(sys, sizeof sys, "%s/sys", d);
	snprintf(rt, sizeof rt, "%s/root", d);
	static const char *const disks[2][5] = {{"mmcblk0", "SD", "179:0", "mmcblk0p1", "179:1"},
						{"nvme0n1", "", "259:0", "nvme0n1p1", "259:1"}};
	for (int i = 0; i < 2; i++) {
		snprintf(f, sizeof f, "%s/block/%s/device/type", sys, disks[i][0]);
		put(f, disks[i][1]);
		snprintf(f, sizeof f, "%s/block/%s/queue/rotational", sys, disks[i][0]);
		put(f, "0");
		snprintf(f, sizeof f, "%s/block/%s/dev", sys, disks[i][0]);
		put(f, disks[i][2]);
		snprintf(f, sizeof f, "%s/block/%s/size", sys, disks[i][0]);
		put(f, "2097152");
		snprintf(f, sizeof f, "%s/block/%s/%s/partition", sys, disks[i][0], disks[i][3]);
		put(f, "1");
		snprintf(f, sizeof f, "%s/block/%s/%s/dev", sys, disks[i][0], disks[i][3]);
		put(f, disks[i][4]);
	}
	snprintf(f, sizeof f, "%s/state/x", rt);
	put(f, "");
	snprintf(f, sizeof f, "%s/ssd/archive/x", rt);
	put(f, "");
	char tgt[800], ln[800];
	snprintf(tgt, sizeof tgt, "%s/ssd/archive", rt);
	snprintf(ln, sizeof ln, "%s/archives", rt);
	CHECK(symlink(tgt, ln) == 0);
	char mounts[700];
	snprintf(mounts, sizeof mounts, "%s/mounts", d);
	put(mounts, "1 0 179:1 / / rw - ext4 /dev/mmcblk0p1 rw\n2 1 259:1 / /ssd rw - ext4 /dev/nvme0n1p1 rw\n");
	char p1[] = "/state", p2[] = "/archives", p3[] = "/missing";
	mh_storage_place imp[3] = {{"state", p1}, {"archives", p2}, {"missing", p3}};
	json_t *v = mh_storage_collect(sys, mounts, rt, imp, 3);
	CHECK(json_array_size(json_object_get(v, "disks")) == 2);
	json_t *pl = json_object_get(v, "placements");
	CHECK(json_is_true(json_object_get(json_array_get(pl, 0), "sd_with_ssd_available")));
	CHECK(json_is(json_object_get(json_array_get(pl, 1), "kind"), "\"SSD\""));
	CHECK(json_is_null(json_object_get(json_array_get(pl, 2), "kind")));
	CHECK(json_is_false(json_object_get(v, "migration_available")));
	json_decref(v);
	rmtree(d);
}

static void dechunk_et_chemins(void)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	const char *c = "3\r\nabc\r\n2;ext\r\nde\r\n\r\n\r\n1\r\nf\r\n0\r\n\r\n";
	mh_ha_dechunk(c, strlen(c), &b);
	CHECK(b.len == 6 && !memcmp(b.data, "abcdef", 6));
	mh_buf_reset(&b);
	const char *court = "10\r\nabc";
	mh_ha_dechunk(court, strlen(court), &b);
	CHECK(b.len == 0);
	mh_buf_free(&b);
	char *n = mh_hf_norm("/a//b/./c/", nullptr);
	CHECK(n && !strcmp(n, "/a/b/c"));
	free(n);
	char *r = mh_hf_strip_prefix("/pg/./main", "/pg");
	CHECK(r && !strcmp(r, "main"));
	free(r);
	CHECK(!mh_hf_starts_with("/ssdx", "/ssd") && mh_hf_starts_with("/ssd/x", "/ssd/"));
	CHECK(!mh_hf_ordinary("/a/../b") && !mh_hf_ordinary("a") && mh_hf_ordinary("/a/./b"));
	uint64_t u;
	double d;
	CHECK(mh_hf_u64((mh_sl){"+7", 2}, &u) && u == 7 && !mh_hf_u64((mh_sl){"-0", 2}, &u) &&
	      !mh_hf_u64((mh_sl){"18446744073709551616", 20}, &u));
	CHECK(mh_hf_f64((mh_sl){"1e3", 3}, &d) && d == 1000.0 && !mh_hf_f64((mh_sl){"0x10", 4}, &d) &&
	      !mh_hf_f64((mh_sl){" 1", 2}, &d) && mh_hf_f64((mh_sl){".5", 2}, &d) && d == 0.5);
}

/* smartctl lancé : faux programmes (sortie, codes, délai, sortie trop longue, signal, absent). */
static void smartctl_en_lecture_seule(void)
{
	static const struct {
		const char *script;
		const char *want; /* nullptr : unknown faute de réponse */
	} cas[] = {
		{"[ \"$*\" = \"-j -H -n standby /dev/sdz\" ] || exit 1\necho '{\"smart_status\":{\"passed\":true}}'\n", "passed"},
		{"echo '{\"smart_status\":{\"passed\":true}}'\nexit 64\n", "warning"},
		{"echo '{\"smart_status\":{\"passed\":false}}'\nexit 8\n", "failed"},
		{"echo '{\"smart_status\":{\"passed\":true}}'\nexit 2\n", "unknown"},
		{"echo 'pas du json'\n", "unknown"},
		{"sleep 5\n", nullptr},
		{"head -c 70000 /dev/zero | tr '\\0' ' '\n", nullptr},
		{"kill -9 $$\n", nullptr},
	};
	char prog[700];
	snprintf(prog, sizeof prog, "%s/smartctl", root);
	for (size_t i = 0; i < sizeof cas / sizeof *cas; i++) {
		char body[512];
		snprintf(body, sizeof body, "#!/bin/sh\n%s", cas[i].script);
		put(prog, body);
		CHECK(chmod(prog, 0700) == 0);
		bool spawned;
		double t0 = mh_hf_mono();
		const char *h = mh_storage_smartctl(prog, "/dev/sdz", t0 + 1.0, &spawned);
		CHECK(spawned);
		CHECK(cas[i].want ? h && !strcmp(h, cas[i].want) : h == nullptr);
		if (cas[i].want ? !h || strcmp(h, cas[i].want) : h != nullptr)
			fprintf(stderr, "  cas %zu : %s\n", i, h ? h : "(rien)");
		CHECK(mh_hf_mono() - t0 < 3.0);
	}
	unlink(prog);
	bool spawned = true;
	CHECK(mh_storage_smartctl(prog, "/dev/sdz", mh_hf_mono() + 1.0, &spawned) == nullptr && !spawned);
}

/* canonicalize : liens relatifs et absolus, « .. » après un lien (chemin physique), boucle, absent. */
static void canonicalisation(void)
{
	char d[600], a[700], b[700], l1[700], l2[700], l3[700], loop[700], x[900];
	snprintf(d, sizeof d, "%s/canon", root);
	snprintf(a, sizeof a, "%s/a/b", d);
	snprintf(b, sizeof b, "%s/a/b/f", d);
	put(b, "x");
	snprintf(l1, sizeof l1, "%s/l1", d);
	snprintf(l2, sizeof l2, "%s/a/l2", d);
	snprintf(l3, sizeof l3, "%s/l3", d);
	snprintf(loop, sizeof loop, "%s/boucle", d);
	CHECK(symlink("a/b", l1) == 0);
	CHECK(symlink(a, l2) == 0);
	CHECK(symlink("l1/../../../canon/a/l2/f", l3) == 0);
	CHECK(symlink("boucle", loop) == 0);
	char *dn = mh_hf_canonicalize(d);
	CHECK(dn != nullptr);
	char want[900];
	snprintf(want, sizeof want, "%s/a/b/f", dn ? dn : "");
	snprintf(x, sizeof x, "%s/l1/f", d);
	char *c = mh_hf_canonicalize(x);
	CHECK(c && !strcmp(c, want));
	free(c);
	c = mh_hf_canonicalize(l3);
	CHECK(c && !strcmp(c, want));
	free(c);
	snprintf(x, sizeof x, "%s/./a//b/../b/f", d);
	c = mh_hf_canonicalize(x);
	CHECK(c && !strcmp(c, want));
	free(c);
	CHECK(!(c = mh_hf_canonicalize(loop)));
	free(c);
	snprintf(x, sizeof x, "%s/absent", d);
	CHECK(!(c = mh_hf_canonicalize(x)));
	free(c);
	snprintf(x, sizeof x, "%s/x", b);
	CHECK(!(c = mh_hf_canonicalize(x)));
	free(c);
	c = mh_hf_canonicalize("/");
	CHECK(c && !strcmp(c, "/"));
	free(c);
	free(dn);
	rmtree(d);
}

/* Incident du 20/12/2026 : une demande annulée dans Vigie restait dans le dossier de l'hôte et
 * était exécutée. Le fichier suit l'état renvoyé par le hub, annulation comprise. */
static bool existe(const char *dir, const char *f)
{
	char p[1024];
	snprintf(p, sizeof p, "%s/%s", dir, f);
	struct stat st;
	return lstat(p, &st) == 0;
}

static void demande_annulee_retiree_du_dossier_de_l_hote(void)
{
	char d[600];
	snprintf(d, sizeof d, "%s/demande", root);
	mkdir(d, 0700);
	char dernier[48] = "";
	json_t *dm = json_pack("{s:s, s:s, s:s, s:s, s:s}", "action", "upgrade", "id", "2026-12-20T12:01:43.123456Z",
			       "requested_at", "2026-12-20T12:01:43Z", "not_after", "2026-12-20T12:11:43Z", "requested_by", "admin");
	char leg[700];
	snprintf(leg, sizeof leg, "%s/request", d);
	put(leg, "upgrade\n");
	CHECK(mh_ha_demande(d, dm, dernier, sizeof dernier) == 1);
	CHECK(existe(d, "request.json") && !existe(d, "request"));
	json_t *lu = mh_ha_read_json(d, "request.json");
	CHECK(lu && !strcmp(json_string_value(json_object_get(lu, "action")), "upgrade") &&
	      !strcmp(json_string_value(json_object_get(lu, "id")), "2026-12-20T12:01:43.123456Z") &&
	      !strcmp(json_string_value(json_object_get(lu, "not_after")), "2026-12-20T12:11:43Z"));
	json_decref(lu);
	/* Même demande au relevé suivant : pas réécrite (l'hôte l'a peut-être déjà prise). */
	char f[700];
	snprintf(f, sizeof f, "%s/request.json", d);
	unlink(f);
	CHECK(mh_ha_demande(d, dm, dernier, sizeof dernier) == 0);
	CHECK(!existe(d, "request.json"));
	/* Nouvelle demande (autre identifiant), puis annulée au hub : retirée. */
	json_object_set_new(dm, "id", json_string("2026-12-20T12:03:00.000001Z"));
	CHECK(mh_ha_demande(d, dm, dernier, sizeof dernier) == 1 && existe(d, "request.json"));
	put(leg, "upgrade\n");
	CHECK(mh_ha_demande(d, json_null(), dernier, sizeof dernier) == 2);
	CHECK(!existe(d, "request.json") && !existe(d, "request"));
	CHECK(mh_ha_demande(d, json_null(), dernier, sizeof dernier) == 0);
	/* Illisible : rien écrit, l'ancienne demande retirée. */
	json_object_set_new(dm, "id", json_string("2026-12-20T12:04:00Z"));
	CHECK(mh_ha_demande(d, dm, dernier, sizeof dernier) == 1);
	json_object_set_new(dm, "action", json_string("rm -rf /"));
	json_object_set_new(dm, "id", json_string("2026-12-20T12:05:00Z"));
	CHECK(mh_ha_demande(d, dm, dernier, sizeof dernier) == -1 && !existe(d, "request.json"));
	/* Versions publiées : recherche et installation d'une version, forme stricte. */
	static const struct {
		const char *a;
		bool ok;
	} V[] = {{"hub-check", true}, {"hub-update@v1.0.1", true}, {"hub-update@v12.0.1-rc.10", true},
		 {"hub-update@", false}, {"hub-update@v1.0", false}, {"hub-update@v1.0.1;id", false},
		 {"hub-update@v1.0.1 --force", false}, {"hub-update@main", false}, {"hub-check@v1.0.1", false}};
	for (size_t k = 0; k < sizeof V / sizeof *V; k++) {
		char id[48];
		snprintf(id, sizeof id, "2026-12-20T12:04:%02zuZ", k + 1);
		json_object_set_new(dm, "action", json_string(V[k].a));
		json_object_set_new(dm, "id", json_string(id));
		CHECK((mh_ha_demande(d, dm, dernier, sizeof dernier) == 1) == V[k].ok && existe(d, "request.json") == V[k].ok);
	}
	json_object_set_new(dm, "action", json_string("reboot"));
	json_object_set_new(dm, "id", json_string("../../etc/passwd"));
	CHECK(mh_ha_demande(d, dm, dernier, sizeof dernier) == -1 && !existe(d, "request.json"));
	json_t *chaine = json_string("upgrade");
	CHECK(mh_ha_demande(d, chaine, dernier, sizeof dernier) == -1);
	json_decref(chaine);
	json_decref(dm);
}

int main(void)
{
	const char *t = getenv("TMPDIR");
	snprintf(root, sizeof root, "%s/test-host-%ld", t && *t ? t : "/tmp", (long)getpid());
	mkdir(root, 0700);
	online_cpu_ranges_are_bounded_and_not_assumed_contiguous();
	data_mount_matches_configured_path_without_exposing_environment();
	stopped_database_volume_is_inspected_without_exporting_secrets();
	smart_host_report_requires_fresh_exact_disk_generation();
	smart_host_report_file_refuses_links_and_writable_reports();
	storage_types_do_not_label_all_flash_as_ssd();
	storage_transport_follows_the_real_sysfs_path();
	clock_state_is_decoded_without_inventing_precision();
	storage_missing_is_not_healthy();
	storage_smart_permission_and_error_bits_are_not_green();
	storage_partition_placement_and_ssd_warning();
	dechunk_et_chemins();
	smartctl_en_lecture_seule();
	canonicalisation();
	demande_annulee_retiree_du_dossier_de_l_hote();
	rmtree(root);
	printf("test_host : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
