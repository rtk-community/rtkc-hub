/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Client HTTP du serveur MCP (reqwest 0.12 bloquant, réglage du hub) : voir mcp_http.h.
 * Socket non bloquante et poll par tranches, sous un délai total ; OpenSSL sur la socket.
 * Toutes les valeurs de retour de la libc et d'OpenSSL sont vérifiées.
 */
#include "mcp_http.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <openssl/err.h>
#include <openssl/x509v3.h>

#include "http.h"

/* hyper : DEFAULT_MAX_BUFFER_SIZE (8192 + 4096 × 100), vérifié après chaque lecture incomplète */
#define MAX_HEAD (8192 + 4096 * 100)
#define MAX_HEADERS 100
#define MAX_BODY ((size_t)1 << 30)

void mcp_resp_free(mcp_resp *r)
{
	mh_buf_free(&r->body);
	free(r->loc);
	memset(r, 0, sizeof *r);
}

const char *mcp_status_reason(int c)
{
	static const struct {
		int c;
		const char *r;
	} t[] = {{100, "Continue"},
		 {101, "Switching Protocols"},
		 {102, "Processing"},
		 {103, "Early Hints"},
		 {200, "OK"},
		 {201, "Created"},
		 {202, "Accepted"},
		 {203, "Non Authoritative Information"},
		 {204, "No Content"},
		 {205, "Reset Content"},
		 {206, "Partial Content"},
		 {207, "Multi-Status"},
		 {208, "Already Reported"},
		 {226, "IM Used"},
		 {300, "Multiple Choices"},
		 {301, "Moved Permanently"},
		 {302, "Found"},
		 {303, "See Other"},
		 {304, "Not Modified"},
		 {305, "Use Proxy"},
		 {307, "Temporary Redirect"},
		 {308, "Permanent Redirect"},
		 {400, "Bad Request"},
		 {401, "Unauthorized"},
		 {402, "Payment Required"},
		 {403, "Forbidden"},
		 {404, "Not Found"},
		 {405, "Method Not Allowed"},
		 {406, "Not Acceptable"},
		 {407, "Proxy Authentication Required"},
		 {408, "Request Timeout"},
		 {409, "Conflict"},
		 {410, "Gone"},
		 {411, "Length Required"},
		 {412, "Precondition Failed"},
		 {413, "Payload Too Large"},
		 {414, "URI Too Long"},
		 {415, "Unsupported Media Type"},
		 {416, "Range Not Satisfiable"},
		 {417, "Expectation Failed"},
		 {418, "I'm a teapot"},
		 {421, "Misdirected Request"},
		 {422, "Unprocessable Entity"},
		 {423, "Locked"},
		 {424, "Failed Dependency"},
		 {425, "Too Early"},
		 {426, "Upgrade Required"},
		 {428, "Precondition Required"},
		 {429, "Too Many Requests"},
		 {431, "Request Header Fields Too Large"},
		 {451, "Unavailable For Legal Reasons"},
		 {500, "Internal Server Error"},
		 {501, "Not Implemented"},
		 {502, "Bad Gateway"},
		 {503, "Service Unavailable"},
		 {504, "Gateway Timeout"},
		 {505, "HTTP Version Not Supported"},
		 {506, "Variant Also Negotiates"},
		 {507, "Insufficient Storage"},
		 {508, "Loop Detected"},
		 {510, "Not Extended"},
		 {511, "Network Authentication Required"}};
	for (size_t i = 0; i < sizeof t / sizeof t[0]; i++)
		if (t[i].c == c)
			return t[i].r;
	return nullptr;
}

/* ------------------------------------------------------------------ lecture de la réponse */

typedef struct {
	const unsigned char *s;
	size_t n;
} span;

static bool tchar(unsigned char c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
	       (c && strchr("!#$%&'*+-.^_`|~", c));
}

static bool ieq(span a, const char *b)
{
	size_t n = strlen(b);
	if (a.n != n)
		return false;
	for (size_t i = 0; i < n; i++) {
		unsigned char x = a.s[i], y = (unsigned char)b[i];
		if (x >= 'A' && x <= 'Z')
			x = (unsigned char)(x + 32);
		if (x != y)
			return false;
	}
	return true;
}

/* Ligne suivante (« \n » ou « \r\n ») de p[*i..n) ; faux s'il n'y en a pas encore. */
static bool next_line(const unsigned char *p, size_t n, size_t *i, span *line)
{
	const unsigned char *nl = memchr(p + *i, '\n', n - *i);
	if (!nl)
		return false;
	size_t e = (size_t)(nl - p);
	size_t le = e > *i && p[e - 1] == '\r' ? e - 1 : e;
	line->s = p + *i;
	line->n = le - *i;
	*i = e + 1;
	return true;
}

