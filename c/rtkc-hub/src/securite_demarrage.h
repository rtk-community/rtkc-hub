/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Contrôles de sécurité du démarrage (securite::verifier_demarrage du Rust, alerte d), sans base ni
 * réseau : lecture de HUB_AUTH (déjà dans la configuration) et de HUB_PUBLISHED_ADMIN (adresses où
 * Docker publie l'administration, posées par docker-compose.yml). main.c lève chaque alerte rendue
 * (niveau critique, clé « securite:demarrage:… ») comme backoffice.rs.
 */
#ifndef MH_SECURITE_DEMARRAGE_H
#define MH_SECURITE_DEMARRAGE_H

#include <stddef.h>

#include "compat.h"

/* Rappel pour chaque alerte : clé sans le préfixe « securite: » (« demarrage:sans-connexion »,
 * « demarrage:publication:<adresse> ») et message, tous deux terminés par un octet nul. */
typedef void (*mh_demarrage_alerte_fn)(void *ctx, const char *cle, const char *message);

/* Comme verifier_demarrage(auth_off, published) avec `published` lu comme backoffice.rs :
 * std::env::var (texte UTF-8 invalide ou variable absente : liste vide), découpé sur « , »,
 * chaque morceau débarrassé de ses blancs Unicode (str::trim), les morceaux vides écartés.
 * `published` : les `len` octets de la variable (lus jusqu'au premier octet nul, comme getenv),
 * ou NULL si elle est absente.
 * Rend le nombre d'alertes rendues (dans l'ordre du Rust), ou -1 si la mémoire manque (aucun
 * rappel après l'échec). */
NODISCARD int mh_securite_verifier_demarrage(bool auth_off, const char *published, size_t len,
					     mh_demarrage_alerte_fn fn, void *ctx);

#endif
