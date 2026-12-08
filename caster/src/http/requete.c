// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community

#define _POSIX_C_SOURCE 200809L

#include "http/requete.h"

#include <openssl/crypto.h>
#include <stdckdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "amont/amont.h"

void http_requete_init(struct http_requete *r)
{
	*r = (struct http_requete){};
}

static void liberer_secret(char **p, size_t n)
{
	if (*p != nullptr) {
		OPENSSL_cleanse(*p, n);
		free(*p);
		*p = nullptr;
	}
}

void http_requete_effacer(struct http_requete *r)
{
	if (r->ligne != nullptr) {
		OPENSSL_cleanse(r->ligne, r->longueur_ligne + 1); // « SOURCE motdepasse /M »
	}
	if (r->authorization != nullptr) {
		OPENSSL_cleanse(r->authorization, r->longueur_authorization);
	}
}

void http_requete_liberer(struct http_requete *r)
{
	http_requete_effacer(r);
	free(r->ligne);
	liberer_secret(&r->authorization, r->longueur_authorization);
	free(r->user_agent);
	free(r->ntrip_gga);
	free(r->jeton_relais);
	*r = (struct http_requete){};
}

[[nodiscard]] enum http_resultat http_lire_ligne_requete(struct http_requete *r, const char *ligne, size_t n)
{
	// Coupée au premier octet nul, comme l'actuel (banc 07 e9).
	const char *nul = memchr(ligne, '\0', n);
	if (nul != nullptr) {
		n = (size_t)(nul - ligne);
	}
	size_t taille;
	if (ckd_add(&taille, n, (size_t)1)) {
		return HTTP_400;
	}
	char *copie = malloc(taille);
	if (copie == nullptr) {
		return HTTP_400;
	}
	memcpy(copie, ligne, n);
	copie[n] = '\0';
	const char *mots[3] = {};
	size_t nb = 0;
	char *debut = copie;
	for (size_t k = 0; k <= n; k++) {
		if (k == n || copie[k] == ' ' || copie[k] == '\t') {
			if (nb >= 3) {
				OPENSSL_cleanse(copie, taille);
				free(copie);
				return HTTP_400;
			}
			copie[k] = '\0';
			mots[nb++] = debut;
			debut = copie + k + 1;
		}
	}
	if (nb < 2) {
		OPENSSL_cleanse(copie, taille);
		free(copie);
		return HTTP_400;
	}
	if (r->ligne != nullptr) {
		OPENSSL_cleanse(r->ligne, r->longueur_ligne + 1);
		free(r->ligne);
	}
	r->ligne = copie;
	r->longueur_ligne = n;
	r->methode = mots[0];
	r->uri = mots[1];
	r->protocole = nb == 3 ? mots[2] : "HTTP/0.9";
	r->nb_mots = nb;
	return HTTP_OK;
}

// atoi() sur 32 bits, comme l'actuel (10^12 lu -727379968, p9) : blancs, signe, chiffres, arrêt
// au premier autre caractère, débordement replié modulo 2^32.
[[nodiscard]] static int32_t lire_atoi32(const char *t)
{
	while (*t == ' ' || *t == '\t') {
		t++;
	}
	bool negatif = false;
	if (*t == '+' || *t == '-') {
		negatif = *t == '-';
		t++;
	}
	uint32_t v = 0;
	while (*t >= '0' && *t <= '9') {
		v = v * 10U + (uint32_t)(*t - '0');
		t++;
	}
	if (negatif) {
		v = 0U - v;
	}
	// Conversion modulo 2^32 sans comportement défini par l'implémentation.
	return v <= (uint32_t)INT32_MAX ? (int32_t)v : (int32_t)(v - (uint32_t)INT32_MAX - 1U) + INT32_MIN;
}

[[nodiscard]] static bool contient_ntrip(const char *v)
{
	for (; *v != '\0'; v++) {
		if (strncasecmp(v, "ntrip", 5) == 0) {
			return true;
		}
	}
	return false;
}

[[nodiscard]] static bool remplacer(char **dest, const char *v)
{
	char *c = strdup(v);
	if (c == nullptr) {
		return false;
	}
	free(*dest);
	*dest = c;
	return true;
}

