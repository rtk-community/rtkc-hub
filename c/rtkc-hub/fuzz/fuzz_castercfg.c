/*
 * Cible libFuzzer : fonctions pures de castercfg.c sur des textes venus de la base (préfixes de
 * la blocklist, lignes STR enregistrées, mots de passe de source.auth) et de l'API du caster.
 * Octet 0 : fonction. Propriétés : jamais de plantage ; un préfixe normalisé se renormalise à
 * l'identique ; mark_no_near laisse au moins 19 champs ; une empreinte SHA-512 crypt fait
 * 3 + 16 + 1 + 86 caractères.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "castercfg.h"

#include "mh_common.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size == 0 || size > 4096)
		return 0;
	const char *s = (const char *)data + 1;
	size_t n = size - 1;
	mh_buf a, b;
	mh_buf_init(&a, 0);
	mh_buf_init(&b, 0);
	switch (data[0] % 4) {
	case 0:
		if (mh_normalize_prefix(s, n, &a)) {
			if (!mh_normalize_prefix(a.data, a.len, &b) || a.len != b.len || memcmp(a.data, b.data, a.len))
				abort();
			/* prefix_contains : l'adresse du réseau est dans son propre préfixe. */
			const char *sl = memchr(a.data, '/', a.len);
			size_t nl = sl ? (size_t)(sl - a.data) : a.len;
			if (!mh_prefix_contains(a.data, a.len, a.data, nl))
				abort();
		}
		/* et sur une entrée quelconque coupée en deux : jamais de plantage */
		if (n > 1)
			(void)!mh_prefix_contains(s, n / 2, s + n / 2, n - n / 2);
		break;
	case 1:
		mh_mark_ssr(s, n, &a);
		break;
	case 2: {
		mh_mark_no_near(s, n, &a);
		size_t k = 1;
		for (size_t i = 0; i < a.len; i++)
			k += a.data[i] == ';';
		if (!mh_buf_failed(&a) && k < 19)
			abort();
		break;
	}
	default: {
		if (n > 200 || memchr(s, 0, n))
			break;
		char *t = strndup(s, n);
		if (!t)
			break;
		mh_auth_secret(true, "k", "u", t, &a);
		if (a.len >= 3 && !memcmp(a.data, "$6$", 3) && strncmp(t, "$6$", 3) != 0 &&
		    memchr(t, ';', n) == nullptr && a.len != 106)
			abort();
		free(t);
	}
	}
	mh_buf_free(&a);
	mh_buf_free(&b);
	return 0;
}
