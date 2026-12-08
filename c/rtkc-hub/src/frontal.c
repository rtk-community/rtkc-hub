/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Surveillance du frontal public (crates/hub/src/frontal.rs) : voir frontal.h.
 *
 * Lecture du certificat : socket bloquante émulée (non bloquante et poll par tranches de 200 ms,
 * pour s'arrêter avec le hub), délais du Rust (connexion 10 s, chaque lecture et chaque écriture
 * 10 s), OpenSSL sur des BIO mémoire réglé comme le fournisseur ring de rustls (TLS 1.2 et 1.3,
 * mêmes suites, mêmes groupes, mêmes algorithmes de signature), aucune vérification du
 * certificat. Les octets reçus passent d'abord par le deframer de rustls, pour ses refus et ses
 * messages. Toutes les valeurs de retour de la libc et d'OpenSSL sont vérifiées.
 */
#include "frontal.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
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
#include <openssl/ssl.h>
#include <openssl/x509.h>

#include "http.h"
#include "log.h"
#include "text.h"

#include "frontal_oids.h"

#define IO_TIMEOUT_MS 10000

void mh_frontal_cert_free(mh_frontal_cert *c)
{
	if (!c)
		return;
	free(c->issuer);
	free(c->subject);
	c->issuer = c->subject = nullptr;
}

/* ------------------------------------------------------------------ targets */

/* std::env::var : absente ou pas en UTF-8 → None. */
static const char *env_utf8(const char *k)
{
	const char *v = getenv(k);
	return v && mh_utf8_valid(v, strlen(v)) ? v : nullptr;
}

static char *trimmed(const char *s)
{
	size_t st, len;
	mh_trim_unicode(s, strlen(s), &st, &len);
	char *r = malloc(len + 1);
	if (!r)
		return nullptr;
	memcpy(r, s + st, len);
	r[len] = 0;
	return r;
}

bool mh_frontal_targets(char **addr, char *names[2], size_t *n)
{
	*addr = nullptr;
	*n = 0;
	names[0] = names[1] = nullptr;
	const char *a = env_utf8("HUB_FRONTAL_CHECK");
	if (!a)
		return false;
	char *ta = trimmed(a);
	if (!ta)
		return false;
	if (!*ta) {
		free(ta);
		return false;
	}
	static const char *const keys[2] = {"PUBLIC_API_NAME", "PUBLIC_NTRIP_NAME"};
	for (int i = 0; i < 2; i++) {
		const char *v = env_utf8(keys[i]);
		if (!v)
			continue;
		char *t = trimmed(v);
		if (!t) {
			for (size_t k = 0; k < *n; k++)
				free(names[k]);
			*n = 0;
			free(ta);
			return false;
		}
		if (!*t) {
			free(t);
			continue;
		}
		names[(*n)++] = t;
	}
	if (*n == 0) {
		free(ta);
		return false;
	}
	*addr = ta;
	return true;
}

/* ------------------------------------------------------------------ verdict */

const char *mh_frontal_verdict(const mh_frontal_cert *c, int64_t now, bool late, mh_buf *msg)
{
	/* (not_after - now).div_euclid(86 400), à repli comme le Rust compilé en release */
	int64_t diff = (int64_t)((uint64_t)c->not_after_unix - (uint64_t)now);
	int64_t days = diff / 86400;
	if (diff % 86400 < 0)
		days--;
	if (c->not_after_unix <= now) {
		mh_buf_puts(msg, "certificat public expiré : les rovers en TLS sont refusés ; vérifier le service "
				 "certbot (nom DNS, port 80)");
		return "critical";
	}
	if (c->self_signed && late) {
		mh_buf_puts(msg, "certificat provisoire autosigné encore servi : Let's Encrypt n'a rien délivré (nom "
				 "DNS vers ce serveur ? port 80 joignable ? journal du service certbot)");
		return "warning";
	}
	if (days < MH_FRONTAL_CRIT_DAYS) {
		mh_buf_putf(msg,
			    "certificat public : échéance dans %lld jour(s), renouvellement en échec (journal du "
			    "service certbot)",
			    (long long)days);
		return "critical";
	}
	if (days < MH_FRONTAL_WARN_DAYS) {
		mh_buf_putf(msg,
			    "certificat public : échéance dans %lld jours, renouvellement pas encore fait (Let's "
			    "Encrypt renouvelle à 30 jours)",
			    (long long)days);
		return "warning";
	}
	return nullptr;
}

/* ------------------------------------------------------------------ X509Name (x509-parser) */

typedef struct {
	const unsigned char *p;
	size_t n;
} slice;

