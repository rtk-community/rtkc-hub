/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Client NTRIP v2 (crates/ntrip) : voir ntrip.h.
 */
#include <errno.h>
#include <event2/bufferevent.h>
#include <arpa/inet.h>
#include <event2/event.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <time.h>

#include "b64.h"
#include "ntrip.h"
#include "text.h"

#include "mh_common.h"

#define MAX_LINE 8192
#define CHUNK_LINE 1024

/* ------------------------------------------------------------------ lecture pure */

/* String::from_utf8_lossy puis trim_end_matches(['\r', '\n']). */
static void lossy_line(const unsigned char *s, size_t n, mh_buf *out)
{
	while (n && (s[n - 1] == '\r' || s[n - 1] == '\n'))
		n--;
	size_t i = 0;
	while (i < n) {
		unsigned char c = s[i];
		if (c < 0x80) {
			mh_buf_putc(out, (char)c);
			i++;
			continue;
		}
		size_t need = 0;
		unsigned char lo = 0x80, hi = 0xbf;
		if (c >= 0xc2 && c <= 0xdf)
			need = 1;
		else if (c >= 0xe0 && c <= 0xef) {
			need = 2;
			lo = c == 0xe0 ? 0xa0 : 0x80;
			hi = c == 0xed ? 0x9f : 0xbf;
		} else if (c >= 0xf0 && c <= 0xf4) {
			need = 3;
			lo = c == 0xf0 ? 0x90 : 0x80;
			hi = c == 0xf4 ? 0x8f : 0xbf;
		} else {
			mh_buf_puts(out, "\xef\xbf\xbd");
			i++;
			continue;
		}
		size_t k = 1;
		for (; k <= need && i + k < n; k++) {
			unsigned char b = s[i + k], l = k == 1 ? lo : 0x80, h = k == 1 ? hi : 0xbf;
			if (b < l || b > h)
				break;
		}
		if (k == need + 1) {
			mh_buf_put(out, (const char *)s + i, need + 1);
			i += need + 1;
		} else {
			mh_buf_puts(out, "\xef\xbf\xbd");
			i += k;
		}
	}
	/* une suite U+FFFD finale n'est pas « \r » ni « \n » : rien d'autre à retirer */
}

/* read_line_limited(max) : 1 ligne (dans out), 0 il faut plus d'octets, 2 fin de flux avant tout
 * octet, -1 ligne trop longue. */
static int take_line(struct evbuffer *in, bool eof, size_t max, mh_buf *out)
{
	size_t len = evbuffer_get_length(in);
	struct evbuffer_ptr p = evbuffer_search(in, "\n", 1, nullptr);
	size_t take;
	if (p.pos >= 0 && (size_t)p.pos < max)
		take = (size_t)p.pos + 1;
	else if (len >= max)
		return -1;
	else if (!eof)
		return 0;
	else if (len == 0)
		return 2;
	else
		take = len;
	unsigned char *d = evbuffer_pullup(in, (ev_ssize_t)take);
	lossy_line(d, take, out);
	evbuffer_drain(in, take);
	return 1;
}

static bool starts(const char *s, size_t n, const char *p)
{
	size_t l = strlen(p);
	return n >= l && !memcmp(s, p, l);
}

static bool contains(const char *s, size_t n, const char *p)
{
	size_t l = strlen(p);
	for (size_t i = 0; i + l <= n; i++)
		if (!memcmp(s + i, p, l))
			return true;
	return false;
}

/* État de lecture de l'en-tête, gardé entre deux appels (en-tête reçu en plusieurs fois). */
enum { H_FIRST = 0, H_LINES = 1 };

int mh_ntrip_head_step(struct evbuffer *in, bool eof, mh_ntrip_head *h, char *err, size_t el)
{
	/* h->status < 0 : ligne d'état déjà lue (SOURCETABLE ou HTTP), lignes d'en-tête en cours */
	for (;;) {
		mh_buf l;
		mh_buf_init(&l, 0);
		int r = take_line(in, eof, MAX_LINE, &l);
		if (r == 0) {
			mh_buf_free(&l);
			return 0;
		}
		if (r == -1) {
			mh_buf_free(&l);
			snprintf(err, el, "réponse inattendue du caster : ligne de plus de %d octets", MAX_LINE);
			return -1;
		}
		if (r == 2) {
			mh_buf_free(&l);
			snprintf(err, el, "réponse inattendue du caster : connexion fermée par le caster");
			return -1;
		}
		if (mh_buf_failed(&l)) {
			mh_buf_free(&l);
			snprintf(err, el, "mémoire");
			return -1;
		}
		const char *s = l.data ? l.data : "";
		size_t n = l.len;
		if (h->status >= 0 && !h->chunked && !h->sourcetable && h->status == 0) {
			/* première ligne */
			if (starts(s, n, "ICY 200")) {
				h->status = 200;
				unsigned char *b = evbuffer_pullup(in, 2);
				if (b && b[0] == '\r' && b[1] == '\n')
					evbuffer_drain(in, 2);
				else
					h->icy_pending = true;
				mh_buf_free(&l);
				return 1;
			}
			if (starts(s, n, "SOURCETABLE 200")) {
				h->status = -200;
				h->sourcetable = true;
			} else if (starts(s, n, "HTTP/1.")) {
				/* rest.get(2..5).parse::<u16>() */
				const char *rest = s + 7;
				size_t rl = n - 7;
				int st = 0;
				if (rl >= 5) {
					bool ok = true;
					/* bornes de caractère : un octet de continuation UTF-8 en 2 ou 5 les refuse */
					if (((unsigned char)rest[2] & 0xc0) == 0x80 ||
					    (rl > 5 && ((unsigned char)rest[5] & 0xc0) == 0x80))
						ok = false;
					/* u16::from_str : « + » admis devant */
					size_t a = 2, e = 5;
					if (ok && rest[a] == '+')
						a++;
					unsigned v = 0;
					if (a == e)
						ok = false;
					for (size_t k = a; ok && k < e; k++) {
						if (rest[k] < '0' || rest[k] > '9')
							ok = false;
						else
							v = v * 10 + (unsigned)(rest[k] - '0');
					}
					if (ok && v <= 65535)
						st = (int)v;
				}
				h->status = -(st ? st : 100000); /* négatif : lignes d'en-tête à lire */
			} else if (starts(s, n, "ERROR - Bad Password") || contains(s, n, "401")) {
				mh_buf_free(&l);
				snprintf(err, el, "authentification refusée (401)");
				return -1;
			} else if (starts(s, n, "ERROR - Mount Point Taken")) {
				mh_buf_free(&l);
				snprintf(err, el, "point de montage déjà alimenté (409)");
				return -1;
			} else {
				snprintf(err, el, "réponse inattendue du caster : %.*s", (int)n, s);
				mh_buf_free(&l);
				return -1;
			}
			mh_buf_free(&l);
			continue;
		}
		/* lignes d'en-tête */
		if (n == 0) {
			mh_buf_free(&l);
			h->status = h->status == -100000 ? 0 : -h->status;
			return 1;
		}
		const char *c = memchr(s, ':', n);
		if (c) {
			size_t ka, kl, va, vl;
			mh_trim_unicode(s, (size_t)(c - s), &ka, &kl);
			mh_trim_unicode(c + 1, n - (size_t)(c - s) - 1, &va, &vl);
			const char *k = s + ka, *v = c + 1 + va;
			char kb[32];
			if (kl < sizeof kb) {
				for (size_t i = 0; i < kl; i++)
					kb[i] = (k[i] >= 'A' && k[i] <= 'Z') ? (char)(k[i] - 'A' + 'a') : k[i];
				kb[kl] = 0;
				if (!strcmp(kb, "transfer-encoding"))
					h->chunked = vl == 7 && !strncasecmp(v, "chunked", 7);
				else if (!strcmp(kb, "content-type") && contains(v, vl, "sourcetable"))
					h->sourcetable = true;
			}
		}
		mh_buf_free(&l);
	}
}

