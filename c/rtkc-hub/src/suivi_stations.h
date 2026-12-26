/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef MH_SUIVI_STATIONS_H
#define MH_SUIVI_STATIONS_H

#include "db.h"
#include "sql_rust.h"

/* La durée de remise du reçu est indépendante de la vie de l'invitation consommée. */
#define SQL_INV_REMPLACER \
	"UPDATE station_invitations SET state='expired',receipt_token=NULL WHERE station_id=$1" \
	" AND state='claimed' AND (receipt_token IS NULL OR receipt_until<=clock_timestamp())"

#define SQL_INV_FIN_RECU \
	"UPDATE station_invitations SET state=CASE WHEN state='issued' THEN 'expired' ELSE state END," \
	" receipt_token=NULL WHERE (state='issued' AND expires_at<=clock_timestamp()) OR" \
	" (state='claimed' AND receipt_token IS NOT NULL AND receipt_until<=clock_timestamp())"

#define SQL_INV_CONFIRM_VIVANTE \
	"SELECT i.state,i.station_pub,EXISTS(SELECT 1 FROM station_tokens t WHERE t.token_id=i.token_id" \
	" AND t.mountpoint=i.mountpoint AND t.revoked_at IS NULL" \
	" AND (t.expires_at IS NULL OR t.expires_at>clock_timestamp()) FOR SHARE)" \
	" FROM station_invitations i WHERE i.id=$1 FOR UPDATE OF i"

#define SQL_VERSION_PLANS \
	"SELECT EXISTS(SELECT 1 FROM update_rollouts WHERE release_id=$1 AND state IN ('planned','running','paused'))," \
	" EXISTS(SELECT 1 FROM update_rollouts WHERE release_id=$1 AND state IN ('done','cancelled'))"

/* Deux requêtes dans la même transaction : le contrôle de fin doit déjà
 * voir les entrées closes. Les travaux commencés disposent encore de 24 h. */
NODISCARD static inline bool mh_clore_fenetres(mh_db *db)
{
	if (mh_db_begin(db))
		return false;
	PGresult *r = mh_q(db, "WITH fermees AS (UPDATE station_updates s SET state='cancelled',"
			      " reason='fenêtre manquée',updated_at=now() FROM update_rollouts p"
			      " WHERE p.id=s.rollout_id AND p.state IN ('planned','running') AND s.not_after < now()"
			      " AND (s.state IN ('planned','served','skipped') OR"
			      " (s.state IN ('downloading','applied') AND s.not_after < now()-interval '24 hours'))"
			      " RETURNING s.rollout_id) SELECT DISTINCT rollout_id FROM fermees ORDER BY rollout_id",
			   0, nullptr, nullptr);
	bool ok = mh_db_ok(r);
	for (int i = 0; ok && i < PQntuples(r); i++) {
		const char *v[] = {PQgetvalue(r, i, 0)};
		PGresult *fin = mh_q(db, "UPDATE update_rollouts SET state='done',updated_at=now()"
			" WHERE id=$1 AND state IN ('planned','running') AND NOT EXISTS"
			" (SELECT 1 FROM station_updates WHERE rollout_id=$1 AND state IN"
			" ('planned','served','skipped','downloading','applied'))", 1, v, nullptr);
		ok = mh_db_ok(fin);
		PQclear(fin);
	}
	PQclear(r);
	if (ok && !mh_db_commit(db))
		return true;
	mh_db_rollback(db);
	return false;
}

#endif
