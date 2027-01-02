/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * mh-host : l'agent serveur du hub (crates/hub/src/bin/hub_host.rs) en C. Toutes les
 * HOST_INTERVAL_S secondes (30), un relevé de l'hôte part vers le back-office
 * (POST {HUB_URL}/api/v1/host/report, en-tête x-host-token) ; une demande d'action rendue par le
 * back-office est seulement écrite dans {HOST_STATE_DIR}/request pour le service systemd de
 * l'hôte (deploy/host/) : rien n'est exécuté ici.
 *
 * Client HTTP minimal (HTTP/1.1, délai de 15 s pour toute la requête comme reqwest) ; HTTPS par
 * OpenSSL avec les autorités du système (le Rust : rustls et les racines de webpki).
 */
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "app.h"
#include "buf.h"
#include "horloge.h"
#include "host_agent.h"
#include "hostfs.h"
#include "http.h"
#include "json.h"
#include "log.h"
#include "storage_inventory.h"
#include "storage_lease.h"

#include "mh_common.h"

#define HTTP_TIMEOUT_S 15.0

/* Comparaisons sans memmem ni strncasecmp (hors POSIX.1-2008 pour memmem). */
static bool ci_prefix(const char *s, size_t n, const char *w)
{
	size_t l = strlen(w);
	if (n < l)
		return false;
	for (size_t i = 0; i < l; i++) {
		char c = s[i];
		if (c >= 'A' && c <= 'Z')
			c = (char)(c - 'A' + 'a');
		if (c != w[i])
			return false;
	}
	return true;
}

static const char *find(const char *h, size_t hn, const char *nd, size_t nn)
{
	for (size_t i = 0; nn <= hn && i + nn <= hn; i++)
		if (!memcmp(h + i, nd, nn))
			return h + i;
	return nullptr;
}

static double mono(void)
{
	return mh_hf_mono();
}

/* env_or : variable non vide après trim (et en UTF-8, comme std::env::var), sinon `d`. */
static const char *env_ok(const char *k)
{
	const char *v = getenv(k);
	if (!v || !mh_utf8_valid(v, strlen(v)))
		return nullptr;
	mh_sl t = mh_hf_trim((mh_sl){v, strlen(v)});
	return t.n ? v : nullptr;
}

static const char *env_or(const char *k, const char *d)
{
	const char *v = env_ok(k);
	return v ? v : d;
}

/* ------------------------------------------------------------------ client HTTP */

typedef struct {
	bool tls;
	char host[256];
	char port[8];
	unsigned portn;
	char *path;    /* chemin et requête (alloué) */
	char *display; /* URL comme le crate url l'écrit (message d'erreur de reqwest) */
} url;

static void url_free(url *u)
{
	free(u->path);
	free(u->display);
}

/* « http(s)://hôte[:port]/chemin » ; faux : « builder error » de reqwest. */
static bool url_parse(const char *s, url *u)
{
	memset(u, 0, sizeof *u);
	size_t sl;
	if (ci_prefix(s, strlen(s), "http://")) {
		sl = 7;
	} else if (ci_prefix(s, strlen(s), "https://")) {
		sl = 8;
		u->tls = true;
	} else {
		return false;
	}
	const char *h = s + sl, *e = h;
	while (*e && *e != '/' && *e != '?' && *e != '#')
		e++;
	const char *colon = nullptr;
	if (*h == '[') {
		const char *rb = memchr(h, ']', (size_t)(e - h));
		if (!rb)
			return false;
		colon = rb + 1 < e && rb[1] == ':' ? rb + 1 : nullptr;
	} else {
		colon = memchr(h, ':', (size_t)(e - h));
	}
	const char *hend = colon ? colon : e;
	size_t hl = (size_t)(hend - h);
	if (hl == 0 || hl >= sizeof u->host || memchr(h, '@', hl))
		return false;
	for (size_t i = 0; i < hl; i++) {
		char c = h[i];
		u->host[i] = c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
	}
	u->portn = u->tls ? 443 : 80;
	if (colon) {
		const char *pp = colon + 1;
		size_t pl = (size_t)(e - pp);
		uint64_t pv = 0;
		if (pl && (!mh_hf_u64((mh_sl){pp, pl}, &pv) || pv > 65535 || pp[0] == '+'))
			return false;
		if (pl)
			u->portn = (unsigned)pv;
	}
	snprintf(u->port, sizeof u->port, "%u", u->portn);
	const char *path = *e ? e : "/";
	u->path = strdup(*path == '/' ? path : "/");
	mh_buf d;
	mh_buf_init(&d, 0);
	mh_buf_puts(&d, u->tls ? "https://" : "http://");
	mh_buf_puts(&d, u->host);
	if (u->portn != (u->tls ? 443u : 80u))
		mh_buf_putf(&d, ":%u", u->portn);
	mh_buf_puts(&d, u->path ? u->path : "/");
	size_t dl;
	u->display = mh_buf_steal(&d, &dl);
	if (!u->path || !u->display) {
		url_free(u);
		return false;
	}
	return true;
}