[[nodiscard]] enum http_resultat http_lire_entete(struct http_requete *r, char *ligne, size_t n,
						  int64_t content_length_max, const char *nom_xff,
						  const char **valeur)
{
	*valeur = nullptr;
	const char *nul = memchr(ligne, '\0', n);
	if (nul != nullptr) {
		n = (size_t)(nul - ligne); // comme l'actuel : la ligne s'arrête à l'octet nul (p19)
	}
	char *deux_points = memchr(ligne, ':', n);
	if (deux_points == nullptr) {
		return HTTP_400;
	}
	if (r->nb_entetes >= HTTP_ENTETES_MAX) {
		return HTTP_431;
	}
	r->nb_entetes++;
	size_t longueur_nom = (size_t)(deux_points - ligne);
	char *v = deux_points + 1;
	char *fin = ligne + n;
	while (v < fin && (*v == ' ' || *v == '\t')) {
		v++;
	}
	while (fin > v && (fin[-1] == ' ' || fin[-1] == '\t')) {
		fin--;
	}
	*fin = '\0'; // la ligne a toujours un octet de plus (appelant), ou fin < ligne + n
#define NOM_EST(s) (longueur_nom == sizeof(s) - 1 && strncasecmp(ligne, (s), sizeof(s) - 1) == 0)
	if (NOM_EST("User-Agent")) {
		if (contient_ntrip(v)) {
			r->ua_ntrip = true;
		}
		if (!remplacer(&r->user_agent, v)) {
			return HTTP_400;
		}
	} else if (NOM_EST("Ntrip-Version")) {
		if (strcasecmp(v, "Ntrip/2.0") == 0) {
			r->ntrip_v2 = true;
		}
	} else if (NOM_EST("Content-Length")) {
		r->longueur_vue = true;
		r->content_length = lire_atoi32(v);
		if (r->content_length < 0 || r->content_length > content_length_max) {
			return HTTP_413;
		}
	} else if (NOM_EST("Transfer-Encoding")) {
		if (strcasecmp(v, "chunked") == 0) {
			r->chunked = true;
		}
	} else if (NOM_EST("Authorization")) {
		size_t l = (size_t)(fin - v);
		size_t t;
		char *c = ckd_add(&t, l, (size_t)1) ? nullptr : malloc(t);
		if (c == nullptr) {
			return HTTP_400;
		}
		memcpy(c, v, l + 1);
		liberer_secret(&r->authorization, r->longueur_authorization);
		r->authorization = c;
		r->longueur_authorization = l;
	} else if (NOM_EST("Ntrip-GGA")) {
		if (!remplacer(&r->ntrip_gga, v)) {
			return HTTP_400;
		}
	} else if (NOM_EST(AMONT_ENTETE_JETON)) {
		if (!remplacer(&r->jeton_relais, v)) {
			return HTTP_400;
		}
	} else if (nom_xff != nullptr && longueur_nom == strlen(nom_xff) &&
		   strncasecmp(ligne, nom_xff, longueur_nom) == 0) {
		*valeur = v;
		return HTTP_XFF;
	}
	// API d'administration en Protobuf (admin-protobuf.md § 2) : seul le type est noté, sans
	// copie ni allocation ; vu après l'en-tête de l'adresse du client, qui garde la priorité.
	if (NOM_EST("Content-Type")) {
		r->type_vu = true;
		r->type_protobuf = strcasecmp(v, "application/x-protobuf") == 0;
	} else if (NOM_EST("X-Forwarded-For") || NOM_EST("Forwarded") || NOM_EST("X-Real-IP")) {
		r->relais_vu = true; // l'API Protobuf n'est servie qu'à un client direct, jamais relayé
	}
#undef NOM_EST
	return HTTP_OK;
}

[[nodiscard]] static int valeur_b64(char c)
{
	if (c >= 'A' && c <= 'Z') {
		return c - 'A';
	}
	if (c >= 'a' && c <= 'z') {
		return c - 'a' + 26;
	}
	if (c >= '0' && c <= '9') {
		return c - '0' + 52;
	}
	if (c == '+') {
		return 62;
	}
	if (c == '/') {
		return 63;
	}
	return -1;
}

