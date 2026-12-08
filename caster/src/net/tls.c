// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Contexte TLS d'une écoute. Les fichiers sont lus par fichier_lire (fichier ordinaire seul,
// taille bornée : une FIFO nommée par erreur ne bloque pas le démarrage) puis décodés en
// mémoire ; la clé privée n'est jamais demandée au terminal (phrase de passe refusée).

#define _POSIX_C_SOURCE 200809L

#include "net/tls.h"

#include <openssl/bio.h>
#include <openssl/crypto.h>
#include <openssl/err.h>
#include <openssl/pem.h>
#include <openssl/x509.h>
#include <openssl/x509err.h>
#include <stdio.h>
#include <string.h>

#include "commun/fichier.h"

[[nodiscard]] bool tls_version_lire(const char *texte, enum tls_version *v)
{
	if (strcmp(texte, "1.2") == 0) {
		*v = TLS_VERSION_1_2;
		return true;
	}
	if (strcmp(texte, "1.3") == 0) {
		*v = TLS_VERSION_1_3;
		return true;
	}
	return false;
}

void tls_raison(unsigned long code, char *texte, size_t taille)
{
	if (code == 0) {
		(void)snprintf(texte, taille, "aucune"); // tronqué au besoin : texte de journal
		return;
	}
	const char *r = ERR_reason_error_string(code);
	if (r != nullptr) {
		(void)snprintf(texte, taille, "%s", r);
	} else {
		(void)snprintf(texte, taille, "code %08lx", code);
	}
}

// Raison de la dernière erreur d'OpenSSL (la plus récente), puis file vidée.
static void derniere_raison(char *texte, size_t taille)
{
	unsigned long code = ERR_peek_last_error();
	tls_raison(code, texte, taille);
	ERR_clear_error();
}

// Phrase de passe : jamais demandée (pas de terminal pour un service) ; une clé chiffrée est
// refusée.
[[nodiscard]] static int sans_phrase(char *tampon, int taille, int ecriture, void *arg)
{
	(void)tampon;
	(void)taille;
	(void)ecriture;
	(void)arg;
	return -1;
}

// Charge la chaîne : premier certificat celui du serveur, les suivants en intermédiaires.
[[nodiscard]] static bool charger_chaine(SSL_CTX *ctx, const char *texte, size_t n, struct erreur *err)
{
	char raison[128];
	BIO *bio = BIO_new_mem_buf(texte, (int)n);
	if (bio == nullptr) {
		erreur_fixer(err, 0, "chaîne de certificats : mémoire épuisée");
		return false;
	}
	X509 *x = PEM_read_bio_X509(bio, nullptr, sans_phrase, nullptr);
	if (x == nullptr) {
		derniere_raison(raison, sizeof raison);
		erreur_fixer(err, 0, "chaîne de certificats illisible (aucun certificat PEM : %s)", raison);
		BIO_free(bio);
		return false;
	}
	bool ok = SSL_CTX_use_certificate(ctx, x) == 1;
	X509_free(x);
	if (!ok) {
		derniere_raison(raison, sizeof raison);
		erreur_fixer(err, 0, "certificat refusé (%s)", raison);
		BIO_free(bio);
		return false;
	}
	for (;;) {
		X509 *i = PEM_read_bio_X509(bio, nullptr, sans_phrase, nullptr);
		if (i == nullptr) {
			// Fin du fichier : « no start line » attendu ; toute autre raison est une faute.
			unsigned long e = ERR_peek_last_error();
			if (ERR_GET_LIB(e) == ERR_LIB_PEM && ERR_GET_REASON(e) == PEM_R_NO_START_LINE) {
				ERR_clear_error();
				break;
			}
			derniere_raison(raison, sizeof raison);
			erreur_fixer(err, 0, "chaîne de certificats : certificat intermédiaire illisible (%s)", raison);
			BIO_free(bio);
			return false;
		}
		if (SSL_CTX_add0_chain_cert(ctx, i) != 1) {
			X509_free(i);
			derniere_raison(raison, sizeof raison);
			erreur_fixer(err, 0, "chaîne de certificats : intermédiaire refusé (%s)", raison);
			BIO_free(bio);
			return false;
		}
	}
	BIO_free(bio);
	return true;
}

