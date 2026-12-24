/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Point de la position de référence : voir point_reference.h. Essai : tests/test_point_reference.c. */
#include "point_reference.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "mh_common.h"

bool mh_position_antenne_de(const double ref[3], const char *stocke, const char *annoncee, bool a_hauteur,
			    double hauteur_m, mh_position_antenne *out, char *err, size_t el)
{
	*out = (mh_position_antenne){.point = mh_ppp_ref_point_of(stocke, annoncee)};
	memcpy(out->pos, ref, sizeof out->pos);
	if (out->point != MH_RP_MARKER)
		return true;
	if (!a_hauteur) {
		snprintf(err, el,
			 "référence au repère au sol et hauteur d'antenne inconnue : renseigner la hauteur de l'ARP, ou "
			 "adopter l'ARP");
		return false;
	}
	if (!isfinite(hauteur_m) || hauteur_m < 0.0 || hauteur_m > MH_HAUTEUR_ARP_MAX_M) {
		snprintf(err, el,
			 "référence au repère au sol et hauteur d'antenne incertaine (%g m, attendu 0 à 100) : corriger la "
			 "hauteur de l'ARP, ou adopter l'ARP",
			 hauteur_m);
		return false;
	}
	/* L'ARP est à la verticale du repère : +hauteur sur l'axe « haut » de l'ellipsoïde. */
	mh_ppp_shift_enu(ref, (const double[3]){0.0, 0.0, hauteur_m}, out->pos);
	out->point = MH_RP_ARP;
	out->ramenee = true;
	out->hauteur_m = hauteur_m;
	return true;
}

bool mh_moyenne_au_point(const char *stocke, const char *annoncee, const char *point_mesure, char *err, size_t el)
{
	mh_ref_point p = mh_ppp_ref_point_of(stocke, annoncee);
	const char *texte = point_mesure ? point_mesure : "";
	char au_repere[96];
	snprintf(au_repere, sizeof au_repere, MH_PPP_POINT_EXPRIME, mh_ref_point_label(MH_RP_MARKER));
	bool moyenne_au_repere = !strncmp(texte, au_repere, strlen(au_repere));
	if (moyenne_au_repere == (p == MH_RP_MARKER))
		return true;
	if (p == MH_RP_MARKER)
		snprintf(err, el,
			 "référence au repère au sol, mais la moyenne PPP n'y est pas ramenée (%s) : l'écart est de toute la "
			 "hauteur d'antenne. Renseigner le modèle d'antenne et la hauteur de l'ARP, ou choisir l'ARP comme "
			 "point de la référence",
			 *texte ? texte : "point de la moyenne inconnu");
	else
		snprintf(err, el,
			 "la moyenne PPP est exprimée au repère au sol, la référence au %s : attendre une moyenne calculée "
			 "au point de la référence",
			 mh_ref_point_label(p));
	return false;
}