static span trim(span v)
{
	while (v.n && (v.s[0] == ' ' || v.s[0] == '\t')) {
		v.s++;
		v.n--;
	}
	while (v.n && (v.s[v.n - 1] == ' ' || v.s[v.n - 1] == '\t'))
		v.n--;
	return v;
}

/* Corps en « chunked » à partir de p[i..n) : 1 fini, 0 à suivre, -1 refusé. */
static int chunked(const unsigned char *p, size_t n, size_t i, mh_buf *out)
{
	for (;;) {
		span line;
		if (!next_line(p, n, &i, &line))
			return 0;
		size_t k = 0;
		uint64_t sz = 0;
		int digits = 0;
		while (k < line.n) {
			unsigned char c = line.s[k];
			int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
			if (d < 0)
				break;
			if (sz > (UINT64_MAX >> 4))
				return -1;
			sz = sz * 16 + (uint64_t)d;
			digits++;
			k++;
		}
		while (k < line.n && (line.s[k] == ' ' || line.s[k] == '\t'))
			k++;
		if (!digits || (k < line.n && line.s[k] != ';'))
			return -1;
		if (sz == 0) {
			/* trailers jusqu'à la ligne vide */
			for (;;) {
				if (!next_line(p, n, &i, &line))
					return 0;
				if (line.n == 0)
					return 1;
			}
		}
		if (sz > MAX_BODY || n - i < sz + 1)
			return n - i >= sz + 1 ? -1 : 0;
		mh_buf_put(out, p + i, (size_t)sz);
		i += (size_t)sz;
		if (p[i] == '\r') {
			if (n - i < 2)
				return 0;
			if (p[i + 1] != '\n')
				return -1;
			i += 2;
		} else if (p[i] == '\n')
			i++;
		else
			return -1;
	}
}

int mcp_http_parse(const unsigned char *p, size_t n, bool eof, mcp_resp *out, size_t *head_len)
{
	size_t i = 0;
	span line;
	*head_len = 0;
	if (!next_line(p, n, &i, &line))
		return eof || n > MAX_HEAD ? -1 : 0;
	/* statut : HTTP/1.0 ou HTTP/1.1, trois chiffres, raison */
	if (line.n < 12 || memcmp(line.s, "HTTP/1.", 7) || (line.s[7] != '0' && line.s[7] != '1') || line.s[8] != ' ')
		return -1;
	for (int k = 9; k < 12; k++)
		if (line.s[k] < '0' || line.s[k] > '9')
			return -1;
	if (line.n > 12 && line.s[12] != ' ')
		return -1;
	int status = (line.s[9] - '0') * 100 + (line.s[10] - '0') * 10 + (line.s[11] - '0');
	if (status < 100)
		return -1;
	for (size_t k = 13; k < line.n; k++)
		if ((line.s[k] < 0x20 && line.s[k] != '\t') || line.s[k] == 0x7f)
			return -1;
	bool chunk = false, has_cl = false, has_te = false;
	free(out->loc);
	out->loc = nullptr;
	uint64_t cl = 0;
	int nh = 0;
	for (;;) {
		if (!next_line(p, n, &i, &line))
			return eof || n > MAX_HEAD ? -1 : 0;
		if (line.n == 0)
			break;
		if (++nh > MAX_HEADERS || i > MAX_HEAD)
			return -1;
		const unsigned char *colon = memchr(line.s, ':', line.n);
		if (!colon || colon == line.s)
			return -1;
		span name = {line.s, (size_t)(colon - line.s)};
		for (size_t k = 0; k < name.n; k++)
			if (!tchar(name.s[k]))
				return -1;
		span val = trim((span){colon + 1, line.n - name.n - 1});
		for (size_t k = 0; k < val.n; k++)
			if ((val.s[k] < 0x20 && val.s[k] != '\t') || val.s[k] == 0x7f)
				return -1;
		if (ieq(name, "location") && !out->loc && mh_utf8_valid((const char *)val.s, val.n)) {
			out->loc = malloc(val.n + 1);
			if (!out->loc)
				return -1;
			memcpy(out->loc, val.s, val.n);
			out->loc[val.n] = 0;
		}
		if (ieq(name, "transfer-encoding")) {
			has_te = true;
			/* dernier codage : chunked ? */
			size_t e = val.n;
			while (e && (val.s[e - 1] == ' ' || val.s[e - 1] == '\t' || val.s[e - 1] == ','))
				e--;
			size_t st = e;
			while (st && val.s[st - 1] != ',')
				st--;
			chunk = ieq(trim((span){val.s + st, e - st}), "chunked");
		} else if (ieq(name, "content-length")) {
			/* valeurs (liste) toutes égales */
			size_t k = 0;
			while (k <= val.n) {
				size_t e = k;
				while (e < val.n && val.s[e] != ',')
					e++;
				span part = trim((span){val.s + k, e - k});
				if (!part.n)
					return -1;
				uint64_t v = 0;
				for (size_t q = 0; q < part.n; q++) {
					if (part.s[q] < '0' || part.s[q] > '9' || v > UINT64_MAX / 10)
						return -1;
					v = v * 10 + (uint64_t)(part.s[q] - '0');
				}
				if (has_cl && v != cl)
					return -1;
				cl = v;
				has_cl = true;
				k = e + 1;
			}
		}
	}
	*head_len = i;
	out->status = status;
	if (status >= 100 && status < 200 && status != 101)
		return 2; /* réponse d'attente : sautée */
	mh_buf_reset(&out->body);
	out->body_ok = true;
	if (status == 204 || status == 304 || status == 101)
		return 1;
	if (has_te) {
		if (chunk) {
			int r = chunked(p, n, i, &out->body);
			if (r == 1)
				return 1;
			if (r < 0 || eof) {
				out->body_ok = false;
				return 1;
			}
			return 0;
		}
		has_cl = false;
	}
	if (has_cl) {
		if (cl > MAX_BODY) {
			out->body_ok = false;
			return 1;
		}
		if (n - i >= cl) {
			mh_buf_put(&out->body, p + i, (size_t)cl);
			return 1;
		}
		if (eof) {
			out->body_ok = false;
			return 1;
		}
		return 0;
	}
	if (!eof)
		return n - i > MAX_BODY ? (out->body_ok = false, 1) : 0;
	mh_buf_put(&out->body, p + i, n - i);
	return 1;
}