/* En-tête DER : numéro d'étiquette (classe ignorée, comme Tag d'asn1-rs), contenu. */
static bool der_next(slice *s, uint32_t *tag, bool *constructed, slice *content)
{
	if (s->n < 2)
		return false;
	size_t i = 0;
	unsigned char t = s->p[i++];
	*constructed = (t & 0x20) != 0;
	uint32_t num = t & 0x1f;
	if (num == 0x1f) {
		num = 0;
		for (int k = 0;; k++) {
			if (i >= s->n || k >= 4)
				return false;
			unsigned char b = s->p[i++];
			num = (num << 7) | (b & 0x7f);
			if (!(b & 0x80))
				break;
		}
	}
	if (i >= s->n)
		return false;
	unsigned char l = s->p[i++];
	size_t len;
	if (l < 0x80)
		len = l;
	else {
		int nb = l & 0x7f;
		if (nb == 0 || nb > 4)
			return false;
		len = 0;
		for (int k = 0; k < nb; k++) {
			if (i >= s->n)
				return false;
			len = (len << 8) | s->p[i++];
		}
	}
	if (len > s->n - i)
		return false;
	*tag = num;
	content->p = s->p + i;
	content->n = len;
	s->p += i + len;
	s->n -= i + len;
	return true;
}

/* Display d'un Oid d'asn1-rs (sans « bigint ») : premier octet /40 et %40, puis les
 * sous-identifiants ; un arc de plus de 64 bits : octets en hexadécimal séparés d'espaces. */
static void oid_text(slice o, mh_buf *out)
{
	size_t maxb = 0, cur = 0;
	for (size_t i = 1; i < o.n; i++) {
		if ((o.p[i] >> 7) == 0) {
			maxb = maxb > cur + 7 ? maxb : cur + 7;
			cur = 0;
		} else
			cur += 7;
	}
	if (maxb > 64) {
		for (size_t i = 0; i < o.n; i++)
			mh_buf_putf(out, "%02x%s", o.p[i], i + 1 != o.n ? " " : "");
		return;
	}
	if (o.n == 0)
		return;
	mh_buf_putf(out, "%u", (unsigned)(o.p[0] / 40));
	if (o.p[0] == 0 && o.n == 1)
		return;
	mh_buf_putf(out, ".%u", (unsigned)(o.p[0] % 40));
	size_t i = 1;
	while (i < o.n) {
		uint64_t v = 0;
		for (; i < o.n;) {
			unsigned char b = o.p[i++];
			v = (v << 7) + (b & 0x7f);
			if (!(b >> 7))
				break;
		}
		mh_buf_putf(out, ".%llu", (unsigned long long)v);
	}
}

static const char *oid_abbrev(slice o)
{
	static const struct {
		const char *der;
		size_t n;
		const char *ab;
	} ab[] = {{"\x55\x04\x03", 3, "CN"},
		  {"\x55\x04\x06", 3, "C"},
		  {"\x55\x04\x07", 3, "L"},
		  {"\x55\x04\x08", 3, "ST"},
		  {"\x55\x04\x0a", 3, "O"},
		  {"\x55\x04\x0b", 3, "OU"},
		  {"\x09\x92\x26\x89\x93\xf2\x2c\x64\x01\x19", 10, "DC"},
		  {"\x2a\x86\x48\x86\xf7\x0d\x01\x09\x01", 9, "Email"}};
	for (size_t i = 0; i < sizeof ab / sizeof ab[0]; i++)
		if (ab[i].n == o.n && !memcmp(ab[i].der, o.p, o.n))
			return ab[i].ab;
	for (size_t i = 0; i < sizeof FRONTAL_OIDS / sizeof FRONTAL_OIDS[0]; i++)
		if (FRONTAL_OIDS[i].n == o.n && !memcmp(FRONTAL_OIDS[i].der, o.p, o.n))
			return FRONTAL_OIDS[i].sn;
	return nullptr;
}

static void put_cp(mh_buf *b, uint32_t c)
{
	char t[4];
	size_t k;
	if (c < 0x80) {
		t[0] = (char)c;
		k = 1;
	} else if (c < 0x800) {
		t[0] = (char)(0xc0 | (c >> 6));
		t[1] = (char)(0x80 | (c & 0x3f));
		k = 2;
	} else if (c < 0x10000) {
		t[0] = (char)(0xe0 | (c >> 12));
		t[1] = (char)(0x80 | ((c >> 6) & 0x3f));
		t[2] = (char)(0x80 | (c & 0x3f));
		k = 3;
	} else {
		t[0] = (char)(0xf0 | (c >> 18));
		t[1] = (char)(0x80 | ((c >> 12) & 0x3f));
		t[2] = (char)(0x80 | ((c >> 6) & 0x3f));
		t[3] = (char)(0x80 | (c & 0x3f));
		k = 4;
	}
	mh_buf_put(b, t, k);
}

