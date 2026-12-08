// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Réponses du caster, octet pour octet comme l'actuel (docs/contrats/ntrip.md § 1 à 4,
// sourcetable.md § 2). Fonctions pures : le texte est écrit dans un tampon alloué.

#ifndef CASTER_NTRIP_REPONSE_H
#define CASTER_NTRIP_REPONSE_H

#include <stddef.h>
#include <time.h>

#include "commun/version.h"
#include "table/sourcetable.h"

// En-tête Server: : le nom propre de ce caster (src/commun/version.h). Écart voulu avec l'actuel
// (« NTRIP RTK Community Server 0.8.1 »), décidé par le propriétaire le 28/11/2026.
#define REPONSE_SERVEUR CASTER_SERVEUR

enum { REPONSE_DATE_MAX = 40 };

// Forme de la réponse, choisie d'après la requête (ntrip.md § 1).
enum reponse_forme {
	FORME_NTRIP1, // User-Agent « ntrip… » sans Ntrip-Version: Ntrip/2.0
	FORME_NTRIP2, // Ntrip-Version: Ntrip/2.0
	FORME_HTTP,   // ni l'un ni l'autre
};

[[nodiscard]] enum reponse_forme reponse_forme(bool ua_ntrip, bool ntrip_v2);

// « Fri, 27 Nov 2026 20:02:44 GMT ».
void reponse_date(time_t t, char *sortie, size_t n);

// Texte d'un code d'erreur (« Bad Request »…), nullptr si inconnu.
[[nodiscard]] const char *reponse_texte(int code);

// Réponse d'erreur sans corps : « HTTP/1.1 CODE TEXTE », Server, Date, Ntrip-Version,
// Connection: close. Rend la longueur écrite (0 si `n` est trop petit ou le code inconnu).
[[nodiscard]] size_t reponse_erreur(int code, const char *date, char *sortie, size_t n);

// Refus d'un rover par le contrôle des rovers (extension, docs/extensions/acces.md) : comme
// reponse_erreur, avec « WWW-Authenticate: Basic realm="NTRIP" » pour un 401 (RFC 7235).
[[nodiscard]] size_t reponse_refus_rover(int code, const char *date, char *sortie, size_t n);

// Réponse d'erreur de l'administration (metrics.md § 1, admin-api.md § 6) : comme reponse_erreur ;
// avec `defi`, « WWW-Authenticate: Basic realm="/adm" » en plus (401 sans identifiants, comme
// l'actuel, admin-api.md § 1).
[[nodiscard]] size_t reponse_adm_erreur(int code, bool defi, const char *date, char *sortie, size_t n);

// En-têtes d'une page de l'administration (200, `type` : Content-Type, texte constant) pour un
// corps de `corps` octets, ligne vide comprise. Rend la longueur écrite (0 si `n` est trop petit).
[[nodiscard]] size_t reponse_adm_tete(const char *type, const char *date, size_t corps, char *sortie, size_t n);

// API d'administration JSON de l'actuel (admin-api.md § 1) : réponse d'erreur, comme
// reponse_erreur, avec `defi` « WWW-Authenticate: Basic realm="/adm" » **après** « Connection:
// close » (ordre de l'actuel, banc 06 e4).
[[nodiscard]] size_t reponse_api_erreur(int code, bool defi, const char *date, char *sortie, size_t n);

// En-têtes d'une réponse JSON de l'API (200) pour un corps de `corps` octets, ordre de l'actuel :
// Content-Length, Content-Type: application/json, Connection: close (banc 06). Rend la longueur
// écrite (0 si `n` est trop petit).
[[nodiscard]] size_t reponse_api_tete(const char *date, size_t corps, char *sortie, size_t n);

// En-têtes d'un flux accepté (rover NTRIP 2 ou HTTP : avec Content-Type: gnss/data ; source
// NTRIP 2 : sans). NTRIP 1 : « ICY 200 OK\r\n\r\n ».
[[nodiscard]] size_t reponse_flux(enum reponse_forme forme, bool rover, const char *date, char *sortie, size_t n);

// Prédicat « point de montage servi » (base vivante) pour la sourcetable.
typedef bool (*reponse_vivant)(const char *mountpoint, void *contexte);

// Corps de la sourcetable seul : lignes d'en-tête du fichier, lignes STR des bases vivantes et
// des points de montage virtuels, dans l'ordre des octets, ENDSOURCETABLE. Le même pour les trois
// formes de réponse. Alloué (*sortie, à libérer par free) ; faux si la mémoire manque.
[[nodiscard]] bool reponse_sourcetable_corps(const struct sourcetable *st, reponse_vivant vivant, void *contexte,
					     char **sortie, size_t *longueur);
// En-têtes de la réponse à la sourcetable pour un corps de `corps` octets, ligne vide comprise.
// Rend la longueur écrite (0 si `n` est trop petit).
[[nodiscard]] size_t reponse_sourcetable_tete(enum reponse_forme forme, const char *date, size_t corps, char *sortie,
					     size_t n);

#endif
