/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Relevé des violations de la politique de sécurité de contenu, PROPRE AU HUB C (réglage du
 * back-office, Système › Serveur › Sécurité ; routes de src/routes_securite.c).
 *
 * Un navigateur qui constate une violation envoie un rapport (directive report-uri). Ce rapport
 * contient des adresses de pages, parfois un extrait de script : RIEN de cela n'est gardé ni
 * journalisé. Le hub n'en tire que quatre mots, chacun pris dans une liste fermée écrite ici :
 * la page, la directive, la sorte de source refusée, le mode. Il compte, par jour, les rapports
 * de même clé « page|directive|source|mode ». Aucune adresse IP, aucun compte, aucun navigateur,
 * aucune adresse de page ni de site : par construction, le relevé ne peut contenir ni identifiant
 * ni donnée personnelle.
 *
 * Conservation : MH_CSP_RELEVE_JOURS jours (6 mois), purge à borne stricte : un jour plus ancien
 * que (aujourd'hui − 182 jours, UTC) est supprimé et n'est jamais rendu. 182 jours, jamais 183 :
 * plafond dur du projet (décision D1 du propriétaire du 08/12/2026).
 */
#ifndef MH_CSP_RELEVE_H
#define MH_CSP_RELEVE_H

#include <stddef.h>
#include <stdint.h>

#include "compat.h"

#define MH_CSP_RELEVE_JOURS 182
/* Un rapport plus long est ignoré sans être lu (les navigateurs en envoient de 1 à 2 Kio). */
#define MH_CSP_RAPPORT_MAX 16384
#define MH_CSP_CLE_MAX 96
/* Rapports comptés par minute, tous visiteurs confondus ; les suivants sont ignorés. */
#define MH_CSP_RAPPORTS_PAR_MINUTE 120

/* Lit le corps d'un rapport (« {"csp-report": {…}} », pointeur et longueur) et écrit sa clé
 * « page|directive|source|mode ». Faux si ce n'est pas un rapport lisible. Fonction pure, bornée,
 * fuzzée (fuzz/fuzz_csp_releve.c). */
NODISCARD bool mh_csp_rapport_cle(const char *corps, size_t n, char cle[MH_CSP_CLE_MAX]);

/* Vrai si `cle` (terminée par un zéro) a bien la forme écrite par mh_csp_rapport_cle : quatre mots
 * des listes fermées. Les quatre mots sont copiés dans `mots` (4 × 24) si non nul. */
NODISCARD bool mh_csp_cle_valide(const char *cle, char mots[4][24]);

/* « AAAA-MM-JJ » (UTC) de l'instant `t` (secondes Unix). Faux si la date est hors du calendrier. */
NODISCARD bool mh_csp_jour(int64_t t, char out[11]);
/* Premier jour gardé : celui de (maintenant − MH_CSP_RELEVE_JOURS jours). Tout jour avant lui est purgé. */
NODISCARD bool mh_csp_jour_limite(int64_t maintenant, char out[11]);

#endif
