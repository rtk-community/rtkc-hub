#include "mfa.h"

#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/kdf.h>
#include <openssl/rand.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "b64.h"
#include "text.h"

#include "mh_common.h"

uint32_t mh_totp_code_at(const unsigned char *secret, size_t n, int64_t step)
{
	unsigned char msg[8], h[EVP_MAX_MD_SIZE];
	unsigned int hl = 0;
	uint64_t s = (uint64_t)step;
	for (int i = 7; i >= 0; i--) {
		msg[i] = (unsigned char)(s & 0xff);
		s >>= 8;
	}
	if (!HMAC(EVP_sha1(), secret, (int)n, msg, 8, h, &hl) || hl < 20)
		return UINT32_MAX; /* jamais un code à 6 chiffres */
	size_t off = h[hl - 1] & 0x0f;
	uint32_t bin = ((uint32_t)(h[off] & 0x7f) << 24) | ((uint32_t)h[off + 1] << 16) |
		       ((uint32_t)h[off + 2] << 8) | h[off + 3];
	return bin % 1000000u;
}

bool mh_totp_verify(const unsigned char *secret, size_t n, const char *code, size_t code_len,
		    int64_t now, int64_t last_step, int64_t *step)
{
	/* Blancs Unicode retirés (char::is_whitespace), puis 6 chiffres ASCII exactement. */
	char c[8];
	size_t k = 0;
	for (size_t i = 0; i < code_len;) {
		unsigned char b = (unsigned char)code[i];
		size_t w = b < 0x80 ? 1 : b < 0xe0 ? 2 : b < 0xf0 ? 3 : 4;
		if (w > code_len - i)
			w = code_len - i;
		uint32_t cp = b;
		if (w > 1) {
			cp = b & (0xff >> (w + 1));
			for (size_t j = 1; j < w; j++)
				cp = (cp << 6) | ((unsigned char)code[i + j] & 0x3f);
		}
		if (!mh_uni_space(cp)) {
			if (w != 1 || b < '0' || b > '9' || k >= MH_TOTP_DIGITS)
				return false;
			c[k++] = (char)b;
		}
		i += w;
	}
	if (k != MH_TOTP_DIGITS)
		return false;
	uint32_t want = 0;
	for (size_t i = 0; i < k; i++)
		want = want * 10 + (uint32_t)(c[i] - '0');
	/* div_euclid : arrondi vers −∞ */
	int64_t t = now / MH_TOTP_STEP_S - ((now % MH_TOTP_STEP_S) < 0 ? 1 : 0);
	bool found = false;
	for (int64_t s = t - 1; s <= t + 1; s++) {
		bool ok = s > last_step && mh_totp_code_at(secret, n, s) == want;
		if (ok && !found) {
			found = true;
			*step = s;
		}
	}
	return found;
}

static int derive_key(const char *jwt_secret, unsigned char key[32])
{
	EVP_PKEY_CTX *p = EVP_PKEY_CTX_new_id(EVP_PKEY_HKDF, nullptr);
	size_t kl = 32;
	int ok = p && EVP_PKEY_derive_init(p) > 0 && EVP_PKEY_CTX_set_hkdf_md(p, EVP_sha256()) > 0 &&
		 EVP_PKEY_CTX_set1_hkdf_salt(p, (const unsigned char *)"rtkc-hub-totp", sizeof "rtkc-hub-totp" - 1) > 0 &&
		 EVP_PKEY_CTX_set1_hkdf_key(p, (const unsigned char *)jwt_secret,
					    (int)strlen(jwt_secret)) > 0 &&
		 EVP_PKEY_CTX_add1_hkdf_info(p, (const unsigned char *)"v1", 2) > 0 &&
		 EVP_PKEY_derive(p, key, &kl) > 0 && kl == 32;
	EVP_PKEY_CTX_free(p);
	return ok ? 0 : -1;
}

int mh_mfa_open(const char *jwt_secret, const char *sealed, unsigned char *out, size_t cap,
		size_t *len)
{
	if (strncmp(sealed, "v1:", 3) != 0)
		return -1;
	unsigned char raw[512], key[32];
	size_t rl = 0;
	/* base64 STANDARD de Rust : bourrage « = » exigé et canonique. */
	const char *b = sealed + 3;
	size_t bl = strlen(b), pad = 0;
	if (bl % 4 != 0)
		return -1;
	while (pad < 2 && bl > pad && b[bl - 1 - pad] == '=')
		pad++;
	if ((pad == 1 && (bl - 1) % 4 != 3) || (pad == 2 && (bl - 2) % 4 != 2) ||
	    memchr(b, '=', bl - pad))
		return -1;
	if (mh_b64_decode(MH_B64_STD, b, bl - pad, raw, sizeof raw, &rl) != 0 || rl < 12 + 16 ||
	    rl - 28 > cap)
		return -1;
	if (derive_key(jwt_secret, key) != 0)
		return -1;
	int rc = -1, ol = 0, fl = 0;
	EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
	size_t cl = rl - 12 - 16;
	if (c && EVP_DecryptInit_ex(c, EVP_chacha20_poly1305(), nullptr, nullptr, nullptr) == 1 &&
	    EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_SET_IVLEN, 12, nullptr) == 1 &&
	    EVP_DecryptInit_ex(c, nullptr, nullptr, key, raw) == 1 &&
	    EVP_DecryptUpdate(c, out, &ol, raw + 12, (int)cl) == 1 &&
	    EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_SET_TAG, 16, raw + 12 + cl) == 1 &&
	    EVP_DecryptFinal_ex(c, out + ol, &fl) == 1) {
		*len = (size_t)ol + (size_t)fl;
		rc = 0;
	}
	EVP_CIPHER_CTX_free(c);
	mh_wipe(key, sizeof key);
	return rc;
}