/* attribute_value_to_string : faux si la valeur est refusée (le nom entier l'est alors). */
static bool attr_value(uint32_t tag, slice v, mh_buf *out)
{
	switch (tag) {
	case 18: /* NumericString */
	case 26: /* VisibleString */
	case 19: /* PrintableString */
	case 27: /* GeneralString */
	case 7:	 /* ObjectDescriptor */
	case 25: /* GraphicString */
	case 20: /* T61String */
	case 21: /* VideotexString */
	case 12: /* Utf8String */
	case 22: /* Ia5String */
		if (!mh_utf8_valid((const char *)v.p, v.n))
			return false;
		mh_buf_put(out, v.p, v.n);
		return true;
	case 30: { /* BmpString : UTF-16 gros-boutiste, octet final seul pris tel quel */
		for (size_t i = 0; i < v.n;) {
			uint32_t u = i + 1 < v.n ? (uint32_t)v.p[i] << 8 | v.p[i + 1] : v.p[i];
			i += i + 1 < v.n ? 2 : 1;
			if (u >= 0xd800 && u <= 0xdbff) {
				if (i >= v.n)
					return false;
				uint32_t w = i + 1 < v.n ? (uint32_t)v.p[i] << 8 | v.p[i + 1] : v.p[i];
				if (w < 0xdc00 || w > 0xdfff)
					return false;
				i += i + 1 < v.n ? 2 : 1;
				put_cp(out, 0x10000 + ((u - 0xd800) << 10) + (w - 0xdc00));
			} else if (u >= 0xdc00 && u <= 0xdfff)
				return false;
			else
				put_cp(out, u);
		}
		return true;
	}
	default: /* HEXUPPER du contenu */
		for (size_t i = 0; i < v.n; i++)
			mh_buf_putf(out, "%02X", v.p[i]);
		return true;
	}
}

int mh_frontal_name_string(const unsigned char *der, size_t n, mh_buf *out)
{
	slice s = {der, n}, seq;
	uint32_t tag;
	bool cons;
	if (!der_next(&s, &tag, &cons, &seq) || tag != 16 || !cons)
		return -1;
	mh_buf res, rdn, val;
	mh_buf_init(&res, 0);
	mh_buf_init(&rdn, 0);
	mh_buf_init(&val, 0);
	bool invalid = false;
	int rc = 0;
	while (seq.n && !invalid) {
		slice set;
		if (!der_next(&seq, &tag, &cons, &set) || tag != 17 || !cons) {
			rc = -1;
			break;
		}
		mh_buf_reset(&rdn);
		while (set.n) {
			slice atv, oid, v;
			uint32_t vt;
			bool vc;
			if (!der_next(&set, &tag, &cons, &atv) || tag != 16 || !cons ||
			    !der_next(&atv, &tag, &cons, &oid) || tag != 6 || !der_next(&atv, &vt, &vc, &v) || atv.n) {
				rc = -1;
				break;
			}
			mh_buf_reset(&val);
			if (!attr_value(vt, v, &val)) {
				invalid = true;
				break;
			}
			if (rdn.len)
				mh_buf_puts(&rdn, " + ");
			const char *ab = oid_abbrev(oid);
			if (ab)
				mh_buf_puts(&rdn, ab);
			else {
				mh_buf_puts(&rdn, "OID(");
				oid_text(oid, &rdn);
				mh_buf_puts(&rdn, ")");
			}
			mh_buf_putc(&rdn, '=');
			if (val.len)
				mh_buf_put(&rdn, val.data, val.len);
		}
		if (rc)
			break;
		if (invalid)
			break;
		if (res.len)
			mh_buf_puts(&res, ", ");
		if (rdn.len)
			mh_buf_put(&res, rdn.data, rdn.len);
	}
	if (rc == 0) {
		if (invalid)
			mh_buf_puts(out, "<X509Error: Invalid X.509 name>");
		else if (res.len)
			mh_buf_put(out, res.data, res.len);
		if (mh_buf_failed(&res) || mh_buf_failed(&rdn) || mh_buf_failed(&val))
			rc = -1;
	}
	mh_buf_free(&res);
	mh_buf_free(&rdn);
	mh_buf_free(&val);
	return rc;
}

/* ------------------------------------------------------------------ deframer de rustls */

/* ContentType de rustls : seuls ces quatre types sont connus (Heartbeat n'en est pas). */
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
	snprintf(out, n, "AlertDescription(0x%02x)", d); /* Debug d'une valeur inconnue */
}

static void dfail(mh_frontal_deframer *d, const char *m)
{
	if (!d->bad) {
		d->bad = true;
		snprintf(d->err, sizeof d->err, "%s", m);
	}
}

static void emit(mh_buf *out, const void *p, size_t n)
{
	if (out && n)
		mh_buf_put(out, p, n);
}

/* read_opaque_message_header de rustls : le type est jugé dès le premier octet, la version dès le
 * troisième, la longueur au cinquième ; puis l'alerte en clair et le premier enregistrement.
 * Vers OpenSSL (`out`) : les enregistrements tels quels, sauf la version de l'en-tête ramenée à
 * 0x0303 (rustls ne la juge pas au-delà) et les alertes en clair de niveau « warning », que
 * rustls ignore avant TLS 1.3 (close_notify compris : seule la fin du flux compte ensuite). */
