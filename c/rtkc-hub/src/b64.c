/*
 * Base64 sans bourrage, stricte (forme canonique exigée), pour les deux alphabets dont le hub a
 * besoin :
 *   - MH_B64_STD : alphabet standard « A-Za-z0-9+/ », celui des chaînes PHC d'argon2 (crate
 *     base64ct, Base64Unpadded) ;
 *   - MH_B64_URL : alphabet « A-Za-z0-9-_ », celui des JWT (crate base64, URL_SAFE_NO_PAD).
 * Les deux crates Rust refusent : le caractère « = », une longueur ≡ 1 (mod 4), un caractère hors
 * alphabet, et des bits de fin non nuls (forme non canonique). On refuse exactement la même chose.
 */
#include "b64.h"

#include "mh_common.h"

static const char ALPHA_STD[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static const char ALPHA_URL[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

static int val(mh_b64_alphabet a, unsigned char c)
{
	if (c >= 'A' && c <= 'Z')
		return c - 'A';
	if (c >= 'a' && c <= 'z')
		return c - 'a' + 26;
	if (c >= '0' && c <= '9')
		return c - '0' + 52;
	if (a == MH_B64_STD) {
		if (c == '+')
			return 62;
		if (c == '/')
			return 63;
	} else {
		if (c == '-')
			return 62;
		if (c == '_')
			return 63;
	}
	return -1;
}

size_t mh_b64_encoded_len(size_t n)
{
	return (n / 3) * 4 + ((n % 3) ? (n % 3) + 1 : 0);
}

size_t mh_b64_encode(mh_b64_alphabet a, const unsigned char *src, size_t n, char *dst)
{
	const char *al = (a == MH_B64_STD) ? ALPHA_STD : ALPHA_URL;
	size_t o = 0, i = 0;
	for (; i + 3 <= n; i += 3) {
		unsigned v = ((unsigned)src[i] << 16) | ((unsigned)src[i + 1] << 8) | src[i + 2];
		dst[o++] = al[(v >> 18) & 63];
		dst[o++] = al[(v >> 12) & 63];
		dst[o++] = al[(v >> 6) & 63];
		dst[o++] = al[v & 63];
	}
	if (n - i == 1) {
		unsigned v = (unsigned)src[i] << 16;
		dst[o++] = al[(v >> 18) & 63];
		dst[o++] = al[(v >> 12) & 63];
	} else if (n - i == 2) {
		unsigned v = ((unsigned)src[i] << 16) | ((unsigned)src[i + 1] << 8);
		dst[o++] = al[(v >> 18) & 63];
		dst[o++] = al[(v >> 12) & 63];
		dst[o++] = al[(v >> 6) & 63];
	}
	dst[o] = '\0';
	return o;
}

int mh_b64_decode(mh_b64_alphabet a, const char *src, size_t n, unsigned char *dst, size_t cap,
		  size_t *out_len)
{
	size_t rem = n % 4;
	if (rem == 1)
		return -1;
	size_t need = (n / 4) * 3 + (rem ? rem - 1 : 0);
	if (need > cap)
		return -1;
	size_t o = 0, i = 0;
	for (; i + 4 <= n; i += 4) {
		int v0 = val(a, (unsigned char)src[i]), v1 = val(a, (unsigned char)src[i + 1]);
		int v2 = val(a, (unsigned char)src[i + 2]), v3 = val(a, (unsigned char)src[i + 3]);
		if (v0 < 0 || v1 < 0 || v2 < 0 || v3 < 0)
			return -1;
		unsigned v = ((unsigned)v0 << 18) | ((unsigned)v1 << 12) | ((unsigned)v2 << 6) | (unsigned)v3;
		dst[o++] = (unsigned char)(v >> 16);
		dst[o++] = (unsigned char)(v >> 8);
		dst[o++] = (unsigned char)v;
	}
	if (rem >= 2) {
		int v0 = val(a, (unsigned char)src[i]), v1 = val(a, (unsigned char)src[i + 1]);
		int v2 = rem == 3 ? val(a, (unsigned char)src[i + 2]) : 0;
		if (v0 < 0 || v1 < 0 || v2 < 0)
			return -1;
		unsigned v = ((unsigned)v0 << 18) | ((unsigned)v1 << 12) | ((unsigned)v2 << 6);
		/* Forme canonique : les bits qui ne tombent dans aucun octet doivent être nuls. */
		if (rem == 2 && (v & 0xFFFFu) != 0)
			return -1;
		if (rem == 3 && (v & 0xFFu) != 0)
			return -1;
		dst[o++] = (unsigned char)(v >> 16);
		if (rem == 3)
			dst[o++] = (unsigned char)(v >> 8);
	}
	*out_len = o;
	return 0;
}
