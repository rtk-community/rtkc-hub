/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Annonce des versions publiées du hub, PROPRE AU HUB C : cœur pur, sans base ni réseau (routes :
 * routes_versions.c).
 *
 * L'hôte constate (deploy/host/versions_publiees.py, clé « hub_releases » de son relevé), ce module
 * décide. Le relevé n'est pas cru sur parole : tout est relu et borné ici.
 *
 *   - version suspendue : jamais annoncée ; version candidate (rc) : seulement si le hub est
 *     installé sur une rc ou si le réglage est allumé ;
 *   - gravité déclarée à la publication, jamais devinée. « securite » et « defaut-grave » : annoncée
 *     à tous tout de suite. Sinon : étalement de la version (jour, pourcentage de hubs) ;
 *   - la gravité montrée est la plus haute des versions qui manquent ici jusqu'à celle annoncée :
 *     une version ordinaire publiée après une correction de sécurité ne la cache pas ;
 *   - tirage local : SHA-256(identifiant du hub, étiquette), stable pour un hub, différent à chaque
 *     version ; rien n'est gardé ni envoyé ;
 *   - seul un numéro plus haut que toutes les versions déjà contenues est proposé : une 1.0.5 étiquetée
 *     après une 1.1.0 n'est pas une mise à jour pour un hub en 1.1.0 ;
 *   - code local modifié : rien n'est installable, mais une correction grave qui manque est dite
 *     (« manual »), à reprendre à la main ;
 *   - « à jour » n'est dit que si la dernière lecture a réussi, il y a moins de deux heures.
 */
#ifndef MH_VERSIONS_HUB_H
#define MH_VERSIONS_HUB_H

#include <jansson.h>
#include <stdint.h>

#include "compat.h"

#define MH_VH_ENTREES_MAX 200 /* celui de versions_publiees.py : rien n'est coupé en silence */
#define MH_VH_PALIERS_MAX 10
#define MH_VH_PERIME_S 7200
#define MH_VH_INSTALLEE_S 3600 /* relevé refait toutes les 5 minutes, envoyé toutes les 10 */
#define MH_VH_RESUME_MAX 300 /* caractères */

/* Tirage de ce hub pour cette version : 0 à 9999 ; annoncée si inférieur au pourcentage × 100. */
unsigned mh_vh_tirage(const char *instance, const char *etiquette);

/* Décision à `maintenant` (secondes Unix). `releve` : clé « hub_releases » (nullptr si absente) ;
 * `vues` : étiquettes trouvées par la dernière recherche demandée (tableau, ou nullptr). Rend :
 *   state      disponible | a_jour | non_annoncee | aucune_publiee | aucune_proposee | divergente |
 *              non_verifiable
 *   reason     pour non_verifiable : no_report | failed | stale | partial | history | unfinished
 *   checked_at, tried_at, last_ok, unfinished, installed_tag, installed_suspended,
 *   hidden_candidates (rc plus récentes, écartées par le réglage)
 *   version    celle montrée sur la page : {tag, published_at, severity, fr, en, announced, due_at}
 *   manual     code local modifié : version grave à reprendre à la main, {tag, published_at, severity, fr, en}
 *   banner     celle annoncée sur toutes les pages : {tag, severity, fr, en, manual} ; « manual » vrai :
 *              c'est celle d'au-dessus, ce hub ne peut pas l'installer
 * nullptr si la mémoire manque. Référence neuve. */
NODISCARD json_t *mh_vh_decider(const json_t *releve, const char *instance, bool candidates, const json_t *vues,
				int64_t maintenant);

/* Version à dire à l'exploitant : « X.Y.Z-rc.N » quand l'étiquette installée du relevé (« hub_releases »,
 * ou nullptr) est une candidate de la version du programme (« X.Y.Z »), sinon `programme`. Un relevé
 * de plus de MH_VH_INSTALLEE_S ne compte pas : le hub a pu être mis à jour depuis. Rend un texte du
 * relevé ou `programme`. */
NODISCARD const char *mh_vh_installee(const json_t *releve, const char *programme, int64_t maintenant);

#endif
