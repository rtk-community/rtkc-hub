/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef MH_LIAISON_COUPURE_H
#define MH_LIAISON_COUPURE_H

#include "db.h"
#include "mapi.h"

/* Après le retrait, puis lors du relevé habituel si une source est encore
 * connectée. La première colonne donne les noms de montage à couper. */
static inline bool mh_couper_sources(const mh_config *cfg, const mh_cnet *net, PGresult *bases)
{
	if (!PQntuples(bases))
		return true;
	char err[256];
	bool ok = true;
	for (size_t i = 0; i < net->n; ++i) {
		const mh_cnet_session *s = &net->v[i];
		if (!mh_ostr_eq(s->kind, "source", 6))
			continue;
		for (int k = 0; k < PQntuples(bases); ++k) {
			if (!mh_ostr_eq(s->mountpoint, PQgetvalue(bases, k, 0), (size_t)PQgetlength(bases, k, 0)))
				continue;
			json_t *rep = nullptr;
			if (mh_mapi_drop(cfg, s->id, &rep, err, sizeof err) != 0 ||
			    !json_is_integer(json_object_get(rep, "result")) ||
			    json_integer_value(json_object_get(rep, "result")) < 0)
				ok = false;
			json_decref(rep);
			break;
		}
	}
	return ok;
}
#endif
