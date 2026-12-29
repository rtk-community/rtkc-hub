/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Position donnée à une base Decipede (decipede_position.h). */
#include <stdlib.h>
#include <string.h>

#include "decipede_position.h"
#include "http.h"
#include "outils_routes.h"

#include "mh_common.h"

bool mh_dp_source_controlee(const char *source)
{
	/* saisie, donnée à la création, moyenne PPP adoptée, alignement sur le réseau ; correction automatique
	 * de la surveillance (watch_db.c), que l'administrateur a allumée */
	static const char *const controlees[] = {"manual",   "declared", "ppp",		"réseau",
						 "auto-PPP", "auto-RTK", "auto-réseau"};
	/* levé absolu adopté (routes_survey.c) : suivi de son numéro */
	static const char leve[] = "levé absolu ";
	if (!source)
		return false;
	for (size_t i = 0; i < sizeof controlees / sizeof *controlees; i++)
		if (!strcmp(source, controlees[i]))
			return true;
	return !strncmp(source, leve, sizeof leve - 1) && source[sizeof leve - 1];
}

mh_dp_etat mh_dp_lire(const PGresult *r, int i, int ref, int point, double pos[3])
{
	double p[3];
	for (int k = 0; k < 3; k++) {
		if (PQgetisnull(r, i, ref + k))
			return MH_DP_SANS_REFERENCE;
		p[k] = strtod(PQgetvalue(r, i, ref + k), nullptr);
	}
	if (!mh_dp_source_controlee(PQgetisnull(r, i, ref + 3) ? nullptr : PQgetvalue(r, i, ref + 3)))
		return MH_DP_NON_CONTROLEE;
	mh_position_antenne a;
	char err[256];
	if (!mh_position_antenne_lue(r, i, point, p, &a, err, sizeof err))
		return MH_DP_HAUTEUR;
	memcpy(pos, a.pos, sizeof a.pos);
	return MH_DP_FIXE;
}

static bool decipede(const json_t *b)
{
	return json_is_string(json_object_get(b, "decipede_id"));
}

static bool ajouter(json_t *b, const json_t *par)
{
	json_t *x = decipede(b) ? json_object_get(par, json_string_value(json_object_get(b, "mountpoint"))) : nullptr;
	return !x || json_object_set(b, "decipede_position", x) == 0;
}

int mh_dp_joindre_ou_liberer(mh_ctx *c, mh_db *db, json_t *doc)
{
	static const char *const raisons[] = {[MH_DP_FIXE] = nullptr, [MH_DP_SANS_REFERENCE] = "no_reference",
					      [MH_DP_NON_CONTROLEE] = "not_checked", [MH_DP_HAUTEUR] = "antenna_height"};
	json_t *items = json_object_get(doc, "items"), *b;
	size_t k;
	bool une = decipede(doc);
	json_array_foreach(items, k, b)
		une = une || decipede(b);
	if (!une)
		return 0;
	const char *v[1] = {json_string_value(json_object_get(doc, "mountpoint"))};
	static const unsigned t[1] = {MH_OID_TEXT};
	PGresult *r = mh_qt(db,
			    "SELECT b.mountpoint, b.ref_x, b.ref_y, b.ref_z, b.ref_source, " SQL_POINT_COLONNES
			    " FROM bases b WHERE b.decipede_id IS NOT NULL AND ($1 IS NULL OR b.mountpoint = $1)",
			    1, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		json_decref(doc);
		return -1;
	}
	json_t *par = json_object();
	bool ok = par != nullptr;
	for (int i = 0; ok && i < PQntuples(r); i++) {
		double pos[3];
		mh_dp_etat e = mh_dp_lire(r, i, 1, 5, pos);
		ok = json_object_set_new(par, PQgetvalue(r, i, 0),
					 json_pack("{s:s, s:s?}", "mode", e == MH_DP_FIXE ? "fixed" : "time", "reason",
						   raisons[e])) == 0;
	}
	PQclear(r);
	ok = ok && ajouter(doc, par);
	json_array_foreach(items, k, b)
		ok = ok && ajouter(b, par);
	json_decref(par);
	if (ok)
		return 0;
	json_decref(doc);
	mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
	return -1;
}
