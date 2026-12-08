// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// État des points de montage virtuels (NEAR, VBS) pour le back-office du hub :
// `GET /adm/api/v1/virtual` (docs/contrats/admin-api.md § 6). Ici, l'écriture du JSON à partir
// d'un état déjà relevé (fonction pure, essayée seule et par libFuzzer) ; le relevé, l'accès et
// les compteurs par rover sont dans src/ntrip/virtuels.c.
//
// Ni position de rover, ni adresse IP, ni GGA, ni chemin VBS (qui porte la position) : l'état
// relevé n'en contient pas, l'écriture ne peut donc pas en écrire.

#ifndef CASTER_ADMIN_VIRTUELS_H
#define CASTER_ADMIN_VIRTUELS_H

#include <stddef.h>
#include <stdint.h>

#include "config/config.h"

enum {
	VIRTUELS_ROVERS_MAX = 10000,       // rovers listés au plus (les suivants : comptés seulement)
	VIRTUELS_MONTAGES_MAX = 1000,      // points de montage virtuels listés au plus
	VIRTUELS_BASES_MAX = 10000,        // bases vivantes listées au plus
	VIRTUELS_CORPS_MAX = 8 * 1024 * 1024, // octets du corps : les entrées qui n'y tiennent plus sont omises
	VIRTUELS_HEURE_TAILLE = 25,        // « AAAA-MM-JJTHH:MM:SS.mmmZ » et l'octet nul
};

enum virtuels_genre {
	VIRTUELS_NEAR, // ligne STR virtuelle (champ 12 ≠ 0) : base la plus proche
	VIRTUELS_VBS,  // `vbs_mountpoint` d'un élément `vbs` de caster.yaml
};

enum virtuels_service {
	VIRTUELS_AUCUNE, // en attente d'une GGA valide ou d'une base candidate
	VIRTUELS_BASE,   // abonné à une base vivante
	VIRTUELS_PAR_VBS, // servi par une connexion sortante vers un caster VBS
};

// Pourquoi une base vivante n'est pas candidate NEAR (même ordre que src/ntrip/near.c).
enum virtuels_exclusion {
	VIRTUELS_CANDIDATE,
	VIRTUELS_HORS_TABLE,      // pas de ligne STR (source acceptée par l'entrée « * » de source.auth)
	VIRTUELS_LIGNE_VIRTUELLE, // sa ligne STR est elle-même virtuelle
	VIRTUELS_NO_NEAR,         // « no-near » au champ 19
	VIRTUELS_SSR,             // « SSR » dans le format (champ 4)
	VIRTUELS_SANS_POSITION,   // position de la ligne STR illisible ou hors bornes
	VIRTUELS_ARRET_URGENCE,   // arrêt d'urgence de l'API Protobuf (regardé avant tout le reste)
	VIRTUELS_PPP_RTK,         // dans ppp_rtk_mountpoints (regardé juste après l'arrêt d'urgence)
};

struct virtuels_montage {
	const char *nom;
	enum virtuels_genre genre;
	bool dans_table;                     // ligne STR présente (un point VBS peut ne pas en avoir)
	const struct cfg_rtcm_filter *filtre; // élément `rtcm_filter` dont `apply` le nomme, ou nullptr
	size_t rovers;                       // rovers connectés sur ce point de montage
	size_t rovers_filtre_ancien;         // dont ceux qui suivent un filtre d'avant un rechargement
};

struct virtuels_rover {
	uint64_t id;               // identifiant de connexion (celui de /net et de drop)
	const char *montage;       // point de montage demandé
	enum virtuels_service service;
	const char *base;          // base servie (VIRTUELS_BASE), sinon nullptr
	double distance_m;         // distance à la base servie ; négative : inconnue
	int64_t choix_unix_ms;     // heure du dernier choix (ms Unix) ; 0 : aucun choix encore
	uint64_t bascules;         // changements de base après le premier choix
	const char *raison;        // raison de la dernière bascule, ou nullptr
	const char *compte;        // compte accepté (contrôle des rovers), ou nullptr
};

struct virtuels_base {
	const char *nom;
	enum virtuels_exclusion exclusion;
	size_t rovers;          // abonnés (tous)
	size_t rovers_virtuels; // dont rovers d'un point de montage virtuel
};

struct virtuels_etat {
	const struct virtuels_montage *montages;
	size_t nb_montages;     // dans le tableau (au plus VIRTUELS_MONTAGES_MAX sont écrits)
	size_t total_montages;  // existants
	const struct virtuels_rover *rovers;
	size_t nb_rovers;
	size_t total_rovers;
	const struct virtuels_base *bases;
	size_t nb_bases;
	size_t total_bases;
};

// Écrit le JSON (contrat § 6.2) dans un tampon alloué (`*corps`, à libérer par free ; fini par
// « \n », sans octet nul compté dans `*n`). Faux si la mémoire manque (rien à libérer). Les
// entrées au-delà des bornes, ou qui feraient dépasser VIRTUELS_CORPS_MAX, sont omises et
// `truncated` vaut true.
[[nodiscard]] bool virtuels_ecrire(const struct virtuels_etat *e, char **corps, size_t *n);

// Heure UTC « AAAA-MM-JJTHH:MM:SS.mmmZ » de `ms` (millisecondes Unix, ≥ 0). Faux hors des années
// 0 à 9999.
[[nodiscard]] bool virtuels_heure(int64_t ms, char heure[VIRTUELS_HEURE_TAILLE]);

// Textes des listes fermées (contrat § 6.2).
[[nodiscard]] const char *virtuels_nom_exclusion(enum virtuels_exclusion x);

#endif
