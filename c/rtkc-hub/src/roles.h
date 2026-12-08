/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Tableau des droits par rôle (« Ce que permet chaque rôle », page Comptes et droits) et texte du
 * courriel « Lui rappeler » (double vérification), PROPRES AU HUB C (routes_roles.c). Fonctions
 * pures, sans base ni réseau.
 *
 * Le tableau dit ce que le code permet, pas ce qu'on souhaite : chaque ligne est vérifiée contre
 * les vraies routes par tools/essai_roles.py (un compte de chaque rôle, une route par droit).
 * Changer un contrôle de rôle dans une route sans changer ce tableau fait échouer l'essai.
 */
#ifndef MH_ROLES_H
#define MH_ROLES_H

#include <jansson.h>
#include <stddef.h>

#include "buf.h"
#include "compat.h"

/* Portée d'un droit pour un rôle. */
typedef enum { MH_DROIT_NON, MH_DROIT_SES_BASES, MH_DROIT_TOUT } mh_portee;

typedef struct {
	const char *cle;      /* identifiant stable : voir_reseau, regler_base… */
	const char *libelle;  /* français */
	const char *label;    /* anglais */
	mh_portee admin, operateur, proprietaire, lecteur;
	const char *note;     /* précision en français, ou nullptr */
	const char *note_en;  /* la même en anglais, ou nullptr */
} mh_droit;

extern const mh_droit mh_droits[];
extern const size_t mh_droits_n;

/* « all », « own », « none ». */
const char *mh_portee_nom(mh_portee p);

/* {roles:[{key,label,label_en}], rights:[{key,label,label_en,admin,operator,owner,viewer,note,
 * note_en}], values:{all,own,none}, your_role} ; `role` : rôle du compte qui demande
 * (« admin »…), ou nullptr. nullptr si la mémoire manque. */
NODISCARD json_t *mh_roles_json(const char *role);

/* Courriel « Lui rappeler » : objet et corps en texte simple (UTF-8). `issuer` : nom du hub
 * (HUB_TOTP_ISSUER). Ni le nom du compte ni aucun lien n'y figurent (pas de lien à suivre dans un
 * courriel qui parle de mot de passe). 0, ou -1 (erreur collante d'un des tampons). */
NODISCARD int mh_rappel_mfa_courriel(const char *issuer, mh_buf *objet, mh_buf *corps);

/* Délai entre deux rappels au même compte (secondes). */
enum { MH_RAPPEL_MFA_DELAI_S = 24 * 3600 };

#endif
