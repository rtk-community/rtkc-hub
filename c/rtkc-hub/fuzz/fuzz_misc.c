/*
 * Fuzzing des petites lectures : jetons de station, empreinte des jetons de réinitialisation,
 * rôles, adresses, base64 stricte (deux alphabets), et aller-retour émission → lecture d'un JWT
 * avec un nom quelconque (octets nuls, UTF-8 invalide compris).
 */
#include "b64.h"
#include "mh_auth.h"

#include <stdlib.h>
#include <string.h>

#include "mh_common.h"

int LLVMFuzzerTestOneInput(const unsigned char *d, size_t n)
{
	char *s = malloc(n ? n : 1);
	if (n)
		memcpy(s, d, n);
	const char *id, *sec;
	if (mh_station_token_parse(s, n, &id, &sec) && (id != s + 4 || sec != s + 17))
		abort();
	char h[65];
	if (mh_reset_token_hash(s, n, h) != 0 || strlen(h) != 64)
		abort();
	mh_role role = mh_role_parse(s, n);
	if (role != MH_ROLE_NONE && !mh_role_str(role))
		abort();
	volatile bool sink = false; /* résultat gardé (NODISCARD) sans effet sur la recherche */
	if (n >= 16)
		sink = mh_is_private_ip(d, 16);
	if (n >= 4)
		sink = mh_is_private_ip(d, 4);
	(void)sink;
	unsigned char out[96];
	size_t ol;
	for (int a = 0; a < 2; a++) {
		mh_b64_alphabet al = a ? MH_B64_URL : MH_B64_STD;
		if (mh_b64_decode(al, s, n, out, sizeof out, &ol) == 0) {
			/* propriété : ce qui se décode se réencode à l'identique (forme canonique) */
			char back[160];
			if (mh_b64_encode(al, out, ol, back) != n || memcmp(back, s, n) != 0)
				abort();
		}
	}
	char *t = mh_jwt_issue("k", 1, (int64_t)n, s, n, MH_ROLE_VIEWER, 1900000000u, n % 2, -7);
	mh_claims c;
	if (!t)
		abort();
	bool ok = mh_jwt_check("k", 1, t, strlen(t), 1800000000u, &c);
	/* un nom en UTF-8 valide doit revenir intact ; invalide, jansson refuse (comme serde) */
	if (ok) {
		if (c.name_len != n || memcmp(c.name, s, n) != 0)
			abort();
		mh_claims_free(&c);
	}
	free(t);
	free(s);
	return 0;
}
