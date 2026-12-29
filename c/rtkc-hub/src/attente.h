/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef MH_ATTENTE_H
#define MH_ATTENTE_H

#include "db.h"
#include "liaison_sql.h"

/* Bases en observation à la fois, sans accord humain : réglable (max_observed de « pairing:auto »). */
#define MH_ATTENTE_PLACES 10
#define MH_ATTENTE_PLACES_MAX 500
#define MH_ATTENTE_TEXTE_(x) #x
#define MH_ATTENTE_TEXTE(x) MH_ATTENTE_TEXTE_(x)

/* Verrou commun à l'inscription et aux acceptations. La transaction de l'appelant
 * couvre aussi la création de la base et de sa marque. Une base déliée ne reçoit plus
 * rien à observer : elle garde sa marque, mais rend sa place. */
static inline int mh_attente_place(mh_db *db)
{
	PGresult *r = mh_q(db, "SELECT pg_advisory_xact_lock(2047110821)", 0, nullptr, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	if (!ok)
		return -1;
	r = mh_q(db,
		 "SELECT count(*) < coalesce((SELECT CASE WHEN value->>'max_observed' ~ '^[1-9][0-9]{0,2}$'"
		 " THEN least((value->>'max_observed')::int," MH_ATTENTE_TEXTE(MH_ATTENTE_PLACES_MAX) ") END"
		 " FROM settings WHERE key='pairing:auto')," MH_ATTENTE_TEXTE(MH_ATTENTE_PLACES) ")"
		 " FROM bases_en_attente a JOIN bases b ON b.mountpoint=a.mountpoint"
		 " WHERE NOT a.apres_position AND NOT (" SQL_LIAISON_DELIEE ")", 0, nullptr, nullptr);
	int place = mh_db_ok(r) && PQntuples(r) == 1 ? mh_db_bool(r, 0, 0) : -1;
	PQclear(r);
	return place;
}

#define MH_ATTENTE_AJOUT "INSERT INTO base_attente (mountpoint,apres_position) VALUES ($1,$2::bool)"
#define MH_ATTENTE_HORS " AND NOT EXISTS (SELECT 1 FROM bases_en_attente attente WHERE attente.mountpoint=b.mountpoint) "
/* Suite d'une requête « FROM bases WHERE … » : une base en observation y est inconnue. */
#define MH_ATTENTE_INCONNUE " AND mountpoint NOT IN (SELECT mountpoint FROM bases_en_attente)"
#endif
