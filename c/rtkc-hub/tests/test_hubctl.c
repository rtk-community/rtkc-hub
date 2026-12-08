/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Essais de mh-hubctl (hors base) : baux de stockage sur un vrai dossier (les quatre essais de
 * crates/storage_lease.rs, et chaque refus), contrôleur local (chemins refusés, socket sans
 * serveur), remise en forme « pretty » de serde_json. Le dialogue avec un contrôleur et la base
 * sont comparés au Rust par le banc (scénarios hubctl_*).
 */
#define _DEFAULT_SOURCE 1 /* flock (comme src/storage_lease.c), mkdtemp */

#include <errno.h>
#include <event2/event.h>
#include <event2/listener.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include "json.h"
#include "local_ctl.h"
#include "storage_lease.h"

#include "mh_common.h"

extern char **environ;

static int checks, failures;

#define CHECK(c)                                                              \
	do {                                                                  \
		checks++;                                                     \
		if (!(c)) {                                                   \
			failures++;                                           \
			fprintf(stderr, "ÉCHEC %s:%d : %s\n", __FILE__, __LINE__, #c); \
		}                                                             \
	} while (0)

#define CHECK_STR(a, b)                                                                    \
	do {                                                                               \
		checks++;                                                                  \
		if (strcmp((a), (b)) != 0) {                                               \
			failures++;                                                        \
			fprintf(stderr, "ÉCHEC %s:%d : « %s » au lieu de « %s »\n", __FILE__, \
				__LINE__, (a), (b));                                       \
		}                                                                          \
	} while (0)

static char base[256];

static void path_of(char *out, size_t n, const char *name)
{
	snprintf(out, n, "%s/%s", base, name);
}

/* fixture() du Rust : dossier 0700, trois baux 0600 vides. */
static void fixture(void)
{
	snprintf(base, sizeof base, "/tmp/mh-baux-XXXXXX");
	if (!mkdtemp(base)) {
		perror("mkdtemp");
		exit(1);
	}
	CHECK(chmod(base, 0700) == 0);
	const char *ids[] = {"maintenance-gate", "archives", "database"};
	for (size_t i = 0; i < 3; i++) {
		char p[512], n[80];
		snprintf(n, sizeof n, "%s.lock", ids[i]);
		path_of(p, sizeof p, n);
		int fd = open(p, O_WRONLY | O_CREAT | O_EXCL, 0600);
		CHECK(fd >= 0);
		if (fd >= 0)
			close(fd);
		CHECK(chmod(p, 0600) == 0);
	}
}

static void cleanup(void)
{
	const char *names[] = {"maintenance-gate.lock", "archives.lock", "database.lock", "lien.lock",
			       "dur.lock", "large.lock"};
	for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
		char p[512];
		path_of(p, sizeof p, names[i]);
		unlink(p);
	}
	rmdir(base);
}

/* flock exclusif sans attente sur « <nom> » : 0 si pris (et relâché aussitôt). */
static int try_exclusive(const char *name)
{
	char p[512];
	path_of(p, sizeof p, name);
	int fd = open(p, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -2;
	int r = flock(fd, LOCK_EX | LOCK_NB);
	close(fd);
	return r;
}

static void test_ids(void)
{
	size_t off[MH_LEASE_MAX], len[MH_LEASE_MAX];
	char err[128];
	/* invalid_missing_and_linked_leases_refused (identifiants) */
	const char *bad[] = {"", "../archives", "archives,archives", "maintenance-gate", "a,,b", "a b", "é"};
	for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
		CHECK(mh_lease_ids(bad[i], strlen(bad[i]), off, len, err, sizeof err) == -1);
		CHECK_STR(err, "invalid or duplicate dataset ID");
	}
	/* 64 octets admis, 65 refusés */
	char id[80];
	memset(id, 'a', 65);
	id[65] = 0;
	CHECK(mh_lease_ids(id, 64, off, len, err, sizeof err) == 1);
	CHECK(mh_lease_ids(id, 65, off, len, err, sizeof err) == -1);
	/* budget : 128 identifiants admis, 129 refusés ; 8 192 octets admis, 8 193 refusés */
	char list[9000];
	size_t n = 0;
	for (int i = 0; i < 129; i++)
		n += (size_t)snprintf(list + n, sizeof list - n, "%sd%d", i ? "," : "", i);
	CHECK(mh_lease_ids(list, n, off, len, err, sizeof err) == -1);
	CHECK_STR(err, "lease budget exceeded");
	n = 0;
	for (int i = 0; i < 128; i++)
		n += (size_t)snprintf(list + n, sizeof list - n, "%sd%d", i ? "," : "", i);
	CHECK(mh_lease_ids(list, n, off, len, err, sizeof err) == 128);
	memset(list, ',', 8193);
	CHECK(mh_lease_ids(list, 8193, off, len, err, sizeof err) == -1);
	CHECK_STR(err, "lease budget exceeded");
	/* ordre d'un BTreeSet : octets, le plus court d'abord */
	const char *l = "b,ab,a,B,a-,a_";
	int k = mh_lease_ids(l, strlen(l), off, len, err, sizeof err);
	CHECK(k == 6);
	const char *want[] = {"B", "a", "a-", "a_", "ab", "b"};
	for (int i = 0; i < k && i < 6; i++) {
		char got[16];
		snprintf(got, sizeof got, "%.*s", (int)len[i], l + off[i]);
		CHECK_STR(got, want[i]);
	}
}