int mh_ntrip_head_check(const mh_ntrip_head *h, const char *mp, char *err, size_t el)
{
	if (h->sourcetable) {
		snprintf(err, el, "mountpoint inconnu ou inactif : le caster a renvoyé sa sourcetable");
		return -1;
	}
	if (h->status == 200)
		return 0;
	if (h->status == 401)
		snprintf(err, el, "authentification refusée (401)");
	else if (h->status == 404)
		snprintf(err, el, "mountpoint inconnu ou inactif : le caster a renvoyé sa sourcetable");
	else if (h->status == 409)
		snprintf(err, el, "point de montage déjà alimenté (409)");
	else
		snprintf(err, el, "réponse inattendue du caster : statut HTTP %d %s", h->status, mp);
	return -1;
}

/* usize::from_str_radix(s, 16) */
static bool hex_size(const char *s, size_t n, size_t *out)
{
	size_t i = 0, v = 0;
	if (n && s[0] == '+')
		i = 1;
	if (i >= n)
		return false;
	for (; i < n; i++) {
		char c = s[i];
		unsigned d;
		if (c >= '0' && c <= '9')
			d = (unsigned)(c - '0');
		else if (c >= 'a' && c <= 'f')
			d = (unsigned)(c - 'a' + 10);
		else if (c >= 'A' && c <= 'F')
			d = (unsigned)(c - 'A' + 10);
		else
			return false;
		if (ckd_mul(&v, v, (size_t)16) || ckd_add(&v, v, (size_t)d))
			return false;
	}
	*out = v;
	return true;
}

int mh_ntrip_body_step(mh_ntrip_body *b, struct evbuffer *in, bool eof, uint8_t *buf, size_t cap, size_t *n,
		       char *err, size_t el)
{
	*n = 0;
	while (b->icy > 0) {
		unsigned char *p = evbuffer_pullup(in, 1);
		if (!p || evbuffer_get_length(in) == 0)
			return eof ? 0 : 2;
		char want = b->icy == 2 ? '\r' : '\n';
		if ((char)p[0] == want) {
			evbuffer_drain(in, 1);
			b->icy--;
		} else
			b->icy = 0;
	}
	if (!b->chunked) {
		size_t len = evbuffer_get_length(in);
		if (len == 0)
			return eof ? 0 : 2;
		int got = evbuffer_remove(in, buf, len < cap ? len : cap);
		if (got <= 0)
			return eof ? 0 : 2;
		*n = (size_t)got;
		return 1;
	}
	for (;;) {
		if (b->done)
			return 0;
		if (b->remaining == 0) {
			/* read_line_resumable(…, 1024) */
			size_t len = evbuffer_get_length(in);
			struct evbuffer_ptr p = evbuffer_search(in, "\n", 1, nullptr);
			size_t take;
			bool complete;
			if (p.pos >= 0) {
				take = (size_t)p.pos + 1;
				complete = true;
			} else {
				take = len;
				complete = eof;
			}
			if (len == 0 && b->line.len == 0 && eof)
				return 0;
			if (take > CHUNK_LINE - (b->line.len < CHUNK_LINE ? b->line.len : CHUNK_LINE) ||
			    b->line.len > CHUNK_LINE) {
				mh_buf_reset(&b->line);
				snprintf(err, el, "réponse inattendue du caster : ligne de plus de %d octets", CHUNK_LINE);
				return -1;
			}
			if (take) {
				unsigned char *d = evbuffer_pullup(in, (ev_ssize_t)take);
				mh_buf_put(&b->line, (const char *)d, take);
				evbuffer_drain(in, take);
			}
			if (!complete)
				return 2;
			mh_buf l;
			mh_buf_init(&l, 0);
			lossy_line((const unsigned char *)(b->line.data ? b->line.data : ""), b->line.len, &l);
			mh_buf_reset(&b->line);
			if (mh_buf_failed(&l)) {
				mh_buf_free(&l);
				snprintf(err, el, "mémoire");
				return -1;
			}
			size_t a, tl;
			mh_trim_unicode(l.data ? l.data : "", l.len, &a, &tl);
			const char *t = (l.data ? l.data : "") + a;
			if (tl == 0) {
				mh_buf_free(&l);
				continue; /* CRLF de fin du bloc précédent */
			}
			const char *semi = memchr(t, ';', tl);
			size_t hl = semi ? (size_t)(semi - t) : tl;
			if (!hex_size(t, hl, &b->remaining)) {
				snprintf(err, el, "réponse inattendue du caster : taille de bloc invalide : %.*s", (int)tl, t);
				mh_buf_free(&l);
				b->remaining = 0;
				return -1;
			}
			mh_buf_free(&l);
			if (b->remaining == 0) {
				b->done = true;
				return 0;
			}
		}
		size_t len = evbuffer_get_length(in);
		if (len == 0)
			return eof ? 0 : 2;
		size_t want = cap < b->remaining ? cap : b->remaining;
		int got = evbuffer_remove(in, buf, len < want ? len : want);
		if (got <= 0)
			return eof ? 0 : 2;
		b->remaining -= (size_t)got;
		*n = (size_t)got;
		return 1;
	}
}

/* ------------------------------------------------------------------ connexion (libevent) */