[[nodiscard]] static bool charger_cle(SSL_CTX *ctx, const char *texte, size_t n, struct erreur *err)
{
	char raison[128];
	BIO *bio = BIO_new_mem_buf(texte, (int)n);
	if (bio == nullptr) {
		erreur_fixer(err, 0, "clé privée : mémoire épuisée");
		return false;
	}
	EVP_PKEY *k = PEM_read_bio_PrivateKey(bio, nullptr, sans_phrase, nullptr);
	BIO_free(bio);
	if (k == nullptr) {
		derniere_raison(raison, sizeof raison);
		erreur_fixer(err, 0, "clé privée illisible (PEM sans phrase de passe attendu : %s)", raison);
		return false;
	}
	bool ok = SSL_CTX_use_PrivateKey(ctx, k) == 1;
	EVP_PKEY_free(k);
	if (!ok) {
		unsigned long e = ERR_peek_last_error();
		if (ERR_GET_LIB(e) == ERR_LIB_X509 &&
		    (ERR_GET_REASON(e) == X509_R_KEY_VALUES_MISMATCH || ERR_GET_REASON(e) == X509_R_KEY_TYPE_MISMATCH)) {
			ERR_clear_error();
			erreur_fixer(err, 0, "la clé privée ne correspond pas au certificat");
			return false;
		}
		derniere_raison(raison, sizeof raison);
		erreur_fixer(err, 0, "clé privée refusée (%s)", raison);
		return false;
	}
	if (SSL_CTX_check_private_key(ctx) != 1) {
		ERR_clear_error();
		erreur_fixer(err, 0, "la clé privée ne correspond pas au certificat");
		return false;
	}
	return true;
}

[[nodiscard]] SSL_CTX *tls_contexte_serveur(const char *chaine, const char *cle, enum tls_version version_min,
					    const char **en_cause, struct erreur *err)
{
	erreur_effacer(err);
	if (en_cause != nullptr) {
		*en_cause = nullptr;
	}
	ERR_clear_error();
	SSL_CTX *ctx = SSL_CTX_new(TLS_server_method());
	if (ctx == nullptr) {
		ERR_clear_error();
		erreur_fixer(err, 0, "contexte TLS : mémoire épuisée");
		return nullptr;
	}
	// TLS 1.2 au moins, quoi que dise la configuration d'OpenSSL du système ; pas de compression
	// (CRIME) ni de renégociation demandée par le client ; tampons rendus entre deux échanges
	// (beaucoup de rovers inactifs : quelques dizaines de Kio de moins chacun). Un client qui
	// coupe TCP sans close_notify (la plupart des récepteurs) donne une fin lue, comme en clair,
	// et non une erreur de protocole (OpenSSL 3) : le flux NTRIP n'a pas de fin à protéger (les
	// trames RTCM portent leur CRC, une réponse HTTP sa longueur).
	int v = version_min == TLS_VERSION_1_3 ? TLS1_3_VERSION : TLS1_2_VERSION;
	if (SSL_CTX_set_min_proto_version(ctx, v) != 1) {
		ERR_clear_error();
		SSL_CTX_free(ctx);
		erreur_fixer(err, 0, "contexte TLS : version minimale refusée par OpenSSL");
		return nullptr;
	}
	(void)SSL_CTX_set_options(ctx, SSL_OP_NO_COMPRESSION | SSL_OP_NO_RENEGOTIATION | SSL_OP_CIPHER_SERVER_PREFERENCE |
					  SSL_OP_IGNORE_UNEXPECTED_EOF);
	// Suites de TLS 1.2 fixées : échange de clé ECDHE seulement (secret persistant), chiffrement
	// AEAD seulement (AES-GCM, ChaCha20-Poly1305) ; ni échange RSA, ni CBC. Celles de TLS 1.3
	// restent celles d'OpenSSL (toutes AEAD).
	if (SSL_CTX_set_cipher_list(ctx, TLS_SUITES_12) != 1) {
		ERR_clear_error();
		SSL_CTX_free(ctx);
		erreur_fixer(err, 0, "contexte TLS : suites de chiffrement refusées par OpenSSL");
		return nullptr;
	}
	(void)SSL_CTX_set_mode(ctx, SSL_MODE_RELEASE_BUFFERS | SSL_MODE_ENABLE_PARTIAL_WRITE |
					   SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);

	char *texte = nullptr;
	size_t n = 0;
	bool ok = fichier_lire(chaine, TLS_PEM_MAX, &texte, &n, err);
	if (!ok) {
		char t[ERREUR_TEXTE_MAX];
		(void)snprintf(t, sizeof t, "%s", err->texte); // même taille : jamais tronqué
		erreur_fixer(err, 0, "chaîne de certificats : %s", t);
	} else {
		ok = charger_chaine(ctx, texte, n, err);
	}
	fichier_liberer(texte, n);
	if (!ok) {
		if (en_cause != nullptr) {
			*en_cause = chaine;
		}
		SSL_CTX_free(ctx);
		ERR_clear_error();
		return nullptr;
	}
	texte = nullptr;
	n = 0;
	ok = fichier_lire(cle, TLS_PEM_MAX, &texte, &n, err);
	if (!ok) {
		char t[ERREUR_TEXTE_MAX];
		(void)snprintf(t, sizeof t, "%s", err->texte); // même taille : jamais tronqué
		erreur_fixer(err, 0, "clé privée : %s", t);
	} else {
		ok = charger_cle(ctx, texte, n, err);
	}
	fichier_liberer(texte, n); // effacé : la clé privée est un secret
	if (!ok) {
		if (en_cause != nullptr) {
			*en_cause = cle;
		}
		SSL_CTX_free(ctx);
		ERR_clear_error();
		return nullptr;
	}
	ERR_clear_error();
	return ctx;
}
