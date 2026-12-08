// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Essais du contexte TLS d'une écoute (net/tls.c, config/fichiers.c : fichiers_tls). Clés et
// certificats auto-signés faits ici à chaque essai, dans un dossier temporaire effacé ensuite
// (jamais dans Git) ; aucune connexion réseau. Le service sur TLS est essayé par
// tests/service.py (instance « tls »).

#define _POSIX_C_SOURCE 200809L

#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "config/config.h"
#include "config/fichiers.h"
#include "harnais.h"
#include "net/tls.h"

static char dossier[64];

static void chemin(char *sortie, size_t taille, const char *nom)
{
	(void)snprintf(sortie, taille, "%s/%s", dossier, nom); // noms courts, tampons de 128
}

// Clé EC P-256 et certificat auto-signé de nom commun `nom`, signé par `signataire` (sa clé
// `cle_signataire`) ou par lui-même.
[[nodiscard]] static X509 *certificat(EVP_PKEY *cle, const char *nom, X509 *signataire, EVP_PKEY *cle_signataire)
{
	X509 *x = X509_new();
	if (x == nullptr) {
		return nullptr;
	}
	bool ok = X509_set_version(x, 2) == 1 && ASN1_INTEGER_set(X509_get_serialNumber(x), 1) == 1 &&
		  X509_gmtime_adj(X509_getm_notBefore(x), -60) != nullptr &&
		  X509_gmtime_adj(X509_getm_notAfter(x), 86400) != nullptr && X509_set_pubkey(x, cle) == 1;
	X509_NAME *n = X509_get_subject_name(x);
	ok = ok && X509_NAME_add_entry_by_txt(n, "CN", MBSTRING_ASC, (const unsigned char *)nom, -1, -1, 0) == 1;
	ok = ok && X509_set_issuer_name(x, signataire != nullptr ? X509_get_subject_name(signataire) : n) == 1;
	ok = ok && X509_sign(x, cle_signataire != nullptr ? cle_signataire : cle, EVP_sha256()) > 0;
	if (!ok) {
		X509_free(x);
		return nullptr;
	}
	return x;
}

[[nodiscard]] static EVP_PKEY *cle_ec(void)
{
	return EVP_PKEY_Q_keygen(nullptr, nullptr, "EC", "P-256");
}

[[nodiscard]] static bool ecrire_cle(const char *nom, EVP_PKEY *k, const char *phrase)
{
	char c[128];
	chemin(c, sizeof c, nom);
	FILE *f = fopen(c, "w");
	if (f == nullptr) {
		return false;
	}
	bool ok = phrase == nullptr
			  ? PEM_write_PrivateKey(f, k, nullptr, nullptr, 0, nullptr, nullptr) == 1
			  : PEM_write_PrivateKey(f, k, EVP_aes_128_cbc(), (const unsigned char *)phrase, (int)strlen(phrase),
						 nullptr, nullptr) == 1;
	return fclose(f) == 0 && ok;
}

[[nodiscard]] static bool ecrire_certs(const char *nom, X509 *a, X509 *b)
{
	char c[128];
	chemin(c, sizeof c, nom);
	FILE *f = fopen(c, "w");
	if (f == nullptr) {
		return false;
	}
	bool ok = PEM_write_X509(f, a) == 1 && (b == nullptr || PEM_write_X509(f, b) == 1);
	return fclose(f) == 0 && ok;
}

[[nodiscard]] static bool ecrire_texte(const char *nom, const char *texte)
{
	char c[128];
	chemin(c, sizeof c, nom);
	FILE *f = fopen(c, "w");
	if (f == nullptr) {
		return false;
	}
	bool ok = fputs(texte, f) >= 0;
	return fclose(f) == 0 && ok;
}

