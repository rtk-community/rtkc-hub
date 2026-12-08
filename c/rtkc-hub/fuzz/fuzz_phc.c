/*
 * Fuzzing des chaînes PHC argon2 (lues en base). Coût borné (m × t ≤ 256) pour garder le rythme ;
 * la lecture de la chaîne, elle, est entièrement parcourue avant la borne.
 */
#include "mh_auth.h"

#include <stdlib.h>
#include <string.h>

#include "mh_common.h"

int LLVMFuzzerTestOneInput(const unsigned char *d, size_t n)
{
	char *s = calloc(1, n ? n : 1);
	if (!s)
		return 0;
	if (n)
		memcpy(s, d, n);
	/* Propriété : une chaîne qui ne commence pas par « $ » n'est jamais une empreinte valable. */
	if (mh_password_verify("pw", 2, s, n, 256) && (n == 0 || d[0] != '$'))
		abort();
	free(s);
	return 0;
}