void mh_frontal_deframe(mh_frontal_deframer *d, const uint8_t *p, size_t n, mh_buf *out)
{
	size_t i = 0;
	while (i < n && !d->bad) {
		if (d->left) {
			size_t k = n - i < d->left ? n - i : d->left;
			if (d->alert_rec) {
				for (size_t j = 0; j < k; j++)
					if (d->nalert < 2)
						d->alert[d->nalert++] = p[i + j];
			} else
				emit(out, p + i, k);
			d->left -= k;
			i += k;
			if (d->alert_rec && d->left == 0) {
				d->alert_rec = false;
				size_t alen = d->alen;
				d->nalert = 0;
				/* AlertMessagePayload::read : niveau, description, puis rien */
				if (alen == 1) {
					dfail(d, "received corrupt message of type MissingData(\"AlertDescription\")");
					return;
				}
				if (alen > 2) {
					dfail(d, "received corrupt message of type TrailingData(\"AlertMessagePayload\")");
					return;
				}
				if (d->alert[0] != 1) { /* fatale, ou niveau inconnu : AlertReceived */
					char nm[48], m[96];
					alert_name(d->alert[1], nm, sizeof nm);
					snprintf(m, sizeof m, "received fatal alert: %s", nm);
					dfail(d, m);
				}
			}
			continue;
		}
		d->hdr[d->have++] = p[i++];
		if (d->have == 1 && !content_type_name(d->hdr[0])) {
			dfail(d, "received corrupt message of type InvalidContentType");
			return;
		}
		if (d->have == 3) {
			unsigned ver = (unsigned)d->hdr[1] << 8 | d->hdr[2];
			bool known = ver == 0x0002 || ver == 0x0300 || ver == 0x0301 || ver == 0x0302 || ver == 0x0303 ||
				     ver == 0x0304 || ver == 0xfeff || ver == 0xfefd || ver == 0xfefc;
			if (!known && (ver & 0xff00) != 0x0300) {
				dfail(d, "received corrupt message of type UnknownProtocolVersion");
				return;
			}
		}
		if (d->have < 5)
			continue;
		d->have = 0;
		unsigned typ = d->hdr[0];
		size_t len = (size_t)d->hdr[3] << 8 | d->hdr[4];
		if (typ != 0x17 && len == 0) {
			dfail(d, "received corrupt message of type InvalidEmptyPayload");
			return;
		}
		if (len >= 16384 + 2048) {
			dfail(d, "received corrupt message of type MessageTooLarge");
			return;
		}
		if (!d->any && (typ == 0x17 || typ == 0x14)) {
			dfail(d, typ == 0x17 ? "received unexpected message: got ApplicationData when expecting Handshake"
					     : "received unexpected message: got ChangeCipherSpec when expecting Handshake");
			return;
		}
		d->any = true;
		d->left = len;
		d->alert_rec = typ == 0x15;
		d->alen = len;
		d->nalert = 0;
		if (!d->alert_rec) {
			uint8_t h[5] = {d->hdr[0], 0x03, 0x03, d->hdr[3], d->hdr[4]};
			emit(out, h, 5);
		}
	}
}

/* ------------------------------------------------------------------ adresse (ToSocketAddrs) */

/* Erreur d'io::Error de l'OS : « texte (os error N) ». */
static void os_error(mh_buf *err, int e)
{
	mh_buf_putf(err, "%s (os error %d)", strerror(e), e);
}

/* Ipv4Addr de Rust : quatre nombres décimaux sans zéro de tête (chacun au plus trois chiffres). */
static bool parse_v4(const char *s, size_t n, unsigned char out[4])
{
	size_t i = 0;
	for (int part = 0; part < 4; part++) {
		if (part) {
			if (i >= n || s[i] != '.')
				return false;
			i++;
		}
		if (i >= n || s[i] < '0' || s[i] > '9')
			return false;
		if (s[i] == '0' && i + 1 < n && s[i + 1] >= '0' && s[i + 1] <= '9')
			return false;
		unsigned v = 0;
		int k = 0;
		while (i < n && s[i] >= '0' && s[i] <= '9') {
			if (++k > 3)
				return false;
			v = v * 10 + (unsigned)(s[i++] - '0');
		}
		if (v > 255)
			return false;
		out[part] = (unsigned char)v;
	}
	return i == n;
}

/* Nombre décimal de read_number (zéros de tête admis) borné à `max`. */
static bool parse_dec(const char *s, size_t n, uint64_t max, uint64_t *out)
{
	if (n == 0)
		return false;
	uint64_t v = 0;
	for (size_t i = 0; i < n; i++) {
		if (s[i] < '0' || s[i] > '9')
			return false;
		v = v * 10 + (uint64_t)(s[i] - '0');
		if (v > max)
			return false;
	}
	*out = v;
	return true;
}

