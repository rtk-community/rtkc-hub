// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Contexte TLS d'une écoute (étape 9, docs/contrats/caster-yaml.md § listen) : chaîne de
// certificats et clé privée lues en PEM depuis des fichiers ordinaires (lecture bornée), TLS 1.2
// au moins. OpenSSL 3 (libssl).

#ifndef CASTER_NET_TLS_H
#define CASTER_NET_TLS_H

#include <openssl/ssl.h>
#include <stddef.h>

#include "commun/erreur.h"

enum {
	TLS_PEM_MAX = 1 << 20, // taille maximale d'un fichier PEM (chaîne ou clé)
};

// Suites de chiffrement de TLS 1.2 (forme d'OpenSSL) : ECDHE et AEAD seulement.
#define TLS_SUITES_12                                                                              \
	"ECDHE-ECDSA-AES128-GCM-SHA256:ECDHE-RSA-AES128-GCM-SHA256:ECDHE-ECDSA-AES256-GCM-SHA384:"   \
	"ECDHE-RSA-AES256-GCM-SHA384:ECDHE-ECDSA-CHACHA20-POLY1305:ECDHE-RSA-CHACHA20-POLY1305"

// Version minimale admise, lue dans caster.yaml (« 1.2 » ou « 1.3 »).
enum tls_version {
	TLS_VERSION_1_2,
	TLS_VERSION_1_3,
};

// Lit « 1.2 » ou « 1.3 » ; faux pour tout autre texte.
[[nodiscard]] bool tls_version_lire(const char *texte, enum tls_version *v);

// Contexte serveur : `chaine` (certificat du serveur puis intermédiaires, PEM) et `cle` (clé
// privée PEM, sans phrase de passe), TLS `version_min` au moins (jamais moins que 1.2).
// nullptr si refusé : `err` dit quel fichier (« chaîne » ou « clé ») et pourquoi, sans rien
// recopier du contenu ; `*en_cause` (facultatif) reçoit `chaine` ou `cle`. La file d'erreurs
// d'OpenSSL est vidée dans tous les cas. Le tampon de la clé est effacé avant d'être libéré.
[[nodiscard]] SSL_CTX *tls_contexte_serveur(const char *chaine, const char *cle, enum tls_version version_min,
					    const char **en_cause, struct erreur *err);

// Raison courte d'un code d'erreur d'OpenSSL (« unsupported protocol », « http request »…), ou
// « code XXXXXXXX » si OpenSSL n'en a pas ; « aucune » pour 0.
void tls_raison(unsigned long code, char *texte, size_t taille);

#endif