// Base64 strict (RFC 4648, remplissage « = » exigé). Rend la longueur, ou -1.
[[nodiscard]] static long decoder_b64(const char *t, size_t n, unsigned char *sortie)
{
	if (n == 0 || n % 4 != 0) {
		return -1;
	}
	// v[] et bloc portent des morceaux du mot de passe décodé : effacés de la pile en sortie.
	long l = 0;
	int v[4] = {};
	unsigned int bloc = 0;
	for (size_t k = 0; l >= 0 && k < n; k += 4) {
		int nb_egal = 0;
		for (size_t j = 0; l >= 0 && j < 4; j++) {
			char c = t[k + j];
			if (c == '=' && k + 4 == n && j >= 2) {
				nb_egal++;
				v[j] = 0;
			} else if (nb_egal > 0) {
				l = -1; // un caractère après « = »
			} else {
				v[j] = valeur_b64(c);
				if (v[j] < 0) {
					l = -1;
				}
			}
		}
		if (l < 0) {
			break;
		}
		bloc = ((unsigned int)v[0] << 18) | ((unsigned int)v[1] << 12) | ((unsigned int)v[2] << 6) |
		       (unsigned int)v[3];
		sortie[l++] = (unsigned char)(bloc >> 16);
		if (nb_egal < 2) {
			sortie[l++] = (unsigned char)(bloc >> 8);
		}
		if (nb_egal < 1) {
			sortie[l++] = (unsigned char)bloc;
		}
	}
	OPENSSL_cleanse(v, sizeof v);
	OPENSSL_cleanse(&bloc, sizeof bloc);
	return l;
}

[[nodiscard]] bool http_basic_decoder(const char *valeur, char **utilisateur, char **mot_de_passe,
				      size_t *longueur_mdp)
{
	*utilisateur = nullptr;
	*mot_de_passe = nullptr;
	*longueur_mdp = 0;
	if (strncasecmp(valeur, "Basic ", 6) != 0) {
		return false;
	}
	const char *t = valeur + 6;
	while (*t == ' ') {
		t++;
	}
	size_t n = strlen(t);
	size_t taille_d = n / 4 * 3 + 1; // n / 4 * 3 < n : pas de débordement
	unsigned char *d = malloc(taille_d);
	if (d == nullptr) {
		return false;
	}
	long l = decoder_b64(t, n, d);
	bool ok = false;
	if (l >= 0) {
		size_t ld = (size_t)l;
		unsigned char *sep = memchr(d, ':', ld);
		if (sep != nullptr && memchr(d, '\0', ld) == nullptr) {
			size_t lu = (size_t)(sep - d);
			size_t lp = ld - lu - 1;
			// lu + 1 et lp + 1 ≤ ld < taille_d : pas de débordement.
			char *u = malloc(lu + 1);
			char *p = malloc(lp + 1);
			if (u != nullptr && p != nullptr) {
				memcpy(u, d, lu);
				u[lu] = '\0';
				memcpy(p, sep + 1, lp);
				p[lp] = '\0';
				*utilisateur = u;
				*mot_de_passe = p;
				*longueur_mdp = lp;
				ok = true;
			} else {
				free(u); // rien n'y a été écrit : free() seul (strlen lirait un bloc non écrit)
				free(p);
			}
		}
	}
	OPENSSL_cleanse(d, taille_d);
	free(d);
	return ok;
}

void http_identifiants_liberer(char *utilisateur, char *mot_de_passe, size_t longueur_mdp)
{
	if (utilisateur != nullptr) {
		OPENSSL_cleanse(utilisateur, strlen(utilisateur));
	}
	free(utilisateur);
	if (mot_de_passe != nullptr) {
		OPENSSL_cleanse(mot_de_passe, longueur_mdp);
		free(mot_de_passe);
	}
}

[[nodiscard]] bool http_xff_dernier(const char *valeur, char *sortie, size_t n)
{
	const char *debut = strrchr(valeur, ',');
	debut = debut != nullptr ? debut + 1 : valeur;
	while (*debut == ' ' || *debut == '\t') {
		debut++;
	}
	size_t l = strlen(debut);
	while (l > 0 && (debut[l - 1] == ' ' || debut[l - 1] == '\t')) {
		l--;
	}
	if (l == 0 || l >= n) {
		return false;
	}
	memcpy(sortie, debut, l);
	sortie[l] = '\0';
	return true;
}