/* SocketAddr::from_str : « a.b.c.d:port » ou « [v6]:port » (« %portée » numérique admis). */
static bool parse_socket_addr(const char *s, struct sockaddr_storage *ss, socklen_t *sl)
{
	size_t n = strlen(s);
	memset(ss, 0, sizeof *ss);
	if (n && s[0] == '[') {
		const char *close = memchr(s, ']', n);
		if (!close || close + 1 >= s + n || close[1] != ':')
			return false;
		size_t inner = (size_t)(close - s - 1);
		char host[64];
		if (inner == 0 || inner >= sizeof host)
			return false;
		memcpy(host, s + 1, inner);
		host[inner] = 0;
		uint64_t scope = 0;
		char *pct = strchr(host, '%');
		if (pct) {
			*pct = 0;
			if (!parse_dec(pct + 1, strlen(pct + 1), UINT32_MAX, &scope))
				return false;
		}
		/* Rust exige un groupe hexadécimal de 1 à 4 chiffres, comme inet_pton */
		struct sockaddr_in6 *a6 = (struct sockaddr_in6 *)ss;
		if (!strchr(host, ':') || inet_pton(AF_INET6, host, &a6->sin6_addr) != 1)
			return false;
		uint64_t port;
		const char *ps = close + 2;
		if (!parse_dec(ps, strlen(ps), 65535, &port))
			return false;
		a6->sin6_family = AF_INET6;
		a6->sin6_port = htons((uint16_t)port);
		a6->sin6_scope_id = (uint32_t)scope;
		*sl = sizeof *a6;
		return true;
	}
	const char *colon = memchr(s, ':', n);
	if (!colon)
		return false;
	unsigned char b[4];
	if (!parse_v4(s, (size_t)(colon - s), b))
		return false;
	uint64_t port;
	if (!parse_dec(colon + 1, n - (size_t)(colon - s) - 1, 65535, &port))
		return false;
	struct sockaddr_in *a4 = (struct sockaddr_in *)ss;
	a4->sin_family = AF_INET;
	memcpy(&a4->sin_addr, b, 4);
	a4->sin_port = htons((uint16_t)port);
	*sl = sizeof *a4;
	return true;
}

/* u16::from_str : « + » de tête admis, chiffres décimaux seulement. */
static bool parse_u16(const char *s, size_t n, uint16_t *out)
{
	if (n && s[0] == '+') {
		s++;
		n--;
	}
	uint64_t v;
	if (!parse_dec(s, n, 65535, &v))
		return false;
	*out = (uint16_t)v;
	return true;
}

/* `addr.to_socket_addrs()?.next()` : 0 et la première adresse, ou -1 et le message. `resolve` faux :
 * pas de résolution (essais du fuzzing : « résolution » posé comme message). */
static int resolve_addr(const char *addr, bool resolve, struct sockaddr_storage *ss, socklen_t *sl, mh_buf *err)
{
	if (parse_socket_addr(addr, ss, sl))
		return 0;
	const char *colon = strrchr(addr, ':');
	if (!colon) {
		mh_buf_puts(err, "invalid socket address");
		return -1;
	}
	uint16_t port;
	if (!parse_u16(colon + 1, strlen(colon + 1), &port)) {
		mh_buf_puts(err, "invalid port value");
		return -1;
	}
	size_t hl = (size_t)(colon - addr);
	char *host = malloc(hl + 1);
	if (!host) {
		mh_buf_puts(err, "memory allocation failed");
		return -1;
	}
	memcpy(host, addr, hl);
	host[hl] = 0;
	if (!resolve) {
		free(host);
		mh_buf_puts(err, "résolution");
		return -1;
	}
	struct addrinfo hints, *res = nullptr;
	memset(&hints, 0, sizeof hints);
	hints.ai_socktype = SOCK_STREAM;
	int g = getaddrinfo(host, nullptr, &hints, &res);
	free(host);
	if (g != 0) {
		if (g == EAI_SYSTEM)
			os_error(err, errno);
		else
			mh_buf_putf(err, "failed to lookup address information: %s", gai_strerror(g));
		return -1;
	}
	int rc = -1;
	for (struct addrinfo *a = res; a; a = a->ai_next) {
		if ((a->ai_family == AF_INET && a->ai_addrlen >= sizeof(struct sockaddr_in)) ||
		    (a->ai_family == AF_INET6 && a->ai_addrlen >= sizeof(struct sockaddr_in6))) {
			memset(ss, 0, sizeof *ss);
			memcpy(ss, a->ai_addr, a->ai_family == AF_INET ? sizeof(struct sockaddr_in) : sizeof(struct sockaddr_in6));
			if (a->ai_family == AF_INET) {
				((struct sockaddr_in *)ss)->sin_port = htons(port);
				*sl = sizeof(struct sockaddr_in);
			} else {
				((struct sockaddr_in6 *)ss)->sin6_port = htons(port);
				*sl = sizeof(struct sockaddr_in6);
			}
			rc = 0;
			break;
		}
	}
	freeaddrinfo(res);
	if (rc != 0)
		mh_buf_putf(err, "adresse introuvable : %s", addr);
	return rc;
}

int mh_frontal_parse_addr(const char *addr, char *out, size_t on, mh_buf *err)
{
	struct sockaddr_storage ss;
	socklen_t sl;
	if (resolve_addr(addr, false, &ss, &sl, err) != 0)
		return -1;
	char h[INET6_ADDRSTRLEN];
	const void *ap = ss.ss_family == AF_INET ? (const void *)&((struct sockaddr_in *)&ss)->sin_addr
						 : (const void *)&((struct sockaddr_in6 *)&ss)->sin6_addr;
	if (!inet_ntop(ss.ss_family, ap, h, sizeof h))
		return -1;
	unsigned port = ntohs(ss.ss_family == AF_INET ? ((struct sockaddr_in *)&ss)->sin_port
						      : ((struct sockaddr_in6 *)&ss)->sin6_port);
	int w = snprintf(out, on, ss.ss_family == AF_INET ? "%s:%u" : "[%s]:%u", h, port);
	return w < 0 || (size_t)w >= on ? -1 : 0;
}

