/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Mot de passe généré du compte « admin » au premier démarrage (propre au hub C ; audit de
 * conservation, écart G3, décision D5 du propriétaire du 08/12/2026) : il est écrit dans un
 * fichier privé (0600, propriétaire : le compte du service), jamais sur la sortie d'erreur ni dans
 * le journal, et ce fichier est effacé à la première connexion réussie du compte « admin ».
 */
#ifndef MH_PREMIER_MDP_H
#define MH_PREMIER_MDP_H

#include <stddef.h>

#include "compat.h"

/* Écrit `mdp` (len octets) puis un saut de ligne dans `chemin`, fichier neuf en 0600 quel que soit
 * l'umask, synchronisé sur le disque. Le dossier parent est créé (0700) s'il manque. Un ancien
 * fichier, ou un lien symbolique posé à cet endroit, est retiré sans être suivi. 0 si le fichier
 * est écrit en entier ; sinon -1, rien n'est laissé, et un message sans secret dans err. */
NODISCARD int mh_premier_mdp_ecrire(const char *chemin, const char *mdp, size_t len, char *err,
				    size_t errlen);

/* Efface le fichier (contenu d'un fichier ordinaire recouvert de zéros d'abord, au mieux). 1 s'il
 * existait et n'existe plus, 0 s'il n'y avait rien, -1 s'il reste en place. Ne suit aucun lien. */
NODISCARD int mh_premier_mdp_effacer(const char *chemin);

#endif
