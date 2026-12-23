/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Passerelle WebSocket des rovers, état partagé : voir rover_gw.h. */
#include "rover_gw.h"

#include <errno.h>
#include <openssl/crypto.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "buf.h"
#include "comptes.h"
#include "log.h"
#include "mh_auth.h"
#include "prive.h"

#include "mh_common.h"

static double mono_s(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

/* ------------------------------------------------------------------ tickets */

typedef struct {
	char id[33];
	char dev[13];
	double exp;
} ticket;

static pthread_mutex_t tmu = PTHREAD_MUTEX_INITIALIZER;
static ticket *tickets;
static size_t nt, capt;

bool mh_gw_issue_ticket(const char *device, char out[33])
{
	bool ok = false;
	pthread_mutex_lock(&tmu);
	double now = mono_s();
	size_t k = 0;
	for (size_t i = 0; i < nt; i++)
		if (tickets[i].exp > now)
			tickets[k++] = tickets[i];
	nt = k;
	if (nt >= MH_GW_MAX_TICKETS)
		goto out;
	if (nt == capt) {
		size_t nc = capt ? capt * 2 : 64;
		ticket *t = realloc(tickets, nc * sizeof *t);
		if (!t)
			goto out;
		tickets = t;
		capt = nc;
	}
	ticket *t = &tickets[nt];
	if (mh_random_token(t->id, 32) != 0)
		goto out;
	snprintf(t->dev, sizeof t->dev, "%s", device ? device : "");
	t->exp = now + MH_GW_TICKET_TTL_S;
	memcpy(out, t->id, 33);
	nt++;
	ok = true;
out:
	pthread_mutex_unlock(&tmu);
	return ok;
}

bool mh_gw_consume_ticket(const char *id, size_t n, char dev[13])
{
	bool ok = false;
	pthread_mutex_lock(&tmu);
	for (size_t i = 0; i < nt; i++) {
		if (strlen(tickets[i].id) != n || CRYPTO_memcmp(tickets[i].id, id, n) != 0)
			continue;
		ok = tickets[i].exp > mono_s();
		memcpy(dev, tickets[i].dev, 13);
		tickets[i] = tickets[--nt];
		break;
	}
	pthread_mutex_unlock(&tmu);
	return ok;
}

/* ------------------------------------------------------------------ sessions */

static atomic_size_t sessions;

bool mh_gw_reserve_session(void)
{
	size_t n = atomic_load(&sessions);
	for (;;) {
		if (n >= MH_GW_MAX_SESSIONS)
			return false;
		if (atomic_compare_exchange_weak(&sessions, &n, n + 1))
			return true;
	}
}

void mh_gw_release_session(void)
{
	atomic_fetch_sub(&sessions, 1);
}

/* ------------------------------------------------------------------ noms des sessions d'appareil */

typedef struct {
	char hash[65];
	char dev[13];
	double t;
} gwuser;

static pthread_mutex_t umu = PTHREAD_MUTEX_INITIALIZER;
static gwuser *users;
static size_t nu, capu;
static char **revoked;
static size_t nrev, caprev;
static char file_path[1100];

void mh_gw_file(const mh_config *cfg, char *out, size_t n)
{
	/* Dossier privé du hub (prive.h) ; chemin vide s'il n'est pas sûr : la table n'est alors ni
	 * écrite ni lue (audit de décembre 2026, P-08). */
	if (mh_prive_chemin(cfg, "passerelle-ws", out, n) != 0 && n)
		out[0] = '\0';
}

void mh_gw_init(const mh_config *cfg)
{
	mh_gw_file(cfg, file_path, sizeof file_path);
	/* Table vide au démarrage (aucune session ouverte) : un fichier d'un passage précédent est
	 * retiré. */
	if (unlink(file_path) != 0 && errno != ENOENT)
		mh_warn("passerelle WebSocket : ancienne table non retirée");
}

/* Recopie de la table pour mh-poller (sous umu). */
static void sync_file(void)
{
	if (!file_path[0])
		return;
	mh_buf b;
	mh_buf_init(&b, 0);
	for (size_t i = 0; i < nu; i++)
		mh_buf_putf(&b, "%s %s\n", users[i].hash, users[i].dev);
	if (mh_buf_failed(&b) || mh_prive_ecrire(file_path, b.data ? b.data : "", b.len) != 0)
		mh_warn("passerelle WebSocket : table non écrite");
	mh_buf_free(&b);
}

bool mh_gw_user_for(const char *device, char user[28])
{
	char tok[25];
	if (mh_random_token(tok, 24) != 0)
		return false;
	snprintf(user, 28, "ws-%s", tok);
	char h[65];
	mh_sha256_hex(user, strlen(user), h);
	bool ok = false;
	pthread_mutex_lock(&umu);
	double now = mono_s();
	size_t k = 0;
	for (size_t i = 0; i < nu; i++)
		if (now - users[i].t < 7.0 * 86400.0)
			users[k++] = users[i];
	nu = k;
	/* HashMap::insert : une empreinte déjà connue est remplacée. */
	size_t at = nu;
	for (size_t i = 0; i < nu; i++)
		if (!strcmp(users[i].hash, h))
			at = i;
	if (at == nu && nu == capu) {
		size_t nc = capu ? capu * 2 : 16;
		gwuser *u = realloc(users, nc * sizeof *u);
		if (!u)
			goto out;
		users = u;
		capu = nc;
	}
	memcpy(users[at].hash, h, 65);
	snprintf(users[at].dev, sizeof users[at].dev, "%s", device);
	users[at].t = now;
	if (at == nu)
		nu++;
	sync_file();
	ok = true;
out:
	pthread_mutex_unlock(&umu);
	return ok;
}

void mh_gw_forget(const char *user)
{
	char h[65];
	mh_sha256_hex(user, strlen(user), h);
	pthread_mutex_lock(&umu);
	for (size_t i = 0; i < nu; i++)
		if (!strcmp(users[i].hash, h)) {
			users[i] = users[--nu];
			sync_file();
			break;
		}
	pthread_mutex_unlock(&umu);
}

int mh_gw_hashes(const char *device, char (**out)[65], size_t *n)
{
	*out = nullptr;
	*n = 0;
	int rc = 0;
	pthread_mutex_lock(&umu);
	size_t m = 0;
	for (size_t i = 0; i < nu; i++)
		m += !strcmp(users[i].dev, device);
	if (m) {
		*out = malloc(m * sizeof **out);
		if (!*out) {
			rc = -1;
		} else {
			for (size_t i = 0; i < nu; i++)
				if (!strcmp(users[i].dev, device))
					memcpy((*out)[(*n)++], users[i].hash, 65);
		}
	}
	pthread_mutex_unlock(&umu);
	return rc;
}

void mh_gw_forget_device(const char *device)
{
	pthread_mutex_lock(&umu);
	bool known = false;
	for (size_t i = 0; i < nrev && !known; i++)
		known = !strcmp(revoked[i], device);
	if (!known) {
		if (nrev == caprev) {
			size_t nc = caprev ? caprev * 2 : 16;
			char **r = realloc(revoked, nc * sizeof *r);
			if (r) {
				revoked = r;
				caprev = nc;
			}
		}
		char *d = nrev < caprev ? strdup(device) : nullptr;
		if (d)
			revoked[nrev++] = d;
		else
			mh_error("passerelle WebSocket : appareil révoqué non retenu (mémoire)");
	}
	size_t k = 0;
	for (size_t i = 0; i < nu; i++)
		if (strcmp(users[i].dev, device) != 0)
			users[k++] = users[i];
	if (k != nu) {
		nu = k;
		sync_file();
	}
	pthread_mutex_unlock(&umu);
}

bool mh_gw_device_revoked(const char *device)
{
	pthread_mutex_lock(&umu);
	bool r = false;
	for (size_t i = 0; i < nrev && !r; i++)
		r = !strcmp(revoked[i], device);
	pthread_mutex_unlock(&umu);
	return r;
}

/* ------------------------------------------------------------------ table relue (poller) */

int mh_gw_table_load(const mh_config *cfg, mh_gw_table *t)
{
	memset(t, 0, sizeof *t);
	char p[1100];
	mh_gw_file(cfg, p, sizeof p);
	if (!p[0])
		return -1;
	/* Fichier ordinaire du compte du hub, sans suivre de lien, de taille bornée (prive.h). */
	int fd = open(p, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0)
		return errno == ENOENT ? 0 : -1;
	struct stat st;
	FILE *f = nullptr;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != geteuid() ||
	    (size_t)st.st_size > (size_t)4 * 1024 * 1024 || !(f = fdopen(fd, "r"))) {
		close(fd);
		return -1;
	}
	char line[128];
	size_t cap = 0;
	int rc = 0;
	while (fgets(line, sizeof line, f)) {
		char *sp = strchr(line, ' ');
		char *nl = strchr(line, '\n');
		if (!sp || !nl || sp - line != 64 || nl - sp - 1 > 12 || nl - sp - 1 < 1)
			continue;
		*nl = '\0';
		if (t->n == cap) {
			size_t nc = cap ? cap * 2 : 16;
			char(*h)[65] = realloc(t->hash, nc * sizeof *h);
			if (h)
				t->hash = h;
			char(*d)[13] = h ? realloc(t->dev, nc * sizeof *d) : nullptr;
			if (!h || !d) {
				rc = -1;
				break;
			}
			t->dev = d;
			cap = nc;
		}
		memcpy(t->hash[t->n], line, 64);
		t->hash[t->n][64] = '\0';
		snprintf(t->dev[t->n], 13, "%s", sp + 1);
		t->n++;
	}
	fclose(f);
	if (rc != 0)
		mh_gw_table_free(t);
	return rc;
}

const char *mh_gw_table_device_of(const mh_gw_table *t, const char *hash)
{
	for (size_t i = 0; i < t->n; i++)
		if (!strcmp(t->hash[i], hash))
			return t->dev[i];
	return nullptr;
}

void mh_gw_table_free(mh_gw_table *t)
{
	free(t->hash);
	free(t->dev);
	memset(t, 0, sizeof *t);
}

void mh_gw_free_all(void)
{
	pthread_mutex_lock(&tmu);
	free(tickets);
	tickets = nullptr;
	nt = capt = 0;
	pthread_mutex_unlock(&tmu);
	pthread_mutex_lock(&umu);
	free(users);
	users = nullptr;
	nu = capu = 0;
	for (size_t i = 0; i < nrev; i++)
		free(revoked[i]);
	free(revoked);
	revoked = nullptr;
	nrev = caprev = 0;
	pthread_mutex_unlock(&umu);
}