/* ------------------------------------------------------------------ ServerName de rustls */

/* DnsName de rustls-pki-types. */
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

static bool ip_name_ok(const char *s)
{
	unsigned char b[16];
	if (parse_v4(s, strlen(s), b))
		return true;
	return strchr(s, ':') && inet_pton(AF_INET6, s, b) == 1;
}

/* ------------------------------------------------------------------ échange TLS */

static int64_t mono_ms(void)
{
	struct timespec t;
	if (clock_gettime(CLOCK_MONOTONIC, &t) != 0)
		return 0;
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static bool stopped(const atomic_bool *stop)
{
	return stop && atomic_load(stop);
}

/* Attend `ev` sur fd au plus `ms` (par tranches de 200 ms) : 1 prêt (revents), 0 délai, -2 arrêt,
 * -1 erreur (errno). */
static int wait_fd(int fd, short ev, int64_t ms, const atomic_bool *stop, short *revents)
{
	int64_t end = mono_ms() + ms;
	for (;;) {
		if (stopped(stop))
			return -2;
		int64_t left = end - mono_ms();
		if (left <= 0)
			return 0;
		struct pollfd p = {fd, ev, 0};
		int r = poll(&p, 1, (int)(left > 200 ? 200 : left));
		if (r < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (r > 0) {
			*revents = p.revents;
			return 1;
		}
	}
}

/* TcpStream::connect_timeout(10 s). */
static int tcp_connect(const struct sockaddr_storage *ss, socklen_t sl, const atomic_bool *stop, int *out,
		       mh_buf *err)
{
	int fd = socket(ss->ss_family, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (fd < 0) {
		os_error(err, errno);
		return -1;
	}
	if (connect(fd, (const struct sockaddr *)ss, sl) == 0) {
		*out = fd;
		return 0;
	}
	if (errno != EINPROGRESS) {
		os_error(err, errno);
		close(fd);
		return -1;
	}
	short re = 0;
	int w = wait_fd(fd, POLLOUT, IO_TIMEOUT_MS, stop, &re);
	if (w == -2) {
		close(fd);
		return -2;
	}
	if (w == 0) {
		mh_buf_puts(err, "connection timed out");
		close(fd);
		return -1;
	}
	if (w < 0) {
		os_error(err, errno);
		close(fd);
		return -1;
	}
	if (re & (POLLHUP | POLLERR)) {
		int e = 0;
		socklen_t el = sizeof e;
		if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &e, &el) != 0)
			os_error(err, errno);
		else if (e)
			os_error(err, e);
		else
			mh_buf_puts(err, "no error set after POLLHUP");
		close(fd);
		return -1;
	}
	*out = fd;
	return 0;
}

typedef struct {
	int fd;
	SSL_CTX *ctx;
	SSL *ssl;
	BIO *rb, *wb; /* chiffré reçu, chiffré à envoyer (possédés par ssl) */
	mh_frontal_deframer df;
	const atomic_bool *stop;
} tls_conn;

/* close : une erreur n'a pas de suite possible (le descripteur est rendu quoi qu'il arrive). */
static void tls_conn_free(tls_conn *c)
{
	if (c->ssl)
		SSL_free(c->ssl);
	else {
		BIO_free(c->rb);
		BIO_free(c->wb);
	}
	SSL_CTX_free(c->ctx);
	if (c->fd >= 0)
		close(c->fd);
}

/* write_tls jusqu'à tout écrire (écriture bloquante, délai de 10 s par écriture). */
static int flush_out(tls_conn *c, mh_buf *err)
{
	char tmp[16384];
	for (;;) {
		int k = BIO_read(c->wb, tmp, sizeof tmp);
		if (k <= 0)
			return 0;
		size_t off = 0;
		while (off < (size_t)k) {
			ssize_t w = send(c->fd, tmp + off, (size_t)k - off, MSG_NOSIGNAL);
			if (w > 0) {
				off += (size_t)w;
				continue;
			}
			if (w < 0 && errno == EINTR)
				continue;
			if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
				short re = 0;
				int r = wait_fd(c->fd, POLLOUT, IO_TIMEOUT_MS, c->stop, &re);
				if (r == -2)
					return -2;
				if (r == 0) {
					os_error(err, EAGAIN);
					return -1;
				}
				if (r < 0) {
					os_error(err, errno);
					return -1;
				}
				continue;
			}
			os_error(err, w < 0 ? errno : EPIPE);
			return -1;
		}
	}
}

