/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Point auquel se rapporte la position de référence d'une base (bases.ref_point : ARP, centre de
 * phase L1 ou repère au sol) et position à diffuser ou à annoncer. PROPRE AU HUB C, écart voulu
 * avec le Rust, qui diffuse, annonce et adopte la coordonnée sans regarder ce point
 * (docs/hub-c/point-reference.md).
 *
 * Une 1005 (ou 1006) porte l'ARP. Une référence au repère au sol y est donc ramenée en montant de
 * la hauteur d'antenne le long de la normale à l'ellipsoïde ; sans hauteur sûre, elle est refusée :
 * le repère au sol n'est jamais donné pour l'antenne. Une référence au centre de phase L1 est rendue
 * telle quelle (convention de l'antenne nulle, docs/moteur.md, « Points »).
 */
#ifndef MH_POINT_REFERENCE_H
#define MH_POINT_REFERENCE_H

#include <stddef.h>
#include <stdio.h>

#include "compat.h"
#include "ppp.h"

/* Hauteur d'antenne admise (m), la même que celle de PATCH /bases/{mp} (0 à 100). */
#define MH_HAUTEUR_ARP_MAX_M 100.0

/* Hauteur de l'ARP au-dessus du repère : celle de la base (bases.arp_height_m) et celle que la Station
 * déclare dans ses métadonnées (docs/contrat-api/12-metadonnees-station.md). */
typedef struct {
	bool a_hub, a_station;
	double hub_m, station_m;
} mh_hauteur_arp;

/* Écart admis entre les deux ; au-delà, on ne sait pas laquelle est juste : hauteur incertaine. */
#define MH_HAUTEUR_ARP_ECART_M 0.01

typedef struct {
	double pos[3];	    /* position à employer (ECEF, m) */
	mh_ref_point point; /* point de `pos` : MH_RP_ARP ou MH_RP_APC_L1 */
	bool ramenee;	    /* vrai : `pos` vient du repère au sol, hauteur `hauteur_m` ajoutée */
	double hauteur_m;
} mh_position_antenne;

/* Position d'antenne tirée de la référence `ref`, du point enregistré `stocke` et de l'antenne
 * annoncée `annoncee` (nullptr : NULL en base) et de la hauteur de l'ARP au-dessus du repère. Vrai et
 * *out ; faux et la raison dans err si la référence est au repère au sol sans hauteur sûre : absente du
 * hub, hors bornes, ou contredite par la Station (dont la hauteur ne remplace jamais celle du hub). */
NODISCARD bool mh_position_antenne_de(const double ref[3], const char *stocke, const char *annoncee, mh_hauteur_arp h,
				      mh_position_antenne *out, char *err, size_t el);

/* La moyenne PPP peut-elle devenir la référence sans changer de point ? `point_mesure` :
 * base_ppp_state.feed->>'point' (texte de gnss-ppp, nullptr si absent). Faux et la raison dans err si
 * l'une est au repère au sol et l'autre non, ou si rien ne dit que la moyenne est ramenée au repère au
 * sol de la référence : l'écart serait de toute la hauteur d'antenne. Entre ARP et centre de phase
 * de l'antenne, la moyenne reste admise : l'écart est celui de l'antenne au centre de phase, de quelques
 * centimètres à plus de 10 cm selon le modèle ; feed.point le dit (docs/hub-c/point-reference.md,
 * « Limites »). */
NODISCARD bool mh_moyenne_au_point(const char *stocke, const char *annoncee, const char *point_mesure, char *err,
				   size_t el);

/* La moyenne PPP a-t-elle été calculée avec les réglages actuels de la base (repère, point, hauteur,
 * antenne) ? `notes` : ils sont notés avec elle ; `memes` : ce sont ceux de la base. Faux et la raison
 * dans err sinon : l'écart serait celui du changement (toute la correction de hauteur, par exemple).
 * Vrai quel que soit l'état du service PPP, qui n'efface l'ancienne moyenne qu'à son tour suivant. */
NODISCARD static inline bool mh_moyenne_reglages(bool notes, bool memes, char *err, size_t el)
{
	if (notes && memes)
		return true;
	snprintf(err, el, "%s",
		 notes ? "le repère, le point, la hauteur ou l'antenne de la base ont changé depuis le calcul de la moyenne "
			 "PPP : attendre une moyenne calculée avec les réglages actuels, puis réessayer"
		       : "rien ne dit avec quels réglages (repère, point, hauteur, antenne) la moyenne PPP a été calculée : "
			 "attendre une nouvelle moyenne du service PPP, puis réessayer");
	return false;
}

#endif
