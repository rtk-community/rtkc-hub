/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Réglages du caster gardés en base : voir castreg_db.h.
 */
#include <string.h>

#include "castreg_db.h"

int mh_castreg_charger(mh_db *db, mh_castreg_reglages *r, bool *illisible)
{
	*illisible = false;
	(void)mh_castreg_reglages_lire("{}", 2, r);
	const char *v[1] = {MH_CASTREG_CLE};
	PGresult *q = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	if (!mh_db_ok(q)) {
		PQclear(q);
		return -1;
	}
	if (PQntuples(q) > 0 && !PQgetisnull(q, 0, 0)) {
		const char *s = PQgetvalue(q, 0, 0);
		*illisible = !mh_castreg_reglages_lire(s, (size_t)PQgetlength(q, 0, 0), r);
	}
	PQclear(q);
	return 0;
}

mh_mdp mh_castreg_politique_mdp(mh_db *db)
{
	mh_castreg_reglages r;
	bool ill;
	if (mh_castreg_charger(db, &r, &ill) != 0 || r.mots_de_passe == MH_MDP_DEFAUT)
		return MH_MDP_PROGRESSIF;
	return r.mots_de_passe;
}

const char *mh_castreg_mfa_politique(mh_db *db, const mh_config *cfg)
{
	mh_castreg_reglages r;
	bool ill;
	if (db && mh_castreg_charger(db, &r, &ill) == 0 && r.mfa != MH_MFA_DEFAUT)
		return mh_castreg_mfa_nom(r.mfa);
	return strcmp(cfg->mfa_policy, "required") == 0 ? "required" : "optional";
}

bool mh_castreg_mfa_requise(const char *politique, mh_role role)
{
	if (!strcmp(politique, "required"))
		return true;
	return !strcmp(politique, "staff") && role >= MH_ROLE_OPERATOR;
}