/* read_tls : 1 octets reçus (deframer puis OpenSSL), 0 fin de flux, -1 erreur, -2 arrêt. */
static int read_in(tls_conn *c, mh_buf *err)
{
	short re = 0;
	int r = wait_fd(c->fd, POLLIN, IO_TIMEOUT_MS, c->stop, &re);
	if (r == -2)
		return -2;
	if (r == 0) {
		os_error(err, EAGAIN); /* SO_RCVTIMEO : « Resource temporarily unavailable » */
		return -1;
	}
	if (r < 0) {
		os_error(err, errno);
		return -1;
	}
	unsigned char tmp[16384];
	for (;;) {
		ssize_t k = recv(c->fd, tmp, sizeof tmp, 0);
		if (k < 0 && errno == EINTR)
			continue;
		if (k < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
			return read_in(c, err);
		if (k < 0) {
			os_error(err, errno);
			return -1;
		}
		if (k == 0)
			return 0;
		mh_buf f;
		mh_buf_init(&f, 0);
		mh_frontal_deframe(&c->df, tmp, (size_t)k, &f);
		if (c->df.bad) {
			mh_buf_free(&f);
			mh_buf_puts(err, c->df.err);
			return -1;
		}
		if (mh_buf_failed(&f) || (f.len && BIO_write(c->rb, f.data, (int)f.len) != (int)f.len)) {
			mh_buf_free(&f);
			mh_buf_puts(err, "memory allocation failed");
			return -1;
		}
		mh_buf_free(&f);
		return 1;
	}
}

/* Réglages du fournisseur ring de rustls 0.23 (versions, suites, groupes, signatures). */
static bool tls_setup(tls_conn *c, const char *name, bool dns)
{
	c->ctx = SSL_CTX_new(TLS_client_method());
	if (!c->ctx)
		return false;
	if (SSL_CTX_set_min_proto_version(c->ctx, TLS1_2_VERSION) != 1 ||
	    SSL_CTX_set_max_proto_version(c->ctx, TLS1_3_VERSION) != 1 ||
	    SSL_CTX_set_ciphersuites(c->ctx, "TLS_AES_256_GCM_SHA384:TLS_AES_128_GCM_SHA256:TLS_CHACHA20_POLY1305_SHA256") != 1 ||
	    SSL_CTX_set_cipher_list(c->ctx, "ECDHE-ECDSA-AES256-GCM-SHA384:ECDHE-ECDSA-AES128-GCM-SHA256:"
					    "ECDHE-ECDSA-CHACHA20-POLY1305:ECDHE-RSA-AES256-GCM-SHA384:"
					    "ECDHE-RSA-AES128-GCM-SHA256:ECDHE-RSA-CHACHA20-POLY1305") != 1 ||
	    SSL_CTX_set1_groups_list(c->ctx, "X25519:P-256:P-384") != 1 ||
	    SSL_CTX_set1_sigalgs_list(c->ctx, "ECDSA+SHA384:ECDSA+SHA256:ed25519:rsa_pss_rsae_sha512:"
					      "rsa_pss_rsae_sha384:rsa_pss_rsae_sha256:RSA+SHA512:RSA+SHA384:RSA+SHA256") != 1)
		return false;
	SSL_CTX_set_verify(c->ctx, SSL_VERIFY_NONE, nullptr);
	c->rb = BIO_new(BIO_s_mem());
	c->wb = BIO_new(BIO_s_mem());
	if (!c->rb || !c->wb)
		return false;
	c->ssl = SSL_new(c->ctx);
	if (!c->ssl)
		return false;
	SSL_set_bio(c->ssl, c->rb, c->wb);
	if (dns) {
		/* SNI pour un nom seulement, point final retiré (trim_hostname_trailing_dot_for_sni) */
		char sni[256];
		size_t n = strlen(name);
		if (n >= sizeof sni)
			return false;
		memcpy(sni, name, n + 1);
		if (n > 1 && sni[n - 1] == '.')
			sni[n - 1] = 0;
		if (SSL_set_tlsext_host_name(c->ssl, sni) != 1)
			return false;
	}
	SSL_set_connect_state(c->ssl);
	return true;
}

/* not_after en secondes Unix (ASN1_TIME_to_tm puis jours civils), faux si illisible. */
static bool asn1_secs(const ASN1_TIME *t, int64_t *out)
{
	struct tm tm;
	if (!t || ASN1_TIME_to_tm(t, &tm) != 1)
		return false;
	int64_t y = (int64_t)tm.tm_year + 1900, mo = tm.tm_mon + 1, d = tm.tm_mday;
	y -= mo <= 2;
	int64_t era = (y >= 0 ? y : y - 399) / 400, yoe = y - era * 400;
	int64_t doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	int64_t days = era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
	*out = days * 86400 + tm.tm_hour * 3600 + tm.tm_min * 60 + tm.tm_sec;
	return true;
}

static int name_of(const X509_NAME *nm, char **out, size_t *len)
{
	if (!nm)
		return -1;
	unsigned char *der = nullptr;
	int n = i2d_X509_NAME(nm, &der);
	if (n <= 0 || !der) {
		OPENSSL_free(der);
		ERR_clear_error();
		return -1;
	}
	mh_buf b;
	mh_buf_init(&b, 0);
	int rc = mh_frontal_name_string(der, (size_t)n, &b);
	OPENSSL_free(der);
	if (rc != 0 || mh_buf_failed(&b)) {
		mh_buf_free(&b);
		return -1;
	}
	size_t l = 0;
	char *s = b.data ? mh_buf_steal(&b, &l) : strdup("");
	mh_buf_free(&b);
	if (!s)
		return -1;
	*out = s;
	*len = l;
	return 0;
}

int mh_frontal_peer_cert(const char *addr, const char *name, const atomic_bool *stop, mh_frontal_cert *out,
			 mh_buf *err)
{
	memset(out, 0, sizeof *out);
	struct sockaddr_storage ss;
	socklen_t sl = 0;
	if (resolve_addr(addr, true, &ss, &sl, err) != 0)
		return -1;
	tls_conn c = {.fd = -1, .stop = stop};
	int rc = tcp_connect(&ss, sl, stop, &c.fd, err);
	if (rc != 0)
		return rc;
	bool dns = dns_name_ok(name);
	if (!dns && !ip_name_ok(name)) {
		mh_buf_puts(err, "invalid dns name");
		tls_conn_free(&c);
		return -1;
	}
	if (!tls_setup(&c, name, dns)) {
		ERR_clear_error();
		mh_buf_puts(err, "memory allocation failed");
		tls_conn_free(&c);
		return -1;
	}
	/* while conn.is_handshaking() { conn.complete_io(&mut sock)?; } */
	for (;;) {
		ERR_clear_error();
		int r = SSL_do_handshake(c.ssl);
		int w = flush_out(&c, err);
		if (w != 0) {
			tls_conn_free(&c);
			return w;
		}
		if (r == 1)
			break;
		int e = SSL_get_error(c.ssl, r);
		if (e != SSL_ERROR_WANT_READ && e != SSL_ERROR_WANT_WRITE) {
			unsigned long code = ERR_peek_last_error();
			int reason = code ? ERR_GET_REASON(code) : 0;
			if (code && ERR_GET_LIB(code) == ERR_LIB_SSL && reason >= SSL_AD_REASON_OFFSET &&
			    reason < SSL_AD_REASON_OFFSET + 256) {
				/* alerte reçue chiffrée (TLS 1.3) : AlertReceived de rustls */
				char nm[48];
				alert_name((unsigned)(reason - SSL_AD_REASON_OFFSET), nm, sizeof nm);
				mh_buf_putf(err, "received fatal alert: %s", nm);
			} else {
				const char *why = code ? ERR_reason_error_string(code) : nullptr;
				mh_buf_puts(err, why ? why : "erreur TLS");
			}
			ERR_clear_error();
			tls_conn_free(&c);
			return -1;
		}
		int k = read_in(&c, err);
		if (k == 0) {
			mh_buf_puts(err, "unexpected end of file");
			tls_conn_free(&c);
			return -1;
		}
		if (k < 0) {
			tls_conn_free(&c);
			return k;
		}
	}
	X509 *x = SSL_get1_peer_certificate(c.ssl);
	if (!x) {
		mh_buf_puts(err, "aucun certificat servi");
		tls_conn_free(&c);
		return -1;
	}
	unsigned char *der = nullptr;
	int dn = i2d_X509(x, &der);
	X509_free(x);
	/* send_close_notify, puis complete_io sans erreur remontée */
	ERR_clear_error();
	if (SSL_shutdown(c.ssl) < 0)
		ERR_clear_error();
	mh_buf ign;
	mh_buf_init(&ign, 4096);
	(void)flush_out(&c, &ign);
	mh_buf_free(&ign);
	tls_conn_free(&c);
	if (dn <= 0) {
		mh_buf_puts(err, "certificat illisible : Parsing Error: certificat refusé");
		return -1;
	}
	rc = mh_frontal_cert_from_der(der, (size_t)dn, out);
	OPENSSL_free(der);
	if (rc != 0) {
		mh_buf_puts(err, "certificat illisible : Parsing Error: certificat refusé");
		return -1;
	}
	return 0;
}

int mh_frontal_cert_from_der(const unsigned char *der, size_t n, mh_frontal_cert *out)
{
	memset(out, 0, sizeof *out);
	if (n > INT32_MAX)
		return -1;
	const unsigned char *p = der;
	X509 *x = d2i_X509(nullptr, &p, (long)n);
	if (!x) {
		ERR_clear_error();
		return -1;
	}
	int64_t na = 0;
	int rc = 0;
	if (!asn1_secs(X509_get0_notAfter(x), &na) ||
	    name_of(X509_get_issuer_name(x), &out->issuer, &out->issuer_len) != 0 ||
	    name_of(X509_get_subject_name(x), &out->subject, &out->subject_len) != 0) {
		mh_frontal_cert_free(out);
		rc = -1;
	} else {
		out->not_after_unix = na;
		out->self_signed = out->issuer_len == out->subject_len &&
				   !memcmp(out->issuer, out->subject, out->issuer_len);
	}
	X509_free(x);
	ERR_clear_error();
	return rc;
}

