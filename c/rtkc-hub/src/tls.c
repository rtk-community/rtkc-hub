/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* AC du hub et certificat serveur de l'API des stations (tls.rs) : voir tls.h. */
#include "tls.h"

#include <errno.h>
#include <fcntl.h>
#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/ec.h>
#include <openssl/evp.h>
#include <openssl/obj_mac.h>
#include <openssl/pem.h>
#include <openssl/rsa.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "http.h"
#include "json.h"
#include "log.h"
#include "pem.h"
#include "serde.h"

#include "mh_common.h"

static const char CA_BUNDLE[] = "ca-bundle.json";
static const char SERVER_BUNDLE[] = "server-bundle.json";
static const char CA_PUBLIC[] = "ca.pem";
/* Disposition antérieure (commit b184f97) : reprise vérifiée de l'AC, puis retrait. */
static const char *const LEGACY[4] = {"ca.key", "server.pem", "server.key", "server.json"};

/* ================================================================== DER */

typedef struct {
	const unsigned char *p;
	size_t n;
} sl;

static bool sl_eq(sl a, sl b)
{
	return a.n == b.n && (a.n == 0 || memcmp(a.p, b.p, a.n) == 0);
}

/* io::der de ring : étiquette sur un octet, longueur courte, 0x81 (≥ 128) ou 0x82 (≥ 256). */
static bool rd_ring(sl *in, unsigned char *tag, sl *val)
{
	if (in->n < 2 || (in->p[0] & 0x1F) == 0x1F)
		return false;
	*tag = in->p[0];
	size_t len, hl;
	unsigned char l0 = in->p[1];
	if (!(l0 & 0x80)) {
		len = l0;
		hl = 2;
	} else if (l0 == 0x81) {
		if (in->n < 3 || in->p[2] < 0x80)
			return false;
		len = in->p[2];
		hl = 3;
	} else if (l0 == 0x82) {
		if (in->n < 4)
			return false;
		len = (size_t)in->p[2] << 8 | in->p[3];
		if (len < 256)
			return false;
		hl = 4;
	} else {
		return false;
	}
	if (in->n - hl < len)
		return false;
	val->p = in->p + hl;
	val->n = len;
	in->p += hl + len;
	in->n -= hl + len;
	return true;
}

static bool expect_ring(sl *in, unsigned char tag, sl *val)
{
	unsigned char t;
	sl save = *in;
	if (!rd_ring(in, &t, val) || t != tag) {
		*in = save;
		return false;
	}
	return true;
}

/* der::small_nonnegative_integer de ring. */
static bool small_uint_ring(sl *in, unsigned *v)
{
	sl x;
	if (!expect_ring(in, 0x02, &x) || x.n == 0)
		return false;
	if (x.p[0] == 0) {
		if (x.n == 1) {
			*v = 0;
			return true;
		}
		if (!(x.p[1] & 0x80))
			return false;
		x.p++;
		x.n--;
	} else if (x.p[0] & 0x80) {
		return false;
	}
	if (x.n != 1)
		return false;
	*v = x.p[0];
	return true;
}

/* Lecture tolérante (certificats : asn1-rs) : longueurs longues jusqu'à 4 octets. `tlv` : l'élément
 * entier. */
static bool rd_any(sl *in, unsigned char *tag, sl *val, sl *tlv)
{
	if (in->n < 2 || (in->p[0] & 0x1F) == 0x1F)
		return false;
	*tag = in->p[0];
	size_t len = 0, hl = 2;
	unsigned char l0 = in->p[1];
	if (!(l0 & 0x80)) {
		len = l0;
	} else {
		size_t k = l0 & 0x7F;
		if (k == 0 || k > 4 || in->n < 2 + k)
			return false;
		for (size_t i = 0; i < k; i++)
			len = len << 8 | in->p[2 + i];
		hl = 2 + k;
	}
	if (in->n - hl < len)
		return false;
	if (tlv) {
		tlv->p = in->p;
		tlv->n = hl + len;
	}
	val->p = in->p + hl;
	val->n = len;
	in->p += hl + len;
	in->n -= hl + len;
	return true;
}

static bool expect_any(sl *in, unsigned char tag, sl *val, sl *tlv)
{
	unsigned char t;
	sl save = *in;
	if (!rd_any(in, &t, val, tlv) || t != tag) {
		*in = save;
		return false;
	}
	return true;
}

static void der_len(mh_buf *b, size_t n)
{
	unsigned char h[5];
	size_t k = 0;
	if (n < 0x80) {
		h[k++] = (unsigned char)n;
	} else if (n < 0x100) {
		h[k++] = 0x81;
		h[k++] = (unsigned char)n;
	} else if (n < 0x10000) {
		h[k++] = 0x82;
		h[k++] = (unsigned char)(n >> 8);
		h[k++] = (unsigned char)n;
	} else {
		h[k++] = 0x83;
		h[k++] = (unsigned char)(n >> 16);
		h[k++] = (unsigned char)(n >> 8);
		h[k++] = (unsigned char)n;
	}
	mh_buf_put(b, h, k);
}

static void der_tlv(mh_buf *b, unsigned char tag, const void *d, size_t n)
{
	mh_buf_put(b, &tag, 1);
	der_len(b, n);
	mh_buf_put(b, d, n);
}

/* Ajoute `inner` enveloppé de l'étiquette `tag`, puis libère `inner`. */
static void der_wrap(mh_buf *b, unsigned char tag, mh_buf *inner)
{
	if (mh_buf_failed(inner))
		b->failed = true;
	der_tlv(b, tag, inner->data ? inner->data : "", inner->len);
	mh_buf_free(inner);
}

static void der_bits(mh_buf *b, const unsigned char *d, size_t n)
{
	mh_buf in;
	mh_buf_init(&in, 0);
	mh_buf_putc(&in, 0);
	mh_buf_put(&in, d, n);
	der_wrap(b, 0x03, &in);
}

/* ================================================================== algorithmes */

static const unsigned char OID_EC_PUB[] = {0x06, 0x07, 0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x02, 0x01};
static const unsigned char OID_P256[] = {0x06, 0x08, 0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x03, 0x01, 0x07};
static const unsigned char OID_P384[] = {0x06, 0x05, 0x2B, 0x81, 0x04, 0x00, 0x22};
static const unsigned char OID_ED25519[] = {0x06, 0x03, 0x2B, 0x65, 0x70};
static const unsigned char OID_RSA[] = {0x06, 0x09, 0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x01, 0x01};
static const unsigned char DER_NULL[] = {0x05, 0x00};
/* Algorithmes de signature (contenu de l'AlgorithmIdentifier : OID seul ou OID + NULL). */
static const unsigned char SIG_ECDSA_SHA256[] = {0x06, 0x08, 0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x04, 0x03, 0x02};
static const unsigned char SIG_ECDSA_SHA384[] = {0x06, 0x08, 0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x04, 0x03, 0x03};
static const unsigned char OIDV_RSA_SHA1[] = {0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x01, 0x05};
static const unsigned char OIDV_SHA1_RSA_OIW[] = {0x2B, 0x0E, 0x03, 0x02, 0x1D};
static const unsigned char OIDV_RSA_SHA256[] = {0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x01, 0x0B};
static const unsigned char OIDV_RSA_SHA384[] = {0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x01, 0x0C};
static const unsigned char OIDV_RSA_SHA512[] = {0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x01, 0x0D};
static const unsigned char OIDV_RSA_PSS[] = {0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x01, 0x0A};
static const unsigned char OIDV_SHA256[] = {0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x01};
static const unsigned char OIDV_SHA384[] = {0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x02};
static const unsigned char OIDV_SHA512[] = {0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x03};
static const unsigned char OIDV_ECDSA_SHA256[] = {0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x04, 0x03, 0x02};
static const unsigned char OIDV_ECDSA_SHA384[] = {0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x04, 0x03, 0x03};
static const unsigned char OIDV_ED25519[] = {0x2B, 0x65, 0x70};
static const unsigned char OIDV_P256[] = {0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x03, 0x01, 0x07};
static const unsigned char OIDV_P384[] = {0x2B, 0x81, 0x04, 0x00, 0x22};
/* Extensions (contenu de l'OID). */
static const unsigned char OIDV_SKI[] = {0x55, 0x1D, 0x0E};
static const unsigned char OIDV_KU[] = {0x55, 0x1D, 0x0F};
static const unsigned char OIDV_SAN[] = {0x55, 0x1D, 0x11};
static const unsigned char OIDV_BC[] = {0x55, 0x1D, 0x13};
static const unsigned char OIDV_AKI[] = {0x55, 0x1D, 0x23};
static const unsigned char OIDV_EKU[] = {0x55, 0x1D, 0x25};
static const unsigned char OIDV_CN[] = {0x55, 0x04, 0x03};
static const unsigned char OIDV_SERVER_AUTH[] = {0x2B, 0x06, 0x01, 0x05, 0x05, 0x07, 0x03, 0x01};

static bool sl_is(sl a, const unsigned char *b, size_t n)
{
	return a.n == n && memcmp(a.p, b, n) == 0;
}
#define SL_IS(a, arr) sl_is((a), (arr), sizeof(arr))

/* ================================================================== clés (ring) */

typedef enum { K_ED25519, K_P256, K_P384, K_RSA } kkind;

typedef struct {
	kkind kind;
	EVP_PKEY *pk;
	unsigned char raw[1100]; /* public_key_raw (RSA : RSAPublicKey DER, jusqu'à 8 192 bits) */
	size_t rawl;
} mkey;

static void mkey_free(mkey *k)
{
	EVP_PKEY_free(k->pk);
	k->pk = nullptr;
}

/* pkcs8::unwrap_key de ring : `alg` (contenu attendu de l'AlgorithmIdentifier), versions permises,
 * clé privée (contenu de l'OCTET STRING) et clé publique de la v2 ([1], ou [1] construit hérité
 * d'Ed25519 si `legacy`). */
static bool unwrap_pkcs8(sl in, const unsigned char *alg, size_t algn, bool v2_ok, bool legacy, sl *priv,
			 bool *has_pub, sl *pub)
{
	sl seq;
	if (!expect_ring(&in, 0x30, &seq) || in.n)
		return false;
	unsigned v;
	if (!small_uint_ring(&seq, &v) || v > 1 || (v == 1 && !v2_ok))
		return false;
	sl a;
	if (!expect_ring(&seq, 0x30, &a) || !sl_is(a, alg, algn))
		return false;
	if (!expect_ring(&seq, 0x04, priv))
		return false;
	sl attrs;
	if (seq.n && seq.p[0] == 0xA0 && !expect_ring(&seq, 0xA0, &attrs))
		return false;
	*has_pub = false;
	if (v == 1) {
		if (!seq.n)
			return false;
		sl bits;
		if (legacy && seq.p[0] == 0xA1) {
			sl inner;
			if (!expect_ring(&seq, 0xA1, &inner) || !expect_ring(&inner, 0x03, &bits) || inner.n)
				return false;
		} else if (!expect_ring(&seq, 0x81, &bits)) {
			return false;
		}
		if (bits.n < 1 || bits.p[0] != 0)
			return false;
		pub->p = bits.p + 1;
		pub->n = bits.n - 1;
		*has_pub = true;
	}
	return seq.n == 0;
}

static int ed25519_from(sl der, mkey *k)
{
	static const unsigned char alg[] = {0x06, 0x03, 0x2B, 0x65, 0x70};
	sl priv, pub;
	bool has;
	if (!unwrap_pkcs8(der, alg, sizeof alg, true, true, &priv, &has, &pub))
		return -1;
	sl seed;
	if (!expect_ring(&priv, 0x04, &seed) || priv.n || seed.n != 32)
		return -1;
	EVP_PKEY *pk = EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, nullptr, seed.p, 32);
	size_t pl = 32;
	if (!pk || EVP_PKEY_get_raw_public_key(pk, k->raw, &pl) != 1 || pl != 32 ||
	    (has && (pub.n != 32 || CRYPTO_memcmp(pub.p, k->raw, 32) != 0))) {
		EVP_PKEY_free(pk);
		return -1;
	}
	k->kind = K_ED25519;
	k->pk = pk;
	k->rawl = 32;
	return 0;
}

