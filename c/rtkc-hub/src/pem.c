/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* PEM (pem 4.0.0) et base64 STANDARD (base64 0.23.1) : voir pem.h. */
#include "pem.h"

#include <openssl/evp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "b64.h"
#include "http.h"
#include "text.h"

#include "mh_common.h"

/* ------------------------------------------------------------------ base64 0.23.1 */

#define INVALID 0xFF

static unsigned char b64val(unsigned char c)
{
	if (c >= 'A' && c <= 'Z')
		return (unsigned char)(c - 'A');
	if (c >= 'a' && c <= 'z')
		return (unsigned char)(c - 'a' + 26);
	if (c >= '0' && c <= '9')
		return (unsigned char)(c - '0' + 52);
	if (c == '+')
		return 62;
	if (c == '/')
		return 63;
	return INVALID;
}

static int invalid_byte(mh_buf *err, size_t off, unsigned char b)
{
	mh_buf_putf(err, "Invalid symbol %u, offset %zu.", (unsigned)b, off);
	return -1;
}

/* decode_helper : complete_quads_len (dernier octet d'un reste de 1), quadruplets complets non
 * terminaux, puis decode_suffix (1 à 4 octets, bourrage canonique, bits de fin nuls). */
int mh_b64_std_decode_ex(const unsigned char *in, size_t n, mh_buf *out, mh_buf *err)
{
	size_t rem = n % 4;
	if (rem == 1) {
		unsigned char last = in[n - 1];
		if (last != '=' && b64val(last) == INVALID)
			return invalid_byte(err, n - 1, last);
	}
	size_t nq = n - rem;
	nq = rem == 0 ? (nq >= 4 ? nq - 4 : 0) : nq;
	for (size_t i = 0; i < nq; i += 4) {
		unsigned char m[4];
		for (size_t k = 0; k < 4; k++) {
			m[k] = b64val(in[i + k]);
			if (m[k] == INVALID)
				return invalid_byte(err, i + k, in[i + k]);
		}
		unsigned char o[3] = {(unsigned char)(m[0] << 2 | m[1] >> 4), (unsigned char)((m[1] & 15) << 4 | m[2] >> 2),
				      (unsigned char)((m[2] & 3) << 6 | m[3])};
		mh_buf_put(out, o, 3);
	}
	/* decode_suffix */
	size_t morsels_n = 0, pads = 0, first_pad = 0;
	unsigned char morsels[4] = {0, 0, 0, 0}, last_sym = 0, last_val = 0;
	for (size_t li = 0; nq + li < n; li++) {
		unsigned char b = in[nq + li];
		if (b == '=') {
			if (li < 2)
				return invalid_byte(err, nq + li, b);
			if (pads == 0)
				first_pad = li;
			pads++;
			continue;
		}
		if (pads > 0)
			return invalid_byte(err, nq + first_pad, '=');
		last_sym = b;
		unsigned char v = b64val(b);
		last_val = v;
		if (v == INVALID)
			return invalid_byte(err, nq + li, b);
		morsels[morsels_n++] = v;
	}
	if (n > 0 && morsels_n < 2) {
		mh_buf_putf(err, "Invalid input length: %zu", nq + morsels_n);
		return -1;
	}
	if ((pads + morsels_n) % 4 != 0) {
		mh_buf_puts(err, "Invalid padding");
		return -1;
	}
	size_t nbytes = morsels_n * 6 / 8;
	uint32_t num = (uint32_t)morsels[0] << 26 | (uint32_t)morsels[1] << 20 | (uint32_t)morsels[2] << 14 |
		       (uint32_t)morsels[3] << 8;
	uint32_t mask = nbytes >= 4 ? 0 : UINT32_MAX >> (nbytes * 8);
	if (morsels_n > 0 && (num & mask) != 0) {
		char bits[11] = "0b";
		for (int k = 7; k >= 0; k--)
			bits[9 - k] = (char)('0' + ((last_val >> k) & 1));
		bits[10] = 0;
		mh_buf_putf(err, "Invalid last symbol 0x%02x ('%c') at offset %zu, decoded as %s.", (unsigned)last_sym,
			    (char)last_sym, nq + morsels_n - 1, bits);
		return -1;
	}
	for (size_t k = 0; k < nbytes; k++) {
		unsigned char hi = (unsigned char)(num >> 24);
		num <<= 8;
		mh_buf_put(out, &hi, 1);
	}
	return 0;
}