typedef struct {
	int fd;
	SSL_CTX *ctx;
	SSL *ssl;
	double limit;
} conn;

static void conn_close(conn *c)
{
	if (c->ssl) {
		(void)SSL_shutdown(c->ssl);
		SSL_free(c->ssl);
	}
	SSL_CTX_free(c->ctx);
	if (c->fd >= 0)
		(void)mh_hf_close(c->fd); /* erreur sans suite possible */
}

static bool wait_fd(int fd, short ev, double limit)
{
	for (;;) {
		double left = limit - mono();
		if (left <= 0)
			return false;
		struct pollfd p = {fd, ev, 0};
		int r = poll(&p, 1, (int)(left * 1000) + 1);
		if (r < 0 && errno == EINTR)
			continue;
		if (r < 0)
			return false;
		if (r > 0)
			return true;
	}
}

static bool conn_open(conn *c, const url *u)
{
	struct addrinfo hints = {0}, *res = nullptr;
	hints.ai_socktype = SOCK_STREAM;
	char host[256];
	snprintf(host, sizeof host, "%s", u->host);
	if (host[0] == '[') {
		memmove(host, host + 1, strlen(host));
		char *rb = strchr(host, ']');
		if (rb)
			*rb = 0;
	}
	if (getaddrinfo(host, u->port, &hints, &res) != 0 || !res)
		return false;
	bool ok = false;
	for (struct addrinfo *a = res; a && !ok; a = a->ai_next) {
		int fd = socket(a->ai_family, a->ai_socktype | SOCK_CLOEXEC, a->ai_protocol);
		if (fd < 0)
			continue;
		int fl = fcntl(fd, F_GETFL);
		if (fl < 0 || fcntl(fd, F_SETFL, fl | O_NONBLOCK) != 0) {
			(void)mh_hf_close(fd); /* erreur sans suite possible */
			continue;
		}
		int r = connect(fd, a->ai_addr, a->ai_addrlen);
		if (r != 0 && errno == EINPROGRESS && wait_fd(fd, POLLOUT, c->limit)) {
			int err = 0;
			socklen_t el = sizeof err;
			r = getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &el) == 0 && err == 0 ? 0 : -1;
		}
		if (r == 0) {
			c->fd = fd;
			ok = true;
		} else {
			(void)mh_hf_close(fd); /* erreur sans suite possible */
		}
	}
	freeaddrinfo(res);
	if (!ok || !u->tls)
		return ok;
	/* HTTPS : autorités du système, nom vérifié ; chaque réglage vérifié */
	c->ctx = SSL_CTX_new(TLS_client_method());
	if (!c->ctx || SSL_CTX_set_min_proto_version(c->ctx, TLS1_2_VERSION) != 1 ||
	    SSL_CTX_set_default_verify_paths(c->ctx) != 1)
		return false;
	SSL_CTX_set_verify(c->ctx, SSL_VERIFY_PEER, nullptr);
	c->ssl = SSL_new(c->ctx);
	if (!c->ssl || SSL_set_fd(c->ssl, c->fd) != 1)
		return false;
	X509_VERIFY_PARAM *vp = SSL_get0_param(c->ssl);
	bool ip = strchr(host, ':') || strspn(host, "0123456789.") == strlen(host);
	if (ip ? X509_VERIFY_PARAM_set1_ip_asc(vp, host) != 1
	       : (SSL_set1_host(c->ssl, host) != 1 || SSL_set_tlsext_host_name(c->ssl, host) != 1))
		return false;
	for (;;) {
		int r = SSL_connect(c->ssl);
		if (r == 1)
			break;
		int e = SSL_get_error(c->ssl, r);
		if (e == SSL_ERROR_WANT_READ ? !wait_fd(c->fd, POLLIN, c->limit)
		    : e == SSL_ERROR_WANT_WRITE ? !wait_fd(c->fd, POLLOUT, c->limit)
						: true)
			return false;
	}
	return SSL_get_verify_result(c->ssl) == X509_V_OK;
}

