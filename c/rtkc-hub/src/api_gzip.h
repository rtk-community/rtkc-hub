/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Compression gzip des réponses JSON de l'API, PROPRE AU HUB C (le hub Rust envoie le JSON tel
 * quel). Vitesse des pages de Vigie (docs/hub-c/vigie-vitesse-criteres.md) : une liste de 1 500
 * bases fait 1,8 Mo de JSON, environ 10 fois moins une fois compressée.
 *
 * Une réponse est compressée seulement si : chemin sous /api/, statut 200, corps écrit (pas un
 * fichier prêté), type application/json, au moins MH_API_GZIP_MIN octets, pas déjà de
 * Content-Encoding, et le client accepte gzip (Accept-Encoding, même lecture que les fichiers de
 * Vigie : vigie_entetes.h). La réponse reçoit alors « content-encoding: gzip » et « vary:
 * accept-encoding » ; si la version compressée n'est pas plus petite, rien ne change. Le contenu
 * décompressé est exactement le JSON d'avant : un client qui n'annonce pas gzip (les essais de
 * parité avec le Rust) reçoit la réponse d'avant, octet pour octet.
 */
#ifndef MH_API_GZIP_H
#define MH_API_GZIP_H

#include <stddef.h>

#include "app.h"
#include "compat.h"

enum { MH_API_GZIP_MIN = 1024 };

/* Les en-têtes de réponse `entetes` (lignes « nom: valeur\r\n », n octets) disent-ils
 * « content-type: application/json » (paramètres permis, casse ignorée) ? */
NODISCARD bool mh_api_gzip_json(const char *entetes, size_t n);

/* Compresse (gzip, niveau rapide) `d` (n octets) dans `out` (remis à zéro). true seulement si la
 * version compressée est plus petite que l'originale. */
NODISCARD bool mh_api_gzip_compresser(const void *d, size_t n, mh_buf *out);

/* Compresse la réponse de `c` si les conditions ci-dessus sont réunies (appelé par le serveur une
 * fois la réponse faite, avant de l'écrire). */
void mh_api_gzip(mh_ctx *c);

#endif
