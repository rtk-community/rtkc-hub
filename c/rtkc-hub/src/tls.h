/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * HTTPS de l'API des stations (crates/hub/src/tls.rs, docs/contrat-api/13-transport.md) : AC du
 * hub et certificat serveur à durée courte, renouvelé automatiquement.
 *
 * Même dossier, mêmes fichiers, même contenu que le hub Rust : ca-bundle.json (certificat et clé
 * de l'AC, 0600), server-bundle.json (certificat, clé, adresses, empreinte de l'AC, 0600), ca.pem
 * (copie publique, 0644), dossier en 0755 ; écritures atomiques (temporaire synchronisé, renommage,
 * synchronisation du dossier). Mêmes états refusés (état partiel, clé non concordante…) avec les
 * mêmes messages, même reprise de l'ancienne disposition (ca.pem + ca.key), mêmes certificats
 * (rcgen 0.14 : ECDSA P-256, numéro de série tiré de la clé publique, extensions dans l'ordre de
 * rcgen) et mêmes clés (PKCS#8 de ring). Un dossier créé par l'un est repris tel quel par l'autre.
 */
#ifndef MH_TLS_H
#define MH_TLS_H

#include <stddef.h>
#include <stdint.h>

#include <openssl/types.h>

#include "buf.h"
#include "compat.h"

#define MH_TLS_SERVER_DAYS 90
#define MH_TLS_RENEW_BEFORE_DAYS 30
#define MH_TLS_CA_DAYS 3650
#define MH_TLS_SERVER_PROFILE 2u
#define MH_TLS_CA_NAME "Hub de RTK Community - AC de station"

/* ServerMeta : ce qui peut être montré (jamais de clé). */
typedef struct {
	char **sans; /* textes (peuvent contenir \0 : longueurs dans sansl), alloués */
	size_t *sansl;
	size_t nsans;
	int64_t not_after; /* fin de validité (secondes Unix) */
	int64_t issued_at;
	uint32_t profile;
	char *ca_fp; /* ca_fingerprint_sha256 (alloué), longueur ca_fpl */
	size_t ca_fpl;
} mh_tls_meta;

/* Material : ce que le hub sert et remet. */
typedef struct {
	char *ca_pem;
	size_t ca_len;
	char fp[100]; /* empreinte SHA-256 de l'AC, « AA:BB:… » */
	char *cert_pem, *key_pem;
	size_t cert_len, key_len;
	mh_tls_meta meta;
	bool renewed; /* le certificat serveur vient d'être (ré)émis */
} mh_tls_material;

/* tls::ensure(dir, sans) : AC lue, reprise ou créée dans un dossier neuf ; certificat serveur
 * repris s'il est cohérent avec elle, sinon réémis. 0 et `m` rempli (mh_tls_material_free), ou
 * -1 et le message d'erreur du Rust (« {e:#} ») dans `err`. Journal : chaque message d'info
 * (mh_info) est aussi ajouté à `logs` s'il est fourni (une ligne par message). */
NODISCARD int mh_tls_ensure(const char *dir, char *const *sans, size_t nsans, mh_tls_material *m, mh_buf *err,
			    mh_buf *logs);
void mh_tls_material_free(mh_tls_material *m);
void mh_tls_meta_free(mh_tls_meta *meta);

/* Contexte TLS du serveur pour ce matériel (RustlsConfig::from_pem de backoffice.rs) : TLS 1.2 au
 * moins ; en TLS 1.2, ECDHE avec AES-GCM ou ChaCha20-Poly1305, comme rustls par défaut. nullptr
 * et le message si le certificat ou la clé ne se chargent pas. */
NODISCARD SSL_CTX *mh_tls_server_ctx(const mh_tls_material *m, mh_buf *err);

/* tls::public_info(dir) : faux si ca.pem ne se lit pas ou n'est pas un PEM ; sinon vrai, le
 * certificat (alloué), son empreinte, et la méta du certificat serveur si server-bundle.json se lit
 * (`*has_meta`). */
NODISCARD bool mh_tls_public(const char *dir, char **ca, size_t *cal, char fp[100], bool *has_meta,
			     mh_tls_meta *meta);

/* Lecture d'une clé privée comme rcgen::KeyPair::from_pem (ring : PKCS#8 Ed25519, ECDSA P-256 ou
 * P-384, RSA) : 0 et la clé publique brute (public_key_raw) dans `raw`, ou -1 et le texte de
 * l'erreur de rcgen (« PEM error: … », « Could not parse key pair »). */
NODISCARD int mh_tls_key_check(const char *pem, size_t n, mh_buf *raw, mh_buf *err);

#endif