/* Clé EC canonique (forme de ring) : PKCS#8 v1, ECPrivateKey sans paramètres, clé publique. */
static void ec_pkcs8(kkind kind, const unsigned char *d, size_t dl, const unsigned char *q, size_t ql, mh_buf *out)
{
	mh_buf ecpk, alg, top;
	mh_buf_init(&ecpk, 0);
	mh_buf_init(&alg, 0);
	mh_buf_init(&top, 0);
	der_tlv(&ecpk, 0x02, "\x01", 1);
	der_tlv(&ecpk, 0x04, d, dl);
	mh_buf b1, bits;
	mh_buf_init(&b1, 0);
	mh_buf_init(&bits, 0);
	der_bits(&bits, q, ql);
	mh_buf_put(&b1, bits.data, bits.len);
	if (mh_buf_failed(&bits))
		b1.failed = true;
	mh_buf_free(&bits);
	der_wrap(&ecpk, 0xA1, &b1);
	mh_buf seq;
	mh_buf_init(&seq, 0);
	der_wrap(&seq, 0x30, &ecpk);
	mh_buf_put(&alg, OID_EC_PUB, sizeof OID_EC_PUB);
	if (kind == K_P256)
		mh_buf_put(&alg, OID_P256, sizeof OID_P256);
	else
		mh_buf_put(&alg, OID_P384, sizeof OID_P384);
	der_tlv(&top, 0x02, "\x00", 1);
	der_wrap(&top, 0x30, &alg);
	der_wrap(&top, 0x04, &seq);
	der_wrap(out, 0x30, &top);
}

static EVP_PKEY *pkey_from_pkcs8(const unsigned char *d, size_t n)
{
	const unsigned char *p = d;
	PKCS8_PRIV_KEY_INFO *inf = d2i_PKCS8_PRIV_KEY_INFO(nullptr, &p, (long)n);
	EVP_PKEY *pk = inf && p == d + n ? EVP_PKCS82PKEY(inf) : nullptr;
	PKCS8_PRIV_KEY_INFO_free(inf);
	return pk;
}

/* ec::suite_b::key_pair_from_pkcs8 : ECPrivateKey v1, scalaire dans [1, n-1] de la taille de la
 * courbe, paramètres [0] facultatifs (courbe attendue), clé publique [1] égale à celle calculée. */
static int ec_from(sl der, kkind kind, mkey *k)
{
	unsigned char alg[sizeof OID_EC_PUB + sizeof OID_P256];
	const unsigned char *curve = kind == K_P256 ? OID_P256 : OID_P384;
	size_t cl = kind == K_P256 ? sizeof OID_P256 : sizeof OID_P384, el = kind == K_P256 ? 32 : 48;
	memcpy(alg, OID_EC_PUB, sizeof OID_EC_PUB);
	memcpy(alg + sizeof OID_EC_PUB, curve, cl);
	sl priv, pub;
	bool has;
	if (!unwrap_pkcs8(der, alg, sizeof OID_EC_PUB + cl, false, false, &priv, &has, &pub))
		return -1;
	sl ecpk;
	if (!expect_ring(&priv, 0x30, &ecpk) || priv.n)
		return -1;
	unsigned v;
	if (!small_uint_ring(&ecpk, &v) || v != 1)
		return -1;
	sl d;
	if (!expect_ring(&ecpk, 0x04, &d))
		return -1;
	if (ecpk.n && ecpk.p[0] == 0xA0) {
		sl params;
		if (!expect_ring(&ecpk, 0xA0, &params) || !sl_is(params, curve, cl))
			return -1;
	}
	sl b1, q;
	if (!expect_ring(&ecpk, 0xA1, &b1) || !expect_ring(&b1, 0x03, &q) || b1.n || q.n < 1 || q.p[0] != 0 || ecpk.n)
		return -1;
	q.p++;
	q.n--;
	if (d.n != el)
		return -1;
	EC_GROUP *g = EC_GROUP_new_by_curve_name(kind == K_P256 ? NID_X9_62_prime256v1 : NID_secp384r1);
	BIGNUM *s = BN_bin2bn(d.p, (int)d.n, nullptr);
	EC_POINT *pt = g ? EC_POINT_new(g) : nullptr;
	int rc = -1;
	if (!g || !s || !pt || BN_is_zero(s) || BN_cmp(s, EC_GROUP_get0_order(g)) >= 0 ||
	    EC_POINT_mul(g, pt, s, nullptr, nullptr, nullptr) != 1)
		goto out;
	size_t ql = EC_POINT_point2oct(g, pt, POINT_CONVERSION_UNCOMPRESSED, k->raw, sizeof k->raw, nullptr);
	if (ql == 0 || ql != q.n || CRYPTO_memcmp(q.p, k->raw, ql) != 0)
		goto out;
	mh_buf c;
	mh_buf_init(&c, 0);
	ec_pkcs8(kind, d.p, d.n, k->raw, ql, &c);
	k->pk = mh_buf_failed(&c) ? nullptr : pkey_from_pkcs8((const unsigned char *)c.data, c.len);
	mh_wipe(c.data, c.len);
	mh_buf_free(&c);
	if (!k->pk)
		goto out;
	k->kind = kind;
	k->rawl = ql;
	rc = 0;
out:
	EC_POINT_free(pt);
	BN_clear_free(s);
	EC_GROUP_free(g);
	return rc;
}

/* INTEGER DER positif et minimal, sans le zéro de tête. */
static void der_uint(mh_buf *b, const unsigned char *v, size_t n)
{
	while (n > 1 && v[0] == 0) {
		v++;
		n--;
	}
	mh_buf in;
	mh_buf_init(&in, 0);
	if (n == 0 || v[0] & 0x80)
		mh_buf_putc(&in, 0);
	mh_buf_put(&in, v, n);
	der_wrap(b, 0x02, &in);
}

/* RSAPublicKey (SEQUENCE { n, e }) d'une clé RSA d'OpenSSL. */
static int rsa_raw(EVP_PKEY *pk, unsigned char *out, size_t cap, size_t *outl, int *bits)
{
	BIGNUM *n = nullptr, *e = nullptr;
	int rc = -1;
	if (EVP_PKEY_get_bn_param(pk, OSSL_PKEY_PARAM_RSA_N, &n) != 1 ||
	    EVP_PKEY_get_bn_param(pk, OSSL_PKEY_PARAM_RSA_E, &e) != 1)
		goto out;
	unsigned char nb[1100], eb[16];
	int nl = BN_num_bytes(n), elen = BN_num_bytes(e);
	if (nl <= 0 || nl > (int)sizeof nb || elen <= 0 || elen > (int)sizeof eb)
		goto out;
	if (BN_bn2bin(n, nb) != nl || BN_bn2bin(e, eb) != elen)
		goto out;
	mh_buf in, seq;
	mh_buf_init(&in, 0);
	mh_buf_init(&seq, 0);
	der_uint(&in, nb, (size_t)nl);
	der_uint(&in, eb, (size_t)elen);
	der_wrap(&seq, 0x30, &in);
	if (!mh_buf_failed(&seq) && seq.len <= cap) {
		memcpy(out, seq.data, seq.len);
		*outl = seq.len;
		*bits = BN_num_bits(n);
		rc = 0;
	}
	mh_buf_free(&seq);
out:
	BN_free(n);
	BN_free(e);
	return rc;
}

/* der::nonnegative_integer de ring : valeur sans le zéro de tête nécessaire. */
static bool uint_ring(sl *in, sl *v)
{
	if (!expect_ring(in, 0x02, v) || v->n == 0 || (v->p[0] & 0x80))
		return false;
	if (v->p[0] == 0 && v->n > 1) {
		if (!(v->p[1] & 0x80))
			return false;
		v->p++;
		v->n--;
	}
	return true;
}

/* OwnedModulusValue::from_be_bytes de ring : pas de zéro de tête (ni zéro), impair. */
static BIGNUM *odd_ring(sl v)
{
	if (v.n == 0 || v.p[0] == 0 || !(v.p[v.n - 1] & 1))
		return nullptr;
	return BN_bin2bn(v.p, (int)v.n, nullptr);
}

/* RsaKeyPair::from_pkcs8 de ring (rsa/keypair.rs, from_components_) : RSAPrivateKey v0 à deux
 * facteurs ; module impair de 2 048 à 4 096 bits ; exposant impair dans [65 537, 2^33 - 1] ;
 * p et q impairs de la moitié de la taille du module, multiples de 512 bits, n | p·q ; d impair,
 * plus long que la moitié du module et inférieur à n ; qInv < p inverse de q modulo p ; dP < p et
 * dQ < q impairs. La clé OpenSSL ne sert qu'à signer. */
static int rsa_from(sl der, mkey *k)
{
	unsigned char alg[sizeof OID_RSA + sizeof DER_NULL];
	memcpy(alg, OID_RSA, sizeof OID_RSA);
	memcpy(alg + sizeof OID_RSA, DER_NULL, sizeof DER_NULL);
	sl priv, pub;
	bool has;
	if (!unwrap_pkcs8(der, alg, sizeof alg, false, false, &priv, &has, &pub))
		return -1;
	sl seq;
	if (!expect_ring(&priv, 0x30, &seq) || priv.n)
		return -1;
	unsigned v;
	sl c[8];
	if (!small_uint_ring(&seq, &v) || v != 0)
		return -1;
	for (int i = 0; i < 8; i++)
		if (!uint_ring(&seq, &c[i]))
			return -1;
	if (seq.n)
		return -1;
	sl n_ = c[0], e_ = c[1];
	if (e_.n > 5 || e_.p[0] == 0)
		return -1;
	uint64_t ev = 0;
	for (size_t i = 0; i < e_.n; i++)
		ev = ev << 8 | e_.p[i];
	if (!(ev & 1) || ev < 65537 || ev > ((uint64_t)1 << 33) - 1)
		return -1;
	BIGNUM *n = odd_ring(n_), *p = odd_ring(c[3]), *q = odd_ring(c[4]), *d = odd_ring(c[2]);
	BIGNUM *dp = BN_bin2bn(c[5].p, (int)c[5].n, nullptr), *dq = BN_bin2bn(c[6].p, (int)c[6].n, nullptr);
	BIGNUM *qi = BN_bin2bn(c[7].p, (int)c[7].n, nullptr), *t = BN_new();
	BN_CTX *bx = BN_CTX_new();
	EVP_PKEY *pk = nullptr;
	int rc = -1;
	if (!n || !p || !q || !d || !dp || !dq || !qi || !t || !bx)
		goto out;
	int nb = BN_num_bits(n), half = (nb + 1) / 2;
	if ((int)n_.n * 8 < 2048 || nb > 4096)
		goto out;
	if (BN_num_bits(p) != half || BN_num_bits(q) != half || half % 512 != 0)
		goto out;
	if (BN_cmp(p, n) >= 0 || BN_cmp(q, n) >= 0 || BN_mod_mul(t, p, q, n, bx) != 1 || !BN_is_zero(t))
		goto out;
	if (BN_num_bits(d) <= half || BN_cmp(d, n) >= 0)
		goto out;
	if (BN_cmp(qi, p) >= 0 || BN_mod_mul(t, qi, q, p, bx) != 1 || !BN_is_one(t))
		goto out;
	if (BN_cmp(dp, p) >= 0 || !BN_is_odd(dp) || BN_cmp(dq, q) >= 0 || !BN_is_odd(dq))
		goto out;
	pk = pkey_from_pkcs8(der.p, der.n);
	int bits = 0;
	if (!pk || EVP_PKEY_get_base_id(pk) != EVP_PKEY_RSA || rsa_raw(pk, k->raw, sizeof k->raw, &k->rawl, &bits) != 0)
		goto out;
	k->kind = K_RSA;
	k->pk = pk;
	pk = nullptr;
	rc = 0;
out:
	EVP_PKEY_free(pk);
	BN_CTX_free(bx);
	BN_free(n);
	BN_clear_free(p);
	BN_clear_free(q);
	BN_clear_free(d);
	BN_clear_free(dp);
	BN_clear_free(dq);
	BN_clear_free(qi);
	BN_free(t);
	return rc;
}

/* KeyPair::try_from(&[u8]) (rustls-pki-types puis ring, dans l'ordre de rcgen). */
static int key_from_der(const unsigned char *d, size_t n, mkey *k)
{
	memset(k, 0, sizeof *k);
	if (n < 2 || d[0] != 0x30)
		return -1;
	size_t skip = d[1] < 0x80 ? 2 : 2 + (size_t)(d[1] - 0x80);
	if (skip > n)
		return -1;
	const unsigned char *kb = d + skip;
	size_t kn = n - skip;
	/* PKCS#8 : version (INTEGER d'un octet) suivie d'un SEQUENCE ; PKCS#1 et SEC1 : refusés */
	if (!(kn >= 4 && kb[0] == 0x02 && kb[1] == 0x01 && kb[3] == 0x30))
		return -1;
	sl der = {d, n};
	if (ed25519_from(der, k) == 0 || ec_from(der, K_P256, k) == 0 || ec_from(der, K_P384, k) == 0 ||
	    rsa_from(der, k) == 0)
		return 0;
	return -1;
}

