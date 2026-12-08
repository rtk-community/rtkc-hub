// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community

#define _POSIX_C_SOURCE 200809L

#include "acces/blocklist.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

#include "commun/nombre.h"
#include "net/adresse.h"

[[nodiscard]] static bool est_blanc(char c)
{
	return c == ' ' || c == '\t';
}

// Vrai si les bits de `a` au-delà des `longueur` premiers sont nuls.
[[nodiscard]] static bool aligne(const unsigned char *a, unsigned int taille, unsigned int longueur)
{
	for (unsigned int bit = longueur; bit < taille * 8; bit++) {
		if ((a[bit / 8] >> (7 - bit % 8)) & 1U) {
			return false;
		}
	}
	return true;
}

[[nodiscard]] static bool dans_prefixe(const struct regle_blocage *r, const unsigned char *a)
{
	unsigned int octets = r->longueur / 8;
	unsigned int reste = r->longueur % 8;
	if (memcmp(r->adresse, a, octets) != 0) {
		return false;
	}
	if (reste == 0) {
		return true;
	}
	unsigned char masque = (unsigned char)(0xFFU << (8 - reste));
	return (r->adresse[octets] & masque) == (a[octets] & masque);
}

// Refuse le fichier pour une règle illisible : l'ignorer laisserait l'adresse sans limite
// (l'actuel ignore la ligne en silence ; ici, jamais d'ouverture par défaut, écart voulu).
[[nodiscard]] static bool refuser(unsigned long numero, const char *motif, struct erreur *err)
{
	erreur_fixer(err, numero, "%s : règle refusée", motif);
	return false;
}

// Une ligne en ses deux champs ; faux (erreur) si elle n'en a pas exactement deux.
[[nodiscard]] static bool lire_ligne(struct blocklist *b, size_t *capacite, const char *d, size_t n,
				     unsigned long numero, struct erreur *err)
{
	const char *debut[3];
	size_t longueur[3];
	size_t nb = 0;
	size_t i = 0;
	for (;;) {
		while (i < n && est_blanc(d[i])) {
			i++;
		}
		if (i >= n) {
			break;
		}
		size_t j = i;
		while (j < n && !est_blanc(d[j])) {
			j++;
		}
		if (nb < 3) {
			debut[nb] = d + i;
			longueur[nb] = j - i;
		}
		nb++;
		i = j;
	}
	if (nb == 0) {
		return true; // ligne blanche
	}
	if (nb != 2) {
		erreur_fixer(err, numero, "%zu champ(s) au lieu de 2 (adresse et quota)", nb);
		return false;
	}

	char adresse[INET6_ADDRSTRLEN + 8];
	char quota_texte[32];
	if (longueur[0] >= sizeof adresse || longueur[1] >= sizeof quota_texte) {
		return refuser(numero, "champ trop long", err);
	}
	memcpy(adresse, debut[0], longueur[0]);
	adresse[longueur[0]] = '\0';
	memcpy(quota_texte, debut[1], longueur[1]);
	quota_texte[longueur[1]] = '\0';

	struct regle_blocage r = { .numero = numero };
	char *barre = strchr(adresse, '/');
	if (barre != nullptr) {
		*barre = '\0';
	}
	unsigned int bits;
	if (inet_pton(AF_INET, adresse, r.adresse) == 1) {
		r.famille = AF_INET;
		bits = 32;
	} else if (inet_pton(AF_INET6, adresse, r.adresse) == 1) {
		r.famille = AF_INET6;
		bits = 128;
	} else {
		return refuser(numero, "adresse illisible", err);
	}
	r.longueur = bits;
	if (barre != nullptr) {
		int64_t l;
		const char *p = barre + 1;
		if (*p == '+' || *p == '-' || nombre_lire_entier(p, &l) != NOMBRE_OK || l < 0 || l > (int64_t)bits) {
			return refuser(numero, "longueur de préfixe invalide", err);
		}
		r.longueur = (unsigned int)l;
	}
	if (!aligne(r.adresse, bits / 8, r.longueur)) {
		return refuser(numero, "bits d'hôte non nuls après le préfixe", err);
	}
	// Règle sur des adresses IPv4 écrites en IPv6 (« ::ffff:a.b.c.d », préfixe de 96 bits au
	// moins) : gardée comme la règle IPv4 qu'elle désigne. Le service ramène ces adresses à
	// l'IPv4 (adresse_normaliser) : sans cela, la règle ne s'appliquerait plus à rien.
	if (r.famille == AF_INET6 && r.longueur >= 96 && adresse_ipv4_en_ipv6(r.adresse)) {
		unsigned char v4[4];
		memcpy(v4, r.adresse + 12, 4);
		memset(r.adresse, 0, sizeof r.adresse);
		memcpy(r.adresse, v4, 4);
		r.famille = AF_INET;
		r.longueur -= 96;
	}
	int64_t q;
	enum lecture_nombre lu = nombre_lire_entier(quota_texte, &q);
	if (lu == NOMBRE_INVALIDE) {
		return refuser(numero, "quota illisible (entier de -1 à 2147483647 attendu)", err);
	}
	if (lu == NOMBRE_HORS_LIMITES || q > INT32_MAX || q < -1) {
		// L'actuel lit ces valeurs « sans limite » ; ici refusées (jamais d'ouverture par défaut).
		return refuser(numero, "quota hors de -1 à 2147483647", err);
	}
	r.quota = (int32_t)q;
	if (b->nb >= BLOCKLIST_REGLES_MAX) {
		erreur_fixer(err, numero, "plus de %d règles", BLOCKLIST_REGLES_MAX);
		return false;
	}
	if (b->nb == *capacite) {
		size_t c = *capacite == 0 ? 16 : *capacite * 2;
		struct regle_blocage *nv = realloc(b->regles, c * sizeof *nv);
		if (nv == nullptr) {
			erreur_fixer(err, numero, "mémoire épuisée");
			return false;
		}
		b->regles = nv;
		*capacite = c;
	}
	b->regles[b->nb++] = r;
	return true;
}

