/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Score de qualité d'une base muette (score_base.h) : relevé en base et réponse annotée. */
#include "json.h"
#include "outils_routes.h"
#include "score_base.h"

#include "mh_common.h"

void mh_score_repondre(mh_ctx *c, mh_db *db, json_t *v, mh_score_forme forme, const char *mp)
{
	const char *p[1] = {mp};
	static const unsigned t[1] = {MH_OID_TEXT};
	json_t *releve = mh_json_cell(c, mh_qt(db, MH_SCORE_RELEVE_SQL, 1, p, nullptr, t));
	if (!releve) {
		/* erreur déjà écrite par mh_json_cell */
		json_decref(v);
		return;
	}
	int rc = forme == MH_SCORE_TABLEAU ? mh_score_annoter_tableau(v, "health_score", releve)
		 : forme == MH_SCORE_ITEMS ? mh_score_annoter_tableau(json_object_get(v, "items"), "health_score", releve)
		 : forme == MH_SCORE_OBJET ? mh_score_annoter(v, "health_score", releve)
					   : mh_score_annoter_carte(v, releve);
	json_decref(releve);
	if (rc != 0) {
		json_decref(v);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		return;
	}
	mh_resp_json(c, 200, v);
}
