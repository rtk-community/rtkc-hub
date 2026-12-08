/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Contrôleurs locaux de l'hôte (local_control.rs, redundancy.rs). Voir local_ctl.h.
 *
 * Extension GNU isolée ici (regles-c.md § 0 bis) : SO_PEERCRED et struct ucred (Linux), pour
 * vérifier que le pair de la socket de contrôle est le même utilisateur, comme peer_cred() de
 * tokio. Rien d'autre de GNU n'est employé.
 */
#define _GNU_SOURCE 1

#include <errno.h>
#include <event2/buffer.h>
#include <event2/bufferevent.h>
#include <event2/event.h>
#include <fcntl.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "json.h"
#include "local_ctl.h"
#include "serde.h"

#include "mh_common.h"

/* ------------------------------------------------------------------ chemins */

/* Path::components d'un chemin absolu : composants normaux (« . » et « / » répétés retirés),
 * « .. » refusé. Rend le nombre de composants (pointeurs dans `buf`, copie modifiable), -1 si le
 * chemin n'est pas absolu ou contient « .. ». */
static int components(const char *path, char *buf, size_t cap, char **parts, int max)
{
	size_t n = strlen(path);
	if (n == 0 || path[0] != '/' || n >= cap)
		return -1;
	memcpy(buf, path, n + 1);
	int k = 0;
	char *p = buf;
	while (*p) {
		while (*p == '/')
			*p++ = '\0';
		if (!*p)
			break;
		char *s = p;
		while (*p && *p != '/')
			p++;
		if (*p)
			*p++ = '\0';
		if (!strcmp(s, "."))
			continue;
		if (!strcmp(s, "..") || k >= max)
			return -1;
		parts[k++] = s;
	}
	return k;
}

/* ------------------------------------------------------------------ transport */

/* Cause d'un échec, pour le message du Rust. */
enum { XF_NONE, XF_TOO_LARGE, XF_EOF, XF_TIMEOUT, XF_IO };

typedef struct {
	struct event_base *base;
	mh_buf in;
	bool connected, done, failed;
	int why;   /* XF_* */
	int errnum; /* XF_IO : errno */
} xfer;

static void on_read(struct bufferevent *bev, void *arg)
{
	xfer *x = arg;
	struct evbuffer *b = bufferevent_get_input(bev);
	char chunk[512];
	/* comme la boucle du Rust : morceaux de 512 octets, 4 096 au plus, fin à la première ligne */
	while (!x->done && evbuffer_get_length(b) > 0) {
		int n = evbuffer_remove(b, chunk, sizeof chunk);
		if (n <= 0)
			break;
		mh_buf_put(&x->in, chunk, (size_t)n);
		if (mh_buf_failed(&x->in) || x->in.len > 4096) {
			x->failed = true;
			x->why = XF_TOO_LARGE;
			x->done = true;
		} else if (memchr(x->in.data, '\n', x->in.len)) {
			x->done = true;
		}
	}
	if (x->done)
		event_base_loopbreak(x->base);
}

static void on_event(struct bufferevent *bev, short what, void *arg)
{
	int e = EVUTIL_SOCKET_ERROR(); /* lu tout de suite : errno de l'appel qui a échoué */
	xfer *x = arg;
	if (what & BEV_EVENT_CONNECTED) {
		x->connected = true;
		event_base_loopbreak(x->base);
		return;
	}
	/* fin du flux avant la ligne, erreur, délai */
	x->failed = true;
	x->done = true;
	if (what & BEV_EVENT_TIMEOUT) {
		x->why = XF_TIMEOUT;
	} else if (what & BEV_EVENT_EOF) {
		x->why = XF_EOF;
	} else {
		x->why = XF_IO;
		if (!x->connected) {
			/* connexion refusée : libevent signale un refus immédiat (connect → ECONNREFUSED)
			 * sans errno ; sinon l'erreur est celle de la socket */
			int so = 0;
			socklen_t sl = sizeof so;
			if (getsockopt(bufferevent_getfd(bev), SOL_SOCKET, SO_ERROR, &so, &sl) == 0 && so)
				e = so;
			else
				e = ECONNREFUSED;
		}
		x->errnum = e ? e : EIO;
	}
	event_base_loopbreak(x->base);
}