static bool conn_write(conn *c, const char *d, size_t n)
{
	for (size_t off = 0; off < n;) {
		ssize_t k;
		if (c->ssl) {
			size_t w = 0;
			int r = SSL_write_ex(c->ssl, d + off, n - off, &w);
			if (r == 1) {
				off += w;
				continue;
			}
			int e = SSL_get_error(c->ssl, r);
			if (!(e == SSL_ERROR_WANT_READ ? wait_fd(c->fd, POLLIN, c->limit)
			      : e == SSL_ERROR_WANT_WRITE ? wait_fd(c->fd, POLLOUT, c->limit)
							  : false))
				return false;
			continue;
		}
		k = send(c->fd, d + off, n - off, MSG_NOSIGNAL);
		if (k > 0) {
			off += (size_t)k;
		} else if (k < 0 && (errno == EAGAIN || errno == EINTR)) {
			if (!wait_fd(c->fd, POLLOUT, c->limit))
				return false;
		} else {
			return false;
		}
	}
	return true;
}

/* Lit un morceau ; 0 à la fin, -1 erreur ou délai. */
static ssize_t conn_read(conn *c, char *b, size_t n)
{
	for (;;) {
		if (c->ssl) {
			size_t got = 0;
			int r = SSL_read_ex(c->ssl, b, n, &got);
			if (r == 1)
				return (ssize_t)got;
			int e = SSL_get_error(c->ssl, r);
			if (e == SSL_ERROR_ZERO_RETURN)
				return 0;
			if (!(e == SSL_ERROR_WANT_READ ? wait_fd(c->fd, POLLIN, c->limit)
			      : e == SSL_ERROR_WANT_WRITE ? wait_fd(c->fd, POLLOUT, c->limit)
							  : false))
				return -1;
			continue;
		}
		ssize_t k = recv(c->fd, b, n, 0);
		if (k >= 0)
			return k;
		if (errno != EAGAIN && errno != EINTR)
			return -1;
		if (!wait_fd(c->fd, POLLIN, c->limit))
			return -1;
	}
}

/* POST JSON ; 0 et le statut et le corps, -1 (transport : « error sending request for url »),
 * -2 (URL refusée : « builder error »). Corps : si lu en entier, `body_ok`. */
/* Valeur d'en-tête acceptée par la crate http (HeaderValue::from_str, que reqwest applique au
 * jeton) : tabulation, ou octets 0x20 à 0xFF sauf 0x7F. Sinon reqwest rend une « builder error » à
 * chaque envoi, sans rien envoyer ; le C fait de même (aucun en-tête injecté par un CR/LF). */
static bool header_value_ok(const char *v)
{
	for (const unsigned char *b = (const unsigned char *)v; *b; b++)
		if (!(*b == '\t' || (*b >= 0x20 && *b != 0x7f)))
			return false;
	return true;
}

