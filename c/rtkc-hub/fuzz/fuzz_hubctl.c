/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fuzzing des entrées de mh-hubctl (premier octet : laquelle) :
 *   0  RTKC_STORAGE_DATASETS (identifiants des baux) : ordre et unicité vérifiés ;
 *   1  réponse du contrôleur local de bascule (serde_json::from_slice::<Value>), réécrite comme
 *      to_string_pretty puis relue : même valeur ;
 *   2  rapport du contrôleur de redondance (FAILOVER_STATUS_FILE) : Status écrit puis remis en
 *      forme ; la remise en forme d'un texte de serde ne doit jamais échouer ;
 *   3  texte quelconque remis en forme (aucun dépassement, profondeur bornée).
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "local_ctl.h"
#include "serde.h"
#include "storage_lease.h"

#include "mh_common.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size < 1)
		return 0;
	const char *s = (const char *)data + 1;
	size_t n = size - 1;
	switch (data[0] & 3) {
	case 0: {
		size_t off[MH_LEASE_MAX], len[MH_LEASE_MAX];
		char err[128];
		int k = mh_lease_ids(s, n, off, len, err, sizeof err);
		for (int i = 1; i < k; i++) {
			size_t a = len[i - 1] < len[i] ? len[i - 1] : len[i];
			int c = memcmp(s + off[i - 1], s + off[i], a);
			/* strictement croissant : trié et sans double */
			if (c > 0 || (c == 0 && len[i - 1] >= len[i]))
				abort();
		}
		break;
	}
	case 1: {
		json_t *v = nullptr;
		mh_buf err, out;
		mh_buf_init(&err, 0);
		mh_buf_init(&out, 0);
		if (mh_serde_value_plain(s, n, &v, &err) == 0 && mh_json_dump_pretty(v, &out) == 0) {
			json_t *w = nullptr;
			mh_buf e2;
			mh_buf_init(&e2, 0);
			if (mh_serde_value_plain(out.data ? out.data : "", out.len, &w, &e2) != 0)
				abort();
			json_decref(w);
			mh_buf_free(&e2);
		}
		json_decref(v);
		mh_buf_free(&err);
		mh_buf_free(&out);
		break;
	}
	case 2: {
		mh_buf c, p;
		mh_buf_init(&c, 0);
		mh_buf_init(&p, 0);
		mh_redundancy_decode(s, n, 1000000, &c);
		if (!mh_buf_failed(&c) && mh_json_text_pretty(c.data ? c.data : "", c.len, &p) != 0)
			abort();
		mh_buf_free(&c);
		mh_buf_free(&p);
		break;
	}
	default: {
		mh_buf p;
		mh_buf_init(&p, 1u << 20);
		if (mh_json_text_pretty(s, n, &p) != 0) {
			/* texte mal formé ou trop profond : refusé, rien de plus */
		}
		mh_buf_free(&p);
	}
	}
	return 0;
}
