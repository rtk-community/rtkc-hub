/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
#include <stdio.h>
#include "rappels_rovers.h"
#include "mail.h"

int mh_rappel_rover(mh_db_pool *pool, const mh_config *cfg)
{
	mh_db *db = mh_db_acquire(pool, 1000);
	if (!db)
		return -1;
	/* Un destinataire périmé doit disparaître même si le courrier n'est plus configuré. */
	bool actif = cfg->smtp_url && *cfg->smtp_url && cfg->smtp_from && *cfg->smtp_from;
	const char *v[] = {actif ? "true" : "false"};
	/* La réservation et l'effacement de l'adresse sont atomiques. Si le processus
	 * s'arrête pendant le dialogue SMTP, conserver un reçu incertain plutôt que
	 * d'envoyer deux fois. Les autres tours peuvent avancer indépendamment. */
	PGresult *r = mh_q(db,
		"WITH cible AS (SELECT s.key, s.value->>'email' AS dest, s.value->>'expires' AS fin,"
		" a.expires_at <= now() AS expire, a.username,"
		" to_char(a.expires_at AT TIME ZONE 'UTC','YYYY-MM-DD HH24:MI:SS') AS date_fin"
		" FROM settings s JOIN rover_accounts a ON s.key='rover-reminder:' || a.id"
		" WHERE s.key LIKE 'rover-reminder:%' AND s.value->>'status'='waiting'"
		" AND (s.value->>'expires')::timestamptz=a.expires_at"
		" AND (a.expires_at<=now() OR ($1::bool AND NOT a.suspended"
		" AND a.expires_at<=now()+interval '168 hours'))"
		" ORDER BY a.expires_at, a.id LIMIT 1 FOR UPDATE OF a,s SKIP LOCKED)"
		" UPDATE settings s SET value=(s.value-'email') || jsonb_build_object('status',"
		" CASE WHEN c.expire THEN 'expired' ELSE 'claimed' END), updated_at=now()"
		" FROM cible c WHERE s.key=c.key RETURNING c.key,c.fin,c.dest,c.expire,c.username,c.date_fin",
		1, v, nullptr);
	mh_db_release(pool, db);
	if (!mh_db_ok(r)) {
		PQclear(r);
		return -1;
	}
	if (!PQntuples(r) || *PQgetvalue(r, 0, 3) == 't') {
		PQclear(r);
		return 0;
	}
	char texte[512];
	snprintf(texte, sizeof texte, "Votre accès rover %s prendra fin le %s UTC.\n"
		 "Pour le prolonger, contactez l’administration du réseau.\n",
		 PQgetvalue(r, 0, 4), PQgetvalue(r, 0, 5));
	bool transmis = mh_mail_send(cfg, PQgetvalue(r, 0, 2), "Fin prochaine de votre accès rover", texte) == 0;
	int resultat = -1;
	db = mh_db_acquire(pool, 1000);
	if (db) {
		const char *val[] = {PQgetvalue(r, 0, 0), PQgetvalue(r, 0, 1), transmis ? "sent" : "failed"};
		PGresult *s = mh_q(db, "UPDATE settings SET value=value || jsonb_build_object('status',$3::text),"
				   " updated_at=now() WHERE key=$1 AND value->>'expires'=$2"
				   " AND value->>'status'='claimed'", 3, val, nullptr);
		if (mh_db_ok(s) && transmis)
			resultat = 1;
		PQclear(s);
		mh_db_release(pool, db);
	}
	PQclear(r);
	return resultat;
}
