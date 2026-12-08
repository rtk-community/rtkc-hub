/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Invitations de comptes, PROPRES AU HUB C (décision du propriétaire du 16/12) : cœur pur, sans
 * base ni réseau (routes : routes_systeme_c.c).
 *
 * Un administrateur invite un identifiant avec un rôle ; le hub tire un jeton (40 caractères,
 * environ 233 bits), le montre UNE fois et n'en garde que l'empreinte SHA-256. La personne invitée
 * ouvre le lien, choisit son mot de passe : le compte est créé, l'invitation est marquée utilisée.
 * Une invitation expire (7 jours par défaut, 30 au plus) et peut être révoquée. Une invitation
 * finie (utilisée, révoquée ou expirée) est effacée 30 jours après sa fin : ce qu'elle garde
 * (identifiant proposé, rôle, numéros de compte, dates) ne sert plus.
 *
 * Stock : table `settings`, clé « comptes:invitations », {"v":1,"items":[…]} ; chaque élément
 * {id, username, role, token_sha256, created_by, created_at, expires_at, revoked_at, used_at,
 * user_id}, dates en secondes Unix. Un élément mal formé (ligne changée à la main) est ignoré.
 */
#ifndef MH_INVITATIONS_H
#define MH_INVITATIONS_H

#include <jansson.h>
#include <stddef.h>
#include <stdint.h>

#include "compat.h"

#define MH_INV_CLE "comptes:invitations"
#define MH_INV_JETON_LEN 40
#define MH_INV_ID_LEN 12
#define MH_INV_MAX 100
#define MH_INV_JOURS_DEFAUT 7
#define MH_INV_JOURS_MAX 30
#define MH_INV_GARDE_S ((int64_t)30 * 86400)
#define MH_INV_MDP_MIN 10
#define MH_INV_MDP_MAX 1024

/* Forme d'un jeton ou d'un identifiant d'invitation : `n` caractères de l'alphabet du hub
 * (mh_random_token : sans 0/O/1/l/I). */
NODISCARD bool mh_inv_forme(const char *s, size_t n, size_t attendu);
/* Liste lue du stock (valeur de `settings`, ou nullptr) : copie des seuls éléments bien formés. */
NODISCARD json_t *mh_inv_liste(const json_t *stock);
/* Stock à écrire pour une liste. */
NODISCARD json_t *mh_inv_stock(const json_t *liste);
/* État d'un élément à l'instant `now` : « used », « revoked », « expired » ou « pending ». */
const char *mh_inv_etat(const json_t *e, int64_t now);
/* Efface les invitations finies depuis plus de MH_INV_GARDE_S ; rend le nombre effacé. */
size_t mh_inv_purger(json_t *liste, int64_t now);
/*
 * Ajoute une invitation d'après le corps {username, role, days?} : identifiant sans espace aux
 * bouts, 1 à 64 octets, sans caractère de contrôle ; rôle viewer, owner, operator ou admin ;
 * durée 1 à 30 jours (7 par défaut). Refuse un identifiant qui a déjà une invitation en attente et
 * plus de MH_INV_MAX invitations en attente. Rend nullptr et l'élément ajouté dans *ajoute
 * (référence empruntée), ou le motif du refus (rien n'est changé).
 */
const char *mh_inv_creer(json_t *liste, const json_t *corps, int64_t createur, int64_t now,
			 const char *empreinte, const char *id, json_t **ajoute);
/* Révoque l'invitation `id` en attente : nullptr, ou le motif (« inconnue », « déjà finie »). */
const char *mh_inv_revoquer(json_t *liste, const char *id, size_t idl, int64_t now);
/* Corps d'acceptation {token, password} (rien d'autre) : nullptr et les pointeurs (dans `corps`),
 * ou le motif du refus. Le mot de passe fait 10 à 1024 octets. */
const char *mh_inv_corps_acceptation(const json_t *corps, const char **jeton, size_t *jl, const char **mdp,
				     size_t *ml);
/* Invitation en attente dont l'empreinte est `empreinte` : son rang, ou -1. */
NODISCARD long mh_inv_trouver(const json_t *liste, const char *empreinte, int64_t now);
/* Marque l'invitation de rang `i` utilisée par le compte `user_id`. */
void mh_inv_utilisee(json_t *liste, size_t i, int64_t now, int64_t user_id);
/* Vue sans empreinte : [{id, username, role, state, created_by, created_at, expires_at, ended_at,
 * user_id}], dates en RFC 3339 (UTC), les plus récentes d'abord. */
NODISCARD json_t *mh_inv_vue(const json_t *liste, int64_t now);

#endif