struct mh_ntrip {
	struct event_base *base;
	struct bufferevent *bev;
	struct event *timer;
	bool connected, eof, failed;
	int sock_err;
	mh_ntrip_body body;
	const _Atomic bool *cancel;
	bool cancelled;
	/* TLS : SSL sur BIO mémoire ; `plain` reçoit le clair (lu par l'en-tête et le corps) */
	SSL_CTX *ctx;
	SSL *ssl;
	BIO *rb, *wb;
	struct evbuffer *plain;
	bool close_notify; /* fin propre du flux TLS */
	bool tls_bad;      /* erreur TLS fatale (message dans tls_err) */
	char tls_err[384];
	/* deframer : en-tête d'enregistrement en cours de lecture, octets restants du corps */
	uint8_t rec_hdr[5];
	size_t rec_have, rec_left;
	bool rec_any;
	uint8_t alert[2]; /* alerte en clair en cours de lecture */
	size_t nalert;
	X509 *leaf; /* certificat présenté (rappel de vérification), pour les messages */
};

static int64_t mono_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static void on_event(struct bufferevent *bev, short what, void *arg)
{
	(void)bev;
	mh_ntrip *c = arg;
	if (what & BEV_EVENT_CONNECTED)
		c->connected = true;
	if (what & BEV_EVENT_EOF)
		c->eof = true;
	if (what & BEV_EVENT_ERROR) {
		c->failed = true;
		c->sock_err = EVUTIL_SOCKET_ERROR();
	}
	event_base_loopbreak(c->base);
}

static void on_read(struct bufferevent *bev, void *arg)
{
	(void)bev;
	mh_ntrip *c = arg;
	event_base_loopbreak(c->base);
}

static void on_timer(evutil_socket_t fd, short what, void *arg)
{
	(void)fd;
	(void)what;
	mh_ntrip *c = arg;
	event_base_loopbreak(c->base);
}

static void tls_pull(mh_ntrip *c);

/* Fait tourner la boucle jusqu'à un événement, l'échéance ou 200 ms (abandon vérifié) ; faux si
 * l'échéance est passée ou l'échange abandonné. */
static bool pump(mh_ntrip *c, int64_t deadline)
{
	if (c->cancel && *c->cancel) {
		c->cancelled = true;
		return false;
	}
	int64_t left = deadline - mono_ms();
	if (left <= 0)
		return false;
	if (left > 200)
		left = 200;
	struct timeval tv = {(time_t)(left / 1000), (suseconds_t)((left % 1000) * 1000)};
	evtimer_add(c->timer, &tv);
	event_base_loop(c->base, EVLOOP_ONCE);
	evtimer_del(c->timer);
	if (c->ssl)
		tls_pull(c);
	return true;
}

bool mh_ntrip_cancelled(const mh_ntrip *c)
{
	return c && c->cancelled;
}

void mh_ntrip_close(mh_ntrip *c)
{
	if (!c)
		return;
	if (c->ssl)
		SSL_free(c->ssl); /* libère aussi rb et wb */
	X509_free(c->leaf);
	if (c->ctx)
		SSL_CTX_free(c->ctx);
	if (c->plain)
		evbuffer_free(c->plain);
	if (c->bev)
		bufferevent_free(c->bev);
	if (c->timer)
		event_free(c->timer);
	if (c->base)
		event_base_free(c->base);
	mh_buf_free(&c->body.line);
	free(c);
}

/* ------------------------------------------------------------------ TLS (comme rustls) */

/* Noms des enum de rustls (Debug), pour les messages. */
static const char *content_type_name(unsigned t)
{
	switch (t) {
	case 0x14:
		return "ChangeCipherSpec";
	case 0x15:
		return "Alert";
	case 0x16:
		return "Handshake";
	case 0x17:
		return "ApplicationData";
	case 0x18:
		return "Heartbeat";
	default:
		return nullptr;
	}
}

static void alert_name(unsigned d, char *out, size_t n)
{
	static const struct {
		unsigned v;
		const char *s;
	} t[] = {{0x00, "CloseNotify"},
		 {0x0a, "UnexpectedMessage"},
		 {0x14, "BadRecordMac"},
		 {0x15, "DecryptionFailed"},
		 {0x16, "RecordOverflow"},
		 {0x1e, "DecompressionFailure"},
		 {0x28, "HandshakeFailure"},
		 {0x29, "NoCertificate"},
		 {0x2a, "BadCertificate"},
		 {0x2b, "UnsupportedCertificate"},
		 {0x2c, "CertificateRevoked"},
		 {0x2d, "CertificateExpired"},
		 {0x2e, "CertificateUnknown"},
		 {0x2f, "IllegalParameter"},
		 {0x30, "UnknownCA"},
		 {0x31, "AccessDenied"},
		 {0x32, "DecodeError"},
		 {0x33, "DecryptError"},
		 {0x3c, "ExportRestriction"},
		 {0x46, "ProtocolVersion"},
		 {0x47, "InsufficientSecurity"},
		 {0x50, "InternalError"},
		 {0x56, "InappropriateFallback"},
		 {0x5a, "UserCanceled"},
		 {0x64, "NoRenegotiation"},
		 {0x6d, "MissingExtension"},
		 {0x6e, "UnsupportedExtension"},
		 {0x6f, "CertificateUnobtainable"},
		 {0x70, "UnrecognisedName"},
		 {0x71, "BadCertificateStatusResponse"},
		 {0x72, "BadCertificateHashValue"},
		 {0x73, "UnknownPSKIdentity"},
		 {0x74, "CertificateRequired"},
		 {0x78, "NoApplicationProtocol"},
		 {0x79, "EncryptedClientHelloRequired"}};
	for (size_t i = 0; i < sizeof t / sizeof t[0]; i++)
		if (t[i].v == d) {
			snprintf(out, n, "%s", t[i].s);
			return;
		}
	snprintf(out, n, "Unknown(%u)", d); /* enum_builder : Unknown(u8) */
}

static void tls_fail(mh_ntrip *c, const char *msg)
{
	if (!c->tls_bad) {
		c->tls_bad = true;
		snprintf(c->tls_err, sizeof c->tls_err, "%s", msg);
	}
}

/* DeframerIter de rustls sur le chiffré reçu, avant OpenSSL : en-tête de chaque enregistrement
 * (type connu, version 0x03XX, longueur), alerte en clair, premier enregistrement attendu. */