static int post(const char *hub, const char *token, const char *json, size_t jl, int *status, mh_buf *body,
		bool *body_ok, char **display)
{
	*status = 0;
	*body_ok = false;
	*display = nullptr;
	mh_buf full;
	mh_buf_init(&full, 0);
	mh_buf_puts(&full, hub);
	mh_buf_puts(&full, "/api/v1/host/report");
	url u;
	bool parsed = !mh_buf_failed(&full) && url_parse(full.data, &u);
	mh_buf_free(&full);
	if (!parsed || !header_value_ok(token))
		return -2;
	*display = strdup(u.display);
	conn c = {.fd = -1, .limit = mono() + HTTP_TIMEOUT_S};
	int rc = -1;
	mh_buf req, raw;
	mh_buf_init(&req, 0);
	mh_buf_init(&raw, (size_t)64 * 1024 * 1024);
	if (!conn_open(&c, &u))
		goto out;
	mh_buf_putf(&req, "POST %s HTTP/1.1\r\ncontent-type: application/json\r\nx-host-token: %s\r\naccept: */*\r\n", u.path,
		    token);
	if (u.portn == (u.tls ? 443u : 80u))
		mh_buf_putf(&req, "host: %s\r\n", u.host);
	else
		mh_buf_putf(&req, "host: %s:%u\r\n", u.host, u.portn);
	mh_buf_putf(&req, "content-length: %zu\r\n\r\n", jl);
	mh_buf_put(&req, json, jl);
	if (mh_buf_failed(&req) || !conn_write(&c, req.data, req.len))
		goto out;
	/* en-tête de la réponse */
	char tmp[16384];
	size_t hend = 0;
	while (!hend) {
		ssize_t k = conn_read(&c, tmp, sizeof tmp);
		if (k <= 0)
			goto out;
		mh_buf_put(&raw, tmp, (size_t)k);
		if (mh_buf_failed(&raw))
			goto out;
		for (size_t i = 0; i + 3 < raw.len; i++)
			if (!memcmp(raw.data + i, "\r\n\r\n", 4)) {
				hend = i + 4;
				break;
			}
		if (raw.len > 65536 && !hend)
			goto out;
	}
	int st = 0;
	if (raw.len < 12 || strncmp(raw.data, "HTTP/1.", 7) || sscanf(raw.data + 9, "%3d", &st) != 1 || st < 100 ||
	    st > 999)
		goto out;
	*status = st;
	rc = 0;
	/* corps : Content-Length, chunked, ou jusqu'à la fermeture */
	long long clen = -1;
	bool chunked = false;
	for (size_t i = 0; i < hend;) {
		const char *e = find(raw.data + i, hend - i, "\r\n", 2);
		size_t l = e ? (size_t)(e - (raw.data + i)) : hend - i;
		const char *ln = raw.data + i;
		uint64_t cv;
		if (l > 15 && ci_prefix(ln, l, "content-length:") &&
		    mh_hf_u64(mh_hf_trim((mh_sl){ln + 15, l - 15}), &cv) && cv <= (uint64_t)INT64_MAX)
			clen = (long long)cv;
		if (l > 18 && ci_prefix(ln, l, "transfer-encoding:") && find(ln, l, "chunked", 7))
			chunked = true;
		i += l + 2;
	}
	mh_buf b;
	mh_buf_init(&b, (size_t)64 * 1024 * 1024);
	mh_buf_put(&b, raw.data + hend, raw.len - hend);
	bool eof = false, bad = false;
	for (;;) {
		if (!chunked && clen >= 0 && b.len >= (size_t)clen)
			break;
		if (chunked) {
			/* fin d'un corps chunked : « 0\r\n\r\n » */
			if (b.len >= 5 && !memcmp(b.data + b.len - 5, "0\r\n\r\n", 5))
				break;
		}
		ssize_t k = conn_read(&c, tmp, sizeof tmp);
		if (k < 0) {
			bad = true;
			break;
		}
		if (k == 0) {
			eof = true;
			break;
		}
		mh_buf_put(&b, tmp, (size_t)k);
		if (mh_buf_failed(&b)) {
			bad = true;
			break;
		}
	}
	if (!bad && !mh_buf_failed(&b)) {
		if (chunked) {
			mh_ha_dechunk(b.data ? b.data : "", b.len, body);
			*body_ok = !mh_buf_failed(body);
		} else if (clen < 0 || (size_t)clen <= b.len) {
			mh_buf_put(body, b.data ? b.data : "", clen >= 0 ? (size_t)clen : b.len);
			*body_ok = !mh_buf_failed(body) && (clen >= 0 || eof);
		}
	}
	mh_buf_free(&b);
out:
	conn_close(&c);
	url_free(&u);
	mh_buf_free(&req);
	mh_buf_free(&raw);
	return rc;
}