// Contexte pour chaine/cle (noms dans le dossier) ; `en_cause` : nom du fichier fautif attendu
// (nullptr : accepté) ; `motif` : texte attendu dans l'erreur.
static void cas(const char *chaine, const char *cle, enum tls_version v, const char *en_cause, const char *motif)
{
	char ch[128];
	char cl[128];
	chemin(ch, sizeof ch, chaine);
	chemin(cl, sizeof cl, cle);
	const char *fautif = "?";
	struct erreur err;
	SSL_CTX *ctx = tls_contexte_serveur(ch, cl, v, &fautif, &err);
	if (en_cause == nullptr) {
		VERIFIE(ctx != nullptr);
		if (ctx == nullptr) {
			(void)fprintf(stderr, "  %s / %s : %s\n", chaine, cle, err.texte);
		}
		VERIFIE(fautif == nullptr);
	} else {
		VERIFIE(ctx == nullptr);
		char attendu[128];
		chemin(attendu, sizeof attendu, en_cause);
		VERIFIE_CHAINES(fautif, attendu);
		VERIFIE(strstr(err.texte, motif) != nullptr);
		if (strstr(err.texte, motif) == nullptr) {
			(void)fprintf(stderr, "  %s / %s : « %s » sans « %s »\n", chaine, cle, err.texte, motif);
		}
		VERIFIE(strstr(err.texte, "PRIVATE") == nullptr && strstr(err.texte, "BEGIN") == nullptr);
	}
	VERIFIE(ERR_peek_error() == 0); // file d'erreurs d'OpenSSL vidée
	SSL_CTX_free(ctx);
}

static void essai_version(void)
{
	enum tls_version v = TLS_VERSION_1_3;
	VERIFIE(tls_version_lire("1.2", &v) && v == TLS_VERSION_1_2);
	VERIFIE(tls_version_lire("1.3", &v) && v == TLS_VERSION_1_3);
	VERIFIE(!tls_version_lire("1.1", &v));
	VERIFIE(!tls_version_lire("1.0", &v));
	VERIFIE(!tls_version_lire("1.20", &v));
	VERIFIE(!tls_version_lire("", &v));
	VERIFIE(!tls_version_lire("TLSv1.2", &v));
	char t[64];
	tls_raison(0, t, sizeof t);
	VERIFIE_CHAINES(t, "aucune");
}

static void essai_contextes(void)
{
	EVP_PKEY *k1 = cle_ec();
	EVP_PKEY *k2 = cle_ec();
	EVP_PKEY *kca = cle_ec();
	VERIFIE(k1 != nullptr && k2 != nullptr && kca != nullptr);
	if (k1 == nullptr || k2 == nullptr || kca == nullptr) {
		EVP_PKEY_free(k1);
		EVP_PKEY_free(k2);
		EVP_PKEY_free(kca);
		return;
	}
	X509 *ca = certificat(kca, "ca-essai.invalid", nullptr, nullptr);
	X509 *x1 = certificat(k1, "essai.invalid", ca, kca);
	X509 *auto1 = certificat(k1, "auto.invalid", nullptr, nullptr);
	VERIFIE(ca != nullptr && x1 != nullptr && auto1 != nullptr);
	VERIFIE(ecrire_cle("k1.pem", k1, nullptr));
	VERIFIE(ecrire_cle("k2.pem", k2, nullptr));
	VERIFIE(ecrire_cle("k1-chiffree.pem", k1, "phrase-essai-factice"));
	VERIFIE(ecrire_certs("auto.pem", auto1, nullptr));
	VERIFIE(ecrire_certs("chaine.pem", x1, ca));
	VERIFIE(ecrire_texte("vide.pem", ""));
	VERIFIE(ecrire_texte("texte.pem", "pas un certificat\n"));
	// Certificat suivi de déchets PEM : intermédiaire illisible.
	char c[128];
	chemin(c, sizeof c, "chaine.pem");
	size_t n = 0;
	char *texte = harnais_lire_fichier(c, &n);
	char *casse = malloc(n + 64);
	VERIFIE(texte != nullptr && casse != nullptr);
	if (texte != nullptr && casse != nullptr) {
		// Premier certificat intact, second coupé au milieu de son corps.
		const char *second = strstr(texte + 1, "-----BEGIN CERTIFICATE-----");
		VERIFIE(second != nullptr);
		if (second != nullptr) {
			size_t garde = (size_t)(second - texte) + 60;
			memcpy(casse, texte, garde);
			(void)snprintf(casse + garde, 64, "\n-----END CERTIFICATE-----\n"); // 27 octets
			VERIFIE(ecrire_texte("chaine-cassee.pem", casse));
		}
	}
	free(texte);
	free(casse);

	// Accepté : auto-signé ; chaîne avec intermédiaire ; TLS 1.3 au moins.
	cas("auto.pem", "k1.pem", TLS_VERSION_1_2, nullptr, nullptr);
	cas("chaine.pem", "k1.pem", TLS_VERSION_1_2, nullptr, nullptr);
	cas("chaine.pem", "k1.pem", TLS_VERSION_1_3, nullptr, nullptr);
	// Refusés : fichier absent, vide, autre texte, dossier, FIFO (sans attente), intermédiaire
	// cassé ; clé absente, d'un autre certificat, chiffrée (jamais de phrase demandée).
	cas("absent.pem", "k1.pem", TLS_VERSION_1_2, "absent.pem", "chaîne de certificats");
	cas("vide.pem", "k1.pem", TLS_VERSION_1_2, "vide.pem", "chaîne de certificats illisible");
	cas("texte.pem", "k1.pem", TLS_VERSION_1_2, "texte.pem", "chaîne de certificats illisible");
	cas("chaine-cassee.pem", "k1.pem", TLS_VERSION_1_2, "chaine-cassee.pem", "intermédiaire illisible");
	char sous[128];
	chemin(sous, sizeof sous, "sous-dossier");
	VERIFIE(mkdir(sous, 0700) == 0);
	cas("sous-dossier", "k1.pem", TLS_VERSION_1_2, "sous-dossier", "chaîne de certificats");
	char fifo[128];
	chemin(fifo, sizeof fifo, "fifo.pem");
	VERIFIE(mkfifo(fifo, 0600) == 0);
	cas("fifo.pem", "k1.pem", TLS_VERSION_1_2, "fifo.pem", "chaîne de certificats");
	cas("auto.pem", "fifo.pem", TLS_VERSION_1_2, "fifo.pem", "clé privée");
	cas("auto.pem", "absente.pem", TLS_VERSION_1_2, "absente.pem", "clé privée");
	cas("auto.pem", "k2.pem", TLS_VERSION_1_2, "k2.pem", "ne correspond pas au certificat");
	cas("auto.pem", "k1-chiffree.pem", TLS_VERSION_1_2, "k1-chiffree.pem", "clé privée illisible");
	cas("auto.pem", "auto.pem", TLS_VERSION_1_2, "auto.pem", "clé privée illisible");
	cas("k1.pem", "k1.pem", TLS_VERSION_1_2, "k1.pem", "chaîne de certificats illisible");

	X509_free(ca);
	X509_free(x1);
	X509_free(auto1);
	EVP_PKEY_free(k1);
	EVP_PKEY_free(k2);
	EVP_PKEY_free(kca);
}