static void deframe(mh_ntrip *c, const uint8_t *d, size_t n)
{
	size_t i = 0;
	while (i < n && !c->tls_bad) {
		if (c->rec_left) {
			size_t k = n - i < c->rec_left ? n - i : c->rec_left;
			/* alerte en clair (2 octets) : niveau et description */
			if (c->rec_hdr[0] == 0x15 && ((size_t)c->rec_hdr[3] << 8 | c->rec_hdr[4]) == 2) {
				for (size_t j = 0; j < k; j++)
					if (c->nalert < 2)
						c->alert[c->nalert++] = d[i + j];
				if (c->nalert == 2) {
					c->nalert = 0;
					if (c->alert[0] != 1) { /* fatale, ou niveau inconnu : AlertReceived */
						char nm[48], m[96];
						alert_name(c->alert[1], nm, sizeof nm);
						snprintf(m, sizeof m, "received fatal alert: %s", nm);
						tls_fail(c, m);
					}
				}
			}
			c->rec_left -= k;
			i += k;
			continue;
		}
		c->rec_hdr[c->rec_have++] = d[i++];
		if (c->rec_have < 5)
			continue;
		c->rec_have = 0;
		unsigned typ = c->rec_hdr[0], ver = (unsigned)c->rec_hdr[1] << 8 | c->rec_hdr[2];
		size_t len = (size_t)c->rec_hdr[3] << 8 | c->rec_hdr[4];
		if (!content_type_name(typ)) {
			tls_fail(c, "received corrupt message of type InvalidContentType");
			return;
		}
		bool known = ver == 0x0002 || ver == 0x0300 || ver == 0x0301 || ver == 0x0302 || ver == 0x0303 ||
			     ver == 0x0304 || ver == 0xfeff || ver == 0xfefd || ver == 0xfefc;
		if (!known && (ver & 0xff00) != 0x0300) {
			tls_fail(c, "received corrupt message of type UnknownProtocolVersion");
			return;
		}
		if (typ != 0x17 && len == 0) {
			tls_fail(c, "received corrupt message of type InvalidEmptyPayload");
			return;
		}
		if (len >= 16384 + 2048) {
			tls_fail(c, "received corrupt message of type MessageTooLarge");
			return;
		}
		if (!c->rec_any && (typ == 0x17 || typ == 0x18)) {
			char m[128];
			snprintf(m, sizeof m, "received unexpected message: got %s when expecting Handshake",
				 content_type_name(typ));
			tls_fail(c, m);
			return;
		}
		c->rec_any = true;
		c->rec_left = len;
	}
}

static void tls_flush(mh_ntrip *c)
{
	char tmp[16384];
	int k;
	while ((k = BIO_read(c->wb, tmp, sizeof tmp)) > 0)
		if (bufferevent_write(c->bev, tmp, (size_t)k) != 0)
			tls_fail(c, "mémoire");
}

/* Chiffré reçu → OpenSSL (après le deframer) → clair dans `plain`. */
static void tls_pull(mh_ntrip *c)
{
	struct evbuffer *in = bufferevent_get_input(c->bev);
	uint8_t tmp[16384];
	while (!c->tls_bad && evbuffer_get_length(in) > 0) {
		int k = evbuffer_remove(in, tmp, sizeof tmp);
		if (k <= 0)
			break;
		deframe(c, tmp, (size_t)k);
		if (c->tls_bad)
			break;
		if (BIO_write(c->rb, tmp, k) != k)
			tls_fail(c, "mémoire");
	}
	if (c->tls_bad || !SSL_is_init_finished(c->ssl))
		return;
	for (;;) {
		int r = SSL_read(c->ssl, tmp, sizeof tmp);
		if (r > 0) {
			evbuffer_add(c->plain, tmp, (size_t)r);
			continue;
		}
		int e = SSL_get_error(c->ssl, r);
		if (e == SSL_ERROR_ZERO_RETURN)
			c->close_notify = true;
		else if (e != SSL_ERROR_WANT_READ && e != SSL_ERROR_WANT_WRITE) {
			const char *why = ERR_reason_error_string(ERR_peek_last_error());
			tls_fail(c, why ? why : "erreur TLS");
		}
		break;
	}
	ERR_clear_error();
	tls_flush(c);
}

/* ServerName::try_from(host) : nom DNS (règles de rustls-pki-types) ou adresse IP. */
static bool dns_name_ok(const char *s)
{
	size_t n = strlen(s);
	if (n == 0 || n > 253)
		return false;
	size_t start = 0;
	int state = 0; /* 0 début, 1 lettre, 2 chiffres seuls, 3 finit par « - » */
	for (size_t idx = 0;; idx++) {
		int ch = idx < n ? (unsigned char)s[idx] : -1;
		if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_')
			state = 1;
		else if (ch >= '0' && ch <= '9')
			state = (state == 0 || state == 2) ? 2 : 1;
		else if (ch == '.' || ch == -1) {
			size_t len = idx - start;
			if (len == 0 || len > 63 || state == 3)
				return false;
			if (idx + 1 >= n)
				break;
			start = idx + 1;
			state = 0;
		} else if (ch == '-') {
			if (idx == start)
				return false;
			state = 3;
		} else
			return false;
	}
	return state != 2;
}

/* Ipv4Addr de Rust : quatre nombres décimaux sans zéro de tête, au plus 15 caractères. */
static bool ipv4_ok(const char *s)
{
	if (strlen(s) > 15)
		return false;
	for (int part = 0; part < 4; part++) {
		if (part && *s++ != '.')
			return false;
		if (*s < '0' || *s > '9')
			return false;
		if (*s == '0' && s[1] >= '0' && s[1] <= '9')
			return false;
		int v = 0, k = 0;
		while (*s >= '0' && *s <= '9' && k < 3) {
			v = v * 10 + (*s++ - '0');
			k++;
		}
		if (v > 255 || (*s >= '0' && *s <= '9'))
			return false;
	}
	return *s == 0;
}

static bool ipv6_ok(const char *s)
{
	unsigned char b[16];
	return strchr(s, ':') && inet_pton(AF_INET6, s, b) == 1;
}

/* Secondes Unix d'un ASN1_TIME (timegm n'est pas POSIX), 0 si illisible. */
static int64_t asn1_secs(const ASN1_TIME *t)
{
	struct tm tm;
	if (!t || ASN1_TIME_to_tm(t, &tm) != 1)
		return 0;
	int64_t y = (int64_t)tm.tm_year + 1900, mo = tm.tm_mon + 1, d = tm.tm_mday;
	y -= mo <= 2;
	int64_t era = (y >= 0 ? y : y - 399) / 400, yoe = y - era * 400;
	int64_t doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	int64_t days = era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
	return days * 86400 + tm.tm_hour * 3600 + tm.tm_min * 60 + tm.tm_sec;
}

/* Erreur de vérification du certificat, comme CertificateError de rustls (webpki) : d'abord les
 * propriétés du certificat lui-même (validité, puis basicConstraints : CaUsedAsEndEntity), comme
 * check_issuer_independent_properties, puis la chaîne (UnknownIssuer), puis le nom. */
