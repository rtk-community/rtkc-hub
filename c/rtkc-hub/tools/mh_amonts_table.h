/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Contrôle en mémoire commun à la prévisualisation et à la collecte des amonts. */
#ifndef MH_AMONTS_TABLE_H
#define MH_AMONTS_TABLE_H

#include "compat.h"

enum { FICHIER_MAX = 8 * 1024 * 1024, LIGNE_MAX = 8192, DECISIONS_MAX = 65536, NOM_MAX = 100 };
extern const char mh_amonts_limite[];
NODISCARD bool mh_amonts_nom_fixe(const char *nom);

typedef enum { TABLE_LOCALE, TABLE_PARTENAIRE, TABLE_STRICTE } mh_amonts_profil;
typedef enum { STR_BASE, STR_VIRTUEL, STR_INVALIDE } mh_amonts_etat;

/* Le nom n'existe que pendant l'appel. L'appelant peut renoncer au relevé (ajouter = nullptr).
 * Le relevé n'est exploitable qu'en cas de succès (nullptr). En cas d'erreur, le résultat est
 * un diagnostic fixe et *numero indique la dernière ligne lue. */
typedef void mh_amonts_ajout(void *arg, size_t numero, mh_amonts_etat etat, const char *nom);
NODISCARD const char *mh_amonts_table(const char *buf, size_t n, mh_amonts_profil profil, size_t capacite,
				       mh_amonts_ajout *ajouter, void *arg, size_t *numero);

#endif