static int key_from_pem(const char *s, size_t n, mkey *k, mh_buf *err)
{
	mh_pem p;
	mh_buf pe;
	mh_buf_init(&pe, 0);
	if (mh_pem_parse(s, n, &p, &pe) != 0) {
		mh_buf_puts(err, "PEM error: ");
		mh_buf_put(err, pe.data ? pe.data : "", pe.len);
		mh_buf_free(&pe);
		return -1;
	}
	mh_buf_free(&pe);
	int rc = key_from_der(p.der, p.len, k);
	mh_wipe(p.der, p.len);
	mh_pem_free(&p);
	if (rc != 0)
		mh_buf_puts(err, "Could not parse key pair");
	return rc;
}

int mh_tls_key_check(const char *pem, size_t n, mh_buf *raw, mh_buf *err)
{
	mkey k;
	if (key_from_pem(pem, n, &k, err) != 0)
		return -1;
	mh_buf_put(raw, k.raw, k.rawl);
	mkey_free(&k);
	return 0;
}

/* SubjectPublicKeyInfo d'une clé, comme rcgen l'écrit (serialize_public_key_der). */
static void key_spki(const mkey *k, mh_buf *out)
{
	mh_buf alg, in;
	mh_buf_init(&alg, 0);
	mh_buf_init(&in, 0);
	switch (k->kind) {
	case K_ED25519:
		mh_buf_put(&alg, OID_ED25519, sizeof OID_ED25519);
		break;
	case K_P256:
	case K_P384:
		mh_buf_put(&alg, OID_EC_PUB, sizeof OID_EC_PUB);
		if (k->kind == K_P256)
			mh_buf_put(&alg, OID_P256, sizeof OID_P256);
		else
			mh_buf_put(&alg, OID_P384, sizeof OID_P384);
		break;
	case K_RSA:
		mh_buf_put(&alg, OID_RSA, sizeof OID_RSA);
		mh_buf_put(&alg, DER_NULL, sizeof DER_NULL);
		break;
	}
	der_wrap(&in, 0x30, &alg);
	der_bits(&in, k->raw, k->rawl);
	der_wrap(out, 0x30, &in);
}

/* AlgorithmIdentifier de la signature d'une clé (SignatureAlgorithm::write_alg_ident de rcgen). */
static void key_sigalg(const mkey *k, mh_buf *out)
{
	mh_buf in;
	mh_buf_init(&in, 0);
	switch (k->kind) {
	case K_ED25519:
		mh_buf_put(&in, OID_ED25519, sizeof OID_ED25519);
		break;
	case K_P256:
		mh_buf_put(&in, SIG_ECDSA_SHA256, sizeof SIG_ECDSA_SHA256);
		break;
	case K_P384:
		mh_buf_put(&in, SIG_ECDSA_SHA384, sizeof SIG_ECDSA_SHA384);
		break;
	case K_RSA:
		der_tlv(&in, 0x06, OIDV_RSA_SHA256, sizeof OIDV_RSA_SHA256);
		mh_buf_put(&in, DER_NULL, sizeof DER_NULL);
		break;
	}
	der_wrap(out, 0x30, &in);
}

static int key_sign(const mkey *k, const void *tbs, size_t n, mh_buf *sig)
{
	const EVP_MD *md = k->kind == K_P384 ? EVP_sha384() : k->kind == K_ED25519 ? nullptr : EVP_sha256();
	EVP_MD_CTX *cx = EVP_MD_CTX_new();
	EVP_PKEY_CTX *pc = nullptr;
	size_t sl_ = 0;
	int rc = -1;
	if (!cx || EVP_DigestSignInit(cx, &pc, md, nullptr, k->pk) != 1)
		goto out;
	if (k->kind == K_RSA && EVP_PKEY_CTX_set_rsa_padding(pc, RSA_PKCS1_PADDING) != 1)
		goto out;
	if (EVP_DigestSign(cx, nullptr, &sl_, tbs, n) != 1 || mh_buf_reserve(sig, sl_) != 0)
		goto out;
	if (EVP_DigestSign(cx, (unsigned char *)sig->data + sig->len, &sl_, tbs, n) != 1)
		goto out;
	sig->len += sl_;
	sig->data[sig->len] = 0;
	rc = 0;
out:
	EVP_MD_CTX_free(cx);
	return rc;
}

/* KeyPair::generate (ECDSA P-256) et serialize_pem (PKCS#8 de ring, « PRIVATE KEY »). */
static int key_generate(mkey *k, mh_buf *pem)
{
	EVP_PKEY *g = EVP_PKEY_Q_keygen(nullptr, nullptr, "EC", "P-256");
	BIGNUM *d = nullptr;
	unsigned char db[32], q[65];
	size_t ql = 0;
	int rc = -1;
	if (!g || EVP_PKEY_get_bn_param(g, OSSL_PKEY_PARAM_PRIV_KEY, &d) != 1 || BN_bn2binpad(d, db, 32) != 32 ||
	    EVP_PKEY_get_octet_string_param(g, OSSL_PKEY_PARAM_PUB_KEY, q, sizeof q, &ql) != 1 || ql != 65 ||
	    q[0] != 0x04)
		goto out;
	mh_buf der;
	mh_buf_init(&der, 0);
	ec_pkcs8(K_P256, db, 32, q, 65, &der);
	if (!mh_buf_failed(&der) && key_from_der((const unsigned char *)der.data, der.len, k) == 0) {
		mh_pem_encode("PRIVATE KEY", (const unsigned char *)der.data, der.len, pem);
		rc = mh_buf_failed(pem) ? -1 : 0;
		if (rc != 0)
			mkey_free(k);
	}
	mh_wipe(der.data, der.len);
	mh_buf_free(&der);
out:
	mh_wipe(db, sizeof db);
	BN_clear_free(d);
	EVP_PKEY_free(g);
	return rc;
}

/* ================================================================== certificats (x509-parser) */

typedef struct {
	sl tbs;     /* TBSCertificate entier (tel quel) */
	sl sigalg;  /* contenu de l'AlgorithmIdentifier de la signature */
	sl sig;     /* signature (BIT STRING sans l'octet des bits inutilisés) */
	sl issuer;  /* Name entier */
	sl subject; /* Name entier */
	sl spki_alg;
	sl spki_bits; /* clé publique (BIT STRING sans l'octet des bits inutilisés) */
	sl exts;      /* contenu de la SEQUENCE des extensions (vide si absente) */
	int64_t not_after;
} xcert;

/* Jours depuis le 1/1/1970 (calendrier grégorien proleptique). */
static int64_t days_from_civil(int64_t y, unsigned m, unsigned d)
{
	y -= m <= 2;
	int64_t era = (y >= 0 ? y : y - 399) / 400;
	int64_t yoe = y - era * 400;
	int64_t doy = (153 * (int64_t)(m > 2 ? m - 3 : m + 9) + 2) / 5 + (int64_t)d - 1;
	int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return era * 146097 + doe - 719468;
}

static bool digits(const unsigned char *p, size_t n, unsigned *v)
{
	*v = 0;
	for (size_t i = 0; i < n; i++) {
		if (p[i] < '0' || p[i] > '9')
			return false;
		*v = *v * 10 + (unsigned)(p[i] - '0');
	}
	return true;
}

/* UTCTime (AAMMJJhhmmssZ, années 1950 à 2049) ou GeneralizedTime (AAAAMMJJhhmmssZ). */
static bool asn1_time(unsigned char tag, sl v, int64_t *out)
{
	unsigned y, mo, d, h, mi, s;
	size_t o;
	if (tag == 0x17 && v.n == 13 && digits(v.p, 2, &y)) {
		y += y < 50 ? 2000 : 1900;
		o = 2;
	} else if (tag == 0x18 && v.n == 15 && digits(v.p, 4, &y)) {
		o = 4;
	} else {
		return false;
	}
	if (v.p[v.n - 1] != 'Z' || !digits(v.p + o, 2, &mo) || !digits(v.p + o + 2, 2, &d) || !digits(v.p + o + 4, 2, &h) ||
	    !digits(v.p + o + 6, 2, &mi) || !digits(v.p + o + 8, 2, &s) || mo < 1 || mo > 12 || d < 1 || d > 31 ||
	    h > 23 || mi > 59 || s > 60)
		return false;
	*out = days_from_civil(y, mo, d) * 86400 + (int64_t)h * 3600 + (int64_t)mi * 60 + (int64_t)s;
	return true;
}

/* x509_parser::parse_x509_certificate (approché : structure lue ici, contenu validé par OpenSSL ;
 * octets en trop après le certificat ignorés, comme le reste rendu par x509-parser). */
static bool x509_parse(const unsigned char *d, size_t n, xcert *c)
{
	memset(c, 0, sizeof *c);
	const unsigned char *p = d;
	X509 *x = d2i_X509(nullptr, &p, (long)n);
	if (!x)
		return false;
	X509_free(x);
	sl in = {d, n}, top, tbs, alg, bits;
	if (!expect_any(&in, 0x30, &top, nullptr) || !expect_any(&top, 0x30, &tbs, &c->tbs) ||
	    !expect_any(&top, 0x30, &alg, nullptr) || !expect_any(&top, 0x03, &bits, nullptr) || bits.n < 1)
		return false;
	c->sigalg = alg;
	c->sig = (sl){bits.p + 1, bits.n - 1};
	sl v, t;
	if (tbs.n && tbs.p[0] == 0xA0 && !expect_any(&tbs, 0xA0, &v, nullptr))
		return false;
	sl serial, salg, validity, spki;
	if (!expect_any(&tbs, 0x02, &serial, nullptr) || !expect_any(&tbs, 0x30, &salg, nullptr) ||
	    !expect_any(&tbs, 0x30, &v, &c->issuer) || !expect_any(&tbs, 0x30, &validity, nullptr) ||
	    !expect_any(&tbs, 0x30, &v, &c->subject) || !expect_any(&tbs, 0x30, &spki, nullptr))
		return false;
	unsigned char tg;
	sl nb, na;
	if (!rd_any(&validity, &tg, &nb, nullptr) || !rd_any(&validity, &tg, &na, nullptr) ||
	    !asn1_time(tg, na, &c->not_after))
		return false;
	sl sbits;
	if (!expect_any(&spki, 0x30, &c->spki_alg, nullptr) || !expect_any(&spki, 0x03, &sbits, nullptr) || sbits.n < 1)
		return false;
	c->spki_bits = (sl){sbits.p + 1, sbits.n - 1};
	while (tbs.n) {
		if (!rd_any(&tbs, &tg, &v, &t))
			return false;
		if (tg == 0xA3) {
			sl e;
			if (!expect_any(&v, 0x30, &e, nullptr))
				return false;
			c->exts = e;
		}
	}
	return true;
}

/* Extension suivante : OID (contenu), critique, valeur (contenu de l'OCTET STRING). */
static bool next_ext(sl *exts, sl *oid, sl *val)
{
	sl e, b;
	if (!expect_any(exts, 0x30, &e, nullptr) || !expect_any(&e, 0x06, oid, nullptr))
		return false;
	if (e.n && e.p[0] == 0x01 && !expect_any(&e, 0x01, &b, nullptr))
		return false;
	return expect_any(&e, 0x04, val, nullptr);
}

static size_t ext_count(const xcert *c, const unsigned char *oid, size_t on, sl *first)
{
	sl exts = c->exts, o, v;
	size_t k = 0;
	while (exts.n && next_ext(&exts, &o, &v))
		if (sl_is(o, oid, on) && k++ == 0 && first)
			*first = v;
	return k;
}

/* X509Certificate::is_ca : BasicConstraints unique, lisible, cA vrai. */
static bool x509_is_ca(const xcert *c)
{
	sl v;
	if (ext_count(c, OIDV_BC, sizeof OIDV_BC, &v) != 1)
		return false;
	sl seq, b;
	if (!expect_any(&v, 0x30, &seq, nullptr) || v.n)
		return false;
	if (!seq.n || seq.p[0] != 0x01)
		return false;
	if (!expect_any(&seq, 0x01, &b, nullptr) || b.n != 1)
		return false;
	return b.p[0] != 0;
}