static void cert_error(mh_ntrip *c, const char *host, bool ip)
{
	long v = SSL_get_verify_result(c->ssl);
	char m[384];
	X509 *leaf = c->leaf;
	c->leaf = nullptr;
	if (leaf && X509_get_version(leaf) != X509_VERSION_3) {
		/* webpki ne lit que les certificats v3 : refus dès la lecture */
		X509_free(leaf);
		tls_fail(c, "invalid peer certificate: Other(OtherError(UnsupportedCertVersion))");
		return;
	}
	if (leaf) {
		int64_t now = (int64_t)time(nullptr), nb = asn1_secs(X509_get0_notBefore(leaf)),
			na = asn1_secs(X509_get0_notAfter(leaf));
		bool ca = (X509_get_extension_flags(leaf) & EXFLAG_CA) != 0;
		X509_free(leaf);
		if (now < nb) {
			snprintf(m, sizeof m,
				 "invalid peer certificate: certificate not valid yet: verification time %lld (UNIX), but "
				 "certificate is not valid before %lld (%lld seconds in future)",
				 (long long)now, (long long)nb, (long long)(nb - now));
			tls_fail(c, m);
			return;
		}
		if (now > na) {
			snprintf(m, sizeof m,
				 "invalid peer certificate: certificate expired: verification time %lld (UNIX), but "
				 "certificate is not valid after %lld (%lld seconds ago)",
				 (long long)now, (long long)na, (long long)(now - na));
			tls_fail(c, m);
			return;
		}
		if (ca) {
			tls_fail(c, "invalid peer certificate: Other(OtherError(CaUsedAsEndEntity))");
			return;
		}
	}
	switch (v) {
	case X509_V_ERR_DEPTH_ZERO_SELF_SIGNED_CERT:
	case X509_V_ERR_SELF_SIGNED_CERT_IN_CHAIN:
	case X509_V_ERR_UNABLE_TO_GET_ISSUER_CERT:
	case X509_V_ERR_UNABLE_TO_GET_ISSUER_CERT_LOCALLY:
	case X509_V_ERR_UNABLE_TO_VERIFY_LEAF_SIGNATURE:
		tls_fail(c, "invalid peer certificate: UnknownIssuer");
		return;
	case X509_V_ERR_HOSTNAME_MISMATCH:
	case X509_V_ERR_IP_ADDRESS_MISMATCH: {
		/* NotValidForNameContext : noms présentés par subjectAltName */
		mh_buf b;
		mh_buf_init(&b, 0);
		mh_buf_putf(&b, "invalid peer certificate: certificate not valid for name \"%s\"; certificate ", host);
		X509 *x = SSL_get1_peer_certificate(c->ssl);
		GENERAL_NAMES *g = x ? X509_get_ext_d2i(x, NID_subject_alt_name, nullptr, nullptr) : nullptr;
		int ng = g ? sk_GENERAL_NAME_num(g) : 0;
		char names[16][64];
		int k = 0;
		for (int i = 0; i < ng && k < 16; i++) {
			GENERAL_NAME *gn = sk_GENERAL_NAME_value(g, i);
			if (gn->type == GEN_DNS) {
				const unsigned char *d = ASN1_STRING_get0_data(gn->d.dNSName);
				snprintf(names[k++], 64, "%.*s", ASN1_STRING_length(gn->d.dNSName), (const char *)d);
			} else if (gn->type == GEN_IPADD) {
				int l = ASN1_STRING_length(gn->d.iPAddress);
				const unsigned char *d = ASN1_STRING_get0_data(gn->d.iPAddress);
				if (l == 4 || l == 16)
					inet_ntop(l == 4 ? AF_INET : AF_INET6, d, names[k++], 64);
			}
		}
		if (k == 0)
			mh_buf_puts(&b, "is not valid for any names (according to its subjectAltName extension)");
		else if (k == 1)
			mh_buf_putf(&b, "is only valid for %s", names[0]);
		else {
			mh_buf_puts(&b, "is only valid for ");
			for (int i = 0; i < k - 1; i++)
				mh_buf_putf(&b, "%s%s", names[i], i < k - 2 ? ", " : "");
			mh_buf_putf(&b, " or %s", names[k - 1]);
		}
		if (g)
			GENERAL_NAMES_free(g);
		X509_free(x);
		(void)ip;
		tls_fail(c, mh_buf_failed(&b) || !b.data ? "mémoire" : b.data);
		mh_buf_free(&b);
		return;
	}
	default:
		snprintf(m, sizeof m, "invalid peer certificate: %s", X509_verify_cert_error_string(v));
		tls_fail(c, m);
	}
}

static int verify_cb(int ok, X509_STORE_CTX *st)
{
	SSL *ssl = X509_STORE_CTX_get_ex_data(st, SSL_get_ex_data_X509_STORE_CTX_idx());
	mh_ntrip *c = ssl ? SSL_get_app_data(ssl) : nullptr;
	X509 *x = X509_STORE_CTX_get0_cert(st);
	if (c && x && !c->leaf && X509_up_ref(x) == 1)
		c->leaf = x;
	return ok;
}