/* ------------------------------------------------------------------ connexion */

static int64_t mono_ms(void)
{
	struct timespec t;
	if (clock_gettime(CLOCK_MONOTONIC, &t) != 0)
		return 0;
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* poll jusqu'à l'échéance : 1 prêt, 0 délai, -1 erreur. */
static int wait_fd(int fd, short ev, int64_t deadline)
{
	for (;;) {
		int64_t left = deadline - mono_ms();
		if (left <= 0)
			return 0;
		struct pollfd p = {fd, ev, 0};
		int r = poll(&p, 1, (int)(left > 1000 ? 1000 : left));
		if (r < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (r > 0)
			return 1;
	}
}

static int connect_one(const struct addrinfo *a, int64_t deadline)
{
	int fd = socket(a->ai_family, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (fd < 0)
		return -1;
	if (connect(fd, a->ai_addr, a->ai_addrlen) != 0) {
		if (errno != EINPROGRESS || wait_fd(fd, POLLOUT, deadline) != 1) {
			close(fd);
			return -1;
		}
		int e = 0;
		socklen_t el = sizeof e;
		if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &e, &el) != 0 || e != 0) {
			close(fd);
			return -1;
		}
	}
	return fd;
}

typedef struct {
	int fd;
	SSL *ssl;
	int64_t deadline;
} conn;

static void conn_close(conn *c)
{
	if (c->ssl) {
		(void)SSL_shutdown(c->ssl);
		SSL_free(c->ssl);
	}
	ERR_clear_error();
	if (c->fd >= 0)
		close(c->fd); /* erreur sans suite possible */
	c->fd = -1;
	c->ssl = nullptr;
}

/* Écrit tout : 0, ou -1. */
static int conn_write(conn *c, const char *d, size_t n)
{
	size_t off = 0;
	while (off < n) {
		if (c->ssl) {
			size_t w = 0;
			ERR_clear_error();
			if (SSL_write_ex(c->ssl, d + off, n - off, &w) == 1) {
				off += w;
				continue;
			}
			int e = SSL_get_error(c->ssl, 0);
			if ((e == SSL_ERROR_WANT_WRITE && wait_fd(c->fd, POLLOUT, c->deadline) == 1) ||
			    (e == SSL_ERROR_WANT_READ && wait_fd(c->fd, POLLIN, c->deadline) == 1))
				continue;
			return -1;
		}
		ssize_t w = send(c->fd, d + off, n - off, MSG_NOSIGNAL);
		if (w > 0) {
			off += (size_t)w;
			continue;
		}
		if (w < 0 && errno == EINTR)
			continue;
		if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) && wait_fd(c->fd, POLLOUT, c->deadline) == 1)
			continue;
		return -1;
	}
	return 0;
}

