/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Ginan en mode réseau, partie base de données : port de crates/hub/src/ginan.rs (settings,
 * bases, assign_ids, stream, declare_source, store, sync). Les requêtes sont celles du Rust, mot
 * pour mot ; le calcul (stations, fichiers) est dans ginan.c.
 */
#ifndef MH_GINAN_DB_H
#define MH_GINAN_DB_H

#include <stddef.h>
#include <stdint.h>

#include "buf.h"
#include "compat.h"
#include "db.h"
#include "ginan.h"

/* Flux publié par Ginan, vu par le caster (ginan::Stream). */
typedef struct {
	bool live;
	mh_ginan_instant since;
	bool has_received_bytes;
	int64_t received_bytes;
	mh_ginan_instant last_seen;
} mh_ginan_stream;

/* Base écartée (textes possédés). */
typedef struct {
	char *mountpoint, *reason;
} mh_ginan_skip;

/* Résultat d'une génération (ginan::Report) ; mh_ginan_report_free libère. */
typedef struct {
	char *status;
	char *detail; /* nullptr : None */
	mh_ginan_station *stations;
	size_t n_stations;
	mh_ginan_skip *skipped;
	size_t n_skipped;
	bool written;
	bool has_stream;
	mh_ginan_stream stream;
} mh_ginan_report;

void mh_ginan_report_free(mh_ginan_report *r);
/* serde_json::to_string(&Report), ajouté à `out` (erreur collante). */
void mh_ginan_report_json(const mh_ginan_report *r, mh_buf *out);

/* assign_ids : nombre d'identifiants attribués, ou -1 (erreur de la base dans `err`). */
NODISCARD long mh_ginan_assign_ids(mh_db *db, mh_buf *err);

/* sync : une génération (identifiants, stations, fichiers, état). `dir` : HUB_GINAN_DIR (nullptr :
 * rien n'est écrit) ; `caster` : adresse du caster vue de Ginan. 0 et le rapport, ou -1 et l'erreur
 * (Err du Rust : réglages, source, identifiants ou bases illisibles ; mémoire) dans `err`. */
NODISCARD int mh_ginan_sync(mh_db *db, const char *dir, const char *caster, const ge_antex *atx, double now_unix_s,
			    bool managed, mh_ginan_report *r, mh_buf *err);

#endif