/* connect() de crates/ntrip après TCP : ServerName, négociation (10 s). 0, ou -1 et le message. */
static int tls_start(mh_ntrip *c, const mh_ntrip_ep *ep, int64_t outer, bool *timed_out, char *err, size_t el)
{
	bool ip = false;
	if (!dns_name_ok(ep->host)) {
		if (!ipv4_ok(ep->host) && !ipv6_ok(ep->host)) {
			snprintf(err, el, "TLS : nom de caster invalide : %s", ep->host);
			return -1;
		}
		ip = true;
	}
	c->ctx = SSL_CTX_new(TLS_client_method());
	c->plain = evbuffer_new();
	if (!c->ctx || !c->plain || SSL_CTX_set_min_proto_version(c->ctx, TLS1_2_VERSION) != 1 ||
	    SSL_CTX_set_default_verify_paths(c->ctx) != 1 ||
	    (ep->ca_file && SSL_CTX_load_verify_locations(c->ctx, ep->ca_file, nullptr) != 1)) {
		snprintf(err, el, "TLS : AC refusée");
		return -1;
	}
	SSL_CTX_set_verify(c->ctx, SSL_VERIFY_PEER, verify_cb);
	c->ssl = SSL_new(c->ctx);
	c->rb = BIO_new(BIO_s_mem());
	c->wb = BIO_new(BIO_s_mem());
	if (!c->ssl || !c->rb || !c->wb) {
		BIO_free(c->rb);
		BIO_free(c->wb);
		c->rb = c->wb = nullptr;
		snprintf(err, el, "mémoire");
		return -1;
	}
	SSL_set_app_data(c->ssl, c);
	SSL_set_bio(c->ssl, c->rb, c->wb);
	/* Le nom (ou l'adresse) du caster doit être attaché à la vérification : sans lui, OpenSSL
	 * accepterait n'importe quel certificat signé par une autorité reconnue. Tout échec arrête. */
	bool nom_ok;
	if (ip) {
		nom_ok = X509_VERIFY_PARAM_set1_ip_asc(SSL_get0_param(c->ssl), ep->host) == 1;
	} else {
		nom_ok = SSL_set_tlsext_host_name(c->ssl, ep->host) == 1 && /* SNI pour un nom seulement, comme rustls */
			 SSL_set1_host(c->ssl, ep->host) == 1;
	}
	if (!nom_ok) {
		snprintf(err, el, "TLS : nom de caster invalide : %s", ep->host);
		return -1;
	}
	SSL_set_connect_state(c->ssl);
	if (bufferevent_enable(c->bev, EV_READ) != 0) {
		snprintf(err, el, "mémoire");
		return -1;
	}
	int64_t dl = mono_ms() + 10000;
	for (;;) {
		struct evbuffer *in = bufferevent_get_input(c->bev);
		uint8_t tmp[16384];
		while (!c->tls_bad && evbuffer_get_length(in) > 0) {
			int k = evbuffer_remove(in, tmp, sizeof tmp);
			if (k <= 0)
				break;
			deframe(c, tmp, (size_t)k);
			if (!c->tls_bad && BIO_write(c->rb, tmp, k) != k)
				tls_fail(c, "mémoire");
		}
		if (c->tls_bad)
			break;
		ERR_clear_error();
		int r = SSL_do_handshake(c->ssl);
		tls_flush(c);
		if (r == 1)
			break;
		int e = SSL_get_error(c->ssl, r);
		if (e != SSL_ERROR_WANT_READ && e != SSL_ERROR_WANT_WRITE) {
			if (SSL_get_verify_result(c->ssl) != X509_V_OK)
				cert_error(c, ep->host, ip);
			else {
				const char *why = ERR_reason_error_string(ERR_peek_last_error());
				tls_fail(c, why ? why : "erreur TLS");
			}
			break;
		}
		if (c->failed && evbuffer_get_length(bufferevent_get_input(c->bev)) == 0) {
			char m[160];
			snprintf(m, sizeof m, "%s (os error %d)", strerror(c->sock_err), c->sock_err);
			tls_fail(c, m);
			break;
		}
		if (c->eof && evbuffer_get_length(bufferevent_get_input(c->bev)) == 0) {
			tls_fail(c, "tls handshake eof"); /* tokio-rustls : UnexpectedEof */
			break;
		}
		int64_t d = outer && outer < dl ? outer : dl;
		/* pump sans tls_pull : la négociation lit elle-même */
		SSL *keep = c->ssl;
		c->ssl = nullptr;
		bool ok = pump(c, d);
		c->ssl = keep;
		if (!ok) {
			if (c->cancelled)
				snprintf(err, el, "annulé");
			else if (outer && mono_ms() >= outer) {
				if (timed_out)
					*timed_out = true;
				snprintf(err, el, "délai dépassé");
			} else
				snprintf(err, el, "délai dépassé (négociation TLS)");
			return -1;
		}
	}
	if (c->tls_bad) {
		snprintf(err, el, "TLS : %s", c->tls_err);
		return -1;
	}
	return 0;
}

/* check_field : refus des caractères de contrôle recopiés dans la requête. */
static bool bad_field(const char *v)
{
	for (const unsigned char *p = (const unsigned char *)(v ? v : ""); *p; p++)
		if (*p < 0x20 || *p == 0x7f)
			return true;
	return false;
}

/* str::trim_end (espaces Unicode) : longueur gardée. */
static size_t trim_end_len(const char *s)
{
	size_t n = strlen(s);
	while (n > 0) {
		size_t k = n - 1;
		while (k > 0 && ((unsigned char)s[k] & 0xc0) == 0x80)
			k--;
		const unsigned char *u = (const unsigned char *)s + k;
		uint32_t cp = u[0];
		if (u[0] >= 0xf0)
			cp = (uint32_t)(u[0] & 7) << 18 | (uint32_t)(u[1] & 0x3f) << 12 | (uint32_t)(u[2] & 0x3f) << 6 |
			     (u[3] & 0x3f);
		else if (u[0] >= 0xe0)
			cp = (uint32_t)(u[0] & 0xf) << 12 | (uint32_t)(u[1] & 0x3f) << 6 | (u[2] & 0x3f);
		else if (u[0] >= 0xc0)
			cp = (uint32_t)(u[0] & 0x1f) << 6 | (u[1] & 0x3f);
		if (!mh_uni_space(cp))
			break;
		n = k;
	}
	return n;
}

static bool bad_gga(const char *g)
{
	size_t n = trim_end_len(g);
	for (size_t i = 0; i < n; i++)
		if ((unsigned char)g[i] < 0x20 || g[i] == 0x7f)
			return true;
	return false;
}

/* Contrôle des champs, connexion TCP (10 s), puis TLS : connexion ouverte, ou nullptr et le
 * message. */