// fichiers_tls : chemins relatifs au dossier de caster.yaml, version minimale, message.
static void essai_fichiers_tls(void)
{
	char config[128];
	chemin(config, sizeof config, "caster.yaml");
	struct cfg_listen l = {.ligne = 3, .tls = true};
	char ch[] = "auto.pem";
	char cl[] = "k1.pem";
	char v13[] = "1.3";
	char v11[] = "1.1";
	l.tls_full_certificate_chain = ch;
	l.tls_private_key = cl;
	char *en_cause = nullptr;
	struct erreur err;
	SSL_CTX *ctx = fichiers_tls(config, &l, &en_cause, &err, nullptr);
	VERIFIE(ctx != nullptr && en_cause == nullptr);
	VERIFIE_ENTIERS(ctx != nullptr ? SSL_CTX_get_min_proto_version(ctx) : 0, TLS1_2_VERSION);
	SSL_CTX_free(ctx);
	l.tls_min_version = v13;
	ctx = fichiers_tls(config, &l, &en_cause, &err, nullptr);
	VERIFIE_ENTIERS(ctx != nullptr ? SSL_CTX_get_min_proto_version(ctx) : 0, TLS1_3_VERSION);
	VERIFIE(ctx != nullptr && (SSL_CTX_get_options(ctx) & SSL_OP_NO_COMPRESSION) != 0);
	SSL_CTX_free(ctx);
	l.tls_min_version = v11;
	ctx = fichiers_tls(config, &l, &en_cause, &err, nullptr);
	VERIFIE(ctx == nullptr && en_cause == nullptr && strstr(err.texte, "tls_min_version") != nullptr);
	l.tls_min_version = nullptr;
	char k2[] = "k2.pem";
	l.tls_private_key = k2;
	ctx = fichiers_tls(config, &l, &en_cause, &err, nullptr);
	char attendu[128];
	chemin(attendu, sizeof attendu, "k2.pem");
	VERIFIE(ctx == nullptr);
	VERIFIE_CHAINES(en_cause, attendu);
	free(en_cause);
}