/* ------------------------------------------------------------------ pem 4.0.0 */

/* parser::read_until, recopié tel quel : recherche naïve qui repart de zéro après un échec
 * partiel (sans revenir en arrière ni relire le caractère courant). Vrai et (reste, partie lue)
 * si le marqueur est trouvé. */
static bool read_until(const unsigned char *in, size_t n, const char *marker, size_t *rest, size_t *matched)
{
	size_t ml = strlen(marker), index = 0, found = 0;
	while (n - index >= ml - found) {
		if (in[index] == (unsigned char)marker[found])
			found++;
		else
			found = 0;
		index++;
		if (found == ml) {
			*rest = index;
			*matched = index - found;
			return true;
		}
	}
	return false;
}

/* parser::skip_whitespace : espace, tabulation, \n, \r seulement. */
static size_t skip_ws(const unsigned char *in, size_t n, size_t i)
{
	while (i < n && (in[i] == ' ' || in[i] == '\t' || in[i] == '\n' || in[i] == '\r'))
		i++;
	return i;
}

static uint32_t cp_at(const unsigned char *u, size_t n, size_t i, size_t *w)
{
	unsigned char c = u[i];
	size_t k = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
	if (i + k > n)
		k = n - i;
	uint32_t cp = k == 1 ? c : (uint32_t)(c & (k == 2 ? 0x1F : k == 3 ? 0x0F : 0x07));
	for (size_t j = 1; j < k; j++)
		cp = (cp << 6) | (u[i + j] & 0x3Fu);
	*w = k;
	return cp;
}

void mh_pem_free(mh_pem *p)
{
	free(p->tag);
	free(p->der);
	p->tag = nullptr;
	p->der = nullptr;
	p->len = 0;
}

