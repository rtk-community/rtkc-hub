/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
#include "jeton_rapide.h"

#include <argon2.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "b64.h"

static const char DEBUT[] = "$argon2id$v=19$m=19456,t=2,p=1,data=";
enum { N_SOMME = 32, N_B64 = 43, N_DEBUT = sizeof DEBUT - 1 };

/* SHA-256 du jeton, précédé de son usage. */
static int somme(const char *secret, size_t n, unsigned char out[N_SOMME])
{
	static const char USAGE[] = "rtkc-hub jeton v1";
	EVP_MD_CTX *m = EVP_MD_CTX_new();
	unsigned l = 0;
	bool ok = m && EVP_DigestInit_ex(m, EVP_sha256(), nullptr) == 1 && EVP_DigestUpdate(m, USAGE, sizeof USAGE) == 1 &&
		  EVP_DigestUpdate(m, secret, n) == 1 && EVP_DigestFinal_ex(m, out, &l) == 1 && l == N_SOMME;
	EVP_MD_CTX_free(m);
	return ok ? 0 : -1;
}

int mh_jeton_empreinte(const char *secret, size_t n, char out[MH_PHC_MAX])
{
	unsigned char s[N_SOMME], sel[16], h[32];
	if (n > UINT32_MAX || somme(secret, n, s) != 0 || RAND_bytes(sel, sizeof sel) != 1)
		return -1;
	argon2_context x = {.out = h,
			    .outlen = sizeof h,
			    .pwd = (uint8_t *)(uintptr_t)secret,
			    .pwdlen = (uint32_t)n,
			    .salt = sel,
			    .saltlen = sizeof sel,
			    .ad = s,
			    .adlen = sizeof s,
			    .t_cost = 2,
			    .m_cost = 19456,
			    .lanes = 1,
			    .threads = 1,
			    .version = ARGON2_VERSION_13,
			    .flags = ARGON2_DEFAULT_FLAGS};
	int rc = argon2_ctx(&x, Argon2_id);
	char sb[N_B64 + 2], selb[32], hb[N_B64 + 2];
	mh_b64_encode(MH_B64_STD, s, sizeof s, sb);
	mh_b64_encode(MH_B64_STD, sel, sizeof sel, selb);
	mh_b64_encode(MH_B64_STD, h, sizeof h, hb);
	OPENSSL_cleanse(h, sizeof h);
	if (rc != ARGON2_OK)
		return -1;
	int l = snprintf(out, MH_PHC_MAX, "%s%s$%s$%s", DEBUT, sb, selb, hb);
	return l > 0 && l < MH_PHC_MAX ? 0 : -1;
}

mh_jeton_verdict mh_jeton_verifier(const char *secret, size_t n, const char *empreinte, size_t len)
{
	if (len <= N_DEBUT + N_B64 || memcmp(empreinte, DEBUT, N_DEBUT) != 0 || empreinte[N_DEBUT + N_B64] != '$')
		return mh_password_verify(secret, n, empreinte, len, 0) ? MH_JETON_BON_ANCIEN : MH_JETON_FAUX;
	unsigned char attendu[N_SOMME], s[N_SOMME];
	size_t l = 0;
	bool ok = mh_b64_decode(MH_B64_STD, empreinte + N_DEBUT, N_B64, attendu, sizeof attendu, &l) == 0 && l == sizeof attendu &&
		  somme(secret, n, s) == 0 && CRYPTO_memcmp(s, attendu, sizeof s) == 0;
	return ok ? MH_JETON_BON : MH_JETON_FAUX;
}