// Poignée de main en mémoire (paire de BIO) entre un client et le contexte du caster.
static int hellos_serveur;  // ServerHello envoyés par le caster
static int alertes_reneg;   // alertes no_renegotiation envoyées par le caster

static void messages_serveur(int ecrit, int version, int type, const void *buf, size_t n, SSL *ssl, void *arg)
{
	(void)version;
	(void)ssl;
	(void)arg;
	const unsigned char *o = buf;
	if (ecrit == 0 || n < 2) {
		return;
	}
	if (type == SSL3_RT_HANDSHAKE && o[0] == SSL3_MT_SERVER_HELLO) {
		hellos_serveur++;
	}
	if (type == SSL3_RT_ALERT && o[1] == SSL_AD_NO_RENEGOTIATION) {
		alertes_reneg++;
	}
}

// Fait avancer client et serveur jusqu'à la fin des deux poignées de main ou une erreur. Vrai si
// les deux ont fini.
[[nodiscard]] static bool echanger(SSL *cli, SSL *srv)
{
	for (int k = 0; k < 64; k++) {
		int a = SSL_do_handshake(cli);
		int b = SSL_do_handshake(srv);
		if (a == 1 && b == 1) {
			return true;
		}
		int ea = a == 1 ? SSL_ERROR_NONE : SSL_get_error(cli, a);
		int eb = b == 1 ? SSL_ERROR_NONE : SSL_get_error(srv, b);
		bool attente = (ea == SSL_ERROR_NONE || ea == SSL_ERROR_WANT_READ || ea == SSL_ERROR_WANT_WRITE) &&
			       (eb == SSL_ERROR_NONE || eb == SSL_ERROR_WANT_READ || eb == SSL_ERROR_WANT_WRITE);
		if (!attente) {
			return false;
		}
	}
	return false;
}

[[nodiscard]] static SSL *serveur(SSL_CTX *ctx, SSL **cli, SSL_CTX *cctx)
{
	SSL *srv = SSL_new(ctx);
	*cli = SSL_new(cctx);
	BIO *b1 = nullptr;
	BIO *b2 = nullptr;
	if (srv == nullptr || *cli == nullptr || BIO_new_bio_pair(&b1, 0, &b2, 0) != 1) {
		SSL_free(srv);
		SSL_free(*cli);
		*cli = nullptr;
		return nullptr;
	}
	SSL_set_bio(srv, b1, b1);
	SSL_set_bio(*cli, b2, b2);
	SSL_set_accept_state(srv);
	SSL_set_connect_state(*cli);
	SSL_set_msg_callback(srv, messages_serveur);
	return srv;
}

// Client limité à `suites` (TLS 1.2 seulement si `v12`) : la poignée de main aboutit-elle ?
[[nodiscard]] static bool admis(SSL_CTX *ctx, const char *suites, bool v12)
{
	SSL_CTX *cctx = SSL_CTX_new(TLS_client_method());
	if (cctx == nullptr) {
		return false;
	}
	(void)SSL_CTX_set_security_level(cctx, 0);
	if (v12) {
		(void)SSL_CTX_set_max_proto_version(cctx, TLS1_2_VERSION);
	}
	bool ok = suites == nullptr || SSL_CTX_set_cipher_list(cctx, suites) == 1;
	SSL *cli = nullptr;
	SSL *srv = ok ? serveur(ctx, &cli, cctx) : nullptr;
	ok = srv != nullptr && echanger(cli, srv);
	SSL_free(cli);
	SSL_free(srv);
	SSL_CTX_free(cctx);
	ERR_clear_error();
	return ok;
}

