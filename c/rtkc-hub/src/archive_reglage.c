/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Réglage de l'enregistrement des bases en base de données : voir archive_reglage.h. */
#include "archive_reglage.h"

#include <pthread.h>
#include <stdio.h>

static pthread_rwlock_t lecteurs = PTHREAD_RWLOCK_INITIALIZER;

int mh_archive_reglage(mh_db *db, int64_t env, mh_arch_reglage *out)
{
	const char *v[1] = {MH_ARCHIVE_CLE};
	PGresult *r = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	bool ok = mh_db_ok(r);
	if (ok)
		mh_archive_resoudre(PQntuples(r) ? PQgetvalue(r, 0, 0) : nullptr, env, out);
	PQclear(r);
	return ok ? 0 : -1;
}

int mh_archive_lecture(mh_db *db, const char *mp, char *err, size_t el)
{
	/* Le verrou d'abord : un effacement commencé finit avant la lecture. */
	pthread_rwlock_rdlock(&lecteurs);
	const char *v[1] = {mp};
	PGresult *r = mh_q(db, "SELECT enregistrement FROM bases WHERE mountpoint = $1", 1, v, nullptr);
	/* Base inconnue : la suite du calcul le dit avec son propre message. */
	bool ok = mh_db_ok(r), ouverte = ok && (PQntuples(r) == 0 || mh_db_bool(r, 0, 0));
	PQclear(r);
	if (ouverte)
		return 0;
	snprintf(err, el, "%s", ok ? MH_ARCHIVE_BASE_ARRETEE : "base injoignable");
	mh_archive_lecture_fin();
	return ok ? -1 : -2;
}

void mh_archive_lecture_fin(void)
{
	pthread_rwlock_unlock(&lecteurs);
}

bool mh_archive_reserver(void)
{
	return pthread_rwlock_trywrlock(&lecteurs) == 0;
}

void mh_archive_liberer(void)
{
	pthread_rwlock_unlock(&lecteurs);
}