static void test_leases(void)
{
	char err[256];
	mh_leases a = {0}, b = {0};
	fixture();
	/* writers_share_and_exclusive_requires_exit */
	CHECK(mh_leases_acquire(&a, base, "database,archives", err, sizeof err) == 0);
	CHECK(a.n == 2);
	CHECK(mh_leases_acquire(&b, base, "archives", err, sizeof err) == 0);
	CHECK(try_exclusive("archives.lock") != 0);
	CHECK(try_exclusive("maintenance-gate.lock") == 0); /* porte relâchée après l'entrée */
	mh_leases_release(&a);
	mh_leases_release(&b);
	CHECK(try_exclusive("archives.lock") == 0);

	/* child_keeps_lease_after_parent_guard_is_dropped */
	CHECK(mh_leases_acquire(&a, base, "archives", err, sizeof err) == 0);
	pid_t pid;
	char *argv[] = {"/bin/sleep", "10", nullptr};
	CHECK(posix_spawn(&pid, "/bin/sleep", nullptr, nullptr, argv, environ) == 0);
	mh_leases_release(&a);
	CHECK(try_exclusive("archives.lock") != 0); /* l'enfant garde le bail */
	kill(pid, SIGKILL);
	int st;
	while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
		;
	CHECK(try_exclusive("archives.lock") == 0);

	/* maintenance_gate_refuses_new_producer */
	char gp[512];
	path_of(gp, sizeof gp, "maintenance-gate.lock");
	int gate = open(gp, O_RDONLY | O_CLOEXEC);
	CHECK(gate >= 0 && flock(gate, LOCK_EX | LOCK_NB) == 0);
	CHECK(mh_leases_acquire(&a, base, "archives", err, sizeof err) == -1);
	CHECK_STR(err, "storage maintenance in progress");
	CHECK(a.n == 0);
	close(gate);

	/* invalid_missing_and_linked_leases_refused */
	CHECK(mh_leases_acquire(&a, base, "missing", err, sizeof err) == -1);
	CHECK_STR(err, "preprovisioned dataset lease unavailable");
	/* un bail déjà pris puis un manquant : rien n'est gardé */
	CHECK(mh_leases_acquire(&a, base, "archives,missing", err, sizeof err) == -1);
	CHECK(a.n == 0);
	CHECK(try_exclusive("archives.lock") == 0);
	char ap[512];
	path_of(ap, sizeof ap, "archives.lock");
	CHECK(unlink(ap) == 0);
	CHECK(symlink("database.lock", ap) == 0);
	CHECK(mh_leases_acquire(&a, base, "archives", err, sizeof err) == -1);
	CHECK_STR(err, "preprovisioned dataset lease unavailable");
	CHECK(unlink(ap) == 0);
	/* deux liens : refusé */
	char dp[512];
	path_of(dp, sizeof dp, "database.lock");
	CHECK(link(dp, ap) == 0);
	CHECK(mh_leases_acquire(&a, base, "database", err, sizeof err) == -1);
	CHECK_STR(err, "private ordinary lease required");
	CHECK(unlink(ap) == 0);
	/* droits trop larges : refusé */
	CHECK(chmod(dp, 0644) == 0);
	CHECK(mh_leases_acquire(&a, base, "database", err, sizeof err) == -1);
	CHECK_STR(err, "private ordinary lease required");
	CHECK(chmod(dp, 0600) == 0);
	CHECK(mh_leases_acquire(&a, base, "database", err, sizeof err) == 0);
	mh_leases_release(&a);
	/* dossier : relatif, « .. », absent, droits trop larges */
	CHECK(mh_leases_acquire(&a, "relatif", "database", err, sizeof err) == -1);
	CHECK_STR(err, "absolute lease directory required");
	char p[600];
	snprintf(p, sizeof p, "%s/../%s", base, base + 5);
	CHECK(mh_leases_acquire(&a, p, "database", err, sizeof err) == -1);
	CHECK_STR(err, "ordinary directory required");
	snprintf(p, sizeof p, "%s/absent", base);
	CHECK(mh_leases_acquire(&a, p, "database", err, sizeof err) == -1);
	CHECK_STR(err, "lease directory unavailable");
	snprintf(p, sizeof p, "%s/./", base); /* « . » et « / » final retirés, comme Path::components */
	CHECK(mh_leases_acquire(&a, p, "database", err, sizeof err) == 0);
	mh_leases_release(&a);
	CHECK(chmod(base, 0755) == 0);
	CHECK(mh_leases_acquire(&a, base, "database", err, sizeof err) == -1);
	CHECK_STR(err, "private owned lease directory required");
	CHECK(chmod(base, 0700) == 0);
	/* la liste est validée avant le dossier */
	CHECK(mh_leases_acquire(&a, "relatif", "a,a", err, sizeof err) == -1);
	CHECK_STR(err, "invalid or duplicate dataset ID");

	/* from_environment */
	unsetenv("RTKC_STORAGE_LOCK_DIR");
	unsetenv("RTKC_STORAGE_DATASETS");
	unsetenv("RTKC_STORAGE_LOCK_DIR");
	unsetenv("RTKC_STORAGE_DATASETS");
	CHECK(mh_leases_from_env(&a, err, sizeof err) == 0);
	setenv("RTKC_STORAGE_LOCK_DIR", base, 1);
	CHECK(mh_leases_from_env(&a, err, sizeof err) == -1);
	CHECK_STR(err, "both storage lease settings are required");
	unsetenv("RTKC_STORAGE_LOCK_DIR");
	setenv("RTKC_STORAGE_DATASETS", "database", 1);
	CHECK(mh_leases_from_env(&a, err, sizeof err) == -1);
	CHECK_STR(err, "both storage lease settings are required");
	setenv("RTKC_STORAGE_LOCK_DIR", base, 1);
	CHECK(mh_leases_from_env(&a, err, sizeof err) == 1);
	CHECK(a.n == 1);
	mh_leases_release(&a);
	setenv("RTKC_STORAGE_DATASETS", "\xff", 1);
	CHECK(mh_leases_from_env(&a, err, sizeof err) == -1);
	CHECK_STR(err, "invalid dataset list");
	unsetenv("RTKC_STORAGE_LOCK_DIR");
	unsetenv("RTKC_STORAGE_DATASETS");
	/* Anciens noms RTKC_* (renommage rtkc) : acceptés seuls ; le nouveau nom passe avant. */
	setenv("RTKC_STORAGE_LOCK_DIR", base, 1);
	setenv("RTKC_STORAGE_DATASETS", "database", 1);
	CHECK(mh_leases_from_env(&a, err, sizeof err) == 1);
	CHECK(a.n == 1);
	mh_leases_release(&a);
	/* contre-épreuve : RTKC_STORAGE_DATASETS invalide l'emporte sur l'ancien nom valide */
	setenv("RTKC_STORAGE_DATASETS", "\xff", 1);
	CHECK(mh_leases_from_env(&a, err, sizeof err) == -1);
	CHECK_STR(err, "invalid dataset list");
	/* un seul des deux réglages sous le nouveau nom, l'autre sous l'ancien : les deux sont lus */
	setenv("RTKC_STORAGE_DATASETS", "database", 1);
	CHECK(mh_leases_from_env(&a, err, sizeof err) == 1);
	mh_leases_release(&a);
	unsetenv("RTKC_STORAGE_LOCK_DIR");
	unsetenv("RTKC_STORAGE_DATASETS");
	unsetenv("RTKC_STORAGE_DATASETS");
	CHECK(mh_leases_from_env(&a, err, sizeof err) == 0);
	cleanup();
}

