/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Baux d'écriture des jeux de données (crates/storage_lease.rs, ProducerLeases) : verrous
 * partagés flock(2), compatibles avec DatasetLease du contrôleur de stockage (Python). Sur
 * demande seulement (RTKC_STORAGE_LOCK_DIR et RTKC_STORAGE_DATASETS, anciens noms RTKC_*
 * acceptés) ; rien n'est créé : le dossier (0700) et les fichiers « <id>.lock » (0600, un seul lien) sont posés à l'avance.
 *
 * La porte « maintenance-gate » n'est tenue que pendant l'entrée ; chaque bail est gardé jusqu'à
 * la fin du programme et transmis aux processus enfants (FD_CLOEXEC retiré), comme le Rust.
 */
#ifndef MH_STORAGE_LEASE_H
#define MH_STORAGE_LEASE_H

#include <stddef.h>

#include "compat.h"

enum { MH_LEASE_MAX = 128, MH_LEASE_LIST_MAX = 8192, MH_LEASE_ID_MAX = 64 };

typedef struct {
	int fd[MH_LEASE_MAX];
	size_t n;
} mh_leases;

/* Identifiants de `list` (« a,b,c », `n` octets) validés comme ProducerLeases::acquire : au plus
 * 128 et 8 192 octets (« lease budget exceeded »), chacun non vide, 64 octets au plus, fait de
 * [A-Za-z0-9_-], ni « maintenance-gate » ni en double (« invalid or duplicate dataset ID »).
 * Rend leur nombre, rangés comme un BTreeSet (ordre des octets) : début dans `off`, longueur
 * dans `len` ; ou -1 et le message dans `err`. Pur (essais, fuzzing). */
NODISCARD int mh_lease_ids(const char *list, size_t n, size_t off[MH_LEASE_MAX],
			   size_t len[MH_LEASE_MAX], char *err, size_t el);

/* ProducerLeases::acquire : 0 et les baux dans `l`, ou -1 et le message du Rust dans `err`
 * (rien n'est gardé). `dir` et `list` sont des chaînes terminées. */
NODISCARD int mh_leases_acquire(mh_leases *l, const char *dir, const char *list, char *err, size_t el);

/* ProducerLeases::from_environment : 0 si aucun bail n'est demandé, 1 si les baux sont pris,
 * -1 et le message du Rust (« both storage lease settings are required »…). */
NODISCARD int mh_leases_from_env(mh_leases *l, char *err, size_t el);

/* Ferme les baux (fin du programme, essais). */
void mh_leases_release(mh_leases *l);

#endif