static void essai_suites(void)
{
	EVP_PKEY *k = EVP_RSA_gen(2048);
	EVP_PKEY *ke = cle_ec();
	X509 *x = k != nullptr ? certificat(k, "rsa.invalid", nullptr, nullptr) : nullptr;
	X509 *xe = ke != nullptr ? certificat(ke, "ec.invalid", nullptr, nullptr) : nullptr;
	VERIFIE(x != nullptr && xe != nullptr);
	VERIFIE(ecrire_cle("rsa-cle.pem", k, nullptr) && ecrire_certs("rsa.pem", x, nullptr));
	VERIFIE(ecrire_cle("ec-cle.pem", ke, nullptr) && ecrire_certs("ec.pem", xe, nullptr));
	char ch[128];
	char cl[128];
	struct erreur err;
	chemin(ch, sizeof ch, "rsa.pem");
	chemin(cl, sizeof cl, "rsa-cle.pem");
	SSL_CTX *rsa = tls_contexte_serveur(ch, cl, TLS_VERSION_1_2, nullptr, &err);
	chemin(ch, sizeof ch, "ec.pem");
	chemin(cl, sizeof cl, "ec-cle.pem");
	SSL_CTX *ec = tls_contexte_serveur(ch, cl, TLS_VERSION_1_2, nullptr, &err);
	VERIFIE(rsa != nullptr && ec != nullptr);
	if (rsa != nullptr && ec != nullptr) {
		// Admis : TLS 1.3 par défaut, ECDHE + AEAD en TLS 1.2.
		VERIFIE(admis(rsa, nullptr, false));
		VERIFIE(admis(rsa, "ECDHE-RSA-AES128-GCM-SHA256", true));
		VERIFIE(admis(rsa, "ECDHE-RSA-AES256-GCM-SHA384", true));
		VERIFIE(admis(rsa, "ECDHE-RSA-CHACHA20-POLY1305", true));
		VERIFIE(admis(ec, "ECDHE-ECDSA-AES128-GCM-SHA256", true));
		VERIFIE(admis(ec, "ECDHE-ECDSA-CHACHA20-POLY1305", true));
		// Refusés : échange de clé RSA (même en AEAD), CBC (même avec ECDHE), DHE, 3DES.
		VERIFIE(!admis(rsa, "AES128-GCM-SHA256", true));
		VERIFIE(!admis(rsa, "AES256-SHA", true));
		VERIFIE(!admis(rsa, "ECDHE-RSA-AES128-SHA", true));
		VERIFIE(!admis(rsa, "ECDHE-RSA-AES256-SHA384", true));
		VERIFIE(!admis(ec, "ECDHE-ECDSA-AES128-SHA256", true));
		VERIFIE(!admis(rsa, "DHE-RSA-AES128-GCM-SHA256", true));
		VERIFIE(!admis(rsa, "DES-CBC3-SHA", true));

		// Renégociation demandée par le client (TLS 1.2) : jamais menée par le caster.
		SSL_CTX *cctx = SSL_CTX_new(TLS_client_method());
		VERIFIE(cctx != nullptr && SSL_CTX_set_max_proto_version(cctx, TLS1_2_VERSION) == 1);
		SSL *cli = nullptr;
		SSL *srv = cctx != nullptr ? serveur(rsa, &cli, cctx) : nullptr;
		hellos_serveur = 0;
		alertes_reneg = 0;
		VERIFIE(srv != nullptr && echanger(cli, srv));
		VERIFIE_ENTIERS(hellos_serveur, 1);
		if (srv != nullptr) {
			VERIFIE(SSL_renegotiate(cli) == 1);
			unsigned char o[16];
			for (int k2 = 0; k2 < 16; k2++) {
				(void)SSL_do_handshake(cli);
				(void)SSL_read(srv, o, sizeof o);
				(void)SSL_read(cli, o, sizeof o);
			}
			VERIFIE_ENTIERS(hellos_serveur, 1); // pas de seconde poignée de main côté caster
			VERIFIE_ENTIERS(alertes_reneg, 1);  // refus annoncé au client
			VERIFIE(SSL_renegotiate_pending(cli) == 1);
		}
		SSL_free(cli);
		SSL_free(srv);
		SSL_CTX_free(cctx);
		ERR_clear_error();
	}
	SSL_CTX_free(rsa);
	SSL_CTX_free(ec);
	X509_free(x);
	X509_free(xe);
	EVP_PKEY_free(k);
	EVP_PKEY_free(ke);
}

