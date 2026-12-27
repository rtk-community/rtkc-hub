/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef MH_NOMS_MONTAGES_H
#define MH_NOMS_MONTAGES_H
#include <strings.h>
#include <string.h>
#include "config.h"
#include "db.h"

enum mh_nom { MH_NOM_ERREUR = -1, MH_NOM_LIBRE, MH_NOM_BASE, MH_NOM_FLUX, MH_NOM_RELAIS, MH_NOM_RESERVE };

static inline bool mh_nom_regie(const mh_config *cfg, const char *nom)
{
	return cfg->mapi_user && !strcasecmp(cfg->mapi_user, nom);
}

/* L'appairage peut viser sa propre base. Les trois sorties SSR sont
 * modifiées ensemble et contrôlées mutuellement sur leurs valeurs finales. */
static inline enum mh_nom mh_nom_montage(mh_db *db, const mh_config *cfg, const char *nom,
					 bool sa_base, bool ses_sorties, bool compter_archivees)
{
	if (mh_nom_regie(cfg, nom) || !strcasecmp("NEAR", nom) || !strcasecmp("NEAR4", nom) ||
	    (cfg->vbs_mountpoint && !strcasecmp(cfg->vbs_mountpoint, nom)))
		return MH_NOM_RESERVE;
	const char *v[] = {nom, sa_base ? "t" : "f", ses_sorties ? "t" : "f", compter_archivees ? "t" : "f"};
	PGresult *r = mh_q(db, "SELECT (NOT $2::bool AND EXISTS(SELECT 1 FROM bases"
			      " WHERE lower(mountpoint)=lower($1) AND ($4::bool OR state<>'archived')))"
			      ", EXISTS(SELECT 1 FROM transform_rules WHERE lower(target_mount)=lower($1))"
			      ", (NOT $3::bool AND EXISTS(SELECT 1 FROM ssr_config WHERE id=1"
			      " AND lower($1) IN (lower(btrim(output_mountpoint)),lower(btrim(eph_mountpoint)),"
			      " lower(btrim(ginan_mountpoint)))))",
			   4, v, nullptr);
	enum mh_nom etat = MH_NOM_ERREUR;
	if (mh_db_ok(r) && PQntuples(r) == 1 && !PQgetisnull(r, 0, 0))
		etat = mh_db_bool(r, 0, 0) ? MH_NOM_BASE :
		       mh_db_bool(r, 0, 1) ? MH_NOM_RELAIS :
		       mh_db_bool(r, 0, 2) ? MH_NOM_FLUX : MH_NOM_LIBRE;
	PQclear(r);
	return etat;
}
static inline bool mh_relais_modifie(PGresult *r)
{
	return mh_db_ok(r) && !strcmp(PQcmdTuples(r), "1");
}
/* Une autre Station peut avoir repris la base entre la création et l’annulation. */
#define SQL_BASE_SANS_STATION \
	" AND NOT EXISTS (SELECT 1 FROM station_tokens t WHERE t.mountpoint=bases.mountpoint" \
	" AND t.revoked_at IS NULL AND (t.expires_at IS NULL OR t.expires_at>now()))"
#endif