static void pretty_is(const char *in, const char *want)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	CHECK(mh_json_text_pretty(in, strlen(in), &b) == 0);
	mh_buf_putc(&b, 0);
	CHECK(!mh_buf_failed(&b));
	CHECK_STR(b.data ? b.data : "", want);
	mh_buf_free(&b);
}

static void test_pretty(void)
{
	/* sorties de serde_json::to_string_pretty (relevées avec le hubctl Rust) */
	pretty_is("{\"state\":\"unconfigured\",\"age_seconds\":null,\"report\":null,\"control_available\":false}",
		  "{\n  \"state\": \"unconfigured\",\n  \"age_seconds\": null,\n  \"report\": null,\n"
		  "  \"control_available\": false\n}");
	pretty_is("{\"a\":[1,2.5,-0.0],\"b\":{},\"c\":[],\"d\":{\"e\":[{}]},\"f\":\"x:,{}[]\\\"y\"}",
		  "{\n  \"a\": [\n    1,\n    2.5,\n    -0.0\n  ],\n  \"b\": {},\n  \"c\": [],\n  \"d\": {\n"
		  "    \"e\": [\n      {}\n    ]\n  },\n  \"f\": \"x:,{}[]\\\"y\"\n}");
	pretty_is("[]", "[]");
	pretty_is("\"\\\\\"", "\"\\\\\"");
	const char *bad[] = {"{", "}", "[\"a]", "{\"a\":1}}", "\"\\"};
	for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
		mh_buf b;
		mh_buf_init(&b, 0);
		CHECK(mh_json_text_pretty(bad[i], strlen(bad[i]), &b) == -1);
		mh_buf_free(&b);
	}
	/* profondeur bornée */
	static char deep[5000];
	/* 2 050 « [ » : 2 049 niveaux ouverts (le dernier « [] » vide n'en ouvre pas) : refusé ;
	 * 2 049 : 2 048 niveaux, admis */
	memset(deep, '[', 2050);
	memset(deep + 2050, ']', 2050);
	mh_buf b;
	mh_buf_init(&b, 0);
	CHECK(mh_json_text_pretty(deep, 4100, &b) == -1);
	mh_buf_free(&b);
	mh_buf_init(&b, 0);
	CHECK(mh_json_text_pretty(deep + 1, 4098, &b) == 0);
	mh_buf_free(&b);
}