/* Display d'un std::io::Error du système : « Connection refused (os error 111) ». */
static void os_error(char *err, size_t el, int e)
{
	snprintf(err, el, "%s (os error %d)", strerror(e), e);
}

#define FAIL(...)                                          \
	do {                                               \
		if (err)                                   \
			snprintf(err, el, __VA_ARGS__);    \
		goto out;                                  \
	} while (0)
#define FAIL_OS(e)                                         \
	do {                                               \
		if (err)                                   \
			os_error(err, el, (e));            \
		goto out;                                  \
	} while (0)

int mh_local_request_text(const char *env, const char *text, size_t tn, json_t **reply, char *err, size_t el)
{
	*reply = nullptr;
	if (err && el)
		err[0] = 0;
	const char *path = getenv(env);
	char name[4096], pinned[4200];
	int dir = -1, rc = -1;
	struct event_base *base = nullptr;
	struct bufferevent *bev = nullptr;
	mh_buf req, msg;
	mh_buf_init(&req, 8192);
	mh_buf_init(&msg, 0);
	xfer x = {0};
	mh_buf_init(&x.in, 8192);
	if (!path)
		FAIL("local control not configured");
	if (path[0] != '/')
		FAIL("absolute control socket required");
	/* Path::components : « / », puis les composants (« . » retiré, « .. » gardé) ; le dernier
	 * est la socket, les autres des dossiers ouverts un à un sans suivre de lien. */
	const char *leaf = nullptr;
	size_t leafn = 0;
	dir = open("/", O_RDONLY | O_CLOEXEC);
	if (dir < 0)
		FAIL_OS(errno);
	for (const char *p = path;;) {
		while (*p == '/')
			p++;
		const char *s = p;
		while (*p && *p != '/')
			p++;
		size_t l = (size_t)(p - s);
		if (l == 1 && s[0] == '.')
			continue;
		if (l == 0)
			break;
		if (leaf) {
			/* le composant précédent était un dossier */
			if (leafn == 2 && leaf[0] == '.' && leaf[1] == '.')
				FAIL("invalid control directory");
			if (leafn >= sizeof name)
				FAIL("control directory unavailable"); /* ENAMETOOLONG */
			memcpy(name, leaf, leafn);
			name[leafn] = 0;
			int fd = openat(dir, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
			close(dir);
			dir = fd;
			if (dir < 0)
				FAIL("control directory unavailable");
		}
		leaf = s;
		leafn = l;
	}
	if (!leaf)
		FAIL("invalid control socket");
	if (leafn == 2 && leaf[0] == '.' && leaf[1] == '.')
		FAIL("invalid control socket");
	uid_t uid = geteuid();
	struct stat ds, before, after;
	if (fstat(dir, &ds) != 0)
		FAIL_OS(errno);
	if (ds.st_uid != uid || (ds.st_mode & 0777) != 0700)
		FAIL("private control directory required");
	int pl = snprintf(pinned, sizeof pinned, "/proc/self/fd/%d/%.*s", dir, (int)leafn, leaf);
	if (pl < 0 || (size_t)pl >= sizeof pinned)
		FAIL_OS(ENAMETOOLONG);
	if (lstat(pinned, &before) != 0)
		FAIL_OS(errno);
	if (!S_ISSOCK(before.st_mode) || before.st_uid != uid || (before.st_mode & 0777) != 0600)
		FAIL("private control socket required");
	struct sockaddr_un sa = {.sun_family = AF_UNIX};
	if ((size_t)pl >= sizeof sa.sun_path)
		FAIL("path must be shorter than SUN_LEN");
	memcpy(sa.sun_path, pinned, (size_t)pl + 1);
	mh_buf_put(&req, text, tn);
	mh_buf_putc(&req, '\n');
	base = event_base_new();
	bev = base ? bufferevent_socket_new(base, -1, BEV_OPT_CLOSE_ON_FREE) : nullptr;
	if (!bev || mh_buf_failed(&req))
		FAIL_OS(ENOMEM);
	x.base = base;
	bufferevent_setcb(bev, on_read, nullptr, on_event, &x);
	/* délai de 30 s pour tout l'échange (tokio::time::timeout) */
	struct timeval tv = {30, 0};
	bufferevent_set_timeouts(bev, &tv, &tv);
	time_t start = time(nullptr);
	errno = 0;
	if (bufferevent_socket_connect(bev, (struct sockaddr *)&sa, (int)sizeof sa) != 0)
		FAIL_OS(errno ? errno : ECONNREFUSED);
	while (!x.connected && !x.done)
		if (event_base_dispatch(base) < 0)
			break;
	if (!x.connected) {
		if (x.why == XF_TIMEOUT)
			FAIL("control timeout; inspect status before retry");
		FAIL_OS(x.why == XF_IO ? x.errnum : ECONNREFUSED);
	}
	struct ucred cr;
	socklen_t cl = sizeof cr;
	if (getsockopt(bufferevent_getfd(bev), SOL_SOCKET, SO_PEERCRED, &cr, &cl) != 0)
		FAIL_OS(errno);
	if (cr.uid != uid)
		FAIL("control peer refused");
	if (lstat(pinned, &after) != 0)
		FAIL_OS(errno);
	if (after.st_dev != before.st_dev || after.st_ino != before.st_ino)
		FAIL("control socket changed");
	if (tn > 4095)
		FAIL("control request too large");
	if (bufferevent_write(bev, req.data, req.len) != 0 || bufferevent_enable(bev, EV_READ) != 0)
		FAIL_OS(ENOMEM);
	while (!x.done && time(nullptr) - start <= 30)
		if (event_base_dispatch(base) < 0)
			break;
	if (!x.done || x.why == XF_TIMEOUT)
		FAIL("control timeout; inspect status before retry");
	if (x.failed) {
		if (x.why == XF_TOO_LARGE)
			FAIL("control reply too large");
		if (x.why == XF_EOF)
			FAIL("control reply missing; inspect status before retry");
		FAIL_OS(x.errnum);
	}
	size_t nl = 0;
	for (size_t i = 0; i < x.in.len; i++)
		nl += x.in.data[i] == '\n';
	if (x.in.data[x.in.len - 1] != '\n' || nl != 1)
		FAIL("invalid control reply");
	/* serde_json::from_slice::<Value> : message de serde_json tel quel */
	json_t *v = nullptr;
	if (mh_serde_value_plain(x.in.data, x.in.len, &v, &msg) != 0)
		FAIL("%s", msg.data ? msg.data : "");
	if (!json_is_object(v) || !json_is_true(json_object_get(v, "ok"))) {
		json_decref(v);
		FAIL("operation refused; inspect current status");
	}
	*reply = v;
	rc = 0;
out:
	if (bev)
		bufferevent_free(bev);
	if (base)
		event_base_free(base);
	if (dir >= 0)
		close(dir);
	mh_buf_free(&req);
	mh_buf_free(&msg);
	mh_buf_free(&x.in);
	return rc;
}

#undef FAIL
#undef FAIL_OS

int mh_local_request_err(const char *env, const json_t *body, json_t **reply, char *err, size_t el)
{
	*reply = nullptr;
	mh_buf b;
	mh_buf_init(&b, 8192);
	int rc;
	if (mh_json_dump(body, &b) != 0 || mh_buf_failed(&b)) {
		if (err)
			snprintf(err, el, "control request too large");
		rc = -1;
	} else {
		rc = mh_local_request_text(env, b.data ? b.data : "", b.len, reply, err, el);
	}
	mh_buf_free(&b);
	return rc;
}

int mh_local_request(const char *env, const json_t *body, json_t **reply)
{
	return mh_local_request_err(env, body, reply, nullptr, 0);
}

/* ------------------------------------------------------------------ rapport de redondance */

int mh_read_private(const char *path, mh_buf *out)
{
	char buf[4096], *parts[256];
	int np = components(path, buf, sizeof buf, parts, 256);
	if (np < 1)
		return -1;
	int fd = open("/", O_RDONLY | O_CLOEXEC);
	for (int i = 0; fd >= 0 && i < np; i++) {
		int f = openat(fd, parts[i], O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK | (i + 1 < np ? O_DIRECTORY : 0));
		close(fd);
		fd = f;
	}
	if (fd < 0)
		return -1;
	int rc = -1;
	struct stat a, b;
	if (fstat(fd, &a) != 0 || !S_ISREG(a.st_mode) || a.st_nlink != 1 || a.st_uid != geteuid() ||
	    (a.st_mode & 0777) != 0600 || a.st_size > 16384)
		goto out;
	char data[16385];
	size_t n = 0;
	for (;;) {
		ssize_t r = read(fd, data + n, sizeof data - n);
		if (r < 0 && errno == EINTR)
			continue;
		if (r < 0)
			goto out;
		if (r == 0)
			break;
		n += (size_t)r;
		if (n == sizeof data)
			break;
	}
	if (fstat(fd, &b) != 0 || n > 16384 || (off_t)n != a.st_size || a.st_size != b.st_size ||
	    a.st_mtim.tv_sec != b.st_mtim.tv_sec || a.st_mtim.tv_nsec != b.st_mtim.tv_nsec ||
	    a.st_ctim.tv_sec != b.st_ctim.tv_sec || a.st_ctim.tv_nsec != b.st_ctim.tv_nsec)
		goto out;
	mh_buf_put(out, data, n);
	rc = mh_buf_failed(out) ? -1 : 0;
out:
	close(fd);
	return rc;
}

static void put_str(mh_buf *b, const char *s, size_t n)
{
	json_t *v = json_stringn(s, n);
	if (!v || mh_json_dump(v, b) != 0)
		b->failed = true;
	json_decref(v);
}

static void unavailable(mh_buf *out, const char *state, bool age, uint64_t age_s)
{
	mh_buf_putf(out, "{\"state\":\"%s\",\"age_seconds\":", state);
	if (age)
		mh_buf_putf(out, "%" PRIu64, age_s);
	else
		mh_buf_puts(out, "null");
	mh_buf_puts(out, ",\"report\":null,\"control_available\":false}");
}

/* identity : 1 à 64 caractères [A-Za-z0-9_-] */
static bool identity(const char *s, size_t n)
{
	if (n == 0 || n > 64)
		return false;
	for (size_t i = 0; i < n; i++) {
		char c = s[i];
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_'))
			return false;
	}
	return true;
}

void mh_redundancy_decode(const char *raw, size_t n, uint64_t now, mh_buf *out)
{
	static const char *const ROLES[] = {"standby", "active", "blocked", "promoting", "joining", "unconfigured"};
	static const char *const PHASES[] = {"idle", "preparing", "converging", "publishing", "blocked", "unconfigured"};
	enum { H_ROLE, H_GEN, H_REVOKED, H_PEER, H_LAG, NH };
	mh_field hub[NH] = {{.name = "role", .type = MH_T_ENUM, .variants = ROLES, .nvariants = 6},
			    {.name = "generation", .type = MH_T_U64},
			    {.name = "authority_revoked", .type = MH_T_BOOL},
			    {.name = "peer_healthy", .type = MH_T_OPT_BOOL},
			    {.name = "replication_lag_seconds", .type = MH_T_OPT_F64}};
	enum { G_PHASE, G_GEN, G_WORKER, NG };
	mh_field gin[NG] = {{.name = "phase", .type = MH_T_ENUM, .variants = PHASES, .nvariants = 6},
			    {.name = "generation", .type = MH_T_U64},
			    {.name = "worker", .type = MH_T_OPT_STR}};
	enum { R_SCHEMA, R_OBS, R_NODE, R_HUB, R_GINAN, NR };
	mh_field r[NR] = {{.name = "schema", .type = MH_T_U64},
			  {.name = "observed_unix_ms", .type = MH_T_U64},
			  {.name = "node", .type = MH_T_STR},
			  {.name = "hub", .type = MH_T_STRUCT, .deny = true, .sub = hub, .nsub = NH, .sub_name = "Hub"},
			  {.name = "ginan", .type = MH_T_STRUCT, .deny = true, .sub = gin, .nsub = NG, .sub_name = "Compute"}};
	mh_buf err;
	mh_buf_init(&err, 0);
	/* serde_json::from_slice::<Report> */
	if (mh_serde_struct_plain(raw, n, "Report", r, NR, true, &err) != 0) {
		unavailable(out, "invalid", false, 0);
		goto out;
	}
	if (r[R_SCHEMA].u != 1 || !identity(r[R_NODE].s, r[R_NODE].len) ||
	    (gin[G_WORKER].present && !identity(gin[G_WORKER].s, gin[G_WORKER].len)) ||
	    (hub[H_LAG].present && (!isfinite(hub[H_LAG].d) || hub[H_LAG].d < 0.0)) || r[R_OBS].u > now) {
		unavailable(out, "invalid", false, 0);
		goto out;
	}
	uint64_t age = now - r[R_OBS].u;
	if (age > 15000) {
		unavailable(out, "stale", true, age / 1000);
		goto out;
	}
	mh_buf_putf(out,
		    "{\"state\":\"recent\",\"age_seconds\":%" PRIu64 ",\"report\":{\"schema\":%" PRIu64
		    ",\"observed_unix_ms\":%" PRIu64 ",\"node\":",
		    age / 1000, r[R_SCHEMA].u, r[R_OBS].u);
	put_str(out, r[R_NODE].s, r[R_NODE].len);
	mh_buf_putf(out, ",\"hub\":{\"role\":\"%s\",\"generation\":%" PRIu64 ",\"authority_revoked\":%s,\"peer_healthy\":",
		    ROLES[hub[H_ROLE].i], hub[H_GEN].u, hub[H_REVOKED].b ? "true" : "false");
	mh_buf_puts(out, hub[H_PEER].present ? (hub[H_PEER].b ? "true" : "false") : "null");
	mh_buf_puts(out, ",\"replication_lag_seconds\":");
	if (hub[H_LAG].present)
		mh_json_put_f64(hub[H_LAG].d, out);
	else
		mh_buf_puts(out, "null");
	mh_buf_putf(out, "},\"ginan\":{\"phase\":\"%s\",\"generation\":%" PRIu64 ",\"worker\":", PHASES[gin[G_PHASE].i],
		    gin[G_GEN].u);
	if (gin[G_WORKER].present)
		put_str(out, gin[G_WORKER].s, gin[G_WORKER].len);
	else
		mh_buf_puts(out, "null");
	mh_buf_puts(out, "}},\"control_available\":false}");
out:
	mh_fields_free(r, NR);
	mh_buf_free(&err);
}

void mh_redundancy_status(mh_buf *out)
{
	const char *path = getenv("FAILOVER_STATUS_FILE");
	if (!path) {
		unavailable(out, "unconfigured", false, 0);
		return;
	}
	struct timespec ts;
	if (clock_gettime(CLOCK_REALTIME, &ts) != 0 || ts.tv_sec < 0) {
		unavailable(out, "invalid", false, 0);
		return;
	}
	uint64_t now = (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
	mh_buf raw;
	mh_buf_init(&raw, 32768);
	if (mh_read_private(path, &raw) != 0)
		unavailable(out, "unavailable", false, 0);
	else
		mh_redundancy_decode(raw.data ? raw.data : "", raw.len, now, out);
	mh_buf_free(&raw);
}