/* Lit : >0 octets, 0 fin du flux, -1 erreur, -2 délai. */
static ssize_t conn_read(conn *c, unsigned char *b, size_t n)
{
	for (;;) {
		if (c->ssl) {
			size_t r = 0;
			ERR_clear_error();
			if (SSL_read_ex(c->ssl, b, n, &r) == 1)
				return (ssize_t)r;
			int e = SSL_get_error(c->ssl, 0);
			if (e == SSL_ERROR_ZERO_RETURN)
				return 0;
			if (e == SSL_ERROR_SYSCALL && ERR_peek_error() == 0)
				return 0; /* fin sans close_notify */
			int w = e == SSL_ERROR_WANT_READ ? wait_fd(c->fd, POLLIN, c->deadline)
			      : e == SSL_ERROR_WANT_WRITE ? wait_fd(c->fd, POLLOUT, c->deadline)
							   : -1;
			if (w == 1)
				continue;
			return w == 0 ? -2 : -1;
		}
		ssize_t r = recv(c->fd, b, n, 0);
		if (r >= 0)
			return r;
		if (errno == EINTR)
			continue;
		if (errno == EAGAIN || errno == EWOULDBLOCK) {
			int w = wait_fd(c->fd, POLLIN, c->deadline);
			if (w == 1)
				continue;
			return w == 0 ? -2 : -1;
		}
		return -1;
	}
}

/* Hôte sans crochets. */
static void bare_host(const char *h, char *out, size_t on)
{
	size_t n = strlen(h);
	if (n >= 2 && h[0] == '[') {
		snprintf(out, on, "%.*s", (int)(n - 2), h + 1);
	} else
		snprintf(out, on, "%s", h);
}

static bool is_ip(const char *h)
{
	unsigned char b[16];
	return inet_pton(AF_INET, h, b) == 1 || inet_pton(AF_INET6, h, b) == 1;
}

bool mcp_http_clair_refuse(const mu_url *u)
{
	if (strcmp(u->scheme, "http"))
		return false;
	const char *h = u->host ? u->host : "";
	return strcmp(h, "127.0.0.1") && strcmp(h, "[::1]") && strcmp(h, "localhost");
}

bool mcp_http_boucle_locale(const struct sockaddr *a)
{
	if (a->sa_family == AF_INET) {
		struct sockaddr_in v4;
		memcpy(&v4, a, sizeof v4);
		return ntohl(v4.sin_addr.s_addr) >> 24 == 127;
	}
	if (a->sa_family == AF_INET6) {
		struct sockaddr_in6 v6;
		memcpy(&v6, a, sizeof v6);
		return IN6_IS_ADDR_LOOPBACK(&v6.sin6_addr);
	}
	return false;
}

static int conn_open(SSL_CTX *ctx, const mu_url *u, int64_t deadline, conn *c)
{
	bool tls = !strcmp(u->scheme, "https");
	c->fd = -1;
	c->ssl = nullptr;
	c->deadline = deadline;
	char host[300];
	bare_host(u->host, host, sizeof host);
	char port[8];
	snprintf(port, sizeof port, "%d", mu_port_or_default(u));
	struct addrinfo hints, *res = nullptr;
	memset(&hints, 0, sizeof hints);
	hints.ai_socktype = SOCK_STREAM;
	if (getaddrinfo(host, port, &hints, &res) != 0)
		return -1;
	for (struct addrinfo *a = res; a && c->fd < 0; a = a->ai_next)
		if (tls || mcp_http_boucle_locale(a->ai_addr)) /* sans TLS : jamais hors de ce poste */
			c->fd = connect_one(a, deadline);
	freeaddrinfo(res);
	if (c->fd < 0)
		return -1;
	if (!tls)
		return 0;
	c->ssl = SSL_new(ctx);
	if (!c->ssl || SSL_set_fd(c->ssl, c->fd) != 1)
		goto fail;
	bool ip = is_ip(host);
	if (ip) {
		if (X509_VERIFY_PARAM_set1_ip_asc(SSL_get0_param(c->ssl), host) != 1)
			goto fail;
	} else {
		X509_VERIFY_PARAM *vp = SSL_get0_param(c->ssl);
		X509_VERIFY_PARAM_set_hostflags(vp, X509_CHECK_FLAG_NEVER_CHECK_SUBJECT);
		if (SSL_set_tlsext_host_name(c->ssl, host) != 1 || X509_VERIFY_PARAM_set1_host(vp, host, 0) != 1)
			goto fail;
	}
	static const unsigned char alpn[] = "\x08http/1.1";
	if (SSL_set_alpn_protos(c->ssl, alpn, sizeof alpn - 1) != 0)
		goto fail;
	SSL_set_connect_state(c->ssl);
	for (;;) {
		ERR_clear_error();
		int r = SSL_do_handshake(c->ssl);
		if (r == 1)
			break;
		int e = SSL_get_error(c->ssl, r);
		int w = e == SSL_ERROR_WANT_READ ? wait_fd(c->fd, POLLIN, deadline)
		      : e == SSL_ERROR_WANT_WRITE ? wait_fd(c->fd, POLLOUT, deadline)
						   : -1;
		if (w != 1)
			goto fail;
	}
	return 0;
fail:
	conn_close(c);
	return -1;
}

