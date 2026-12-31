/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Disponibilité des bases (pages Vigie), PROPRE AU HUB C : GET /api/v1/stats/availability.
 * Données : table base_activity_15min (collecte « disponibilite », collecte.h).
 *
 *   ?hours=H   (1 à 168, 24 par défaut) : quarts d'heure des H dernières heures
 *   ?days=J    (1 à 182) : jours (UTC) des J derniers jours ; l'emporte sur hours
 *   ?mountpoint=MP : une base (un propriétaire n'a droit qu'aux siennes) ; ajoute les coupures
 *   ?windows=true&mountpoint=MP : 24 h, 7 j et 30 j arrêtés au dernier quart d’heure terminé.
 *   ?country=PAYS  : les bases d'un pays (champ `country` des bases)
 *
 * Paramètres hors bornes ramenés dans les bornes, comme les autres routes de statistiques.
 */
#ifndef MH_DONNEES_DISPO_H
#define MH_DONNEES_DISPO_H

#include <stddef.h>
#include <stdint.h>

#include "app.h"
#include "compat.h"

enum { MH_DISPO_HEURES_MAX = 168, MH_DISPO_JOURS_MAX = 182, MH_DISPO_PAYS_MAX = 16 };

typedef struct {
	int64_t secondes; /* fenêtre : heures × 3 600 ou jours × 86 400 */
	int64_t pas;      /* 900 (quart d'heure) ou 86 400 (jour) */
	bool par_jour;
	bool fenetres;
	int64_t heures, jours; /* valeur rendue (l'autre vaut 0) */
	char *mountpoint;      /* alloué, ou nullptr */
	char *pays;            /* alloué, ou nullptr */
} mh_dispo_params;

/* Lit la requête : 0, ou -1 et la réponse 400 écrite. À libérer par mh_dispo_params_free. */
NODISCARD int mh_dispo_params_lire(mh_ctx *c, mh_dispo_params *p);
void mh_dispo_params_free(mh_dispo_params *p);

/* Nom de point de montage permis (règle de castercfg : 1 à 100 caractères [A-Za-z0-9_.-]). */
NODISCARD bool mh_dispo_mountpoint_ok(const char *s, size_t n);
/* Pays permis : 1 à 16 caractères [A-Za-z0-9 -]. */
NODISCARD bool mh_dispo_pays_ok(const char *s, size_t n);

/* Coupures d'une base : `muets` (n débuts de quarts d'heure muets, en secondes, croissants ; un
 * quart d'heure muet est relevé au moins une fois et jamais présent) regroupés en intervalles
 * [début, fin) consécutifs de `pas` secondes. Rend le nombre d'intervalles écrits dans `out`
 * (au plus n). Une entrée non croissante commence un nouvel intervalle. */
NODISCARD size_t mh_dispo_coupures(const int64_t *muets, size_t n, int64_t pas, int64_t (*out)[2]);

/* Secondes depuis 1970 (UTC) en « AAAA-MM-JJTHH:MM:SSZ » ; faux hors des années 0 à 9999. */
NODISCARD bool mh_dispo_date(int64_t s, char out[32]);

#endif