/* SubjectPublicKeyInfo construit (clé brute de x509-parser) pour OpenSSL. */
static EVP_PKEY *pubkey(const unsigned char *oid, size_t on, const unsigned char *params, size_t pn, sl bits)
{
	mh_buf alg, in, out;
	mh_buf_init(&alg, 0);
	mh_buf_init(&in, 0);
	mh_buf_init(&out, 0);
	mh_buf_put(&alg, oid, on);
	if (params)
		mh_buf_put(&alg, params, pn);
	der_wrap(&in, 0x30, &alg);
	der_bits(&in, bits.p, bits.n);
	der_wrap(&out, 0x30, &in);
	EVP_PKEY *pk = nullptr;
	if (!mh_buf_failed(&out)) {
		const unsigned char *p = (const unsigned char *)out.data;
		pk = d2i_PUBKEY(nullptr, &p, (long)out.len);
	}
	mh_buf_free(&out);
	return pk;
}

/* RSAPublicKey lu comme ring (entiers positifs minimaux) : bits du module, exposant permis. */
static bool rsa_pub_ok(sl bits, int minbits, int *nbytes)
{
	sl seq, nn, e;
	if (!expect_ring(&bits, 0x30, &seq) || bits.n || !expect_ring(&seq, 0x02, &nn) || !expect_ring(&seq, 0x02, &e) ||
	    seq.n || !nn.n || !e.n)
		return false;
	for (sl *x = &nn; x; x = x == &nn ? &e : nullptr) {
		if (x->p[0] & 0x80)
			return false;
		if (x->p[0] == 0) {
			if (x->n == 1 || !(x->p[1] & 0x80))
				return false;
			x->p++;
			x->n--;
		}
	}
	int nb = (int)nn.n * 8;
	for (unsigned char t = nn.p[0]; !(t & 0x80); t = (unsigned char)(t << 1))
		nb--;
	if (nb < minbits || nb > 8192 || e.n > 5)
		return false;
	uint64_t ev = 0;
	for (size_t i = 0; i < e.n; i++)
		ev = ev << 8 | e.p[i];
	*nbytes = (int)nn.n;
	return ev >= 3 && (ev & 1) && ev < ((uint64_t)1 << 33);
}

/* x509_parser::verify::verify_signature (ring) : 0, ou -1 et « signature verification error » /
 * « signature unsupported algorithm ». */
static int x509_verify(sl spki_alg, sl key, sl sigalg, sl sig, sl tbs, mh_buf *err)
{
	sl s = sigalg, oid, params = {nullptr, 0};
	if (!expect_any(&s, 0x06, &oid, nullptr))
		goto unsupported;
	if (s.n)
		params = s;
	enum { V_RSA, V_PSS, V_EC, V_ED } kind;
	const EVP_MD *md = nullptr;
	int minbits = 2048;
	if (SL_IS(oid, OIDV_RSA_SHA1) || SL_IS(oid, OIDV_SHA1_RSA_OIW)) {
		kind = V_RSA;
		md = EVP_sha1();
		minbits = 1024;
	} else if (SL_IS(oid, OIDV_RSA_SHA256)) {
		kind = V_RSA;
		md = EVP_sha256();
	} else if (SL_IS(oid, OIDV_RSA_SHA384)) {
		kind = V_RSA;
		md = EVP_sha384();
	} else if (SL_IS(oid, OIDV_RSA_SHA512)) {
		kind = V_RSA;
		md = EVP_sha512();
	} else if (SL_IS(oid, OIDV_RSA_PSS)) {
		/* RsaSsaPssParams : hashAlgorithm [0] (SHA-1 par défaut : refusé) */
		sl p = params, seq, h, hs, ho;
		if (!params.p || !expect_any(&p, 0x30, &seq, nullptr) || !expect_any(&seq, 0xA0, &h, nullptr) ||
		    !expect_any(&h, 0x30, &hs, nullptr) || !expect_any(&hs, 0x06, &ho, nullptr))
			goto unsupported;
		if (SL_IS(ho, OIDV_SHA256))
			md = EVP_sha256();
		else if (SL_IS(ho, OIDV_SHA384))
			md = EVP_sha384();
		else if (SL_IS(ho, OIDV_SHA512))
			md = EVP_sha512();
		else
			goto unsupported;
		kind = V_PSS;
	} else if (SL_IS(oid, OIDV_ECDSA_SHA256) || SL_IS(oid, OIDV_ECDSA_SHA384)) {
		sl a = spki_alg, ao, curve;
		if (!expect_any(&a, 0x06, &ao, nullptr) || !expect_any(&a, 0x06, &curve, nullptr))
			goto unsupported;
		if (!SL_IS(curve, OIDV_P256) && !SL_IS(curve, OIDV_P384))
			goto unsupported;
		md = SL_IS(oid, OIDV_ECDSA_SHA256) ? EVP_sha256() : EVP_sha384();
		kind = V_EC;
	} else if (SL_IS(oid, OIDV_ED25519)) {
		kind = V_ED;
	} else {
		goto unsupported;
	}
	EVP_PKEY *pk = nullptr;
	int nbytes = 0;
	if (kind == V_RSA || kind == V_PSS) {
		if (rsa_pub_ok(key, minbits, &nbytes) && sig.n == (size_t)nbytes)
			pk = pubkey(OID_RSA, sizeof OID_RSA, DER_NULL, sizeof DER_NULL, key);
	} else if (kind == V_EC) {
		sl a = spki_alg, ao, curve;
		(void)expect_any(&a, 0x06, &ao, nullptr);
		(void)expect_any(&a, 0x06, &curve, nullptr);
		bool p256 = SL_IS(curve, OIDV_P256);
		if (key.n == (p256 ? 65u : 97u) && key.p[0] == 0x04)
			pk = pubkey(OID_EC_PUB, sizeof OID_EC_PUB, p256 ? OID_P256 : OID_P384,
				    p256 ? sizeof OID_P256 : sizeof OID_P384, key);
	} else if (key.n == 32) {
		pk = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr, key.p, 32);
	}
	bool ok = false;
	if (pk) {
		EVP_MD_CTX *cx = EVP_MD_CTX_new();
		EVP_PKEY_CTX *pc = nullptr;
		if (cx && EVP_DigestVerifyInit(cx, &pc, md, nullptr, pk) == 1) {
			bool setup = true;
			if (kind == V_PSS)
				setup = EVP_PKEY_CTX_set_rsa_padding(pc, RSA_PKCS1_PSS_PADDING) == 1 &&
					EVP_PKEY_CTX_set_rsa_pss_saltlen(pc, RSA_PSS_SALTLEN_DIGEST) == 1 &&
					EVP_PKEY_CTX_set_rsa_mgf1_md(pc, md) == 1;
			else if (kind == V_RSA)
				setup = EVP_PKEY_CTX_set_rsa_padding(pc, RSA_PKCS1_PADDING) == 1;
			ok = setup && EVP_DigestVerify(cx, sig.p, sig.n, tbs.p, tbs.n) == 1;
		}
		EVP_MD_CTX_free(cx);
		EVP_PKEY_free(pk);
	}
	if (ok)
		return 0;
	mh_buf_puts(err, "signature verification error");
	return -1;
unsupported:
	mh_buf_puts(err, "signature unsupported algorithm");
	return -1;
}

/* ================================================================== fichiers */

static void io_err(mh_buf *e, int en)
{
	mh_buf_putf(e, "%s (os error %d)", strerror(en), en);
}

static char *path_join(const char *dir, const char *f)
{
	size_t dl = strlen(dir), fl = strlen(f);
	bool slash = dl > 0 && dir[dl - 1] != '/';
	char *p = malloc(dl + fl + 2);
	if (p) {
		memcpy(p, dir, dl);
		if (slash)
			p[dl++] = '/';
		memcpy(p + dl, f, fl + 1);
	}
	return p;
}

static bool exists(const char *p)
{
	struct stat st;
	return stat(p, &st) == 0;
}

/* std::fs::read_to_string : 0 et le texte (alloué), ou -1 et le texte de io::Error. */
static int read_text(const char *p, char **out, size_t *len, mh_buf *e)
{
	*out = nullptr;
	*len = 0;
	int fd = open(p, O_RDONLY | O_CLOEXEC);
	if (fd < 0) {
		io_err(e, errno);
		return -1;
	}
	mh_buf b;
	mh_buf_init(&b, (size_t)256 * 1024 * 1024);
	char tmp[8192];
	for (;;) {
		ssize_t k = read(fd, tmp, sizeof tmp);
		if (k < 0) {
			if (errno == EINTR)
				continue;
			int en = errno;
			close(fd);
			mh_buf_free(&b);
			io_err(e, en);
			return -1;
		}
		if (k == 0)
			break;
		mh_buf_put(&b, tmp, (size_t)k);
	}
	close(fd);
	if (mh_buf_failed(&b)) {
		mh_buf_free(&b);
		mh_buf_puts(e, "out of memory");
		return -1;
	}
	if (!mh_utf8_valid(b.data ? b.data : "", b.len)) {
		mh_buf_free(&b);
		mh_buf_puts(e, "stream did not contain valid UTF-8");
		return -1;
	}
	*out = mh_buf_steal(&b, len);
	if (!*out)
		*out = calloc(1, 1);
	return *out ? 0 : -1;
}

static int sync_dir(const char *dir, mh_buf *e)
{
	int fd = open(dir, O_RDONLY | O_CLOEXEC);
	if (fd < 0) {
		io_err(e, errno);
		return -1;
	}
	if (fsync(fd) != 0) {
		int en = errno;
		close(fd);
		io_err(e, en);
		return -1;
	}
	close(fd);
	return 0;
}

/* Path::parent (unwrap_or(".")) d'un chemin écrit par path_join. */
static char *parent_of(const char *p)
{
	const char *s = strrchr(p, '/');
	if (!s)
		return strdup("");
	size_t l = (size_t)(s - p);
	while (l > 0 && p[l - 1] == '/')
		l--;
	if (l == 0)
		return strdup("/");
	char *r = malloc(l + 1);
	if (r) {
		memcpy(r, p, l);
		r[l] = 0;
	}
	return r;
}

/* write_file : temporaire (extension remplacée par « tmp ») créé, mis au mode, écrit, synchronisé,
 * renommé, puis dossier synchronisé. */
static int write_file(const char *p, const void *data, size_t n, mode_t mode, mh_buf *e)
{
	size_t pl = strlen(p);
	const char *base = strrchr(p, '/');
	base = base ? base + 1 : p;
	const char *dot = strrchr(base, '.');
	size_t keep = dot && dot != base ? (size_t)(dot - p) : pl;
	char *tmp = malloc(keep + 5);
	if (!tmp) {
		mh_buf_puts(e, "out of memory");
		return -1;
	}
	memcpy(tmp, p, keep);
	memcpy(tmp + keep, ".tmp", 5);
	int rc = -1;
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666);
	if (fd < 0) {
		io_err(e, errno);
		goto out;
	}
	if (fchmod(fd, mode) != 0) {
		io_err(e, errno);
		close(fd);
		goto out;
	}
	const char *d = data;
	for (size_t off = 0; off < n;) {
		ssize_t k = write(fd, d + off, n - off);
		if (k < 0) {
			if (errno == EINTR)
				continue;
			io_err(e, errno);
			close(fd);
			goto out;
		}
		off += (size_t)k;
	}
	if (fsync(fd) != 0) {
		io_err(e, errno);
		close(fd);
		goto out;
	}
	close(fd);
	if (rename(tmp, p) != 0) {
		io_err(e, errno);
		goto out;
	}
	char *par = parent_of(p);
	if (!par) {
		mh_buf_puts(e, "out of memory");
		goto out;
	}
	rc = sync_dir(par[0] ? par : ".", e);
	free(par);
out:
	free(tmp);
	return rc;
}

static int remove_synced(const char *p, mh_buf *e)
{
	if (!exists(p))
		return 0;
	if (unlink(p) != 0) {
		io_err(e, errno);
		return -1;
	}
	char *par = parent_of(p);
	if (!par) {
		mh_buf_puts(e, "out of memory");
		return -1;
	}
	int rc = sync_dir(par[0] ? par : ".", e);
	free(par);
	return rc;
}