int mh_pem_parse(const char *s, size_t n, mh_pem *p, mh_buf *err)
{
	const unsigned char *u = (const unsigned char *)s;
	p->tag = nullptr;
	p->der = nullptr;
	p->len = 0;
	/* Le Rust ne reçoit que du &str : un texte qui n'est pas de l'UTF-8 n'y arrive jamais. */
	if (!mh_utf8_valid(s, n)) {
		mh_buf_puts(err, "invalid utf-8 value");
		return -1;
	}
	size_t r, m;
	/* parse_begin */
	if (!read_until(u, n, "-----BEGIN ", &r, &m))
		goto framing;
	size_t b0 = r, br;
	if (!read_until(u + b0, n - b0, "-----", &br, &m))
		goto framing;
	size_t blen = m, after = skip_ws(u, n, b0 + br);
	/* parse_payload */
	size_t pr;
	if (!read_until(u + after, n - after, "-----END ", &pr, &m))
		goto framing;
	size_t pay = after, plen = m, e0 = after + pr, er;
	/* parse_end */
	if (!read_until(u + e0, n - e0, "-----", &er, &m))
		goto framing;
	size_t elen = m;
	/* extract_headers_and_data : jusqu'à « \n\n », sinon « \r\n\r\n » */
	size_t hr, hm, data = pay, dlen = plen, hdr = pay, hlen = 0;
	if (read_until(u + pay, plen, "\n\n", &hr, &hm) || read_until(u + pay, plen, "\r\n\r\n", &hr, &hm)) {
		hlen = hm;
		data = pay + hr;
		dlen = plen - hr;
	}
	/* new_from_captures */
	if (!blen) {
		mh_buf_puts(err, "missing BEGIN tag");
		return -1;
	}
	if (!elen) {
		mh_buf_puts(err, "missing END tag");
		return -1;
	}
	if (blen != elen || memcmp(u + b0, u + e0, blen)) {
		mh_buf_puts(err, "mismatching BEGIN (\"");
		mh_buf_put(err, u + b0, blen);
		mh_buf_puts(err, "\") and END (\"");
		mh_buf_put(err, u + e0, elen);
		mh_buf_puts(err, "\") tags");
		return -1;
	}
	/* decode_data : blancs Unicode (char::is_whitespace) retirés, puis base64 */
	mh_buf b64, der;
	mh_buf_init(&b64, 0);
	mh_buf_init(&der, 0);
	for (size_t i = data; i < data + dlen;) {
		size_t w;
		uint32_t cp = cp_at(u, data + dlen, i, &w);
		if (!mh_uni_space(cp))
			mh_buf_put(&b64, u + i, w);
		i += w;
	}
	mh_buf e64;
	mh_buf_init(&e64, 0);
	int rc = mh_buf_failed(&b64) ? -1
				     : mh_b64_std_decode_ex((const unsigned char *)(b64.data ? b64.data : ""), b64.len, &der, &e64);
	if (rc != 0 || mh_buf_failed(&der)) {
		mh_buf_puts(err, "invalid data: ");
		mh_buf_put(err, e64.data ? e64.data : "", e64.len);
		mh_buf_free(&b64);
		mh_buf_free(&der);
		mh_buf_free(&e64);
		return -1;
	}
	mh_buf_free(&b64);
	mh_buf_free(&e64);
	/* HeaderMap::parse : str::lines (« \n », « \r\n » retiré), chaque ligne avec « : » */
	for (size_t i = hdr; i < hdr + hlen;) {
		size_t j = i;
		while (j < hdr + hlen && u[j] != '\n')
			j++;
		size_t l = j - i;
		if (j < hdr + hlen && l > 0 && u[j - 1] == '\r')
			l--;
		if (!memchr(u + i, ':', l)) {
			mh_buf_puts(err, "invalid header: ");
			mh_buf_put(err, u + i, l);
			mh_buf_free(&der);
			return -1;
		}
		i = j + 1;
	}
	p->tag = malloc(blen + 1);
	size_t dl = 0;
	p->der = (unsigned char *)mh_buf_steal(&der, &dl);
	if (!p->der)
		p->der = calloc(1, 1);
	if (!p->tag || !p->der) {
		mh_pem_free(p);
		mh_buf_puts(err, "out of memory");
		return -1;
	}
	memcpy(p->tag, u + b0, blen);
	p->tag[blen] = 0;
	p->len = dl;
	return 0;
framing:
	mh_buf_puts(err, "malformedframing");
	return -1;
}

void mh_pem_encode(const char *tag, const unsigned char *der, size_t n, mh_buf *out)
{
	mh_buf_putf(out, "-----BEGIN %s-----\n", tag);
	size_t el = mh_b64_encoded_len(n);
	char *enc = malloc(el + 4);
	if (!enc) {
		out->failed = true;
		return;
	}
	/* mh_b64_encode n'écrit pas le bourrage ; base64 STANDARD le met (« = » jusqu'au multiple de 4) */
	size_t l = mh_b64_encode(MH_B64_STD, der, n, enc);
	while (l % 4)
		enc[l++] = '=';
	for (size_t i = 0; i < l; i += 64) {
		mh_buf_put(out, enc + i, l - i < 64 ? l - i : 64);
		mh_buf_putc(out, '\n');
	}
	free(enc);
	mh_buf_putf(out, "-----END %s-----\n", tag);
}

bool mh_pem_fingerprint(const char *t, size_t n, char out[100])
{
	mh_pem p;
	mh_buf e;
	mh_buf_init(&e, 0);
	bool ok = mh_pem_parse(t, n, &p, &e) == 0;
	mh_buf_free(&e);
	if (!ok)
		return false;
	unsigned char d[32];
	unsigned int dl = 32;
	ok = EVP_Digest(p.der, p.len, d, &dl, EVP_sha256(), nullptr) == 1;
	for (size_t i = 0; ok && i < 32; i++)
		snprintf(out + 3 * i, 4, i < 31 ? "%02X:" : "%02X", d[i]);
	mh_pem_free(&p);
	return ok;
}