[[nodiscard]] bool blocklist_lire_texte(const char *texte, size_t taille, struct blocklist *b, struct erreur *err)
{
	*b = (struct blocklist){};
	erreur_effacer(err);
	if (taille > BLOCKLIST_TAILLE_MAX) {
		erreur_fixer(err, 0, "blocklist trop grosse (plus de %d octets)", BLOCKLIST_TAILLE_MAX);
		return false;
	}
	struct lignes l;
	const char *d;
	size_t n;
	size_t capacite = 0;
	bool ok = true;
	lignes_debut(&l, texte, taille);
	while (ok && lignes_suivante(&l, &d, &n)) {
		if (n > BLOCKLIST_LIGNE_MAX) {
			erreur_fixer(err, l.numero, "ligne trop longue (plus de %d octets)", BLOCKLIST_LIGNE_MAX);
			ok = false;
			break;
		}
		for (size_t i = 0; i < n; i++) {
			unsigned char c = (unsigned char)d[i];
			if ((c < 0x20 && c != '\t') || c == 0x7F) {
				erreur_fixer_position(err, l.numero, i + 1, "caractère de contrôle (code %u)", c);
				ok = false;
				break;
			}
		}
		if (ok && n > 0 && d[0] != '#') {
			ok = lire_ligne(b, &capacite, d, n, l.numero, err);
		}
	}
	if (!ok) {
		blocklist_liberer(b);
	}
	return ok;
}

[[nodiscard]] bool blocklist_lire_fichier(const char *chemin, struct blocklist *b, struct erreur *err)
{
	*b = (struct blocklist){};
	erreur_effacer(err);
	char *t;
	size_t n;
	if (!fichier_lire(chemin, BLOCKLIST_TAILLE_MAX, &t, &n, err)) {
		return false;
	}
	bool ok = blocklist_lire_texte(t, n, b, err);
	fichier_liberer(t, n);
	return ok;
}

void blocklist_liberer(struct blocklist *b)
{
	free(b->regles);
	avertissements_liberer(&b->avertissements);
	*b = (struct blocklist){};
}

[[nodiscard]] int32_t blocklist_quota(const struct blocklist *b, int famille, const unsigned char *adresse)
{
	const struct regle_blocage *meilleure = nullptr;
	for (size_t k = 0; k < b->nb; k++) {
		const struct regle_blocage *r = &b->regles[k];
		if (r->famille == famille && dans_prefixe(r, adresse) &&
		    (meilleure == nullptr || r->longueur >= meilleure->longueur)) {
			meilleure = r;
		}
	}
	return meilleure != nullptr ? meilleure->quota : BLOCKLIST_SANS_LIMITE;
}

[[nodiscard]] int32_t blocklist_quota_texte(const struct blocklist *b, const char *adresse)
{
	unsigned char a[16] = {};
	if (inet_pton(AF_INET, adresse, a) == 1) {
		return blocklist_quota(b, AF_INET, a);
	}
	if (inet_pton(AF_INET6, adresse, a) == 1) {
		// « ::ffff:a.b.c.d » : l'adresse IPv4, comme le service la ramène (adresse_normaliser).
		if (adresse_ipv4_en_ipv6(a)) {
			return blocklist_quota(b, AF_INET, a + 12);
		}
		return blocklist_quota(b, AF_INET6, a);
	}
	return BLOCKLIST_SANS_LIMITE;
}
