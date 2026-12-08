/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Lecture d'une réponse de l’API Messages du fournisseur d’IA (ai.rs : ask, après l'envoi). Voir ai.h.
 */
#include <jansson.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ai.h"
#include "app.h"
#include "serde.h"
#include "text.h"

#include "mh_common.h"

int mh_ai_parse(int status, const char *body, size_t n, const char *model, mh_ai_answer *a, mh_buf *err)
{
	memset(a, 0, sizeof *a);
	int rc = -1;
	mh_buf perr;
	mh_buf_init(&perr, 0);
	mh_field blk[2] = {{.name = "type", .type = MH_T_STR}, {.name = "text", .type = MH_T_STR, .dflt = true}};
	mh_field use[2] = {{.name = "input_tokens", .type = MH_T_U32, .dflt = true},
			   {.name = "output_tokens", .type = MH_T_U32, .dflt = true}};
	mh_field f[4] = {
		{.name = "content", .type = MH_T_STRUCTVEC, .dflt = true, .sub = blk, .nsub = 2, .sub_name = "ContentBlock"},
		{.name = "usage", .type = MH_T_STRUCT, .dflt = true, .sub = use, .nsub = 2, .sub_name = "Usage"},
		{.name = "model", .type = MH_T_STR, .dflt = true},
		{.name = "error", .type = MH_T_OPT_VALUE}};
	const char *reason = mh_status_reason(status);
	char st[96];
	snprintf(st, sizeof st, "%d %s", status, reason ? reason : "<unknown status code>");
	/* r.text() : UTF-8 invalide remplacé (from_utf8_lossy), puis serde_json::from_str */
	mh_buf txt;
	mh_buf_init(&txt, 0);
	mh_utf8_lossy(body, n, &txt);
	int pr = mh_buf_failed(&txt) ? -2
				     : mh_serde_struct_plain(txt.data ? txt.data : "", txt.len, "ApiResponse", f, 4, false, &perr);
	mh_buf_free(&txt);
	if (pr == -2) {
		rc = -2;
		goto out;
	}
	if (pr != 0) {
		mh_buf_puts(err, "réponse illisible (");
		mh_buf_puts(err, st);
		mh_buf_puts(err, ") : ");
		mh_buf_put(err, perr.data ? perr.data : "", perr.len);
		goto out;
	}
	if (status < 200 || status >= 300) {
		const char *msg = "erreur";
		json_t *m = f[3].present && json_is_object(f[3].j) ? json_object_get(f[3].j, "message") : nullptr;
		if (json_is_string(m))
			msg = json_string_value(m);
		mh_buf_puts(err, "API fournisseur d’IA : HTTP ");
		mh_buf_puts(err, st);
		mh_buf_putc(err, ' ');
		if (json_is_string(m))
			mh_buf_put(err, msg, json_string_length(m));
		else
			mh_buf_puts(err, msg);
		goto out;
	}
	mh_buf ans;
	mh_buf_init(&ans, 0);
	bool first = true;
	size_t k;
	json_t *b;
	json_array_foreach(f[0].j, k, b) {
		json_t *ty = json_object_get(b, "type"), *tx = json_object_get(b, "text");
		if (!json_is_string(ty) || strcmp(json_string_value(ty), "text") != 0 || json_string_length(ty) != 4)
			continue;
		if (!first)
			mh_buf_putc(&ans, '\n');
		first = false;
		if (json_is_string(tx))
			mh_buf_put(&ans, json_string_value(tx), json_string_length(tx));
	}
	a->text = mh_buf_failed(&ans) ? nullptr : strndup(ans.data ? ans.data : "", ans.len);
	mh_buf_free(&ans);
	a->model = f[2].present && f[2].len ? strndup(f[2].s, f[2].len) : strdup(model);
	a->in = f[1].present ? (uint32_t)f[1].sub[0].i : 0;
	a->out = f[1].present ? (uint32_t)f[1].sub[1].i : 0;
	if (!a->text || !a->model) {
		free(a->text);
		free(a->model);
		a->text = a->model = nullptr;
		rc = -2;
		goto out;
	}
	rc = 0;
out:
	mh_fields_free(f, 4);
	mh_buf_free(&perr);
	return rc;
}
