/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * En-têtes de cache et de compression des fichiers Vigie (GET /vigie/{*name}, routes_vigie.c,
 * PROPRE AU HUB C) : lecture d'Accept-Encoding et d'If-None-Match (RFC 9110, § 12.5.3 et
 * § 13.1.2). Fonctions pures, sur des en-têtes venus du client (fuzzées :
 * fuzz/fuzz_vigie_entetes.c).
 */
#ifndef MH_VIGIE_ENTETES_H
#define MH_VIGIE_ENTETES_H

#include <stddef.h>

#include "compat.h"

/* Le client accepte-t-il gzip ? Accept-Encoding (n octets) : liste « codage[;q=valeur] » séparée
 * par des virgules. gzip (ou x-gzip) nommé : son poids décide ; sinon « * » ; sinon non. Poids
 * nul (q=0, 0.0…) ou illisible : refusé. En-tête absent (s nul) : non (identité). */
NODISCARD bool mh_accepte_gzip(const char *s, size_t n);

/* If-None-Match (n octets) désigne-t-il `etag` (avec ses guillemets, sans W/) ? « * » : oui ;
 * sinon une liste d'étiquettes « "…" » ou « W/"…" » séparées par des virgules, comparées en faible
 * (W/ ignoré). Liste mal formée : non (la réponse complète part). */
NODISCARD bool mh_etag_correspond(const char *s, size_t n, const char *etag);

#endif
