// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Lecture d'une requête HTTP/1.x ou NTRIP 1 (docs/contrats/ntrip.md § 1, § 4) : ligne de
// requête puis en-têtes, une ligne à la fois. Le découpage en lignes (et la borne sur leur
// longueur) est fait par l'appelant ; ici, chaque ligne est déjà bornée. Fonctions pures, sans
// réseau : essais unitaires et fuzzing.
//
// Règles observées sur l'actuel (sondes p1, p9, p19) :
// - la ligne est coupée au premier octet nul (« GET /\0BASE1 HTTP/1.1 » vaut « GET / ») ;
// - mots séparés par UNE espace ou UNE tabulation ; un mot vide compte (deux espaces : 400) ;
// - un mot : 400 ; deux mots : protocole « HTTP/0.9 » ; plus de trois : 400 ;
// - en-tête : nom jusqu'au premier « : » (casse indifférente, rien de retiré), valeur sans les
//   blancs de tête et de fin ; ligne sans « : » : 400 ;
// - « User-Agent » contenant « ntrip » (casse indifférente) : client NTRIP 1 possible ;
//   « Ntrip-Version » valant « Ntrip/2.0 » (casse indifférente) : NTRIP 2 ; un seul en-tête
//   suffit, l'ordre ne compte pas ;
// - « Content-Length » lu comme atoi() sur 32 bits ; négatif ou au-delà du maximum : 413 ;
// - « Transfer-Encoding: chunked » : corps découpé ; toute autre valeur est ignorée.

#ifndef CASTER_HTTP_REQUETE_H
#define CASTER_HTTP_REQUETE_H

#include <stddef.h>
#include <stdint.h>

enum {
	HTTP_ENTETES_MAX = 100, // écart voulu : l'actuel n'a pas de borne (p9 : 4 000 acceptés)
};

enum http_resultat {
	HTTP_OK,
	HTTP_400,      // requête mal formée
	HTTP_413,      // Content-Length refusé
	HTTP_431,      // trop d'en-têtes (écart voulu)
	HTTP_XFF,      // en-tête de l'adresse du client (nommé par l'appelant) : valeur à appliquer
};

struct http_requete {
	char *ligne;            // copie de la ligne de requête, coupée en mots (octets nuls) ; secret
	                        // (« SOURCE motdepasse /M ») : effacée à la libération
	size_t longueur_ligne;  // octets de `ligne`, octet nul final non compris
	const char *methode;    // 1er mot
	const char *uri;        // 2e mot
	const char *protocole;  // 3e mot, ou « HTTP/0.9 »
	size_t nb_mots;
	size_t nb_entetes;
	bool ua_ntrip;          // un User-Agent contient « ntrip »
	bool ntrip_v2;          // un Ntrip-Version vaut « Ntrip/2.0 »
	bool chunked;           // Transfer-Encoding: chunked
	int32_t content_length; // dernier Content-Length lu (0 sans)
	char *authorization;    // secret : valeur du dernier en-tête Authorization (effacée)
	size_t longueur_authorization;
	char *user_agent;       // dernier User-Agent
	char *ntrip_gga;        // dernier Ntrip-GGA
	char *jeton_relais;     // dernier AMONT_ENTETE_JETON (relais amont : requête de ce caster lui-même ?)
	bool type_vu;           // un en-tête Content-Type a été lu
	bool type_protobuf;     // le dernier vaut « application/x-protobuf » (casse indifférente)
	bool longueur_vue;      // un en-tête Content-Length a été lu
	bool relais_vu;         // X-Forwarded-For, Forwarded ou X-Real-IP lu (de confiance ou non)
};

void http_requete_init(struct http_requete *r);

// Efface la ligne de requête et l'Authorization sur place, sans rien libérer.
void http_requete_effacer(struct http_requete *r);

// Efface (http_requete_effacer) et libère ; la requête est remise à zéro.
void http_requete_liberer(struct http_requete *r);

// Ligne de requête (`n` octets, sans fin de ligne). HTTP_OK ou HTTP_400 (rien n'est alors
// journalisé par l'actuel). Mémoire épuisée : HTTP_400.
[[nodiscard]] enum http_resultat http_lire_ligne_requete(struct http_requete *r, const char *ligne, size_t n);

// Ligne d'en-tête (`n` octets, sans fin de ligne, non vide), modifiée sur place : le tampon a au
// moins n + 1 octets (octet nul final). `nom_xff` : nom de l'en-tête de
// l'adresse du client (nullptr : aucun) ; s'il est reconnu, rend HTTP_XFF et sa valeur dans
// `*valeur` (pointe dans `ligne`, valable jusqu'à sa modification).
[[nodiscard]] enum http_resultat http_lire_entete(struct http_requete *r, char *ligne, size_t n,
						  int64_t content_length_max, const char *nom_xff,
						  const char **valeur);

// Décodage de « Basic base64(utilisateur:mot_de_passe) ». Rend faux pour un autre schéma, un
// base64 invalide ou sans « : ». Les deux chaînes sont allouées (à effacer et libérer par
// http_identifiants_liberer).
[[nodiscard]] bool http_basic_decoder(const char *valeur, char **utilisateur, char **mot_de_passe,
				      size_t *longueur_mdp);

void http_identifiants_liberer(char *utilisateur, char *mot_de_passe, size_t longueur_mdp);

// Dernier élément d'une liste « a, b, c » (blancs retirés), copié dans `sortie` (taille `n`).
// Faux s'il est vide ou trop long.
[[nodiscard]] bool http_xff_dernier(const char *valeur, char *sortie, size_t n);

#endif
