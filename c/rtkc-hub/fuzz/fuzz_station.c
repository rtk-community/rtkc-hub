/*
 * Fuzzing des entrées de l'API des stations et de l'appairage (station.c) : clé d'idempotence
 * (UUID), dates RFC 3339 (chrono), base64 STANDARD, PEM (crate pem), clé publique et code
 * d'appairage, écriture des dates. Aucune lecture hors limites ni comportement indéfini attendus.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "pem.h"
#include "station.h"

#include "mh_common.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	const char *s = (const char *)data;
	char u[37], fp[100], t[48], code[10];
	(void)mh_uuid_parse(s, size, u);
	int64_t secs;
	int32_t ns;
	if (mh_rfc3339(s, size, &secs, &ns))
		(void)mh_utc_fmt(secs, ns, t);
	if (size >= 8) {
		int64_t v;
		memcpy(&v, data, 8);
		(void)mh_utc_fmt(v, (int32_t)(v & 0x3fffffff), t);
		(void)mh_from_millis(v, &secs, &ns);
	}
	mh_buf b;
	mh_buf_init(&b, 1 << 20);
	(void)mh_b64_std_decode(s, size, &b);
	mh_buf_free(&b);
	(void)mh_pem_fingerprint(s, size, fp);
	unsigned char pk[32];
	(void)mh_pairing_parse_pub(s, size, pk);
	/* code : quatre champs séparés par des octets nuls */
	char *z = malloc(size + 4);
	if (z) {
		memcpy(z, data, size);
		memset(z + size, 0, 4);
		const char *f[4] = {z, "", "", ""};
		size_t k = 1;
		for (size_t i = 0; i < size && k < 4; i++)
			if (!z[i])
				f[k++] = z + i + 1;
		(void)mh_pairing_code(f[0], f[1], f[2], f[3], code);
		free(z);
	}
	return 0;
}