/* ------------------------------------------------------------------ requête */

typedef struct {
	char *name; /* minuscules */
	char **vals;
	size_t nv;
} hdr;

typedef struct {
	hdr *h;
	size_t n;
} hdrs;

static void hdrs_free(hdrs *s)
{
	for (size_t i = 0; i < s->n; i++) {
		for (size_t k = 0; k < s->h[i].nv; k++)
			free(s->h[i].vals[k]);
		free(s->h[i].vals);
		free(s->h[i].name);
	}
	free(s->h);
	s->h = nullptr;
	s->n = 0;
}

/* HeaderMap::append (insert : remplace les valeurs). */
static int hdr_add(hdrs *s, const char *name, const char *val, bool replace)
{
	size_t i = 0;
	while (i < s->n && strcmp(s->h[i].name, name))
		i++;
	if (i == s->n) {
		hdr *q = realloc(s->h, (s->n + 1) * sizeof *q);
		if (!q)
			return -1;
		s->h = q;
		s->h[i] = (hdr){strdup(name), nullptr, 0};
		if (!s->h[i].name)
			return -1;
		s->n++;
	} else if (replace) {
		for (size_t k = 0; k < s->h[i].nv; k++)
			free(s->h[i].vals[k]);
		s->h[i].nv = 0;
	}
	char **v = realloc(s->h[i].vals, (s->h[i].nv + 1) * sizeof *v);
	if (!v)
		return -1;
	s->h[i].vals = v;
	v[s->h[i].nv] = strdup(val);
	if (!v[s->h[i].nv])
		return -1;
	s->h[i].nv++;
	return 0;
}

/* HeaderMap::remove : swap_remove (la dernière entrée prend la place de l'entrée retirée). */
static void hdr_remove(hdrs *s, const char *name)
{
	for (size_t i = 0; i < s->n; i++)
		if (!strcmp(s->h[i].name, name)) {
			for (size_t k = 0; k < s->h[i].nv; k++)
				free(s->h[i].vals[k]);
			free(s->h[i].vals);
			free(s->h[i].name);
			s->h[i] = s->h[s->n - 1];
			s->n--;
			return;
		}
}

static int hdrs_clone(const hdrs *s, hdrs *d)
{
	*d = (hdrs){0};
	for (size_t i = 0; i < s->n; i++)
		for (size_t k = 0; k < s->h[i].nv; k++)
			if (hdr_add(d, s->h[i].name, s->h[i].vals[k], false) != 0) {
				hdrs_free(d);
				return -1;
			}
	return 0;
}