/* ------------------------------------------------------------------ boucle */

static void sleep_s(uint64_t s)
{
	while (s > 0) {
		uint64_t chunk = s > 86400 ? 86400 : s;
		struct timespec ts = {(time_t)chunk, 0}, rem;
		while (nanosleep(&ts, &rem) != 0 && errno == EINTR)
			ts = rem;
		s -= chunk;
	}
}

/* Fichier `nom` déposé par l'hôte il y a moins de 15 min : le relevé long est refait tout de suite. */
static bool recent(const char *state, const char *nom)
{
	char *p = mh_hf_join(state, nom);
	struct stat st;
	bool fresh = false;
	if (p && stat(p, &st) == 0) {
		int64_t ns_s;
		long ns_n;
		mh_hf_now(&ns_s, &ns_n);
		double el = (double)(ns_s - (int64_t)st.st_mtim.tv_sec) + (double)(ns_n - st.st_mtim.tv_nsec) / 1e9;
		fresh = el >= 0 && el < 900.0;
	}
	free(p);
	return fresh;
}

static bool result_fresh(const char *state)
{
	return recent(state, "action-result.json") || recent(state, "hub-check-done");
}

static json_t *or_null(json_t *v)
{
	return v ? v : json_null();
}

int main(void)
{
	if (signal(SIGPIPE, SIG_IGN) == SIG_ERR) {
		fprintf(stderr, "Error: SIGPIPE\n");
		return 1;
	}
	char err[2048] = "";
	mh_leases leases = {0};
	if (mh_leases_from_env(&leases, err, sizeof err) < 0) {
		fprintf(stderr, "Error: %s\n", err);
		return 1;
	}
	mh_log_init();
	const char *hub = env_or("HUB_URL", "http://127.0.0.1:80");
	const char *token = env_ok("HOST_AGENT_TOKEN");
	if (!token) {
		fprintf(stderr, "Error: HOST_AGENT_TOKEN manquant (voir .env)\n");
		mh_leases_release(&leases);
		return 1;
	}
	/* tracing_subscriber::fmt écrit sur la sortie standard : le journal de l'agent aussi (les
	 * erreurs de démarrage ci-dessus, comme l'Err de main du Rust, restent sur stderr) */
	if (fflush(stderr) != 0 || dup2(STDOUT_FILENO, STDERR_FILENO) < 0) {
		fprintf(stderr, "Error: sortie standard indisponible\n");
		mh_leases_release(&leases);
		return 1;
	}
	mh_ha_paths p = {env_or("HOST_PROC", "/proc"), env_or("HOST_SYS", "/host/sys"), env_or("HOST_ROOT", "/host"),
			 env_or("HOST_STATE_DIR", "/var/lib/hub/host"), env_or("DOCKER_SOCK", "/var/run/docker.sock")};
	const char *iv = env_or("HOST_INTERVAL_S", "30");
	uint64_t interval = 30;
	if (!mh_hf_u64((mh_sl){iv, strlen(iv)}, &interval))
		interval = 30;
	mh_ha_prev prev = {0};
	/* Instant::now() - 3600 s : premier tour avec l'inventaire */
	double last_inventory = mono() - 3600.0;
	mh_suivi_horloge suivi_heure = {0};
	char demande_ecrite[48] = ""; /* identifiant de la dernière demande écrite pour l'hôte */
	size_t rn = 0;
	char *rootn = mh_hf_norm(p.root, &rn);
	bool native = rootn && !strcmp(rootn, "/");
	free(rootn);
	mh_info("agent serveur : relevés toutes les %llu s vers %s", (unsigned long long)interval, hub);
	for (;;) {
		json_t *report = json_object();
		json_t *pct, *load, *mem, *swap, *rx, *tx, *ifaces;
		mh_ha_cpu(&p, &prev, &pct, &load);
		json_object_set_new(report, "cpu_pct", pct);
		json_object_set_new(report, "load_1", load);
		json_object_set_new(report, "temp_c", mh_ha_temperature(&p));
		mh_ha_memory(&p, &mem, &swap);
		json_object_set_new(report, "mem_used_pct", mem);
		json_object_set_new(report, "swap_used_pct", swap);
		json_t *disks = mh_ha_disks(&p);
		json_t *first = json_array_get(disks, 0);
		json_t *up = first ? json_object_get(first, "used_pct") : nullptr;
		json_object_set_new(report, "disk_used_pct", up && json_is_number(up) ? mh_ha_real(json_number_value(up))
										       : json_null());
		mh_ha_network(&p, &prev, mono(), &rx, &tx, &ifaces);
		json_object_set_new(report, "net_rx_bps", rx);
		json_object_set_new(report, "net_tx_bps", tx);
		json_object_set_new(report, "throttled", mh_ha_throttled(&p));
		json_t *containers = nullptr;
		mh_storage_place *places = nullptr;
		size_t nplaces = 0;
		if (mh_ha_docker_stats(&p, &containers, &places, &nplaces) != 0)
			containers = json_array();
		json_t *data = json_pack("{s:o, s:o, s:o, s:o}", "disks", disks, "ifaces", ifaces, "containers",
					 or_null(containers), "uptime_s", mh_ha_uptime(&p));
		char *onl = mh_hf_join(p.sys, "devices/system/cpu/online");
		size_t ol = 0;
		char *ot = onl ? mh_hf_read(onl, &ol) : nullptr;
		uint64_t mt;
		json_object_set_new(data, "capacity",
				    json_pack("{s:o, s:o}", "online_cpu_ids", ot ? mh_ha_online_cpus(ot, ol) : json_null(),
					      "memory_bytes",
					      mh_ha_meminfo(&p, "MemTotal", &mt) && mt <= (uint64_t)INT64_MAX
						      ? json_integer((json_int_t)mt)
						      : json_null()));
		free(ot);
		free(onl);
		char *mi = mh_hf_join(p.proc, "1/mountinfo");
		json_t *storage = mi ? mh_storage_collect(p.sys, mi, p.root, places, nplaces) : json_null();
		free(mi);
		/* propre au hub C : place des disques qui portent ses données */
		json_object_set_new(data, "hub_volumes", mh_ha_volumes(&p, places, nplaces));
		mh_ha_places_free(places, nplaces);
		mh_storage_enrich_smart(storage, native);
		if (!native) {
			char *sp = mh_hf_join(p.state, "storage-smart.json");
			if (sp)
				mh_storage_load_host_smart(storage, sp);
			free(sp);
		}
		json_object_set_new(data, "storage", storage);
		/* propre au hub C : état NTP de l'horloge du serveur */
		json_t *ntp = mh_horloge_lire();
		mh_horloge_suivre(ntp, mono(), &suivi_heure);
		json_object_set_new(data, "clock", ntp);
		json_object_set_new(report, "data", data);
		/* propre au hub C : l'agent sait suivre l'état de la demande (annulation comprise) */
		json_object_set_new(report, "demande_v", json_integer(1));
		bool fresh = result_fresh(p.state);
		if (mono() - last_inventory >= 600.0 || fresh) {
			json_t *inv = mh_ha_inventory(&p);
			json_object_set_new(inv, "backup", or_null(mh_ha_read_json(p.state, "backup.json")));
			json_object_set_new(report, "inventory", inv);
			json_t *upd = mh_ha_read_json(p.state, "updates.json");
			json_object_set_new(report, "updates", upd ? upd : json_object());
			json_object_set_new(report, "last_action", or_null(mh_ha_read_json(p.state, "action-result.json")));
			last_inventory = mono();
		}
		mh_buf js, body;
		mh_buf_init(&js, 0);
		mh_buf_init(&body, (size_t)64 * 1024 * 1024);
		int st = 0;
		bool body_ok = false;
		char *disp = nullptr;
		int rc = mh_json_dump(report, &js) == 0 ? post(hub, token, js.data, js.len, &st, &body, &body_ok, &disp) : -1;
		if (rc == -2) {
			mh_warn("back-office injoignable : builder error");
		} else if (rc < 0) {
			mh_warn("back-office injoignable : error sending request for url (%s)", disp ? disp : hub);
		} else if (st < 200 || st > 299) {
			const char *reason = mh_status_reason(st);
			mh_warn("rapport refusé : HTTP %d %s", st, reason && reason[0] ? reason : "<unknown status code>");
		} else if (body_ok) {
			json_t *v = mh_utf8_valid(body.data ? body.data : "", body.len)
					    ? mh_json_parse_serde(body.data ? body.data : "", body.len)
					    : nullptr;
			json_t *dm = v ? json_object_get(v, "demande") : nullptr;
			json_t *rq = v ? json_object_get(v, "request") : nullptr;
			if (dm) {
				/* Hub qui dit l'état de la demande à chaque relevé : request.json suit cet état
				 * (annulation comprise) ; l'ancien champ « request » est ignoré. */
				int dr = mh_ha_demande(p.state, dm, demande_ecrite, sizeof demande_ecrite);
				const char *da = json_string_value(json_object_get(dm, "action"));
				const char *di = json_string_value(json_object_get(dm, "id"));
				if (dr == 1) {
					mh_info("demande %s (%s) transmise à l'hôte", da ? da : "?", di ? di : "?");
					last_inventory = mono() - 600.0 + 60.0;
				} else if (dr == 2) {
					mh_warn("demande d'action retirée du dossier de l'hôte : annulée ou expirée au hub");
				} else if (dr < 0) {
					mh_warn("demande d'action illisible ou non écrite : rien transmis à l'hôte");
				}
			} else if (rq && json_is_string(rq)) {
				const char *req = json_string_value(rq);
				size_t rl = json_string_length(rq);
				char *f = mh_hf_join(p.state, "request");
				int fd = f ? open(f, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666) : -1;
				int en = fd < 0 ? errno : 0;
				bool ok = fd >= 0;
				for (size_t off = 0; ok && off < rl + 1;) {
					const char *src = off < rl ? req + off : "\n";
					size_t want = off < rl ? rl - off : 1;
					ssize_t k = write(fd, src, want);
					if (k < 0 && errno == EINTR)
						continue;
					if (k <= 0) {
						en = errno;
						ok = false;
						break;
					}
					off += (size_t)k;
				}
				if (fd >= 0 && close(fd) != 0 && ok) {
					en = errno;
					ok = false;
				}
				if (!ok)
					mh_warn("demande %s : %s (os error %d)", req, strerror(en), en);
				else
					mh_info("demande %s transmise à l'hôte (%s)", req, f);
				free(f);
				/* L'inventaire et le résultat seront relus au prochain tour. */
				last_inventory = mono() - 600.0 + 60.0;
			}
			json_decref(v);
		}
		free(disp);
		mh_buf_free(&js);
		mh_buf_free(&body);
		json_decref(report);
		sleep_s(interval);
	}
}
