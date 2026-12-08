/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Réglages du caster gardés en base (settings, clé « caster:reglages »), PROPRE AU HUB C : lecture
 * pour les routes qui les appliquent (connexion des comptes, double authentification). Voir
 * castreg_reglages.h pour la liste des réglages.
 */
#ifndef MH_CASTREG_DB_H
#define MH_CASTREG_DB_H

#include "castreg_reglages.h"
#include "config.h"
#include "db.h"
#include "mh_auth.h"

/* Réglages gardés : 0 (absents : valeurs par défaut ; *illisible vrai si la valeur n'est pas un
 * objet JSON), ou -1 (base). */
NODISCARD int mh_castreg_charger(mh_db *db, mh_castreg_reglages *r, bool *illisible);

/* Règle des mots de passe faux en vigueur aux connexions des comptes : celle du réglage, sinon
 * (absente, illisible, base injoignable) le verrou progressif d'origine. */
mh_mdp mh_castreg_politique_mdp(mh_db *db);

/* Règle de double authentification en vigueur : « optional », « staff » (réglage), ou celle de
 * HUB_MFA (« optional » ou « required ») quand le réglage est absent ou que la base ne répond pas. */
const char *mh_castreg_mfa_politique(mh_db *db, const mh_config *cfg);
/* La double authentification est-elle exigée de ce rôle pour une action sensible ? « staff » :
 * administrateurs et opérateurs ; « required » (HUB_MFA) : tous. */
NODISCARD bool mh_castreg_mfa_requise(const char *politique, mh_role role);

#endif