static mh_ntrip *open_conn(const mh_ntrip_ep *ep, const char *mp, const char *gga, bool *timed_out, char *err,
			   size_t el)
{
	static const char *const what[] = {"le point de montage", "le nom du caster", "l'agent", "l'identifiant",
					   "le mot de passe"};
	const char *vals[5] = {mp, ep->host, ep->agent, ep->user ? ep->user : "", ep->password ? ep->password : ""};
	for (int i = 0; i < 5; i++)
		if (bad_field(vals[i])) {
			snprintf(err, el, "requête refusée : %s contient un caractère interdit (fin de ligne, contrôle)",
				 what[i]);
			return nullptr;
		}
	if (gga && bad_gga(gga)) {
		snprintf(err, el, "requête refusée : la GGA contient un caractère interdit (fin de ligne, contrôle)");
		return nullptr;
	}
	mh_ntrip *c = calloc(1, sizeof *c);
	if (!c) {
		snprintf(err, el, "mémoire");
		return nullptr;
	}
	c->cancel = ep->cancel;
	mh_buf_init(&c->body.line, 0);
	c->base = event_base_new();
	c->timer = c->base ? evtimer_new(c->base, on_timer, c) : nullptr;
	if (!c->timer) {
		snprintf(err, el, "mémoire");
		goto fail;
	}
	int64_t dl = mono_ms() + 10000, outer = ep->deadline_ms;
	/* TcpStream::connect("host:port") : getaddrinfo du système (résolution bloquante), puis les
	 * adresses essayées dans l'ordre sous le délai commun, dernière erreur gardée (comme
	 * sourcetable.c). Une seule adresse (bufferevent_socket_connect_hostname, employé avant)
	 * échouait sur « localhost » quand ::1 vient avant 127.0.0.1 et que le caster n'écoute qu'en
	 * IPv4. */
	char ps[8];
	snprintf(ps, sizeof ps, "%u", (unsigned)ep->port);
	struct addrinfo hints = {.ai_socktype = SOCK_STREAM}, *res = nullptr;
	int g = getaddrinfo(ep->host, ps, &hints, &res);
	if (g != 0 || !res) {
		if (g)
			snprintf(err, el, "connexion impossible à %s:%u : failed to lookup address information: %s",
				 ep->host, ep->port, gai_strerror(g));
		else
			snprintf(err, el, "connexion impossible à %s:%u : could not resolve to any addresses", ep->host,
				 ep->port);
		goto fail;
	}
	int last = 0;
	for (const struct addrinfo *a = res; a && !c->connected; a = a->ai_next) {
		c->failed = false;
		c->sock_err = 0;
		c->bev = bufferevent_socket_new(c->base, -1, BEV_OPT_CLOSE_ON_FREE);
		if (!c->bev) {
			freeaddrinfo(res);
			snprintf(err, el, "mémoire");
			goto fail;
		}
		bufferevent_setcb(c->bev, on_read, nullptr, on_event, c);
		if (bufferevent_socket_connect(c->bev, a->ai_addr, (int)a->ai_addrlen) != 0 && !c->failed) {
			c->failed = true;
			c->sock_err = errno;
		}
		while (!c->connected && !c->failed)
			if (!pump(c, outer && outer < dl ? outer : dl)) {
				freeaddrinfo(res);
				if (!c->cancelled && outer && mono_ms() >= outer && timed_out)
					*timed_out = true;
				snprintf(err, el, c->cancelled ? "annulé" : "délai dépassé (connexion)");
				goto fail;
			}
		if (!c->connected) {
			last = c->sock_err;
			bufferevent_free(c->bev); /* ferme aussi la prise de cette tentative */
			c->bev = nullptr;
		}
	}
	freeaddrinfo(res);
	if (!c->connected) {
		snprintf(err, el, "connexion impossible à %s:%u : %s (os error %d)", ep->host, ep->port, strerror(last),
			 last);
		goto fail;
	}
	if (ep->tls && tls_start(c, ep, outer, timed_out, err, el) != 0)
		goto fail;
	return c;
fail:
	mh_ntrip_close(c);
	return nullptr;
}

/* « Authorization: Basic … » (base64 STANDARD avec bourrage) de user:password. */
static void put_basic(const mh_ntrip_ep *ep, mh_buf *req)
{
	mh_buf up;
	mh_buf_init(&up, 0);
	mh_buf_putf(&up, "%s:%s", ep->user ? ep->user : "", ep->password ? ep->password : "");
	mh_buf_puts(req, "Authorization: Basic ");
	if (!mh_buf_failed(&up)) {
		size_t el64 = mh_b64_encoded_len(up.len);
		char *e = malloc(el64 + 4);
		if (e) {
			size_t k = mh_b64_encode(MH_B64_STD, (const unsigned char *)(up.data ? up.data : ""), up.len, e);
			while (k % 4)
				e[k++] = '=';
			mh_buf_put(req, e, k);
			mh_wipe(e, k);
			free(e);
		} else
			req->failed = true;
	} else
		req->failed = true;
	mh_buf_puts(req, "\r\n");
	if (up.data)
		mh_wipe(up.data, up.len);
	mh_buf_free(&up);
}

/* Écrit des octets (chiffrés si TLS) : 0, ou -1. */
static int put_out(mh_ntrip *c, const void *d, size_t n)
{
	if (!c->ssl)
		return bufferevent_write(c->bev, d, n);
	if (n && SSL_write(c->ssl, d, (int)n) <= 0)
		return -1;
	tls_flush(c);
	return 0;
}

static struct evbuffer *input_of(mh_ntrip *c)
{
	return c->ssl ? c->plain : bufferevent_get_input(c->bev);
}

/* Fin de flux vue du lecteur : en TLS, fin propre (close_notify) seulement. */
static bool eof_of(const mh_ntrip *c)
{
	return c->ssl ? c->close_notify : (c->eof || c->failed);
}

/* En TLS, erreur à rendre quand le clair est épuisé : enregistrement refusé, fin sans
 * close_notify (rustls : UnexpectedEof), erreur du système. 0 sinon. */
static int tls_read_error(mh_ntrip *c, char *err, size_t el)
{
	if (!c->ssl || evbuffer_get_length(c->plain) > 0 || c->close_notify)
		return 0;
	if (c->tls_bad) {
		snprintf(err, el, "%s", c->tls_err);
		return -1;
	}
	if (c->failed && c->sock_err) {
		snprintf(err, el, "%s (os error %d)", strerror(c->sock_err), c->sock_err);
		return -1;
	}
	if (c->eof) {
		snprintf(err, el,
			 "peer closed connection without sending TLS close_notify: "
			 "https://docs.rs/rustls/latest/rustls/manual/_03_howto/index.html#unexpected-eof");
		return -1;
	}
	return 0;
}

/* Écrit la requête puis lit l'en-tête (15 s). 0, ou -1 et le message. */
static int request_head(mh_ntrip *c, mh_buf *req, mh_ntrip_head *h, int64_t outer, bool *timed_out, char *err,
			size_t el)
{
	if (mh_buf_failed(req) || put_out(c, req->data, req->len) != 0 || bufferevent_enable(c->bev, EV_READ) != 0) {
		snprintf(err, el, "mémoire");
		return -1;
	}
	*h = (mh_ntrip_head){0};
	int64_t hd = mono_ms() + 15000;
	for (;;) {
		if (tls_read_error(c, err, el) != 0)
			return -1;
		struct evbuffer *in = input_of(c);
		int r = mh_ntrip_head_step(in, eof_of(c), h, err, el);
		if (r < 0) {
			if (!c->ssl && c->failed && evbuffer_get_length(in) == 0 && c->sock_err)
				snprintf(err, el, "%s (os error %d)", strerror(c->sock_err), c->sock_err);
			return -1;
		}
		if (r == 1)
			return 0;
		if (!pump(c, outer && outer < hd ? outer : hd)) {
			if (!c->cancelled && outer && mono_ms() >= outer && timed_out)
				*timed_out = true;
			snprintf(err, el, c->cancelled ? "annulé" : "délai dépassé (en-têtes)");
			return -1;
		}
	}
}

