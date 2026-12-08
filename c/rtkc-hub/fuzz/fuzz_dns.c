/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fuzzing des entrées des accès DNS (dns.c) : texte scellé lu en base (coffre : version, base64
 * avec bourrage, longueur, étiquette), réponses du fournisseur relues comme serde_json (résultat
 * Cloudflare, champs des identifiants), zone. Un texte scellé par mh_dns_seal doit se rouvrir.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "dns.h"
#include "json.h"

#include "mh_common.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	const char *s = (const char *)data;
	mh_buf o;
	mh_buf_init(&o, 0);
	/* coffre : tout texte est refusé ou ouvert, sans lecture hors limites */
	if (mh_dns_open("racine-fuzz", "dns_x:cloudflare:exemple.org", s, size, &o) == 0 && o.len + 28 > size)
		abort();
	mh_buf_reset(&o);
	/* aller-retour : le secret quelconque revient intact */
	mh_buf sealed;
	mh_buf_init(&sealed, 0);
	if (size <= 4096) {
		if (mh_dns_seal("racine-fuzz", "id:ovh:z.org", data, size, &sealed) != 0 ||
		    mh_dns_open("racine-fuzz", "id:ovh:z.org", sealed.data, sealed.len, &o) != 0 || o.len != size ||
		    (size && memcmp(o.data, data, size) != 0))
			abort();
		mh_buf_reset(&o);
		if (sealed.len > 4 && mh_dns_open("racine-fuzz", "id:ovh:z.orh", sealed.data, sealed.len, &o) == 0)
			abort();
	}
	mh_buf_free(&sealed);
	mh_buf_free(&o);
	/* réponse du fournisseur */
	json_t *v = mh_json_parse_serde(s, size);
	if (v) {
		const char *e = mh_dns_cloudflare_result(v, "exemple.org");
		if (e && strcmp(e, "invalid_response") && strcmp(e, "zone_not_verified"))
			abort();
		const char *f = mh_dns_field(v, "api_token");
		if (f)
			for (const char *p = f; *p; p++)
				if ((unsigned char)*p < 0x21 || (unsigned char)*p > 0x7e)
					abort();
		json_decref(v);
	}
	if (mh_dns_valid_zone(s, size) && (memchr(s, '/', size) || memchr(s, 'A', size)))
		abort();
	return 0;
}
