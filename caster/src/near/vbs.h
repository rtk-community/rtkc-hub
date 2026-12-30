// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Aiguillage VBS (docs/contrats/ntrip.md § 6) : fenêtre de distance, requête vers le caster VBS,
// lecture de sa réponse. Fonctions pures, sans allocation : le branchement au service (connexion
// sortante non bloquante) est dans ntrip/vbs.c.

#ifndef CASTER_NEAR_VBS_H
#define CASTER_NEAR_VBS_H

#include <stddef.h>
#include <stdint.h>

#include "commun/gga.h"
#include "near/near.h"

enum {
	VBS_CHEMIN_MAX = 96,        // « /-90.000000/-180.000000/-99999999.9?c=… » et l'octet nul
	VBS_REQUETE_MAX = 512,
	VBS_LIGNE_MAX = 1024,       // ligne de la réponse (statut ou en-tête)
	VBS_LIGNES_MAX = 100,       // en-têtes de la réponse
	VBS_ENTETES_MAX = 16384,    // octets des en-têtes de la réponse
};

// La base la plus proche est-elle dans la fenêtre [min, max] (km, bornes comprises) ?
[[nodiscard]] bool vbs_dans_fenetre(float distance_m, double min_km, double max_km);

// Un rover servi par le VBS le quitte-t-il ? Hors de la fenêtre élargie de `hysteresis_m` de
// chaque côté (pas d'aller-retour pour quelques mètres au bord).
[[nodiscard]] bool vbs_hors_fenetre(float distance_m, double min_km, double max_km, double hysteresis_m);

// Chemin « /<lat>/<lon>/<alt>?c=<rover>.<essai> » : degrés à 6 décimales (position en simple
// précision, comme l'actuel), altitude ellipsoïdale (GGA : altitude + ondulation ; 0 sans
// altitude lue) à une décimale, bornée à ±99 999 999. Faux si `n` est trop petit.
[[nodiscard]] bool vbs_chemin(struct near_position p, const struct gga *g, uint64_t rover, unsigned int essai,
			      char *sortie, size_t n);

// Requête complète (en-têtes de l'actuel, sans Authorization). `hote` : nom ou adresse (une
// adresse IPv6 est mise entre crochets) ; seuls lettres, chiffres, « . - : _ » admis. Rend la
// longueur, 0 si l'hôte est refusé ou la place manque.
[[nodiscard]] size_t vbs_requete(const char *chemin, const char *hote, uint16_t port, char *sortie, size_t n);

// Lecture de la réponse du caster VBS, octet par octet, bornée.
enum vbs_lecture {
	VBS_ATTENTE,    // il faut d'autres octets
	VBS_FLUX,       // statut 200 et en-têtes lus : ce qui suit est le flux
	VBS_REFUS,      // statut autre que 200 (code dans `code`)
	VBS_ILLISIBLE,  // statut ou en-têtes illisibles, ou trop longs
};

struct vbs_reponse {
	char ligne[VBS_LIGNE_MAX];
	size_t n;             // octets de la ligne en cours
	bool statut_lu;
	bool icy;             // réponse NTRIP 1 (« ICY »)
	int code;             // statut lu (0 tant qu'il ne l'est pas)
	bool chunked;         // Transfer-Encoding: chunked (après un 200)
	size_t lignes;
	size_t total;         // octets des en-têtes lus
};

void vbs_reponse_init(struct vbs_reponse *r);

// Avance sur `octets` ; `*pris` : octets consommés (au plus `n`). VBS_REFUS est rendu dès la
// ligne de statut lue (les en-têtes qui suivent ne sont pas lus) ; VBS_FLUX à la ligne vide qui
// clôt les en-têtes, `*pris` s'arrêtant juste après elle. Après un statut ICY, le début d'une
// trame RTCM 3 peut précéder toute ligne vide : VBS_FLUX est alors rendu sans le consommer.
[[nodiscard]] enum vbs_lecture vbs_reponse_avancer(struct vbs_reponse *r, const unsigned char *octets, size_t n,
						   size_t *pris);

#endif