static bool is_dir(const char *p)
{
	struct stat st;
	return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

/* std::fs::create_dir_all (DirBuilder::create_dir_all de la bibliothèque standard). */
static int create_dir_all(const char *p, mh_buf *e)
{
	if (!p[0])
		return 0;
	if (mkdir(p, 0777) == 0)
		return 0;
	int en = errno;
	if (en != ENOENT) {
		if (is_dir(p))
			return 0;
		io_err(e, en);
		return -1;
	}
	/* Path::parent : sans le dernier composant (les « / » de fin ignorés) */
	size_t l = strlen(p);
	while (l > 1 && p[l - 1] == '/')
		l--;
	size_t k = l;
	while (k > 0 && p[k - 1] != '/')
		k--;
	if (k == 0 && p[0] != '/') {
		/* parent « » : rien à créer */
	} else {
		size_t pl = k;
		while (pl > 1 && p[pl - 1] == '/')
			pl--;
		char *par = malloc(pl + 1);
		if (!par) {
			mh_buf_puts(e, "out of memory");
			return -1;
		}
		memcpy(par, p, pl);
		par[pl] = 0;
		bool root = pl == 1 && par[0] == '/';
		int rc = root ? 0 : create_dir_all(par, e);
		free(par);
		if (rc != 0)
			return -1;
	}
	if (mkdir(p, 0777) == 0 || is_dir(p))
		return 0;
	io_err(e, errno);
	return -1;
}

/* ================================================================== JSON des lots */

typedef struct {
	uint32_t version;
	char *cert, *key; /* ca_cert_pem, ca_key_pem */
	size_t certl, keyl;
	int64_t created_at;
} ca_bundle;

static void ca_bundle_free(ca_bundle *b)
{
	free(b->cert);
	if (b->key)
		mh_wipe(b->key, b->keyl);
	free(b->key);
	b->cert = b->key = nullptr;
}

static void ca_bundle_json(const ca_bundle *b, mh_buf *out)
{
	mh_buf_putf(out, "{\"version\":%u,\"ca_cert_pem\":", (unsigned)b->version);
	mh_json_put_str(b->cert, b->certl, out);
	mh_buf_puts(out, ",\"ca_key_pem\":");
	mh_json_put_str(b->key, b->keyl, out);
	mh_buf_putf(out, ",\"created_at\":%lld}", (long long)b->created_at);
}

/* serde_json::from_str::<CaBundle> : 0, ou -1 et le message de serde_json. */
static int ca_bundle_parse(const char *s, size_t n, ca_bundle *b, mh_buf *err)
{
	mh_field f[4] = {{.name = "version", .type = MH_T_U32},
			 {.name = "ca_cert_pem", .type = MH_T_STR},
			 {.name = "ca_key_pem", .type = MH_T_STR},
			 {.name = "created_at", .type = MH_T_I64}};
	if (mh_serde_struct_plain(s, n, "CaBundle", f, 4, false, err) != 0)
		return -1;
	b->version = (uint32_t)f[0].i;
	b->cert = f[1].s;
	b->certl = f[1].len;
	b->key = f[2].s;
	b->keyl = f[2].len;
	b->created_at = f[3].i;
	f[1].s = f[2].s = nullptr;
	mh_fields_free(f, 4);
	return 0;
}

typedef struct {
	uint32_t version;
	char *cert, *key;
	size_t certl, keyl;
	mh_tls_meta meta;
} server_bundle;

void mh_tls_meta_free(mh_tls_meta *m)
{
	for (size_t i = 0; i < m->nsans; i++)
		free(m->sans[i]);
	free(m->sans);
	free(m->sansl);
	free(m->ca_fp);
	memset(m, 0, sizeof *m);
}

static void server_bundle_free(server_bundle *b)
{
	free(b->cert);
	if (b->key)
		mh_wipe(b->key, b->keyl);
	free(b->key);
	b->cert = b->key = nullptr;
	mh_tls_meta_free(&b->meta);
}

/* ServerMeta lue d'un Content de serde (champs de la structure aplatie) : mêmes refus (champ
 * manquant, en double, de mauvais type). */
static int meta_from_pairs(const json_t *pairs, void *arg, mh_buf *msg)
{
	mh_tls_meta *m = arg;
	bool seen[5] = {false};
	static const char *const names[5] = {"sans", "not_after", "issued_at", "profile", "ca_fingerprint_sha256"};
	for (size_t i = 0; i < json_array_size(pairs); i++) {
		const json_t *pr = json_array_get(pairs, i);
		const char *k = json_string_value(json_array_get(pr, 0));
		const json_t *v = json_array_get(pr, 1);
		int idx = -1;
		for (int j = 0; k && j < 5; j++)
			if (!strcmp(k, names[j]) && strlen(k) == json_string_length(json_array_get(pr, 0)))
				idx = j;
		if (idx < 0)
			continue;
		if (seen[idx]) {
			mh_buf_putf(msg, "duplicate field `%s`", names[idx]);
			return -1;
		}
		seen[idx] = true;
		switch (idx) {
		case 0: {
			if (!json_is_array(v))
				goto bad;
			size_t n = json_array_size(v);
			m->sans = calloc(n ? n : 1, sizeof *m->sans);
			m->sansl = calloc(n ? n : 1, sizeof *m->sansl);
			if (!m->sans || !m->sansl)
				goto bad;
			for (size_t j = 0; j < n; j++) {
				const json_t *x = json_array_get(v, j);
				if (!json_is_string(x))
					goto bad;
				size_t l = json_string_length(x);
				m->sans[j] = malloc(l + 1);
				if (!m->sans[j])
					goto bad;
				memcpy(m->sans[j], json_string_value(x), l + 1);
				m->sansl[j] = l;
				m->nsans = j + 1;
			}
			break;
		}
		case 1:
		case 2:
			if (!json_is_integer(v))
				goto bad;
			*(idx == 1 ? &m->not_after : &m->issued_at) = (int64_t)json_integer_value(v);
			break;
		case 3:
			if (!json_is_integer(v) || json_integer_value(v) < 0 || json_integer_value(v) > (json_int_t)UINT32_MAX)
				goto bad;
			m->profile = (uint32_t)json_integer_value(v);
			break;
		default: {
			if (!json_is_string(v))
				goto bad;
			size_t l = json_string_length(v);
			m->ca_fp = malloc(l + 1);
			if (!m->ca_fp)
				goto bad;
			memcpy(m->ca_fp, json_string_value(v), l + 1);
			m->ca_fpl = l;
		}
		}
	}
	for (int j = 0; j < 5; j++)
		if (!seen[j]) {
			mh_buf_putf(msg, "missing field `%s`", names[j]);
			return -1;
		}
	return 0;
bad:
	mh_buf_puts(msg, "invalid type");
	return -1;
}

/* serde_json::from_str::<ServerBundle>(…).ok() : vrai si le lot se lit. */
static bool server_bundle_parse(const char *s, size_t n, server_bundle *b)
{
	memset(b, 0, sizeof *b);
	mh_field f[3] = {{.name = "version", .type = MH_T_U32},
			 {.name = "cert_pem", .type = MH_T_STR},
			 {.name = "key_pem", .type = MH_T_STR}};
	mh_buf err;
	mh_buf_init(&err, 0);
	int rc = mh_serde_struct_flat(s, n, "ServerBundle", f, 3, meta_from_pairs, &b->meta, &err);
	mh_buf_free(&err);
	if (rc != 0) {
		mh_tls_meta_free(&b->meta);
		return false;
	}
	b->version = (uint32_t)f[0].i;
	b->cert = f[1].s;
	b->certl = f[1].len;
	b->key = f[2].s;
	b->keyl = f[2].len;
	f[1].s = f[2].s = nullptr;
	mh_fields_free(f, 3);
	return true;
}

static void server_bundle_json(const server_bundle *b, mh_buf *out)
{
	mh_buf_putf(out, "{\"version\":%u,\"cert_pem\":", (unsigned)b->version);
	mh_json_put_str(b->cert, b->certl, out);
	mh_buf_puts(out, ",\"key_pem\":");
	mh_json_put_str(b->key, b->keyl, out);
	mh_buf_puts(out, ",\"sans\":[");
	for (size_t i = 0; i < b->meta.nsans; i++) {
		if (i)
			mh_buf_putc(out, ',');
		mh_json_put_str(b->meta.sans[i], b->meta.sansl[i], out);
	}
	mh_buf_putf(out, "],\"not_after\":%lld,\"issued_at\":%lld,\"profile\":%u,\"ca_fingerprint_sha256\":",
		    (long long)b->meta.not_after, (long long)b->meta.issued_at, (unsigned)b->meta.profile);
	mh_json_put_str(b->meta.ca_fp, b->meta.ca_fpl, out);
	mh_buf_putc(out, '}');
}

/* ================================================================== AC et certificat serveur */

static int64_t now_s(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	return (int64_t)ts.tv_sec;
}

/* write_dt_utc_or_generalized de rcgen (secondes entières). */
static void der_time(mh_buf *b, int64_t t)
{
	time_t tt = (time_t)t;
	struct tm tm;
	char s[32];
	if (!gmtime_r(&tt, &tm)) {
		b->failed = true;
		return;
	}
	int y = tm.tm_year + 1900;
	if (y >= 1950 && y < 2050) {
		snprintf(s, sizeof s, "%02d%02d%02d%02d%02d%02dZ", y % 100, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour,
			 tm.tm_min, tm.tm_sec);
		der_tlv(b, 0x17, s, 13);
	} else {
		snprintf(s, sizeof s, "%04d%02d%02d%02d%02d%02dZ", y % 10000, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour,
			 tm.tm_min, tm.tm_sec);
		der_tlv(b, 0x18, s, 15);
	}
}

static void der_cn(mh_buf *b, const char *cn)
{
	mh_buf atv, set, seq;
	mh_buf_init(&atv, 0);
	mh_buf_init(&set, 0);
	mh_buf_init(&seq, 0);
	der_tlv(&atv, 0x06, OIDV_CN, sizeof OIDV_CN);
	der_tlv(&atv, 0x0C, cn, strlen(cn));
	der_wrap(&set, 0x30, &atv);
	der_wrap(&seq, 0x31, &set);
	der_wrap(b, 0x30, &seq);
}

/* write_x509_extension : SEQUENCE { OID, [TRUE], OCTET STRING { valeur } } ; prend `val`. */
static void der_ext(mh_buf *b, const unsigned char *oid, size_t on, bool critical, mh_buf *val)
{
	mh_buf e;
	mh_buf_init(&e, 0);
	der_tlv(&e, 0x06, oid, on);
	if (critical)
		der_tlv(&e, 0x01, "\xFF", 1);
	der_wrap(&e, 0x04, val);
	der_wrap(b, 0x30, &e);
}

/* SHA-256 ; faux si OpenSSL échoue (l'appelant abandonne : jamais d'identifiant nul en silence). */
NODISCARD static bool sha256(const void *d, size_t n, unsigned char out[32])
{
	unsigned int l = 32;
	return d && EVP_Digest(d, n, out, &l, EVP_sha256(), nullptr) == 1 && l == 32;
}

/* Paramètres du certificat à émettre (le sous-ensemble de CertificateParams employé par tls.rs). */
typedef struct {
	bool ca; /* IsCa::Ca(Constrained(0)) avec KU d'AC ; sinon serveur (ExplicitNoCa, KU, EKU) */
	const char *cn;
	const unsigned char (*ips)[16]; /* adresses (4 ou 16 octets : ipl) */
	const size_t *ipl;
	char *const *noms; /* nom DNS lorsque ipl vaut zéro */
	size_t nips;
	int64_t not_before, not_after;
	const unsigned char *aki; /* identifiant de clé de l'émetteur (AKI), ou nullptr */
	size_t akil;
} cert_params;

/* serialize_der_with_signer : TBS, signature par `issuer_key`, certificat DER dans `out`.
 * `issuer_dn` : Name de l'émetteur (déjà écrit). */
static int cert_build(const cert_params *cp, const mkey *subject, const mkey *issuer_key, const mh_buf *issuer_dn,
		      mh_buf *out)
{
	mh_buf tbs, spki, x, exts;
	mh_buf_init(&tbs, 0);
	mh_buf_init(&spki, 0);
	mh_buf_init(&x, 0);
	mh_buf_init(&exts, 0);
	key_spki(subject, &spki);
	/* version v3 */
	der_tlv(&x, 0xA0, "\x02\x01\x02", 3);
	/* numéro de série : SHA-256 de la clé publique brute, 20 octets, bit de poids fort nul */
	unsigned char h[32];
	if (!sha256(subject->raw, subject->rawl, h))
		x.failed = true;
	h[0] &= 0x7F;
	der_uint(&x, h, 20);
	key_sigalg(issuer_key, &x);
	mh_buf_put(&x, issuer_dn->data, issuer_dn->len);
	mh_buf val;
	mh_buf_init(&val, 0);
	der_time(&val, cp->not_before);
	der_time(&val, cp->not_after);
	der_wrap(&x, 0x30, &val);
	der_cn(&x, cp->cn);
	mh_buf_put(&x, spki.data, spki.len);
	/* extensions, dans l'ordre de rcgen : AKI, SAN, KU, EKU, SKI, BasicConstraints */
	if (cp->aki) {
		mh_buf v, s;
		mh_buf_init(&v, 0);
		mh_buf_init(&s, 0);
		der_tlv(&s, 0x80, cp->aki, cp->akil);
		der_wrap(&v, 0x30, &s);
		der_ext(&exts, OIDV_AKI, sizeof OIDV_AKI, false, &v);
	}
	if (cp->nips) {
		mh_buf v, s;
		mh_buf_init(&v, 0);
		mh_buf_init(&s, 0);
		for (size_t i = 0; i < cp->nips; i++) {
			if (cp->ipl[i])
				der_tlv(&s, 0x87, cp->ips[i], cp->ipl[i]);
			else
				der_tlv(&s, 0x82, cp->noms[i], strlen(cp->noms[i]));
		}
		der_wrap(&v, 0x30, &s);
		/* critique seulement si le nom distinctif est vide (jamais ici) */
		der_ext(&exts, OIDV_SAN, sizeof OIDV_SAN, false, &v);
	}
	{
		mh_buf v;
		mh_buf_init(&v, 0);
		/* keyCertSign, cRLSign, digitalSignature (0x86, 7 bits) ; digitalSignature (0x80, 1 bit) */
		der_tlv(&v, 0x03, cp->ca ? "\x01\x86" : "\x07\x80", 2);
		der_ext(&exts, OIDV_KU, sizeof OIDV_KU, true, &v);
	}
	if (!cp->ca) {
		mh_buf v, s;
		mh_buf_init(&v, 0);
		mh_buf_init(&s, 0);
		der_tlv(&s, 0x06, OIDV_SERVER_AUTH, sizeof OIDV_SERVER_AUTH);
		der_wrap(&v, 0x30, &s);
		der_ext(&exts, OIDV_EKU, sizeof OIDV_EKU, false, &v);
	}
	{
		unsigned char ski[32];
		if (mh_buf_failed(&spki) || !sha256(spki.data, spki.len, ski))
			x.failed = true;
		mh_buf v;
		mh_buf_init(&v, 0);
		der_tlv(&v, 0x04, ski, 20);
		der_ext(&exts, OIDV_SKI, sizeof OIDV_SKI, false, &v);
	}
	{
		mh_buf v;
		mh_buf_init(&v, 0);
		if (cp->ca)
			der_tlv(&v, 0x30, "\x01\x01\xFF\x02\x01\x00", 6);
		else
			der_tlv(&v, 0x30, "", 0);
		der_ext(&exts, OIDV_BC, sizeof OIDV_BC, true, &v);
	}
	mh_buf ex3;
	mh_buf_init(&ex3, 0);
	der_wrap(&ex3, 0x30, &exts);
	der_wrap(&x, 0xA3, &ex3);
	der_wrap(&tbs, 0x30, &x);
	mh_buf_free(&spki);
	int rc = -1;
	mh_buf sig, cert;
	mh_buf_init(&sig, 0);
	mh_buf_init(&cert, 0);
	if (!mh_buf_failed(&tbs) && key_sign(issuer_key, tbs.data, tbs.len, &sig) == 0) {
		mh_buf_put(&cert, tbs.data, tbs.len);
		key_sigalg(issuer_key, &cert);
		der_bits(&cert, (const unsigned char *)sig.data, sig.len);
		der_wrap(out, 0x30, &cert);
		rc = mh_buf_failed(out) ? -1 : 0;
	} else {
		mh_buf_free(&cert);
	}
	mh_buf_free(&sig);
	mh_buf_free(&tbs);
	return rc;
}

/* Issuer::from_ca_cert_der de rcgen : nom distinctif relu puis réécrit (un attribut par RDN, types
 * de chaîne gardés, attributs de même type fusionnés : place du premier, valeur du dernier), et
 * identifiant de clé (premier SubjectKeyIdentifier lisible, sinon SHA-256 de la clé de l'AC).
 * -1 : « Could not parse certificate ». */
static int issuer_from_ca(const xcert *ca, const mkey *ca_key, mh_buf *dn, unsigned char *aki, size_t *akil)
{
	sl name = ca->subject, seq;
	unsigned char tg;
	if (!rd_any(&name, &tg, &seq, nullptr))
		return -1;
	typedef struct {
		sl oid;
		unsigned char tag;
		sl val;
	} attr;
	attr a[64];
	size_t na = 0;
	while (seq.n) {
		sl set, atv, oid, val;
		if (!expect_any(&seq, 0x31, &set, nullptr) || !expect_any(&set, 0x30, &atv, nullptr) || set.n)
			return -1;
		if (!expect_any(&atv, 0x06, &oid, nullptr) || !rd_any(&atv, &tg, &val, nullptr))
			return -1;
		if (tg != 0x1E && tg != 0x16 && tg != 0x13 && tg != 0x14 && tg != 0x1C && tg != 0x0C)
			return -1;
		if ((tg == 0x0C || tg == 0x16 || tg == 0x13 || tg == 0x14) && !mh_utf8_valid((const char *)val.p, val.n))
			return -1;
		size_t j = 0;
		while (j < na && !sl_eq(a[j].oid, oid))
			j++;
		if (j == na) {
			if (na == 64)
				return -1;
			a[na++].oid = oid;
		}
		a[j].tag = tg;
		a[j].val = val;
	}
	mh_buf in;
	mh_buf_init(&in, 0);
	for (size_t i = 0; i < na; i++) {
		mh_buf t, s;
		mh_buf_init(&t, 0);
		mh_buf_init(&s, 0);
		der_tlv(&t, 0x06, a[i].oid.p, a[i].oid.n);
		der_tlv(&t, a[i].tag, a[i].val.p, a[i].val.n);
		der_wrap(&s, 0x30, &t);
		der_wrap(&in, 0x31, &s);
	}
	der_wrap(dn, 0x30, &in);
	/* KeyUsagePurpose::from_x509 : KeyUsage en double refusé */
	if (ext_count(ca, OIDV_KU, sizeof OIDV_KU, nullptr) > 1)
		return -1;
	sl exts = ca->exts, o, v;
	while (exts.n && next_ext(&exts, &o, &v)) {
		sl id;
		if (SL_IS(o, OIDV_SKI) && expect_any(&v, 0x04, &id, nullptr) && !v.n && id.n <= 1024) {
			memcpy(aki, id.p, id.n);
			*akil = id.n;
			return mh_buf_failed(dn) ? -1 : 0;
		}
	}
	mh_buf spki;
	mh_buf_init(&spki, 0);
	key_spki(ca_key, &spki);
	unsigned char hh[32];
	bool hashed = !mh_buf_failed(&spki) && sha256(spki.data, spki.len, hh);
	mh_buf_free(&spki);
	if (!hashed)
		return -1;
	memcpy(aki, hh, 20);
	*akil = 20;
	return mh_buf_failed(dn) ? -1 : 0;
}

static int der_of(const char *pem, size_t n, mh_pem *p, mh_buf *err)
{
	mh_buf e;
	mh_buf_init(&e, 0);
	int rc = mh_pem_parse(pem, n, p, &e);
	if (rc != 0) {
		mh_buf_puts(err, "certificat illisible : ");
		mh_buf_put(err, e.data ? e.data : "", e.len);
	}
	mh_buf_free(&e);
	return rc;
}

/* check_ca : certificat d'AC, clé correspondante, auto-signature valide. */
static int check_ca(const ca_bundle *b, mkey *key, mh_buf *err)
{
	mh_buf ke;
	mh_buf_init(&ke, 0);
	if (key_from_pem(b->key, b->keyl, key, &ke) != 0) {
		mh_buf_puts(err, "clé de l'AC illisible : ");
		mh_buf_put(err, ke.data ? ke.data : "", ke.len);
		mh_buf_free(&ke);
		return -1;
	}
	mh_buf_free(&ke);
	mh_pem p;
	if (der_of(b->cert, b->certl, &p, err) != 0)
		goto fail;
	xcert c;
	int rc = -1;
	mh_buf ve;
	mh_buf_init(&ve, 0);
	if (!x509_parse(p.der, p.len, &c))
		mh_buf_puts(err, "certificat de l'AC illisible : certificat X.509 mal formé");
	else if (!x509_is_ca(&c))
		mh_buf_puts(err, "le certificat de l'AC n'est pas un certificat d'autorité");
	else if (!sl_is(c.spki_bits, key->raw, key->rawl))
		mh_buf_puts(err, "la clé de l'AC ne correspond pas à son certificat");
	else if (x509_verify(c.spki_alg, c.spki_bits, c.sigalg, c.sig, c.tbs, &ve) != 0) {
		mh_buf_puts(err, "signature du certificat de l'AC invalide : ");
		mh_buf_put(err, ve.data, ve.len);
	} else
		rc = 0;
	mh_buf_free(&ve);
	mh_pem_free(&p);
	if (rc == 0)
		return 0;
fail:
	mkey_free(key);
	return -1;
}

static bool str_eq(const char *a, size_t al, const char *b, size_t bl)
{
	return al == bl && (al == 0 || memcmp(a, b, al) == 0);
}

static size_t parse_ip(const char *s, unsigned char out[16]);

/* Relire le certificat lui-même, même si les métadonnées annoncent la liste attendue. */
static bool identites(const mh_pem *pem, char *const *sans, size_t n)
{
	BIO *bio = BIO_new_mem_buf(pem->der, (int)pem->len);
	X509 *x = bio ? d2i_X509_bio(bio, nullptr) : nullptr;
	BIO_free(bio);
	if (!x)
		return false;
	GENERAL_NAMES *noms = X509_get_ext_d2i(x, NID_subject_alt_name, nullptr, nullptr);
	bool ok = noms ? (size_t)sk_GENERAL_NAME_num(noms) == n : n == 0;
	for (size_t i = 0; ok && i < n; ++i) {
		unsigned char ip[16];
		size_t l = parse_ip(sans[i], ip);
		GENERAL_NAME *v = sk_GENERAL_NAME_value(noms, (int)i);
		if (!v || v->type != (l ? GEN_IPADD : GEN_DNS)) {
			ok = false;
			break;
		}
		const ASN1_STRING *a = l ? v->d.iPAddress : v->d.dNSName;
		const void *ref = l ? (const void *)ip : (const void *)sans[i];
		size_t taille = l ? l : strlen(sans[i]);
		ok = a && (size_t)ASN1_STRING_length(a) == taille && !memcmp(ASN1_STRING_get0_data(a), ref, taille);
	}
	GENERAL_NAMES_free(noms);
	X509_free(x);
	return ok;
}

/* server_matches : lot version 1, même AC, mêmes adresses, profil courant, plus de 30 jours ;
 * certificat émis par l'AC (émetteur, signature), clé correspondante, échéance identique. */
static bool server_matches(const server_bundle *s, const char *ca_pem, size_t ca_len, const char *fp,
			   char *const *sans, size_t nsans)
{
	if (s->version != 1 || !str_eq(s->meta.ca_fp, s->meta.ca_fpl, fp, strlen(fp)) || s->meta.nsans != nsans ||
	    s->meta.profile != MH_TLS_SERVER_PROFILE)
		return false;
	for (size_t i = 0; i < nsans; i++)
		if (!str_eq(s->meta.sans[i], s->meta.sansl[i], sans[i], strlen(sans[i])))
			return false;
	/* i64 : soustraction qui boucle (profil release du Rust) */
	int64_t left = (int64_t)((uint64_t)s->meta.not_after - (uint64_t)now_s());
	if (left <= (int64_t)MH_TLS_RENEW_BEFORE_DAYS * 86400)
		return false;
	mh_pem cp, sp;
	mh_buf e;
	mh_buf_init(&e, 0);
	bool ok = false;
	if (der_of(ca_pem, ca_len, &cp, &e) != 0) {
		mh_buf_free(&e);
		return false;
	}
	if (der_of(s->cert, s->certl, &sp, &e) != 0) {
		mh_pem_free(&cp);
		mh_buf_free(&e);
		return false;
	}
	xcert ca, c;
	mkey k;
	if (x509_parse(cp.der, cp.len, &ca) && x509_parse(sp.der, sp.len, &c) && sl_eq(c.issuer, ca.subject) &&
	    x509_verify(ca.spki_alg, ca.spki_bits, c.sigalg, c.sig, c.tbs, &e) == 0 &&
	    key_from_pem(s->key, s->keyl, &k, &e) == 0) {
		ok = sl_is(c.spki_bits, k.raw, k.rawl) && c.not_after == s->meta.not_after &&
		     identites(&sp, sans, nsans);
		mkey_free(&k);
	}
	mh_pem_free(&cp);
	mh_pem_free(&sp);
	mh_buf_free(&e);
	return ok;
}

static void note(mh_buf *logs, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void note(mh_buf *logs, const char *fmt, ...)
{
	char msg[4096];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(msg, sizeof msg, fmt, ap);
	va_end(ap);
	mh_info("%s", msg);
	if (logs) {
		mh_buf_puts(logs, msg);
		mh_buf_putc(logs, '\n');
	}
}

/* new_ca : clé P-256, certificat auto-signé d'AC (pathlen 0), 10 ans. */
static int new_ca(ca_bundle *b, mh_buf *err)
{
	mkey k;
	mh_buf kp, dn, der, pem;
	mh_buf_init(&kp, 0);
	mh_buf_init(&dn, 0);
	mh_buf_init(&der, 0);
	mh_buf_init(&pem, 0);
	int rc = -1;
	if (key_generate(&k, &kp) != 0) {
		mh_buf_puts(err, "génération de la clé de l'AC impossible");
		goto out;
	}
	der_cn(&dn, MH_TLS_CA_NAME);
	cert_params cp = {.ca = true, .cn = MH_TLS_CA_NAME};
	cp.not_before = now_s() - 3600;
	cp.not_after = now_s() + (int64_t)MH_TLS_CA_DAYS * 86400;
	if (cert_build(&cp, &k, &k, &dn, &der) != 0) {
		mh_buf_puts(err, "émission du certificat de l'AC impossible");
		mkey_free(&k);
		goto out;
	}
	mkey_free(&k);
	mh_pem_encode("CERTIFICATE", (const unsigned char *)der.data, der.len, &pem);
	if (mh_buf_failed(&pem) || mh_buf_failed(&kp))
		goto out;
	b->version = 1;
	b->cert = mh_buf_steal(&pem, &b->certl);
	b->key = mh_buf_steal(&kp, &b->keyl);
	b->created_at = now_s();
	rc = b->cert && b->key ? 0 : -1;
out:
	mh_wipe(kp.data, kp.len);
	mh_buf_free(&kp);
	mh_buf_free(&dn);
	mh_buf_free(&der);
	mh_buf_free(&pem);
	return rc;
}

static void refuse(mh_buf *err, const char *dir, const char *why, size_t wl)
{
	mh_buf_puts(err, "HTTPS des stations refusé : ");
	mh_buf_put(err, why, wl);
	mh_buf_puts(err, ". Restaurer le dossier ");
	mh_buf_puts(err, dir);
	mh_buf_puts(err, " depuis une sauvegarde, ou décider une nouvelle AC (arrêter le back-office, vider ce "
			 "dossier, redémarrer, remettre la nouvelle AC à toutes les stations)");
}

/* load_ca : lit, reprend ou crée l'AC selon l'état du dossier ; refuse tout état partiel. */
static int load_ca(const char *dir, ca_bundle *b, mkey *key, mh_buf *err, mh_buf *logs)
{
	memset(b, 0, sizeof *b);
	char *bp = path_join(dir, CA_BUNDLE), *pp = path_join(dir, CA_PUBLIC), *kp = path_join(dir, "ca.key");
	mh_buf why;
	mh_buf_init(&why, 0);
	int rc = -1;
	if (!bp || !pp || !kp) {
		mh_buf_puts(err, "out of memory");
		goto out;
	}
	if (exists(bp)) {
		char *raw;
		size_t rl;
		mh_buf e;
		mh_buf_init(&e, 0);
		if (read_text(bp, &raw, &rl, &e) != 0) {
			mh_buf_putf(&why, "%s illisible (", CA_BUNDLE);
			mh_buf_put(&why, e.data ? e.data : "", e.len);
			mh_buf_putc(&why, ')');
		} else if (ca_bundle_parse(raw, rl, b, &e) != 0) {
			mh_buf_putf(&why, "%s invalide (", CA_BUNDLE);
			mh_buf_put(&why, e.data ? e.data : "", e.len);
			mh_buf_putc(&why, ')');
		} else if (b->version != 1) {
			mh_buf_putf(&why, "%s : version %u inconnue", CA_BUNDLE, (unsigned)b->version);
		} else if (check_ca(b, key, &why) == 0) {
			rc = 0;
		}
		if (raw) {
			mh_wipe(raw, rl);
			free(raw);
		}
		mh_buf_free(&e);
		if (rc != 0)
			refuse(err, dir, why.data ? why.data : "", why.len);
		goto out;
	}
	if (exists(kp)) {
		mh_buf e;
		mh_buf_init(&e, 0);
		b->version = 1;
		if (read_text(pp, &b->cert, &b->certl, &e) != 0) {
			mh_buf_puts(&why, "ca.key sans ca.pem lisible (");
			mh_buf_put(&why, e.data ? e.data : "", e.len);
			mh_buf_putc(&why, ')');
		} else if (read_text(kp, &b->key, &b->keyl, &e) != 0) {
			mh_buf_puts(&why, "ca.key illisible (");
			mh_buf_put(&why, e.data ? e.data : "", e.len);
			mh_buf_putc(&why, ')');
		} else {
			b->created_at = now_s();
			if (check_ca(b, key, &why) == 0)
				rc = 0;
		}
		mh_buf_free(&e);
		if (rc != 0) {
			refuse(err, dir, why.data ? why.data : "", why.len);
			goto out;
		}
		mh_buf js;
		mh_buf_init(&js, 0);
		ca_bundle_json(b, &js);
		rc = mh_buf_failed(&js) ? -1 : write_file(bp, js.data, js.len, 0600, err);
		mh_wipe(js.data, js.len);
		mh_buf_free(&js);
		for (size_t i = 0; rc == 0 && i < 4; i++) {
			char *lp = path_join(dir, LEGACY[i]);
			rc = lp ? remove_synced(lp, err) : -1;
			free(lp);
		}
		if (rc != 0) {
			mkey_free(key);
			goto out;
		}
		note(logs, "AC du hub reprise de l'ancienne disposition (ca.pem, ca.key) dans %s", CA_BUNDLE);
		goto out;
	}
	/* Dossier neuf seulement : aucun de nos fichiers. */
	{
		const char *cand[6] = {CA_PUBLIC, SERVER_BUNDLE, LEGACY[0], LEGACY[1], LEGACY[2], LEGACY[3]};
		mh_buf present;
		mh_buf_init(&present, 0);
		for (size_t i = 0; i < 6; i++) {
			char *cp = path_join(dir, cand[i]);
			if (cp && exists(cp)) {
				if (present.len)
					mh_buf_puts(&present, ", ");
				mh_buf_puts(&present, cand[i]);
			}
			free(cp);
		}
		if (present.len) {
			mh_buf_puts(&why, "état partiel (");
			mh_buf_put(&why, present.data, present.len);
			mh_buf_putf(&why, " présent(s) sans %s)", CA_BUNDLE);
			mh_buf_free(&present);
			refuse(err, dir, why.data, why.len);
			goto out;
		}
		mh_buf_free(&present);
	}
	if (new_ca(b, err) != 0)
		goto out;
	mh_buf js;
	mh_buf_init(&js, 0);
	ca_bundle_json(b, &js);
	rc = mh_buf_failed(&js) ? -1 : write_file(bp, js.data, js.len, 0600, err);
	mh_wipe(js.data, js.len);
	mh_buf_free(&js);
	if (rc != 0)
		goto out;
	note(logs, "autorité de certification du hub créée dans %s", dir);
	rc = check_ca(b, key, err);
out:
	if (rc != 0)
		ca_bundle_free(b);
	mh_buf_free(&why);
	free(bp);
	free(pp);
	free(kp);
	return rc;
}

/* core::net::parser de Rust (IpAddr::from_str), recopié : IPv4 en quatre nombres décimaux sans zéro
 * de tête, IPv6 en groupes de 1 à 4 chiffres hexadécimaux avec « :: » et IPv4 finale facultatifs. */
typedef struct {
	const char *s;
	size_t i, n;
} ipp;

static bool ip_number(ipp *p, unsigned radix, size_t maxd, bool zero_prefix, uint32_t *out)
{
	size_t save = p->i, count = 0;
	bool lead0 = p->i < p->n && p->s[p->i] == '0';
	uint32_t v = 0;
	while (p->i < p->n) {
		char c = p->s[p->i];
		int d = c >= '0' && c <= '9' ? c - '0'
			: radix == 16 && c >= 'a' && c <= 'f' ? c - 'a' + 10
			: radix == 16 && c >= 'A' && c <= 'F' ? c - 'A' + 10
								: -1;
		if (d < 0)
			break;
		p->i++;
		v = v * radix + (uint32_t)d;
		count++;
		if (v > (radix == 10 ? 255u : 65535u) || count > maxd) {
			p->i = save;
			return false;
		}
	}
	if (count == 0 || (!zero_prefix && lead0 && count > 1)) {
		p->i = save;
		return false;
	}
	*out = v;
	return true;
}

static bool ip_v4(ipp *p, unsigned char o[4])
{
	size_t save = p->i;
	for (int k = 0; k < 4; k++) {
		uint32_t v;
		if (k > 0) {
			if (p->i >= p->n || p->s[p->i] != '.') {
				p->i = save;
				return false;
			}
			p->i++;
		}
		if (!ip_number(p, 10, 3, false, &v)) {
			p->i = save;
			return false;
		}
		o[k] = (unsigned char)v;
	}
	return true;
}

/* read_separator(':', i, …) : séparateur seulement après le premier élément, tout ou rien. */
static bool ip_sep(ipp *p, size_t idx)
{
	if (idx == 0)
		return true;
	if (p->i < p->n && p->s[p->i] == ':') {
		p->i++;
		return true;
	}
	return false;
}

static size_t ip_groups(ipp *p, uint16_t *g, size_t limit, bool *v4)
{
	*v4 = false;
	for (size_t i = 0; i < limit; i++) {
		if (i + 1 < limit) {
			size_t save = p->i;
			unsigned char o[4];
			if (ip_sep(p, i) && ip_v4(p, o)) {
				g[i] = (uint16_t)(o[0] << 8 | o[1]);
				g[i + 1] = (uint16_t)(o[2] << 8 | o[3]);
				*v4 = true;
				return i + 2;
			}
			p->i = save;
		}
		size_t save = p->i;
		uint32_t v;
		if (!(ip_sep(p, i) && ip_number(p, 16, 4, true, &v))) {
			p->i = save;
			return i;
		}
		g[i] = (uint16_t)v;
	}
	return limit;
}

static bool ip_v6(ipp *p, unsigned char o[16])
{
	size_t save = p->i;
	uint16_t head[8] = {0}, tail[7] = {0};
	bool v4;
	size_t hs = ip_groups(p, head, 8, &v4);
	if (hs < 8) {
		if (v4 || p->i + 1 >= p->n || p->s[p->i] != ':' || p->s[p->i + 1] != ':') {
			p->i = save;
			return false;
		}
		p->i += 2;
		size_t ts = ip_groups(p, tail, 8 - (hs + 1), &v4);
		for (size_t k = 0; k < ts; k++)
			head[8 - ts + k] = tail[k];
	}
	for (int k = 0; k < 8; k++) {
		o[2 * k] = (unsigned char)(head[k] >> 8);
		o[2 * k + 1] = (unsigned char)head[k];
	}
	return true;
}

/* IpAddr::from_str : 4 ou 16 octets, ou 0 si refusé. */
static size_t parse_ip(const char *s, unsigned char out[16])
{
	ipp p = {s, 0, strlen(s)};
	if (ip_v4(&p, out) && p.i == p.n)
		return 4;
	p.i = 0;
	if (ip_v6(&p, out) && p.i == p.n)
		return 16;
	return 0;
}

/* Noms complets ASCII (les noms internationalisés sont fournis en A-label).
 * Un dernier label entièrement numérique ne rattrape jamais une IP mal formée. */
static bool nom_dns(const char *s)
{
	size_t n = strlen(s), label = 0;
	bool lettre = false, point = false;
	if (n > 253)
		return false;
	for (size_t i = 0; i < n; ++i) {
		char ch = s[i];
		if (ch == '.') {
			if (!label || s[i - 1] == '-')
				return false;
			label = 0;
			lettre = false;
			point = true;
			continue;
		}
		if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z'))
			lettre = true;
		else if (!(ch >= '0' && ch <= '9') && !(ch == '-' && label))
			return false;
		if (++label > 63)
			return false;
	}
	return point && lettre && s[n - 1] != '-';
}

static int parse_sans(char *const *sans, size_t n, unsigned char (*ips)[16], size_t *ipl, mh_buf *err)
{
	for (size_t i = 0; i < n; i++) {
		ipl[i] = parse_ip(sans[i], ips[i]);
		if (!ipl[i] && !nom_dns(sans[i])) {
			mh_buf_putf(err, "HUB_TLS_SANS : adresse IP attendue, « %s »", sans[i]);
			return -1;
		}
	}
	return 0;
}

void mh_tls_material_free(mh_tls_material *m)
{
	free(m->ca_pem);
	free(m->cert_pem);
	if (m->key_pem)
		mh_wipe(m->key_pem, m->key_len);
	free(m->key_pem);
	mh_tls_meta_free(&m->meta);
	memset(m, 0, sizeof *m);
}

static int meta_copy_sans(mh_tls_meta *m, char *const *sans, size_t n)
{
	m->sans = calloc(n ? n : 1, sizeof *m->sans);
	m->sansl = calloc(n ? n : 1, sizeof *m->sansl);
	if (!m->sans || !m->sansl)
		return -1;
	for (size_t i = 0; i < n; i++) {
		m->sans[i] = strdup(sans[i]);
		if (!m->sans[i])
			return -1;
		m->sansl[i] = strlen(sans[i]);
		m->nsans = i + 1;
	}
	return 0;
}

int mh_tls_ensure(const char *dir, char *const *sans, size_t nsans, mh_tls_material *m, mh_buf *err, mh_buf *logs)
{
	memset(m, 0, sizeof *m);
	ca_bundle ca = {0};
	mkey ca_key = {0}, key = {0};
	bool have_ca = false, have_key = false;
	unsigned char (*ips)[16] = calloc(nsans ? nsans : 1, sizeof *ips);
	size_t *ipl = calloc(nsans ? nsans : 1, sizeof *ipl);
	char *pubp = path_join(dir, CA_PUBLIC), *sbp = path_join(dir, SERVER_BUNDLE);
	server_bundle s = {0};
	bool have_s = false;
	int rc = -1;
	if (!ips || !ipl || !pubp || !sbp) {
		mh_buf_puts(err, "out of memory");
		goto out;
	}
	if (create_dir_all(dir, err) != 0)
		goto out;
	/* Dossier lisible : la copie publique de l'AC est à remettre aux stations ; les lots
	 * contenant des clés sont en 0600. */
	if (chmod(dir, 0755) != 0) {
		io_err(err, errno);
		goto out;
	}
	if (parse_sans(sans, nsans, ips, ipl, err) != 0)
		goto out;
	if (load_ca(dir, &ca, &ca_key, err, logs) != 0)
		goto out;
	have_ca = true;
	if (!mh_pem_fingerprint(ca.cert, ca.certl, m->fp)) {
		mh_buf_puts(err, "certificat illisible");
		goto out;
	}
	/* Copie publique de l'AC, toujours celle du lot. */
	{
		char *cur;
		size_t cl;
		mh_buf e;
		mh_buf_init(&e, 0);
		bool same = read_text(pubp, &cur, &cl, &e) == 0 && str_eq(cur, cl, ca.cert, ca.certl);
		free(cur);
		mh_buf_free(&e);
		if (!same && write_file(pubp, ca.cert, ca.certl, 0644, err) != 0)
			goto out;
	}
	{
		char *raw;
		size_t rl;
		mh_buf e;
		mh_buf_init(&e, 0);
		if (read_text(sbp, &raw, &rl, &e) == 0) {
			have_s = server_bundle_parse(raw, rl, &s);
			mh_wipe(raw, rl);
		}
		free(raw);
		mh_buf_free(&e);
	}
	if (have_s && server_matches(&s, ca.cert, ca.certl, m->fp, sans, nsans)) {
		m->ca_pem = ca.cert;
		m->ca_len = ca.certl;
		ca.cert = nullptr;
		m->cert_pem = s.cert;
		m->cert_len = s.certl;
		m->key_pem = s.key;
		m->key_len = s.keyl;
		m->meta = s.meta;
		s.cert = s.key = nullptr;
		memset(&s.meta, 0, sizeof s.meta);
		m->renewed = false;
		rc = 0;
		goto out;
	}
	/* Réémission par l'AC courante. */
	mh_buf kpem, dn, der, cpem;
	mh_buf_init(&kpem, 0);
	mh_buf_init(&dn, 0);
	mh_buf_init(&der, 0);
	mh_buf_init(&cpem, 0);
	if (key_generate(&key, &kpem) != 0) {
		mh_buf_puts(err, "génération de la clé du certificat serveur impossible");
		goto issue_out;
	}
	have_key = true;
	int64_t issued = now_s();
	cert_params cp = {.ca = false, .cn = "Hub de RTK Community", .ips = (const unsigned char (*)[16])ips, .ipl = ipl,
			  .noms = sans, .nips = nsans, .not_before = issued - 3600, .not_after = issued + (int64_t)MH_TLS_SERVER_DAYS * 86400};
	unsigned char aki[1024];
	size_t akil = 0;
	{
		mh_pem p;
		mh_buf e;
		mh_buf_init(&e, 0);
		xcert cax;
		bool ok = mh_pem_parse(ca.cert, ca.certl, &p, &e) == 0;
		mh_buf_free(&e);
		if (ok) {
			ok = x509_parse(p.der, p.len, &cax) && issuer_from_ca(&cax, &ca_key, &dn, aki, &akil) == 0;
			mh_pem_free(&p);
		}
		if (!ok) {
			mh_buf_puts(err, "Could not parse certificate");
			goto issue_out;
		}
	}
	cp.aki = aki;
	cp.akil = akil;
	if (cert_build(&cp, &key, &ca_key, &dn, &der) != 0) {
		mh_buf_puts(err, "émission du certificat serveur impossible");
		goto issue_out;
	}
	mh_pem_encode("CERTIFICATE", (const unsigned char *)der.data, der.len, &cpem);
	server_bundle_free(&s);
	memset(&s, 0, sizeof s);
	s.version = 1;
	s.meta.not_after = cp.not_after;
	s.meta.issued_at = issued;
	s.meta.profile = MH_TLS_SERVER_PROFILE;
	s.meta.ca_fp = strdup(m->fp);
	s.meta.ca_fpl = strlen(m->fp);
	if (mh_buf_failed(&cpem) || mh_buf_failed(&kpem) || !s.meta.ca_fp || meta_copy_sans(&s.meta, sans, nsans) != 0) {
		mh_buf_puts(err, "out of memory");
		goto issue_out;
	}
	s.cert = mh_buf_steal(&cpem, &s.certl);
	s.key = mh_buf_steal(&kpem, &s.keyl);
	if (!s.cert || !s.key) {
		mh_buf_puts(err, "out of memory");
		goto issue_out;
	}
	{
		mh_buf js;
		mh_buf_init(&js, 0);
		server_bundle_json(&s, &js);
		int w = mh_buf_failed(&js) ? -1 : write_file(sbp, js.data, js.len, 0600, err);
		mh_wipe(js.data, js.len);
		mh_buf_free(&js);
		if (w != 0)
			goto issue_out;
	}
	{
		mh_buf j;
		mh_buf_init(&j, 0);
		for (size_t i = 0; i < nsans; i++) {
			if (i)
				mh_buf_puts(&j, ", ");
			mh_buf_puts(&j, sans[i]);
		}
		note(logs, "certificat serveur émis pour %s (valable %d jours)", j.data ? j.data : "", MH_TLS_SERVER_DAYS);
		mh_buf_free(&j);
	}
	m->ca_pem = ca.cert;
	m->ca_len = ca.certl;
	ca.cert = nullptr;
	m->cert_pem = s.cert;
	m->cert_len = s.certl;
	m->key_pem = s.key;
	m->key_len = s.keyl;
	m->meta = s.meta;
	s.cert = s.key = nullptr;
	memset(&s.meta, 0, sizeof s.meta);
	m->renewed = true;
	rc = 0;
issue_out:
	mh_wipe(kpem.data, kpem.len);
	mh_buf_free(&kpem);
	mh_buf_free(&dn);
	mh_buf_free(&der);
	mh_buf_free(&cpem);
out:
	if (have_key)
		mkey_free(&key);
	if (have_ca) {
		mkey_free(&ca_key);
		ca_bundle_free(&ca);
	}
	server_bundle_free(&s);
	free(ips);
	free(ipl);
	free(pubp);
	free(sbp);
	if (rc != 0)
		mh_tls_material_free(m);
	return rc;
}

bool mh_tls_public(const char *dir, char **ca, size_t *cal, char fp[100], bool *has_meta, mh_tls_meta *meta)
{
	*ca = nullptr;
	*cal = 0;
	*has_meta = false;
	memset(meta, 0, sizeof *meta);
	char *pp = path_join(dir, CA_PUBLIC), *sp = path_join(dir, SERVER_BUNDLE);
	mh_buf e;
	mh_buf_init(&e, 0);
	bool ok = false;
	if (pp && sp && read_text(pp, ca, cal, &e) == 0 && mh_pem_fingerprint(*ca, *cal, fp)) {
		ok = true;
		char *raw;
		size_t rl;
		server_bundle s;
		if (read_text(sp, &raw, &rl, &e) == 0 && server_bundle_parse(raw, rl, &s)) {
			*meta = s.meta;
			memset(&s.meta, 0, sizeof s.meta);
			*has_meta = true;
			server_bundle_free(&s);
		}
		if (raw) {
			mh_wipe(raw, rl);
			free(raw);
		}
	}
	if (!ok) {
		free(*ca);
		*ca = nullptr;
		*cal = 0;
	}
	mh_buf_free(&e);
	free(pp);
	free(sp);
	return ok;
}

SSL_CTX *mh_tls_server_ctx(const mh_tls_material *m, mh_buf *err)
{
	SSL_CTX *ctx = SSL_CTX_new(TLS_server_method());
	if (!ctx) {
		mh_buf_puts(err, "contexte TLS impossible");
		return nullptr;
	}
	/* SSL_CTX_set_options rend les options posées (pas d'erreur possible) ; le reste est vérifié :
	 * un contexte sans version minimale ni liste de suites n'est jamais servi. */
	SSL_CTX_set_options(ctx, SSL_OP_NO_COMPRESSION | SSL_OP_NO_RENEGOTIATION | SSL_OP_CIPHER_SERVER_PREFERENCE);
	if (SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION) != 1 ||
	    SSL_CTX_set_cipher_list(ctx, "ECDHE-ECDSA-AES256-GCM-SHA384:ECDHE-ECDSA-AES128-GCM-SHA256:"
					 "ECDHE-ECDSA-CHACHA20-POLY1305:ECDHE-RSA-AES256-GCM-SHA384:"
					 "ECDHE-RSA-AES128-GCM-SHA256:ECDHE-RSA-CHACHA20-POLY1305") != 1) {
		mh_buf_puts(err, "réglages TLS refusés par OpenSSL");
		SSL_CTX_free(ctx);
		return nullptr;
	}
	BIO *bc = BIO_new_mem_buf(m->cert_pem, (int)m->cert_len), *bk = BIO_new_mem_buf(m->key_pem, (int)m->key_len);
	X509 *x = bc ? PEM_read_bio_X509(bc, nullptr, nullptr, nullptr) : nullptr;
	EVP_PKEY *k = bk ? PEM_read_bio_PrivateKey(bk, nullptr, nullptr, nullptr) : nullptr;
	bool loaded = x && k && SSL_CTX_use_certificate(ctx, x) == 1 && SSL_CTX_use_PrivateKey(ctx, k) == 1 &&
		      SSL_CTX_check_private_key(ctx) == 1;
	X509_free(x);
	EVP_PKEY_free(k);
	BIO_free(bc);
	BIO_free(bk);
	if (!loaded) {
		mh_buf_puts(err, "certificat ou clé du serveur illisible");
		SSL_CTX_free(ctx);
		return nullptr;
	}
	return ctx;
}
