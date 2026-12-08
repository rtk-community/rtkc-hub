/*
 * Cible libFuzzer : lecture d'un corps JSON dans une structure (src/serde.c), comme l'extracteur
 * Json d'axum : chaînes, entiers, booléens, champs facultatifs, forme liste, champs inconnus ;
 * puis une structure riche (réels, i32, listes de textes, valeur JSON libre, sous-structures).
 * Propriétés : jamais de plantage ; en cas de succès, les champs obligatoires sont présents et
 * les chaînes sont de l'UTF-8 valide ; en cas d'échec, un message non vide avec sa position.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "http.h"
#include "serde.h"

#include "mh_common.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

/* « at line » dans le message (qui peut contenir un octet nul : clé inconnue \u0000). */
static bool has_pos(const mh_buf *e)
{
	for (size_t i = 0; e->data && i + 9 <= e->len; i++)
		if (!memcmp(e->data + i, " at line ", 9))
			return true;
	return false;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	char *b = malloc(size ? size : 1);
	if (!b)
		return 0;
	if (size)
		memcpy(b, data, size);
	mh_field f[5] = {{.name = "username", .type = MH_T_STR},
			 {.name = "password", .type = MH_T_STR},
			 {.name = "totp", .type = MH_T_OPT_STR, .dflt = true},
			 {.name = "n", .type = MH_T_OPT_I64, .dflt = true},
			 {.name = "b", .type = MH_T_OPT_BOOL, .dflt = true}};
	mh_buf err;
	mh_buf_init(&err, 0);
	{
		/* Body<Value> (télémétrie) et f64 obligatoire (inscription). */
		json_t *v = nullptr;
		if (mh_serde_value(b, size, &v, &err) == 0 && !v)
			abort();
		json_decref(v);
		/* transform::Rules : deny_unknown_fields, [f64; 3], BTreeSet<u16>, BTreeMap<u16, u32>. */
		mh_field ct[3] = {{.name = "interval_s", .type = MH_T_U32, .dflt = true},
				  {.name = "system_id", .type = MH_T_U8, .dflt = true},
				  {.name = "height_indicator", .type = MH_T_OPT_U8, .dflt = true}};
		mh_field ru[4] = {{.name = "rewrite_position", .type = MH_T_OPT_F64X3, .dflt = true},
				  {.name = "keep_types", .type = MH_T_U16SET, .dflt = true},
				  {.name = "min_interval_s", .type = MH_T_U16U32MAP, .dflt = true},
				  {.name = "coordinate_transformation", .type = MH_T_OPT_STRUCT, .dflt = true,
				   .deny = true, .sub = ct, .nsub = 3, .sub_name = "CT"}};
		mh_field top[1] = {{.name = "rules", .type = MH_T_STRUCT, .deny = true, .sub = ru, .nsub = 4,
				    .sub_name = "Rules"}};
		if (mh_serde_struct(b, size, "NewTransform", top, 1, &err) == 0) {
			if (ru[0].present && json_array_size(ru[0].j) != 3)
				abort();
			mh_fields_free(top, 1);
		}
		mh_field r[3] = {{.name = "mountpoint", .type = MH_T_STR}, {.name = "lat", .type = MH_T_F64},
				 {.name = "lon", .type = MH_T_F64}};
		if (mh_serde_struct(b, size, "Register", r, 3, &err) == 0) {
			if (!r[1].present || !r[2].present)
				abort();
			mh_fields_free(r, 3);
		}
	}
	if (mh_serde_struct(b, size, "Login", f, 5, &err) == 0) {
		if (!f[0].present || !f[1].present || err.len != 0)
			abort();
		for (int k = 0; k < 3; k++)
			if (f[k].present && !mh_utf8_valid(f[k].s, f[k].len))
				abort();
		mh_fields_free(f, 5);
	} else if (err.len == 0 || !has_pos(&err)) {
		abort();
	}
	/* Structure riche (BulkBody/UpdateBase) : mêmes propriétés. */
	mh_field set[2] = {{.name = "qc_enabled", .type = MH_T_OPT_BOOL}, {.name = "x", .type = MH_T_OPT_F64}};
	mh_field q[2] = {{.name = "state", .type = MH_T_OPT_STR}, {.name = "limit", .type = MH_T_OPT_I64}};
	mh_field g[6] = {{.name = "mountpoints", .type = MH_T_OPT_STRVEC},
			 {.name = "filter", .type = MH_T_OPT_STRUCT, .sub = q, .nsub = 2, .sub_name = "ListQuery"},
			 {.name = "set", .type = MH_T_STRUCT, .sub = set, .nsub = 2, .sub_name = "BulkSet"},
			 {.name = "port", .type = MH_T_OPT_I32},
			 {.name = "lat", .type = MH_T_OPT_F64},
			 {.name = "decipede", .type = MH_T_OPT_VALUE}};
	if (mh_serde_struct(b, size, "BulkBody", g, 6, &err) == 0) {
		if (!g[2].present || err.len != 0)
			abort();
		for (size_t k = 0; k < g[0].nsv; k++)
			if (!mh_utf8_valid(g[0].sv[k], g[0].svl[k]))
				abort();
		if (g[3].present && (g[3].i < INT32_MIN || g[3].i > INT32_MAX))
			abort();
		if (g[5].present && !g[5].j)
			abort();
		mh_fields_free(g, 6);
	} else if (err.len == 0 || !has_pos(&err)) {
		abort();
	}
	/* Lot C (hôte) : énumération (texte ou objet), i32, u64, Vec<u32>, Uuid obligatoires. */
	static const char *const K[] = {"enable", "suspend", "remove", "renew"};
	mh_field h[5] = {{.name = "action", .type = MH_T_ENUM, .variants = K, .nvariants = 4},
			 {.name = "port", .type = MH_T_I32},
			 {.name = "memory_mib", .type = MH_T_U64},
			 {.name = "cpuset", .type = MH_T_U32VEC},
			 {.name = "request_id", .type = MH_T_UUID}};
	mh_buf_reset(&err);
	if (mh_serde_struct_deny(b, size, "Budget", h, 5, &err) == 0) {
		for (int k = 0; k < 5; k++)
			if (!h[k].present)
				abort();
		if (h[0].i < 0 || h[0].i > 3 || h[1].i < INT32_MIN || h[1].i > INT32_MAX || !json_is_array(h[3].j) ||
		    h[4].len != 36)
			abort();
		for (size_t k = 0; k < json_array_size(h[3].j); k++) {
			json_int_t v = json_integer_value(json_array_get(h[3].j, k));
			if (v < 0 || v > (json_int_t)UINT32_MAX)
				abort();
		}
		mh_fields_free(h, 5);
	} else if (err.len == 0 || !has_pos(&err)) {
		abort();
	}
	mh_buf_free(&err);
	if (mh_json_content_type(b, size) && size < 16)
		abort(); /* « application/json » fait 16 octets au moins */
	free(b);
	return 0;
}
