/*
 * Fuzzing des entrées des mises à jour (étape 3c) : dates lues comme chrono (chrono.c) puis
 * écrites, corps de NewRollout à #[serde(flatten)] (serde.c : mh_serde_struct_flat, updates.c :
 * Plan relu depuis les paires, assign, Plan réécrit en JSON), versions ; rapports d'erreur
 * (reports.c : expurgation d'un texte et d'un contexte JSON, empreinte, erreurs de uuid ; corps
 * ReportBody lu comme serde_json seul). Aucune lecture hors
 * limites ni comportement indéfini attendus.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "chrono.h"
#include "json.h"
#include "serde.h"
#include "updates.h"
#include "reports.h"

#include "mh_common.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static int plan_cb(const json_t *pairs, void *arg, mh_buf *msg)
{
	return mh_plan_from_pairs(pairs, arg, msg);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size < 1)
		return 0;
	const char *s = (const char *)data + 1;
	size_t n = size - 1;
	switch (data[0] % 5) {
	case 3: {
		/* texte quelconque : expurgé seulement s'il est de l'UTF-8 valide (comme un &str) */
		json_t *v = json_stringn(s, n); /* nullptr si UTF-8 invalide */
		if (v) {
			mh_buf o;
			mh_buf_init(&o, 0);
			mh_report_scrub(s, n, &o);
			mh_buf_free(&o);
			char fp[25], u[37];
			mh_report_fingerprint("app", "x", "y", json_string_value(v), fp);
			mh_buf e;
			mh_buf_init(&e, 0);
			if (!mh_uuid_canon(s, n, u))
				mh_uuid_error(s, n, &e);
			mh_buf_free(&e);
			json_decref(v);
		}
		break;
	}
	case 4: {
		json_t *v = mh_json_parse_serde(s, n);
		if (v) {
			json_t *w = mh_report_scrub_context(v, 0);
			json_decref(w);
			json_decref(v);
		}
		mh_field f[3] = {{.name = "report_id", .type = MH_T_OPT_UUID, .dflt = true},
				 {.name = "software", .type = MH_T_STR},
				 {.name = "context", .type = MH_T_OPT_VALUE, .dflt = true}};
		mh_buf err;
		mh_buf_init(&err, 0);
		if (mh_serde_struct_plain(s, n, "ReportBody", f, 3, true, &err) == 0)
			mh_fields_free(f, 3);
		mh_buf_free(&err);
		break;
	}
	case 0: {
		int64_t secs;
		int32_t ns;
		char t[64], dm[32];
		if (!mh_chrono_parse(s, n, &secs, &ns)) {
			(void)mh_chrono_ser(secs, ns, t);
			(void)mh_chrono_secs(secs, ns, t);
			(void)mh_chrono_pg(secs, ns, t);
			mh_chrono_dm_hm(secs, ns, true, dm);
			if (mh_chrono_pg(secs, ns, t)) {
				int64_t s2;
				int32_t n2;
				(void)mh_chrono_from_pg(t, &s2, &n2);
			}
		}
		break;
	}
	case 1: {
		mh_field sel[3] = {{.name = "mountpoints", .type = MH_T_STRVEC, .dflt = true},
				   {.name = "network", .type = MH_T_OPT_STR, .dflt = true},
				   {.name = "all", .type = MH_T_BOOL, .dflt = true}};
		mh_field f[4] = {{.name = "release_id", .type = MH_T_I64},
				 {.name = "name", .type = MH_T_OPT_STR, .dflt = true},
				 {.name = "select", .type = MH_T_STRUCT, .sub = sel, .nsub = 3, .sub_name = "Select"},
				 {.name = "max_failures", .type = MH_T_OPT_I32, .dflt = true}};
		mh_plan p = {0};
		mh_buf err;
		mh_buf_init(&err, 0);
		if (mh_serde_struct_flat(s, n, "NewRollout", f, 4, plan_cb, &p, &err) == 0) {
			json_t *v = mh_plan_json(&p);
			mh_buf out;
			mh_buf_init(&out, 0);
			if (v)
				(void)mh_json_dump(v, &out);
			json_decref(v);
			mh_buf_free(&out);
			char *mps[3] = {(char *)"CT01", (char *)"CT02", (char *)"AB"};
			size_t mpl[3] = {4, 4, 2};
			mh_slot *sl = nullptr;
			size_t ns = 0;
			mh_buf e2;
			mh_buf_init(&e2, 0);
			(void)mh_upd_assign(&p, mps, mpl, 3, (uint64_t)n, &sl, &ns, &e2);
			free(sl);
			mh_buf_free(&e2);
			mh_fields_free(f, 4);
		}
		mh_plan_free(&p);
		mh_buf_free(&err);
		break;
	}
	default:
		(void)mh_upd_version_ok(s, n);
		break;
	}
	return 0;
}