// Droits de la clé : lisible par le groupe ou les autres, signalé (fichiers_tls).
static void essai_droits(void)
{
	char config[128];
	chemin(config, sizeof config, "caster.yaml");
	char cle[128];
	chemin(cle, sizeof cle, "k1.pem");
	char ch[] = "auto.pem";
	char cl[] = "k1.pem";
	struct cfg_listen l = {.ligne = 3, .tls = true, .tls_full_certificate_chain = ch, .tls_private_key = cl};
	char *en_cause = nullptr;
	struct erreur err;
	static const unsigned int MODES[] = {0600, 0400, 0640, 0604, 0644};
	for (size_t k = 0; k < sizeof MODES / sizeof MODES[0]; k++) {
		VERIFIE(chmod(cle, MODES[k]) == 0);
		unsigned int droits = 1234;
		SSL_CTX *ctx = fichiers_tls(config, &l, &en_cause, &err, &droits);
		VERIFIE(ctx != nullptr);
		VERIFIE_ENTIERS(droits, (MODES[k] & 077) != 0 ? MODES[k] : 0);
		SSL_CTX_free(ctx);
	}
	VERIFIE(chmod(cle, 0600) == 0);
}

// caster.yaml : tls_min_version, tls avec proxy_protocol.
static void essai_config(void)
{
	static const struct {
		const char *texte;
		bool ok;
		const char *motif;
	} CAS[] = {
		{"listen:\n  - ip: ::0\n    tls: true\n    tls_full_certificate_chain: c\n    tls_private_key: k\n", true, ""},
		{"listen:\n  - ip: ::0\n    tls: true\n    tls_full_certificate_chain: c\n    tls_private_key: k\n"
		 "    tls_min_version: 1.3\n",
		 true, ""},
		{"listen:\n  - ip: ::0\n    tls: true\n    tls_full_certificate_chain: c\n    tls_private_key: k\n"
		 "    tls_min_version: \"1.2\"\n",
		 true, ""},
		{"listen:\n  - ip: ::0\n    tls: true\n    tls_full_certificate_chain: c\n    tls_private_key: k\n"
		 "    tls_min_version: 1.1\n",
		 false, "« listen.tls_min_version » : « 1.2 » ou « 1.3 » attendu"},
		{"listen:\n  - ip: ::0\n    tls: true\n    tls_full_certificate_chain: c\n    tls_private_key: k\n"
		 "    tls_min_version: 1.0\n",
		 false, "tls_min_version"},
		{"listen:\n  - ip: ::0\n    tls: true\n    tls_full_certificate_chain: c\n    tls_private_key: k\n"
		 "    proxy_protocol: true\n",
		 false, "« proxy_protocol » non admis avec « tls »"},
		{"listen:\n  - ip: ::0\n    proxy_protocol: true\n", true, ""},
	};
	for (size_t k = 0; k < sizeof CAS / sizeof CAS[0]; k++) {
		struct caster_config c;
		struct erreur err;
		bool ok = config_lire_texte(CAS[k].texte, strlen(CAS[k].texte), &c, &err);
		VERIFIE(ok == CAS[k].ok);
		if (ok) {
			config_liberer(&c);
		} else {
			VERIFIE(strstr(err.texte, CAS[k].motif) != nullptr);
			if (strstr(err.texte, CAS[k].motif) == nullptr) {
				(void)fprintf(stderr, "  cas %zu : « %s »\n", k, err.texte);
			}
		}
	}
}

static void nettoyer(void)
{
	static const char *const NOMS[] = {"k1.pem",	     "k2.pem",	       "k1-chiffree.pem",
					   "auto.pem",	     "chaine.pem",     "vide.pem",
					   "texte.pem",	     "chaine-cassee.pem", "fifo.pem",
					   "rsa.pem",	     "rsa-cle.pem",    "ec.pem",
					   "ec-cle.pem"};
	char c[128];
	for (size_t k = 0; k < sizeof NOMS / sizeof NOMS[0]; k++) {
		chemin(c, sizeof c, NOMS[k]);
		(void)unlink(c);
	}
	chemin(c, sizeof c, "sous-dossier");
	(void)rmdir(c);
	(void)rmdir(dossier);
}

int main(void) // nodiscard: non, point d'entrée du programme
{
	(void)snprintf(dossier, sizeof dossier, "/tmp/caster-tls-XXXXXX");
	if (mkdtemp(dossier) == nullptr) {
		perror("mkdtemp");
		return 1;
	}
	ESSAI(essai_version);
	ESSAI(essai_contextes);
	ESSAI(essai_fichiers_tls);
	ESSAI(essai_config);
	ESSAI(essai_suites);
	ESSAI(essai_droits);
	nettoyer();
	return harnais_bilan();
}
