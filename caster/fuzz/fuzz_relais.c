// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Cible libFuzzer : entrées nouvelles de caster-nats (src/nats/relais.c). Premier octet : choix.
//   0. message reçu sur la prise : jamais de sujet hors « caster.essai.<type du contrat> » ;
//      verdict OK seulement pour un objet JSON au bon nom ; message de plus de 2 048 octets
//      toujours refusé ; puis passage par la file bornée (capacité 2) ;
//   1. configuration : acceptée seulement avec les clés obligatoires et une url tls:// ;
//   2. fichier des identifiants : utilisateur et mot de passe non vides, sans octet de contrôle.

#define _POSIX_C_SOURCE 200809L

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "nats/relais.h"

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille);

static void essai_message(const char *t, size_t n)
{
	char s[RELAIS_SUJET_MAX];
	enum relais_verdict v = relais_sujet(t, n, "essai", s);
	if (n > RELAIS_MESSAGE_MAX && v != RELAIS_TROP_GROS) {
		abort();
	}
	if (v != RELAIS_OK) {
		if (s[0] != '\0') {
			abort();
		}
		return;
	}
	static const char *const TYPES[] = {"source.up",   "source.down", "rover.connect",   "rover.disconnect",
					    "acces.refus", "acces.ban",	  "acces.unban",     "config.revision",
					    "alerte",      "rovers.totaux"};
	bool connu = false;
	for (size_t k = 0; k < sizeof TYPES / sizeof TYPES[0]; k++) {
		if (strncmp(s, "caster.essai.", 13) == 0 && strcmp(s + 13, TYPES[k]) == 0) {
			connu = true;
		}
	}
	if (!connu) {
		abort();
	}
	struct relais_file f;
	if (!relais_file_init(&f, 2)) {
		return;
	}
	for (int k = 0; k < 3; k++) {
		(void)relais_file_ajouter(&f, s, t, n);
	}
	const struct relais_element *e = relais_file_tete(&f);
	if (f.nb != 2 || f.jetes != 1 || e == nullptr || e->n != n || memcmp(e->octets, t, n) != 0) {
		abort();
	}
	relais_file_liberer(&f);
}

static void essai_config(const char *t, size_t n)
{
	struct relais_config c;
	struct erreur err;
	if (!relais_config_lire_texte(t, n, &c, &err)) {
		if (c.socket != nullptr || c.url != nullptr || !erreur_presente(&err)) {
			abort();
		}
		return;
	}
	if (c.socket == nullptr || c.name == nullptr || c.ca_file == nullptr || c.url == nullptr ||
	    strncmp(c.url, "tls://", 6) != 0 || strchr(c.url, '@') != nullptr || c.queue_max < 1 ||
	    c.queue_max > RELAIS_FILE_MAX || (c.cert_file == nullptr) != (c.key_file == nullptr)) {
		abort();
	}
	relais_config_liberer(&c);
}

static void essai_identifiants(const char *t, size_t n)
{
	char *u;
	char *p;
	struct erreur err;
	if (!relais_identifiants_lire_texte(t, n, &u, &p, &err)) {
		if (u != nullptr || p != nullptr) {
			abort();
		}
		return;
	}
	if (u[0] == '\0' || p[0] == '\0' || strchr(u, ':') != nullptr) {
		abort();
	}
	for (const char *q = p; *q != '\0'; q++) {
		if ((unsigned char)*q < 0x20 || *q == 0x7f) {
			abort();
		}
	}
	relais_identifiants_liberer(u, p);
}

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille) // nodiscard: non, appelée par libFuzzer
{
	if (taille == 0) {
		return 0;
	}
	const char *t = (const char *)donnees + 1;
	size_t n = taille - 1;
	switch (donnees[0] % 3) {
	case 0:
		essai_message(t, n);
		break;
	case 1:
		essai_config(t, n);
		break;
	default:
		essai_identifiants(t, n);
		break;
	}
	return 0;
}
