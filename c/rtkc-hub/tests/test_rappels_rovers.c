/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rappels_rovers.h"
#include "mail.h"

static mh_db_pool *pool;
static int envois;

/* Cette doublure remplace le transport même si l'environnement configure un serveur. */
int mh_mail_send(const mh_config *cfg, const char *to, const char *subject, const char *body)
{
	assert(strstr(to, "@example.invalid") && strstr(subject, "rover") && strstr(body, "UTC"));
	++envois;
	/* La connexion unique est déjà rendue, même pour un deuxième tour simultané. */
	assert(mh_rappel_rover(pool, cfg) == 0);
	return envois == 1 ? 0 : -1;
}

#define SQL(texte, attendu) do { \
	mh_db *db = mh_db_acquire(pool, 1000); \
	assert(db); \
	PGresult *r = mh_q(db, texte, 0, nullptr, nullptr); \
	assert(mh_db_ok(r)); \
	if (*(attendu)) \
		assert(PQntuples(r) == 1 && !strcmp(PQgetvalue(r, 0, 0), attendu)); \
	PQclear(r); \
	mh_db_release(pool, db); \
} while (0)

#define INSCRIRE "INSERT INTO settings SELECT 'rover-reminder:'||id," \
	" jsonb_build_object('expires',expires_at,'status','waiting','email',username||'@example.invalid'),now()" \
	" FROM rover_accounts WHERE id="
#define LIRE "SELECT value->>'status' FROM settings WHERE NOT (value ? 'email') AND key='rover-reminder:"

int main(void)
{
	const char *url = getenv("MH_PUB_DB_URL");
	assert(url && strstr(url, "@127.0.0.1:") && getenv("MH_PUB_DB_DOSSIER"));
	pool = mh_db_pool_open(url, 1);
	assert(pool);
	SQL("CREATE TEMP TABLE rover_accounts(id bigint, username text, expires_at timestamptz, suspended boolean)", "");
	SQL("CREATE TEMP TABLE settings(key text PRIMARY KEY, value jsonb, updated_at timestamptz)", "");
	SQL("INSERT INTO rover_accounts VALUES (1,'sept',now()+interval '7 days',false),"
	    "(2,'futur',now()+interval '8 days',false),(3,'hier',now()-interval '1 day',false),"
	    "(4,'pause',now()+interval '4 days',true),(5,'sans',now()+interval '4 days',false)", "");
	mh_config cfg = {0};
	SQL(INSCRIRE "1", "");
	SQL(INSCRIRE "2", "");
	SQL(INSCRIRE "3", "");
	SQL(INSCRIRE "4", "");
	assert(mh_rappel_rover(pool, &cfg) == 0 && envois == 0);
	SQL(LIRE "3'", "expired");
	assert(mh_rappel_rover(pool, &cfg) == 0 && envois == 0);
	cfg.smtp_url = "smtp://127.0.0.1:9";
	cfg.smtp_from = "hub@example.invalid";
	assert(mh_rappel_rover(pool, &cfg) == 1 && envois == 1);
	SQL(LIRE "1'", "sent");
	assert(mh_rappel_rover(pool, &cfg) == 0 && envois == 1);
	SQL("UPDATE rover_accounts SET suspended=false WHERE id=4", "");
	assert(mh_rappel_rover(pool, &cfg) < 0 && envois == 2);
	SQL(LIRE "4'", "failed");
	assert(mh_rappel_rover(pool, &cfg) == 0 && envois == 2);
	SQL("SELECT count(*) FROM settings WHERE value ? 'email' AND key='rover-reminder:2'", "1");
	mh_db_pool_close(pool);
	puts("J-7 signalé une fois. J-8, refus, pause, expiration et absence d’accord vérifiés. Aucun courrier réel.");
	return 0;
}
