/*
 * Cible libFuzzer : JSON relu comme serde_json (mh_json_parse_serde) puis écrit comme
 * serde_json::to_string (mh_json_dump). Le hub relit ainsi le JSON rendu par PostgreSQL.
 * Propriétés : jamais de plantage ; une valeur écrite se relit et sa réécriture se relit ; la
 * sortie est de l'UTF-8 valide. (Pas de point fixe exigé : comme serde_json sans float_roundtrip,
 * la relecture d'un réel à 17 chiffres n'est pas toujours exacte ; c'est voulu, c'est le Rust.)
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "http.h"
#include "json.h"

#include "mh_common.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	json_t *v = mh_json_parse_serde((const char *)data, size);
	if (!v)
		return 0;
	mh_buf a, b;
	mh_buf_init(&a, 0);
	mh_buf_init(&b, 0);
	if (mh_json_dump(v, &a) == 0) {
		if (!mh_utf8_valid(a.data, a.len))
			abort();
		json_t *w = mh_json_parse_serde(a.data, a.len);
		if (!w || mh_json_dump(w, &b) != 0 || !mh_utf8_valid(b.data, b.len))
			abort();
		json_decref(w);
	}
	mh_buf_free(&a);
	mh_buf_free(&b);
	json_decref(v);
	return 0;
}