/* write_all : attendre que tout soit remis au noyau. 0, ou -1 et l'erreur du système. */
static int drain(mh_ntrip *c, char *err, size_t el)
{
	struct evbuffer *o = bufferevent_get_output(c->bev);
	int64_t fin = mono_ms() + 10000;
	while (evbuffer_get_length(o) > 0 && !c->failed) {
		if (mono_ms() >= fin) {
			snprintf(err, el, "délai dépassé (envoi)");
			return -1;
		}
		if (!pump(c, fin) && c->cancelled) {
			snprintf(err, el, "annulé");
			return -1;
		}
	}
	if (c->failed) {
		int e = c->sock_err ? c->sock_err : EPIPE;
		snprintf(err, el, "%s (os error %d)", strerror(e), e);
		return -1;
	}
	return 0;
}

int mh_ntrip_send_gga(mh_ntrip *c, const char *gga, char *err, size_t el)
{
	if (bad_gga(gga)) {
		snprintf(err, el, "requête refusée : la GGA contient un caractère interdit (fin de ligne, contrôle)");
		return -1;
	}
	size_t n = trim_end_len(gga);
	if (put_out(c, gga, n) != 0 || put_out(c, "\r\n", 2) != 0) {
		snprintf(err, el, "mémoire");
		return -1;
	}
	return drain(c, err, el);
}

mh_ntrip *mh_ntrip_connect_gga(const mh_ntrip_ep *ep, const char *mp, const char *gga, bool *timed_out, char *err,
			       size_t el)
{
	if (timed_out)
		*timed_out = false;
	mh_ntrip *c = open_conn(ep, mp, gga, timed_out, err, el);
	if (!c)
		return nullptr;
	/* set_nodelay du Rust : sans effet sur ce qui est lu (requête écrite d'un bloc) ; pas d'appel
	 * de socket hors de libevent (regles-c.md § 0 bis). */
	mh_buf req;
	mh_buf_init(&req, 0);
	mh_buf_putf(&req, "GET /%s HTTP/1.1\r\nHost: %s\r\nUser-Agent: %s\r\n", mp, ep->host, ep->agent);
	mh_buf_puts(&req, "Ntrip-Version: Ntrip/2.0\r\nConnection: close\r\n");
	if (ep->password)
		put_basic(ep, &req);
	if (gga) {
		mh_buf_puts(&req, "Ntrip-GGA: ");
		mh_buf_put(&req, gga, trim_end_len(gga));
		mh_buf_puts(&req, "\r\n");
	}
	mh_buf_puts(&req, "\r\n");
	mh_ntrip_head h;
	int rc = request_head(c, &req, &h, ep->deadline_ms, timed_out, err, el);
	if (req.data)
		mh_wipe(req.data, req.len);
	mh_buf_free(&req);
	if (rc != 0 || mh_ntrip_head_check(&h, mp, err, el) != 0) {
		mh_ntrip_close(c);
		return nullptr;
	}
	c->body.chunked = h.chunked;
	c->body.icy = h.icy_pending ? 2 : 0;
	/* Le caster d'origine relit le GGA sur la connexion : renvoyé aussi en v2. */
	if (gga && mh_ntrip_send_gga(c, gga, err, el) != 0) {
		mh_ntrip_close(c);
		return nullptr;
	}
	return c;
}

mh_ntrip *mh_ntrip_connect(const mh_ntrip_ep *ep, const char *mp, char *err, size_t el)
{
	return mh_ntrip_connect_gga(ep, mp, nullptr, nullptr, err, el);
}

mh_ntrip *mh_ntrip_source_connect(const mh_ntrip_ep *ep, const char *mp, char *err, size_t el)
{
	mh_ntrip *c = open_conn(ep, mp, nullptr, nullptr, err, el);
	if (!c)
		return nullptr;
	if (!ep->password) {
		/* ep.basic_auth().ok_or(Unauthorized), après la connexion */
		snprintf(err, el, "authentification refusée (401)");
		mh_ntrip_close(c);
		return nullptr;
	}
	mh_buf req;
	mh_buf_init(&req, 0);
	mh_buf_putf(&req, "POST /%s HTTP/1.1\r\nHost: %s\r\nNtrip-Version: Ntrip/2.0\r\nUser-Agent: %s\r\n", mp,
		    ep->host, ep->agent);
	put_basic(ep, &req);
	mh_buf_puts(&req, "Connection: close\r\nTransfer-Encoding: chunked\r\n\r\n");
	mh_ntrip_head h;
	int rc = request_head(c, &req, &h, 0, nullptr, err, el);
	if (req.data)
		mh_wipe(req.data, req.len);
	mh_buf_free(&req);
	if (rc == 0 && h.status != 200) {
		mh_ntrip_head st = {.status = h.status}; /* status_error seul (pas de sourcetable) */
		rc = mh_ntrip_head_check(&st, mp, err, el) != 0 ? -1 : 0;
	}
	if (rc != 0) {
		mh_ntrip_close(c);
		return nullptr;
	}
	/* Le Rust ne relit jamais la réponse d'une source : fin de flux et octets reçus ignorés ; une
	 * connexion coupée se voit à l'écriture suivante. */
	if (bufferevent_disable(c->bev, EV_READ) != 0) {
		snprintf(err, el, "mémoire");
		mh_ntrip_close(c);
		return nullptr;
	}
	c->eof = false;
	return c;
}

int mh_ntrip_source_send(mh_ntrip *c, const uint8_t *data, size_t n, char *err, size_t el)
{
	if (n == 0)
		return 0; /* un bloc vide terminerait le corps */
	char hd[24];
	int hl = snprintf(hd, sizeof hd, "%zx\r\n", n);
	if (c->failed) {
		snprintf(err, el, "%s (os error %d)", strerror(c->sock_err ? c->sock_err : EPIPE),
			 c->sock_err ? c->sock_err : EPIPE);
		return -1;
	}
	if (put_out(c, hd, (size_t)hl) != 0 || put_out(c, data, n) != 0 || put_out(c, "\r\n", 2) != 0) {
		snprintf(err, el, "mémoire");
		return -1;
	}
	/* write_all : attendre que tout soit remis au noyau (pas de délai, comme le Rust) */
	return drain(c, err, el);
}

int mh_ntrip_read(mh_ntrip *c, uint8_t *buf, size_t cap, int64_t deadline_ms, size_t *n, char *err, size_t el)
{
	for (;;) {
		struct evbuffer *in = input_of(c);
		bool eof = eof_of(c);
		int r = mh_ntrip_body_step(&c->body, in, eof, buf, cap, n, err, el);
		if (r == 1 || r == -1)
			return r;
		if (r == 0) {
			if (!c->ssl && c->failed && c->sock_err && !c->eof) {
				snprintf(err, el, "%s (os error %d)", strerror(c->sock_err), c->sock_err);
				return -1;
			}
			return 0;
		}
		if (tls_read_error(c, err, el) != 0)
			return -1;
		if (!pump(c, deadline_ms))
			return 2;
	}
}
