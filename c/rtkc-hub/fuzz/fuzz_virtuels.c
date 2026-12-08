/*
 * Cible libFuzzer : réponse de GET /adm/api/v1/virtual lue par le hub C (virtuels.c, propre au C).
 * Le premier octet choisit le statut HTTP (200, 404, autre) ; le reste est le corps.
 * Propriétés : jamais de plantage ; en cas de succès, listes bornées, totaux au moins égaux aux
 * listes, textes en UTF-8 valide sans octet nul (écrits tels quels dans une colonne jsonb).
 */
#include <stdint.h>
#include <stdlib.h>

#include "http.h"
#include "json.h"
#include "virtuels.h"

#include "mh_common.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size == 0)
		return 0;
	static const int STATUS[4] = {200, 404, 401, 500};
	json_t *d;
	mh_virt_state st = mh_virt_snapshot(data[0] < 252, STATUS[data[0] % 4], (const char *)data + 1, size - 1,
					    "2026-12-02T16:40:12.338Z", &d);
	if (!d)
		return 0;
	if (st == MH_VIRT_OK) {
		static const struct {
			const char *k, *t;
			size_t max;
		} L[3] = {{"mountpoints", "mountpoints_total", MH_VIRT_MAX_MP},
			  {"rovers", "rovers_total", MH_VIRT_MAX_ROVERS},
			  {"bases", "bases_total", MH_VIRT_MAX_BASES}};
		for (int i = 0; i < 3; i++) {
			size_t n = json_array_size(json_object_get(d, L[i].k));
			json_int_t t = json_integer_value(json_object_get(d, L[i].t));
			if (n > L[i].max || t < (json_int_t)n)
				abort();
		}
	}
	mh_buf b;
	mh_buf_init(&b, 0);
	if (mh_json_dump(d, &b) != 0 || mh_buf_failed(&b) || !mh_utf8_valid(b.data, b.len))
		abort();
	/* relu sans JSON_ALLOW_NUL : jansson refuse alors tout \u0000, comme jsonb */
	json_error_t e;
	json_t *back = json_loadb(b.data, b.len, 0, &e);
	if (!back)
		abort();
	json_decref(back);
	mh_buf_free(&b);
	json_decref(d);
	return 0;
}
