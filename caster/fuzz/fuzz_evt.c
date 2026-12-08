// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Cible libFuzzer : entrées nouvelles du module des événements (docs/contrats/evenements.md).
//   1. le fichier des clés (lu sur disque) : evt_cles_lire_texte ne doit jamais accepter autre
//      chose que la forme exacte, et rien n'est gardé après un refus ;
//   2. les textes venus d'un client qui entrent dans un événement (point de montage, choisi par
//      une source avec le joker) : le message reste un JSON ASCII de 2 048 octets au plus, sa
//      preuve est juste, et le montage n'y entre jamais au-delà de 128 octets.
// Premier octet : choix de l'essai.

#define _POSIX_C_SOURCE 200809L

#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "evt/evt.h"

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille);

static void essai_cles(const char *t, size_t n)
{
	struct evt_cles c;
	struct erreur err;
	if (!evt_cles_lire_texte(t, n, &c, &err)) {
		static const struct evt_cles vide = {};
		if (!erreur_presente(&err) || memcmp(&c, &vide, sizeof c) != 0) {
			abort();
		}
		return;
	}
	// Accepté : 152 octets exactement, fin de ligne finale, date valide.
	int64_t j;
	if (n != 152 || t[n - 1] != '\n' || !evt_jours(c.date, &j) || memcmp(t, "caster-evt-1 ", 13) != 0) {
		abort();
	}
	evt_cles_effacer(&c);
}

static void essai_message(const char *t, size_t n)
{
	char montage[4096];
	size_t l = n < sizeof montage - 1 ? n : sizeof montage - 1;
	memcpy(montage, t, l);
	montage[l] = '\0';
	struct evt_contexte x = {};
	snprintf(x.caster, sizeof x.caster, "essai");
	snprintf(x.instance, sizeof x.instance, "0123456789abcdef");
	memset(x.cles.preuve, 0x22, EVT_CLE_OCTETS);
	memcpy(x.cles.date, "20261201", 9);
	struct evt e;
	evt_preparer(&e, EVT_ACCES_REFUS, EVT_MOD_ACCES, "montage_pris");
	e.role = "source";
	e.montage = montage;
	char m[EVT_TAILLE_MAX];
	size_t k;
	if (!evt_ecrire(&x, &e, "2026-12-01T10:00:00.123Z", m, sizeof m, &k)) {
		abort(); // un montage, même de 4 Kio, tient toujours (coupé à 128 octets)
	}
	size_t guillemets = 0;
	for (size_t i = 0; i < k; i++) {
		unsigned char o = (unsigned char)m[i];
		if (o < 0x20 || o > 0x7e) {
			abort();
		}
		if (o == '"' && (i == 0 || m[i - 1] != '\\')) {
			guillemets++;
		}
		if (o == '\\' && (i + 1 >= k || m[i + 1] != 'u')) {
			abort(); // seul échappement écrit : \u00XX
		}
	}
	if (guillemets % 2 != 0 || m[0] != '{' || m[k - 1] != '}') {
		abort();
	}
	const char *p = strstr(m, ",\"preuve\":\"");
	if (p == nullptr || (size_t)(m + k - p) != 11 + 64 + 2) {
		abort();
	}
	unsigned char mac[EVP_MAX_MD_SIZE];
	unsigned int lm = 0;
	if (HMAC(EVP_sha256(), x.cles.preuve, EVT_CLE_OCTETS, (const unsigned char *)m, (size_t)(p - m), mac, &lm) ==
		    nullptr ||
	    lm != 32) {
		abort();
	}
	static const char HEX[] = "0123456789abcdef";
	for (size_t i = 0; i < 32; i++) {
		if (p[11 + 2 * i] != HEX[mac[i] >> 4] || p[12 + 2 * i] != HEX[mac[i] & 15]) {
			abort();
		}
	}
}

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille) // nodiscard: non, appelée par libFuzzer
{
	if (taille == 0) {
		return 0;
	}
	const char *t = (const char *)donnees + 1;
	if (donnees[0] & 1) {
		essai_cles(t, taille - 1);
	} else {
		essai_message(t, taille - 1);
	}
	return 0;
}
