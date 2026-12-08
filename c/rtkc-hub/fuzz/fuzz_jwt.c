/*
 * Fuzzing des jetons JWT (entrée réseau : en-tête Authorization, cookie, ?token=).
 * Octet 0 pair : le reste est le jeton tel quel. Impair : « en-tête JSON \0 charge utile JSON »,
 * que l'on encode et signe avec le secret de fuzzing, pour que le fuzzer atteigne la lecture JSON
 * (sinon presque tout s'arrête à la signature). tools/compare.py rejoue ce corpus contre le Rust.
 */
#include "b64.h"
#include "mh_auth.h"

#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <stdlib.h>
#include <string.h>

#include "mh_common.h"

static const char SECRET[] = "secret-de-fuzzing-0123456789abcdef";

int LLVMFuzzerTestOneInput(const unsigned char *d, size_t n)
{
	if (n == 0)
		return 0;
	char *tok;
	size_t tl;
	if (d[0] % 2 == 0) {
		tl = n - 1;
		tok = malloc(tl + 1);
		memcpy(tok, d + 1, tl);
	} else {
		const unsigned char *hdr = d + 1, *z = memchr(d + 1, 0, n - 1);
		size_t hl = z ? (size_t)(z - hdr) : n - 1;
		const unsigned char *pl = z ? z + 1 : d + n;
		size_t pln = z ? n - 1 - hl - 1 : 0;
		tok = malloc(mh_b64_encoded_len(hl) + mh_b64_encoded_len(pln) + 48);
		size_t o = mh_b64_encode(MH_B64_URL, hdr, hl, tok);
		tok[o++] = '.';
		o += mh_b64_encode(MH_B64_URL, pl, pln, tok + o);
		unsigned char mac[32];
		unsigned int ml = 0;
		HMAC(EVP_sha256(), SECRET, (int)(sizeof SECRET - 1), (unsigned char *)tok, o, mac, &ml);
		tok[o++] = '.';
		o += mh_b64_encode(MH_B64_URL, mac, ml, tok + o);
		tl = o;
	}
	mh_claims c;
	if (mh_jwt_check(SECRET, sizeof SECRET - 1, tok, tl, 1800000000u, &c)) {
		/* propriété : un jeton accepté se réémet et se relit à l'identique */
		char *again = mh_jwt_issue(SECRET, sizeof SECRET - 1, c.sub, c.name, c.name_len, c.role,
					   c.exp, c.has_gen, c.gen);
		mh_claims c2;
		if (!again || !mh_jwt_check(SECRET, sizeof SECRET - 1, again, strlen(again), 1800000000u, &c2))
			abort();
		if (c2.sub != c.sub || c2.name_len != c.name_len || memcmp(c2.name, c.name, c.name_len) ||
		    c2.role != c.role || c2.exp != c.exp || c2.has_gen != c.has_gen || c2.gen != c.gen)
			abort();
		mh_claims_free(&c2);
		free(again);
		mh_claims_free(&c);
	}
	free(tok);
	return 0;
}