static void local_err(const char *path, const char *want)
{
	char err[512] = "";
	json_t *r = nullptr;
	if (path)
		setenv("MH_ESSAI_SOCKET", path, 1);
	else
		unsetenv("MH_ESSAI_SOCKET");
	const char *body = "{\"command\":\"status\"}";
	CHECK(mh_local_request_text("MH_ESSAI_SOCKET", body, strlen(body), &r, err, sizeof err) == -1);
	CHECK(r == nullptr);
	CHECK_STR(err, want);
}

static void test_local(void)
{
	char d[256], s[300], p[400];
	snprintf(d, sizeof d, "/tmp/mh-ctl-XXXXXX");
	CHECK(mkdtemp(d) != nullptr);
	CHECK(chmod(d, 0700) == 0);
	local_err(nullptr, "local control not configured");
	local_err("relatif.sock", "absolute control socket required");
	local_err("", "absolute control socket required");
	local_err("/", "invalid control socket");
	local_err("//./", "invalid control socket");
	local_err("/../x.sock", "invalid control directory");
	snprintf(p, sizeof p, "%s/..", d);
	local_err(p, "invalid control socket");
	snprintf(p, sizeof p, "%s/absent/x.sock", d);
	local_err(p, "control directory unavailable");
	snprintf(p, sizeof p, "%s/x.sock", d);
	local_err(p, "No such file or directory (os error 2)");
	/* socket sans serveur : posée par un écouteur libevent aussitôt fermé */
	snprintf(s, sizeof s, "%s/ctl.sock", d);
	struct sockaddr_un sa = {.sun_family = AF_UNIX};
	CHECK(strlen(s) < sizeof sa.sun_path);
	memcpy(sa.sun_path, s, strlen(s) + 1);
	struct event_base *eb = event_base_new();
	struct evconnlistener *l =
		evconnlistener_new_bind(eb, nullptr, nullptr, LEV_OPT_CLOSE_ON_FREE, 1, (struct sockaddr *)&sa, sizeof sa);
	CHECK(l != nullptr);
	if (l)
		evconnlistener_free(l);
	event_base_free(eb);
	CHECK(chmod(s, 0644) == 0);
	local_err(s, "private control socket required");
	CHECK(chmod(s, 0600) == 0);
	local_err(s, "Connection refused (os error 111)");
	CHECK(chmod(d, 0750) == 0);
	local_err(s, "private control directory required");
	CHECK(chmod(d, 0700) == 0);
	/* fichier ordinaire à la place de la socket */
	snprintf(p, sizeof p, "%s/f.sock", d);
	int fd = open(p, O_WRONLY | O_CREAT, 0600);
	CHECK(fd >= 0);
	if (fd >= 0)
		close(fd);
	local_err(p, "private control socket required");
	unlink(p);
	unlink(s);
	unsetenv("MH_ESSAI_SOCKET");
	rmdir(d);
}

int main(void)
{
	test_ids();
	test_leases();
	test_pretty();
	test_local();
	printf("test_hubctl : %d vérifications, %d échecs\n", checks, failures);
	return failures ? 1 : 0;
}