char *mh_mfa_seal(const char *jwt_secret, const unsigned char *secret, size_t n)
{
	unsigned char key[32], buf[12 + 256 + 16];
	if (n > 256 || derive_key(jwt_secret, key) != 0 || RAND_bytes(buf, 12) != 1)
		return nullptr;
	int ol = 0, fl = 0;
	char *res = nullptr;
	EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
	if (c && EVP_EncryptInit_ex(c, EVP_chacha20_poly1305(), nullptr, nullptr, nullptr) == 1 &&
	    EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_SET_IVLEN, 12, nullptr) == 1 &&
	    EVP_EncryptInit_ex(c, nullptr, nullptr, key, buf) == 1 &&
	    EVP_EncryptUpdate(c, buf + 12, &ol, secret, (int)n) == 1 &&
	    EVP_EncryptFinal_ex(c, buf + 12 + ol, &fl) == 1 &&
	    EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_GET_TAG, 16, buf + 12 + ol + fl) == 1) {
		size_t total = 12 + (size_t)ol + (size_t)fl + 16;
		res = malloc(3 + mh_b64_encoded_len(total) + 4);
		if (res) {
			memcpy(res, "v1:", 3);
			size_t w = mh_b64_encode(MH_B64_STD, buf, total, res + 3);
			while (w % 4)
				res[3 + w++] = '=';
			res[3 + w] = '\0';
		}
	}
	EVP_CIPHER_CTX_free(c);
	mh_wipe(key, sizeof key);
	mh_wipe(buf, sizeof buf);
	return res;
}

int mh_recovery_codes(char codes[MH_RECOVERY_CODES][12])
{
	static const char A[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
	for (int i = 0; i < MH_RECOVERY_CODES; i++) {
		unsigned char b[10];
		if (RAND_bytes(b, sizeof b) != 1)
			return -1;
		for (int k = 0, o = 0; k < 10; k++) {
			if (k == 5)
				codes[i][o++] = '-';
			codes[i][o++] = A[b[k] % 32];
		}
		codes[i][11] = '\0';
	}
	return 0;
}

void mh_normalize_recovery(const char *s, size_t n, mh_buf *out)
{
	for (size_t i = 0; i < n; i++) {
		char c = s[i];
		if ((c >= 'a' && c <= 'z'))
			mh_buf_putc(out, (char)(c - 32));
		else if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))
			mh_buf_putc(out, c);
	}
}

/* mfa::base32 (RFC 4648 sans remplissage). */
void mh_base32(const unsigned char *b, size_t n, mh_buf *out)
{
	static const char B32[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";
	uint32_t buf = 0, bits = 0;
	for (size_t i = 0; i < n; i++) {
		buf = (buf << 8) | b[i];
		bits += 8;
		while (bits >= 5) {
			mh_buf_putc(out, B32[(buf >> (bits - 5)) & 31]);
			bits -= 5;
		}
	}
	if (bits > 0)
		mh_buf_putc(out, B32[(buf << (5 - bits)) & 31]);
}

/* mfa::pct : tout sauf A-Z a-z 0-9 - . _ ~ en %XX majuscules. */
static void pct(const char *s, size_t n, mh_buf *out)
{
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' ||
		    c == '.' || c == '_' || c == '~')
			mh_buf_putc(out, (char)c);
		else
			mh_buf_putf(out, "%%%02X", c);
	}
}

void mh_otpauth_uri(const char *issuer, size_t il, const char *account, size_t al,
		    const unsigned char *secret, size_t sl, mh_buf *out)
{
	mh_buf_puts(out, "otpauth://totp/");
	pct(issuer, il, out);
	mh_buf_putc(out, ':');
	pct(account, al, out);
	mh_buf_puts(out, "?secret=");
	mh_base32(secret, sl, out);
	mh_buf_puts(out, "&issuer=");
	pct(issuer, il, out);
	mh_buf_putf(out, "&algorithm=SHA1&digits=%d&period=%d", MH_TOTP_DIGITS, MH_TOTP_STEP_S);
}

int mh_new_secret(unsigned char out[20])
{
	return RAND_bytes(out, 20) == 1 ? 0 : -1;
}
