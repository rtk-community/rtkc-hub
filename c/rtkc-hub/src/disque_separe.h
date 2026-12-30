/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Disque à part des enregistrements, PROPRE AU HUB C. Le hub note (settings, MH_DISQUES_CLE) que l'archive ou
 * les levés ont été vus sur un autre disque que celui du système. S'ils se retrouvent sur celui du système, le
 * disque manque : rien n'y est écrit, pour ne pas le remplir. Un autre disque mis à la place est accepté.
 * Éteindre puis rallumer l'enregistrement dans Vigie oublie la note : c'est le choix d'écrire ici.
 */
#ifndef MH_DISQUE_SEPARE_H
#define MH_DISQUE_SEPARE_H

#include "db.h"
#include "disque_reserve.h"

#define MH_DISQUES_CLE "disques:separes"
#define MH_DISQUE_ARCHIVE "archive"
#define MH_DISQUE_LEVES "surveys"
#define MH_ABSENT_CODE "disk_missing"
#define MH_ABSENT_TEXTE "le disque des enregistrements manque : rien n'est écrit sur le disque du système"
#define MH_ABSENT_TEXTE_EN "the recordings disk is missing: nothing is written on the system disk"

/* Disques du système : la racine, et dans un conteneur celui de Docker (/etc/hostname en vient) et celui du
 * dossier du hub (./data/host, monté dans chaque service qui enregistre). */
static inline bool mh_disque_systeme(uint64_t dev)
{
	const char *h = getenv("HUB_HOST_DIR");
	const char *const t[] = {"/", "/etc/hostname", h && *h ? h : "/var/lib/hub/host"};
	struct stat st;
	for (size_t i = 0; i < sizeof t / sizeof *t; i++)
		if (stat(t[i], &st) == 0 && (uint64_t)st.st_dev == dev)
			return true;
	return false;
}

/* Vrai si `chemin` est, ou serait créé, sur un disque du système. Illisible : faux. */
static inline bool mh_disque_sur_systeme(const char *chemin)
{
	mh_place p;
	return mh_place_chemin(chemin, &p) == 0 && mh_disque_systeme(p.dev);
}

/* `quoi` (MH_DISQUE_…) a-t-il déjà été vu sur un disque à part ? Le note si c'est le cas maintenant.
 * 1 oui, 0 non, -1 base de données muette. */
static inline int mh_disque_separe(mh_db *db, const char *quoi, const char *chemin)
{
	const char *v[2] = {MH_DISQUES_CLE, quoi};
	PGresult *r = mh_q(db, "SELECT COALESCE((SELECT value->$2 = 'true'::jsonb FROM settings WHERE key = $1), false)", 2, v,
			   nullptr);
	bool ok = mh_db_ok(r) && PQntuples(r) == 1, note = ok && mh_db_bool(r, 0, 0);
	PQclear(r);
	if (!ok)
		return -1;
	mh_place p;
	if (note || mh_place_chemin(chemin, &p) != 0 || mh_disque_systeme(p.dev))
		return note;
	r = mh_q(db,
		 "INSERT INTO settings (key, value, updated_at) VALUES ($1, jsonb_build_object($2::text, true), now())"
		 " ON CONFLICT (key) DO UPDATE SET value = settings.value || EXCLUDED.value, updated_at = now()",
		 2, v, nullptr);
	ok = mh_db_ok(r);
	PQclear(r);
	return ok ? 1 : -1;
}

/* Le disque de `quoi` manque : 1, 0, ou -1 (base de données muette). */
static inline int mh_disque_absent(mh_db *db, const char *quoi, const char *chemin)
{
	int s = mh_disque_separe(db, quoi, chemin);
	return s == 1 ? mh_disque_sur_systeme(chemin) : s;
}

#endif
