/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Accès DNS des casters publics : coffre chiffré (crates/hub/src/dns_vault.rs) et vérification
 * en lecture seule auprès du fournisseur (dns_probe.rs).
 *
 * Coffre : clé = HKDF-SHA256(sel « rtkc-dns-vault-v1 », secret racine = JWT_SECRET, info
 * « credentials », 32 octets), ChaCha20-Poly1305 (nonce de 12 octets tiré au hasard, données
 * associées = « id:fournisseur:zone ») ; texte « v1: » + base64 standard (nonce ‖ chiffré ‖
 * étiquette). OpenSSL seulement ; clé et clair effacés après usage (OPENSSL_cleanse).
 *
 * Vérification : adresses fixes (api.cloudflare.com, eu.api.ovh.com), aucun mandataire, aucune
 * redirection suivie, 7 s par requête et 15 s en tout, réponse de 64 Kio au plus, aucun texte du
 * fournisseur rendu ; seulement sur demande explicite d'un administrateur (route check).
 */
#ifndef MH_DNS_H
#define MH_DNS_H

#include <jansson.h>
#include <stddef.h>

#include "buf.h"
#include "compat.h"

/* dns_vault::seal : 0 et le texte scellé (« v1:… ») dans `out`, ou -1. */
NODISCARD int mh_dns_seal(const char *root, const char *identity, const unsigned char *secret, size_t n,
			  mh_buf *out);
/* dns_vault::open : 0 et le clair dans `out` (à effacer par l'appelant : mh_wipe), ou -1. */
NODISCARD int mh_dns_open(const char *root, const char *identity, const char *sealed, size_t sn, mh_buf *out);

/* dns_probe::check : nullptr si l'accès en lecture est vérifié, sinon le code d'échec
 * (« invalid_provider », « invalid_zone », « invalid_credentials », « transport_failed »,
 * « provider_refused », « response_too_large », « invalid_response », « zone_not_verified »,
 * « deadline_exceeded »). */
const char *mh_dns_check(const char *provider, const char *zone, const json_t *credentials);
/* check_at : idem avec l'adresse de base du fournisseur (essais : faux serveur local). */
const char *mh_dns_check_at(const char *provider, const char *zone, const json_t *credentials, const char *base);

/* Fonctions pures (essais, fuzzing). */
NODISCARD bool mh_dns_valid_zone(const char *z, size_t n);
/* cloudflare_result : nullptr si la zone est la seule, active, d'identifiant hexadécimal de 32. */
const char *mh_dns_cloudflare_result(const json_t *v, const char *zone);
/* field : valeur texte non vide, ≤ 4 096 octets, ASCII visible ; nullptr sinon. */
const char *mh_dns_field(const json_t *v, const char *name);

#endif