/* base64 STANDARD avec bourrage (base64::engine::general_purpose::STANDARD). */
static void b64_pad(const unsigned char *s, size_t n, mh_buf *out)
{
	static const char A[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	for (size_t i = 0; i < n; i += 3) {
		unsigned v = (unsigned)s[i] << 16 | (i + 1 < n ? (unsigned)s[i + 1] << 8 : 0) | (i + 2 < n ? s[i + 2] : 0);
		mh_buf_putc(out, A[(v >> 18) & 63]);
		mh_buf_putc(out, A[(v >> 12) & 63]);
		mh_buf_putc(out, i + 1 < n ? A[(v >> 6) & 63] : '=');
		mh_buf_putc(out, i + 2 < n ? A[v & 63] : '=');
	}
}

static int pct_decode(const char *s, mh_buf *out)
{
	for (size_t i = 0; s[i]; i++) {
		int a = -1, b = -1;
		if (s[i] == '%' && s[i + 1] && s[i + 2]) {
			char x = s[i + 1], y = s[i + 2];
			a = x >= '0' && x <= '9' ? x - '0' : x >= 'a' && x <= 'f' ? x - 'a' + 10 : x >= 'A' && x <= 'F' ? x - 'A' + 10 : -1;
			b = y >= '0' && y <= '9' ? y - '0' : y >= 'a' && y <= 'f' ? y - 'a' + 10 : y >= 'A' && y <= 'F' ? y - 'A' + 10 : -1;
		}
		if (a >= 0 && b >= 0) {
			mh_buf_putc(out, (char)(a * 16 + b));
			i += 2;
		} else
			mh_buf_putc(out, s[i]);
	}
	return mh_buf_failed(out) ? -1 : 0;
}

/* Cible de la requête (chemin et requête) et en-tête host. */
static void target_of(const mu_url *u, mh_buf *t, mh_buf *host)
{
	mh_buf_puts(t, u->path);
	if (u->has_query) {
		mh_buf_putc(t, '?');
		mh_buf_puts(t, u->query);
	}
	mh_buf_puts(host, u->host);
	if (u->port >= 0)
		mh_buf_putf(host, ":%d", u->port);
}

/* Adresse « previous » de tower-http : celle de la cible (sans identifiants ni fragment). */
static void uri_string(const mu_url *u, mh_buf *out)
{
	mh_buf_puts(out, u->scheme);
	mh_buf_puts(out, "://");
	mh_buf_puts(out, u->host);
	if (u->port >= 0)
		mh_buf_putf(out, ":%d", u->port);
	mh_buf_puts(out, u->path);
	if (u->has_query) {
		mh_buf_putc(out, '?');
		mh_buf_puts(out, u->query);
	}
}

static void url_err(mh_buf *err, const char *what, const mu_url *u)
{
	mh_buf_puts(err, what);
	mh_buf_puts(err, " for url (");
	mu_write(u, err);
	mh_buf_putc(err, ')');
}

/* Un échange : 0 et la réponse, -1 erreur d'envoi (« error sending request »). */
static int exchange(SSL_CTX *ctx, const char *method, const mu_url *u, const hdrs *hs, const char *body, size_t bl,
		    int64_t deadline, mcp_resp *out)
{
	mh_buf req, t, host;
	mh_buf_init(&req, 0);
	mh_buf_init(&t, 0);
	mh_buf_init(&host, 0);
	target_of(u, &t, &host);
	mh_buf_putf(&req, "%s %s HTTP/1.1\r\n", method, t.data ? t.data : "/");
	for (size_t i = 0; i < hs->n; i++)
		for (size_t k = 0; k < hs->h[i].nv; k++)
			mh_buf_putf(&req, "%s: %s\r\n", hs->h[i].name, hs->h[i].vals[k]);
	mh_buf_putf(&req, "host: %s\r\n\r\n", host.data ? host.data : "");
	if (body && bl)
		mh_buf_put(&req, body, bl);
	mh_buf_free(&t);
	mh_buf_free(&host);
	if (mh_buf_failed(&req)) {
		mh_buf_free(&req);
		return -1;
	}
	conn c;
	if (conn_open(ctx, u, deadline, &c) != 0) {
		mh_buf_free(&req);
		return -1;
	}
	int rc = conn_write(&c, req.data, req.len);
	mh_buf_free(&req);
	if (rc != 0) {
		conn_close(&c);
		return -1;
	}
	mh_buf in;
	mh_buf_init(&in, MAX_BODY + MAX_HEAD);
	unsigned char tmp[16384];
	bool eof = false, head_seen = false;
	rc = -1;
	for (;;) {
		size_t hl = 0;
		int p = mcp_http_parse((const unsigned char *)(in.data ? in.data : ""), in.len, eof, out, &hl);
		if (p == 2) {
			/* réponse 1xx : retirée, la suivante est lue */
			size_t rest = in.len - hl;
			memmove(in.data, in.data + hl, rest);
			in.len = rest;
			continue;
		}
		if (p == 1) {
			rc = 0;
			break;
		}
		if (p < 0) {
			if (hl) {
				rc = 0; /* en-tête lu, corps refusé */
				out->body_ok = false;
			}
			break;
		}
		if (hl)
			head_seen = true;
		if (eof)
			break;
		ssize_t k = conn_read(&c, tmp, sizeof tmp);
		if (k == 0)
			eof = true;
		else if (k < 0) {
			if (head_seen || hl) {
				/* délai ou erreur pendant le corps : statut gardé, texte vide */
				size_t h2 = 0;
				mcp_resp tr = {0};
				mh_buf_init(&tr.body, 0);
				if (mcp_http_parse((const unsigned char *)in.data, in.len, true, &tr, &h2) >= 1 && h2) {
					out->status = tr.status;
					out->body_ok = false;
					rc = 0;
				}
				mh_buf_free(&tr.body);
			}
			break;
		} else {
			mh_buf_put(&in, tmp, (size_t)k);
			if (mh_buf_failed(&in))
				break;
		}
	}
	mh_buf_free(&in);
	conn_close(&c);
	return rc;
}

/* Fin des messages de refus d'une adresse en http://. */
#define CLAIR_REGLE "rien ne part en clair hors de ce poste (127.0.0.1, ::1 ou localhost)"

static bool is_redirect(int s) { return s == 301 || s == 302 || s == 303 || s == 307 || s == 308; }

int mcp_http_send(SSL_CTX *ctx, const char *method_in, const mu_url *url_in, const char *token, const char *body,
		  size_t bl, const char *user_agent, int64_t timeout_ms, mcp_resp *out, mh_buf *err)
{
	memset(out, 0, sizeof *out);
	mh_buf_init(&out->body, MAX_BODY);
	mu_url u;
	if (mu_copy(url_in, &u) != 0) {
		mh_buf_puts(err, "builder error");
		return -1;
	}
	if (strcmp(u.scheme, "http") && strcmp(u.scheme, "https")) {
		url_err(err, "builder error", &u);
		mu_free(&u);
		return -1;
	}
	if (mcp_http_clair_refuse(&u)) {
		mh_buf_puts(err, "adresse en http:// refusée : " CLAIR_REGLE);
		mu_free(&u);
		return -1;
	}
	hdrs hs = {0};
	int rc = 0;
	/* identifiants de l'adresse : Basic, retirés de l'adresse */
	if (*u.user || *u.pass) {
		mh_buf up, a, b;
		mh_buf_init(&up, 0);
		mh_buf_init(&a, 0);
		mh_buf_init(&b, 0);
		if (pct_decode(u.user, &a) != 0 || pct_decode(u.pass, &b) != 0)
			rc = -1;
		mh_buf_put(&up, a.data, a.len);
		mh_buf_putc(&up, ':');
		mh_buf_put(&up, b.data, b.len);
		mh_buf h;
		mh_buf_init(&h, 0);
		mh_buf_puts(&h, "Basic ");
		b64_pad((const unsigned char *)(up.data ? up.data : ""), up.len, &h);
		if (mh_buf_failed(&up) || mh_buf_failed(&h) || hdr_add(&hs, "authorization", h.data, false) != 0)
			rc = -1;
		mh_buf_free(&h);
		mh_buf_free(&up);
		mh_buf_free(&a);
		mh_buf_free(&b);
		u.user[0] = 0;
		u.pass[0] = 0;
	}
	char clen[32];
	snprintf(clen, sizeof clen, "%zu", bl);
	mh_buf bearer;
	mh_buf_init(&bearer, 0);
	mh_buf_putf(&bearer, "Bearer %s", token);
	bool post = !strcmp(method_in, "POST");
	if (post && hdr_add(&hs, "content-type", "application/json", false) != 0)
		rc = -1;
	if (mh_buf_failed(&bearer) || hdr_add(&hs, "authorization", bearer.data, false) != 0)
		rc = -1;
	mh_buf_free(&bearer);
	if (post && hdr_add(&hs, "content-length", clen, false) != 0)
		rc = -1;
	if (hdr_add(&hs, "accept", "*/*", false) != 0 || hdr_add(&hs, "user-agent", user_agent, false) != 0)
		rc = -1;
	if (rc != 0) {
		hdrs_free(&hs);
		mu_free(&u);
		mh_buf_puts(err, "builder error");
		return -1;
	}
	mu_url first;
	if (mu_copy(&u, &first) != 0) {
		hdrs_free(&hs);
		mu_free(&u);
		mh_buf_puts(err, "builder error");
		return -1;
	}
	int64_t deadline = mono_ms() + timeout_ms;
	char method[8];
	snprintf(method, sizeof method, "%s", method_in);
	const char *b = body;
	size_t blen = bl;
	size_t nprev = 0;
	/* `hs` : en-têtes gardés d'un envoi à l'autre (ceux du premier, moins les en-têtes de corps
	 * quand une redirection change POST en GET, et moins les identifiants, pour de bon, dès
	 * qu'une redirection change d'hôte, de port ou de protocole : écart voulu, mcp_http.h) ;
	 * `cur` : ceux de l'envoi en cours (Referer ajouté). */
	hdrs cur;
	if (hdrs_clone(&hs, &cur) != 0) {
		hdrs_free(&hs);
		mu_free(&u);
		mu_free(&first);
		mh_buf_puts(err, "builder error");
		return -1;
	}
	for (;;) {
		out->status = 0;
		mh_buf_reset(&out->body);
		int x = exchange(ctx, method, &u, &cur, b, blen, deadline, out);
		if (x != 0) {
			url_err(err, "error sending request", &first);
			rc = -1;
			break;
		}
		if (!is_redirect(out->status)) {
			rc = 0;
			break;
		}
		/* tower-http : méthode et corps selon le statut (avant la lecture de Location) */
		if (((out->status == 301 || out->status == 302) && !strcmp(method, "POST")) || out->status == 303) {
			snprintf(method, sizeof method, "GET");
			b = nullptr;
			blen = 0;
			hdr_remove(&hs, "content-type");
			hdr_remove(&hs, "content-length");
			hdr_remove(&hs, "content-encoding");
			hdr_remove(&hs, "transfer-encoding");
		}
		if (!out->loc) {
			rc = 0;
			break;
		}
		/* resolve_uri : Url::join puis Uri::try_from (qui laisse le fragment de côté) */
		mu_url base, next;
		mh_buf us;
		mh_buf_init(&us, 0);
		uri_string(&u, &us);
		bool resolved = false;
		if (!mh_buf_failed(&us) && mu_parse(us.data, nullptr, &base) == 0) {
			resolved = mu_parse(out->loc, &base, &next) == 0;
			if (resolved && next.has_frag) {
				next.has_frag = false;
				next.frag[0] = 0;
			}
			mu_free(&base);
		}
		mh_buf_free(&us);
		free(out->loc);
		out->loc = nullptr;
		if (!resolved) {
			rc = 0;
			break;
		}
		/* Policy::default (10 redirections), puis le schéma ; l'erreur porte l'adresse de la
		 * requête d'origine (reqwest la remet sur l'erreur rendue par le service) */
		nprev++;
		if (nprev > 10) {
			url_err(err, "error following redirect", &first);
			mu_free(&next);
			rc = -1;
			break;
		}
		if (strcmp(next.scheme, "http") && strcmp(next.scheme, "https")) {
			url_err(err, "builder error", &first);
			mu_free(&next);
			rc = -1;
			break;
		}
		if (mcp_http_clair_refuse(&next)) {
			mh_buf_puts(err, "redirection vers une adresse en http:// refusée : " CLAIR_REGLE);
			mu_free(&next);
			rc = -1;
			break;
		}
		if (strcmp(next.host ? next.host : "", u.host ? u.host : "") || strcmp(next.scheme, u.scheme) ||
		    mu_port_or_default(&next) != mu_port_or_default(&u)) {
			hdr_remove(&hs, "authorization");
			hdr_remove(&hs, "cookie");
			hdr_remove(&hs, "cookie2");
			hdr_remove(&hs, "proxy-authorization");
			hdr_remove(&hs, "www-authenticate");
		}
		hdrs_free(&cur);
		if (hdrs_clone(&hs, &cur) != 0) {
			mu_free(&next);
			url_err(err, "error sending request", &first);
			rc = -1;
			break;
		}
		if (!(strcmp(next.scheme, "http") == 0 && strcmp(u.scheme, "https") == 0)) {
			mh_buf ref;
			mh_buf_init(&ref, 0);
			uri_string(&u, &ref);
			if (mh_buf_failed(&ref) || hdr_add(&cur, "referer", ref.data, true) != 0) {
				mh_buf_free(&ref);
				mu_free(&next);
				url_err(err, "error sending request", &first);
				rc = -1;
				break;
			}
			mh_buf_free(&ref);
		}
		/* « next » devient l'adresse courante ; ses identifiants ne servent pas */
		mu_free(&u);
		u = next;
	}
	hdrs_free(&cur);
	hdrs_free(&hs);
	mu_free(&u);
	mu_free(&first);
	return rc;
}
